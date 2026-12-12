// CARVE MEMORY B3 part 3 (plsm_frac.hpp band_only): phi at the sub-cell samples kept only near the surface gives
// every fraction (hard and mollified, at offsets from none to ten cubes), band value, sensitivity scatter, shift
// and statistic of the cache that keeps every sample, byte for byte: far cells proved all in or all out, or made
// again exactly. Two rounds (a new field, the same cells), two shifts a round, 1 and 4 threads, whole and
// fractional knot spacings, a part of the cells.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "topopt/plsm_basis.hpp"
#include "topopt/plsm_frac.hpp"

using namespace topopt;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
  }
}
static bool same(double a, double b) { return std::memcmp(&a, &b, sizeof a) == 0; }
static bool same(const std::vector<double>& a, const std::vector<double>& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0);
}

static void one(const char* name, int nx, int ny, int nz, double d, int threads, bool part) {
  const double h = 1.7;  // mm a cube: phi in mm, as the run has it
  const PlsmKnotLattice L = plsm_make_lattice(nx, ny, nz, d, d, d, plsm_effective_support(PlsmBasisKind::BSpline3, 0.0));
  std::mt19937_64 rng(11);
  std::uniform_real_distribution<double> U(-1.0, 1.0);
  const std::size_t n = static_cast<std::size_t>(nx) * ny * nz;
  std::vector<char> sample(n, 1);
  if (part)
    for (std::size_t v = 0; v < n; ++v) sample[v] = (v % 9 != 4);
  std::vector<double> gs(n);
  for (double& g : gs) g = 0.6 + 0.8 * (0.5 + 0.5 * U(rng));
  const std::string tag = std::string(name) + " (" + std::to_string(nx) + "x" + std::to_string(ny) + "x" +
                          std::to_string(nz) + ", knots " + std::to_string(d) + ", " + std::to_string(threads) +
                          " threads" + (part ? ", part of the cells" : "") + ")";
  PlsmFracCache F, B;
  B.band_only = true;
  B.band = 3.0 * h;
  std::vector<double> alpha(L.count());
  for (int round = 0; round < 2; ++round) {
    // a field with a surface: a wavy slab and a ball, in mm, plus a little noise; the second round moves it
    for (int c = 0; c < L.mz; ++c)
      for (int b = 0; b < L.my; ++b)
        for (int a = 0; a < L.mx; ++a) {
          const double x = L.ux(a) * h, y = L.uy(b) * h, z = L.uz(c) * h;
          const double cx = 0.5 * nx * h, cy = 0.5 * ny * h, cz = 0.5 * nz * h;
          const double ball = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy) + (z - cz) * (z - cz)) -
                              (0.28 + 0.05 * round) * nx * h;
          const double slab = std::fabs(z - (0.3 * nz * h + 2.0 * std::sin(0.2 * x + round))) - 0.12 * nz * h;
          alpha[L.at(a, b, c)] = std::min(ball, slab) / 1.5 + 0.05 * U(rng);
        }
    plsm_frac_build(nx, ny, nz, L, PlsmBasisKind::BSpline3, alpha, sample, 4, threads, F);
    plsm_frac_build(nx, ny, nz, L, PlsmBasisKind::BSpline3, alpha, sample, 4, threads, B);
    const std::string rt = tag + ", round " + std::to_string(round + 1);
    check(F.n_boundary == B.n_boundary && F.n_full == B.n_full && F.n_empty == B.n_empty, rt + ": the statistics");
    std::size_t kept = 0;
    for (std::size_t s = 0; s < B.ncell; ++s) kept += B.near_at[s] >= 0;
    for (int sh = 0; sh < 3; ++sh) {
      const std::string st = rt + ", after " + std::to_string(sh) + " shifts";
      bool ok = true;
      const double offs[] = {0.0, 0.05 * h, -0.4 * h, 1.0 * h, -3.0 * h, 6.0 * h, -10.0 * h};
      for (double off : offs)
        for (std::size_t s = 0; s < F.ncell && ok; ++s) {
          const std::size_t v = static_cast<std::size_t>(F.cell[s]);
          const double eps = plsm_frac_eps(gs[v], h, 4, 1.0);
          ok = same(plsm_frac_of(F, v, off), plsm_frac_of(B, v, off)) &&
               same(plsm_frac_of_soft(F, v, eps, off), plsm_frac_of_soft(B, v, eps, off));
        }
      check(ok, st + ": every fraction, hard and mollified, at seven offsets");
      std::vector<double> dF(n, 0.0), dB(n, 0.0);
      plsm_frac_band(F, gs, h, 1.0, dF, threads);
      plsm_frac_band(B, gs, h, 1.0, dB, threads);
      check(same(dF, dB), st + ": the band");
      std::vector<double> wA(n), wB(n), oA(L.count()), oB(L.count()), pA(L.count()), pB(L.count());
      for (std::size_t v = 0; v < n; ++v) {
        wA[v] = U(rng);
        wB[v] = (v % 5 == 0) ? 0.0 : U(rng);
      }
      plsm_frac_scatter(F, nx, ny, nz, L, PlsmBasisKind::BSpline3, gs, h, 1.0, wA, oA, wB, oB, threads);
      plsm_frac_scatter(B, nx, ny, nz, L, PlsmBasisKind::BSpline3, gs, h, 1.0, wA, pA, wB, pB, threads);
      check(same(oA, pA) && same(oB, pB), st + ": the scatter (both weights)");
      const double shift = (sh == 0 ? 0.37 : -1.9) * h;
      if (sh < 2) {
        plsm_frac_shift(F, shift);
        plsm_frac_shift(B, shift);
      }
    }
    std::fprintf(stderr, "  %s: %zu cells, %zu kept (%.1f %%): %.2f of the samples' memory\n", rt.c_str(), B.ncell,
                 kept, 100.0 * kept / B.ncell, static_cast<double>(B.phis.size()) / F.phis.size());
  }
}

int main() {
  one("whole knots", 40, 32, 28, 2.0, 1, false);
  one("fractional", 37, 29, 31, 2.58, 4, true);
  one("coarse knots", 44, 30, 26, 3.44, 4, false);
  std::printf("test_plsm_frac_band: %d checks, %d failures%s\n", g_checks, g_fail,
              g_fail == 0 ? " (every fraction, band, scatter and statistic the same bytes)" : "");
  return g_fail == 0 ? 0 : 1;
}
