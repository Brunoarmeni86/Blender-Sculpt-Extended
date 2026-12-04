// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
/* Standalone VME01-B/VME02-B raw query reference. No Blender runtime authority.
 * Caller must own/pin an immutable evaluator snapshot throughout a request.
 * Identity checks detect mismatches but do not constitute a native lease. */
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace vme {
using U64 = std::uint64_t;
inline bool mul(U64 a, U64 b, U64 &out)
{
  if (b && a > std::numeric_limits<U64>::max() / b) return false;
  out = a * b;
  return true;
}
inline bool add(U64 a, U64 b, U64 &out)
{
  if (a > std::numeric_limits<U64>::max() - b) return false;
  out = a + b;
  return true;
}
struct Sample { U64 grid; unsigned x, y; };
struct Tile { U64 grid; unsigned x, y; };
struct Rect { unsigned x0, y0, x1, y1; }; // inclusive
class Layout {
  U64 grids_, count_;
  unsigned level_, cells_, tile_, axis_;
  Layout(U64 grids, U64 count, unsigned level, unsigned cells, unsigned tile)
      : grids_(grids), count_(count), level_(level), cells_(cells), tile_(tile),
        axis_((cells + tile - 1) / tile) {}
 public:
  static std::optional<Layout> make(U64 grids, unsigned level, unsigned tile)
  {
    if (!grids || level < 1 || level > 13 || !tile || tile > 256) return {};
    unsigned cells = 1u << (level - 1);
    U64 count, area, tiles;
    unsigned axis = (cells + tile - 1) / tile;
    if (!mul(cells+1, cells+1, area) || !mul(grids,area,count) ||
        !mul(axis,axis,tiles) || !mul(grids,tiles,tiles)) return {};
    return Layout(grids,count,level,cells,tile);
  }
  U64 grids() const { return grids_; }
  U64 count() const { return count_; }
  unsigned level() const { return level_; }
  unsigned cells() const { return cells_; }
  unsigned side() const { return cells_+1; }
  unsigned axis() const { return axis_; }
  unsigned tile_cells() const { return tile_; }
  bool valid(Sample s) const { return s.grid < grids_ && s.x <= cells_ && s.y <= cells_; }
  std::optional<U64> index(Sample s) const
  {
    if (!valid(s)) return {};
    return (s.grid*side()+s.y)*side()+s.x;
  }
  std::optional<Sample> sample(U64 i) const
  {
    if (i >= count_) return {};
    U64 area = U64(side())*side(), local=i%area;
    return Sample{i/area,unsigned(local%side()),unsigned(local/side())};
  }
  std::optional<U64> byte_offset(Sample s,U64 stride) const
  {
    U64 offset,total;
    auto i=index(s);
    if (!i || !stride || !mul(count_,stride,total) || !mul(*i,stride,offset)) return {};
    return offset;
  }
  std::optional<Tile> owner(Sample s) const
  {
    if (!valid(s)) return {};
    return Tile{s.grid,std::min(s.x/tile_,axis_-1),std::min(s.y/tile_,axis_-1)};
  }
  std::optional<Rect> rect(Tile t,bool owned=false) const
  {
    if (t.grid>=grids_ || t.x>=axis_ || t.y>=axis_) return {};
    unsigned x=t.x*tile_,y=t.y*tile_;
    return Rect{x,y,std::min(x+tile_,cells_)-unsigned(owned && t.x+1<axis_),
                   std::min(y+tile_,cells_)-unsigned(owned && t.y+1<axis_)};
  }
};
struct Ptex {
  U64 patch;
  unsigned u,v,denom;
  float uf() const { return float(u)/float(denom); }
  float vf() const { return float(v)/float(denom); }
};
class FaceMap {
  struct Face { U64 grid,patch; unsigned corners; };
  std::vector<Face> faces_;
  U64 grids_=0, patches_=0;
 public:
  static std::optional<FaceMap> make(const std::vector<unsigned> &corners)
  {
    if (corners.empty()) return {};
    FaceMap map;
    for (unsigned n:corners) {
      if (n<3) return {};
      U64 next_grid,next_patch;
      if (!add(map.grids_,n,next_grid) || !add(map.patches_,n==4?1:n,next_patch)) return {};
      map.faces_.push_back({map.grids_,map.patches_,n});
      map.grids_=next_grid;map.patches_=next_patch;
    }
    return map;
  }
  U64 grids() const { return grids_; }
  U64 patches() const { return patches_; }
  std::optional<Ptex> ptex(const Layout &l,Sample s) const
  {
    if (l.grids()!=grids_ || !l.valid(s)) return {};
    auto it=std::upper_bound(faces_.begin(),faces_.end(),s.grid,
                            [](U64 grid,const Face &f){return grid<f.grid;});
    if (it==faces_.begin()) return {};
    const Face &f=*--it;
    unsigned i=unsigned(s.grid-f.grid),n=l.cells(),x=s.x,y=s.y;
    if (i>=f.corners) return {};
    if (f.corners!=4) return Ptex{f.patch+i,n-y,n-x,n};
    switch(i) {
      case 0:return Ptex{f.patch,n-y,n-x,2*n};
      case 1:return Ptex{f.patch,n+x,n-y,2*n};
      case 2:return Ptex{f.patch,n+y,n+x,2*n};
      case 3:return Ptex{f.patch,n-x,n+y,2*n};
    }
    return {};
  }
};
struct Binding {
  U64 owner,modifier,topology,layout,storage,payload,evaluator;
  unsigned level;
  bool valid() const {
    return owner && modifier && topology && layout && storage && payload && evaluator &&
           level>=1 && level<=13;
  }
  bool operator==(const Binding &b) const {
    return owner==b.owner && modifier==b.modifier && topology==b.topology &&
           layout==b.layout && storage==b.storage && payload==b.payload &&
           evaluator==b.evaluator && level==b.level;
  }
};
// Raw positions and mask only. Normals and stitching are separate stages.
struct Raw { std::array<float,3> position; float mask; };
static_assert(sizeof(Raw)==16,"expected binary32 payload");
static_assert(std::numeric_limits<float>::is_iec559,"IEEE float required");
enum class Status { ok,invalid,stale,budget,cancelled,evaluator_refused,nonfinite,allocation_failed };
struct Result {
  Status status;
  U64 calls=0;
  std::vector<Raw> values;
};
struct Budget { U64 max_samples,max_output_bytes; };
// Read-only, synchronous, per-tile staged output. Source must provide
// binding() and evaluate(Sample,Ptex,Raw&); caller owns all evaluator resources.
// Binding checks are diagnostic: they do not protect a concurrently mutated source.
// Budget covers output payload/call count, not topology/descriptor/allocator overhead.
template<class Source,class Cancel>
Result query_raw_tile(const Layout &layout,const FaceMap &map,Tile tile,
                      Binding expected,Budget budget,Source &source,Cancel cancelled)
{
  auto rect=layout.rect(tile);
  if (!rect || map.grids()!=layout.grids() || !expected.valid() ||
      expected.level!=layout.level() ||
      map.patches()>U64(std::numeric_limits<int>::max())) return {Status::invalid,0,{}};
  if (!(source.binding()==expected)) return {Status::stale,0,{}};
  U64 count,bytes;
  if (!mul(rect->x1-rect->x0+1,rect->y1-rect->y0+1,count) ||
      !mul(count,sizeof(Raw),bytes) || count>budget.max_samples ||
      bytes>budget.max_output_bytes || count>std::vector<Raw>().max_size())
    return {Status::budget,0,{}};
  if (cancelled()) return {Status::cancelled,0,{}};
  U64 calls=0;
  try {
    std::vector<Raw> staged(static_cast<std::size_t>(count));
    for (unsigned y=rect->y0;y<=rect->y1;++y) {
      for (unsigned x=rect->x0;x<=rect->x1;++x) {
        if (cancelled()) return {Status::cancelled,calls,{}};
        if (!(source.binding()==expected)) return {Status::stale,calls,{}};
        Sample s{tile.grid,x,y};
        auto p=map.ptex(layout,s);
        if (!p) return {Status::invalid,calls,{}};
        Raw raw{};
        ++calls;
        if (!source.evaluate(s,*p,raw)) return {Status::evaluator_refused,calls,{}};
        if (!std::isfinite(raw.mask) ||
            !std::all_of(raw.position.begin(),raw.position.end(),
                         [](float v){return std::isfinite(v);}))
          return {Status::nonfinite,calls,{}};
        staged[static_cast<std::size_t>(calls-1)]=raw;
      }
    }
    if (cancelled()) return {Status::cancelled,calls,{}};
    if (!(source.binding()==expected)) return {Status::stale,calls,{}};
    return {Status::ok,calls,std::move(staged)};
  }
  catch(const std::bad_alloc &) { return {Status::allocation_failed,calls,{}}; }
  catch(const std::length_error &) { return {Status::allocation_failed,calls,{}}; }
}
} // namespace vme
