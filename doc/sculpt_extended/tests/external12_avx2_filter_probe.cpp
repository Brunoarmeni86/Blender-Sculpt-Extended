#include <immintrin.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>
using U=uint8_t; using S=size_t;
void ref(const U*s,U*d,S n,S k,bool inv){for(S b=0;b<k;b++){U p=0;for(S i=0;i<n;i++){if(inv){U v=U(s[b*n+i]+p);d[i*k+b]=v;p=v;}else{U v=s[i*k+b];d[b*n+i]=U(v-p);p=v;}}}}
void blocked(const U*s,U*d,S n,S k){std::vector<U> prev(k);for(S a=0;a<n;){S e=a+std::min(S(256),n-a);for(S b=0;b<k;b++){U p=prev[b];for(S i=a;i<e;i++){p=U(s[b*n+i]+p);d[i*k+b]=p;}prev[b]=p;}a=e;}}
// Each 128-bit lane gets an inclusive modulo-256 prefix sum, then bridge lanes.
__attribute__((target("avx2"))) void simd(const U*s,U*d,S n,S k){std::vector<U> prev(k);alignas(32) U tmp[32];for(S a=0;a<n;){S e=a+std::min(S(256),n-a);for(S b=0;b<k;b++){U p=prev[b];S i=a;for(;e-i>=32;i+=32){auto x=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(s+b*n+i));x=_mm256_add_epi8(x,_mm256_slli_si256(x,1));x=_mm256_add_epi8(x,_mm256_slli_si256(x,2));x=_mm256_add_epi8(x,_mm256_slli_si256(x,4));x=_mm256_add_epi8(x,_mm256_slli_si256(x,8));auto lo=_mm256_castsi256_si128(x);U bridge=U(_mm_extract_epi8(lo,15));auto carry=_mm256_set_m128i(_mm_set1_epi8(char(U(p+bridge))),_mm_set1_epi8(char(p)));x=_mm256_add_epi8(x,carry);_mm256_store_si256(reinterpret_cast<__m256i*>(tmp),x);for(S j=0;j<32;j++)d[(i+j)*k+b]=tmp[j];p=tmp[31];}for(;i<e;i++){p=U(s[b*n+i]+p);d[i*k+b]=p;}prev[b]=p;}a=e;}}
template<class F> double bench(F f){std::array<double,7> t;f();for(auto&v:t){auto a=std::chrono::steady_clock::now();f();v=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-a).count();}std::sort(t.begin(),t.end());return t[3];}
int main(){if(!__builtin_cpu_supports("avx2")){puts("AVX2 unavailable; skip");return 0;}std::mt19937 g(42);int checks=0;for(S k:{1,3,4,8,12,16,24})for(S n:{0,1,7,15,16,17,31,32,33,255,256,257,4095,4096,4097,65537}){std::vector<U>s(n*k),r(n*k),b(n*k),v(n*k);for(auto&x:s)x=U(g());ref(s.data(),r.data(),n,k,false);blocked(r.data(),b.data(),n,k);simd(r.data(),v.data(),n,k);if(s!=v||s!=b)return 1;++checks;}printf("%d exact decode cases\n",checks);for(S n:{1000000,8000000}){for(S k:{4,12,16}){std::vector<U>s(n*k),r(n*k),v(n*k);for(auto&x:s)x=U(g());ref(s.data(),r.data(),n,k,false);double a=bench([&]{ref(r.data(),v.data(),n,k,true);});if(v!=s)return 2;double b=bench([&]{blocked(r.data(),v.data(),n,k);});if(v!=s)return 3;double c=bench([&]{simd(r.data(),v.data(),n,k);});if(v!=s)return 4;printf("n=%zu width=%zu ref=%.3f blocked=%.3f avx2=%.3f ms\n",n,k,a,b,c);}}}
