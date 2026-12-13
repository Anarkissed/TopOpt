// CARVE MEMORY, fix 1 (brief_carve_memory B1): THE LEVEL SET'S TABLE WORKED OUT WHEN NEEDED IS THE STORED TABLE,
// BYTE FOR BYTE. plsm_optimize used to store Psi (plsm_build_A) and Psi^T (plsm_transpose); it now keeps only the
// one-axis B-spline weights (plsm_basis.hpp PlsmPsiTable) and makes each entry again when it is read. This test holds
// the two side by side on grids of several shapes and knot spacings (whole and fractional, and the 1-cube floor):
//   1. every row of Psi and of Psi^T: the same columns, in the same order, with the same double (bit for bit);
//   2. plsm_spmv both ways on fixed random vectors, at 1 and 4 threads: the same bits;
//   3. the two fits the optimiser runs (plsm_solve_normal, the Jacobi CG; plsm_solve_normal_ic, the IC(0) CG), cold
//      and warm-started: the same coefficients, iterations and residual, bit for bit;
//   4. a radial basis (stored, as today): the same rows as plsm_build_A.
// Pure C++/std, a few seconds.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "topopt/plsm_basis.hpp"

using namespace topopt;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
  if (!ok) {
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
  }
}
bool same_bits(double a, double b) { return std::memcmp(&a, &b, sizeof(double)) == 0; }
bool same_bits(const std::vector<double>& a, const std::vector<double>& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0);
}

template <typename M>
void rows_of(const M& m, std::size_t r, std::vector<int>& c, std::vector<double>& v) {
  c.clear();
  v.clear();
  m.for_row(r, [&](int col, double val) {
    c.push_back(col);
    v.push_back(val);
  });
}

