// test_to_stage6_stress -- TO rebuild stage 6a.1, test U1 (plan section 7):
// the strength check's sensitivity (one adjoint solve) and the movement's (no
// extra solve) agree with central finite differences within 1e-4 relative, on a
// 12 x 6 x 4 beam with two load scenarios. Also: the induced-power aggregate never
// exceeds the largest reading; Le's normalisation lands c G on the peak; the A-06
// factor table. Seconds, a few MB.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/stress_constraint.hpp"

using namespace topopt;

static int g_fail = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_fail;
}

static const int NX = 12, NY = 6, NZ = 4;

int main() {
  VoxelGrid g;
  g.nx = NX;
  g.ny = NY;
  g.nz = NZ;
  g.spacing = 1.0;
  g.tags.assign(static_cast<std::size_t>(NX * NY * NZ), VoxelTag::Interior);
  const std::size_t N = g.voxel_count();

  SimpParams P;
  P.youngs_modulus = 2000.0;
  P.poisson = 0.3;
  P.penalty = 3.0;
  P.density_min = 1e-3;

  // A fixed, uneven fill in [0.35, 0.95] (a plain LCG: the same numbers every run).
  std::vector<double> fill(N);
  unsigned long long s = 12345;
  for (double& f : fill) {
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    f = 0.35 + 0.6 * static_cast<double>((s >> 11) % 1000003ULL) / 1000003.0;
  }

  // Anchored face x = 0; loads on the face x = NX.
  std::vector<DirichletBC> bcs;
  for (int c = 0; c <= NZ; ++c)
    for (int b = 0; b <= NY; ++b)
      for (int comp = 0; comp < 3; ++comp) bcs.push_back({fea_node_index(g, 0, b, c), comp, 0.0});
  const int face_nodes = (NY + 1) * (NZ + 1);
  std::vector<std::vector<NodalLoad>> scen(2);
  for (int c = 0; c <= NZ; ++c)
    for (int b = 0; b <= NY; ++b) {
      const int n = fea_node_index(g, NX, b, c);
      scen[0].push_back({n, 2, -1.0 / face_nodes});  // push down
      scen[1].push_back({n, 1, 0.5 / face_nodes});   // push sideways
    }

  // Watched: every voxel but the anchor's and the load's columns (ledger P-15).
  std::vector<char> watched(N, 1);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j) {
      watched[g.index(0, j, k)] = 0;
      watched[g.index(NX - 1, j, k)] = 0;
    }

  // A 3 x 3 x 3 box mean (clipped at the grid) and an A-06 factor map, for case B.
  VoxelAverage avg;
  avg.row_start.push_back(0);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j)
      for (int i = 0; i < NX; ++i) {
        std::vector<std::size_t> cols;
        for (int dk = -1; dk <= 1; ++dk)
          for (int dj = -1; dj <= 1; ++dj)
            for (int di = -1; di <= 1; ++di) {
              const int a = i + di, b = j + dj, c = k + dk;
              if (a < 0 || b < 0 || c < 0 || a >= NX || b >= NY || c >= NZ) continue;
              cols.push_back(g.index(a, b, c));
            }
        for (std::size_t c : cols) {
          avg.col.push_back(c);
          avg.weight.push_back(1.0 / static_cast<double>(cols.size()));
        }
        avg.row_start.push_back(avg.col.size());
      }
  std::vector<double> scale(N);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j)
      for (int i = 0; i < NX; ++i) scale[g.index(i, j, k)] = a06_bending_factor(2.0 + (i % 5) * 3.0);

  auto solve = [&](const std::vector<double>& f, const std::vector<NodalLoad>& loads) {
    return fea_solve_cg(g, stress_constraint_moduli(g, P, f), P.poisson, bcs, loads, 1e-14, 0);
  };
  const std::size_t probes[6] = {g.index(1, 2, 1), g.index(5, 3, 2), g.index(9, 1, 0),
                                 g.index(10, 5, 3), g.index(6, 0, 3), g.index(3, 4, 1)};
  const double h = 1e-5;

  StressConstraintOptions plain;
  plain.cg_tolerance = 1e-14;
  StressConstraintOptions shaped = plain;
  shaped.average = &avg;
  shaped.scale = &scale;

  for (int sc = 0; sc < 2; ++sc) {
    const FeaSolution u = solve(fill, scen[static_cast<std::size_t>(sc)]);
    for (int mode = 0; mode < 2; ++mode) {
      const StressConstraintOptions& o = mode == 0 ? plain : shaped;
      const StrengthAggregate A = stress_aggregate(g, P, fill, u, bcs, watched, o, true);
      double worst = 0.0, dmax = 0.0;
      for (double d : A.d_value) dmax = std::max(dmax, std::fabs(d));
      for (std::size_t e : probes) {
        std::vector<double> fp = fill, fm = fill;
        fp[e] += h;
        fm[e] -= h;
        const double gp = stress_aggregate(g, P, fp, solve(fp, scen[static_cast<std::size_t>(sc)]),
                                           bcs, watched, o, false).value;
        const double gm = stress_aggregate(g, P, fm, solve(fm, scen[static_cast<std::size_t>(sc)]),
                                           bcs, watched, o, false).value;
        const double fd = (gp - gm) / (2.0 * h);
        const double rel = std::fabs(fd - A.d_value[e]) / std::max(std::fabs(fd), 1e-3 * dmax);
        worst = std::max(worst, rel);
      }
      char line[200];
      std::snprintf(line, sizeof line,
                    "scenario %d, %s: G %.6g <= max %.6g; adjoint vs FD worst rel %.2e (6 voxels)",
                    sc + 1, mode == 0 ? "plain reading" : "averaged + A-06 scaled", A.value,
                    A.max_reading, worst);
      check(worst < 1e-4 && A.value <= A.max_reading * (1.0 + 1e-12) && A.adjoint_cg.converged, line);
    }

    // The movement: d = f . u / |sum f|, no extra solve.
    const LoadedMovement M = loaded_movement(g, P, fill, u, scen[static_cast<std::size_t>(sc)]);
    double worst = 0.0, dmax = 0.0;
    for (double d : M.d_value) dmax = std::max(dmax, std::fabs(d));
    for (std::size_t e : probes) {
      std::vector<double> fp = fill, fm = fill;
      fp[e] += h;
      fm[e] -= h;
      const double mp = loaded_movement(g, P, fp, solve(fp, scen[static_cast<std::size_t>(sc)]),
                                        scen[static_cast<std::size_t>(sc)]).value;
      const double mm = loaded_movement(g, P, fm, solve(fm, scen[static_cast<std::size_t>(sc)]),
                                        scen[static_cast<std::size_t>(sc)]).value;
      const double fd = (mp - mm) / (2.0 * h);
      worst = std::max(worst, std::fabs(fd - M.d_value[e]) / std::max(std::fabs(fd), 1e-3 * dmax));
    }
    char line[160];
    std::snprintf(line, sizeof line, "scenario %d, movement %.6g mm: derivative vs FD worst rel %.2e",
                  sc + 1, M.value, worst);
    check(worst < 1e-4 && M.value > 0.0, line);
  }

  // Le's normalisation: one undamped update puts c G on the peak.
  {
    StressNormalisation n;
    const double c = stress_normalisation_update(n, 7.5, 5.0);
    check(std::fabs(c * 5.0 - 7.5) < 1e-12, "normalisation: c G = max after the first update");
    stress_normalisation_update(n, 8.0, 5.0);   // up
    const double c3 = stress_normalisation_update(n, 7.0, 5.0);  // down: oscillating, damped
    check(std::fabs(c3 - (0.5 * 1.4 + 0.5 * 1.6)) < 1e-12, "normalisation: damped by one half when it oscillates");
  }

  // The A-06 table.
  check(std::fabs(a06_bending_factor(2.0) - 1.0 / 0.33) < 1e-12 &&
            std::fabs(a06_bending_factor(6.0) - 1.25) < 1e-12 &&
            std::fabs(a06_bending_factor(5.0) - 1.0 / 0.74) < 1e-12 &&
            a06_bending_factor(1.0) == a06_bending_factor(2.0) && a06_bending_factor(20.0) == 1.0,
        "A-06 factor: x3.03 at 2 through, x1.25 at 6, linear between, 1 above 16");

  std::printf("%s (%d failed)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
  return g_fail == 0 ? 0 : 1;
}
