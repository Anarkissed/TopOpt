// plsm_frac.hpp — ★ THE ERSATZ DENSITY AS THE EXACT VOLUME FRACTION OF THE CELL
// THAT LIES INSIDE {phi < 0}, AND THE SENSITIVITY THAT MATCHES IT — IN CORE.
//
// ★ THIS FILE IS A MOVE OUT OF `core/tests/harness/frac_ersatz.hpp`, NOT A
// REWRITE — the same move `plsm_basis.hpp` and `plsm_kernel.hpp` are, for the
// same reason: the PRODUCTION optimiser needs these functions and a production
// copy of them would be a second quadrature law in the repository. Every
// function below is that header's, with its comments, re-signed to take three
// plain ints instead of the harness's `Dims` so one implementation serves both.
// The harness header is now a SHIM over this one.
//
// ── WHAT THIS REPLACES, AND WHY IT IS A CORRECTNESS FIX ─────────────────────
//
// Every level-set arm in PR 322/323/324/325/326 — AND the shipped `--plsm` job
// mode — built its ersatz density by SAMPLING A SMOOTHED HEAVISIDE AT THE CELL
// CENTRE:
//
//     rho_e = rho_min + (1 - rho_min) * H_eta(-phi(x_centre)),   eta = 2 voxels
//
// ★ PR 327 §4 MEASURED THAT THE GRADIENT BELONGING TO THAT DENSITY IS WRONG BY
// UP TO 23%, FLAT ACROSS TWO DECADES OF STEP SIZE. Flatness is what makes it a
// gradient error rather than noise: a finite difference that has not converged
// moves with the step, one that has converged to the wrong number does not. The
// cause is named rather than guessed — `DH_eta(phi)*|grad phi|` is the SURFACE
// measure `dS`, correct for the CONTINUUM shape derivative, while the derivative
// of the DISCRETE ersatz `rho_v = H_eta(-phi_v)` carries no `|grad phi|` at all.
// The two agree exactly when phi is a signed distance; this one is not
// (‖grad phi‖−1 runs 0.35–0.39 rms through every arm), so the difference is real.
//
// ★ AND A 20%-WRONG DESCENT DIRECTION DOES NOT FAIL — IT CONVERGES SLOWLY. Both
// of PR 327's fraction arms hit the shipped convergence criterion in 57 and 61
// iterations while the Heaviside control never reached it in 120, at the same
// compliance within 0.9%.
//
// This header computes the thing the Heaviside was standing in for:
//
//     rho_e = rho_min + (1 - rho_min) * f_v,
//     f_v   = (1/|C_v|) INT_{C_v} 1[phi(x) < 0] dx
//
// ★ AND ONLY `rho_e` CHANGES. For an isotropic ersatz the cell stiffness is
// `rho_e * K0`, so the 24x24 reference block, the matrix-free stencil, the
// geometric multigrid, GenEO, the Krylov recycler and the Galerkin block cache
// are all untouched: no per-cell `Ke`, no O(cut cells) storage, no cache-key
// change. What is bought is that `rho_e` now carries SUB-VOXEL BOUNDARY POSITION
// — it varies continuously as the interface moves inside a cell instead of
// stepping when the boundary crosses the centre.
//
// ── (a) HOW f_v IS COMPUTED: SUB-CELL SAMPLING, NOT AN ANALYTIC INTEGRAL ────
//
// phi is a sum of compactly-supported RBFs; the exact polyhedral intersection of
// its zero set with a cube is not worth writing. `f_v` is the fraction of a
// k x k x k lattice of points inside the cell with phi < 0. Sample (p,q,r) of
// cell (i,j,k) sits at voxel coordinate
//
//     x = i + (p + 0.5)/k - 0.5
//
// which is EXACTLY where `plsm_evaluate(..., factor = k)` puts its sample and
// exactly where `resample_field` / `marching_cubes_resampled` put theirs. ★ The
// sub-cell lattice and the export lattice are the SAME lattice; there is no
// second convention anywhere in this file.
//
// ── (b) ONLY THE CELLS THAT CAN BE CUT ARE EVER SAMPLED ─────────────────────
//
// A cell that is `Empty`, `FrozenSolid` or `FrozenVoid` is stamped 0 or 1 by the
// mask and the optimiser never had any say over it. On his part that is 397,536
// of 468,224 voxels, so only the 70,688 ACTIVE cells are sampled at all — and of
// those the ones actually CUT (mixed sample signs) are COUNTED every iteration
// rather than bounded by a classifier. A classifier would need a margin and a
// margin is one more thing that can be wrong; the count is exact.
//
// ── (c) ★ THE SENSITIVITY, WHICH IS THE PART THAT CAN WASTE THE RUN ─────────
//
// Leaving `DH_eta(phi)*|grad phi|` in place against a volume-fraction density
// would be a MISMATCHED GRADIENT: it converges, just slowly and to somewhere
// else, and it would be believed. The derivative of `f_v` is a surface integral
// over the part of the interface inside the cell, which the co-area formula
// turns into a volume integral of a Dirac:
//
//     d f_v / d alpha_i = -(1/|C|) INT_{Gamma cap C} psi_i / |grad phi| dS
//                       = -(1/|C|) INT_C delta(phi) psi_i dx
//                      ~= -(1/k^3) SUM_s delta_q(phi_s) psi_i(x_s)
//
// with `delta_q` a NORMALISED TENT of half-width
//
//     ★ eps_q = eps_mult * |grad phi|_v * h/k        THE QUADRATURE BANDWIDTH
//
// Two things about that expression are load-bearing and neither is obvious:
//
// ★ THE `|grad phi|` IS GONE FROM THE MEASURE, AND ITS ABSENCE IS THE
// CORRECTION. The old measure is `dS`; this one is `dS/|grad phi|`, and the
// second is what the derivative of a VOLUME FRACTION actually is.
//
// ★ `psi_i` IS EVALUATED AT THE SAMPLES, NOT AT THE CELL CENTRE. `Psi` is built
// on the cell-centre lattice, so `Psi^T` would factor `psi_i` out of the sub-cell
// sum — the same substitution this file exists to remove, made one level down,
// and it would have been INVISIBLE (the result is still a descent direction and
// the run still converges). PR 327 §4(c)(i) priced it rather than assuming it:
// the sub-cell psi is worth about 15 PERCENTAGE POINTS of gradient accuracy on a
// general direction, the same order as the `|grad phi|` error the whole change
// turns on — and NOTHING on a single coefficient, so a single-coefficient check
// would have said the scatter was unnecessary. Building a `Psi` on the sample
// lattice is 64x bigger and would be rebuilt every iteration, so the projection
// is a SCATTER instead: the knot walk that evaluates phi at a sample already
// holds the `(index, psi)` list, and the sensitivity re-walks it into per-thread
// coefficient accumulators.
//
// ── ★ WHY eps_q IS NOT eta WEARING A DIFFERENT HAT ──────────────────────────
//
// This is the obvious objection to a task whose headline is "eta leaves the
// density path", so it is answered here rather than left to be found:
//
//   * eps_q APPEARS IN NO DENSITY under the hard count — `f_v` is a count of
//     sample signs — and under the mollified value it appears as the exact
//     ANTIDERIVATIVE of the gradient's own mollifier, which is a different
//     relationship from eta's (see `plsm_frac_soft_step`).
//   * it is TIED TO THE SAMPLE SPACING — `eps_mult * |grad phi| * h/k` — so it
//     shrinks like 1/k and converges to the exact surface delta as `k` refines.
//     eta is fixed at a length in voxels and shrinks with nothing; refining
//     anything at all never made `H_eta` converge to the indicator.
//   * at `eps_mult = 1` and a locally planar interface the tent is a PARTITION
//     OF UNITY along the normal — SUM_m (1 - |t - m*D|/D)/D = 1/D exactly, for
//     every offset of the interface — so the estimator is smooth in alpha BY
//     CONSTRUCTION rather than by averaging. That property is why a tent was
//     chosen over the raised cosine `H_eta` differentiates to: the cosine bell
//     is a partition of unity at no sampling, and would leave a ripple as the
//     interface slides between samples.
//
// ── ★ AND THE WART, STATED HERE RATHER THAN FOUND LATER ─────────────────────
//
// The HARD `f_v` is a count of sample signs, so it is PIECEWISE CONSTANT in
// alpha: it jumps by 1/k^3 whenever one sample crosses. Its derivative is
// therefore zero almost everywhere, and the analytic sensitivity above is the
// derivative of the CONTINUUM quantity `f_v` approximates rather than of the
// number the solver is handed. ★ PR 327 §4(c)(ii) measured exactly what that
// costs — the hard variant's volume finite difference reads +182% at step 0.001
// and −45.7% at 0.01, and its compliance difference is noise-dominated at every
// step two state solves can afford — and measured that the CONSISTENTLY
// MOLLIFIED value removes it: sub-1% on the volume at the same steps, and
// 1.3–5.2% on the COMPLIANCE, the only formulation in that study whose gradient
// could be verified on both functionals at all.
//
// ★ SO THE MOLLIFIED VALUE IS THE PRODUCTION DEFAULT AND THE HARD COUNT IS KEPT
// REACHABLE. The two agree on the volume they measure to 0.037% (34,972.3
// against 34,959.5 active-cell voxels), so the mollification buys the
// differentiability WITHOUT MOVING THE GEOMETRY.

