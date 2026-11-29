/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "sculpt_polypaint_v04_api.hh"
#include "BLI_array.hh"
#include "BLI_bit_vector.hh"
#include "BLI_vector.hh"

#include <memory>
#include <cstring>
#include <string>
#include <utility>
namespace blender::ed::sculpt_paint::undo {
struct ColorMasterSnapshotV04 {
 struct Item {
  MultiresColorGrid grid{};
  ~Item(){MEM_SAFE_DELETE(grid.colors);}
 };
 struct Entry {
  int grid_index=-1;
  std::unique_ptr<Item> item;
  struct Pixel { int index; float color[4]; };
  BitVector<> captured;
  Vector<Pixel> pixels;
  bool full_exchange=false;
 };
 int level=0,corners=0;
 std::string attribute;
 Array<int> grid_to_saved;
 Vector<Entry> saved;
 size_t memory_bytes() const {
  /* Count allocated capacity conservatively (inline storage may be counted twice). */
  size_t bytes=sizeof(*this)+grid_to_saved.as_span().size_in_bytes()+size_t(saved.capacity())*sizeof(Entry);
  for(const Entry &entry:saved){
   bytes+=sizeof(Item);
   if(entry.item->grid.colors)bytes+=size_t(entry.item->grid.totcolor)*sizeof(float[4]);
   bytes+=(size_t(entry.captured.capacity())+7)/8+size_t(entry.pixels.capacity())*sizeof(Entry::Pixel);
  }
  return bytes;
 }
 bool ensure_header(MultiresModifierData &mmd){
  if(!mmd.sculpt_color_grids||mmd.sculpt_color_grids_num<=0||mmd.sculpt_color_level<1||mmd.sculpt_color_level>13)return false;
  if(!level){
   level=mmd.sculpt_color_level;corners=mmd.sculpt_color_grids_num;attribute=mmd.sculpt_color_attribute;
   grid_to_saved.reinitialize(corners);grid_to_saved.fill(-1);
  }
  if(level!=mmd.sculpt_color_level||corners!=mmd.sculpt_color_grids_num||attribute!=mmd.sculpt_color_attribute)return false;
  return true;
 }
 /* Header and grid bounds have already been checked by the capture route. */
 Entry *ensure_grid(MultiresModifierData &mmd,const int g,const int side){
  int entry_index=grid_to_saved[g];
  if(entry_index==-1){
   Entry entry;entry.grid_index=g;entry.item=std::make_unique<Item>();
   entry.item->grid=mmd.sculpt_color_grids[g];entry.item->grid.colors=nullptr;
   const auto &live=mmd.sculpt_color_grids[g];
   if(!live.colors){entry.full_exchange=true;}
   else{
    if(live.level!=level||live.totcolor!=side*side)return nullptr;
    entry.captured.resize(live.totcolor,false);
   }
   entry_index=saved.size();grid_to_saved[g]=entry_index;saved.append(std::move(entry));
  }
  Entry &entry=saved[entry_index];
  const auto &live=mmd.sculpt_color_grids[g];
  if(!entry.full_exchange&&(!live.colors||live.level!=level||live.totcolor!=side*side))return nullptr;
  return &entry;
 }
 static void capture_pixel(Entry &entry,const MultiresColorGrid &live,const int i){
  if(entry.captured[i])return;
  Entry::Pixel pixel;pixel.index=i;std::memcpy(pixel.color,live.colors[i],sizeof(pixel.color));
  entry.pixels.append(pixel);entry.captured[i].set();
 }
 bool capture_region(MultiresModifierData &mmd,const int g,const int x0,const int y0,
                     const int width,const int height){
  if(!ensure_header(mmd)||g<0||g>=corners||width<1||height<1)return false;
  const int side=bke::subdiv::grid_size_from_level(level);
  if(x0<0||y0<0||width>side||height>side||x0>side-width||y0>side-height)return false;
  Entry *entry=ensure_grid(mmd,g,side);
  if(!entry)return false;
  if(entry->full_exchange)return true;
  const auto &live=mmd.sculpt_color_grids[g];
  for(int y=y0;y<y0+height;y++)for(int x=x0;x<x0+width;x++)
   capture_pixel(*entry,live,y*side+x);
  return true;
 }
 /* Equal-level direct projection only: capture exactly the delta indices,
  * not the unchanged rectangle. The captured bitmap still deduplicates
  * repeated dabs throughout the undo step. Cold grids retain full exchange. */
 bool capture_indices(MultiresModifierData &mmd,const int g,const int *indices,const size_t count){
  if(!ensure_header(mmd)||g<0||g>=corners||!indices||count==0)return false;
  const int side=bke::subdiv::grid_size_from_level(level),area=side*side;
  for(size_t k=0;k<count;++k)if(indices[k]<0||indices[k]>=area)return false;
  Entry *entry=ensure_grid(mmd,g,side);
  if(!entry)return false;
  if(entry->full_exchange)return true;
  const auto &live=mmd.sculpt_color_grids[g];
  for(size_t k=0;k<count;++k)capture_pixel(*entry,live,indices[k]);
  return true;
 }
 bool exchange(MultiresModifierData &mmd){
  if(level<1||level>13||corners<=0||attribute.empty())return false;
  if(attribute!=mmd.sculpt_color_attribute){
   if(!bke::multires_layers::polypaint_attribute_activate(mmd,attribute.c_str()))return false;
  }
  if(!mmd.sculpt_color_grids&&!bke::multires_layers::polypaint_ensure(mmd,level,corners))return false;
  if(mmd.sculpt_color_level!=level||mmd.sculpt_color_grids_num!=corners||!mmd.sculpt_color_grids)return false;
  const int side=bke::subdiv::grid_size_from_level(level),area=side*side;
  /* Validate the entire exchange before touching any live grid. A damaged
   * later grid must not leave the preceding grids partially undone. */
  for(const Entry &entry:saved){
   if(entry.grid_index<0||entry.grid_index>=corners||!entry.item)return false;
   const auto &live=mmd.sculpt_color_grids[entry.grid_index];
   if(live.colors&&(live.level!=level||live.totcolor!=area))return false;
   if(entry.full_exchange){
    const auto &stored=entry.item->grid;
    if(stored.colors&&(stored.level!=level||stored.totcolor!=area))return false;
   }else{
    if(!live.colors)return false;
    for(const Entry::Pixel &pixel:entry.pixels)if(pixel.index<0||pixel.index>=area)return false;
   }
  }
  for(Entry &entry:saved){
   auto &live=mmd.sculpt_color_grids[entry.grid_index];
   if(entry.full_exchange){std::swap(live,entry.item->grid);continue;}
   for(Entry::Pixel &pixel:entry.pixels)for(int k=0;k<4;k++)std::swap(live.colors[pixel.index][k],pixel.color[k]);
  }
  return true;
 }
};
}
