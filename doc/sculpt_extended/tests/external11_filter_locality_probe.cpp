// Detached research probe, no runtime integration.
// g++ -O3 -std=c++17 -fno-fast-math external11_filter_locality_probe.cpp -o probe
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>
using U=uint8_t; using S=size_t;
void ref(const U*s,U*d,S n,S k,bool inv){for(S b=0;b<k;b++){U p=0;for(S i=0;i<n;i++){if(inv){U v=U(s[b*n+i]+p);d[i*k+b]=v;p=v;}else{U v=s[i*k+b];d[b*n+i]=U(v-p);p=v;}}}}
void blocked(const U*s,U*d,S n,S k,S tile,bool inv){std::vector<U> prev(k,0);for(S a=0;a<n;){S end=a+std::min(tile,n-a);for(S b=0;b<k;b++){U p=prev[b];for(S i=a;i<end;i++){if(inv){U v=U(s[b*n+i]+p);d[i*k+b]=v;p=v;}else{U v=s[i*k+b];d[b*n+i]=U(v-p);p=v;}}prev[b]=p;}a=end;}}
template<class F> double bench(F f){std::array<double,5> t;f();for(auto&v:t){auto a=std::chrono::steady_clock::now();f();v=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-a).count();}std::sort(t.begin(),t.end());return t[2];}
int main(){std::mt19937 gen(42);int checks=0;for(S k:{1,3,4,12,16,24})for(S n:{0,1,7,4095,4096,4097,65537}){std::vector<U>s(n*k),r(n*k),b(n*k),u(n*k);for(auto&v:s)v=U(gen());ref(s.data(),r.data(),n,k,false);for(S tile:{256,4096,16384}){blocked(s.data(),b.data(),n,k,tile,false);if(r!=b)return 1;blocked(b.data(),u.data(),n,k,tile,true);if(u!=s)return 2;++checks;}}printf("%d exact reference and roundtrip cases\n",checks);for(S n:{1000000,8000000}){S k=12;std::vector<U>s(n*k),r(n*k),b(n*k),u(n*k);for(auto&v:s)v=U(gen());ref(s.data(),r.data(),n,k,false);printf("n=%zu raw=%zu encode ref %.3f decode ref %.3f ms\n",n,n*k,bench([&]{ref(s.data(),b.data(),n,k,false);}),bench([&]{ref(r.data(),u.data(),n,k,true);}));for(S t:{256,4096,16384,65536}){double e=bench([&]{blocked(s.data(),b.data(),n,k,t,false);});double d=bench([&]{blocked(r.data(),u.data(),n,k,t,true);});if(b!=r||u!=s)return 3;printf("tile=%zu encode %.3f decode %.3f ms\n",t,e,d);}}}
