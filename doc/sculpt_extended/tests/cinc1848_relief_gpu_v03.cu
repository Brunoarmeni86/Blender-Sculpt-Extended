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
/* A bounded sinusoidal detail field in rest-chart coordinates.
 * The caller supplies the rest-chart origin; no world-space position is used.
 * Analytic bounds: |H| <= |amplitude| and |grad H| <=
 * |amplitude|*(|frequency_x|+|frequency_y|).
 */
struct RestDetail {
  float origin_x, origin_y, amplitude, frequency_x, frequency_y;
  CINC_HD float operator()(float x, float y) const {
    return amplitude*sinf(frequency_x*(origin_x+x))*sinf(frequency_y*(origin_y+y));
  }
};
/* Analytic rectangular-footprint average; width and coordinates are in
 * rest-chart units. The filter is fixed during the intersection solve.
 * Three bands for a portable reference; no texture or world dependency. */
struct DetailBand {
  float amplitude, fx, fy;
};
CINC_HD float sinc(float x) { return x==0.f ? 1.f : sinf(x)/x; }
struct FilteredDetail {
  float origin_x, origin_y;
  DetailBand bands[3];
  CINC_HD float operator()(float x,float y) const {
    float h=0.f;
    for(int i=0;i<3;++i) {
      const auto &b=bands[i];
      if(b.amplitude!=0.f)
        h+=b.amplitude*sinf(b.fx*(origin_x+x))*sinf(b.fy*(origin_y+y));
    }
    return h;
  }
};
CINC_HD bool filter_detail(FilteredDetail &f,float half_x,float half_y,
                           float &bound,float &gradient)
{
  if(!finite(half_x)||!finite(half_y)||half_x<0.f||half_y<0.f ||
     !finite(f.origin_x)||!finite(f.origin_y)) return false;
  bound=0.f; gradient=0.f;
  for(int i=0;i<3;++i) {
    auto &b=f.bands[i];
    if(!finite(b.amplitude)||!finite(b.fx)||!finite(b.fy)) return false;
    const float tx=b.fx*half_x,ty=b.fy*half_y;
    if(!finite(tx)||!finite(ty)) return false;
    b.amplitude*=sinc(tx)*sinc(ty);
    bound+=magnitude(b.amplitude);
    gradient+=magnitude(b.amplitude)*(magnitude(b.fx)+magnitude(b.fy));
  }
  /* Conservative small margin for this fixture, not a rounding proof. */
  bound=bound*1.00001f+1e-12f;
  gradient=gradient*1.00001f;
  return finite(bound)&&finite(gradient);
}
CINC_HD Result filtered_fixture(float half_x,float half_y,float dx,float dy);
template<class Field>
CINC_HD bool sample(Field h, float z, float dx, float dy, float bound, float &value)
{
  const float x=dx*z, y=dy*z;
  if (!finite(x) || !finite(y)) return false;
  value=h(x,y);
  return finite(value) && magnitude(value)<=bound;
}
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
  float hlo=0.f, hhi=0.f;
  if (!sample(h,lo,dx,dy,bound,hlo) || !sample(h,hi,dx,dy,bound,hhi) ||
      lo>hlo || hi<hhi) return {fallback,0.f};
  for (int i=0; i<64; ++i) {
    const float mid = lo*0.5f + hi*0.5f;
    float v=0.f;
    if (!sample(h,mid,dx,dy,bound,v)) return {fallback,0.f};
    /* Numerical acceptance conditional on the supplied global field bounds;
     * this is not an interval-arithmetic proof under rounded evaluation. */
    if (mid==v || hi*0.5f-lo*0.5f <= eps) return {resolved,mid};
    if (mid==lo || mid==hi) return {fallback,0.f};
    if (mid<v) lo=mid; else hi=mid;
  }
  return {fallback,0.f};
}
CINC_HD Result filtered_fixture(float half_x,float half_y,float dx,float dy)
{
  FilteredDetail f={.3f,.5f,{{.01f,3.f,2.f},{.001f,25.f,17.f},{.0001f,90.f,60.f}}};
  float bound=0.f,gradient=0.f;
  if(!filter_detail(f,half_x,half_y,bound,gradient)) return {fallback,0.f};
  return solve(f,bound,gradient,dx,dy,1e-7f);
}
constexpr int kCases=12;
CINC_HD Result fixture(int n) {
  switch(n) {
    case 0: return solve(Plane{.1f,.1f,-.05f},.4f,.12f,2.f,1.f,1e-6f);
    case 1: return solve(Plane{.2f,0.f,0.f},.4f,0.f,0.f,0.f,1e-6f);
    case 2: return solve(Plane{0.f,1.f,0.f},1.f,1.f,1.f,0.f,1e-6f);
    case 3: return solve(Plane{2.f,0.f,0.f},1.f,0.f,0.f,0.f,1e-6f);
    case 4: return solve(RestDetail{0.3f,0.5f,.01f,3.f,2.f},
                         .01001f,.05001f,1.f,.5f,1e-7f);
    case 5: return solve(RestDetail{0.3f,0.5f,.01f,3.f,2.f},
                         .01001f,.05001f,20.f,10.f,1e-7f);
    case 6: return solve(Plane{0.f,0.f,0.f},FLT_MAX,0.f,2.f,0.f,1e-6f);
    case 7: return solve(Plane{0.f,0.f,0.f},FLT_MAX,0.f,0.f,0.f,1e-6f);
    case 8: return filtered_fixture(0.f,0.f,1.f,.5f);
    case 9: return filtered_fixture(.1f,.2f,1.f,.5f);
    case 10: return filtered_fixture(-1.f,.2f,1.f,.5f);
    default: return filtered_fixture(0.f,0.f,100.f,100.f);
  }
}
#ifdef __CUDACC__
__global__ void evaluate(Result *results) {
  const int n=threadIdx.x;
  if (n<kCases) results[n]=fixture(n);
}
#endif
}
int main() {
  using namespace cinc;
  Result host[kCases];
  for(int i=0;i<kCases;++i) host[i]=fixture(i);
  if(host[0].status!=resolved || std::fabs(host[0].z-.1f/.85f)>2e-6f ||
     host[1].status!=resolved || std::fabs(host[1].z-.2f)>2e-6f ||
     host[2].status!=fallback || host[3].status!=fallback ||
     host[4].status!=resolved ||
     std::fabs(host[4].z-RestDetail{.3f,.5f,.01f,3.f,2.f}(host[4].z,.5f*host[4].z))>3e-7f ||
     host[5].status!=fallback || host[6].status!=fallback ||
     host[7].status!=resolved || host[7].z!=0.f ||
     host[8].status!=resolved || host[9].status!=resolved ||
     std::fabs(host[8].z-host[9].z)<1e-6f ||
     host[10].status!=fallback || host[11].status!=fallback) return 1;
  for(int i=8;i<=9;++i) {
    FilteredDetail f={.3f,.5f,{{.01f,3.f,2.f},{.001f,25.f,17.f},{.0001f,90.f,60.f}}};
    float bound=0.f,gradient=0.f;
    if(!filter_detail(f,i==8?0.f:.1f,i==8?0.f:.2f,bound,gradient) ||
       std::fabs(host[i].z-f(host[i].z,.5f*host[i].z))>3e-7f) return 1;
  }
#ifdef __CUDACC__
  Result *device=nullptr, gpu[kCases];
  if(cudaMalloc(reinterpret_cast<void **>(&device),sizeof(gpu))!=cudaSuccess) return 2;
  evaluate<<<1,kCases>>>(device);
  const cudaError_t status=cudaMemcpy(gpu,device,sizeof(gpu),cudaMemcpyDeviceToHost);
  cudaFree(device);
  if(status!=cudaSuccess) return 3;
  for(int i=0;i<kCases;++i) {
    if(gpu[i].status!=host[i].status || std::fabs(gpu[i].z-host[i].z)>2e-6f) return 4;
  }
  std::puts("CINC float32 CPU/CUDA fixture parity PASS");
#else
  std::puts("CINC float32 host fixtures PASS (CUDA not executed)");
#endif
  return 0;
}
