// plsm_basis.hpp — THE PARAMETRIC LEVEL-SET BASIS, in core.
//
// phi(x) = sum_i alpha_i psi(|x - x_i|_R), with the knots on a lattice COARSER
// than the voxel grid. `alpha` is the design; the voxel field is a VALUE of it.
//
// ★ THIS FILE IS A MOVE OUT OF `core/tests/harness/plsm_basis.hpp`, NOT A
// REWRITE. Every function below was cut from that header — which PR 324 had
// already verified as a move out of `plsm_probe.cpp` — and pasted here with its
// comments. `core/tests/harness/plsm_basis.hpp` is now a SHIM over this file:
// it declares no basis of its own, so `plsm_probe`, `levelset_probe --plsm` and
// the production optimiser all fit and evaluate the SAME function, and there is
// exactly one implementation of it in the repository. The move is verified
// rather than asserted: `evidence/2026-08-10-parametric-level-set/s0_basis_move`
// holds `fits.csv` from before the move, and this task's `s0_core_move` diffs
// the current tree's against it.
//
// ★ WHY IT IS HEADER-ONLY AND DEPENDS ON NOTHING BUT <vector>. The harness
// includes it from INSIDE an anonymous namespace and has its own `Dims`; core
// has `VoxelGrid`. Taking three plain ints instead of either one is what lets a
// single implementation serve both without either of them learning about the
// other. Nothing in here knows what a voxel grid, a mask or a load is.
//
// ★ R4 — EVERY LENGTH IS PER AXIS. The knot spacing is three numbers and the
// support is an ELLIPSOID R_a = support * Delta_a. There is no minimum taken
// anywhere in this file, and `plsm_knots_for_grid` (plsm.hpp) is the one place
// that derives a spacing from a grid.

#ifndef TOPOPT_PLSM_BASIS_HPP_
#define TOPOPT_PLSM_BASIS_HPP_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <thread>
#include <vector>

namespace topopt {

// ── the bases ───────────────────────────────────────────────────────────────
//
// The radial ones are written as functions of the NORMALISED radius
// r = |x - x_i|_R, where |·|_R is the ellipsoidal norm with per-axis radii R_a,
// and vanish at r >= 1. The cubic B-spline is a tensor product, not radial: its
// support is the box |x_a - x_ia| < R_a with R_a = 2 knot spacings (its reach is
// fixed by its degree), and it reproduces every linear function exactly on the
// knot lattice, so a flat wall fitted at any tilt carries no knot ripple.
//
// TO rebuild stage 3 (ledger B-01): the Gaussian below has a slope step at r = 1
// (a crease on a sphere round every knot); Wendland C2 / C4 and the B-spline have
// none. Which ships is chosen by measurement (stages/stage-3-surfaces.md).
enum class PlsmBasisKind { Wendland, Gaussian, WendlandC4, BSpline3 };

inline const char* plsm_basis_name(PlsmBasisKind b) {
  switch (b) {
    case PlsmBasisKind::Wendland: return "wendland";
    case PlsmBasisKind::Gaussian: return "gaussian";
    case PlsmBasisKind::WendlandC4: return "wendland_c4";
    case PlsmBasisKind::BSpline3: return "bspline";
  }
  return "gaussian";
}

// Wendland C²: (1-r)_+^4 (4r+1). Positive definite in R³ for this form.
inline double plsm_psi_wendland(double r) {
  if (r >= 1.0) return 0.0;
  const double t = 1.0 - r;
  const double t2 = t * t;
  return t2 * t2 * (4.0 * r + 1.0);
}

// Wendland C⁴: (1-r)_+^6 (35r² + 18r + 3) / 3, scaled to 1 at r = 0. Positive
// definite in R³; slope and curvature are zero at the edge of its reach.
inline double plsm_psi_wendland_c4(double r) {
  if (r >= 1.0) return 0.0;
  const double t = 1.0 - r;
  const double t3 = t * t * t;
  return t3 * t3 * (35.0 * r * r + 18.0 * r + 3.0) / 3.0;
}

// The uniform cubic B-spline of one variable, u in knot spacings, support |u| < 2,
// scaled to 1 at u = 0 (its own peak is 2/3). Scaling all coefficients alike keeps
// the partition of unity a constant (1.5³), which the volume offset absorbs.
inline double plsm_bspline3(double u) {
  const double a = std::fabs(u);
  if (a >= 2.0) return 0.0;
  if (a >= 1.0) {
    const double t = 2.0 - a;
    return 0.25 * t * t * t;
  }
  return 1.0 - 1.5 * a * a + 0.75 * a * a * a;
}
inline double plsm_bspline3_d(double u) {  // d/du of the above
  const double a = std::fabs(u);
  if (a >= 2.0) return 0.0;
  const double s = u < 0.0 ? -1.0 : 1.0;
  if (a >= 1.0) {
    const double t = 2.0 - a;
    return -0.75 * t * t * s;
  }
  return (-3.0 * a + 2.25 * a * a) * s;
}

// A 3σ-truncated Gaussian: exp(-(3r)²/2), so r = 1 is three standard deviations
// and ψ(1) = 0.0111. Shifted to vanish exactly at r = 1 so the support test is
// exact and the basis is continuous — without the shift the truncation is a 1.1%
// step at the support boundary, which shows up as a faint lattice-periodic ripple
// in φ and therefore in the surface.
inline double plsm_psi_gaussian(double r) {
  if (r >= 1.0) return 0.0;
  constexpr double kEdge = 0.011108996538242306;  // exp(-4.5)
  return (std::exp(-4.5 * r * r) - kEdge) / (1.0 - kEdge);
}

inline double plsm_psi(PlsmBasisKind b, double r) {
  switch (b) {
    case PlsmBasisKind::Wendland: return plsm_psi_wendland(r);
    case PlsmBasisKind::WendlandC4: return plsm_psi_wendland_c4(r);
    default: return plsm_psi_gaussian(r);
  }
}

// d psi / d r of the radial bases (r normalised).
inline double plsm_psi_dr(PlsmBasisKind b, double r) {
  if (r >= 1.0) return 0.0;
  const double t = 1.0 - r;
  switch (b) {
    case PlsmBasisKind::Wendland:  // d/dr (1-r)^4 (4r+1) = -20 r (1-r)^3
      return -20.0 * r * t * t * t;
    case PlsmBasisKind::WendlandC4: {  // = -(56/3) r (1-r)^5 (5r+1)
      const double t5 = t * t * t * t * t;
      return -(56.0 / 3.0) * r * t5 * (5.0 * r + 1.0);
    }
    default: {
      constexpr double kEdge = 0.011108996538242306;
      return -9.0 * r * std::exp(-4.5 * r * r) / (1.0 - kEdge);
    }
  }
}

// The weight of the knot at offset (dx, dy, dz) (voxel units) from a point, for a
// lattice with per-axis reach (rx, ry, rz) and spacing (sx, sy, sz). 0 outside
// the support. The one place every basis is evaluated.
inline double plsm_weight(PlsmBasisKind b, double dx, double dy, double dz, double rx,
                          double ry, double rz, double sx, double sy, double sz) {
  if (b == PlsmBasisKind::BSpline3)
    return plsm_bspline3(dx / sx) * plsm_bspline3(dy / sy) * plsm_bspline3(dz / sz);
  const double ux = dx / rx, uy = dy / ry, uz = dz / rz;
  const double r2 = ux * ux + uy * uy + uz * uz;
  if (r2 >= 1.0) return 0.0;
  return plsm_psi(b, std::sqrt(r2));
}

// The B-spline's reach is fixed by its degree: two spacings each side.
inline double plsm_effective_support(PlsmBasisKind b, double support) {
  return b == PlsmBasisKind::BSpline3 ? 2.0 : support;
}

// ── the knot lattice: PER AXIS, and padded so the boundary is covered ───────
//
// Knots sit at voxel coordinate u_a = (m - pad_a) * Δ_a with m = 0 .. M_a-1, so
// one full knot ring lies OUTSIDE each face. Without the ring the outermost
// voxels are covered by only the inner half of a support and the fit degrades
// exactly where the CAD faces are — the population PR 324 R4 showed never moves,
// which is the last place we want a representation artefact.
struct PlsmKnotLattice {
  double dx = 4.0, dy = 4.0, dz = 4.0;   // spacing, VOXELS, per axis
  int mx = 0, my = 0, mz = 0;            // counts, per axis
  int padx = 1, pady = 1, padz = 1;
  double rx = 8.0, ry = 8.0, rz = 8.0;   // support radii, VOXELS, per axis

