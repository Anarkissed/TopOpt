// shape_recipe.cpp -- TO rebuild stage 6a.3: shape recipes, overlap, "the same as
// shape k". See topopt/shape_recipe.hpp.

#include "topopt/shape_recipe.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace topopt {

ShapeRecipe shape_recipe(int id, ShapeRecipeKind family, const Vec3& box_min,
                         const Vec3& box_max, double voxel_mm) {
  if (id < 1) throw std::invalid_argument("shape_recipe: id must be >= 1");
  if (!(voxel_mm > 0.0)) throw std::invalid_argument("shape_recipe: voxel_mm must be > 0");
  const double sx = box_max.x - box_min.x, sy = box_max.y - box_min.y, sz = box_max.z - box_min.z;
  if (!(sx > 0.0 && sy > 0.0 && sz > 0.0))
    throw std::invalid_argument("shape_recipe: empty design box");
  ShapeRecipe r;
  r.id = id;
  r.box_min = box_min;
  r.box_max = box_max;
  if (id == 1) {
    r.kind = ShapeRecipeKind::Solid;
    return r;
  }
  if (family == ShapeRecipeKind::KeepAway) {
    r.kind = ShapeRecipeKind::KeepAway;
    r.keep_away_limit = kKeepAwayLimit;
    return r;
  }
  r.kind = ShapeRecipeKind::HolePattern;
  const double shortest = std::min(sx, std::min(sy, sz));
  int n = 3 + (id - 2) / 2;
  while (n > 1 && 0.6 * shortest / n < 2.0 * voxel_mm) --n;
  r.holes_per_short_side = n;
  r.period_mm = shortest / n;
  r.hole_diameter_mm = 0.6 * r.period_mm;
  r.staggered = (id % 2) == 1;
  return r;
}

std::string shape_recipe_json(const ShapeRecipe& r) {
  const char* kind = r.kind == ShapeRecipeKind::Solid       ? "solid"
                     : r.kind == ShapeRecipeKind::HolePattern ? "holes"
                                                              : "keep_away";
  char buf[512];
  std::snprintf(buf, sizeof buf,
                "{\"id\":%d,\"kind\":\"%s\",\"box_min_mm\":[%.9g,%.9g,%.9g],"
                "\"box_max_mm\":[%.9g,%.9g,%.9g],\"holes_per_short_side\":%d,"
                "\"period_mm\":%.9g,\"hole_diameter_mm\":%.9g,\"staggered\":%s,"
                "\"keep_away_limit\":%.9g}",
                r.id, kind, r.box_min.x, r.box_min.y, r.box_min.z, r.box_max.x, r.box_max.y,
                r.box_max.z, r.holes_per_short_side, r.period_mm, r.hole_diameter_mm,
                r.staggered ? "true" : "false", r.keep_away_limit);
  return buf;
}

std::vector<double> shape_recipe_start(const VoxelGrid& grid, const DesignMask& mask,
                                       const ShapeRecipe& r) {
  const std::size_t N = grid.voxel_count();
  if (mask.size() != N) throw std::invalid_argument("shape_recipe_start: mask size != voxel_count");
  std::vector<double> fill(N, 0.0);
  const double h = grid.spacing;
  const double rad2 = 0.25 * r.hole_diameter_mm * r.hole_diameter_mm;
  // Distance along one axis from x to the nearest hole centre of the lattice.
  auto axis_gap = [&](double x, double lo) {
    const double t = (x - lo) / r.period_mm;
    const double nearest = r.staggered ? std::round(t) : std::floor(t) + 0.5;
    return (t - nearest) * r.period_mm;
  };
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        const std::size_t e = grid.index(i, j, k);
        if (!grid.solid(i, j, k) || mask[e] == MaskValue::FrozenVoid) continue;
        fill[e] = 1.0;
        if (mask[e] != MaskValue::Active || r.kind != ShapeRecipeKind::HolePattern) continue;
        const double x = grid.origin.x + h * (i + 0.5);
        const double y = grid.origin.y + h * (j + 0.5);
        const double z = grid.origin.z + h * (k + 0.5);
        if (x < r.box_min.x || x > r.box_max.x || y < r.box_min.y || y > r.box_max.y ||
            z < r.box_min.z || z > r.box_max.z)
          continue;
        const double gx = axis_gap(x, r.box_min.x), gy = axis_gap(y, r.box_min.y),
                     gz = axis_gap(z, r.box_min.z);
        if (gx * gx + gy * gy + gz * gz <= rad2) fill[e] = 0.0;
      }
  return fill;
}

ShapeOverlap shape_overlap(const std::vector<double>& a, const std::vector<double>& b,
                           const DesignMask& mask, bool with_gradient) {
  const std::size_t N = mask.size();
  if (a.size() != N || b.size() != N) throw std::invalid_argument("shape_overlap: size mismatch");
  double S = 0.0, U = 0.0;
  for (std::size_t e = 0; e < N; ++e) {
    if (mask[e] != MaskValue::Active) continue;
    S += a[e] * b[e];
    U += a[e] + b[e] - a[e] * b[e];
  }
  ShapeOverlap out;
  out.value = U > 0.0 ? S / U : 1.0;  // two empty design regions are the same
  if (!with_gradient) return out;
  out.d_value.assign(N, 0.0);
  if (!(U > 0.0)) return out;
  for (std::size_t e = 0; e < N; ++e)
    if (mask[e] == MaskValue::Active) out.d_value[e] = (b[e] * U - S * (1.0 - b[e])) / (U * U);
  return out;
}

SameShape same_shape_as(const std::vector<std::vector<double>>& earlier,
                        const std::vector<double>& candidate, const DesignMask& mask,
                        double threshold) {
  SameShape out;
  for (std::size_t s = 0; s < earlier.size(); ++s) {
    const double v = shape_overlap(candidate, earlier[s], mask).value;
    out.overlaps.push_back(v);
    out.overlap_max = std::max(out.overlap_max, v);
    if (out.same_as < 0 && v >= threshold) out.same_as = static_cast<int>(s);
  }
  return out;
}

}  // namespace topopt
