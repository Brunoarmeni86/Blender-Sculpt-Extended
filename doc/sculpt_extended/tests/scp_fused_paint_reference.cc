// V03 synthetic reference: point-local paint, not native Blender semantics.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <cstddef>
struct Sample {float distance,mask;};
struct Color {float r,g,b,a; bool operator==(const Color& o) const {return r==o.r&&g==o.g&&b==o.b&&a==o.a;}};
struct Write {std::size_t i; Color old; bool operator==(const Write& o)const{return i==o.i&&old==o.old;}};
using Colors=std::vector<Color>;
using Undo=std::vector<Write>;
float factor(Sample s){return std::max(0.f,1.f-s.distance)*(1.f-s.mask)*0.35f;}
Color blend(Color c,float f){return {c.r+(0.8f-c.r)*f,c.g+(0.2f-c.g)*f,c.b+(0.4f-c.b)*f,c.a};}
void apply(Colors& c,Undo& u,std::size_t i,float f){
 if(f<=0)return; Color n=blend(c[i],f);if(n==c[i])return;
 u.push_back({i,c[i]});c[i]=n;
}
void baseline(const std::vector<Sample>& s,Colors& c,Undo& u){
 std::vector<float> f(s.size());for(std::size_t i=0;i<s.size();++i)f[i]=factor(s[i]);
 for(std::size_t i=0;i<s.size();++i)apply(c,u,i,f[i]);
}
void fused(const std::vector<Sample>& s,Colors& c,Undo& u){
 for(std::size_t i=0;i<s.size();++i)apply(c,u,i,factor(s[i]));
}
template<class F> double run(F fn,const std::vector<Sample>& s,const Colors& initial,const Colors& expected,const Undo& expected_u){
 std::vector<double> t; Colors c; Undo u;
 for(int k=0;k<13;++k){c=initial;u.clear();auto a=std::chrono::steady_clock::now();fn(s,c,u);auto b=std::chrono::steady_clock::now();
 if(c!=expected||u!=expected_u)std::exit(1);
 for(auto it=u.rbegin();it!=u.rend();++it)c[it->i]=it->old;
 if(c!=initial)std::exit(2);
 if(k>=2)t.push_back(std::chrono::duration<double,std::milli>(b-a).count());}
 std::sort(t.begin(),t.end());return t[t.size()/2];
}
int main(){
 for(std::size_t n:{4096,65536,1048576})for(int density:{1,10,100}){
 std::vector<Sample> s(n);Colors initial(n,{0.1f,0.3f,0.6f,1.f});
 for(std::size_t i=0;i<n;++i)s[i]={i%100<std::size_t(density)?float(i%7)/8.f:2.f,i%17==0?1.f:0.f};
 Colors expected=initial;Undo u;baseline(s,expected,u);
 auto a=run(baseline,s,initial,expected,u),b=run(fused,s,initial,expected,u);
 std::cout<<"n="<<n<<" density="<<density<<" changed="<<u.size()<<" baseline_ms="<<a<<" fused_ms="<<b<<" ratio="<<a/b<<"\n";
 }
 std::cout<<"SCP_FUSED_PAINT_PASS\n";
}
