/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "exact_cpu_controls.hh"
#include <cassert>
#include <vector>
#include <algorithm>
using blender::opensubdiv::ExactCpuControls;
int main()
{
  ExactCpuControls a, b;
  std::vector<float> aa(300, -1), bb(300, -2), input(300, 1);
  int writes = 0, uploaded = 0;
  auto apply = [&](ExactCpuControls &c, std::vector<float> &buf, int start, int n) {
    c.update(input.data() + start * 3, start, n, 100, 3,
      [&]() { return buf.data(); },
      [&](const float *v, int pos, int count) {
        ++writes; uploaded += count; std::copy_n(v, count * 3, buf.data() + pos * 3);
      });
  };
  apply(a, aa, 0, 100);
  assert(!a.can_skip_refine()); a.mark_refined(true);
  assert(a.can_skip_refine());
  apply(a, aa, 0, 100); assert(writes == 1 && a.can_skip_refine());
  apply(b, bb, 0, 100); assert(writes == 2 && !b.can_skip_refine());
  input[15] = 4; input[18] = 9;
  apply(a, aa, 0, 100);
  assert(writes == 3 && uploaded == 202 && aa == input && !a.can_skip_refine());
  assert(bb != input); apply(b, bb, 0, 100); assert(bb == input);
  b.mark_refined(false); assert(!b.can_skip_refine());
  a.invalidate(); apply(a, aa, 0, 50); a.mark_refined(true); assert(!a.can_skip_refine());
  apply(a, aa, 50, 50); a.mark_refined(true); assert(a.can_skip_refine());
  for (int i = 0; i < 100; i += 2) input[i * 3] += 1;
  int before = uploaded; apply(a, aa, 0, 100);
  assert(uploaded - before == 100 && aa == input);
  /* A retained mutable raw pointer may edit refined bytes at any later time.
   * Neither a complete upload nor a successful refinement restores ownership. */
  a.expose();
  before = uploaded;
  apply(a, aa, 0, 100);
  a.mark_refined(true);
  assert(!a.can_skip_refine());
  apply(a, aa, 0, 100);
  assert(uploaded - before == 200);
  a.invalidate(); apply(a, aa, 0, 100); a.mark_refined(true);
  assert(!a.can_skip_refine());
}