#ifndef TOPOPT_PLSM_FRAC_HPP_
#define TOPOPT_PLSM_FRAC_HPP_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <vector>

#include "topopt/plsm_basis.hpp"
#include "topopt/plsm_kernel.hpp"

namespace topopt {

// ── the normalised quadrature mollifier ─────────────────────────────────────
//
// A tent of half-width eps, INT = 1. Linear rather than the raised cosine
// `H_eta` differentiates to, BECAUSE of the partition-of-unity property in the
// file header.
inline double plsm_frac_delta_q(double t, double eps) {
  const double a = std::fabs(t);
  if (a >= eps) return 0.0;
  return (1.0 - a / eps) / eps;
}

// ★ THE CONSISTENTLY-MOLLIFIED PER-SAMPLE STEP. It is EXACTLY the antiderivative
// of the tent `plsm_frac_delta_q` the sensitivity uses, reflected:
// S(t) = INT_t^inf delta_q. Deriving it from the mollifier rather than picking a
// second smoothing law is the whole point — dS/dt = -delta_q(t) IDENTICALLY, so
// the value and the gradient are two facts about ONE function and the finite
// difference has nothing to reveal.
//
//     S(t) = 1                      t <= -eps
//            0.5 - u + u|u|/2       |t| < eps,  u = t/eps
//            0                      t >= eps
inline double plsm_frac_soft_step(double t, double eps) {
  if (t <= -eps) return 1.0;
  if (t >= eps) return 0.0;
  const double u = t / eps;
  return 0.5 - u + 0.5 * u * std::fabs(u);
}

// The per-cell quadrature bandwidth, in the same units as phi (mm).
//
// ★ CLAMPED FROM BELOW, and the clamp is not cosmetic. |grad phi| is a central
// difference and it is small on the medial axis, where the exact distance
// function of any solid has a kink. A vanishing eps_q there would make the
// mollifier a spike between samples and the sum would alias badly. The floor is
// a tenth of the isotropic sample spacing.
inline double plsm_frac_eps(double gradscale, double h, int k, double eps_mult) {
  const double sp = h / static_cast<double>(k);
  return std::max(0.1 * sp, eps_mult * gradscale * sp);
}

// |grad phi|_1, central differences, the SAME stencil `plsm_grad_mag` uses for
// the L2 norm.
//
// ★ WHY IT EXISTS AND WHY IT IS NOT THE DEFAULT. Engquist, Tornberg & Tsai (JCP
// 207(1):28-51, 2005) prove that an implicit mollifier whose bandwidth scales
// with |grad phi|_2 is NOT CONVERGENT in two or more dimensions — their
// closed-form counterexample is a straight line at 45 degrees, where the narrow
// hat at eps = h leaves a 12.1% error that does not decrease with h — and that
// scaling by the L1 norm makes it first order. So the L1 bandwidth is the
// theoretically correct one, and it is REACHABLE.
//
// ★ IT IS NOT ARMED BY DEFAULT BECAUSE IT WAS MEASURED AND IT LOST. PR 327 §5 M5
// finite-differenced each mechanism alone on the same design: the mollified value
// ALONE verifies at −1.33 / +3.18% on the compliance, and adding the L1 bandwidth
// takes it to −2.32 / +7.61%. The theory is about the asymptotic rate of a
// quadrature; what ships is chosen on the measurement at k = 4 on this part.
// Reached only when a job sets plsm frac_eps_l1 (off by default) and from the
// finite-difference probe, so the border span below (P-17) changes nothing today.
inline double plsm_frac_grad_l1(int nx, int ny, int nz,
                                const std::vector<double>& phi, int i, int j,
                                int k, double h) {
  auto P = [&](int A, int B, int C) {
    A = std::min(std::max(A, 0), nx - 1);
    B = std::min(std::max(B, 0), ny - 1);
    C = std::min(std::max(C, 0), nz - 1);
    return phi[plsm_at(nx, ny, A, B, C)];
  };
  // The span of the clamped stencil: h, not 2h, on a border voxel (ledger P-17;
  // plsm_grad_mag already does this).
  auto span = [&](int a, int n) {
    return static_cast<double>(std::min(a + 1, n - 1) - std::max(a - 1, 0)) * h;
  };
  const double gx = nx > 1 ? (P(i + 1, j, k) - P(i - 1, j, k)) / span(i, nx) : 0.0;
  const double gy = ny > 1 ? (P(i, j + 1, k) - P(i, j - 1, k)) / span(j, ny) : 0.0;
  const double gz = nz > 1 ? (P(i, j, k + 1) - P(i, j, k - 1)) / span(k, nz) : 0.0;
  return std::fabs(gx) + std::fabs(gy) + std::fabs(gz);
}

// ── the sample cache ────────────────────────────────────────────────────────
//
// Built ONCE per iteration, after the volume offset has been folded into alpha
// and phi resynced, and read by the density, by the volume constraint, by the
// band and by the sensitivity. The two arrays are phi and SUM_i psi_i at every
// sample; the second is what a rigid offset of the level set moves phi by, so an
// offset can be applied to the cache — or evaluated THROUGH it, which is what the
// volume bisection does — without re-evaluating the basis.
//
// CARVE MEMORY (brief_carve_memory B3): SUM_i psi_i at a sample does not depend on alpha, and it takes very few
// values (the basis' partition of unity, 1.5^3, give or take a few units in the last place, and its edges): about
// 50 to 1,000 distinct values over millions of samples on every lattice measured. So it is worked out ONCE, by the
// same sum in the same order as before, and kept as a 2-byte index into its distinct values (8 bytes a sample
// before), or as the one value when there is only one (knots a whole number of cubes apart: the measured mount and
// stand at 64); more than 65,536 distinct values keeps the plain doubles. `psis[o]` reads the value either way.
inline std::size_t g_plsm_psis_index_cap = 65536;  // TESTS ONLY lower it (the plain-doubles fallback)
struct PlsmPsiSums {
  std::vector<std::uint16_t> at;  // sample -> index into val
  std::vector<double> val;        // the distinct values
  std::vector<double> full;       // the values themselves, when they are too many to index
  std::size_t n = 0;              // samples
  double operator[](std::size_t o) const { return !full.empty() ? full[o] : at.empty() ? val[0] : val[at[o]]; }
  std::size_t size() const { return n; }
  void clear() {
    n = 0;
    std::vector<std::uint16_t>().swap(at);
    std::vector<double>().swap(val);
    std::vector<double>().swap(full);
  }
};

struct PlsmFracCache {
  int k = 0;
  std::size_t ncell = 0;                // ACTIVE cells sampled
  std::vector<int> cell;                // slot -> voxel index
  std::vector<int> slot;                // voxel index -> slot, or -1
  std::vector<double> phis;             // ncell * k^3, phi at the sample
  PlsmPsiSums psis;                     // ncell * k^3, SUM_i psi_i at the sample (B3: an index, worked out once)
  std::size_t psis_lattice = 0;         // the lattice psis was worked out on (its knot count; 0: not yet)
  int psis_basis = -1;
  // ── CARVE MEMORY (brief_carve_memory B3, part 3): phi at the samples KEPT ONLY NEAR THE SURFACE. Set
  // band_only before the first build (the plain level-set run; remove only keeps every sample: its limit is a
  // copy of them). A cell is kept when some sample lies within `band` of 0; for the others only bounds on their
  // samples are kept. Every read either PROVES from the bounds that each sample of a far cell is beyond the
  // mollifier (so each term is exactly 1, or exactly 0, as the full loop gives it) or MAKES THE CELL'S SAMPLES
  // AGAIN, exactly: the build's own sum from the build's coefficients, then every in-place shift since, by the
  // same expression. So every fraction, band value, sensitivity and statistic is the same bytes.
  bool band_only = false;
  double band = 0.0;
  std::vector<std::int64_t> near_at;    // per slot: its first sample in phis, or -1 (far: not kept)
  std::vector<double> lo, hi;           // per slot (far cells): bounds on its samples as they stand now
  std::vector<double> alpha0;           // the build's coefficients (what a far cell is made again from)
  PlsmKnotLattice L0;
  PlsmBasisKind basis0 = PlsmBasisKind::BSpline3;
  int nx0 = 0, ny0 = 0;
  std::vector<double> shifts;           // the in-place shifts since the build, in order
  double psi_min = 0.0, psi_max = 0.0;  // the least and the greatest SUM psi
  // ── the statistics, COUNTED rather than bounded
  std::size_t n_boundary = 0;           // cells with MIXED sample signs
  std::size_t n_full = 0, n_empty = 0;  // all samples in / all out
  double build_s = 0.0;                 // wall clock of the last build