  std::size_t count() const {
    return static_cast<std::size_t>(mx) * static_cast<std::size_t>(my) *
           static_cast<std::size_t>(mz);
  }
  std::size_t at(int a, int b, int c) const {
    return static_cast<std::size_t>(a) +
           static_cast<std::size_t>(mx) *
               (static_cast<std::size_t>(b) +
                static_cast<std::size_t>(my) * static_cast<std::size_t>(c));
  }
  double ux(int a) const { return (a - padx) * dx; }
  double uy(int b) const { return (b - pady) * dy; }
  double uz(int c) const { return (c - padz) * dz; }
};

inline PlsmKnotLattice plsm_make_lattice(int nx, int ny, int nz, double dx,
                                         double dy, double dz, double support) {
  PlsmKnotLattice L;
  L.dx = dx; L.dy = dy; L.dz = dz;
  L.rx = support * dx; L.ry = support * dy; L.rz = support * dz;
  // Enough padding that every voxel on the far face is inside at least a full
  // ring of supports: ceil(support) rings, never fewer than one.
  L.padx = std::max(1, static_cast<int>(std::ceil(support)));
  L.pady = std::max(1, static_cast<int>(std::ceil(support)));
  L.padz = std::max(1, static_cast<int>(std::ceil(support)));
  L.mx = static_cast<int>(std::floor((nx - 1) / dx)) + 1 + 2 * L.padx;
  L.my = static_cast<int>(std::floor((ny - 1) / dy)) + 1 + 2 * L.pady;
  L.mz = static_cast<int>(std::floor((nz - 1) / dz)) + 1 + 2 * L.padz;
  return L;
}

// ── A, in CSR, plus its transpose ───────────────────────────────────────────
struct PlsmCsr {
  std::vector<std::size_t> row;   // size rows+1
  std::vector<int> col;
  std::vector<double> val;
  std::size_t rows = 0, cols = 0;
  std::size_t nnz() const { return val.size(); }
  // Row r's entries in their stored order, f(column, value): the one way the fits below read a table, so the same
  // code reads a stored table and one worked out when needed (PlsmPsiTable).
  template <typename F>
  void for_row(std::size_t r, F&& f) const {
    for (std::size_t p = row[r]; p < row[r + 1]; ++p) f(col[p], val[p]);
  }
};

inline int plsm_hw_threads(int want) {
  if (want > 0) return want;
  const unsigned hc = std::thread::hardware_concurrency();
  return hc ? static_cast<int>(hc) : 1;
}

template <typename F>
void plsm_parallel_for(std::size_t n, int threads, F&& body) {
  const int t = std::max(1, threads);
  if (t == 1 || n < 4096) {
    for (std::size_t i = 0; i < n; ++i) body(i);
    return;
  }
  std::vector<std::thread> pool;
  pool.reserve(static_cast<std::size_t>(t));
  const std::size_t chunk = (n + static_cast<std::size_t>(t) - 1) /
                            static_cast<std::size_t>(t);
  for (int q = 0; q < t; ++q) {
    const std::size_t lo = static_cast<std::size_t>(q) * chunk;
    const std::size_t hi = std::min(n, lo + chunk);
    if (lo >= hi) break;
    pool.emplace_back([lo, hi, &body] {
      for (std::size_t i = lo; i < hi; ++i) body(i);
    });
  }
  for (auto& th : pool) th.join();
}

// The knots whose support contains the point at voxel coordinate (x,y,z),
// appended to `idx`/`w`. Shared by the CSR build and by the analytic evaluation
// on a refined lattice, so the fitted function and the extracted function are
// the same function by construction and not by inspection.
inline void plsm_support_of(const PlsmKnotLattice& L, PlsmBasisKind b, double x,
                            double y, double z, std::vector<int>& idx,
                            std::vector<double>& w) {
  const int a0 = std::max(0, static_cast<int>(std::ceil((x - L.rx) / L.dx)) + L.padx);
  const int a1 = std::min(L.mx - 1,
                          static_cast<int>(std::floor((x + L.rx) / L.dx)) + L.padx);
  const int b0 = std::max(0, static_cast<int>(std::ceil((y - L.ry) / L.dy)) + L.pady);
  const int b1 = std::min(L.my - 1,
                          static_cast<int>(std::floor((y + L.ry) / L.dy)) + L.pady);
  const int c0 = std::max(0, static_cast<int>(std::ceil((z - L.rz) / L.dz)) + L.padz);
  const int c1 = std::min(L.mz - 1,
                          static_cast<int>(std::floor((z + L.rz) / L.dz)) + L.padz);
  if (b == PlsmBasisKind::BSpline3) {
    for (int c = c0; c <= c1; ++c) {
      const double wz = plsm_bspline3((z - L.uz(c)) / L.dz);
      if (wz == 0.0) continue;
      for (int bb = b0; bb <= b1; ++bb) {
        const double wy = plsm_bspline3((y - L.uy(bb)) / L.dy);
        if (wy == 0.0) continue;
        for (int a = a0; a <= a1; ++a) {
          const double v = wz * wy * plsm_bspline3((x - L.ux(a)) / L.dx);
          if (v == 0.0) continue;
          idx.push_back(static_cast<int>(L.at(a, bb, c)));
          w.push_back(v);
        }
      }
    }
    return;
  }
  for (int c = c0; c <= c1; ++c) {
    const double dz3 = (z - L.uz(c)) / L.rz;
    const double z2 = dz3 * dz3;
    if (z2 >= 1.0) continue;
    for (int bb = b0; bb <= b1; ++bb) {
      const double dy3 = (y - L.uy(bb)) / L.ry;
      const double y2 = dy3 * dy3;
      if (y2 + z2 >= 1.0) continue;
      for (int a = a0; a <= a1; ++a) {
        const double dx3 = (x - L.ux(a)) / L.rx;
        const double r2 = dx3 * dx3 + y2 + z2;
        if (r2 >= 1.0) continue;
        const double v = plsm_psi(b, std::sqrt(r2));
        if (v == 0.0) continue;
        idx.push_back(static_cast<int>(L.at(a, bb, c)));
        w.push_back(v);
      }
    }
  }
}

// phi and its gradient (per voxel unit) at a point in VOXEL coordinates, straight
// from the coefficients: what the print surface is meshed from.
inline double plsm_value_grad(const PlsmKnotLattice& L, PlsmBasisKind b,
                              const std::vector<double>& alpha, double x, double y,
                              double z, double* g) {
  const int a0 = std::max(0, static_cast<int>(std::ceil((x - L.rx) / L.dx)) + L.padx);
  const int a1 = std::min(L.mx - 1,
                          static_cast<int>(std::floor((x + L.rx) / L.dx)) + L.padx);
  const int b0 = std::max(0, static_cast<int>(std::ceil((y - L.ry) / L.dy)) + L.pady);
  const int b1 = std::min(L.my - 1,
                          static_cast<int>(std::floor((y + L.ry) / L.dy)) + L.pady);
  const int c0 = std::max(0, static_cast<int>(std::ceil((z - L.rz) / L.dz)) + L.padz);
  const int c1 = std::min(L.mz - 1,
                          static_cast<int>(std::floor((z + L.rz) / L.dz)) + L.padz);
  double s = 0.0, gx = 0.0, gy = 0.0, gz = 0.0;
  for (int c = c0; c <= c1; ++c) {
    const double ez = z - L.uz(c);
    for (int bb = b0; bb <= b1; ++bb) {
      const double ey = y - L.uy(bb);
      for (int a = a0; a <= a1; ++a) {
        const double ex = x - L.ux(a);
        const double al = alpha[L.at(a, bb, c)];
        if (b == PlsmBasisKind::BSpline3) {
          const double ux = ex / L.dx, uy = ey / L.dy, uz = ez / L.dz;
          const double wx = plsm_bspline3(ux), wy = plsm_bspline3(uy),
                       wz = plsm_bspline3(uz);
          if (wx == 0.0 || wy == 0.0 || wz == 0.0) continue;
          s += al * wx * wy * wz;
          if (g) {
            gx += al * plsm_bspline3_d(ux) / L.dx * wy * wz;
            gy += al * wx * plsm_bspline3_d(uy) / L.dy * wz;
            gz += al * wx * wy * plsm_bspline3_d(uz) / L.dz;
          }
          continue;
        }
        const double ux = ex / L.rx, uy = ey / L.ry, uz = ez / L.rz;
        const double r2 = ux * ux + uy * uy + uz * uz;
        if (r2 >= 1.0) continue;
        const double r = std::sqrt(r2);
        s += al * plsm_psi(b, r);
        if (g && r > 0.0) {
          const double d = al * plsm_psi_dr(b, r) / r;
          gx += d * ux / L.rx;
          gy += d * uy / L.ry;
          gz += d * uz / L.rz;
        }
      }
    }
  }
  if (g) {
    g[0] = gx;
    g[1] = gy;
    g[2] = gz;
  }
  return s;
}

inline PlsmCsr plsm_build_A(int nx, int ny, int nz, const PlsmKnotLattice& L,
                            PlsmBasisKind b, int threads) {
  PlsmCsr A;
  A.rows = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
           static_cast<std::size_t>(nz);
  A.cols = L.count();
  A.row.assign(A.rows + 1, 0);

  // Pass 1: count, in parallel, so the row pointers are exact before any
  // allocation and the build never reallocates a 10⁷-entry vector.
  std::vector<int> per_row(A.rows, 0);
  plsm_parallel_for(A.rows, threads, [&](std::size_t v) {
    const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
    const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                   static_cast<std::size_t>(ny));
    const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                        static_cast<std::size_t>(ny)));
    std::vector<int> idx;
    std::vector<double> w;
    plsm_support_of(L, b, i, j, k, idx, w);
    per_row[v] = static_cast<int>(idx.size());
  });
  for (std::size_t v = 0; v < A.rows; ++v)
    A.row[v + 1] = A.row[v] + static_cast<std::size_t>(per_row[v]);
  A.col.resize(A.row[A.rows]);
  A.val.resize(A.row[A.rows]);

  plsm_parallel_for(A.rows, threads, [&](std::size_t v) {
    const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
    const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                   static_cast<std::size_t>(ny));
    const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                        static_cast<std::size_t>(ny)));
    std::vector<int> idx;
    std::vector<double> w;
    plsm_support_of(L, b, i, j, k, idx, w);
    std::size_t p = A.row[v];
    for (std::size_t q = 0; q < idx.size(); ++q, ++p) {
      A.col[p] = idx[q];
      A.val[p] = w[q];
    }
  });
  return A;
}

