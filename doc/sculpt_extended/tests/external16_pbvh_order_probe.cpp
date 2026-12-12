// Detached model of PBVH candidate ordering; does not execute Blender ray intersection.
// g++ -O3 -std=c++17 external16_pbvh_order_probe.cpp -o probe
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>
struct Candidate {float lower; float hit; bool hidden; bool resident;};
struct Node {size_t id; Node *left=nullptr, *right=nullptr;};
void insert(Node *root, Node *n, const std::vector<Candidate> &c) {
  while (true) {Node *&next = c[n->id].lower < c[root->id].lower ? root->left : root->right;
    if (!next) {next=n;return;} root=next;}
}
void traverse(Node *n, std::vector<size_t>&out) {
  // Iterative to keep the detached stress test safe even for degenerate trees.
  std::vector<Node*> stack;
  while(n||!stack.empty()){while(n){stack.push_back(n);n=n->left;}n=stack.back();stack.pop_back();out.push_back(n->id);n=n->right;}
}
std::vector<size_t> legacy(const std::vector<Candidate>&c){std::vector<Node*> owned;owned.reserve(c.size());std::vector<size_t> out;out.reserve(c.size());for(size_t i=0;i<c.size();++i){auto*n=new Node{i};if(i)insert(owned[0],n,c);owned.push_back(n);}if(!owned.empty())traverse(owned[0],out);for(auto*n:owned)delete n;return out;}
std::vector<size_t> sorted(const std::vector<Candidate>&c){std::vector<size_t> out(c.size());for(size_t i=0;i<c.size();++i)out[i]=i;std::sort(out.begin(),out.end(),[&](size_t a,size_t b){return c[a].lower<c[b].lower||(c[a].lower==c[b].lower&&a<b);});return out;}
// Synthetic exact hit distance, with conservative bound and strict first-hit tie policy.
struct Result {size_t hit; float depth; bool complete; size_t admissions;};
Result query(const std::vector<Candidate>&c,const std::vector<size_t>&order,bool fail_closed){Result r{size_t(-1),std::numeric_limits<float>::max(),true,0};for(auto i:order){auto&v=c[i];if(v.lower>=r.depth||v.hidden)continue;if(!v.resident){++r.admissions;if(fail_closed){r.complete=false;return r;}}if(v.hit<r.depth){r.hit=i;r.depth=v.hit;}}return r;}
volatile size_t witness=0;
template<class F> double bench(F f){std::array<double,7> v{};witness+=f().size();for(auto&t:v){auto a=std::chrono::steady_clock::now();auto r=f();t=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-a).count();witness+=r.size();}std::sort(v.begin(),v.end());return v[3];}
int main(){std::mt19937 g(42);int checks=0;size_t failed_admission=0;for(size_t n:{0,1,2,7,32,128,512})for(int kind=0;kind<5;++kind)for(int repeat=0;repeat<50;++repeat){std::vector<Candidate> c(n);for(size_t i=0;i<n;++i){float lower=kind==0?float(i):kind==1?float(n-i):kind==2?0.f:kind==3?float(g()%8):float(g()%10000)/16.f;if(kind==2&&i%2)lower=-0.f;c[i]={lower,lower+float(g()%4),g()%7==0,g()%3!=0};}auto a=legacy(c),b=sorted(c);if(a!=b)return 1;auto x=query(c,a,false),y=query(c,b,false);if(x.hit!=y.hit||x.depth!=y.depth||x.admissions!=y.admissions)return 2;auto z=query(c,b,true);if(z.complete&&(z.hit!=x.hit||z.depth!=x.depth))return 3;failed_admission+=!z.complete;++checks;}printf("%d exact ordering/query model cases; %zu incomplete admissions correctly rejected\n",checks,failed_admission);for(size_t n:{256,1024,4096})for(int kind=0;kind<3;++kind){std::vector<Candidate> c(n);for(size_t i=0;i<n;++i)c[i]={kind==0?float(g()%100000):kind==1?float(i):0.f,0.f,false,true};if(legacy(c)!=sorted(c))return 4;printf("n=%zu kind=%s legacy=%.3f ms sort=%.3f ms\n",n,kind==0?"random":kind==1?"ascending":"equal",bench([&]{return legacy(c);}),bench([&]{return sorted(c);}));}}