  int per_cell() const { return k * k * k; }
};

// A plain chunked parallel-for that hands the body its THREAD INDEX, which
// `plsm_parallel_for` does not. The scatter below needs per-thread accumulators
// over the coefficients and an atomic per knot would serialise it.
template <typename F>
void plsm_frac_parallel(std::size_t n, int threads, F&& body) {
  const int t = std::max(1, threads);
  if (t == 1 || n < 1024) {
    for (std::size_t i = 0; i < n; ++i) body(i, 0);
    return;
  }
  std::vector<std::thread> pool;
  pool.reserve(static_cast<std::size_t>(t));
  const std::size_t chunk =
      (n + static_cast<std::size_t>(t) - 1) / static_cast<std::size_t>(t);
  for (int q = 0; q < t; ++q) {
    const std::size_t lo = static_cast<std::size_t>(q) * chunk;
    const std::size_t hi = std::min(n, lo + chunk);
    if (lo >= hi) break;
    pool.emplace_back([lo, hi, q, &body] {
      for (std::size_t i = lo; i < hi; ++i) body(i, q);
    });
  }
  for (auto& th : pool) th.join();
}

// B3 part 3: the samples of cell s made again, exactly (plsm_frac_build's own sum on the build's coefficients,
// then each in-place shift since, by plsm_frac_shift's own expression), into out[0 .. k^3).
inline void plsm_frac_cell_again(const PlsmFracCache& C, std::size_t s, double* out) {
  const std::size_t v = static_cast<std::size_t>(C.cell[s]);
  const int nx = C.nx0, ny = C.ny0, k = C.k, kk = C.per_cell();
  const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
  const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
  const int kz = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
  const double inv = 1.0 / static_cast<double>(k);
  thread_local std::vector<int> idx;
  thread_local std::vector<double> w;
  int o = 0;
  for (int r = 0; r < k; ++r) {
    const double z = kz + (r + 0.5) * inv - 0.5;
    for (int q = 0; q < k; ++q) {
      const double y = j + (q + 0.5) * inv - 0.5;
      for (int p = 0; p < k; ++p, ++o) {
        const double x = i + (p + 0.5) * inv - 0.5;
        idx.clear();
        w.clear();
        plsm_support_of(C.L0, C.basis0, x, y, z, idx, w);
        double sp = 0.0;
        for (std::size_t m = 0; m < idx.size(); ++m) sp += C.alpha0[static_cast<std::size_t>(idx[m])] * w[m];
        out[o] = sp;
      }
    }
  }
  const std::size_t g = s * static_cast<std::size_t>(kk);
  for (double offset : C.shifts)
    for (int m = 0; m < kk; ++m) out[m] += offset * C.psis[g + static_cast<std::size_t>(m)];
}

// The samples of cell s as the reads see them: kept, or made again (into this thread's scratch, valid until the
// thread's next call).
inline const double* plsm_frac_cell(const PlsmFracCache& C, std::size_t s) {
  if (C.near_at.empty()) return &C.phis[s * static_cast<std::size_t>(C.per_cell())];
  const std::int64_t a = C.near_at[s];
  if (a >= 0) return &C.phis[static_cast<std::size_t>(a)];
  thread_local std::vector<double> tmp;
  tmp.resize(static_cast<std::size_t>(C.per_cell()));
  plsm_frac_cell_again(C, s, tmp.data());
  return tmp.data();
}

// A far cell's samples at a rigid offset, as the reads compute them (phi + offset * psi): every one is at least
// lo_b and at most hi_b. The slack covers the rounding of the sum (it is far wider than a few units in the last
// place); a bound that cannot decide sends the read to the made-again samples.
inline bool plsm_frac_is_far(const PlsmFracCache& C, std::size_t s) {
  return !C.near_at.empty() && C.near_at[s] < 0;
}
inline void plsm_frac_far_bounds(const PlsmFracCache& C, std::size_t s, double offset, double& lo_b,
                                 double& hi_b) {
  double mlo = 0.0, mhi = 0.0;
  if (offset != 0.0) {
    const double a = offset * C.psi_min, b = offset * C.psi_max;
    mlo = std::min(a, b);
    mhi = std::max(a, b);
  }
  const double slack = 1e-12 * (std::fabs(C.lo[s]) + std::fabs(C.hi[s]) + std::fabs(mlo) + std::fabs(mhi)) + 1e-300;
  lo_b = C.lo[s] + mlo - slack;
  hi_b = C.hi[s] + mhi + slack;
}

// ── the build ───────────────────────────────────────────────────────────────
//
// `sample` marks the cells that need it — the ACTIVE ones. Everything else is
// stamped by the mask and is not this header's business.
inline void plsm_frac_build(int nx, int ny, int nz, const PlsmKnotLattice& L,
                            PlsmBasisKind basis,
                            const std::vector<double>& alpha,
                            const std::vector<char>& sample, int k, int threads,
                            PlsmFracCache& C) {
  const std::size_t n = static_cast<std::size_t>(nx) *
                        static_cast<std::size_t>(ny) *
                        static_cast<std::size_t>(nz);
  if (C.slot.size() != n || C.k != k) {
    C.slot.assign(n, -1);
    C.cell.clear();
    C.k = k;
    for (std::size_t v = 0; v < n; ++v)
      if (sample[v]) {
        C.slot[v] = static_cast<int>(C.cell.size());
        C.cell.push_back(static_cast<int>(v));
      }
    C.ncell = C.cell.size();
    if (C.band_only) {
      std::vector<double>().swap(C.phis);
      C.near_at.assign(C.ncell, -1);
      C.lo.assign(C.ncell, 0.0);
      C.hi.assign(C.ncell, 0.0);
    } else {
      C.phis.assign(C.ncell * static_cast<std::size_t>(C.per_cell()), 0.0);
    }
    C.psis.clear();
    C.psis_lattice = 0;
  }
  const int kk = C.per_cell();
  const double inv = 1.0 / static_cast<double>(k);
  // B3: SUM psi at every sample, once (the sum below, as it always was, without alpha). Each thread indexes the
  // values it meets; the tables are then joined (in value order) and every index moved to the joined table.
  if (C.psis_lattice != L.count() || C.psis_basis != static_cast<int>(basis)) {
    C.psis.clear();
    C.psis.at.assign(C.ncell * static_cast<std::size_t>(kk), 0);
    const int tn = std::max(1, threads);
    std::vector<std::vector<double>> tval(static_cast<std::size_t>(tn));
    std::vector<std::unordered_map<std::uint64_t, std::uint16_t>> tmap(static_cast<std::size_t>(tn));
    std::vector<char> over(static_cast<std::size_t>(tn), 0);
    auto bits = [](double d) {
      std::uint64_t b;
      std::memcpy(&b, &d, sizeof b);
      return b;
    };
    auto sum_at = [&](std::size_t s, int r, int q, int p) {
      const std::size_t v = static_cast<std::size_t>(C.cell[s]);
      const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
      const int kz = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
      const double z = kz + (r + 0.5) * inv - 0.5;
      const double y = j + (q + 0.5) * inv - 0.5;
      const double x = i + (p + 0.5) * inv - 0.5;
      thread_local std::vector<int> idx;
      thread_local std::vector<double> w;
      idx.clear();
      w.clear();
      plsm_support_of(L, basis, x, y, z, idx, w);
      double sw = 0.0;
      for (std::size_t m = 0; m < idx.size(); ++m) sw += w[m];
      return sw;
    };
    plsm_frac_parallel(C.ncell, tn, [&](std::size_t s, int tid) {
      if (over[static_cast<std::size_t>(tid)]) return;
      auto& mp = tmap[static_cast<std::size_t>(tid)];
      auto& tv = tval[static_cast<std::size_t>(tid)];
      std::size_t o = s * static_cast<std::size_t>(kk);
      for (int r = 0; r < k; ++r)
        for (int q = 0; q < k; ++q)
          for (int p = 0; p < k; ++p, ++o) {
            const double sw = sum_at(s, r, q, p);
            auto it = mp.find(bits(sw));
            if (it == mp.end()) {
              if (tv.size() >= g_plsm_psis_index_cap) { over[static_cast<std::size_t>(tid)] = 1; return; }
              it = mp.emplace(bits(sw), static_cast<std::uint16_t>(tv.size())).first;
              tv.push_back(sw);
            }
            C.psis.at[o] = it->second;
          }
    });
    bool too_many = false;
    for (char c : over) too_many = too_many || c != 0;
    std::vector<double> all;
    for (const auto& tv : tval) all.insert(all.end(), tv.begin(), tv.end());
    std::sort(all.begin(), all.end(), [&](double a, double b) { return bits(a) < bits(b); });
    all.erase(std::unique(all.begin(), all.end(), [&](double a, double b) { return bits(a) == bits(b); }),
              all.end());
    if (all.size() > g_plsm_psis_index_cap) too_many = true;
    if (!too_many) {
      std::unordered_map<std::uint64_t, std::uint16_t> joined;
      for (std::size_t g = 0; g < all.size(); ++g) joined.emplace(bits(all[g]), static_cast<std::uint16_t>(g));
      std::vector<std::vector<std::uint16_t>> remap(static_cast<std::size_t>(tn));
      for (int t = 0; t < tn; ++t)
        for (double d : tval[static_cast<std::size_t>(t)]) remap[static_cast<std::size_t>(t)].push_back(joined[bits(d)]);
      plsm_frac_parallel(C.ncell, tn, [&](std::size_t s, int tid) {
        const auto& rm = remap[static_cast<std::size_t>(tid)];
        const std::size_t o = s * static_cast<std::size_t>(kk);
        for (int m = 0; m < kk; ++m) C.psis.at[o + m] = rm[C.psis.at[o + m]];
      });
      C.psis.val = std::move(all);
      if (C.psis.val.size() == 1) std::vector<std::uint16_t>().swap(C.psis.at);  // one value: no index needed
    } else {
      C.psis.clear();
      C.psis.full.assign(C.ncell * static_cast<std::size_t>(kk), 0.0);
      plsm_frac_parallel(C.ncell, tn, [&](std::size_t s, int) {
        std::size_t o = s * static_cast<std::size_t>(kk);
        for (int r = 0; r < k; ++r)
          for (int q = 0; q < k; ++q)
            for (int p = 0; p < k; ++p, ++o) C.psis.full[o] = sum_at(s, r, q, p);
      });
    }
    C.psis.n = C.ncell * static_cast<std::size_t>(kk);
    C.psis_lattice = L.count();
    C.psis_basis = static_cast<int>(basis);
    C.psi_min = C.psi_max = 0.0;
    for (std::size_t o = 0; o < C.psis.n; ++o) {
      const double ps = C.psis[o];
      if (o == 0 || ps < C.psi_min) C.psi_min = ps;
      if (o == 0 || ps > C.psi_max) C.psi_max = ps;
    }
  }

  if (C.band_only) {
    // B3 part 3: every cell's samples made as below, into a scratch; a cell with a sample within `band` of 0 is
    // kept (in slot order: each thread's cells are one run of slots, and the runs are joined in thread order),
    // the others leave their bounds. The statistics count every sample as below.
    C.alpha0 = alpha;
    C.L0 = L;
    C.basis0 = basis;
    C.nx0 = nx;
    C.ny0 = ny;
    C.shifts.clear();
    const int tn = std::max(1, threads);
    const int tused = (tn == 1 || C.ncell < 1024) ? 1 : tn;
    std::vector<std::vector<double>> keep(static_cast<std::size_t>(tused));
    std::vector<std::size_t> nb(static_cast<std::size_t>(tused), 0), nf(nb), ne(nb);
    plsm_frac_parallel(C.ncell, tused, [&](std::size_t s, int tid) {
      thread_local std::vector<double> tmp;
      tmp.resize(static_cast<std::size_t>(kk));
      plsm_frac_cell_again(C, s, tmp.data());  // no shifts yet: the build's own sum
      double lo = tmp[0], hi = tmp[0];
      int in = 0;
      for (int m = 0; m < kk; ++m) {
        lo = std::min(lo, tmp[static_cast<std::size_t>(m)]);
        hi = std::max(hi, tmp[static_cast<std::size_t>(m)]);
        in += tmp[static_cast<std::size_t>(m)] < 0.0 ? 1 : 0;
      }
      if (in == 0) ++ne[static_cast<std::size_t>(tid)];
      else if (in == kk) ++nf[static_cast<std::size_t>(tid)];
      else ++nb[static_cast<std::size_t>(tid)];
      C.lo[s] = lo;
      C.hi[s] = hi;
      if (lo < C.band && hi > -C.band) {
        auto& kp = keep[static_cast<std::size_t>(tid)];
        C.near_at[s] = static_cast<std::int64_t>(kp.size());  // within the thread's run; moved below
        kp.insert(kp.end(), tmp.begin(), tmp.end());
      } else {
        C.near_at[s] = -1;
      }
    });
    std::size_t total = 0;
    std::vector<std::size_t> base(static_cast<std::size_t>(tused), 0);
    for (int t = 0; t < tused; ++t) {
      base[static_cast<std::size_t>(t)] = total;
      total += keep[static_cast<std::size_t>(t)].size();
    }
    C.phis.resize(total);
    for (int t = 0; t < tused; ++t)
      std::copy(keep[static_cast<std::size_t>(t)].begin(), keep[static_cast<std::size_t>(t)].end(),
                C.phis.begin() + static_cast<std::ptrdiff_t>(base[static_cast<std::size_t>(t)]));
    // which thread made slot s: plsm_frac_parallel's own runs
    const std::size_t chunk = (C.ncell + static_cast<std::size_t>(tused) - 1) / static_cast<std::size_t>(tused);
    for (std::size_t s = 0; s < C.ncell; ++s)
      if (C.near_at[s] >= 0)
        C.near_at[s] += static_cast<std::int64_t>(base[tused == 1 ? 0 : s / chunk]);
    C.n_boundary = C.n_full = C.n_empty = 0;
    for (int t = 0; t < tused; ++t) {
      C.n_boundary += nb[static_cast<std::size_t>(t)];
      C.n_full += nf[static_cast<std::size_t>(t)];
      C.n_empty += ne[static_cast<std::size_t>(t)];
    }
    return;
  }

  plsm_frac_parallel(C.ncell, threads, [&](std::size_t s, int) {
    const std::size_t v = static_cast<std::size_t>(C.cell[s]);
    const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
    const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                   static_cast<std::size_t>(ny));
    const int kz = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                         static_cast<std::size_t>(ny)));
    std::vector<int> idx;
    std::vector<double> w;
    std::size_t o = s * static_cast<std::size_t>(kk);
    for (int r = 0; r < k; ++r) {
      const double z = kz + (r + 0.5) * inv - 0.5;
      for (int q = 0; q < k; ++q) {
        const double y = j + (q + 0.5) * inv - 0.5;
        for (int p = 0; p < k; ++p, ++o) {
          const double x = i + (p + 0.5) * inv - 0.5;
          idx.clear();
          w.clear();
          plsm_support_of(L, basis, x, y, z, idx, w);
          double sp = 0.0;
          for (std::size_t m = 0; m < idx.size(); ++m) sp += alpha[static_cast<std::size_t>(idx[m])] * w[m];
          C.phis[o] = sp;
        }
      }
    }
  });

  C.n_boundary = C.n_full = C.n_empty = 0;
  for (std::size_t s = 0; s < C.ncell; ++s) {
    const std::size_t o = s * static_cast<std::size_t>(kk);
    int in = 0;
    for (int m = 0; m < kk; ++m) in += C.phis[o + m] < 0.0 ? 1 : 0;
    if (in == 0) ++C.n_empty;
    else if (in == kk) ++C.n_full;
    else ++C.n_boundary;
  }
}

