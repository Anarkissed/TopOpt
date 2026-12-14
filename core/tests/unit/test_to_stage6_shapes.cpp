// test_to_stage6_shapes -- TO rebuild stage 6a.3, first half (plan section 2,
// "shapes first"): recipes are numbered and repeatable, holes touch only Active
// voxels, the hole rule follows the box and the voxel size only, the overlap is 1
// for a shape with itself and its gradient matches finite differences, and the
// "the same as shape k" rule fires at 0.9. Milliseconds.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "topopt/shape_recipe.hpp"

using namespace topopt;

static int g_fail = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_fail;
}

int main() {
  const int NX = 40, NY = 20, NZ = 12;  // 20 x 10 x 6 mm at 0.5 mm
  VoxelGrid g;
  g.nx = NX;
  g.ny = NY;
  g.nz = NZ;
  g.spacing = 0.5;
  g.tags.assign(static_cast<std::size_t>(NX * NY * NZ), VoxelTag::Interior);
  const std::size_t N = g.voxel_count();
  DesignMask mask(N, MaskValue::Active);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j) {
      mask[g.index(0, j, k)] = MaskValue::FrozenSolid;  // an anchor pad
      mask[g.index(1, j, k)] = MaskValue::FrozenSolid;
    }
  for (int k = 0; k < NZ; ++k) mask[g.index(20, 10, k)] = MaskValue::FrozenVoid;  // a bolt hole
  const Vec3 lo{0, 0, 0}, hi{20, 10, 6};

  const ShapeRecipe r1 = shape_recipe(1, ShapeRecipeKind::HolePattern, lo, hi, 0.5);
  const ShapeRecipe r2 = shape_recipe(2, ShapeRecipeKind::HolePattern, lo, hi, 0.5);
  const ShapeRecipe r3 = shape_recipe(3, ShapeRecipeKind::HolePattern, lo, hi, 0.5);
  const ShapeRecipe r4 = shape_recipe(4, ShapeRecipeKind::HolePattern, lo, hi, 0.5);
  const ShapeRecipe k2 = shape_recipe(2, ShapeRecipeKind::KeepAway, lo, hi, 0.5);
  check(r1.kind == ShapeRecipeKind::Solid && k2.kind == ShapeRecipeKind::KeepAway &&
            k2.keep_away_limit == kKeepAwayLimit,
        "id 1 is solid in any family; KeepAway carries its limit");
  check(r2.holes_per_short_side == 3 && std::fabs(r2.period_mm - 2.0) < 1e-12 &&
            std::fabs(r2.hole_diameter_mm - 1.2) < 1e-12 && !r2.staggered && r3.staggered,
        "id 2: 3 holes along the 6 mm side, period 2 mm, diameter 1.2 mm; id 3 staggered");
  check(r4.holes_per_short_side == 3,
        "id 4: 4 holes would be 0.9 mm (under 2 voxels), so it drops to 3");

  const std::vector<double> s1 = shape_recipe_start(g, mask, r1);
  const std::vector<double> s2 = shape_recipe_start(g, mask, r2);
  const std::vector<double> s2b = shape_recipe_start(g, mask, r2);
  const std::vector<double> s3 = shape_recipe_start(g, mask, r3);
  check(std::memcmp(s2.data(), s2b.data(), N * sizeof(double)) == 0 &&
            shape_recipe_json(r2) == shape_recipe_json(shape_recipe(2, ShapeRecipeKind::HolePattern, lo, hi, 0.5)),
        "the same recipe gives the same start and the same saved line, bit for bit");

  std::size_t holes2 = 0, frozen_ok = 0, frozen = 0;
  for (std::size_t e = 0; e < N; ++e) {
    if (mask[e] == MaskValue::Active && s2[e] == 0.0) ++holes2;
    if (mask[e] != MaskValue::Active) {
      ++frozen;
      if (s2[e] == (mask[e] == MaskValue::FrozenSolid ? 1.0 : 0.0) && s3[e] == s2[e]) ++frozen_ok;
    }
  }
  char line[200];
  std::snprintf(line, sizeof line, "holes cut %zu Active voxels; all %zu frozen voxels untouched", holes2, frozen);
  check(holes2 > 0 && frozen_ok == frozen, line);

  // Overlap.
  const double o11 = shape_overlap(s1, s1, mask).value;
  const double o12 = shape_overlap(s1, s2, mask).value;
  const double o23 = shape_overlap(s2, s3, mask).value;
  std::snprintf(line, sizeof line, "overlap: itself %.6f, solid vs id 2 %.4f, id 2 vs id 3 %.4f", o11, o12, o23);
  check(o11 == 1.0 && o12 < 1.0 && o23 < o12, line);

  std::vector<double> near = s1;  // the solid start with every 25th Active voxel removed: overlap 0.96
  std::size_t c = 0;
  for (std::size_t e = 0; e < N; ++e)
    if (mask[e] == MaskValue::Active && (c++ % 25) == 0) near[e] = 0.0;
  const SameShape same = same_shape_as({s2, s1}, near, mask);
  const SameShape fresh = same_shape_as({s2}, s3, mask);
  std::snprintf(line, sizeof line, "the same as shape k: near-solid -> shape %d at %.4f; id 3 vs id 2 -> %d",
                same.same_as + 1, same.overlap_max, fresh.same_as);
  check(same.same_as == 1 && same.overlap_max >= kSameShapeOverlap && fresh.same_as == -1, line);

  // The KeepAway gradient on fractional fills.
  std::vector<double> a(N), b(N);
  unsigned long long st = 777;
  for (std::size_t e = 0; e < N; ++e) {
    st = st * 6364136223846793005ULL + 1442695040888963407ULL;
    a[e] = 0.05 + 0.9 * static_cast<double>((st >> 11) % 100003ULL) / 100003.0;
    st = st * 6364136223846793005ULL + 1442695040888963407ULL;
    b[e] = 0.05 + 0.9 * static_cast<double>((st >> 11) % 100003ULL) / 100003.0;
  }
  const ShapeOverlap ov = shape_overlap(a, b, mask, true);
  double worst = 0.0;
  for (std::size_t e : {g.index(5, 3, 2), g.index(30, 15, 9), g.index(12, 7, 4)}) {
    const double hh = 1e-6;
    std::vector<double> ap = a, am = a;
    ap[e] += hh;
    am[e] -= hh;
    const double fd = (shape_overlap(ap, b, mask).value - shape_overlap(am, b, mask).value) / (2 * hh);
    worst = std::max(worst, std::fabs(fd - ov.d_value[e]) / std::fabs(fd));
  }
  std::snprintf(line, sizeof line, "overlap gradient vs finite differences: worst rel %.2e", worst);
  check(worst < 1e-6 && ov.d_value[g.index(0, 0, 0)] == 0.0, line);

  std::printf("%s (%d failed)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
  return g_fail == 0 ? 0 : 1;
}
