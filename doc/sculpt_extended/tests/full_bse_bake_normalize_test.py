"""Compile the actual scalar normalization range and compare with the former loop.
The mocked byte conversion is shared by both paths; native Blender conversion and
native task scheduler are separate validation gates.
"""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[3]
src=(root/"source/blender/render/intern/multires_bake.cc").read_text()
helper="static void normalize_displacement_range("+src.split("static void normalize_displacement_range(",1)[1].split("static void bake_ibuf_normalize_displacement(",1)[0]
code=r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>
using uchar=unsigned char;
constexpr char FILTER_MASK_USED=1;
struct IndexRange {
  int64_t start,count;
  struct It {int64_t i; int64_t operator*()const{return i;}
    It&operator++(){++i;return *this;}bool operator!=(It b)const{return i!=b.i;}};
  It begin()const{return {start};}It end()const{return {start+count};}
};
uchar unit_float_to_uchar_clamp(float f){
  return uchar(std::clamp(f,0.f,1.f)*255.f+.5f);
}
'''+helper+r'''
int main(){
  std::mt19937 rng(481);
  for(int n:{0,1,32767,32768,32769,262143,262144,262145,1048579}){
    std::vector<float> d(n);
    std::vector<char> mask(n);
    for(int i=0;i<n;++i){d[i]=(int(rng()%20001)-10000)*.0001f;mask[i]=char(rng()%4);}
    for(int mode=0;mode<3;++mode){
      std::vector<float> a(4*n,-.125f),b=a,c=a;
      std::vector<uchar> x(4*n,73),y=x,z=x;
      auto *fp=mode!=0?a.data():nullptr;
      auto *bp=mode!=1?x.data():nullptr;
      const float max_distance=1.125f;
      const float *current_displacement=d.data();const char *current_mask=mask.data();
      for(int i=0;i<n;++i){
        if(*current_mask==FILTER_MASK_USED){
          const float normalized_displacement=(*current_displacement+max_distance)/(max_distance*2);
          if(fp){float *p=fp+int64_t(i)*4;p[0]=p[1]=p[2]=normalized_displacement;p[3]=1.f;}
          if(bp){uchar *p=bp+int64_t(i)*4;p[0]=p[1]=p[2]=unit_float_to_uchar_clamp(normalized_displacement);p[3]=255;}
        }
        ++current_displacement;++current_mask;
      }
      normalize_displacement_range({0,n},d.data(),mask.data(),max_distance,mode!=1?y.data():nullptr,mode!=0?b.data():nullptr);
      std::vector<std::thread> threads;
      for(int64_t start=0;start<n;start+=32768){
        int64_t count=std::min<int64_t>(32768,n-start);
        threads.emplace_back([&,start,count](){
          normalize_displacement_range({start,count},d.data(),mask.data(),max_distance,mode!=1?z.data():nullptr,mode!=0?c.data():nullptr);
        });
      }
      for(auto &t:threads)t.join();
      assert(x==y&&x==z);
      if(n)assert(std::memcmp(a.data(),b.data(),a.size()*sizeof(float))==0&&std::memcmp(a.data(),c.data(),a.size()*sizeof(float))==0);
    }
  }
  std::puts("PASS: scalar normalization exact byte/float parity, serial and threaded partitions.");
}
'''
with tempfile.TemporaryDirectory() as d:
    p=Path(d)
    (p/"normalize.cc").write_text(code)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-O2","-pthread",str(p/"normalize.cc"),"-o",str(p/"normalize")],check=True)
    subprocess.run([str(p/"normalize")],check=True)