// The transpose, so BOTH applies are row-parallel and neither needs an atomic.
inline PlsmCsr plsm_transpose(const PlsmCsr& A, int threads) {
  PlsmCsr T;
  T.rows = A.cols;
  T.cols = A.rows;
  T.row.assign(T.rows + 1, 0);
  std::vector<std::size_t> cnt(T.rows, 0);
  for (std::size_t p = 0; p < A.nnz(); ++p)
    ++cnt[static_cast<std::size_t>(A.col[p])];
  for (std::size_t r = 0; r < T.rows; ++r) T.row[r + 1] = T.row[r] + cnt[r];
  T.col.resize(A.nnz());
  T.val.resize(A.nnz());
  std::vector<std::size_t> head(T.row.begin(), T.row.end() - 1);
  for (std::size_t r = 0; r < A.rows; ++r)
    for (std::size_t p = A.row[r]; p < A.row[r + 1]; ++p) {
      const std::size_t c = static_cast<std::size_t>(A.col[p]);
      T.col[head[c]] = static_cast<int>(r);
      T.val[head[c]] = A.val[p];
      ++head[c];
    }
  (void)threads;
  return T;
}

inline void plsm_spmv(const PlsmCsr& M, const std::vector<double>& x,
                      std::vector<double>& y, int threads) {
  plsm_parallel_for(M.rows, threads, [&](std::size_t r) {
    double s = 0.0;
    for (std::size_t p = M.row[r]; p < M.row[r + 1]; ++p)
      s += M.val[p] * x[static_cast<std::size_t>(M.col[p])];
    y[r] = s;
  });
}

