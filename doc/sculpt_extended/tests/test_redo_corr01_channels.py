"""Compile the actual CCG seam kernels against a minimal storage/journal harness.

Synthetic coverage only: not OpenSubdiv, the PBVH scheduler or a Blender build.
Run from any directory: python test_redo_corr01_channels.py -v
Set CXX to a C++17 GCC/Clang-compatible compiler if necessary.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
KERNEL = ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc"
HEADER = ROOT / "source/blender/blenkernel/BKE_subdiv_ccg.hh"

PRELUDE = r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>
struct float3 {
  float v[3]{};
  float &operator[](int i) { return v[i]; }
  const float &operator[](int i) const { return v[i]; }
  operator float *() { return v; }
  operator const float *() const { return v; }
  float3 &operator+=(const float3 &b) {
    for (int i=0; i<3; ++i) v[i] += b.v[i];
    return *this;
  }
};
void add_v3_v3(float *a, const float *b) { for (int i=0;i<3;++i) a[i]+=b[i]; }
void mul_v3_fl(float *a, float f) { for (int i=0;i<3;++i) a[i]*=f; }
void copy_v3_v3(float *b, const float *a) { for (int i=0;i<3;++i) b[i]=a[i]; }
void zero_v3(float *a) { for (int i=0;i<3;++i) a[i]=0; }
template<class T> struct Array : std::vector<T> {
  using std::vector<T>::vector;
  bool is_empty() const { return this->empty(); }
};
struct SeamWrites {
  int positions=0, masks=0;
  void note(int, bool p, bool m) { positions+=p; masks+=m; }
};
struct Baseline {
  SeamWrites events;
  bool seam_trace_active() const { return true; }
  void note_seam_write(uint64_t i, bool p, bool m) { events.note(int(i),p,m); }
};
namespace bke::multires_journal {
  bool enabled = true;
  bool sparse_prewrite_shadow_enabled() { return enabled; }
}
struct SubdivCCG {
  Array<float3> positions, normals;
  Array<float> masks;
  Baseline sculpt_journal_baseline;
  std::mutex sculpt_dirty_position_grids_mutex;
  int grid_area=1, leases=0, captures=0;
  struct Lease { template<class F> void capture(F f) { f(); } };
  Lease sparse_shadow_lease(int,int) { ++leases; return {}; }
  void sparse_capture_grid_locked(int) { ++captures; }
};
"""