// A rigid offset of the level set, applied to the cache IN PLACE. phi = Psi
// alpha, so alpha_i += c for every i moves phi by c * SUM psi EXACTLY — which is
// the same `offset * psi_sum` the volume bisection already uses on the coarse
// lattice. Applying it here costs one pass and saves a rebuild.
inline void plsm_frac_shift(PlsmFracCache& C, double offset) {
  if (offset == 0.0) return;
  if (C.band_only) {  // B3 part 3: the kept cells in place; the far cells' bounds moved, and the shift recorded
    const int kk = C.per_cell();
    for (std::size_t s = 0; s < C.ncell; ++s) {
      if (C.near_at[s] >= 0) {
        const std::size_t a = static_cast<std::size_t>(C.near_at[s]), g = s * static_cast<std::size_t>(kk);
        for (int m = 0; m < kk; ++m) C.phis[a + static_cast<std::size_t>(m)] += offset * C.psis[g + static_cast<std::size_t>(m)];
      } else {
        double lb, hb;
        plsm_frac_far_bounds(C, s, offset, lb, hb);
        C.lo[s] = lb;
        C.hi[s] = hb;
      }
    }
    C.shifts.push_back(offset);
    return;
  }
  for (std::size_t o = 0; o < C.phis.size(); ++o)
    C.phis[o] += offset * C.psis[o];
}

