#pragma once

// TO rebuild, stage 6a.3 (docs/design/to-rebuild/stages/stage-6-generative.md,
// section 2, "shapes first", his decision of 2026-11-28): the numbered, saved
// recipe each shape starts from, the overlap between two shapes, and the
// "the same as shape k" rule. STANDALONE: nothing in the run path calls it yet.
//
// RECIPES. Id 1 is always the solid start (today's ceiling). From id 2 on, one of
// two families, both measured (plan section 2, settings):
//  HolePattern: the solid start with ball-shaped holes on a cubic lattice in mm,
//    anchored at the DESIGN BOX's minimum corner. The rule depends only on the
//    box and the voxel size, never on a part: n = 3 holes along the box's
//    shortest side for ids 2 and 3, 4 for ids 4 and 5, and so on; period
//    S = shortest side / n; hole diameter D = 0.6 S. Even ids put the hole
//    centres in the middle of each lattice cell, odd ids on the cell corners
//    (staggered). If D would be under 2 voxels, n drops until it is not (a hole
//    under 2 voxels is not a hole the solver can see); n is saved as used.
//  KeepAway: the solid start, plus one constraint in the run: the overlap with
//    each earlier shape at most `keep_away_limit` (Wang et al. 2018's diversity
//    constraint, shown only in 2D, so new ground in 3D).
// Same recipe, same grid: the same start, bit for bit (no randomness anywhere).
//
// OVERLAP of shape a with shape b, over the ACTIVE voxels only (frozen voxels are
// the same in every shape and would only inflate it): the product form of
// intersection over union, sum a b / sum (a + b - a b). For crisp 0 / 1 fills it
// IS intersection over union; for fractional fills it is smooth, so the
// KeepAway constraint can carry its gradient (d/da_e = (b_e U - S (1 - b_e)) / U^2).
// Two shapes at overlap >= 0.9 count as the same (plan section 2): the later one
// is reported as "the same as shape k" and not shown.

#include <string>
#include <vector>

#include "topopt/mesh.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

enum class ShapeRecipeKind { Solid, HolePattern, KeepAway };

struct ShapeRecipe {
  int id = 1;
  ShapeRecipeKind kind = ShapeRecipeKind::Solid;
  Vec3 box_min, box_max;          // the design box, mm
  int holes_per_short_side = 0;   // HolePattern: n as used
  double period_mm = 0.0;         // HolePattern: S
  double hole_diameter_mm = 0.0;  // HolePattern: D
  bool staggered = false;         // HolePattern: centres on cell corners
  double keep_away_limit = 0.0;   // KeepAway: the largest overlap allowed
};

inline constexpr double kSameShapeOverlap = 0.9;
inline constexpr double kKeepAwayLimit = 0.8;

// The recipe with this id. `family` chooses HolePattern or KeepAway for ids >= 2
// (id 1 is Solid whatever the family). Throws std::invalid_argument on id < 1, an
// empty box or voxel_mm <= 0.
ShapeRecipe shape_recipe(int id, ShapeRecipeKind family, const Vec3& box_min,
                         const Vec3& box_max, double voxel_mm);

// One line of JSON, fixed key order and fixed number format: saved with the shape
// so a run can be repeated exactly.
std::string shape_recipe_json(const ShapeRecipe& r);

// The start fill, one value per voxel: 1 on Active voxels outside the holes, 0
// inside them; FrozenSolid 1; FrozenVoid and Empty 0. Voxel centres are measured
// from grid.origin in mm. Throws std::invalid_argument when mask.size() differs
// from grid.voxel_count().
std::vector<double> shape_recipe_start(const VoxelGrid& grid, const DesignMask& mask,
                                       const ShapeRecipe& r);

struct ShapeOverlap {
  double value = 0.0;           // 0 (nothing shared) to 1 (the same)
  std::vector<double> d_value;  // d value / d a_e (0 off the Active set); empty
                                // unless asked for
};

ShapeOverlap shape_overlap(const std::vector<double>& a, const std::vector<double>& b,
                           const DesignMask& mask, bool with_gradient = false);

struct SameShape {
  int same_as = -1;               // index into `earlier`, or -1 when it is new
  double overlap_max = 0.0;
  std::vector<double> overlaps;   // with each earlier shape, in order
};

// The first earlier shape the candidate overlaps at or above `threshold`.
SameShape same_shape_as(const std::vector<std::vector<double>>& earlier,
                        const std::vector<double>& candidate, const DesignMask& mask,
                        double threshold = kSameShapeOverlap);

}  // namespace topopt
