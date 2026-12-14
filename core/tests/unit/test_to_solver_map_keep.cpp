// Stage 7 step 10b: THE COARSE MAP KEPT BETWEEN SOLVES (fea.hpp MgMapKeeper, MgMapKeepScope; the plan's speed
// idea 10, his 12-09 "yes"). Test K's stated exception: a kept map is run state, seen only by the solves of the
// scope that installed it. The halved map is kept; on each solve its coarse stiffness is made again for the solve's
// operator exactly as a build makes it (only the level-1 columns a changed cube touches are summed again, from
// zero, in the build's order; the levels below made again), so a solve on it is today's solve, byte for byte.
//
// A graded block (a ripple and a soft band) on the matrix-free multigrid, one thread. Checks:
//   * no scope: nothing is kept; a solve after a keeper's scope has ended gives the bytes it gave before;
//   * a scope that asks for a fresh map: its first solve builds one and gives today's bytes exactly; a second
//     solve in the same scope (another load case, the same stiffness) runs on that map, unchanged, and gives
//     today's bytes too (the kept map IS the map it would build);
//   * a scope that may reuse, on a changed stiffness (the next round): the solve runs on the kept map made again
//     for the new stiffness and gives today's solve, byte for byte;
//   * whole slabs flipped by three orders of magnitude (a skin moving through cubes; a map kept with its old
//     stiffness stalled on the motor mount, 12-09): the same, byte for byte; and a third round after it too;
//   * the same sequence with a new keeper gives the same bytes (the same job twice);
//   * another set of fixed nodes (another kept-DOF set): the kept map is not used, and the solve is today's;
//   * with the switch forced (tests only): the solve still switches as today, the keeper keeps its halved map,
//     and the next solve on it is today's, byte for byte;
//   * CARVE MEMORY B2 (MgMapAsideScope): while the scope lives, a solve outside the keeper's own scope (a probe's)
//     drops the idle kept map before it builds its own, and is today's solve; inside the keeper's scope nothing is
//     set aside; the next round then builds a fresh map and gives today's solve, byte for byte; with the scope gone
//     a solve outside leaves the kept map alone.

#include "topopt/fea.hpp"
#include "topopt/voxel.hpp"

#include "fea/fea_matfree.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

using topopt::CgInfo;
using topopt::DirichletBC;
using topopt::FeaSolution;
using topopt::MgMapKeeper;
using topopt::MgMapAsideScope;
using topopt::MgMapKeepScope;
using topopt::NodalLoad;
using topopt::VoxelGrid;
using topopt::VoxelTag;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                           \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(cond)) {                                                 \
      ++g_failures;                                                \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                              \
  } while (0)