// ── ★ CARVE MEMORY (brief_carve_memory B1): THE TABLE WORKED OUT WHEN NEEDED ──
// `plsm_build_A` stores one row per voxel of the whole grid (empty voxels too), and `plsm_transpose` stores it again:
// about 12 bytes per entry twice, 43-64 entries a row (1-1.5 KiB per cube). For the cubic B-spline every entry is a
// product of three one-axis weights, wz * wy * wx, on the knot lattice (plsm_support_of), so only the one-axis
// weights are kept (a few numbers per grid line) and each entry is made again when it is read: the SAME expression on
// the SAME numbers, so the SAME double, met in the SAME order (a row: its knots as plsm_support_of lists them; a
// column: its voxels rising, as plsm_transpose lists them). Every sum over a row is then the stored table's sum,
// byte for byte (test_plsm_psi_table). The radial bases are not products: their table is stored, as today.
struct PlsmAxisWeights {
  std::vector<int> off, knot;   // voxel coordinate t: its knots knot[off[t] .. off[t+1]), rising
  std::vector<double> w;        // and their one-axis weights
  std::vector<int> toff, vox;   // knot a: its voxel coordinates vox[toff[a] .. toff[a+1]), rising
  std::vector<double> tw;       // and the same weights
  std::size_t bytes() const {
    return (off.capacity() + knot.capacity() + toff.capacity() + vox.capacity()) * sizeof(int) +
           (w.capacity() + tw.capacity()) * sizeof(double);
  }
};

// One axis of plsm_support_of's B-spline loops, for every voxel coordinate 0 .. n-1 of the axis: the knot range
// [a0, a1] and each knot's weight plsm_bspline3((x - u(a)) / d), with x the coordinate as plsm_build_A hands it in.
template <typename U>
PlsmAxisWeights plsm_axis_weights(int n, int m, double d, double r, int pad, U&& u) {
  PlsmAxisWeights A;
  A.off.assign(static_cast<std::size_t>(n) + 1, 0);
  for (int t = 0; t < n; ++t) {
    const double x = t;
    const int a0 = std::max(0, static_cast<int>(std::ceil((x - r) / d)) + pad);
    const int a1 = std::min(m - 1, static_cast<int>(std::floor((x + r) / d)) + pad);
    for (int a = a0; a <= a1; ++a) {
      A.knot.push_back(a);
      A.w.push_back(plsm_bspline3((x - u(a)) / d));
    }
    A.off[static_cast<std::size_t>(t) + 1] = static_cast<int>(A.knot.size());
  }
  A.toff.assign(static_cast<std::size_t>(m) + 1, 0);
  for (int a : A.knot) ++A.toff[static_cast<std::size_t>(a) + 1];
  for (int a = 0; a < m; ++a) A.toff[static_cast<std::size_t>(a) + 1] += A.toff[static_cast<std::size_t>(a)];
  A.vox.assign(A.knot.size(), 0);
  A.tw.assign(A.knot.size(), 0.0);
  std::vector<int> head(A.toff.begin(), A.toff.end() - 1);
  for (int t = 0; t < n; ++t)
    for (int p = A.off[static_cast<std::size_t>(t)]; p < A.off[static_cast<std::size_t>(t) + 1]; ++p) {
      const std::size_t a = static_cast<std::size_t>(A.knot[static_cast<std::size_t>(p)]);
      A.vox[static_cast<std::size_t>(head[a])] = t;
      A.tw[static_cast<std::size_t>(head[a])] = A.w[static_cast<std::size_t>(p)];
      ++head[a];
    }
  return A;
}

// Psi (voxels x knots) and Psi^T without storing either, for the B-spline; stored (today's two tables) for the
// radial bases. `A()` and `At()` read like the two PlsmCsr they replace: rows, cols, for_row, plsm_spmv and the fits.
class PlsmPsiTable {
 public:
  PlsmPsiTable(int nx, int ny, int nz, const PlsmKnotLattice& L, PlsmBasisKind b, int threads)
      : nx_(nx), ny_(ny), nz_(nz), mx_(L.mx), my_(L.my), mz_(L.mz), separable_(b == PlsmBasisKind::BSpline3) {
    if (separable_) {
      X_ = plsm_axis_weights(nx, L.mx, L.dx, L.rx, L.padx, [&](int a) { return L.ux(a); });
      Y_ = plsm_axis_weights(ny, L.my, L.dy, L.ry, L.pady, [&](int a) { return L.uy(a); });
      Z_ = plsm_axis_weights(nz, L.mz, L.dz, L.rz, L.padz, [&](int a) { return L.uz(a); });
    } else {
      A_ = plsm_build_A(nx, ny, nz, L, b, threads);
      At_ = plsm_transpose(A_, threads);
    }
  }
  bool stored() const { return !separable_; }
  std::size_t bytes() const {
    return separable_ ? X_.bytes() + Y_.bytes() + Z_.bytes()
                      : (A_.row.capacity() + At_.row.capacity()) * sizeof(std::size_t) +
                            (A_.col.capacity() + At_.col.capacity()) * sizeof(int) +
                            (A_.val.capacity() + At_.val.capacity()) * sizeof(double);
  }

