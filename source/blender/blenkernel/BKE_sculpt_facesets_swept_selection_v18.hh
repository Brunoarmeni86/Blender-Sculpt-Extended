/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace blender::bke::facesets_quad_v18 {

/* Reference screen-space overlap kernel. Caller projects and clips actual
 * tessellated faces, performs PBVH broad phase and depth/visibility/mask
 * tests, and deduplicates hits by logical polygon or quad address.
 * Triangles are geometric coverage only; never independent category IDs. */
struct Point2 {
  double x, y;
};
inline bool valid_point(Point2 p)
{
  /* Bound inputs so squared distances and orientation arithmetic remain
   * finite; actual viewport coordinates are many orders smaller. */
  return std::isfinite(p.x) && std::isfinite(p.y) &&
         std::abs(p.x) <= 1.0e9 && std::abs(p.y) <= 1.0e9;
}
inline double orient(Point2 a, Point2 b, Point2 c)
{
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}
inline bool on_segment(Point2 a, Point2 b, Point2 p)
{
  return orient(a, b, p) == 0 &&
         p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
         p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}
inline bool opposite(double a, double b)
{
  return (a < 0 && b > 0) || (a > 0 && b < 0);
}
inline bool segments_intersect(Point2 a, Point2 b, Point2 c, Point2 d)
{
  const double ab_c = orient(a, b, c), ab_d = orient(a, b, d);
  const double cd_a = orient(c, d, a), cd_b = orient(c, d, b);
  return (opposite(ab_c, ab_d) && opposite(cd_a, cd_b)) ||
         on_segment(a, b, c) || on_segment(a, b, d) ||
         on_segment(c, d, a) || on_segment(c, d, b);
}
inline double point_segment_distance_sq(Point2 p, Point2 a, Point2 b)
{
  const double dx = b.x - a.x, dy = b.y - a.y;
  const double length_sq = dx * dx + dy * dy;
  const double u = length_sq > 0 ?
                       std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) /
                                      length_sq, 0.0, 1.0) :
                       0.0;
  const double x = p.x - a.x - u * dx, y = p.y - a.y - u * dy;
  return x * x + y * y;
}
inline double segment_distance_sq(Point2 a, Point2 b, Point2 c, Point2 d)
{
  if (segments_intersect(a, b, c, d)) { return 0; }
  return std::min({point_segment_distance_sq(a, c, d),
                   point_segment_distance_sq(b, c, d),
                   point_segment_distance_sq(c, a, b),
                   point_segment_distance_sq(d, a, b)});
}
inline bool inside_triangle(Point2 p, const std::array<Point2, 3> &v)
{
  if (orient(v[0], v[1], v[2]) == 0) { return false; }
  const double a = orient(v[0], v[1], p), b = orient(v[1], v[2], p);
  const double c = orient(v[2], v[0], p);
  return (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
}

/* Constant-radius capsule covering the entire segment, including both
 * endpoints. For pressure/radius changes, subdivide into short segments;
 * this reference does not implement a variable-radius sweep. */
inline bool swept_triangle_hit(Point2 a, Point2 b, double radius,
                               const std::array<Point2, 3> &v)
{
  if (!valid_point(a) || !valid_point(b) || !std::isfinite(radius) ||
      radius < 0 || radius > 1.0e9 ||
      !std::all_of(v.begin(), v.end(), valid_point)) {
    return false;
  }
  const double min_x = std::min(a.x, b.x) - radius;
  const double max_x = std::max(a.x, b.x) + radius;
  const double min_y = std::min(a.y, b.y) - radius;
  const double max_y = std::max(a.y, b.y) + radius;
  if (std::all_of(v.begin(), v.end(), [&](Point2 p) { return p.x < min_x; }) ||
      std::all_of(v.begin(), v.end(), [&](Point2 p) { return p.x > max_x; }) ||
      std::all_of(v.begin(), v.end(), [&](Point2 p) { return p.y < min_y; }) ||
      std::all_of(v.begin(), v.end(), [&](Point2 p) { return p.y > max_y; })) {
    return false;
  }
  if (inside_triangle(a, v) || inside_triangle(b, v)) { return true; }
  const double r2 = radius * radius;
  for (int i = 0; i < 3; ++i) {
    if (segment_distance_sq(a, b, v[i], v[(i + 1) % 3]) <= r2) { return true; }
  }
  return false;
}

/* Input triangles must be the same valid tessellation used for the face.
 * A hit on either triangle selects the entire logical quad. */
inline bool swept_quad_hit(Point2 a, Point2 b, double radius,
                           const std::array<Point2, 3> &first,
                           const std::array<Point2, 3> &second)
{
  if (!std::all_of(first.begin(), first.end(), valid_point) ||
      !std::all_of(second.begin(), second.end(), valid_point)) { return false; }
  return swept_triangle_hit(a, b, radius, first) ||
         swept_triangle_hit(a, b, radius, second);
}

/* Coverage and protection are independent. A stroke can cross a cell
 * without touching any corner. Protection is supplied by the caller,
 * never inferred from radial falloff. Unknown protection fails closed. */
enum class QuadProtection { Unknown, Clear, Blocked };

inline bool swept_quad_selected(Point2 a, Point2 b, double radius,
                                const std::array<Point2, 3> &first,
                                const std::array<Point2, 3> &second,
                                const QuadProtection protection)
{
  return protection == QuadProtection::Clear &&
         swept_quad_hit(a, b, radius, first, second);
}

}  // namespace blender::bke::facesets_quad_v18
