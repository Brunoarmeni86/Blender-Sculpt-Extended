/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone transaction test with mocked Blender APIs, not a native Blender test.
 * Generate undo_function.inc from the current sculpt_undo.cc as described in PERF54_MEMORY_M04.md.
 * Compression, threading, modifier refresh, allocator and container implementations are mocks. */
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>
#include <limits>
using std::size_t;
#define BLI_assert assert
template<class F> struct Defer { F f; ~Defer(){f();} };
#define BLI_SCOPED_DEFER(f) auto defer=Defer{f}
struct IndexRange {
  int n; IndexRange(int n):n(n){}
  struct It {int i; int operator*()const{return i;} It& operator++(){++i;return *this;} bool operator!=(It o)const{return i!=o.i;}};
  It begin()const{return {0};} It end()const{return {n};}
};
template<class T> struct Span {
 const T* p=nullptr; int64_t n=0;
 Span()=default; Span(const T*p,int64_t n):p(p),n(n){}
 const T* data()const{return p;} int64_t size()const{return n;} bool is_empty()const{return !n;}
 int64_t size_in_bytes()const{return n*sizeof(T);}
 const T& operator[](int64_t i)const{assert(i>=0&&i<n);return p[i];}
 const T* begin()const{return p;} const T* end()const{return n?p+n:p;} IndexRange index_range()const{return IndexRange(n);}
};
template<class T> struct MutableSpan {
 T* p=nullptr; int64_t n=0;
 MutableSpan()=default; MutableSpan(T*p,int64_t n):p(p),n(n){}
 T* data()const{return p;} int64_t size()const{return n;} T& operator[](int64_t i)const{assert(i>=0&&i<n);return p[i];}
 Span<T> as_span()const{return {p,n};} operator Span<T>()const{return as_span();}
 MutableSpan slice(int64_t i,int64_t count){assert(i>=0&&i+count<=n);return {p+i,count};}
 void fill(T v){std::fill(p,p+n,v);}
};
template<class T,int I=0> struct Array {
 std::vector<T> v;
 Array()=default; explicit Array(int64_t n):v(n){} Array(int64_t n,T t):v(n,t){}
 Array& operator=(Span<T> s){ if(s.n) v.assign(s.begin(),s.end());else v.clear();return *this;}
 int64_t size()const{return v.size();} bool is_empty()const{return v.empty();} void resize(int64_t n){v.resize(n);}
 void reinitialize(int64_t n){v.clear();v.resize(n);}
 void clear(){v.clear();}
 Span<T> as_span()const{return {v.data(),size()};} MutableSpan<T> as_mutable_span(){return {v.data(),size()};}
 T* data(){return v.data();} const T* data()const{return v.data();}
 T& operator[](int64_t i){return v.at(i);} const T& operator[](int64_t i)const{return v.at(i);}
 auto begin(){return v.begin();}auto end(){return v.end();}auto begin()const{return v.begin();}auto end()const{return v.end();}
 IndexRange index_range()const{return IndexRange(size());}
 operator Span<T>()const{return as_span();}
};
template<class T> using Vector=Array<T>;
struct BitRef {uint8_t& v; bool test()const{return v;} void set(bool b){v=b;}};
template<class T=void> struct BitVector { std::vector<uint8_t> v; BitVector()=default;BitVector(int64_t n,bool b):v(n,b){}
 BitRef operator[](int64_t i){return {v.at(i)};} struct Const {bool v;bool test()const{return v;}};Const operator[](int64_t i)const{return {bool(v.at(i))};}};
