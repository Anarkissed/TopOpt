// plsm_mma.hpp — ONE MMA DESIGN UPDATE IN RBF-COEFFICIENT SPACE.
//
// ★ THIS FILE IS A MOVE OUT OF `core/tests/harness/plsm_mma.hpp` (PR 324, ARM 2),
// NOT A REWRITE — the same move `plsm_basis.hpp` and `plsm_kernel.hpp` are, for
// the same reason: the PRODUCTION parametric optimiser drives its coefficients
// with this step, and a production copy of it would be a second MMA. That harness
// header is now a SHIM over this one.
//
// ★ WHY THIS FILE EXISTS AT ALL, STATED PLAINLY. The task says "drive alpha with
// MMA — the production optimiser, not a hand-rolled step." Core HAS an MMA:
// `mma_update` in `core/src/simp/simp.cpp`. It cannot be called here, and the
// reason is structural rather than a matter of visibility:
//
//   std::vector<double> mma_update(MmaState&, int, const VoxelGrid&,
//                                  const DensityFilter&, const std::vector<double>&,
//                                  const std::vector<double>&, double, double,
//                                  double);
//
// It takes a `VoxelGrid` and a `DensityFilter`, enumerates its design set with
// `grid.solid(i,j,k)`, filters both sensitivities through H, and bounds the
// design to [density_min, 1]. Every one of those is a statement about VOXEL
// DENSITIES. An RBF coefficient is not a density, has no voxel, is not filtered,
// and is not bounded by 1 — it is signed and scaled like a distance in mm. There
// is no argument list that makes that call.
//
// ★ SO THIS IS A TRANSCRIPTION, NOT A NEW ALGORITHM, AND IT IS SAID OUT LOUD.
// Every step below is `mma_update`'s step, in its order, with ITS constants —
// asyinit 0.5, asyincr 1.2, asydecr 0.7, albefa 0.1, raa0 1e-5, the 1.001/0.001
// split, the closed-form primal minimiser and the bisection on the dual for the
// single volume constraint. What changed is the DESIGN SET and nothing else:
//
//   voxel densities x_e in [rho_min, 1]   ->   coefficients beta_i in [lo, hi]
//   sensitivities filtered through H      ->   sensitivities already in
//                                              coefficient space by Psi^T
//   design set = grid.solid(i,j,k)        ->   all coefficients
//
// If core's MMA is ever lifted out of simp.cpp to take a plain design vector,
// this file should be deleted and that one called.
//
// ── THE SIGN CONVENTION, WHICH IS THE ONE THING EASY TO GET WRONG ───────────
//
// The ersatz is rho = H_eta(-phi): phi UP means material OUT. Core's MMA assumes
// the design variable UP means material IN (dc <= 0, dv >= 0, constraint
// V(x) <= target). The two are reconciled by optimising
//
//     beta = -alpha
//
// so beta up is phi down is material in, and core's signs carry over unchanged.
// The caller passes dc = dJ/dbeta and dv = dV/dbeta and gets beta back.

#ifndef TOPOPT_PLSM_MMA_HPP_
#define TOPOPT_PLSM_MMA_HPP_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