// f_v — the HARD fraction of the cell inside {phi < 0}, at a rigid offset.
// Cells outside the cache are not this header's: the caller stamps them.
// `offset == 0` is the cache as built and costs no extra arithmetic worth
// naming; the offset form exists so the volume bisection can evaluate a
// candidate WITHOUT mutating the cache it will need again.
inline double plsm_frac_of(const PlsmFracCache& C, std::size_t v,
                           double offset = 0.0) {
  const int s = C.slot[v];
  if (s < 0) return -1.0;
  const int kk = C.per_cell();
  const std::size_t o = static_cast<std::size_t>(s) * static_cast<std::size_t>(kk);
  if (plsm_frac_is_far(C, static_cast<std::size_t>(s))) {  // B3 part 3: every sample in, or every one out
    double lb, hb;
    plsm_frac_far_bounds(C, static_cast<std::size_t>(s), offset, lb, hb);
    if (hb < 0.0) return static_cast<double>(kk) / static_cast<double>(kk);
    if (lb >= 0.0) return 0.0 / static_cast<double>(kk);
  }
  const double* ph = plsm_frac_cell(C, static_cast<std::size_t>(s));
  int in = 0;
  if (offset == 0.0) {
    for (int m = 0; m < kk; ++m) in += ph[m] < 0.0 ? 1 : 0;
  } else {
    for (int m = 0; m < kk; ++m)
      in += (ph[m] + offset * C.psis[o + m]) < 0.0 ? 1 : 0;
  }
  return static_cast<double>(in) / static_cast<double>(kk);
}

