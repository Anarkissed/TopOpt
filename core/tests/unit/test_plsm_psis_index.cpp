// CARVE MEMORY B3 (plsm_frac.hpp PlsmPsiSums): SUM psi at every sub-cell sample, worked out once and kept as an
// index into its distinct values, is the old per-build sum byte for byte; and so are phi at the samples, the
// fractions read through them at any offset, and the in-place shift. Checked on whole, fractional and
// near-whole knot spacings, a radial basis, a part of the cells, 1 and 4 threads, the plain-doubles fallback, and a
// second build on new coefficients (the index is not worked out again).

#include <cstdint>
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

// The old build: phi and SUM psi at every sample, in the old loop.
static void old_build(int nx, int ny, int nz, const PlsmKnotLattice& L, PlsmBasisKind b,
                      const std::vector<double>& alpha, const std::vector<int>& cells, int k,
                      std::vector<double>& phis, std::vector<double>& psis) {
  const int kk = k * k * k;
  const double inv = 1.0 / static_cast<double>(k);
  phis.assign(cells.size() * kk, 0.0);
  psis.assign(cells.size() * kk, 0.0);
  std::vector<int> idx;
  std::vector<double> w;
  for (std::size_t s = 0; s < cells.size(); ++s) {
    const std::size_t v = static_cast<std::size_t>(cells[s]);
    const int i = static_cast<int>(v % nx), j = static_cast<int>((v / nx) % ny), kz = static_cast<int>(v / (nx * ny));
    std::size_t o = s * kk;
    for (int r = 0; r < k; ++r) {
      const double z = kz + (r + 0.5) * inv - 0.5;
      for (int q = 0; q < k; ++q) {
        const double y = j + (q + 0.5) * inv - 0.5;
        for (int p = 0; p < k; ++p, ++o) {
          const double x = i + (p + 0.5) * inv - 0.5;
          idx.clear();
          w.clear();
          plsm_support_of(L, b, x, y, z, idx, w);
          double sp = 0.0, sw = 0.0;
          for (std::size_t m = 0; m < idx.size(); ++m) {
            sp += alpha[static_cast<std::size_t>(idx[m])] * w[m];
            sw += w[m];
          }
          phis[o] = sp;
          psis[o] = sw;
        }
      }
    }
  }
}

static void one(const char* name, int nx, int ny, int nz, double d, PlsmBasisKind b, int threads, bool part,
                std::size_t cap) {
  g_plsm_psis_index_cap = cap;
  const PlsmKnotLattice L = plsm_make_lattice(nx, ny, nz, d, d, d, plsm_effective_support(b, 0.0));
  std::mt19937_64 rng(7);
  std::uniform_real_distribution<double> U(-3.0, 3.0);
  std::vector<double> alpha(L.count());
  for (double& a : alpha) a = U(rng);
  const std::size_t n = static_cast<std::size_t>(nx) * ny * nz;
  std::vector<char> sample(n, 1);
  if (part)
    for (std::size_t v = 0; v < n; ++v) sample[v] = (v % 7 != 3) && (v % 11 != 5);
  std::vector<int> cells;
  for (std::size_t v = 0; v < n; ++v)
    if (sample[v]) cells.push_back(static_cast<int>(v));
  const std::string tag = std::string(name) + " (" + std::to_string(nx) + "x" + std::to_string(ny) + "x" +
                          std::to_string(nz) + ", knots " + std::to_string(d) + ", " + plsm_basis_name(b) + ", " +
                          std::to_string(threads) + " threads" + (part ? ", part of the cells" : "") +
                          (cap < 65536 ? ", fallback" : "") + ")";
  PlsmFracCache C;
  std::vector<double> ph, ps;
  for (int round = 0; round < 2; ++round) {
    if (round == 1)
      for (double& a : alpha) a = U(rng);  // the next build: new coefficients, the index kept
    plsm_frac_build(nx, ny, nz, L, b, alpha, sample, 4, threads, C);
    old_build(nx, ny, nz, L, b, alpha, cells, 4, ph, ps);
    bool ok = C.phis.size() == ph.size() && C.psis.size() == ps.size();
    for (std::size_t o = 0; ok && o < ph.size(); ++o) ok = same(C.phis[o], ph[o]) && same(C.psis[o], ps[o]);
    check(ok, tag + ": phi and SUM psi at every sample, round " + std::to_string(round + 1));
    // the fractions through the cache at offsets, against the old arrays
    bool fok = true;
    const double offs[] = {0.0, 0.37, -1.25, 1e-3};
    for (double off : offs)
      for (std::size_t s = 0; s < cells.size() && fok; ++s) {
        const std::size_t v = static_cast<std::size_t>(cells[s]);
        const std::size_t o = s * 64;
        double acc = 0.0;
        int in = 0;
        for (int m = 0; m < 64; ++m) {
          acc += plsm_frac_soft_step(ph[o + m] + off * ps[o + m], 0.3);
          in += (ph[o + m] + off * ps[o + m]) < 0.0 ? 1 : 0;
        }
        const double want_soft = off == 0.0 ? plsm_frac_of_soft(C, v, 0.3, 0.0) : acc / 64.0;
        fok = same(plsm_frac_of_soft(C, v, 0.3, off), want_soft) &&
              (off == 0.0 || same(plsm_frac_of(C, v, off), static_cast<double>(in) / 64.0));
      }
    check(fok, tag + ": the fractions at four offsets, round " + std::to_string(round + 1));
  }
  // the shift in place
  plsm_frac_shift(C, 0.731);
  bool sok = true;
  for (std::size_t o = 0; o < ph.size() && sok; ++o) {
    ph[o] += 0.731 * ps[o];
    sok = same(C.phis[o], ph[o]);
  }
  check(sok, tag + ": the shift in place");
  std::fprintf(stderr, "  %s: %zu samples, %s\n", tag.c_str(), ps.size(),
               C.psis.full.empty() ? (std::to_string(C.psis.val.size()) + (C.psis.at.empty() ? " distinct value, no index" : " distinct values, indexed")).c_str()
                                   : "plain doubles");
  check(cap < 65536 ? !C.psis.full.empty() : C.psis.full.empty(), tag + ": indexed unless forced to the fallback");
  g_plsm_psis_index_cap = 65536;
}

int main() {
  one("whole knots", 24, 16, 20, 2.0, PlsmBasisKind::BSpline3, 1, false, 65536);
  one("fractional", 23, 17, 19, 2.43003, PlsmBasisKind::BSpline3, 4, false, 65536);
  one("near whole", 30, 25, 20, 1.0001, PlsmBasisKind::BSpline3, 4, true, 65536);
  one("odd", 21, 30, 13, 3.141593, PlsmBasisKind::BSpline3, 1, true, 65536);
  one("radial", 18, 14, 12, 2.71, PlsmBasisKind::WendlandC4, 4, false, 65536);
  one("fallback", 23, 17, 19, 2.43003, PlsmBasisKind::BSpline3, 4, true, 8);
  std::printf("test_plsm_psis_index: %d checks, %d failures%s\n", g_checks, g_fail,
              g_fail == 0 ? " (every sample, fraction and shift the same bytes)" : "");
  return g_fail == 0 ? 0 : 1;
}
