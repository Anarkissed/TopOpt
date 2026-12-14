#pragma once

// TO rebuild, stage 6 (docs/design/to-rebuild/stages/stage-6-generative.md,
// sections 2 and 5): "continue from a finished design". One saved state serves
// both the carry-on of "shapes first" (the picked shape on to the lighter levels)
// and 6b, "keep going finer" (the same design on a finer grid). STANDALONE: a
// format and two functions; nothing in the run path writes or reads it yet.
//
// WHAT IS SAVED: which shape and level it is (with the recipe's saved line); the
// grid it was finished on; the design FUNCTION (the basis kind, the knot lattice
// in voxels of that grid, the coefficients), which is what lets a finer grid
// re-evaluate the same design; the fill on the finished grid (the fallback a
// resample needs, and the input of the overlap rule); the loop's normalisation
// factor per constraint (Le's c), so a carry-on starts where it stopped. The
// lattice is copied as plain numbers, NOT as the optimiser's own struct, so the
// file does not change when stage 3 rewrites the basis code.
//
// THE FILE ("TOGDS", version 1): the 8 bytes "TOGDSv01"; every field in the
// fixed order of the struct below, little-endian (int32 for ints, IEEE-754
// float64 for doubles, uint32 length + bytes for strings, uint64 count + values
// for arrays); then the 64-bit FNV-1a hash of every byte before it. The same
// state always gives the same bytes. It is written to "<path>.tmp" and renamed
// into place, so a reader never sees half a file. A wrong magic, version,
// length or hash is refused with a plain reason; nothing is guessed.

#include <cstdint>
#include <string>
#include <vector>

#include "topopt/mesh.hpp"

namespace topopt {

struct DesignStateLattice {
  double dx = 0.0, dy = 0.0, dz = 0.0;  // knot spacing, voxels of the saved grid
  std::int32_t mx = 0, my = 0, mz = 0;  // knot counts
  std::int32_t padx = 0, pady = 0, padz = 0;
  double rx = 0.0, ry = 0.0, rz = 0.0;  // support radii, voxels
};

struct DesignState {
  // which design
  std::int32_t shape_id = 1;
  std::int32_t level_index = 0;  // 0 = the sturdiest level (M + 0.5), 1, 2 = lighter
  double target_margin = 0.0;    // the level's margin, e.g. 2.0
  std::string recipe_json;       // shape_recipe_json of its recipe
  // the grid it was finished on
  std::int32_t nx = 0, ny = 0, nz = 0;
  double spacing_mm = 0.0;
  Vec3 origin;
  // the design function
  std::string basis;  // "wendland" or "gaussian"
  DesignStateLattice lattice;
  std::vector<double> alpha;  // lattice.count() coefficients
  // the fill on the saved grid (nx * ny * nz, or empty)
  std::vector<double> fill;
  // the loop's normalisation factor per constraint
  std::vector<double> normalisation;
};

// Write `s` to `path`. On failure returns false and says why in `error`.
bool design_state_save(const std::string& path, const DesignState& s, std::string* error);

// Read `path` into `s`. On failure returns false, says why in `error` and leaves
// `s` unchanged.
bool design_state_load(const std::string& path, DesignState* s, std::string* error);

}  // namespace topopt
