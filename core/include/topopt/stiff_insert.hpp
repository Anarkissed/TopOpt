// THE BONDED STIFF INSERT: the bracing trial (his yes 12-01, "Go for the quick
// trial of the bracing!"; TOReview's ruling 12-01 03:31Z;
// docs/design/to-rebuild/stages/stage-5-load-point.md, "Bracing"). TRIAL ONLY and
// OFF by default: with TOPOPT_BOND_KEEPOUT unset nothing below is ever active
// and every solve is the one before, bit for bit.
//
// One keep-out box (the 2040 extrusion on his stand) is filled, FOR THE MECHANICS
// ONLY, with a solid of a stiffer material bonded to the part: every Empty voxel
// of a solve's grid whose centre lies in the box (the inclusive test that made
// the keep-out's FrozenVoid voxels, voxelize.cpp point_in_box) becomes an element
// at the insert's modulus, joined to the part through the nodes they share. This
// is done at the matrix-free solver's entry (multigrid.cpp solve_mgcg_matfree), so
// it reaches every solve the run makes: the optimisation (SIMP and PLSM), the
// strength reading, the Generative stress reading and the print-file check.
//
// Everything that is not a solve still sees the box as VOID: the design density,
// the grams, the export, self-weight, the load-path check, and the strength
// VERDICT (analyze.cpp judges voxels of the caller's grid with density > 0.5, and
// the insert voxels are Empty there, so the part is never judged by aluminium).
// The part voxels that touch the insert are reported apart (the bonded-edge
// peak), not hidden.
//
// The modulus: aluminium 6063-T5 (the usual alloy of 2040 extrusions), 68,900
// MPa, the Aluminum Association typical value (Aerospace Metals datasheet
// "Aluminum 6063 T5"; Wikipedia "6063 aluminium alloy"). One Poisson ratio per
// solve: the insert takes the part's (PA12 0.39 against aluminium's 0.33).
//
// Header-only on purpose: the CLI sets it, the solver and the analysis read it.
#pragma once

#include <cstddef>
#include <vector>

#include "topopt/mesh.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

inline constexpr double kAluminium6063T5Mpa = 68900.0;

struct StiffInsert {
  bool on = false;
  int keep_out_index = -1;  // which job keep_outs box
  Vec3 lo;                  // mm, model frame (the box's min)
  Vec3 hi;                  // mm, the box's max
  double youngs_mpa = 0.0;  // the insert's modulus
};

// Process-wide: set once by the CLI before the run's first solve, read after.
inline StiffInsert& stiff_insert_slot() {
  static StiffInsert s;
  return s;
}
inline const StiffInsert& stiff_insert() { return stiff_insert_slot(); }
inline void set_stiff_insert(const StiffInsert& s) { stiff_insert_slot() = s; }

// An insert voxel of `g`: Empty, and its centre inside the box (inclusive).
inline bool stiff_insert_voxel(const VoxelGrid& g, int i, int j, int k) {
  const StiffInsert& s = stiff_insert();
  if (!s.on || g.tags[g.index(i, j, k)] != VoxelTag::Empty) return false;
  const Vec3 c = g.voxel_center(i, j, k);
  return c.x >= s.lo.x && c.x <= s.hi.x && c.y >= s.lo.y && c.y <= s.hi.y &&
         c.z >= s.lo.z && c.z <= s.hi.z;
}

// The insert voxels of `g`, as a grid-indexed 0/1 mask; empty when there are none
// (or the insert is off), so a caller can test `.empty()`.
inline std::vector<char> stiff_insert_mask(const VoxelGrid& g) {
  std::vector<char> m;
  if (!stiff_insert().on) return m;
  std::size_t n = 0;
  std::vector<char> tmp(g.voxel_count(), 0);
  for (int k = 0; k < g.nz; ++k)
    for (int j = 0; j < g.ny; ++j)
      for (int i = 0; i < g.nx; ++i)
        if (stiff_insert_voxel(g, i, j, k)) {
          tmp[g.index(i, j, k)] = 1;
          ++n;
        }
  if (n > 0) m.swap(tmp);
  return m;
}

// The copies one solve is made on: `g2` / `e2` (and `a2` when `active` is given)
// with the insert voxels made Interior at the insert's modulus (and active).
// `ey` null = a uniform-modulus solve at `uniform_e`. Returns the number of insert
// voxels; 0 = nothing was copied (the insert is off, or this grid holds none).
// The copy has no Empty voxel left in the box, so a solver that calls itself on
// it never copies twice.
inline std::size_t stiff_insert_copy(const VoxelGrid& g, const std::vector<double>* ey,
                                     double uniform_e, const std::vector<char>* active,
                                     VoxelGrid& g2, std::vector<double>& e2,
                                     std::vector<char>& a2) {
  const std::vector<char> ins = stiff_insert_mask(g);
  if (ins.empty()) return 0;
  g2 = g;
  e2 = ey != nullptr ? *ey : std::vector<double>(g.voxel_count(), uniform_e);
  if (active != nullptr) a2 = *active;
  std::size_t n = 0;
  for (std::size_t e = 0; e < ins.size(); ++e) {
    if (!ins[e]) continue;
    g2.tags[e] = VoxelTag::Interior;
    e2[e] = stiff_insert().youngs_mpa;
    if (active != nullptr) a2[e] = 1;
    ++n;
  }
  return n;
}

}  // namespace topopt
