// STAGE 7 STEP 8 FIX (2), "a test that reaches it" (the reviewer, 12-10): the check's solve again without its
// hinges (hinge_retry.hpp), driven through the real fixed-design solve (analyze_fixed_design), on a beam clamped at
// one end and pulled down at the other.
//   1. The beam alone: the solve converges and is never touched (one solve, nothing tried).
//   2. The beam with one cube joined to it only at a corner (a hinge) and a small share of the end load on that
//      cube: the first solve does not converge (the cube turns freely), the retry takes the cube out of the solve,
//      moves its load to the nearest loaded node joined by a face, and reads the beam (within 10 % of case 1: the
//      load is 26 units, not 25).
//   3. The same cube with half of the load on it: more than its share, so no second solve and no reading.
// Under a few seconds.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "topopt/analyze.hpp"
#include "topopt/fea.hpp"
#include "topopt/hinge_retry.hpp"
#include "topopt/materials.hpp"
#include "topopt/simp.hpp"

using topopt::DirichletBC;
using topopt::FixedDesignAnalysis;
using topopt::NodalLoad;
using topopt::StressView;
using topopt::Vec3;
using topopt::VoxelGrid;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
  std::printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++failures;
}

constexpr int kNx = 18, kNy = 6, kNz = 6;      // the grid
constexpr int kBx = 16, kBy = 4, kBz = 4;      // the beam: i < 16, j < 4, k < 4
constexpr double kVoxel = 1.0;                 // mm

struct Case {
  VoxelGrid g;
  std::vector<double> density;
  std::vector<DirichletBC> bcs;
  std::vector<NodalLoad> loads;
  double solid = 0.0;
};

Case make(bool hinge, int hinge_loads, bool end_face_loads) {
  Case c;
  c.g.nx = kNx;
  c.g.ny = kNy;
  c.g.nz = kNz;
  c.g.spacing = kVoxel;
  c.g.origin = Vec3{0.0, 0.0, 0.0};
  c.g.tags.assign(static_cast<std::size_t>(kNx) * kNy * kNz, topopt::VoxelTag::Empty);
  for (int k = 0; k < kBz; ++k)
    for (int j = 0; j < kBy; ++j)
      for (int i = 0; i < kBx; ++i) c.g.tags[c.g.index(i, j, k)] = topopt::VoxelTag::Interior;
  // The hinge: the cube at (16, 4, 4) meets the beam's last cube (15, 3, 3) only at the node (16, 4, 4).
  if (hinge) c.g.tags[c.g.index(kBx, kBy, kBz)] = topopt::VoxelTag::Interior;
  c.density.assign(c.g.tags.size(), 0.0);
  for (std::size_t e = 0; e < c.g.tags.size(); ++e)
    if (c.g.tags[e] != topopt::VoxelTag::Empty) {
      c.density[e] = 1.0;
      c.solid += 1.0;
    }
  // Clamped at x = 0.
  for (int k = 0; k <= kBz; ++k)
    for (int j = 0; j <= kBy; ++j)
      for (int d = 0; d < 3; ++d) c.bcs.push_back({topopt::fea_node_index(c.g, 0, j, k), d, 0.0});
  // One load group: 1 N down on each node of the beam's end face (25 nodes), then on the cube's far node.
  if (end_face_loads) {
    for (int k = 0; k <= kBz; ++k)
      for (int j = 0; j <= kBy; ++j) c.loads.push_back({topopt::fea_node_index(c.g, kBx, j, k), 2, -1.0});
  } else {
    c.loads.push_back({topopt::fea_node_index(c.g, kBx, 0, 0), 2, -1.0});
  }
  for (int n = 0; n < hinge_loads; ++n)
    c.loads.push_back({topopt::fea_node_index(c.g, kBx + 1, kBy + 1, kBz + 1), 2, -1.0});
  return c;
}

struct Run {
  FixedDesignAnalysis fa;
  topopt::HingeRetry hr;
  int solves = 0;
  long long view_cubes = -1;  // the second solve's cubes (the view's)
};

Run run(const Case& c) {
  topopt::Material m;
  m.youngs_modulus_mpa = 3500.0;
  m.yield_strength_mpa = 55.0;
  m.density_g_cm3 = 1.24;
  m.z_knockdown = 1.0;
  m.poisson = 0.33;
  m.family = "fdm";
  topopt::SimpParams params;
  params.youngs_modulus = m.youngs_modulus_mpa;
  params.poisson = m.poisson;
  params.penalty = 3.0;
  const topopt::KnockdownSpec knockdown;
  Run r;
  auto solve = [&](const StressView* view, const std::vector<NodalLoad>& l) {
    ++r.solves;
    if (view != nullptr) {
      r.view_cubes = 0;
      for (const auto t : view->grid.tags) r.view_cubes += t != topopt::VoxelTag::Empty ? 1 : 0;
    }
    return topopt::analyze_fixed_design(c.g, params, c.density, c.bcs, l, m, Vec3{0.0, 0.0, 1.0}, 1e-8, 4000,
                                        topopt::SolverKind::MultigridCG_Matfree, 0.0, knockdown, true, c.solid,
                                        nullptr, false, false, false, 0.5, false, nullptr, view);
  };
  r.fa = topopt::certify_with_hinge_retry(c.g, c.density, c.bcs, c.loads, {c.loads.size()}, {0}, solve, &r.hr);
  return r;
}

bool read(const FixedDesignAnalysis& fa) {
  return !fa.non_convergent && fa.max_von_mises > 0.0 && std::isfinite(fa.max_von_mises);
}

}  // namespace

int main() {
  std::printf("1. the beam alone\n");
  const Run a = run(make(false, 0, true));
  check(a.solves == 1 && !a.hr.tried, "one solve, nothing tried");
  check(read(a.fa), "a reading");
  std::printf("     peak %.4f MPa, margin %.3f\n", a.fa.max_von_mises, a.fa.margin_effective);

  std::printf("2. a cube joined at a corner, 1 of 26 units of the load on it\n");
  const Run b = run(make(true, 1, true));
  check(b.hr.tried, "the first solve did not converge, and the hinge was found (the retry is reached)");
  check(b.hr.out_cubes == 1 && b.view_cubes == kBx * kBy * kBz, "one cube out of the second solve, the beam in it");
  check(b.hr.moved && !b.hr.rejected && std::fabs(b.hr.moved_share - 1.0 / 26.0) < 1e-9,
        "its load moved (1/26 of the group's force)");
  check(b.solves == 2 && read(b.fa), "solved again: a reading");
  const double ratio = a.fa.max_von_mises > 0.0 ? b.fa.max_von_mises / a.fa.max_von_mises : 0.0;
  std::printf("     peak %.4f MPa (%.3f x the beam alone's), margin %.3f\n", b.fa.max_von_mises, ratio,
              b.fa.margin_effective);
  check(ratio > 0.95 && ratio < 1.10, "the beam's reading (within 10 % of case 1)");

  std::printf("3. the same cube with half of the load on it\n");
  const Run c = run(make(true, 1, false));
  check(c.hr.tried && c.hr.rejected && c.solves == 1, "more than its share: no second solve");
  check(c.fa.non_convergent, "no reading");
  std::printf("%s (%d failing)\n", failures == 0 ? "ALL PASS" : "FAILED", failures);
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