namespace {

constexpr double kTol = 1e-6;

struct Posture {
  int prev_threads = 0;
  bool prev_alg = false, prev_geneo = false, prev_recycling = false;
  Posture() {
    prev_threads = topopt::fea_set_matfree_threads(1);
    prev_alg = topopt::fea_set_mg_algebraic_level1(false);
    prev_geneo = topopt::fea_set_geneo_twolevel(false);
    prev_recycling = topopt::fea_set_krylov_recycling(false);
    topopt::fea_matfree_reset_mg_stagnation_latch();
    topopt::fea_matfree_reset_mg_safe_failures();
    topopt::fea_detail::mg_reset_tuning();
  }
  ~Posture() {
    topopt::fea_detail::mg_reset_tuning();
    topopt::fea_matfree_reset_mg_stagnation_latch();
    topopt::fea_matfree_reset_mg_safe_failures();
    topopt::fea_set_krylov_recycling(prev_recycling);
    topopt::fea_set_geneo_twolevel(prev_geneo);
    topopt::fea_set_mg_algebraic_level1(prev_alg);
    topopt::fea_set_matfree_threads(prev_threads);
  }
};

VoxelGrid make_grid(int nx, int ny, int nz) {
  VoxelGrid g;
  g.nx = nx;
  g.ny = ny;
  g.nz = nz;
  g.spacing = 1.0;
  g.origin = topopt::Vec3{0.0, 0.0, 0.0};
  g.tags.assign(static_cast<std::size_t>(nx) * ny * nz, VoxelTag::Interior);
  return g;
}

// The stiffness of a "round": a ripple and a soft band; `shift` moves the ripple a little (the next round).
std::vector<double> moduli(const VoxelGrid& g, double shift) {
  std::vector<double> E(g.voxel_count());
  const double emin = 1e-3, lr = std::log(1.0 / emin);
  for (int k = 0; k < g.nz; ++k)
    for (int j = 0; j < g.ny; ++j)
      for (int i = 0; i < g.nx; ++i) {
        const double z = (k + 0.5) / g.nz, x = (i + 0.5) / g.nx, y = (j + 0.5) / g.ny;
        double s = 0.55 * z + 0.25 * (0.5 + 0.5 * std::sin(12.0 * x + 3.0 * y + shift)) +
                   0.2 * (0.5 + 0.5 * std::cos(9.0 * z + 5.0 * x));
        if (std::fabs(z - 0.5) < 0.06) s *= 0.15;
        s = std::clamp(s, 0.0, 1.0);
        E[g.index(i, j, k)] = emin * std::exp(lr * s);
      }
  return E;
}

// Fixed bottom (every node of the k = 0 face, or only its x < nx/2 half), a press on the top face (`fx` adds a
// sideways pull: another load case on the same stiffness).
void supports_and_press(const VoxelGrid& g, bool half, double fx, std::vector<DirichletBC>& bcs,
                        std::vector<NodalLoad>& loads) {
  const int nnx = g.nx + 1, nny = g.ny + 1, nnz = g.nz + 1;
  bcs.clear();
  loads.clear();
  for (int j = 0; j < nny; ++j)
    for (int i = 0; i < nnx; ++i) {
      if (half && i > g.nx / 2) continue;
      for (int c = 0; c < 3; ++c) bcs.push_back({topopt::fea_node_index(g, i, j, 0), c, 0.0});
    }
  const double per = -1.0 / (static_cast<double>(nnx) * nny);
  for (int j = 0; j < nny; ++j)
    for (int i = 0; i < nnx; ++i) {
      loads.push_back({topopt::fea_node_index(g, i, j, nnz - 1), 2, per});
      if (fx != 0.0) loads.push_back({topopt::fea_node_index(g, i, j, nnz - 1), 0, fx * per});
    }
}

double dot(const std::vector<double>& a, const std::vector<double>& b) {
  double s = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
  return s;
}

double energy_rel_diff(const VoxelGrid& g, const std::vector<double>& E, double nu, const std::vector<double>& u,
                       const std::vector<double>& v) {
  std::vector<double> d(u.size());
  for (std::size_t i = 0; i < u.size(); ++i) d[i] = u[i] - v[i];
  const std::vector<double> Kd = topopt::fea_matfree_apply(g, E, nu, d);
  const std::vector<double> Kv = topopt::fea_matfree_apply(g, E, nu, v);
  return std::sqrt(std::max(0.0, dot(d, Kd)) / std::max(1e-300, dot(v, Kv)));
}

bool same_bytes(const FeaSolution& a, const FeaSolution& b) {
  return a.u.size() == b.u.size() && std::memcmp(a.u.data(), b.u.data(), a.u.size() * sizeof(double)) == 0;
}

constexpr double kNu = 0.38;

FeaSolution solve(const VoxelGrid& g, const std::vector<double>& E, const std::vector<DirichletBC>& bcs,
                  const std::vector<NodalLoad>& loads, CgInfo* info) {
  topopt::FeaLoosePieceRuleOff loose_rule_off;
  return topopt::fea_solve_mgcg_matfree(g, E, kNu, bcs, loads, kTol, 20000, info, nullptr, nullptr);
}

// One keeper's sequence: round 1 (a fresh map, two load cases), round 2 (the kept map, a changed stiffness).
struct Seq {
  FeaSolution r1a, r1b, r2;
  CgInfo i1a, i1b, i2;
  int built1 = -1, built2 = -1;
  MgMapKeeper::Counts counts;
};
Seq run_seq(const VoxelGrid& g, const std::vector<double>& E1, const std::vector<double>& E2,
            const std::vector<DirichletBC>& bcs, const std::vector<NodalLoad>& la,
            const std::vector<NodalLoad>& lb) {
  Seq s;
  MgMapKeeper keeper;
  {
    MgMapKeepScope scope(&keeper, /*reuse=*/false);
    s.r1a = solve(g, E1, bcs, la, &s.i1a);
    s.r1b = solve(g, E1, bcs, lb, &s.i1b);
    s.built1 = scope.built();
  }
  {
    MgMapKeepScope scope(&keeper, /*reuse=*/true);
    s.r2 = solve(g, E2, bcs, la, &s.i2);
    s.built2 = scope.built();
  }
  s.counts = keeper.counts();
  return s;
}

}  // namespace

// The same stiffness with whole slabs flipped: soft cubes made solid and solid ones made soft (a skin that moved
// through them since the map was built).
static std::vector<double> flipped(const VoxelGrid& g, const std::vector<double>& E) {
  std::vector<double> F = E;
  for (int k = 0; k < g.nz; ++k)
    for (int j = 0; j < g.ny; ++j)
      for (int i = 0; i < g.nx; ++i) {
        double& v = F[g.index(i, j, k)];
        if (i >= 4 && i < 9 && v < 0.05) v = 1.0;
        else if (i >= 14 && i < 19 && v > 0.3) v = 1e-3;
      }
  return F;
}

