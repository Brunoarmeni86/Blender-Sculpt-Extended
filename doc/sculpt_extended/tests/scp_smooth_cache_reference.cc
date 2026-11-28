// V04/V05: synthetic regular grid interior, fixed boundary halo.
// No native CCG seam, mask or layer integration.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <cstddef>
using Index=std::size_t;
using Field=std::vector<float>;
using Adj=std::vector<std::array<Index,4>>;
Adj adjacency(Index side){
 Adj a(side*side);
 for(Index y=1;y+1<side;++y)for(Index x=1;x+1<side;++x){
 Index i=y*side+x;a[i]={i-1,i+1,i-side,i+side};}
 return a;
}
float smooth(float v,float a,float b,float c,float d,float mask){
 return v+((a+b+c+d)*0.25f-v)*(0.5f*(1.f-mask));
}
void explicit_step(const Field& src,Field& dst,const Field& mask,const Adj& adj,Index side){
 dst=src;
 for(Index y=1;y+1<side;++y)for(Index x=1;x+1<side;++x){
 Index i=y*side+x;const auto& a=adj[i];
 dst[i]=smooth(src[i],src[a[0]],src[a[1]],src[a[2]],src[a[3]],mask[i]);}
}
void implicit_step(const Field& src,Field& dst,const Field& mask,Index side){
 dst.resize(src.size());
 std::copy_n(src.begin(),side,dst.begin());
 std::copy_n(src.end()-side,side,dst.end()-side);
 for(Index y=1;y+1<side;++y){
 Index start=y*side;dst[start]=src[start];dst[start+side-1]=src[start+side-1];
 for(Index x=1;x+1<side;++x){
 Index i=start+x;dst[i]=smooth(src[i],src[i-1],src[i+1],src[i-side],src[i+side],mask[i]);}}
}
struct Scratch{Field a,b;};
const Field& run(const Field& input,const Field& mask,const Adj& adj,Index side,int mode,Scratch& s){
 s.a=input;
 for(int k=0;k<8;++k){
 if(mode==0){Field temp;explicit_step(s.a,temp,mask,adj,side);s.a.swap(temp);}
 else if(mode==1){Field temp;implicit_step(s.a,temp,mask,side);s.a.swap(temp);}
 else {implicit_step(s.a,s.b,mask,side);s.a.swap(s.b);}
 }
 return s.a;
}
int main(){
 for(Index side:{33,129,513,1025}){
 Field input(side*side),mask(input.size());
 for(Index i=0;i<input.size();++i){input[i]=float(i%97)/97.f;mask[i]=i%13==0?1.f:float(i%5)*0.1f;}
 auto adj=adjacency(side);Scratch ref;Field expected=run(input,mask,adj,side,0,ref);
 for(Index i=0;i<input.size();++i)if(mask[i]==1.f&&expected[i]!=input[i])return 2;
 double med[3]={};Scratch scratch[3];std::vector<double> times[3];
 for(int k=0;k<13;++k)for(int j=0;j<3;++j){
 int mode=(j+k)%3;auto t=std::chrono::steady_clock::now();
 const auto& result=run(input,mask,adj,side,mode,scratch[mode]);
 auto e=std::chrono::steady_clock::now();if(result!=expected)return 1;
 if(k>=2)times[mode].push_back(std::chrono::duration<double,std::milli>(e-t).count());}
 for(int m=0;m<3;++m){std::sort(times[m].begin(),times[m].end());med[m]=times[m][times[m].size()/2];}
 std::cout<<"side="<<side<<" explicit_ms="<<med[0]<<" implicit_ms="<<med[1]<<" cached_ms="<<med[2]<<" ratio="<<med[0]/med[2]<<" adjacency_bytes="<<adj.size()*sizeof(Adj::value_type)<<"\n";
 }
 std::cout<<"SCP_SMOOTH_CACHE_PASS\n";
}
