/* Independent bounded float32 reference. No Cycles integration.
 * Host: c++ -std=c++17 -x c++ cinc1848_relief_gpu_v03.cu -o relief_test
 * CUDA: nvcc -arch=sm_86 -std=c++17 cinc1848_relief_gpu_v03.cu -o relief_test
 */
#include <cfloat>
#include <cmath>
#include <cstdio>
#ifdef __CUDACC__
#  include <cuda_runtime.h>
#  define CINC_HD __host__ __device__
#else
#  define CINC_HD
#endif

namespace cinc {
enum Status { resolved, fallback };
struct Result { Status status; float z; };
CINC_HD bool finite(float x) { return x >= -FLT_MAX && x <= FLT_MAX; }
CINC_HD float magnitude(float x) { return x < 0.f ? -x : x; }
struct Plane {
  float base, gx, gy;
  CINC_HD float operator()(float x, float y) const { return base + gx*x + gy*y; }
};
template<class Field>
CINC_HD Result solve(Field h, float bound, float lipschitz, float dx, float dy, float eps)
{
  if (!finite(bound) || !finite(lipschitz) || !finite(dx) || !finite(dy) ||
      !finite(eps) || bound <= 0.f || lipschitz < 0.f || eps <= 0.f)
    return {fallback,0.f};
  /* L1 bound is deliberately conservative; certificate is caller supplied. */
  const float travel = magnitude(dx) + magnitude(dy);
  if (!finite(travel) || lipschitz*travel >= 0.99f)
    return {fallback,0.f};
  float lo=-bound, hi=bound;
  for (int i=0; i<64; ++i) {
    const float mid = lo*0.5f + hi*0.5f;
    const float x=dx*mid, y=dy*mid;
    if (!finite(x) || !finite(y)) return {fallback,0.f};
    const float v=h(x,y);
    if (!finite(v) || magnitude(v)>bound) return {fallback,0.f};
    /* Allow only a small, bounded interval or exact evaluated root. */
    if (mid==v || hi*0.5f-lo*0.5f <= eps) return {resolved,mid};
    if (mid==lo || mid==hi) return {fallback,0.f};
    if (mid<v) lo=mid; else hi=mid;
  }
  return {fallback,0.f};
}
CINC_HD Result fixture(int n) {
  switch(n) {
    case 0: return solve(Plane{.1f,.1f,-.05f},.4f,.12f,2.f,1.f,1e-6f);
    case 1: return solve(Plane{.2f,0.f,0.f},.4f,0.f,0.f,0.f,1e-6f);
    case 2: return solve(Plane{0.f,1.f,0.f},1.f,1.f,1.f,0.f,1e-6f);
    default: return solve(Plane{2.f,0.f,0.f},1.f,0.f,0.f,0.f,1e-6f);
  }
}
#ifdef __CUDACC__
__global__ void evaluate(Result *results) {
  const int n=threadIdx.x;
  if (n<4) results[n]=fixture(n);
}
#endif
}
int main() {
  using namespace cinc;
  Result host[4];
  for(int i=0;i<4;++i) host[i]=fixture(i);
  if(host[0].status!=resolved || std::fabs(host[0].z-.1f/.85f)>2e-6f ||
     host[1].status!=resolved || std::fabs(host[1].z-.2f)>2e-6f ||
     host[2].status!=fallback || host[3].status!=fallback) return 1;
#ifdef __CUDACC__
  Result *device=nullptr, gpu[4];
  if(cudaMalloc(reinterpret_cast<void **>(&device),sizeof(gpu))!=cudaSuccess) return 2;
  evaluate<<<1,4>>>(device);
  const cudaError_t status=cudaMemcpy(gpu,device,sizeof(gpu),cudaMemcpyDeviceToHost);
  cudaFree(device);
  if(status!=cudaSuccess) return 3;
  for(int i=0;i<4;++i) {
    if(gpu[i].status!=host[i].status || std::fabs(gpu[i].z-host[i].z)>2e-6f) return 4;
  }
  std::puts("CINC float32 CPU/CUDA fixture parity PASS");
#else
  std::puts("CINC float32 host fixtures PASS (CUDA not executed)");
#endif
  return 0;
}