// ★ THE MOLLIFIED VALUE — the production default. The same sub-cell quadrature
// with the hard indicator replaced by the antiderivative of the mollifier the
// SENSITIVITY uses, at the SAME bandwidth. It is the exact volume fraction to
// the same O(1/k) as the hard count, its derivative is the analytic one to
// machine precision, and it removes the piecewise-constant wart named in the
// file header. eps_q shrinks like 1/k, so this is NOT a return to eta: it
// converges to the indicator, which eta never does.
inline double plsm_frac_of_soft(const PlsmFracCache& C, std::size_t v, double eps,
                                double offset = 0.0) {
  const int s = C.slot[v];
  if (s < 0) return -1.0;
  const int kk = C.per_cell();
  const std::size_t o = static_cast<std::size_t>(s) * static_cast<std::size_t>(kk);
  if (plsm_frac_is_far(C, static_cast<std::size_t>(s))) {  // B3 part 3: every term exactly 1, or exactly 0
    double lb, hb;
    plsm_frac_far_bounds(C, static_cast<std::size_t>(s), offset, lb, hb);
    if (hb <= -eps) return static_cast<double>(kk) / static_cast<double>(kk);
    if (lb >= eps) return 0.0 / static_cast<double>(kk);
  }
  const double* ph = plsm_frac_cell(C, static_cast<std::size_t>(s));
  double acc = 0.0;
  if (offset == 0.0) {
    for (int m = 0; m < kk; ++m) acc += plsm_frac_soft_step(ph[m], eps);
  } else {
    for (int m = 0; m < kk; ++m)
      acc += plsm_frac_soft_step(ph[m] + offset * C.psis[o + m], eps);
  }
  return acc / static_cast<double>(kk);
}