MAIN = r"""
float word(uint32_t x) { float f; std::memcpy(&f,&x,4); return f; }
template<class T> bool bits_equal(const T &a,const T &b) {
  return std::memcmp(&a,&b,sizeof(T))==0;
}
int main() {
  for (int shadow=0; shadow<2; ++shadow) {
    bke::multires_journal::enabled=shadow;
    for (int flags=0; flags<8; ++flags) {
      for (int missing=0; missing<4; ++missing) {
        for (int mode=0; mode<3; ++mode) {
          SubdivCCG c;
          c.positions={{ {word(0xb95f11f8), -0.0f, 4.f} },
                       { {word(0xb95f1208), +0.0f, 8.f} },
                       { {word(0xb95f11f8), -0.0f, 12.f} }};
          if (!(missing&1)) c.normals={{{1,2,3}},{{3,4,5}},{{8,9,10}}};
          if (!(missing&2)) c.masks={0.125f,0.375f,0.5f};
          const auto old_p=c.positions;
          const auto old_n=c.normals;
          const auto old_m=c.masks;
          const CCGUpdateChannels ch{bool(flags&1),bool(flags&2),bool(flags&4)};
          SeamWrites w;
          if (mode==0) average_grid_element(c,0,1,&w,ch);
          else if (mode==1) {
            GridElementAccumulator a;
            element_accumulator_init(a);
            for (int i=0;i<3;++i) element_accumulator_add(a,c,i,ch);
            element_accumulator_mul_fl(a,1.f/3.f,ch);
            for (int i=0;i<3;++i) element_accumulator_copy(c,i,a,&w,ch);
          } else average_grid_element(c,0,0,&w,ch);
          int p_changes=0,m_changes=0;
          for (int i=0;i<3;++i) {
            if (!bits_equal(c.positions[i],old_p[i])) ++p_changes;
            if (!ch.positions) assert(bits_equal(c.positions[i],old_p[i]));
            if (!c.normals.empty() && !ch.normals)
              assert(bits_equal(c.normals[i],old_n[i]));
            if (!c.masks.empty()) {
              if (!bits_equal(c.masks[i],old_m[i])) ++m_changes;
              if (!ch.masks) assert(bits_equal(c.masks[i],old_m[i]));
            }
          }
          assert(w.positions==p_changes && w.masks==m_changes);
          assert(c.sculpt_journal_baseline.events.positions==p_changes);
          assert(c.sculpt_journal_baseline.events.masks==m_changes);
          if (!ch.positions) assert(c.leases==0 && c.captures==0);
          if (ch.positions && mode!=2) {
            assert(p_changes>0 && c.leases>0);
            assert(c.captures==(shadow?p_changes:0));
            assert(c.positions[0][2]==(mode==0?6.f:8.f));
            assert(bits_equal(c.positions[0],c.positions[1]));
          }
          if (ch.normals && !c.normals.empty() && mode!=2) {
            assert(c.normals[0][0]==(mode==0?2.f:4.f));
            assert(bits_equal(c.normals[0],c.normals[1]));
          }
          if (ch.masks && !c.masks.empty() && mode!=2) {
            assert(c.masks[0]==(mode==0?0.25f:1.f/3.f));
            assert(bits_equal(c.masks[0],c.masks[1]));
          }
        }
      }
    }
  }
  constexpr auto legacy=CCGUpdateChannels::legacy(false);
  static_assert(legacy.positions && legacy.normals && !legacy.masks);
  constexpr auto normals=CCGUpdateChannels::normals_only();
  static_assert(!normals.positions && normals.normals && !normals.masks);
  constexpr auto mask=CCGUpdateChannels::masks_only();
  static_assert(!mask.positions && !mask.normals && mask.masks);
}
"""


class ChannelTests(unittest.TestCase):
    def test_actual_pair_and_accumulator_kernels(self):
        header = HEADER.read_text(encoding="utf-8")
        policy = header[header.index("struct CCGUpdateChannels {"):]
        policy = policy[:policy.index("\n};") + 3]
        kernel = KERNEL.read_text(encoding="utf-8")
        source = kernel[kernel.index("static void average_grid_element_value_v3("):
                        kernel.index("static void subdiv_ccg_average_inner_face_grids(",
                                     kernel.index("static void average_grid_element_value_v3("))]
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "channels.cc"
            exe = Path(directory) / ("channels.exe" if os.name == "nt" else "channels")
            cpp.write_text(PRELUDE + policy + "\n" + source + MAIN, encoding="utf-8")
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-O2",
                            "-Wall", "-Wextra", "-Werror", "-fno-fast-math", "-ffp-contract=off", str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_dispatch_preserves_legacy_routes(self):
        cpp = KERNEL.read_text(encoding="utf-8")
        for name in ("recalc_normals", "update_normals", "average_grids", "average_stitch_faces"):
            self.assertRegex(cpp, rf"BKE_subdiv_ccg_{name}\([^;]*?CCGUpdateChannels::legacy\(update_masks\)\);")
        pbvh = (KERNEL.parent / "pbvh.cc").read_text(encoding="utf-8")
        self.assertIn('std::getenv("BLENDER_SCULPT_REDO_NORMALS_ONLY_B5")', pbvh)
        self.assertIn("CCGUpdateChannels::normals_only()", pbvh)
        self.assertIn("!ss.cache && !ss.filter_cache && !ss.expand_cache", pbvh)
        self.assertIn("!subdiv_ccg.dirty.coords && !subdiv_ccg.dirty.hidden && !subdiv_ccg.dirty.masks", pbvh)
        self.assertIn('std::getenv("BLENDER_SCULPT_MASK_ONLY_STITCH_B5")', cpp)


if __name__ == "__main__":
    unittest.main()
