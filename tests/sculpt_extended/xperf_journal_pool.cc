/* SPDX-License-Identifier: GPL-2.0-or-later */
/* XP01-B4b: synthetic exact journal, not native publication authority. */
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>
using U=uint64_t;
constexpr U N=300000000,P=4096,W=P/64,K=(N+P-1)/P;
using Page=std::array<U,W>;
struct Range {U a,b;};
static void check(bool b){if(!b) std::abort();}
static U low(U n){return n==64?~U(0):(U(1)<<n)-1;}
struct Pool {
  std::vector<uint32_t> slot=std::vector<uint32_t>(K,0);
  std::vector<uint32_t> active;
  std::vector<Page> pages;
  U cap;
  bool valid=true;
  explicit Pool(U c):cap(c){check(c<=K);}
  void clear(){for(U p:active)slot[p]=0;active.clear();valid=true;}
  bool mark(Range r){
    if(!valid||r.a>r.b||r.b>N){valid=false;return false;}
    while(r.a<r.b){
      U p=r.a/P;
      if(!slot[p]){
        U i=active.size();
        if(i>=cap){valid=false;return false;}
        try{if(i==pages.size())pages.emplace_back(); active.push_back(uint32_t(p));}
        catch(...){valid=false;return false;}
        pages[i].fill(0);slot[p]=uint32_t(i+1);
      }
      auto &page=pages[slot[p]-1];
      U end=std::min(r.b,(p+1)*P);
      while(r.a<end){U o=r.a%64,n=std::min(end-r.a,64-o);page[(r.a%P)/64]|=low(n)<<o;r.a+=n;}
    }
    return true;
  }
  U word(U i)const{U s=slot[i/W];return s?pages[s-1][i%W]:0;}
  U retained_bytes()const{return slot.capacity()*sizeof(uint32_t)+active.capacity()*sizeof(uint32_t)+pages.capacity()*sizeof(Page);}
};
struct DensePages {
  std::vector<U> words=std::vector<U>((N+63)/64);
  std::vector<uint8_t> flags=std::vector<uint8_t>(K);
  std::vector<uint32_t> active;
  void clear(){for(U p:active){std::fill(words.begin()+p*W,words.begin()+std::min<U>((p+1)*W,words.size()),0);flags[p]=0;}active.clear();}
  void mark(Range r){check(r.a<=r.b&&r.b<=N);while(r.a<r.b){U p=r.a/P;if(!flags[p]){active.push_back(uint32_t(p));flags[p]=1;}U end=std::min(r.b,(p+1)*P);while(r.a<end){U o=r.a%64,n=std::min(end-r.a,64-o);words[r.a/64]|=low(n)<<o;r.a+=n;}}}
  U retained_bytes()const{return words.capacity()*sizeof(U)+flags.capacity()+active.capacity()*sizeof(uint32_t);}
};
static void parity(const Pool&p,const DensePages&d){check(p.valid);for(U i=0;i<d.words.size();++i)check(p.word(i)==d.words[i]);}
using Clock=std::chrono::steady_clock;
template<class F>static double bench(F f){std::vector<double>t;for(int i=0;i<13;++i){auto a=Clock::now();f();auto b=Clock::now();if(i>1)t.push_back(std::chrono::duration<double,std::micro>(b-a).count());}std::sort(t.begin(),t.end());return t[5];}
int main(){
  Pool p(K);DensePages d;
  for(Range r:std::vector<Range>{{0,1},{63,65},{4095,4097},{N-1,N},{8000,16000},{8001,9000}}){check(p.mark(r));d.mark(r);}parity(p,d);
  Pool limited(1);check(limited.mark({0,1})&&!limited.mark({P,P+1})&&!limited.valid&&limited.word(0)==1);check(!limited.mark({1,2}));limited.clear();check(limited.valid&&limited.word(0)==0&&limited.mark({N-1,N}));check(!limited.mark({N,N+1}));
  p.clear();d.clear();parity(p,d);
  std::cout<<"correctness: PASS\n";
  std::vector<Range> clustered,scattered,broad;U seed=42;
  for(U i=0;i<256;++i)clustered.push_back({8192+i*32,8192+i*32+512});
  for(U i=0;i<8192;++i){seed=seed*6364136223846793005ULL+1;U a=(seed>>16)%N;scattered.push_back({a,a+1});}
  for(U i=0;i<256;++i)broad.push_back({i*12000,(i+1)*12000});
  std::cout<<"workload,pool_us,dense_pages_us,pool_retained_bytes,dense_retained_bytes,active_pages\n";
  for(auto item:{std::pair{"clustered",&clustered},{"scattered",&scattered},{"broad_3M",&broad}}){
    Pool q(K);DensePages ref;auto&r=*item.second;
    double a=bench([&]{q.clear();for(auto x:r)check(q.mark(x));});
    double b=bench([&]{ref.clear();for(auto x:r)ref.mark(x);});parity(q,ref);
    std::cout<<item.first<<','<<a<<','<<b<<','<<q.retained_bytes()<<','<<ref.retained_bytes()<<','<<q.active.size()<<'\n';
  }
}