// ── the band: dfrac[v] = (1/k^3) SUM_s delta_q(phi_s) ───────────────────────
//
// This is d f_v / d(rigid shift of phi), up to sign, and it is what the
// sensitivity projects and what the constraint's measure rides. Units are 1/mm,
// the same as the old `DH_eta(phi)*|grad phi|`, so every downstream scale is
// unchanged.
inline void plsm_frac_band(const PlsmFracCache& C,
                           const std::vector<double>& gradscale, double h,
                           double eps_mult, std::vector<double>& dfrac,
                           int threads) {
  std::fill(dfrac.begin(), dfrac.end(), 0.0);
  const int kk = C.per_cell();
  plsm_frac_parallel(C.ncell, threads, [&](std::size_t s, int) {
    const std::size_t v = static_cast<std::size_t>(C.cell[s]);
    const double eps = plsm_frac_eps(gradscale[v], h, C.k, eps_mult);
    if (plsm_frac_is_far(C, s)) {  // B3 part 3: every term exactly 0
      double lb, hb;
      plsm_frac_far_bounds(C, s, 0.0, lb, hb);
      if (lb >= eps || hb <= -eps) {
        dfrac[v] = 0.0 / static_cast<double>(kk);
        return;
      }
    }
    const double* ph = plsm_frac_cell(C, s);
    double acc = 0.0;
    for (int m = 0; m < kk; ++m) acc += plsm_frac_delta_q(ph[m], eps);
    dfrac[v] = acc / static_cast<double>(kk);
  });
}