  // One of the two tables: `trans` false is Psi (a row per voxel), true is Psi^T (a row per knot).
  struct View {
    const PlsmPsiTable* t = nullptr;
    bool trans = false;
    std::size_t rows = 0, cols = 0;
    template <typename F>
    void for_row(std::size_t r, F&& f) const {
      if (!t->separable_) {
        (trans ? t->At_ : t->A_).for_row(r, f);
        return;
      }
      trans ? t->knot_row(r, f) : t->voxel_row(r, f);
    }
  };
  View A() const {
    const std::size_t nv = static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_) * static_cast<std::size_t>(nz_);
    const std::size_t nk = static_cast<std::size_t>(mx_) * static_cast<std::size_t>(my_) * static_cast<std::size_t>(mz_);
    return View{this, false, nv, nk};
  }
  View At() const {
    const View a = A();
    return View{this, true, a.cols, a.rows};
  }

 private:
  // Voxel v's knots, as plsm_support_of lists them (z, then y, then x, each rising; a zero weight skipped) with
  // plsm_support_of's own value: wz * wy * wx.
  template <typename F>
  void voxel_row(std::size_t v, F& f) const {
    const int i = static_cast<int>(v % static_cast<std::size_t>(nx_));
    const int j = static_cast<int>((v / static_cast<std::size_t>(nx_)) % static_cast<std::size_t>(ny_));
    const int k = static_cast<int>(v / (static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_)));
    for (int pz = Z_.off[static_cast<std::size_t>(k)]; pz < Z_.off[static_cast<std::size_t>(k) + 1]; ++pz) {
      const double wz = Z_.w[static_cast<std::size_t>(pz)];
      if (wz == 0.0) continue;
      const std::size_t c = static_cast<std::size_t>(Z_.knot[static_cast<std::size_t>(pz)]);
      for (int py = Y_.off[static_cast<std::size_t>(j)]; py < Y_.off[static_cast<std::size_t>(j) + 1]; ++py) {
        const double wy = Y_.w[static_cast<std::size_t>(py)];
        if (wy == 0.0) continue;
        const std::size_t bb = static_cast<std::size_t>(Y_.knot[static_cast<std::size_t>(py)]);
        const double wzy = wz * wy;
        const std::size_t base = static_cast<std::size_t>(mx_) * (bb + static_cast<std::size_t>(my_) * c);
        for (int px = X_.off[static_cast<std::size_t>(i)]; px < X_.off[static_cast<std::size_t>(i) + 1]; ++px) {
          const double val = wzy * X_.w[static_cast<std::size_t>(px)];
          if (val == 0.0) continue;
          f(static_cast<int>(static_cast<std::size_t>(X_.knot[static_cast<std::size_t>(px)]) + base), val);
        }
      }
    }
  }
  // Knot r's voxels, rising (plsm_transpose's order), each with its voxel row's own value.
  template <typename F>
  void knot_row(std::size_t r, F& f) const {
    const int a = static_cast<int>(r % static_cast<std::size_t>(mx_));
    const int b = static_cast<int>((r / static_cast<std::size_t>(mx_)) % static_cast<std::size_t>(my_));
    const int c = static_cast<int>(r / (static_cast<std::size_t>(mx_) * static_cast<std::size_t>(my_)));
    for (int pz = Z_.toff[static_cast<std::size_t>(c)]; pz < Z_.toff[static_cast<std::size_t>(c) + 1]; ++pz) {
      const double wz = Z_.tw[static_cast<std::size_t>(pz)];
      if (wz == 0.0) continue;
      const std::size_t k = static_cast<std::size_t>(Z_.vox[static_cast<std::size_t>(pz)]);
      for (int py = Y_.toff[static_cast<std::size_t>(b)]; py < Y_.toff[static_cast<std::size_t>(b) + 1]; ++py) {
        const double wy = Y_.tw[static_cast<std::size_t>(py)];
        if (wy == 0.0) continue;
        const std::size_t j = static_cast<std::size_t>(Y_.vox[static_cast<std::size_t>(py)]);
        const double wzy = wz * wy;
        const std::size_t base = static_cast<std::size_t>(nx_) * (j + static_cast<std::size_t>(ny_) * k);
        for (int px = X_.toff[static_cast<std::size_t>(a)]; px < X_.toff[static_cast<std::size_t>(a) + 1]; ++px) {
          const double val = wzy * X_.tw[static_cast<std::size_t>(px)];
          if (val == 0.0) continue;
          f(static_cast<int>(static_cast<std::size_t>(X_.vox[static_cast<std::size_t>(px)]) + base), val);
        }
      }
    }
  }

  int nx_, ny_, nz_, mx_, my_, mz_;
  bool separable_;
  PlsmAxisWeights X_, Y_, Z_;
  PlsmCsr A_, At_;  // the radial bases only
};
using PlsmPsiView = PlsmPsiTable::View;

// y = M x for a table worked out when needed: plsm_spmv's sum, row by row, in the row's own order.
inline void plsm_spmv(const PlsmPsiView& M, const std::vector<double>& x, std::vector<double>& y, int threads) {
  plsm_parallel_for(M.rows, threads, [&](std::size_t r) {
    double s = 0.0;
    M.for_row(r, [&](int c, double v) { s += v * x[static_cast<std::size_t>(c)]; });
    y[r] = s;
  });
}

inline double plsm_dot(const std::vector<double>& a, const std::vector<double>& b) {
  // Serial and in one order, so a fit is reproducible run to run. The vectors
  // here are 10³-10⁵ long; this is not where the time goes.
  double s = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
  return s;
}

struct PlsmFitResult {
  std::vector<double> alpha;
  int cg_iters = 0;
  double rel_resid = 0.0;
};