namespace topopt {

struct PlsmMmaState {
  std::vector<double> xold1;
  std::vector<double> xold2;
  std::vector<double> low;
  std::vector<double> upp;
};

// One update. `x` is beta, `dc` = dJ/dbeta (<= 0 where material helps), `dv` =
// dV/dbeta (>= 0), `g0` = V(x) - target. `move` is a fraction of xrange.
//
// `asy_box` > 0 (TEST, "Teaching the optimiser smooth shapes" fix 1): the asymptotes start
// asy_box move boxes from x and stay within 0.5 .. 10 asy_box boxes, instead of 0.5 xrange
// (about 680 mm on the v4 stand, against a box of about 3 mm) within 0.01 .. 10 xrange. With
// symmetric asymptotes at distance s a knot moves s (sqrt(rho) - 1) / (sqrt(rho) + 1), rho its
// stiffness-per-volume over the volume price: far asymptotes send every knot past about 2 %
// imbalance to the box edge (the log check: about 95 % at the box every step, the direction set
// by the knot-scale noise); near ones size each move by how strongly the part wants it.
// 0 = today's step, the same bytes. `asy_floor` (near only): how near MMA's own rule may pull an asymptote,
// in move boxes (0.5 = as merged; PlsmOptions::mma_asymptote_floor).
inline std::vector<double> plsm_mma_update(PlsmMmaState& st, int mma_iter,
                                           const std::vector<double>& x,
                                           const std::vector<double>& dc_in,
                                           const std::vector<double>& dv,
                                           double g0, double xmin, double xmax,
                                           double move, double asy_box = 0.0,
                                           double asy_floor = 0.5) {
  const std::size_t N = x.size();
  std::vector<double> dc = dc_in;

  // Scale-invariance, for the reason core's copy gives: raa0 is a FIXED 1e-5 and
  // the compliance sensitivity here is ~1e-8 in absolute terms, so without this
  // the regulariser drives p0/q0 instead of the objective.
  double dc_scale = 0.0;
  for (double v : dc) dc_scale = std::max(dc_scale, std::fabs(v));
  if (dc_scale > 0.0)
    for (double& v : dc) v /= dc_scale;

  const double xrange = xmax - xmin;
  const double asyinit = 0.5, asyincr = 1.2, asydecr = 0.7;
  const double albefa = 0.1, raa0 = 1e-5;

  if (st.low.size() != N) {
    st.low.assign(N, 0.0);
    st.upp.assign(N, 0.0);
  }

  // 1. Moving asymptotes. (asy_box > 0: the same rule with near distances, above.) Today's
  // expressions are kept AS WRITTEN on the default path: the compiler fuses `xe - asyinit *
  // xrange` into one rounding, and a distance computed beforehand changed the last bit (Top
  // Motor Mount at 32 moved off its bytes, 12-01).
  const bool near = asy_box > 0.0;
  const double box = move * xrange;
  for (std::size_t e = 0; e < N; ++e) {
    const double xe = x[e];
    if (mma_iter <= 2 || st.xold1.size() != N || st.xold2.size() != N) {
      if (near) {
        st.low[e] = xe - asy_box * box;
        st.upp[e] = xe + asy_box * box;
      } else {
        st.low[e] = xe - asyinit * xrange;
        st.upp[e] = xe + asyinit * xrange;
      }
    } else {
      const double s = (xe - st.xold1[e]) * (st.xold1[e] - st.xold2[e]);
      const double gamma = (s < 0.0) ? asydecr : (s > 0.0) ? asyincr : 1.0;
      double L = xe - gamma * (st.xold1[e] - st.low[e]);
      double U = xe + gamma * (st.upp[e] - st.xold1[e]);
      if (near) {
        L = std::min(L, xe - asy_floor * box);
        L = std::max(L, xe - 10.0 * asy_box * box);
        U = std::max(U, xe + asy_floor * box);
        U = std::min(U, xe + 10.0 * asy_box * box);
      } else {
        L = std::min(L, xe - 0.01 * xrange);
        L = std::max(L, xe - 10.0 * xrange);
        U = std::max(U, xe + 0.01 * xrange);
        U = std::min(U, xe + 10.0 * xrange);
      }
      st.low[e] = L;
      st.upp[e] = U;
    }
  }

  // 2. Separable convex coefficients and the move box.
  std::vector<double> p0(N, 0.0), q0(N, 0.0), p1(N, 0.0), q1(N, 0.0);
  std::vector<double> alo(N, 0.0), bhi(N, 0.0);
  double b = -g0;
  for (std::size_t e = 0; e < N; ++e) {
    const double xe = x[e];
    const double L = st.low[e], U = st.upp[e];
    const double ux1 = U - xe, xl1 = xe - L;
    const double dcp = std::max(dc[e], 0.0), dcm = std::max(-dc[e], 0.0);
    const double dvp = std::max(dv[e], 0.0), dvm = std::max(-dv[e], 0.0);
    p0[e] = ux1 * ux1 * (1.001 * dcp + 0.001 * dcm + raa0 / xrange);
    q0[e] = xl1 * xl1 * (0.001 * dcp + 1.001 * dcm + raa0 / xrange);
    p1[e] = ux1 * ux1 * (1.001 * dvp + 0.001 * dvm + raa0 / xrange);
    q1[e] = xl1 * xl1 * (0.001 * dvp + 1.001 * dvm + raa0 / xrange);
    b += p1[e] / ux1 + q1[e] / xl1;
    alo[e] = std::max({xmin, L + albefa * (xe - L), xe - move * xrange});
    bhi[e] = std::min({xmax, U - albefa * (U - xe), xe + move * xrange});
    if (bhi[e] < alo[e]) bhi[e] = alo[e];
  }

  // 3. Dual solve for the single constraint.
  auto candidate = [&](double lambda) {
    std::vector<double> xnew(N, 0.0);
    for (std::size_t e = 0; e < N; ++e) {
      const double pl = std::sqrt(p0[e] + lambda * p1[e]);
      const double ql = std::sqrt(q0[e] + lambda * q1[e]);
      double xt = (pl + ql) > 0.0
                      ? (pl * st.low[e] + ql * st.upp[e]) / (pl + ql)
                      : x[e];
      if (xt < alo[e]) xt = alo[e];
      if (xt > bhi[e]) xt = bhi[e];
      xnew[e] = xt;
    }
    return xnew;
  };
  auto gval = [&](const std::vector<double>& xx) {
    double s = 0.0;
    for (std::size_t e = 0; e < N; ++e)
      s += p1[e] / (st.upp[e] - xx[e]) + q1[e] / (xx[e] - st.low[e]);
    return s - b;
  };
  double lambda = 0.0;
  if (gval(candidate(0.0)) > 0.0) {
    double l1 = 0.0, l2 = 1.0;
    while (l2 < 1e30 && gval(candidate(l2)) > 0.0) l2 *= 2.0;
    for (int it = 0; it < 100 && (l2 - l1) > 1e-9 * (1.0 + l1 + l2); ++it) {
      const double lmid = 0.5 * (l1 + l2);
      if (gval(candidate(lmid)) > 0.0) l1 = lmid; else l2 = lmid;
    }
    lambda = 0.5 * (l1 + l2);
  }
  std::vector<double> xnew = candidate(lambda);

  st.xold2 = st.xold1;
  st.xold1 = x;
  return xnew;
}

// ── STAGE 4: THE SAME STEP WITH m CONSTRAINTS AT ONCE ───────────────────────
//
// `plsm_mma_update` above holds ONE constraint and solves its dual by bisection.
// Stage 4 puts the rules INSIDE the loop (volume, smallest size, overhang,
// perimeter, connectivity), so the step must hold m inequality constraints
// g_i(x) <= 0 at once. `plsm_mma_update_m` is that step.
//
// ★ m = 1 IS DELEGATED, NOT RE-SOLVED. With one constraint the general entry
// point calls `plsm_mma_update` itself, so today's optimiser is byte-identical
// whichever entry point a caller uses. A Newton dual cannot reproduce a
// bisection to the last bit, so delegation is the only honest way to promise
// the same bytes. `plsm_mma_update_general` is the m-constraint solver with no
// delegation (tests call it at m = 1 to check it agrees with the bisection).
//
// What is the SAME as the one-constraint step: the asymptote rule (asyinit 0.5,
// asyincr 1.2, asydecr 0.7, clamps 0.01..10 xrange), albefa 0.1, raa0 1e-5, the
// 1.001/0.001 split for every function and the move box. The objective is
// rescaled to max |grad| = 1 in the variables normalised to [0, 1].
//
// What is NEW, and why:
//  * the subproblem is solved by Svanberg's primal-dual interior-point method
//    (his "subsolv"; see step 3 in the function), in place of the projected
//    Newton on the dual it had until 2026-11-28, which stopped at lambda = 0
//    with a constraint broken when most variables sat on their move bounds;
//  * Svanberg's artificial variables y_i >= 0 with cost c_i y_i + y_i^2 / 2
//    (d_i = 1, c_i = `c_art`, default 1e4): if the move box cannot reach
//    feasibility in one step, the subproblem is still solvable, lambda_i stops
//    at c_i + y_i instead of running to infinity, and the step moves as far
//    toward feasibility as the box allows. Constraints should be scaled to
//    order 1 so that c_art = 1e4 is "large" against the objective, rescaled to
//    max |grad| = 1 in the variables normalised to [0, 1].
//
// Inputs: dg[i] is dg_i/dx (size N each), g[i] is g_i(x) (<= 0 is feasible).

struct PlsmMmaMInfo {
  std::vector<double> lambda;  // dual multipliers, in the RESCALED objective's units
  std::vector<double> y;       // artificial variables (0 when the step is feasible)
  double obj_scale = 1.0;      // max |dc| x range; lambda * obj_scale is the true multiplier
  int dual_iters = 0;          // Newton iterations of the interior-point solve, all stages
  double dual_proj_grad = 0.0; // the largest relaxed-KKT residual at exit
  bool converged = true;       // false: a stage hit its iteration cap (200; 3000 in all)
                               // or no step lowered the residual; the step returned is
                               // the last interior point, NOT a silent lambda = 0
  bool delegated = false;      // true when m = 1 went to plsm_mma_update
};

namespace plsm_mma_detail {
// Dense solve A z = r (k <= ~8), partial pivoting. False on a vanishing pivot.
inline bool dense_solve(std::vector<double> A, std::vector<double> r,
                        std::size_t k, std::vector<double>& z) {
  for (std::size_t c = 0; c < k; ++c) {
    std::size_t piv = c;
    for (std::size_t i = c + 1; i < k; ++i)
      if (std::fabs(A[i * k + c]) > std::fabs(A[piv * k + c])) piv = i;
    if (!(std::fabs(A[piv * k + c]) > 0.0)) return false;
    if (piv != c) {
      for (std::size_t j = 0; j < k; ++j) std::swap(A[c * k + j], A[piv * k + j]);
      std::swap(r[c], r[piv]);
    }
    for (std::size_t i = c + 1; i < k; ++i) {
      const double f = A[i * k + c] / A[c * k + c];
      for (std::size_t j = c; j < k; ++j) A[i * k + j] -= f * A[c * k + j];
      r[i] -= f * r[c];
    }
  }
  z.assign(k, 0.0);
  for (std::size_t c = k; c-- > 0;) {
    double s = r[c];
    for (std::size_t j = c + 1; j < k; ++j) s -= A[c * k + j] * z[j];
    z[c] = s / A[c * k + c];
    if (!std::isfinite(z[c])) return false;
  }
  return true;
}
}  // namespace plsm_mma_detail

inline std::vector<double> plsm_mma_update_general(
    PlsmMmaState& st, int mma_iter, const std::vector<double>& x,
    const std::vector<double>& dc_in,
    const std::vector<std::vector<double>>& dg, const std::vector<double>& g,
    double xmin, double xmax, double move, PlsmMmaMInfo* info = nullptr,
    double c_art = 1e4) {
  const std::size_t N = x.size();
  const std::size_t m = g.size();
  if (dc_in.size() != N || dg.size() != m)
    throw std::invalid_argument("plsm_mma_update_general: size mismatch");
  for (const auto& d : dg)
    if (d.size() != N)
      throw std::invalid_argument("plsm_mma_update_general: dg size mismatch");

  const double xrange = xmax - xmin;
  // The objective is rescaled so that max |dc| x xrange = 1: max |grad| = 1 in
  // the variables NORMALISED to [0, 1], the scaling Svanberg's settings (the cost
  // c_art of an artificial variable included) assume. Rescaling to max |dc| = 1
  // in the RAW variables inflated the objective against the constraints by
  // xrange: on a linear objective with two active constraints at variable scale
  // 1000 the multipliers needed passed c_art and the step left both constraints
  // broken (to_stage4_mma check (d), 2026-11-28). With this rescale the
  // subproblem is the same at any variable scale.
  std::vector<double> dc = dc_in;
  double dc_scale = 0.0;
  for (double v : dc) dc_scale = std::max(dc_scale, std::fabs(v));
  if (xrange > 0.0) dc_scale *= xrange;
  if (dc_scale > 0.0)
    for (double& v : dc) v /= dc_scale;

  const double asyinit = 0.5, asyincr = 1.2, asydecr = 0.7;
  const double albefa = 0.1, raa0 = 1e-5;

  if (st.low.size() != N) {
    st.low.assign(N, 0.0);
    st.upp.assign(N, 0.0);
  }

  // 1. Moving asymptotes: the one-constraint step's rule, unchanged.
  for (std::size_t e = 0; e < N; ++e) {
    const double xe = x[e];
    if (mma_iter <= 2 || st.xold1.size() != N || st.xold2.size() != N) {
      st.low[e] = xe - asyinit * xrange;
      st.upp[e] = xe + asyinit * xrange;
    } else {
      const double s = (xe - st.xold1[e]) * (st.xold1[e] - st.xold2[e]);
      const double gamma = (s < 0.0) ? asydecr : (s > 0.0) ? asyincr : 1.0;
      double L = xe - gamma * (st.xold1[e] - st.low[e]);
      double U = xe + gamma * (st.upp[e] - st.xold1[e]);
      L = std::min(L, xe - 0.01 * xrange);
      L = std::max(L, xe - 10.0 * xrange);
      U = std::max(U, xe + 0.01 * xrange);
      U = std::min(U, xe + 10.0 * xrange);
      st.low[e] = L;
      st.upp[e] = U;
    }
  }

  // 2. Separable convex coefficients for the objective and each constraint.
  std::vector<double> p0(N, 0.0), q0(N, 0.0), alo(N, 0.0), bhi(N, 0.0);
  std::vector<std::vector<double>> pc(m, std::vector<double>(N, 0.0)),
      qc(m, std::vector<double>(N, 0.0));
  std::vector<double> b(m, 0.0);
  for (std::size_t i = 0; i < m; ++i) b[i] = -g[i];
  for (std::size_t e = 0; e < N; ++e) {
    const double xe = x[e];
    const double L = st.low[e], U = st.upp[e];
    const double ux1 = U - xe, xl1 = xe - L;
    const double dcp = std::max(dc[e], 0.0), dcm = std::max(-dc[e], 0.0);
    p0[e] = ux1 * ux1 * (1.001 * dcp + 0.001 * dcm + raa0 / xrange);
    q0[e] = xl1 * xl1 * (0.001 * dcp + 1.001 * dcm + raa0 / xrange);
    for (std::size_t i = 0; i < m; ++i) {
      const double dp = std::max(dg[i][e], 0.0), dm = std::max(-dg[i][e], 0.0);
      pc[i][e] = ux1 * ux1 * (1.001 * dp + 0.001 * dm + raa0 / xrange);
      qc[i][e] = xl1 * xl1 * (0.001 * dp + 1.001 * dm + raa0 / xrange);
      b[i] += pc[i][e] / ux1 + qc[i][e] / xl1;
    }
    alo[e] = std::max({xmin, L + albefa * (xe - L), xe - move * xrange});
    bhi[e] = std::min({xmax, U - albefa * (U - xe), xe + move * xrange});
    if (bhi[e] < alo[e]) bhi[e] = alo[e];
  }

  // 3. THE SUBPROBLEM, BY SVANBERG'S PRIMAL-DUAL INTERIOR-POINT METHOD (his
  //    "subsolv": K. Svanberg, "MMA and GCMMA - two methods for nonlinear
  //    optimization", KTH notes, 2007, section 5), written from its equations
  //    (TOReview's ruling, 2026-11-28 22:17Z). Settings a0 = 1, a_i = 0,
  //    c_i = c_art, d_i = 1 (z then decouples and goes to 0). The KKT conditions
  //    with every complementarity relaxed to eps are solved by Newton steps on the
  //    system reduced to the m multipliers:
  //      [G Dx^-1 G^T + diag(1/Dy + s/lambda)] dlambda
  //          = d_lambda + d_y / Dy - G (d_x / Dx),
  //    with G_ie = p_ie / (U-x)^2 - q_ie / (x-L)^2, Dx = 2 (P/(U-x)^3 + Q/(x-L)^3)
  //    + xi/(x-alpha) + eta/(beta-x), Dy = d + mu/y; then dx, dy and the
  //    complementarity updates. Each step goes at most 0.99 of the way to any
  //    bound (the 1.01 factor) and is halved until the residual norm falls;
  //    eps runs 1, 0.1, ... down to kEpsMin. Serial and in a fixed order.
  //    It replaces a projected Newton on the concave dual with a line search,
  //    which on the stage 6 beam (most variables on their move bounds, the dual
  //    piecewise flat) stopped at lambda = 0 with a constraint broken on half
  //    the iterations. A variable whose box is empty is held at it.
  const double a0 = 1.0, d_art = 1.0;
  constexpr double kEpsMin = 1e-12;
  constexpr int kStageCap = 200, kTotalCap = 3000, kHalvings = 50;
  std::vector<char> fixed(N, 0);
  for (std::size_t e = 0; e < N; ++e)
    fixed[e] = (bhi[e] - alo[e] > 1e-14 * (1.0 + std::fabs(xrange))) ? 0 : 1;

  struct Ip {
    std::vector<double> x, xsi, eta, y, lam, mu, s;
    double z = 1.0, zet = 1.0;
  };
  Ip v;
  v.x.assign(N, 0.0);
  v.xsi.assign(N, 0.0);
  v.eta.assign(N, 0.0);
  for (std::size_t e = 0; e < N; ++e) {
    if (fixed[e]) {
      v.x[e] = alo[e];
      continue;
    }
    v.x[e] = 0.5 * (alo[e] + bhi[e]);
    v.xsi[e] = std::max(1.0, 1.0 / (v.x[e] - alo[e]));
    v.eta[e] = std::max(1.0, 1.0 / (bhi[e] - v.x[e]));
  }
  v.y.assign(m, 1.0);
  v.lam.assign(m, 1.0);
  v.mu.assign(m, std::max(1.0, 0.5 * c_art));
  v.s.assign(m, 1.0);

  // The residual of the relaxed KKT system: its norm, and its largest entry.
  auto residual = [&](const Ip& w, double eps, double& rmax) {
    double r2 = 0.0;
    rmax = 0.0;
    auto acc = [&](double r) {
      r2 += r * r;
      rmax = std::max(rmax, std::fabs(r));
    };
    std::vector<double> gv(m, 0.0);
    for (std::size_t e = 0; e < N; ++e) {
      const double ux = st.upp[e] - w.x[e], xl = w.x[e] - st.low[e];
      double P = p0[e], Q = q0[e];
      for (std::size_t i = 0; i < m; ++i) {
        P += w.lam[i] * pc[i][e];
        Q += w.lam[i] * qc[i][e];
        gv[i] += pc[i][e] / ux + qc[i][e] / xl;
      }
      if (fixed[e]) continue;
      acc(P / (ux * ux) - Q / (xl * xl) - w.xsi[e] + w.eta[e]);
      acc(w.xsi[e] * (w.x[e] - alo[e]) - eps);
      acc(w.eta[e] * (bhi[e] - w.x[e]) - eps);
    }
    for (std::size_t i = 0; i < m; ++i) {
      acc(c_art + d_art * w.y[i] - w.mu[i] - w.lam[i]);
      acc(gv[i] - w.y[i] + w.s[i] - b[i]);
      acc(w.mu[i] * w.y[i] - eps);
      acc(w.lam[i] * w.s[i] - eps);
    }
    acc(a0 - w.zet);
    acc(w.zet * w.z - eps);
    return std::sqrt(r2);
  };

  bool ip_ok = true;
  int newton_total = 0;
  double rmax = 0.0;
  std::vector<double> Gm(m * N, 0.0), delx(N, 0.0), diagx(N, 0.0), gvec(m, 0.0);
  for (double eps = 1.0; eps > 0.5 * kEpsMin; eps *= 0.1) {
    double rnorm = residual(v, eps, rmax);
    int stage_it = 0;
    while (rmax > 0.9 * eps && stage_it < kStageCap && newton_total < kTotalCap) {
      ++stage_it;
      ++newton_total;
      // The reduced Newton system.
      std::fill(gvec.begin(), gvec.end(), 0.0);
      for (std::size_t e = 0; e < N; ++e) {
        const double ux = st.upp[e] - v.x[e], xl = v.x[e] - st.low[e];
        double P = p0[e], Q = q0[e];
        for (std::size_t i = 0; i < m; ++i) {
          P += v.lam[i] * pc[i][e];
          Q += v.lam[i] * qc[i][e];
          gvec[i] += pc[i][e] / ux + qc[i][e] / xl;
        }
        if (fixed[e]) {
          for (std::size_t i = 0; i < m; ++i) Gm[i * N + e] = 0.0;
          delx[e] = 0.0;
          diagx[e] = 1.0;
          continue;
        }
        const double ux2 = ux * ux, xl2 = xl * xl, xa = v.x[e] - alo[e], bx = bhi[e] - v.x[e];
        for (std::size_t i = 0; i < m; ++i) Gm[i * N + e] = pc[i][e] / ux2 - qc[i][e] / xl2;
        delx[e] = P / ux2 - Q / xl2 - eps / xa + eps / bx;
        diagx[e] = 2.0 * (P / (ux2 * ux) + Q / (xl2 * xl)) + v.xsi[e] / xa + v.eta[e] / bx;
      }
      std::vector<double> dely(m), diagy(m), dellam(m), blam(m), A(m * m, 0.0), dlam(m, 0.0);
      for (std::size_t i = 0; i < m; ++i) {
        dely[i] = c_art + d_art * v.y[i] - v.lam[i] - eps / v.y[i];
        diagy[i] = d_art + v.mu[i] / v.y[i];
        dellam[i] = gvec[i] - v.y[i] - b[i] + eps / v.lam[i];
        double gdx = 0.0;
        for (std::size_t e = 0; e < N; ++e)
          if (!fixed[e]) gdx += Gm[i * N + e] * delx[e] / diagx[e];
        blam[i] = dellam[i] + dely[i] / diagy[i] - gdx;
        for (std::size_t j = 0; j <= i; ++j) {
          double sum = 0.0;
          for (std::size_t e = 0; e < N; ++e)
            if (!fixed[e]) sum += Gm[i * N + e] * Gm[j * N + e] / diagx[e];
          A[i * m + j] = A[j * m + i] = sum;
        }
        A[i * m + i] += v.s[i] / v.lam[i] + 1.0 / diagy[i];
      }
      if (m > 0 && !plsm_mma_detail::dense_solve(A, blam, m, dlam)) {
        ip_ok = false;
        break;
      }
      const double delz = a0 - eps / v.z;
      const double dz = -delz * v.z / v.zet;
      Ip d;
      d.x.assign(N, 0.0);
      d.xsi.assign(N, 0.0);
      d.eta.assign(N, 0.0);
      for (std::size_t e = 0; e < N; ++e) {
        if (fixed[e]) continue;
        double gl = 0.0;
        for (std::size_t i = 0; i < m; ++i) gl += Gm[i * N + e] * dlam[i];
        const double xa = v.x[e] - alo[e], bx = bhi[e] - v.x[e];
        d.x[e] = -delx[e] / diagx[e] - gl / diagx[e];
        d.xsi[e] = -v.xsi[e] + eps / xa - v.xsi[e] * d.x[e] / xa;
        d.eta[e] = -v.eta[e] + eps / bx + v.eta[e] * d.x[e] / bx;
      }
      d.y.assign(m, 0.0);
      d.lam = dlam;
      d.mu.assign(m, 0.0);
      d.s.assign(m, 0.0);
      for (std::size_t i = 0; i < m; ++i) {
        d.y[i] = -dely[i] / diagy[i] + dlam[i] / diagy[i];
        d.mu[i] = -v.mu[i] + eps / v.y[i] - v.mu[i] * d.y[i] / v.y[i];
        d.s[i] = -v.s[i] + eps / v.lam[i] - v.s[i] * dlam[i] / v.lam[i];
      }
      d.z = dz;
      d.zet = -v.zet + eps / v.z - v.zet * dz / v.z;
      // The longest step that keeps every positive quantity positive (0.99 of the
      // way), never more than a full Newton step.
      double stm = 1.0;
      auto keep_pos = [&](double val, double dv) { stm = std::max(stm, -1.01 * dv / val); };
      for (std::size_t e = 0; e < N; ++e) {
        if (fixed[e]) continue;
        keep_pos(v.xsi[e], d.xsi[e]);
        keep_pos(v.eta[e], d.eta[e]);
        stm = std::max(stm, -1.01 * d.x[e] / (v.x[e] - alo[e]));
        stm = std::max(stm, 1.01 * d.x[e] / (bhi[e] - v.x[e]));
      }
      for (std::size_t i = 0; i < m; ++i) {
        keep_pos(v.y[i], d.y[i]);
        keep_pos(v.lam[i], d.lam[i]);
        keep_pos(v.mu[i], d.mu[i]);
        keep_pos(v.s[i], d.s[i]);
      }
      keep_pos(v.z, d.z);
      keep_pos(v.zet, d.zet);
      double steg = 1.0 / stm;
      // Halve until the residual norm falls.
      Ip t = v;
      double rnew = 2.0 * rnorm, rmax_new = rmax;
      int halvings = 0;
      while (rnew > rnorm && halvings < kHalvings) {
        ++halvings;
        for (std::size_t e = 0; e < N; ++e) {
          if (fixed[e]) continue;
          t.x[e] = v.x[e] + steg * d.x[e];
          t.xsi[e] = v.xsi[e] + steg * d.xsi[e];
          t.eta[e] = v.eta[e] + steg * d.eta[e];
        }
        for (std::size_t i = 0; i < m; ++i) {
          t.y[i] = v.y[i] + steg * d.y[i];
          t.lam[i] = v.lam[i] + steg * d.lam[i];
          t.mu[i] = v.mu[i] + steg * d.mu[i];
          t.s[i] = v.s[i] + steg * d.s[i];
        }
        t.z = v.z + steg * d.z;
        t.zet = v.zet + steg * d.zet;
        rnew = residual(t, eps, rmax_new);
        steg *= 0.5;
      }
      if (!(rnew <= rnorm)) {
        ip_ok = false;  // no step lowered the residual
        break;
      }
      v = t;
      rnorm = rnew;
      rmax = rmax_new;
    }
    if (!ip_ok) break;
    if (rmax > 0.9 * eps) {
      ip_ok = false;  // a stage ran out of iterations
      break;
    }
  }

  std::vector<double> xnew = v.x;
  if (info) {
    // An interior point never sets a multiplier exactly to 0: a constraint with
    // clear slack s_i keeps lambda_i = eps / s_i (3e-12 on check (b3)). It is
    // REPORTED as 0 when the slack is clear (s_i > 1e-6) and lambda_i s_i is at
    // the last eps; the step itself is untouched.
    info->lambda = v.lam;
    for (std::size_t i = 0; i < m; ++i)
      if (v.s[i] > 1e-6 && v.lam[i] * v.s[i] <= 10.0 * kEpsMin) info->lambda[i] = 0.0;
    info->y = v.y;
    info->obj_scale = dc_scale > 0.0 ? dc_scale : 1.0;
    info->dual_iters = newton_total;
    info->dual_proj_grad = rmax;  // the largest KKT residual at exit
    info->converged = ip_ok;
    info->delegated = false;
  }

  st.xold2 = st.xold1;
  st.xold1 = x;
  return xnew;
}

// The general entry point. m = 1 delegates to `plsm_mma_update` (same bytes as
// today); m >= 2 (or m = 0) runs the m-dimensional dual above.
inline std::vector<double> plsm_mma_update_m(
    PlsmMmaState& st, int mma_iter, const std::vector<double>& x,
    const std::vector<double>& dc, const std::vector<std::vector<double>>& dg,
    const std::vector<double>& g, double xmin, double xmax, double move,
    PlsmMmaMInfo* info = nullptr, double c_art = 1e4) {
  if (g.size() == 1 && dg.size() == 1) {
    if (info) {
      *info = PlsmMmaMInfo{};
      info->delegated = true;
    }
    return plsm_mma_update(st, mma_iter, x, dc, dg[0], g[0], xmin, xmax, move);
  }
  return plsm_mma_update_general(st, mma_iter, x, dc, dg, g, xmin, xmax, move,
                                 info, c_art);
}

}  // namespace topopt

#endif  // TOPOPT_PLSM_MMA_HPP_