// ── ★ THE PROJECTION, AND WHY IT IS A SCATTER AND NOT Psi^T ─────────────────
//
//     out_i += SUM_v w_v (1/k^3) SUM_s delta_q(phi_s) psi_i(x_s)
//
// `Psi` is built on the CELL-CENTRE lattice, so `Psi^T(w * dfrac)` evaluates
// psi_i at the centre and factors it out of the sub-cell sum. That is the ONLY
// difference between the two, and it is an approximation of exactly the kind
// this file exists to remove — so the exact form is the default and the centre
// form is kept reachable as an ablation with a MEASURED cost (§4(c)(i): 15
// percentage points on a general direction, nothing on a single coefficient).
//
// Two weight vectors are projected in ONE pass because the compliance and the
// volume sensitivities ride the SAME measure and differ only in `w` — the
// identity the whole level-set formulation rests on — so walking the samples
// twice would double the cost to compute the same delta_q.
inline void plsm_frac_scatter(const PlsmFracCache& C, int nx, int ny, int nz,
                              const PlsmKnotLattice& L, PlsmBasisKind basis,
                              const std::vector<double>& gradscale, double h,
                              double eps_mult, const std::vector<double>& wA,
                              std::vector<double>& outA,
                              const std::vector<double>& wB,
                              std::vector<double>& outB, int threads) {
  const std::size_t m = L.count();
  std::fill(outA.begin(), outA.end(), 0.0);
  std::fill(outB.begin(), outB.end(), 0.0);
  // SERIAL (reviewer, 11-28): per-thread accumulators with one chunk per thread
  // made these sums, and so the file, depend on the machine's core count. The
  // pass costs about 0.1 s per whole run at 128, so it runs on one thread and
  // gives the old 1-thread bytes at every thread count.
  (void)threads;
  const int t = 1;
  std::vector<std::vector<double>> accA(static_cast<std::size_t>(t)),
      accB(static_cast<std::size_t>(t));
  for (int q = 0; q < t; ++q) {
    accA[static_cast<std::size_t>(q)].assign(m, 0.0);
    accB[static_cast<std::size_t>(q)].assign(m, 0.0);
  }
  const int kk = C.per_cell();
  const double invk3 = 1.0 / static_cast<double>(kk);
  const double inv = 1.0 / static_cast<double>(C.k);

  plsm_frac_parallel(C.ncell, t, [&](std::size_t s, int tid) {
    const std::size_t v = static_cast<std::size_t>(C.cell[s]);
    const double a = wA[v], b = wB[v];
    if (a == 0.0 && b == 0.0) return;
    const double eps = plsm_frac_eps(gradscale[v], h, C.k, eps_mult);
    // B3 part 3: a far cell with every sample beyond the mollifier adds nothing (the rejection below, proved).
    if (plsm_frac_is_far(C, s)) {
      double lb, hb;
      plsm_frac_far_bounds(C, s, 0.0, lb, hb);
      if (lb >= eps || hb <= -eps) return;
    }
    const double* ph = plsm_frac_cell(C, s);
    // Cheap rejection: no sample of this cell is within the mollifier.
    bool any = false;
    for (int mm = 0; mm < kk && !any; ++mm)
      any = std::fabs(ph[mm]) < eps;
    if (!any) return;

    const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
    const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                   static_cast<std::size_t>(ny));
    const int kz = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                         static_cast<std::size_t>(ny)));
    std::vector<double>& ga = accA[static_cast<std::size_t>(tid)];
    std::vector<double>& gb = accB[static_cast<std::size_t>(tid)];
    std::vector<int> idx;
    std::vector<double> ww;
    std::size_t oo = 0;
    for (int r = 0; r < C.k; ++r) {
      const double z = kz + (r + 0.5) * inv - 0.5;
      for (int q2 = 0; q2 < C.k; ++q2) {
        const double y = j + (q2 + 0.5) * inv - 0.5;
        for (int p = 0; p < C.k; ++p, ++oo) {
          const double dq = plsm_frac_delta_q(ph[oo], eps);
          if (dq == 0.0) continue;
          const double x = i + (p + 0.5) * inv - 0.5;
          idx.clear();
          ww.clear();
          plsm_support_of(L, basis, x, y, z, idx, ww);
          const double ca = a * dq * invk3, cb = b * dq * invk3;
          for (std::size_t e = 0; e < idx.size(); ++e) {
            const std::size_t c = static_cast<std::size_t>(idx[e]);
            ga[c] += ca * ww[e];
            gb[c] += cb * ww[e];
          }
        }
      }
    }
  });

  for (int q = 0; q < t; ++q)
    for (std::size_t c = 0; c < m; ++c) {
      outA[c] += accA[static_cast<std::size_t>(q)][c];
      outB[c] += accB[static_cast<std::size_t>(q)][c];
    }
}

}  // namespace topopt

#endif  // TOPOPT_PLSM_FRAC_HPP_