// Jacobi-preconditioned CG on (AᵀWA + λI) α = AᵀW φ̃.
//
// ★ W IS NOT COSMETIC AND IT IS NOT FREE. Only the ZERO SET of φ has geometry:
// a coefficient spent matching the distance function six voxels into the void
// buys nothing the surface can see. `w` weights the band up, so the fit puts its
// error where it costs least. The band residual and the whole-domain residual are
// BOTH reported for every fit, so the trade is visible and the weight cannot hide
// inside an average. W = 1 turns it off and is the honest default.
//
// `x0` (optional, TO rebuild stage 3): start the CG from these coefficients instead
// of zero. A re-fit's target is the current design re-normalised, so the current
// coefficients are already close: the solve then reaches its tolerance in a fraction
// of the iterations (from zero it stopped at the 2,000 cap on his parts).
template <typename MA, typename MT>
inline PlsmFitResult plsm_solve_normal(const MA& A, const MT& At,
                                       const std::vector<double>& rhs_f,
                                       const std::vector<double>& w, double lambda,
                                       int max_iters, double tol, int threads,
                                       const std::vector<double>* x0 = nullptr,
                                       const std::vector<char>* free_knots = nullptr) {
  // `free_knots` (optional, stage 3, with `x0`): solve only for these coefficients;
  // the others keep their `x0` values. A narrow-band re-fit frees only the knots
  // whose reach touches the surface band: the far knots see nothing but the
  // low-weight voxels, and they are what made the full system stall at its cap.
  auto keep = [&](std::vector<double>& v) {
    if (free_knots == nullptr) return;
    for (std::size_t i = 0; i < v.size(); ++i)
      if (!(*free_knots)[i]) v[i] = 0.0;
  };
  const std::size_t m = A.cols;
  PlsmFitResult out;
  out.alpha.assign(m, 0.0);
  if (x0 != nullptr && x0->size() == m) out.alpha = *x0;

  std::vector<double> diag(m, 0.0);
  for (std::size_t r = 0; r < At.rows; ++r) {
    double s = 0.0;
    At.for_row(r, [&](int c, double v) { s += v * v * w[static_cast<std::size_t>(c)]; });
    diag[r] = s + lambda;
  }
  for (std::size_t i = 0; i < m; ++i)
    if (!(diag[i] > 0.0)) diag[i] = 1.0;  // a knot no sample can see

  std::vector<double> b(m, 0.0), r(m), z(m), p(m), Ap(m), tmp(A.rows);
  {
    std::vector<double> wf(A.rows);
    for (std::size_t i = 0; i < A.rows; ++i) wf[i] = w[i] * rhs_f[i];
    plsm_spmv(At, wf, b, threads);
  }

  r = b;
  if (x0 != nullptr && x0->size() == m) {  // r = b - (A^T W A + lambda I) x0
    std::vector<double> t(A.rows), q(m);
    plsm_spmv(A, out.alpha, t, threads);
    for (std::size_t i = 0; i < t.size(); ++i) t[i] *= w[i];
    plsm_spmv(At, t, q, threads);
    for (std::size_t i = 0; i < m; ++i) r[i] -= q[i] + lambda * out.alpha[i];
  }
  keep(r);
  for (std::size_t i = 0; i < m; ++i) z[i] = r[i] / diag[i];
  p = z;
  const double bnorm = std::sqrt(plsm_dot(b, b));
  double rz = plsm_dot(r, z);
  const double target = tol * (bnorm > 0.0 ? bnorm : 1.0);

  for (int it = 0; it < max_iters; ++it) {
    const double rn = std::sqrt(plsm_dot(r, r));
    out.rel_resid = bnorm > 0.0 ? rn / bnorm : rn;
    if (rn <= target) { out.cg_iters = it; return out; }
    plsm_spmv(A, p, tmp, threads);
    for (std::size_t i = 0; i < tmp.size(); ++i) tmp[i] *= w[i];
    plsm_spmv(At, tmp, Ap, threads);
    for (std::size_t i = 0; i < m; ++i) Ap[i] += lambda * p[i];
    keep(Ap);
    const double pAp = plsm_dot(p, Ap);
    if (!(pAp > 0.0)) { out.cg_iters = it; return out; }
    const double a = rz / pAp;
    for (std::size_t i = 0; i < m; ++i) out.alpha[i] += a * p[i];
    for (std::size_t i = 0; i < m; ++i) r[i] -= a * Ap[i];
    for (std::size_t i = 0; i < m; ++i) z[i] = r[i] / diag[i];
    const double rz1 = plsm_dot(r, z);
    const double beta = rz1 / rz;
    rz = rz1;
    for (std::size_t i = 0; i < m; ++i) p[i] = z[i] + beta * p[i];
    out.cg_iters = it + 1;
  }
  return out;
}