int main() {
  Posture posture;
  const VoxelGrid g = make_grid(24, 16, 20);
  const std::vector<double> E1 = moduli(g, 0.0), E2 = moduli(g, 0.15), E3 = flipped(g, E2);
  std::vector<DirichletBC> bcs, bcs_half, bcs_tmp;
  std::vector<NodalLoad> la, lb, l_tmp;
  supports_and_press(g, false, 0.0, bcs, la);
  supports_and_press(g, false, 0.3, bcs_tmp, lb);
  supports_and_press(g, true, 0.0, bcs_half, l_tmp);

  // Today's solves, no keeper anywhere.
  CgInfo i0, i1b, i2, i3;
  const FeaSolution t1a = solve(g, E1, bcs, la, &i0);
  CHECK(i0.used_multigrid && i0.converged, "today's solve converges on multigrid");
  CHECK(!i0.mg_map_kept, "no scope: no kept map");
  const FeaSolution t1b = solve(g, E1, bcs, lb, &i1b);
  const FeaSolution t2 = solve(g, E2, bcs, la, &i2);
  const FeaSolution t3 = solve(g, E3, bcs, la, &i3);
  const FeaSolution th = solve(g, E2, bcs_half, la, &i0);

  // (1) A fresh map, two load cases; then the kept map on the next round's stiffness.
  const Seq s = run_seq(g, E1, E2, bcs, la, lb);
  CHECK(!s.i1a.mg_map_kept && s.built1 == 1, "a fresh scope: its first solve builds the map (and only it)");
  CHECK(same_bytes(s.r1a, t1a), "a fresh map gives today's solve, byte for byte");
  CHECK(s.i1b.mg_map_kept && s.i1b.converged && s.i1b.used_multigrid,
        "the second load case of the round runs on the round's map and converges");
  CHECK(same_bytes(s.r1b, t1b), "... byte for byte today's (the same stiffness: the kept map is the built one)");
  CHECK(s.i2.mg_map_kept && s.built2 == 0, "the next round runs on the kept map (no build)");
  CHECK(s.i2.converged && s.i2.used_multigrid, "... converges on the shipped multigrid");
  const double d2 = energy_rel_diff(g, E2, kNu, s.r2.u, t2.u);
  std::fprintf(stderr, "  kept map on the next round: %d cycles (today: %d), energy difference %.2e\n",
               s.i2.iterations, i2.iterations, d2);
  CHECK(same_bytes(s.r2, t2) && s.i2.iterations == i2.iterations, "... and gives today's solve, byte for byte");
  CHECK(s.counts.built == 1 && s.counts.kept == 2 && s.counts.updated == 1 && s.counts.elements_updated > 0 &&
            s.counts.redone == 0 && s.counts.unusable == 0,
        "the keeper's counts: 1 built, 2 on the kept map, 1 of them moved");

  // (2) Whole slabs flipped by three orders of magnitude since the map was built (on E2).
  {
    MgMapKeeper keeper;
    {
      MgMapKeepScope scope(&keeper, false);
      (void)solve(g, E2, bcs, la, &i0);
    }
    CgInfo k3, k4;
    FeaSolution u3, u4;
    {
      MgMapKeepScope scope(&keeper, true);
      u3 = solve(g, E3, bcs, la, &k3);
    }
    {
      MgMapKeepScope scope(&keeper, true);
      u4 = solve(g, E1, bcs, la, &k4);  // a third round, back to the first stiffness
    }
    const double d3 = energy_rel_diff(g, E3, kNu, u3.u, t3.u);
    std::fprintf(stderr, "  slabs flipped: kept map %d cycles (today: %d), energy difference %.2e\n",
                 k3.iterations, i3.iterations, d3);
    CHECK(k3.mg_map_kept && k3.converged && keeper.counts().redone == 0 && keeper.counts().updated == 2,
          "slabs flipped: the kept map, made again, carries the solve (not made again from scratch)");
    CHECK(same_bytes(u3, t3) && k3.iterations == i3.iterations, "... today's solve, byte for byte");
    CHECK(k4.mg_map_kept && same_bytes(u4, t1a), "a third round on the same map: today's solve, byte for byte");
  }

  // (3) The same job twice: the same bytes.
  const Seq s2 = run_seq(g, E1, E2, bcs, la, lb);
  CHECK(same_bytes(s.r1a, s2.r1a) && same_bytes(s.r1b, s2.r1b) && same_bytes(s.r2, s2.r2),
        "the same sequence with a new keeper gives the same bytes");

  // (4) Nothing leaks: after the scopes, today's solve again.
  CgInfo ia;
  const FeaSolution again = solve(g, E2, bcs, la, &ia);
  CHECK(same_bytes(again, t2) && !ia.mg_map_kept, "after the scopes, a solve is today's, byte for byte");

  // (5) Another set of fixed nodes: the kept map is not used.
  {
    MgMapKeeper keeper;
    {
      MgMapKeepScope scope(&keeper, false);
      (void)solve(g, E1, bcs, la, &ia);
    }
    CHECK(keeper.has_map(), "the keeper holds the map its solve ended on");
    CgInfo ih;
    FeaSolution uh;
    {
      MgMapKeepScope scope(&keeper, true);
      uh = solve(g, E2, bcs_half, la, &ih);
    }
    CHECK(!ih.mg_map_kept && keeper.counts().unusable == 1, "another kept-DOF set: the kept map is not used");
    CHECK(same_bytes(uh, th), "... and the solve is today's, byte for byte");
    keeper.clear();
    CHECK(!keeper.has_map(), "clear() drops the map");
  }

  // (6) The switch forced at cycle 3 (tests only): the solve switches as today; the halved map is kept.
  {
    topopt::fea_detail::MgTuning t;
    t.coarse_switch_cycles = 3;
    topopt::fea_detail::mg_set_tuning(t);
    CgInfo f1, f2, k1, k2;
    const FeaSolution fresh1 = solve(g, E1, bcs, la, &f1);
    const FeaSolution fresh2 = solve(g, E2, bcs, la, &f2);
    MgMapKeeper keeper;
    FeaSolution u1, uk;
    {
      MgMapKeepScope scope(&keeper, false);
      u1 = solve(g, E1, bcs, la, &k1);
    }
    CHECK(f1.coarse_switched && k1.coarse_switched && same_bytes(u1, fresh1),
          "forced: a keeper's fresh solve switches as today, byte for byte");
    CHECK(keeper.has_map(), "... and the keeper holds its halved map");
    {
      MgMapKeepScope scope(&keeper, true);
      uk = solve(g, E2, bcs, la, &k2);
    }
    const double dk = energy_rel_diff(g, E2, kNu, uk.u, fresh2.u);
    std::fprintf(stderr, "  forced switch, kept halved map: %d cycles (today: %d), energy difference %.2e\n",
                 k2.iterations, f2.iterations, dk);
    CHECK(k2.mg_map_kept && k2.coarse_switched && k2.converged,
          "the next solve runs on the kept halved map and switches as today");
    CHECK(same_bytes(uk, fresh2), "... and is today's solve, byte for byte");
    topopt::fea_detail::mg_reset_tuning();
  }

  // (7) CARVE MEMORY B2: the kept map set aside while another solver runs.
  {
    MgMapKeeper keeper;
    FeaSolution r1, probe, r2, probe2;
    CgInfo c1, cp, c2, cp2;
    {
      const MgMapAsideScope aside(&keeper);
      {
        MgMapKeepScope scope(&keeper, false);
        r1 = solve(g, E1, bcs, la, &c1);
        CgInfo cin;
        (void)solve(g, E1, bcs, lb, &cin);  // inside the keeper's scope: the second load case, nothing set aside
        CHECK(cin.mg_map_kept && keeper.counts().set_aside == 0, "aside: inside the keeper's scope nothing is set aside");
      }
      CHECK(keeper.has_map(), "aside: the keeper holds the round's map");
      probe = solve(g, E1, bcs, lb, &cp);  // a probe's solve, outside the keeper's scope
      CHECK(!keeper.has_map() && keeper.counts().set_aside == 1, "aside: a solve outside the scope sets the map aside");
      CHECK(!cp.mg_map_kept && same_bytes(probe, t1b), "aside: ... and is today's solve, byte for byte");
      {
        MgMapKeepScope scope(&keeper, true);
        r2 = solve(g, E2, bcs, la, &c2);
        CHECK(!c2.mg_map_kept && scope.built() == 1, "aside: the next round builds a fresh map");
      }
      CHECK(same_bytes(r1, t1a) && same_bytes(r2, t2) && c2.iterations == i2.iterations,
            "aside: every round's solve is today's, byte for byte");
    }
    CHECK(keeper.has_map(), "aside: the keeper holds the next round's map");
    probe2 = solve(g, E2, bcs, lb, &cp2);  // the aside scope has ended: the kept map stays
    CHECK(keeper.has_map() && keeper.counts().set_aside == 1, "aside: with the scope gone nothing is set aside");
  }

  std::printf("test_to_solver_map_keep: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
