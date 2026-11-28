// V06/V07 synthetic independent grids with one-grid dependency halo.
// Not a native subdivision evaluator. Full reference and local path use identical arithmetic.
#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
#include <cstdlib>
#include <cstddef>
using Field=std::vector<float>;
using Ids=std::vector<std::size_t>;
struct Model {std::size_t grids,area;Field base,layer;};
void evaluate_grid(const Model& m,Field& out,std::size_t g,float strength){
 const auto left=g?g-1:g,right=std::min(g+1,m.grids-1);
 for(std::size_t j=0;j<m.area;++j){
 auto i=g*m.area+j;
 out[i]=m.base[i]+strength*(m.layer[i]*0.5f+(m.layer[left*m.area+j]+m.layer[right*m.area+j])*0.25f);
 }
}
void full(const Model& m,Field& out,float strength){for(std::size_t g=0;g<m.grids;++g)evaluate_grid(m,out,g,strength);}
Ids halo(const Model& m,const Ids& changed){
 Ids dirty;for(auto g:changed){if(g)dirty.push_back(g-1);dirty.push_back(g);if(g+1<m.grids)dirty.push_back(g+1);}
 std::sort(dirty.begin(),dirty.end());dirty.erase(std::unique(dirty.begin(),dirty.end()),dirty.end());return dirty;
}
struct Record{std::size_t grid;Field old;};
using Journal=std::vector<Record>;
Journal capture(const Model& m,const Field& out,const Ids& dirty){
 Journal j;for(auto g:dirty){auto b=out.begin()+g*m.area;j.push_back({g,Field(b,b+m.area)});}return j;
}
void restore(const Model& m,Field& out,const Journal& j){for(auto& r:j)std::copy(r.old.begin(),r.old.end(),out.begin()+r.grid*m.area);}
int main(){
 for(std::size_t area:{81,1089,4225}){
 Model m{512,area,Field(512*area),Field(512*area)};
 for(std::size_t i=0;i<m.base.size();++i){m.base[i]=float(i%97)/97.f;m.layer[i]=float(i%71)/71.f;}
 Field initial(m.base.size());full(m,initial,0.75f);
 for(std::size_t count:{1,8,64,512}){
 Model edited=m;Ids changed;
 for(std::size_t k=0;k<count;++k){auto g=k*512/count;changed.push_back(g);for(std::size_t j=0;j<area;++j)edited.layer[g*area+j]+=0.125f;}
 auto dirty=halo(m,changed);Field expected=initial;full(edited,expected,0.75f);
 std::vector<double> times[2];
 for(int k=0;k<13;++k)for(int j=0;j<2;++j){
 int mode=(k+j)%2;Field out=initial;
 auto a=std::chrono::steady_clock::now();
 if(mode==0)full(edited,out,0.75f);
 else for(auto g:dirty)evaluate_grid(edited,out,g,0.75f);
 auto b=std::chrono::steady_clock::now();
 if(out!=expected)return 1;
 if(k>=2)times[mode].push_back(std::chrono::duration<double,std::milli>(b-a).count());
 }
 auto journal=capture(m,initial,dirty);Field restored=expected;restore(m,restored,journal);if(restored!=initial)return 2;
 for(auto& t:times)std::sort(t.begin(),t.end());
 std::cout<<"area="<<area<<" changed="<<count<<" dirty="<<dirty.size()<<" full_ms="<<times[0][5]<<" local_ms="<<times[1][5]<<" ratio="<<times[0][5]/times[1][5]<<" undo_payload_bytes="<<dirty.size()*area*sizeof(float)<<"\n";
 }
 // Global strength change must invalidate all grids, not only edited support.
 Field strength_ref=initial,strength_local=initial;full(m,strength_ref,0.25f);
 for(std::size_t g=0;g<m.grids;++g)evaluate_grid(m,strength_local,g,0.25f);
 if(strength_ref!=strength_local)return 3;
 }
 std::cout<<"SCP_INCREMENTAL_LAYERS_PASS\n";
}
