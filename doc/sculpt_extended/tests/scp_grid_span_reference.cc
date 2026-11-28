// Standalone V02 reference. No Blender integration.
#include <vector>
#include <cstddef>
#include <iostream>
#include <chrono>
#include <algorithm>
#include <cstdlib>
struct Point {float x,y,z;};
using GridIds=std::vector<std::size_t>;
static float factor(const Point& p) {
  const float d=p.x*p.x+p.y*p.y+p.z*p.z;
  return std::max(0.f,1.f-d);
}
static std::vector<float> gather(const std::vector<Point>& p,const GridIds& ids,std::size_t area) {
  std::vector<Point> tmp;tmp.reserve(ids.size()*area);
  for(auto g:ids)tmp.insert(tmp.end(),p.begin()+g*area,p.begin()+(g+1)*area);
  std::vector<float> out;out.reserve(tmp.size());
  for(const auto& v:tmp)out.push_back(factor(v));
  return out;
}
static std::vector<float> direct(const std::vector<Point>& p,const GridIds& ids,std::size_t area) {
  std::vector<float> out;out.reserve(ids.size()*area);
  for(auto g:ids) {
    const Point* start=p.data()+g*area;
    for(std::size_t j=0;j<area;++j)out.push_back(factor(start[j]));
  }
  return out;
}
template<class F> double bench(F fn,const std::vector<Point>& p,const GridIds& ids,std::size_t area,const std::vector<float>& ref) {
  std::vector<double> times;
  for(int i=0;i<13;++i) {
    auto t=std::chrono::steady_clock::now();
    auto result=fn(p,ids,area);
    auto e=std::chrono::steady_clock::now();
    if(result!=ref)std::exit(1);
    if(i>=2)times.push_back(std::chrono::duration<double,std::milli>(e-t).count());
  }
  std::sort(times.begin(),times.end());return times[times.size()/2];
}
int main() {
  for(std::size_t side:{9,33,65,129}) {
    const std::size_t area=side*side, count=128;
    std::vector<Point> p(count*area);
    for(std::size_t i=0;i<p.size();++i)p[i]={float(i%101)/100,float(i%97)/100,float(i%89)/100};
    for(std::size_t stride:{1,4,16}) {
      GridIds ids;for(std::size_t g=0;g<count;g+=stride)ids.push_back(g);
      auto ref=gather(p,ids,area);
      auto a=bench(gather,p,ids,area,ref),b=bench(direct,p,ids,area,ref);
      std::cout<<"side="<<side<<" grids="<<ids.size()<<" gather_ms="<<a<<" direct_ms="<<b<<" ratio="<<a/b<<"\n";
    }
  }
  std::cout<<"SCP_GRID_SPAN_PASS\n";
}
// Synthetic point-local factor only. Native brush factor ordering, textures,
// masks, clipping and seam behavior must be audited before integration.
