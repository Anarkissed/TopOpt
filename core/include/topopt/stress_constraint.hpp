#pragma once

// TO rebuild, stage 6a.1 (docs/design/to-rebuild/stages/stage-6-generative.md,
// section 2): the strength check the optimiser holds while it removes plastic,
// and its sensitivity. STANDALONE: nothing in the run path calls it yet (the loop's
// constraint hook, plan section 4.2, is the stage 3 helper's file). Stage 7 step 10
// removed the old Generative search that called it (TOPOPT_GENERATIVE); it stays as the
// stage 7 strength limit's base (stage-7-app-plan.md, section C).
//
// THE READING, per voxel e of the watched set (the voxels the stage 1 stop rule
// watches: the design's own stress, not a load's or an anchor's voxels):
//   v_e = von Mises of the SOLID-material centroid stress D0 B u_e
//   r_e = fill_e^q * v_e                       (relaxed: vanishing material
//                                                shows no false peak; Le 2010)
//   a_e = sum_j A_ej r_j                       (optional linear average, e.g. the
//                                                stage 2 size form over the
//                                                material length; identity if none)
//   s_e = scale_e * a_e                        (optional fixed factor per voxel,
//                                                e.g. ledger A-06's bending ratio on
//                                                thin members; 1 if none)
// THE AGGREGATE (Kennedy & Hicken 2015, the induced power form; mesh independent,
// unlike the plain p-norm of the old SIMP copy, simp.cpp):
//   G = sum_e w s_e^(P+1) / sum_e w s_e^P,   w = voxel volume
// G <= max s_e, and G -> max s_e as P grows. The loop scales it to the true peak
// with Le 2010's normalisation (eq. 10, below) and holds
//   g = c G / sigma_lim - 1 <= 0.
// THE SENSITIVITY dG/dfill_e: the explicit part through fill^q, plus the adjoint
// part through u: ONE extra solve K lambda = dG/du on the same stiffness, then
// -p fill^(p-1) E0 lambda_e^T K0 u_e (loads held fixed).
//
// THE MOVEMENT LIMIT (his decision 3 of 2026-11-21): the load-weighted movement
// of the loaded face along the push, d = f . u / |sum f|. For a load spread
// evenly over a face this is the face's mean movement along the load. It is the
// compliance over the load, so it needs NO extra solve: dd/dfill_e =
// -(1/|sum f|) p fill^(p-1) E0 u_e^T K0 u_e.
//
// NOT INCLUDED (stated): design-dependent loads (self-weight: df/dfill would add
// lambda . df/dfill); the sensitivity of `scale` and of the average's support
// (both are held fixed between the loop's re-reads, as Le holds c); stiffness
// laws other than SIMP's fill^p E0 (the lattice tensor path); compression- and
// tension-different strength (Drucker-Prager, Bruggi & Duysinx 2012).

#include <cstddef>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/simp.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

// A fixed linear average a = A r over voxels, rows in CSR form (row e lists the
// voxels j it reads and their weights). Rows must exist for every watched voxel.
struct VoxelAverage {
  std::vector<std::size_t> row_start;  // size voxel_count + 1
  std::vector<std::size_t> col;        // voxel index j
  std::vector<double> weight;          // A_ej
};

struct StressConstraintOptions {
  double p = 8.0;  // induced-power exponent P (Holmberg 2013; Le 2010: 6 to 8)
  double q = 0.5;  // relaxation exponent, in (0, SimpParams::penalty)
  const VoxelAverage* average = nullptr;     // none = identity
  const std::vector<double>* scale = nullptr;  // none = 1 everywhere
  // Voxels whose fill is under this are not read (their stress does not enter G).
  // 0 = every watched voxel. On a level-set loop the cut voxels ARE the surface,
  // and the relaxation's explicit term there says "thin the surface and the stress
  // falls"; reading only voxels at least half full keeps that term out of the band.
  double read_min_fill = 0.0;
  double cg_tolerance = 1e-10;
  int cg_max_iterations = 0;  // 0 = the solver's default
};

struct StrengthAggregate {
  double value = 0.0;        // G
  double max_reading = 0.0;  // max s_e over the watched set
  std::size_t watched = 0;   // watched solid voxels with a reading
  std::vector<double> reading;  // s_e per voxel (0 where not read)
  std::vector<double> d_value;  // dG/dfill per voxel (0 off the solid set); empty
                                // when the sensitivity was not asked for
  CgInfo adjoint_cg;
};

// Per-voxel penalised modulus fill^p E0 (fill clamped to [density_min, 1]),
// 0 on Empty voxels: the graded solver input of the primal and adjoint solves.
std::vector<double> stress_constraint_moduli(const VoxelGrid& grid, const SimpParams& params,
                                             const std::vector<double>& fill);

// The aggregate G of the reading above, and (when `with_sensitivity`) dG/dfill by
// one adjoint solve. `u` is the primal solution on stress_constraint_moduli(fill);
// `watched` is one flag per voxel (non-zero = summed). Throws std::invalid_argument
// on size mismatches or q outside (0, penalty) or P <= 0.
StrengthAggregate stress_aggregate(const VoxelGrid& grid, const SimpParams& params,
                                 const std::vector<double>& fill, const FeaSolution& u,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<char>& watched,
                                 const StressConstraintOptions& options,
                                 bool with_sensitivity = true);

struct LoadedMovement {
  double value = 0.0;           // f . u / |sum f|, model units
  std::vector<double> d_value;  // dd/dfill per voxel
};

LoadedMovement loaded_movement(const VoxelGrid& grid, const SimpParams& params,
                               const std::vector<double>& fill, const FeaSolution& u,
                               const std::vector<NodalLoad>& loads);

// Le 2010 eq. (10): c_I = alpha (max / G) + (1 - alpha) c_(I-1), alpha = 1 unless
// c is oscillating (its last two changes have opposite signs), then `damping`.
struct StressNormalisation {
  double c = 1.0;
  double last_change = 0.0;
  int updates = 0;
};
double stress_normalisation_update(StressNormalisation& n, double max_reading,
                                   double aggregate, double damping = 0.5);

// The constraint value g = c G / sigma_lim - 1 (feasible when <= 0).
inline double stress_constraint_value(double c, double aggregate, double sigma_lim) {
  return c * aggregate / sigma_lim - 1.0;
}

// Ledger A-06 (stage 2 report, section 3): the one-voxel reading over the true
// surface stress of a member in bending, by voxels through: 2 -> 0.33, 3 -> 0.56,
// 4 -> 0.68, 6 -> 0.80, 8 -> 0.85, 12 -> 0.91, 16 -> 0.93. The returned factor is
// 1 / ratio, linear between rows, the 2-voxel value below 2 and 1 above 16. A
// conservative interim (plan section 2, "Thin members in bending", option 2):
// right for bending, too high (heavier, never weaker) for an axial member.
double a06_bending_factor(double voxels_through);

}  // namespace topopt