struct float3 {float x,y,z; float3(float n=0):x(n),y(n),z(n){} float& operator[](int a){return (&x)[a];} };
struct MDisps {float (*disps)[3]=nullptr; int level=1,totdisp=4;};
static std::unordered_map<const void*,size_t> allocations;
template<class T>T* MEM_new_array(int64_t n,const char*){T* p=new T[n];allocations[p]=sizeof(T)*n;return p;}
template<class T>void MEM_delete(T*p){if(p){assert(allocations.erase(p)==1);delete[]p;}}
size_t MEM_allocN_len(const void*p){return allocations.at(p);}
struct MultiresSculptLayer {MDisps* disps=nullptr; int level=1,grids_num=0;};
struct ModifierData{int type=1;};
constexpr int eModifierType_Multires=1; int ID_RECALC_GEOMETRY=0;
template<class T>struct OneRef{T* p=nullptr;struct It{T*p;T&operator*(){return *p;}It&operator++(){p=nullptr;return *this;}bool operator!=(const It&o){return p!=o.p;}};It begin(){return{p};}It end(){return{nullptr};}};
struct MultiresModifierData{ModifierData md;OneRef<MultiresSculptLayer>sculpt_layers;};
struct Object{int id;OneRef<ModifierData>modifiers;};
void DEG_id_tag_update(int*,int){}
bool multires_refresh_sculpt_ccg(Object*,MultiresModifierData*){return true;}
namespace bke {namespace subdiv{int grid_size_from_level(int){return 2;}} namespace multires_layers{void weight_hot_delta_cache_invalidate(MultiresSculptLayer*){}}}
struct Node{Array<float3,0> sculpt_layer_disps;};
namespace compression {
template<class T>void store_raw_undo(Span<T> s, Vector<std::byte>&v){v.resize(s.size_in_bytes()+1);if(s.n)std::memcpy(v.data()+1,s.data(),s.size_in_bytes());}
template<class T>void filter_compress(Span<T>s,Vector<std::byte>&,Vector<std::byte>&v){store_raw_undo(s,v);}
}
struct PositionUndoStorage{
 bool sculpt_layer_undo=true,sculpt_layer_packed=true, raw=true;int sculpt_layer_grid_area=4;
 Array<int> compressed_indices{1};Array<int> nodes_to_compress{1};
 Array<Array<std::byte>> compressed_layer_disps{1};Array<Array<uint8_t>> layer_grid_presence{1};
 Node node;size_t accounted=0;
 void ensure_compression_complete(){}
 Node* raw_node(int){return raw?&node:nullptr;}
 bool read_indices(int,int n,Vector<std::byte>&,Vector<int>&v){v.resize(n);for(int i=0;i<n;++i)v[i]=i;return true;}
 bool read_layer(int i,int64_t n,Vector<std::byte>&,Vector<float3>&dst){if(raw){if(node.sculpt_layer_disps.size()!=n)return false;dst=node.sculpt_layer_disps.as_span();return true;}auto&s=compressed_layer_disps[i];if(s.size()!=n*sizeof(float3)+1)return false;dst.resize(n);if(n)std::memcpy(dst.data(),s.data()+1,n*sizeof(float3));return true;}
 void account_recompressed_size(size_t old,size_t n){accounted+=n-old;}
};
struct GridPositionExchange{bool exchange(MutableSpan<float3>,PositionUndoStorage&,MutableSpan<bool>,bool){return true;}};
size_t undo_memory_add(size_t a,size_t b){return a+b;}
template<class F>bool prepare_undo_nodes_bounded(int n,size_t,size_t,const char*,const F&f){Vector<std::byte>s,t;Vector<float3>i,o;for(int j=0;j<n;++j)if(!f(j,s,t,i,o))return false;return true;}
#include "undo_function.inc"
using Page=std::vector<float3>;
static bool bitsame(const Page&a,const Page&b){return a.size()==b.size()&&(a.empty()||!std::memcmp(a.data(),b.data(),a.size()*sizeof(float3)));}
static Page sample(int g,int version){Page p(4);for(int j=0;j<4;++j){p[j]=float3(float(g*20+j+version));p[j].z=-0.0f;}return p;}
static Page live_bytes(MultiresSculptLayer&l,int g){auto*p=l.disps[g].disps;if(!p)return {};Page v(4);std::memcpy(v.data(),p,4*sizeof(float3));return v;}
static Page capture(PositionUndoStorage&u){if(u.raw)return u.node.sculpt_layer_disps.v;auto&b=u.compressed_layer_disps[0];Page p((b.size()-1)/sizeof(float3));if(p.size())std::memcpy(p.data(),b.data()+1,p.size()*sizeof(float3));return p;}
int main(){int cases=0;for(int raw=0;raw<2;++raw)for(int packed=0;packed<2;++packed)for(int direct=0;direct<2;++direct)for(int old=0;old<8;++old)for(int next=0;next<8;++next)for(int reject=0;reject<3;++reject){
 setenv("BLENDER_MULTIRES_UNDO_RAW_DIRECT",direct?"1":"0",1);setenv("BLENDER_MULTIRES_UNDO_DECODE_DIRECT",direct?"1":"0",1);
 setenv("BLENDER_SCULPT_UNDO_REJECT_LAYER_STAGE",reject==1?"1":"0",1);setenv("BLENDER_SCULPT_UNDO_REJECT_LAYER_REFRESH",reject==2?"1":"0",1);
 MultiresSculptLayer l; l.grids_num=3;l.disps=MEM_new_array<MDisps>(3,"");PositionUndoStorage u;u.raw=raw;u.sculpt_layer_packed=packed;
 u.layer_grid_presence[0].resize(3); Page cap;float(*oldptr[3])[3]={};
 for(int g=0;g<3;++g){if(old&(1<<g)){l.disps[g].disps=MEM_new_array<float[3]>(4,"");oldptr[g]=l.disps[g].disps;auto p=sample(g,100);std::memcpy(oldptr[g],p.data(),4*sizeof(float3));}
 bool present=next&(1<<g);u.layer_grid_presence[0][g]=present;if(present||!packed){auto p=present?sample(g,200):Page(4);cap.insert(cap.end(),p.begin(),p.end());}}
 if(raw)u.node.sculpt_layer_disps.v=cap;else compression::store_raw_undo<float3>({cap.data(),int64_t(cap.size())},u.compressed_layer_disps[0]);
 MultiresModifierData m;m.sculpt_layers.p=&l;Object ob;ob.modifiers.p=&m.md;bool recovery=false;
 bool ok=sculpt_layer_undo_persistent_payload_swap(l,u,nullptr,{},{},&ob,&m,&recovery);
 assert(ok==!reject&&!recovery);for(int g=0;g<3;++g){int mask=reject?old:next;assert(bool(l.disps[g].disps)==bool(mask&(1<<g)));if(mask&(1<<g))assert(bitsame(live_bytes(l,g),sample(g,reject?100:200)));if(reject)assert(oldptr[g]==l.disps[g].disps);}
 if(reject){assert(bitsame(capture(u),cap));for(int g=0;g<3;++g)assert(u.layer_grid_presence[0][g]==bool(next&(1<<g)));}
 else {assert(sculpt_layer_undo_persistent_payload_swap(l,u,nullptr,{},{},&ob,&m,&recovery));for(int g=0;g<3;++g){assert(bool(l.disps[g].disps)==bool(old&(1<<g)));if(old&(1<<g))assert(bitsame(live_bytes(l,g),sample(g,100)));}assert(bitsame(capture(u),cap));}
 for(int g=0;g<3;++g)MEM_delete(l.disps[g].disps);MEM_delete(l.disps);assert(allocations.empty());++cases;
 }std::printf("PASS %d transaction cases (mock Blender API)\n",cases);}