void one(const char* name, int nx, int ny, int nz, double dx, double dy, double dz, PlsmBasisKind b,
         double support) {
  const double sup = plsm_effective_support(b, support);
  const PlsmKnotLattice L = plsm_make_lattice(nx, ny, nz, dx, dy, dz, sup);
  const PlsmCsr A = plsm_build_A(nx, ny, nz, L, b, 1);
  const PlsmCsr At = plsm_transpose(A, 1);
  const PlsmPsiTable T(nx, ny, nz, L, b, 1);
  const PlsmPsiView V = T.A(), Vt = T.At();
  const std::string tag = std::string(name) + " (" + std::to_string(nx) + "x" + std::to_string(ny) + "x" +
                          std::to_string(nz) + ", knots " + std::to_string(dx) + " " + std::to_string(dy) + " " +
                          std::to_string(dz) + ", " + plsm_basis_name(b) + ")";
  check(V.rows == A.rows && V.cols == A.cols && Vt.rows == At.rows && Vt.cols == At.cols, tag + ": sizes");

  // 1. every row, both ways
  std::vector<int> c0, c1;
  std::vector<double> v0, v1;
  std::size_t bad_rows = 0, entries = 0;
  for (std::size_t r = 0; r < A.rows; ++r) {
    rows_of(A, r, c0, v0);
    rows_of(V, r, c1, v1);
    entries += c0.size();
    if (c0 != c1 || !same_bits(v0, v1)) ++bad_rows;
  }
  check(bad_rows == 0, tag + ": Psi rows that differ: " + std::to_string(bad_rows));
  check(entries == A.nnz(), tag + ": Psi entries counted");
  bad_rows = 0;
  for (std::size_t r = 0; r < At.rows; ++r) {
    rows_of(At, r, c0, v0);
    rows_of(Vt, r, c1, v1);
    if (c0 != c1 || !same_bits(v0, v1)) ++bad_rows;
  }
  check(bad_rows == 0, tag + ": Psi^T rows that differ: " + std::to_string(bad_rows));

  // 2. the products, both ways, 1 and 4 threads
  std::mt19937_64 rng(12345);
  std::uniform_real_distribution<double> U(-3.0, 3.0);
  std::vector<double> xk(A.cols), xv(A.rows);
  for (double& x : xk) x = U(rng);
  for (double& x : xv) x = U(rng);
  for (int th : {1, 4}) {
    std::vector<double> y0(A.rows), y1(A.rows), z0(A.cols), z1(A.cols);
    plsm_spmv(A, xk, y0, th);
    plsm_spmv(V, xk, y1, th);
    plsm_spmv(At, xv, z0, th);
    plsm_spmv(Vt, xv, z1, th);
    check(same_bits(y0, y1), tag + ": Psi x at " + std::to_string(th) + " threads");
    check(same_bits(z0, z1), tag + ": Psi^T x at " + std::to_string(th) + " threads");
  }

  // 3. the fits: a target like the optimiser's (a clamped distance to a ball), band weights, cold and warm
  std::vector<double> tgt(A.rows), w(A.rows, 1.0);
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        const std::size_t v = static_cast<std::size_t>(i) + static_cast<std::size_t>(nx) *
                                                                  (static_cast<std::size_t>(j) +
                                                                   static_cast<std::size_t>(ny) * k);
        const double d = std::sqrt((i - nx * 0.45) * (i - nx * 0.45) + (j - ny * 0.55) * (j - ny * 0.55) +
                                   (k - nz * 0.5) * (k - nz * 0.5)) -
                         0.3 * std::min(nx, std::min(ny, nz));
        tgt[v] = std::max(-3.0, std::min(3.0, d));
        if (std::fabs(d) > 2.0) w[v] = 0.01;
      }
  for (int warm = 0; warm < 2; ++warm) {
    std::vector<double> x0(A.cols);
    for (double& x : x0) x = 0.1 * U(rng);
    const std::vector<double>* x0p = warm ? &x0 : nullptr;
    const PlsmFitResult f0 = plsm_solve_normal(A, At, tgt, w, 1e-6, 400, 1e-10, 1, x0p);
    const PlsmFitResult f1 = plsm_solve_normal(V, Vt, tgt, w, 1e-6, 400, 1e-10, 1, x0p);
    check(same_bits(f0.alpha, f1.alpha) && f0.cg_iters == f1.cg_iters && same_bits(f0.rel_resid, f1.rel_resid),
          tag + ": the Jacobi CG fit" + (warm ? " (warm)" : ""));
    const PlsmFitResult g0 = plsm_solve_normal_ic(A, At, tgt, w, 1e-6, 400, 1e-10, 1, L, x0p);
    const PlsmFitResult g1 = plsm_solve_normal_ic(V, Vt, tgt, w, 1e-6, 400, 1e-10, 1, L, x0p);
    check(same_bits(g0.alpha, g1.alpha) && g0.cg_iters == g1.cg_iters && same_bits(g0.rel_resid, g1.rel_resid),
          tag + ": the IC(0) CG fit" + (warm ? " (warm)" : ""));
  }
  std::printf("%s: %zu x %zu, %zu entries (%.1f a row); the stored pair %.2f MB, the weights kept %.4f MB\n",
              tag.c_str(), A.rows, A.cols, A.nnz(), A.rows ? static_cast<double>(A.nnz()) / A.rows : 0.0,
              (2.0 * A.nnz() * (sizeof(double) + sizeof(int)) + (A.rows + At.rows + 2) * sizeof(std::size_t)) / 1e6,
              T.bytes() / 1e6);
}

}  // namespace

int main() {
  const PlsmBasisKind B = PlsmBasisKind::BSpline3;
  one("whole knots", 24, 16, 20, 2.0, 2.0, 2.0, B, 2.0);
  one("fractional knots", 23, 17, 19, 2.43, 2.43, 2.43, B, 2.0);
  one("mixed knots", 21, 30, 13, 1.0, 3.41, 2.71, B, 2.0);
  one("thin grid", 40, 3, 9, 1.7, 2.2, 2.6, B, 2.0);
  one("the mount's spacing at 96", 34, 22, 18, 2.43003, 2.43003, 2.43003, B, 2.0);
  one("a radial basis (stored)", 15, 12, 10, 2.5, 2.5, 2.5, PlsmBasisKind::WendlandC4, 1.6);
  one("another radial basis (stored)", 11, 13, 9, 2.0, 3.0, 2.5, PlsmBasisKind::Gaussian, 1.5);
  if (g_fail) {
    std::fprintf(stderr, "%d checks FAILED\n", g_fail);
    return 1;
  }
  std::printf("plsm_psi_table: every row, product and fit the same bytes\n");
  return 0;
}