// ── ★ STAGE 3 (TOReview 11-28 (b)): THE BAND-WEIGHTED FIT, PRECONDITIONED ─────
// The same system as plsm_solve_normal, (A^T W A + lambda I) alpha = A^T W f on the
// free knots, but ASSEMBLED on the knot lattice's stencil and solved by CG with an
// INCOMPLETE CHOLESKY (IC(0)) preconditioner. The band weights (1 in the surface band,
// plsm_band_far_weight() outside) leave the diagonal-scaled system so ill-conditioned
// that the Jacobi CG ran Top Motor Mount's every re-fit to its 2,000 cap without
// reaching 1e-10 (1.3e-8 at 96, 3e-6 at 32). Measured on 22 saved re-fits (Top Motor
// Mount at 32, the stand at 64): 8 to 16 iterations to the same 1e-10, true residual
// checked. Everything is serial and in a fixed order: the same bytes at any thread
// count. The stopping rule is plsm_solve_normal's (the recursive residual against
// tol * |b|, b over all knots).
template <typename MA, typename MT>
inline PlsmFitResult plsm_solve_normal_ic(const MA& A, const MT& At,
                                          const std::vector<double>& rhs_f,
                                          const std::vector<double>& w, double lambda,
                                          int max_iters, double tol, int threads,
                                          const PlsmKnotLattice& L,
                                          const std::vector<double>* x0 = nullptr,
                                          const std::vector<char>* free_knots = nullptr) {
  const std::size_t m = A.cols;
  PlsmFitResult out;
  out.alpha.assign(m, 0.0);
  if (x0 != nullptr && x0->size() == m) out.alpha = *x0;
  const long mx = L.mx, my = L.my;
  auto coord = [&](long k, int& a, int& b, int& c) {
    a = static_cast<int>(k % mx);
    b = static_cast<int>((k / mx) % my);
    c = static_cast<int>(k / (mx * my));
  };
  // The free knots, compactly.
  std::vector<int> ci(m, -1);
  std::vector<long> knot;
  for (std::size_t k = 0; k < m; ++k)
    if (free_knots == nullptr || (*free_knots)[k]) {
      ci[k] = static_cast<int>(knot.size());
      knot.push_back(static_cast<long>(k));
    }
  const std::size_t f = knot.size();
  // The stencil's half-width, from the data (two knots couple when one sample sees both).
  int hw = 0;
  for (std::size_t v = 0; v < A.rows; ++v) {
    int lo[3] = {1 << 30, 1 << 30, 1 << 30}, hi[3] = {-1, -1, -1};
    A.for_row(v, [&](int col, double) {
      int c3[3];
      coord(col, c3[0], c3[1], c3[2]);
      for (int d = 0; d < 3; ++d) { lo[d] = std::min(lo[d], c3[d]); hi[d] = std::max(hi[d], c3[d]); }
    });
    for (int d = 0; d < 3; ++d) if (hi[d] >= lo[d]) hw = std::max(hw, hi[d] - lo[d]);
  }
  // The stencil's linear offsets order like its index only when each axis is longer
  // than the stencil; a lattice that small is cheap for the Jacobi CG.
  if (L.mx <= 2 * hw || L.my <= 2 * hw || L.mz <= 2 * hw)
    return plsm_solve_normal(A, At, rhs_f, w, lambda, max_iters, tol, threads, x0, free_knots);
  const int S = 2 * hw + 1, S3 = S * S * S, c0 = S3 / 2;
  std::vector<long> off(static_cast<std::size_t>(S3));
  auto oidx = [&](int a, int b, int c) {
    return (a < -hw || a > hw || b < -hw || b > hw || c < -hw || c > hw)
               ? -1 : (a + hw) + S * ((b + hw) + S * (c + hw));
  };
  for (int o = 0; o < S3; ++o)
    off[static_cast<std::size_t>(o)] = (o % S - hw) + mx * ((o / S) % S - hw + my * (o / (S * S) - hw));
  // N = A^T W A + lambda I on the free knots, row i = knot[i], column = stencil offset.
  std::vector<double> N(f * static_cast<std::size_t>(S3), 0.0);
  std::vector<int> rcol;  // one row of A, in its own order
  std::vector<double> rval;
  for (std::size_t v = 0; v < A.rows; ++v) {
    const double wv = w[v];
    if (wv == 0.0) continue;
    rcol.clear();
    rval.clear();
    A.for_row(v, [&](int col, double val) {
      rcol.push_back(col);
      rval.push_back(val);
    });
    for (std::size_t p = 0; p < rcol.size(); ++p) {
      const int ip = ci[static_cast<std::size_t>(rcol[p])];
      if (ip < 0) continue;
      int ai, bi, cc;
      coord(rcol[p], ai, bi, cc);
      double* row = &N[static_cast<std::size_t>(ip) * S3];
      for (std::size_t q = 0; q < rcol.size(); ++q) {
        if (ci[static_cast<std::size_t>(rcol[q])] < 0) continue;
        int aj, bj, cj;
        coord(rcol[q], aj, bj, cj);
        row[oidx(aj - ai, bj - bi, cj - cc)] += wv * rval[p] * rval[q];
      }
    }
  }
  for (std::size_t i = 0; i < f; ++i) N[i * S3 + c0] += lambda;
  // IC(0) on N's own pattern: Lf row i holds L[i][o] for o < c0 and the pivot at c0.
  // comb[o * S3 + p] = the offset index of (offset o) + (offset p), or -1.
  std::vector<int> comb(static_cast<std::size_t>(S3) * S3, -1);
  for (int o = 0; o < c0; ++o)
    for (int p = 0; p < c0; ++p)
      comb[static_cast<std::size_t>(o) * S3 + p] =
          oidx(o % S - hw + p % S - hw, (o / S) % S - hw + (p / S) % S - hw,
               o / (S * S) - hw + p / (S * S) - hw);
  // A plain IC(0) can meet a non-positive pivot on these matrices (Top Motor Mount at 32:
  // CG breakdowns in two versions of four), so the factor is SHIFTED when it must be:
  // N + s diag(N), s = 0, 1e-3, 1e-2, 1e-1, 1, the first s whose every pivot stays
  // above 1e-12 of its diagonal (Manteuffel's shifted incomplete Cholesky).
  std::vector<double> Lf(f * static_cast<std::size_t>(S3), 0.0);
  const double shifts[5] = {0.0, 1e-3, 1e-2, 1e-1, 1.0};
  for (double shift : shifts) {
    bool ok = true;
    std::fill(Lf.begin(), Lf.end(), 0.0);
    for (std::size_t i = 0; i < f && ok; ++i) {
      double* Li = &Lf[i * S3];
      const double* Ni = &N[i * S3];
      for (int o = 0; o < c0; ++o) {
        if (Ni[o] == 0.0) continue;
        const int jc = ci[static_cast<std::size_t>(knot[i] + off[static_cast<std::size_t>(o)])];
        const double* Lj = &Lf[static_cast<std::size_t>(jc) * S3];
        double s = Ni[o];
        for (int p = 0; p < c0; ++p) {
          if (Lj[p] == 0.0) continue;
          const int q = comb[static_cast<std::size_t>(o) * S3 + p];
          if (q >= 0 && q < c0) s -= Li[q] * Lj[p];
        }
        Li[o] = s / Lj[c0];
      }
      const double dd = Ni[c0] * (1.0 + shift);
      double d = dd;
      for (int o = 0; o < c0; ++o) d -= Li[o] * Li[o];
      if (!(d > 1e-12 * dd)) { ok = false; break; }
      Li[c0] = std::sqrt(d);
    }
    if (ok) break;
    if (shift == shifts[4])  // never reached on the parts measured; Jacobi as a floor
      for (std::size_t i = 0; i < f; ++i) {
        double* Li = &Lf[i * S3];
        std::fill(Li, Li + S3, 0.0);
        Li[c0] = std::sqrt(N[i * S3 + c0]);
      }
  }
  auto nmul = [&](const std::vector<double>& x, std::vector<double>& y) {  // compact vectors
    for (std::size_t i = 0; i < f; ++i) {
      const double* Ni = &N[i * S3];
      double a = 0.0;
      for (int o = 0; o < S3; ++o)
        if (Ni[o] != 0.0) a += Ni[o] * x[static_cast<std::size_t>(ci[static_cast<std::size_t>(knot[i] + off[static_cast<std::size_t>(o)])])];
      y[i] = a;
    }
  };
  auto precond = [&](const std::vector<double>& r, std::vector<double>& z) {
    for (std::size_t i = 0; i < f; ++i) {  // L y = r
      const double* Li = &Lf[i * S3];
      double a = r[i];
      for (int o = 0; o < c0; ++o)
        if (Li[o] != 0.0) a -= Li[o] * z[static_cast<std::size_t>(ci[static_cast<std::size_t>(knot[i] + off[static_cast<std::size_t>(o)])])];
      z[i] = a / Li[c0];
    }
    for (std::size_t ii = f; ii-- > 0;) {  // L^T z = y, column-oriented
      const double* Li = &Lf[ii * S3];
      z[ii] /= Li[c0];
      for (int o = 0; o < c0; ++o)
        if (Li[o] != 0.0) z[static_cast<std::size_t>(ci[static_cast<std::size_t>(knot[ii] + off[static_cast<std::size_t>(o)])])] -= Li[o] * z[ii];
    }
  };

  // The right-hand side and the warm start's residual, as plsm_solve_normal forms them.
  std::vector<double> b(m, 0.0);
  {
    std::vector<double> wf(A.rows);
    for (std::size_t i = 0; i < A.rows; ++i) wf[i] = w[i] * rhs_f[i];
    plsm_spmv(At, wf, b, threads);
  }
  std::vector<double> rfull = b;
  if (x0 != nullptr && x0->size() == m) {
    std::vector<double> t(A.rows), q(m);
    plsm_spmv(A, out.alpha, t, threads);
    for (std::size_t i = 0; i < t.size(); ++i) t[i] *= w[i];
    plsm_spmv(At, t, q, threads);
    for (std::size_t k = 0; k < m; ++k) rfull[k] -= q[k] + lambda * out.alpha[k];
  }
  std::vector<double> r(f), z(f, 0.0), p(f), Ap(f), x(f, 0.0);
  for (std::size_t i = 0; i < f; ++i) r[i] = rfull[static_cast<std::size_t>(knot[i])];
  const double bnorm = std::sqrt(plsm_dot(b, b));
  const double target = tol * (bnorm > 0.0 ? bnorm : 1.0);
  precond(r, z);
  p = z;
  double rz = plsm_dot(r, z);
  bool broke = false;
  for (int it = 0; it < max_iters; ++it) {
    const double rn = std::sqrt(plsm_dot(r, r));
    out.rel_resid = bnorm > 0.0 ? rn / bnorm : rn;
    if (rn <= target) { out.cg_iters = it; break; }
    nmul(p, Ap);
    const double pAp = plsm_dot(p, Ap);
    if (!(pAp > 0.0) || !(rz > 0.0)) { out.cg_iters = it; broke = true; break; }
    const double a = rz / pAp;
    for (std::size_t i = 0; i < f; ++i) { x[i] += a * p[i]; r[i] -= a * Ap[i]; }
    precond(r, z);
    const double rz1 = plsm_dot(r, z);
    const double beta = rz1 / rz;
    rz = rz1;
    for (std::size_t i = 0; i < f; ++i) p[i] = z[i] + beta * p[i];
    out.cg_iters = it + 1;
  }
  // A breakdown (Top Motor Mount at 32, one re-fit in 44: stopped at 1.4 after 29
  // steps): the Jacobi CG from the same start, today's answer.
  if (broke)
    return plsm_solve_normal(A, At, rhs_f, w, lambda, max_iters, tol, threads, x0, free_knots);
  for (std::size_t i = 0; i < f; ++i) out.alpha[static_cast<std::size_t>(knot[i])] += x[i];
  return out;
}

