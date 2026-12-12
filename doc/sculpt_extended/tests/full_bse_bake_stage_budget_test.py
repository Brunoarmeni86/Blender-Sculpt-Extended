"""Compile the actual bounded staging admission helpers (no Blender runtime)."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[3]
src=(root/"source/blender/render/intern/multires_bake.cc").read_text()
helpers="static uint64_t stage_output_budget("+src.split("static uint64_t stage_output_budget(",1)[1].split("static uint64_t extra_buffer_bytes(",1)[0]
test=r'''
#include <cstdint>
#include <climits>
#include <cassert>
#include <cstdio>
'''+helpers+r'''
int main(){
  constexpr uint64_t M=1024ULL*1024;
  assert(stage_output_budget(nullptr)==128*M);
  assert(stage_output_budget("1")==M);
  assert(stage_output_budget("4096")==4096*M);
  for(const char *s: {"", "0", "4097", "-1", " 128", "+128", "128 ", "1.5", "1e3", "9999999999999999999999999999999"}){
    assert(stage_output_budget(s)==0);
  }
  uint64_t n=123;
  assert(stage_output_bytes(4096,4096,true,false,0,128*M,n)&&n==64*M);
  assert(!stage_output_bytes(4096,4096,false,true,0,128*M,n)&&n==0);
  assert(stage_output_bytes(4096,4096,false,true,0,256*M,n)&&n==256*M);
  assert(stage_output_bytes(8192,8192,true,true,0,1280*M,n)&&n==1280*M);
  assert(!stage_output_bytes(8192,8192,true,true,1,1280*M,n)&&n==0);
  assert(!stage_output_bytes(1,1,true,true,21,20,n)&&n==0);
  assert(!stage_output_bytes(INT_MAX,INT_MAX,true,true,0,4096*M,n)&&n==0);
  assert(!stage_output_bytes(0,1,true,false,0,M,n)&&n==0);
  assert(!stage_output_bytes(1,-1,true,false,0,M,n)&&n==0);
  assert(!stage_output_bytes(1,1,false,false,0,M,n)&&n==0);
  assert(stage_output_bytes(1,1,true,true,0,20,n)&&n==20);
  std::puts("PASS: staged pixel budget, 4K/8K, exact limits and overflow refusal.");
}
'''
test=test.replace("#include <cstdio>","#include <cstdio>\n#include <initializer_list>")
with tempfile.TemporaryDirectory() as d:
    p=Path(d)
    (p/"stage.cc").write_text(test)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-O2",str(p/"stage.cc"),"-o",str(p/"stage")],check=True)
    subprocess.run([str(p/"stage")],check=True)
