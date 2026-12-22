// Standalone ownership-scope test: extracts the actual production function.
// Mocked arrays and locks, not native Blender allocation or evaluator qualification.
#include <cassert>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <vector>
#include <algorithm>
struct Mesh {};
struct float3 { float v[3]; };
struct MultiresCommitBaseFrame { float v[12]; };
struct MultiresCommitBaseFrameCache {
 const Mesh *mesh=nullptr;
 int capacity_grids=0, area=0, grids_num=0;
 std::unique_ptr<int[]> grid_slots;
 std::unique_ptr<MultiresCommitBaseFrame[]> frames;
};
struct MultiresWeightHotDeltaCache {
 const Mesh *mesh=nullptr;
 std::vector<int> grids, grid_offsets;
 std::vector<float3> deltas;
 void clear(){*this={};}
};
struct Multi {
 std::vector<MultiresWeightHotDeltaCache> entries;
 int64_t bytes() const { return entries.size()*100; }
 template<class P> void invalidate(P p) {
   entries.erase(std::remove_if(entries.begin(),entries.end(),p),entries.end());
 }
};
MultiresCommitBaseFrameCache frame;
MultiresWeightHotDeltaCache hot;
Multi multi;
std::mutex fm,hm;
auto &multires_sculpt_commit_base_frame_cache(){return frame;}
auto &multires_sculpt_commit_base_frame_cache_mutex(){return fm;}
auto &multires_weight_hot_delta_cache(){return hot;}
auto &multires_weight_hot_delta_cache_mutex(){return hm;}
auto &multires_weight_multi_cache(){return multi;}
const char *flag="0";
const char *BLI_getenv(const char *){return flag;}
namespace bke::multires_layers { void release_idle_sculpt_caches(const Mesh &); }
#include "m05_idle_function.inc"
int main(){
 Mesh a,b,c;
 frame.mesh=&a;frame.capacity_grids=2;frame.area=4;frame.grids_num=3;
 frame.grid_slots=std::make_unique<int[]>(3);
 frame.frames=std::make_unique<MultiresCommitBaseFrame[]>(8);
 hot.mesh=&b;hot.grids.resize(2);hot.grid_offsets.resize(3);hot.deltas.resize(8);
 multi.entries={MultiresWeightHotDeltaCache{&a},MultiresWeightHotDeltaCache{&b}};
 using bke::multires_layers::release_idle_sculpt_caches;
 release_idle_sculpt_caches(a);
 assert(frame.frames&&hot.mesh==&b&&multi.entries.size()==2);
 flag="1";release_idle_sculpt_caches(c);
 assert(frame.frames&&hot.mesh==&b&&multi.entries.size()==2);
 release_idle_sculpt_caches(a);
 assert(!frame.frames&&!frame.grid_slots&&!frame.mesh&&hot.mesh==&b&&multi.entries.size()==1);
 assert(multi.entries[0].mesh==&b);
 release_idle_sculpt_caches(b);
 assert(!hot.mesh&&hot.deltas.empty()&&multi.entries.empty());
 release_idle_sculpt_caches(b);
 assert(!hot.mesh&&multi.entries.empty());
 std::puts("M05_IDLE_SCOPE_MOCK_PASS");
}