// φ from α, on ANY lattice — the F-refined one included. The surface is
// extracted from THIS, never from a resample of it.
inline std::vector<double> plsm_evaluate(const PlsmKnotLattice& L, PlsmBasisKind b,
                                         const std::vector<double>& alpha, int nx,
                                         int ny, int nz, int factor, int threads) {
  std::vector<double> out(static_cast<std::size_t>(nx) *
                              static_cast<std::size_t>(ny) *
                              static_cast<std::size_t>(nz),
                          0.0);
  const double inv = 1.0 / factor;
  plsm_parallel_for(out.size(), threads, [&](std::size_t v) {
    const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
    const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                   static_cast<std::size_t>(ny));
    const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                        static_cast<std::size_t>(ny)));
    // The COARSE-voxel coordinate of this fine sample: mesh.cpp's own
    // u = (m + 0.5)/F - 0.5, which is the identity when F = 1.
    const double x = (i + 0.5) * inv - 0.5;
    const double y = (j + 0.5) * inv - 0.5;
    const double z = (k + 0.5) * inv - 0.5;
    const int a0 = std::max(0, static_cast<int>(std::ceil((x - L.rx) / L.dx)) + L.padx);
    const int a1 = std::min(L.mx - 1,
                            static_cast<int>(std::floor((x + L.rx) / L.dx)) + L.padx);
    const int b0 = std::max(0, static_cast<int>(std::ceil((y - L.ry) / L.dy)) + L.pady);
    const int b1 = std::min(L.my - 1,
                            static_cast<int>(std::floor((y + L.ry) / L.dy)) + L.pady);
    const int c0 = std::max(0, static_cast<int>(std::ceil((z - L.rz) / L.dz)) + L.padz);
    const int c1 = std::min(L.mz - 1,
                            static_cast<int>(std::floor((z + L.rz) / L.dz)) + L.padz);
    double s = 0.0;
    if (b == PlsmBasisKind::BSpline3) {
      out[v] = plsm_value_grad(L, b, alpha, x, y, z, nullptr);
      return;
    }
    for (int c = c0; c <= c1; ++c) {
      const double dz3 = (z - L.uz(c)) / L.rz;
      const double z2 = dz3 * dz3;
      if (z2 >= 1.0) continue;
      for (int bb = b0; bb <= b1; ++bb) {
        const double dy3 = (y - L.uy(bb)) / L.ry;
        const double y2 = dy3 * dy3;
        if (y2 + z2 >= 1.0) continue;
        for (int a = a0; a <= a1; ++a) {
          const double dx3 = (x - L.ux(a)) / L.rx;
          const double r2 = dx3 * dx3 + y2 + z2;
          if (r2 >= 1.0) continue;
          s += alpha[L.at(a, bb, c)] * plsm_psi(b, std::sqrt(r2));
        }
      }
    }
    out[v] = s;
  });
  return out;
}

}  // namespace topopt

#endif  // TOPOPT_PLSM_BASIS_HPP_
