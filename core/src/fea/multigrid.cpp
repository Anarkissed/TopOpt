// Geometric-multigrid-preconditioned Conjugate Gradient solver for the voxel
// FEA linear system Ku=f (handoff 072). The Jacobi-preconditioned CG in
// assembly.cpp averages ~550 iterations at 64^3; the profile (handoff 071)
// named geometric multigrid as the 10-100x lever. This file implements a
// standard V-cycle multigrid used as the CG preconditioner (MG-preconditioned
// CG), the robust choice for SIMP FEA.
//
// Design (justified in docs/handoffs/072-geometric-multigrid-solver.md):
//   * Hierarchy — vertex (node) coarsening by 2x per axis: a coarse node
//     coincides with every other fine node. Trilinear interpolation is the
//     prolongation P (coarse -> fine); restriction is its transpose R = P^T
//     (full weighting) — the variational pair.
//   * Coarse operator — GALERKIN A_c = P^T A P (rediscretisation is cheaper but
//     less robust under the SIMP soft-void modulus contrast rho_min^p; Galerkin
//     inherits the density-graded stiffness automatically, which is why it is
//     the standard robust choice and the one the task calls for).
//   * Smoother — damped Jacobi (omega=0.6, kPreSmooth pre + kPostSmooth post
//     sweeps; 1+1 today). Symmetric smoother + equal pre/post sweeps + R=P^T +
//     SPD coarse solve => the V-cycle is a symmetric positive-definite operator,
//     so it is a valid CG preconditioner. (This line read "2 pre + 2 post" until
//     the multigrid-component-sweep task; the constants below have been 1+1
//     since, and the comment had drifted. It now names them rather than
//     restating a number that can go stale again.)
//   * Dirichlet BCs and void DOFs — the hierarchy is built on the SAME BC-reduced,
//     void-gated operator the Jacobi-CG path solves (fea_detail::assemble_reduced
//     + void_dof_survivors). A coarse node-DOF is active iff its coincident fine
//     node-DOF is active, so fixed/void DOFs propagate up every level.
//   * Coarsest level — solved exactly with a cached SimplicialLDLT factorisation.
//
// CORRECTNESS: MG-CG solves the identical reduced system Kgg u = rg as
// fea_solve_cg, to the same relative-residual tolerance, so it converges to the
// same u. If the hierarchy cannot be built (grid not 2x-divisible, coarsest too
// large) or MG-CG fails to converge / produces a non-finite field, the solver
// FALLS BACK to the exact Jacobi-CG path rather than return a wrong or
// unconverged answer.

#include "topopt/fea.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "topopt/coarsen.hpp"

#include <Eigen/Dense>
#include <Eigen/IterativeLinearSolvers>
#include <Eigen/SparseCholesky>
#include <Eigen/SparseCore>

#include "algebraic_coarsen.hpp"
#include "fea_matfree.hpp"
#include "geneo.hpp"
#include "recycle.hpp"
#include "fea_reduced.hpp"

namespace topopt {

namespace {

using fea_detail::ReducedSystem;
using fea_detail::SpMat;
using fea_detail::Vec;
using Trip = Eigen::Triplet<double>;

// --- Multigrid tuning constants ------------------------------------------
constexpr double kJacobiOmega = 0.6;   // damped-Jacobi smoother weight
constexpr int kPreSmooth = 1;          // pre-smoothing sweeps (== post: SPD V-cycle)
constexpr int kPostSmooth = 1;         // 1+1 is the most wall-efficient on these grids
constexpr int kCoarseExtraSmooth = 0;  // extra sweeps below the finest level: none
constexpr int kCycleGamma = 1;         // 1 = V-cycle (the only cycle shipped)
// The coarsenability constants live in topopt/coarsen.hpp so the SEAM that pads
// the grid (expand_design_domain) and this SOLVER that enforces the rule cannot
// drift (handoff: multigrid-coarsenability-padding). Local aliases keep the hot
// loops below reading the short names.
constexpr int kMinCoarseElems = kMgMinCoarseElems;  // stop coarsening below this many elems/axis
constexpr int kCoarseDofCap = kMgCoarseDofCap;      // coarsest solved directly; cap its size
constexpr int kMinLevels = kMgMinLevels;            // < 2 usable levels -> not worth MG, fall back

// MG-CG iteration budget before giving up and falling back to Jacobi-CG. On
// well-conditioned / coherent SIMP fields MG-CG converges in ~10-30 iterations;
// under adversarial random high-contrast coefficients geometric MG degrades and
// can need thousands of iterations (much SLOWER than Jacobi). Rather than grind
// through that, bail after this budget and let the exact Jacobi-CG fallback
// finish.
//
// RAISED 100 -> 300 (handoff 128). The stagnation diagnosis (125) measured a
// BORDERLINE band of real design-box + clearance systems whose V-cycle DOES
// contract but slowly: they need ~120-300 cycles (their Jacobi fallback converged
// in <= ~20 k iters, i.e. the operator is well-posed, just weakly preconditioned
// by geometric MG). At the old 100-cycle budget those bailed to Jacobi every
// solve; at 300 they now CARRY MG at a fraction of the Jacobi cost. Healthy grids
// still converge in ~11-40 cycles (§1b of 125) — far under both budgets — so
// raising the ceiling is byte-identical for them (the budget is never reached).
// The genuinely pathological end (occ0.4+hole; §1d) does not converge even at
// 2000 cycles, so it still bails — but now it bails at most 3 times before the
// 127 stagnation LATCH stops even building the hierarchy. There is deliberately
// NO within-solve early residual/rate bail: 127 MEASURED that no early signature
// separates slow-but-converging (relative residual 2-8 at iter 15, converges by
// ~60-90) from truly stagnating, and the binding rule is never to abandon a solve
// MG would have solved. The only cutoffs are this full-cycle budget and the
// wall-clock guard below (a coarse safety net, not a convergence signal).
constexpr int kMgIterBudget = 300;
// TO stage 5: the stall rule for its stable smoothers, which run to the caller's
// cap instead of the budget above. The window's best relative residual must be
// at most kStage5Gain x the previous checkpoint's: first after kStage5FirstWindow
// cycles, then every kStage5Window. The long first window is measured, not
// guessed: on Top Motor Mount (geometric hierarchy, stable Jacobi) CG's residual
// RISES to about 10x its start over the first ~400 cycles before it falls (CG
// minimises the energy error, not the residual), and reaches 1e-4 at 1,227; a
// 250-cycle window abandoned that solve to the l1 retry. A true stall (a loaded
// piece cut off from every support) still stops by cycle 1,500.
constexpr int kStage5FirstWindow = 1000;
constexpr int kStage5Window = 500;
constexpr double kStage5Gain = 0.5;

// Per-attempt wall-clock guard. DEFAULT 0 = DISABLED: the deterministic
// cycle budget (kMgIterBudget) is the sole bound. A fixed seconds value
// cannot sit "far above the converging envelope" at every scale — on a
// 128³ production grid one V-cycle costs ~1-2 s, so a legitimately
// converging borderline solve (200-300 cycles) takes 5-10 MINUTES; any
// wall cutoff below that kills exactly the solves budget-300 exists to
// rescue, and does so non-deterministically (thermal variation moves
// the trip point run to run). Worst case disabled: one stagnating
// attempt burns the full cycle budget, at most kMgLatchThreshold times
// per run before the latch stops building. Set > 0 explicitly only as
// an opt-in pathology net.
constexpr double kMgAttemptWallGuardSec = 0.0;

// --- Per-run multigrid stagnation LATCH (handoff 127, Amendment 2) -----------
// A high-contrast SIMP field (the ~1e-9 design-box + clearance-void case) can
// make the V-cycle stagnate: the hierarchy BUILDS but MG-CG never contracts, so it
// burns the full kMgIterBudget before falling back — and pays the expensive
// hierarchy build on EVERY solve of the run for nothing. The latch stops that:
// after kMgLatchThreshold consecutive STAGNATED solves (built a hierarchy but hit
// the budget without converging), stop attempting MG for the rest of the run —
// skip the build, go straight to the matrix-free Jacobi-CG. State is thread-local
// and RESET at run start by the driver (fea_matfree_reset_mg_stagnation_latch); a
// solve that DOES converge resets the consecutive counter, so a healthy run never
// latches and is bit-identical to before. Deterministic; cg_multigrid stays 0 in
// iterations.csv while latched. The build is ~60% of a stagnating solve, so
// skipping it is the dominant saving (measured ~2.5x faster once latched).
//
// NO EARLY (within-solve) FAST-FAIL. An earlier revision bailed a solve to Jacobi
// once its residual was still above a threshold after a probe iteration. Measured
// on real design-box solves that was UNSAFE: they routinely sit at relative
// residual 2-8 at iter 15 (a CG transient under a weak V-cycle) yet converge by
// iter ~60-90 — well within the budget. No early residual signature separates
// "slow-but-converging" from "stagnating" on these systems, and the binding rule
// is never to abandon a solve MG would have solved. So the only cutoff stays the
// existing full-budget one; the latch merely stops REPEATING a proven-doomed build.
constexpr int kMgLatchThreshold = 3;  // consecutive stagnations -> latch MG off

// Thread-local because the driver issues a run's solves sequentially on one
// thread (the matvec worker threads never touch this); reset per run.
// E-01: the multigrid DECISION state of a run (what makes one solve depend on the
// ones before it: the stagnation latch, the safe retry's latch, the re-arm count).
// A solve handed a SolverRunState uses that run's copy; every other solve uses
// this thread's default, exactly as before. Logging and observability counters
// stay thread-local (they change no number).
}  // namespace
namespace fea_detail {
struct MgRunState {
  int consecutive_stagnations = 0;
  bool latched = false;
  int safe_consecutive_failures = 0;
  bool safe_latched = false;
  int latched_solves = 0;
};
}  // namespace fea_detail
using fea_detail::MgRunState;
namespace {
thread_local MgRunState g_mg_run_default;
thread_local MgRunState* g_mg_run = nullptr;
inline MgRunState& mgs() { return g_mg_run != nullptr ? *g_mg_run : g_mg_run_default; }

// --- SAFE-SMOOTHER RETRY (thin-wall cure S3 + S5 gate, arm G) ----------------
// The shipped damped-Jacobi weight omega = 0.6 is only safe while
// lambda_max(D^-1 A) <= 2/omega = 3.33 on every smoothed level. A hex8 at
// nu = 0.38 already has an ELEMENT bound of ~7.3, and the six-checks probe on
// the Carriage Arms measured 7.15 / 8.65 / 7.02 on levels 0-2: the V-cycle is
// INDEFINITE there (Rayleigh(BA) = -852) and the residual grows to 30 over the
// 300-cycle budget. Healthy parts converge despite it, so the shipped path is
// left exactly as it is; this retry runs ONLY after that path has already
// stalled (budget exhausted or broke down), before the Jacobi-CG fallback:
//   * l1-Jacobi smoother on every level (D_l1 = row sums of |A|, computed
//     element-by-element on the matrix-free fine level), omega = 1. Provably
//     lambda_max(D_l1^-1 A) <= 1, so the cycle is SPD and contracts.
//   * (arm G, the old in-retry island drop, is SUPERSEDED by THE CONNECTION
//     RULE above scan_islands: every solve now takes its LOOSE pieces out
//     before the shipped attempt, so the shipped path, this retry and the
//     Jacobi-CG fallback all solve the same system.)
// Every solve that converges on the shipped path never reaches this code, so
// it is bit-identical. Deterministic: cycle-count gate, no clock.
//
// A retry that does not reach tolerance hands its iterate to the Jacobi-CG
// fallback as the starting guess (PCG never raises the energy error of its
// start), so the fallback's answer is still that system's.
//
// After kMgLatchThreshold consecutive SHIPPED stalls the existing latch trips;
// with the retry enabled a latched run skips the doomed shipped attempt and goes
// straight to the safe path (it no longer drops to Jacobi-only). A safe attempt
// is PRODUCTIVE if it converged or cut the residual >= 10x before seeding the
// fallback; kMgLatchThreshold consecutive unproductive attempts latch the safe
// path OFF too, which restores exactly today's latched behaviour (Jacobi-CG,
// no build).
thread_local bool g_mg_safe_retry = true;          // public switch (tests)
thread_local bool g_mg_safe_lambda_logged = false;  // S7: once per run
thread_local bool g_mg_lambda_logged = false;       // S7 (shipped): once per run
thread_local long long g_mg_safe_engagements = 0;
thread_local long long g_mg_safe_carries = 0;
thread_local long long g_mg_safe_solve_seq = 0;
// The voxels the LAST matrix-free solve on this thread solved at the floor
// modulus (arm G), ascending; empty unless the safe path dropped islands and
// carried. The SIMP compliance reads it to keep its energy/sensitivity
// consistent with the system that was actually solved.
thread_local std::vector<int> g_mg_last_dropped;
thread_local double g_mg_last_dropped_floor = 0.0;
thread_local int g_island_drop_permit = 0;
thread_local const std::vector<char>* g_island_keep_mask = nullptr;
thread_local int g_island_drop_forbid = 0;
// Observation only (fea_detail::mg_last_safe_attempt): the last safe attempt's
// decisions, reset per run. And the TEST-ONLY breakdown injector (0 = off; no
// production code sets it; only the safe-retry MG-PCG call reads it).
thread_local fea_detail::MgSafeAttemptReport g_mg_last_safe;
thread_local int g_mg_safe_test_breakdown = 0;
// TEST ONLY (fea_detail::mg_safe_test_max_cycles): overrides kSafeMaxCycles
// when > 0. No production code sets it.
thread_local int g_mg_safe_test_max_cycles = 0;
// [mg-safe] stderr BOUND. A latched run takes the safe path on EVERY solve, so
// one line per attempt is unbounded (thousands on a long ladder). Per run: the
// first kSafeLogFirst attempts print their full line; after that attempts are
// accumulated and one summary line is printed per kSafeLogEvery of them; the
// attempt that latches the safe path off always prints its full line (once per
// run, after flushing the partial summary). Stderr only: no number depends on
// any of this. The two periods are overridable by tests only.
constexpr int kSafeLogFirst = 5;
constexpr int kSafeLogEvery = 50;
thread_local int g_mg_safe_log_first = kSafeLogFirst;
thread_local int g_mg_safe_log_every = kSafeLogEvery;
struct SafeLogWindow {
  long long first_seq = 0, last_seq = 0;
  int attempts = 0, converged = 0, seeded = 0, dropped = 0, cold = 0;
  long long cycles = 0;
  double ms = 0.0;
};
thread_local SafeLogWindow g_mg_safe_log_win;
thread_local long long g_mg_safe_log_lines = 0;
thread_local long long g_mg_safe_log_summaries = 0;
void mg_safe_log_flush_window() {
  SafeLogWindow& w = g_mg_safe_log_win;
  if (w.attempts == 0) return;
  // Said plainly (the owner read "0 seeded the Jacobi-CG fallback" as a
  // fallback): how many converged ON MULTIGRID, and "fallback: none" or the
  // number that went on to the Jacobi-CG fallback.
  char fb[96];
  if (w.attempts == w.converged)
    std::snprintf(fb, sizeof fb, "fallback: none");
  else
    std::snprintf(fb, sizeof fb, "fallback: %d (Jacobi-CG; %d started from the multigrid "
                  "iterate)", w.attempts - w.converged, w.seeded);
  std::fprintf(stderr,
               "[mg-safe] solves %lld-%lld: %d safe attempts, %d converged on multigrid "
               "(l1 smoother), %s ; %d with loose pieces out, %d started cold, %lld "
               "multigrid cycles, %.0f ms ; per-solve lines: the first %d of a run, "
               "then one summary per %d\n",
               w.first_seq, w.last_seq, w.attempts, w.converged, fb, w.dropped, w.cold,
               w.cycles, w.ms, g_mg_safe_log_first, g_mg_safe_log_every);
  ++g_mg_safe_log_summaries;
  w = SafeLogWindow();
}
// A run's last partial window is flushed when the next run resets the state,
// and at thread exit (this holder is constructed on the first summarised
// attempt), so no attempt goes unreported.
struct SafeLogTail {
  ~SafeLogTail() { mg_safe_log_flush_window(); }
};
thread_local SafeLogTail g_mg_safe_log_tail;
// Observation only (fea_detail::mg_island_permit_stats): per matrix-free solve,
// whether it ran under an island-drop permit with no forbid. Reset per run.
thread_local fea_detail::MgIslandPermitStats g_mg_permit_stats;

// (The old arm-G caps — a 27-voxel island size and a 5 %-of-elements total —
// are gone with the size rule: see THE CONNECTION RULE above scan_islands.)

// Safe-retry cycle budget. The shipped 300-cycle budget is far too short for
// the l1 cycle on a stalled thin-wall field (Carriage Arms: rel res 1.3e-2 at
// 300 cycles, still falling), but each cycle costs only a few Jacobi-CG
// iterations' worth of work and the fallback took 149,725 of them. So the
// retry runs in windows of kSafeWindow cycles while each window's best
// residual is at most kSafeMinGain x the previous window's, up to
// kSafeMaxCycles. Measured on the first solve (arm G on): 1e-4 at 4,382 cycles,
// 600-cycle window gains 0.52-0.76; the CG 2-norm residual is too erratic for
// a 300-cycle window (a second warm-started solve stopped at 1,500 cycles on a
// flat 300-cycle stretch). Without arm G the cycle plateaus near 1.5e-3 and
// the 600/0.9 rule stops it at ~1,800 cycles.
constexpr int kSafeWindow = 600;
constexpr double kSafeMinGain = 0.9;
constexpr int kSafeMaxCycles = 6000;
// A COLD-START retry (cold_start: the caller's warm guess was worse than zero
// in both norms and was dropped) gets a longer FIRST window. From zero the l1
// MG-PCG residual 2-norm RISES before it falls on a high-contrast field: on
// the demo L-bracket (self-weight on a PLSM field) the first cold retry stood
// at rel res 7.26 after 600 cycles, so the 600-cycle first window stopped it
// and the solve fell to ~6,700 Jacobi-CG iterations, although the same retry
// converges in 1,332 cycles given a longer first window. Later windows keep kSafeWindow /
// kSafeMinGain, and kSafeMaxCycles stays the total cap. Warm-start retries
// keep the first window at kSafeWindow (bit-identical).
// A retry with NO warm guess at all starts from zero just the same and gets
// the same first window (reviewer's order 2026-10-26): the tight final-
// compliance / certification solves are such — his Fine job's coarse solves
// 46 / 57 / 58 (tol 1e-8, cold) stood at rel res 3.2 / 80 / 11 at cycle 600,
// stopped, and fell to ~1,550 Jacobi-CG iterations each.
constexpr int kSafeColdFirstWindow = 2500;
constexpr double kIslandSolidThreshold = 1e-3;     // solid = E >= 1e-3 * Emax

// --- MEASUREMENT-ONLY latch RE-ARM period (task solver-speed-arm-and-diagnose)
// The one thing handoff 2026-07-27-mg-stagnation-phase0 §7 named as missing to
// close its own B4: "a latch-disabled measurement build (opt-in flag; no
// production behavior change) so MG is attempted on every solve of every rung
// and the developed-rung verdict is OBSERVED rather than inferred". Phase 0
// could only bracket the maintainer's part with synthetic fixtures; the part
// itself is the fixture, and this is the flag that lets it be run.
//
// 0 = SHIPPED, and it is the default: the latch is permanent for the run, so
// production is byte-identical (the re-arm block below is unreachable at 0 and
// touches no state). n > 0 = after n consecutive LATCHED solves, clear the
// latch and let ONE solve attempt a hierarchy again. n = 1 is the
// "latch-disabled" build §7 asks for: every solve attempts MG.
//
// A re-armed attempt that stagnates re-latches IMMEDIATELY rather than paying
// kMgLatchThreshold stagnations again: mgs().consecutive_stagnations is left at
// kMgLatchThreshold - 1, so the single stagnation the retry produces trips the
// latch on its own. That bounds the probe's tax at one wasted build + one
// wasted cycle budget per period instead of three, which is what makes a
// period-1 arm affordable on a real 128^3 job at all. A retry that CONVERGES
// clears the counter through the existing `solved` branch and multigrid simply
// carries from there — which is the outcome the measurement exists to detect.
thread_local int g_mg_rearm_period = 0;

// Cumulative-since-reset re-arm accounting, so the probe can price its own tax
// rather than have it inferred: how many retries were granted and how many of
// those retries CARRIED. Both are 0 in production by construction.
thread_local long long g_mg_rearm_attempts = 0;
thread_local long long g_mg_rearm_carries = 0;

// --- Parity padding of the MG index space (task: multigrid-odd-axis-cliff;
// scope widened by task multigrid-deep-block-pad) ---
// 0 = OFF (legacy: any grid the coarsening rule rejects — odd fine axis OR
// all-even deep-blocked — rejects the hierarchy), 1 = AUTO (default: pad the
// hierarchy's INDEX SPACE to mg_pad_target whenever the UNPADDED grid would be
// rejected; grids that already coarsen take the legacy path byte-identically),
// 2 = FORCE (tests only: pad even a fully-coarsenable grid by one extra 2^L
// block per axis, to prove the pad is bit-identical on a control grid).
// Thread-local like the latch: the driver issues a run's solves on one thread.
constexpr int kMgPadOff = 0, kMgPadAuto = 1, kMgPadForce = 2;
thread_local int g_mg_parity_pad_mode = kMgPadAuto;

// --- Component tuning (task: multigrid-component-sweep) ----------------------
// The V-cycle's recipe, overridable by a measurement harness and by NOTHING
// else. Thread-local for the same reason the latch and the pad mode are: the
// driver issues a run's solves on one thread. The static_asserts below BIND the
// header's defaults to the constants above, so a change to either that does not
// change the other fails the build rather than silently re-tuning production.
thread_local fea_detail::MgTuning g_mg_tuning;

static_assert(fea_detail::MgTuning{}.omega == kJacobiOmega,
              "MgTuning default omega must be the shipped kJacobiOmega");
static_assert(fea_detail::MgTuning{}.pre_smooth == kPreSmooth,
              "MgTuning default pre_smooth must be the shipped kPreSmooth");
static_assert(fea_detail::MgTuning{}.post_smooth == kPostSmooth,
              "MgTuning default post_smooth must be the shipped kPostSmooth");
static_assert(fea_detail::MgTuning{}.coarse_extra_smooth == kCoarseExtraSmooth,
              "MgTuning default coarse_extra_smooth must be the shipped 0");
static_assert(fea_detail::MgTuning{}.cycle_gamma == kCycleGamma,
              "MgTuning default cycle_gamma must be the shipped V-cycle");
static_assert(fea_detail::MgTuning{}.max_levels == 0,
              "MgTuning default max_levels must defer to the builder");
static_assert(!fea_detail::MgTuning{}.deepest,
              "MgTuning default must stop at the shipped DOF cap");
static_assert(fea_detail::MgTuning{}.coarse_dof_cap == kMgCoarseDofCap,
              "MgTuning default coarse_dof_cap must be the shipped kMgCoarseDofCap");
static_assert(fea_detail::MgTuning{}.smoother == fea_detail::MgSmoother::Chebyshev4 &&
                  fea_detail::MgTuning{}.cheb_degree == 2,
              "MgTuning default smoother must be the stage-5 Chebyshev of degree 2 (B-05)");

// --- Coarse-space seam (task: hybrid-amg-coarsening-probe) -------------------
// The harness-only override for how levels 2.. are built (see the long note in
// fea_matfree.hpp). Thread-local and DEFAULT-EMPTY: production installs nothing,
// so `g_mg_coarse_hook` is false everywhere and build_mf_hierarchy takes the
// geometric branch it always has. The tripwire tests/unit/test_mg_coarse_hook.cpp
// asserts that default and the bit-identity of a solve after install+clear.
thread_local fea_detail::MgCoarseSpaceHook g_mg_coarse_hook;

// --- Algebraic level-1 coarsening (task: algebraic-level1-coarsening) --------
// THE ARMING FLAG, and the LIBRARY DEFAULT IS OFF (THE ONE RULE): every
// reference run — Gate-V2, the property suite, every core test — must stay
// byte-identical, so nothing but an explicit fea_set_mg_algebraic_level1(true)
// can put a solve on the algebraic path. Thread-local, like mg_set_tuning, the
// coarse-space hook and the stagnation latch: a run's solves are issued on one
// thread. The tripwire below asserts the default, and test_mg_algebraic_level1
// asserts a solve after arm+disarm is bit-identical to one that never armed.
thread_local bool g_mg_alg_level1 = false;
static_assert(!kMgAlgebraicLevel1LibraryDefaultOn,
              "the algebraic level-1 coarse space must ship DISARMED in the "
              "library: the reference world is byte-identical only while every "
              "solve that did not explicitly ask for it takes the geometric "
              "hierarchy");
// TO stage 5, section 4: the per-solve coarse-grid switch, ON by default (the
// maintainer's word, 2026-11-28). Off = every solve takes the halved hierarchy
// alone, byte for byte as before the switch. Thread-local like the flag above.
thread_local bool g_mg_coarse_switch = true;

// The LAST algebraic build's report, for observability only. No solver decision
// reads it; run_info.json echoes it so an armed run can be audited and a
// disarmed one shows the honest zeros.
thread_local fea_detail::AlgCoarsenStats g_mg_alg_stats;

// The LAST matrix-free hierarchy's per-level DOF counts, finest first, written
// by BOTH builders so a V-cycle can be priced in DOF-weighted applies whichever
// shape ran. Pure observation.
thread_local std::vector<int> g_mg_last_level_dims;  // defined-and-filled below

// The tuning RESOLVED once per solve, so the smoother's inner loop reads plain
// locals rather than a thread-local on every sweep. Snapshotting also means a
// single V-cycle can never see a half-changed recipe.
struct MgOpts {
  double omega = kJacobiOmega;
  int pre = kPreSmooth;
  int post = kPostSmooth;
  int coarse_extra = kCoarseExtraSmooth;
  int gamma = kCycleGamma;
  bool point_block = false;
  // l1-Jacobi (safe retry only): x <- x + D_l1^-1 r, omega ignored. Never set
  // by mg_opts_now(), so the shipped cycle cannot reach it.
  bool l1 = false;
  // TO stage 5 (B-05): 4th-kind Chebyshev of this degree, and/or the per-level
  // Jacobi weight omega_over_lambda / lambda_level. Both read the level's
  // lambda (Level::lambda, MfHierarchy::fine_lambda), set per solve by
  // set_smoother_lambdas; a level without one falls back to the fixed omega.
  bool cheb = false;
  int cheb_degree = 2;
  double omega_over_lambda = 0.0;
  // True when either needs per-level lambdas (and the stage-5 budget below).
  bool lambda_smoother() const { return cheb || omega_over_lambda > 0.0; }
};

MgOpts mg_opts_now() {
  const fea_detail::MgTuning& t = g_mg_tuning;
  MgOpts o;
  o.omega = t.omega;
  o.pre = t.pre_smooth;
  o.post = t.post_smooth;
  o.coarse_extra = t.coarse_extra_smooth;
  o.gamma = t.cycle_gamma;
  o.point_block = (t.smoother == fea_detail::MgSmoother::PointBlockJacobi);
  o.cheb = (t.smoother == fea_detail::MgSmoother::Chebyshev4) && t.cheb_degree >= 1;
  o.cheb_degree = t.cheb_degree;
  o.omega_over_lambda = t.omega_over_lambda;
  return o;
}

// The Jacobi weight at a level whose lambda_max(D^-1 A) bound is `lambda`: the
// stage-5 per-level weight when it is set and the level has a bound, else the
// fixed omega (the shipped path returns o.omega unchanged, so its arithmetic is
// byte-identical).
inline double level_weight(const MgOpts& o, double lambda) {
  if (o.omega_over_lambda > 0.0 && lambda > 0.0 && std::isfinite(lambda))
    return o.omega_over_lambda / lambda;
  return o.omega;
}

// 4th-kind Chebyshev smoothing step of degree k on A x = b (Lottes 2023, alg. 3;
// Phillips & Fischer 2022): with r = b - A x,
//   d_0 = 4/(3 rho) D^-1 r_0,  x_{i} = x_{i-1} + d_{i-1},  r_i = r_{i-1} - A d_{i-1},
//   d_i = (2i-1)/(2i+3) d_{i-1} + (8i+4)/((2i+3) rho) D^-1 r_i.
// k operator applies (k-1 when x starts at zero: r_0 = b needs none). `apply`
// is y = A x; `r`, `d`, `ad` are caller-owned scratch of the level's size.
template <class ApplyA>
void cheb4_smooth(ApplyA apply, const Vec& dinv, double rho, int k, const Vec& b,
                  Vec& x, bool x_zero, Vec& r, Vec& d, Vec& ad) {
  if (x_zero) {
    r = b;
  } else {
    apply(x, ad);
    r = b - ad;
  }
  d = (4.0 / (3.0 * rho)) * (dinv.array() * r.array()).matrix();
  for (int i = 1; i < k; ++i) {
    x += d;
    apply(d, ad);
    r -= ad;
    const double c1 = (2.0 * i - 1.0) / (2.0 * i + 3.0);
    const double c2 = (8.0 * i + 4.0) / ((2.0 * i + 3.0) * rho);
    d = c1 * d + c2 * (dinv.array() * r.array()).matrix();
  }
  x += d;
}

// Sweeps to run at GLOBAL level `level` (0 == finest). The extra sweeps land on
// the coarse levels only — the SMO paper's fix — and land on pre and post
// equally, which is what keeps the cycle symmetric.
inline int sweeps_at(int base, const MgOpts& o, int level) {
  return level == 0 ? base : base + o.coarse_extra;
}

// --- Point-block (3x3 nodal) Jacobi data -------------------------------------
// One entry per node that owns at least one active DOF: the (up to three) local
// DOF ids of that node, and the INVERSE of the 3x3 diagonal block of A over
// them. A component the level does not carry (fixed, void, or coarsened away)
// gets dof == -1 and a zero row/column in the inverse, so the sweep simply does
// not relax it — the same treatment inverse_diagonal gives a guarded diagonal.
//
// Empty unless the point-block smoother is selected, so the shipped scalar path
// builds none of this and pays nothing.
struct BlockDiag {
  std::vector<int> dof;     // 3 per block, -1 where the component is absent
  std::vector<double> inv;  // 9 per block, row-major
  bool empty() const { return dof.empty(); }
};

// Invert one node's 3x3 block. `present[c]` selects the components this node
// actually carries; absent rows/columns are identity-padded before the inverse
// and zeroed after, so the result is exactly the inverse of the PRESENT
// sub-block embedded in a 3x3. The block is a principal submatrix of an SPD
// operator, hence SPD, so LLT is the right factorisation; if it nonetheless
// fails (or produces a non-finite entry), fall back to the reciprocal diagonal
// — i.e. degrade to the scalar smoother for that node rather than poison it.
void invert_node_block(const double blk[9], const bool present[3], double out[9]) {
  Eigen::Matrix3d M = Eigen::Matrix3d::Identity();
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      if (present[i] && present[j]) M(i, j) = blk[i * 3 + j];
  Eigen::LLT<Eigen::Matrix3d> llt(M);
  Eigen::Matrix3d Minv = Eigen::Matrix3d::Zero();
  bool ok = (llt.info() == Eigen::Success);
  if (ok) {
    Minv = llt.solve(Eigen::Matrix3d::Identity());
    ok = Minv.allFinite();
  }
  if (!ok) {  // scalar degrade for this node only
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) out[i * 3 + j] = 0.0;
    for (int i = 0; i < 3; ++i) {
      const double d = present[i] ? blk[i * 3 + i] : 0.0;
      out[i * 3 + i] = (d > 0.0) ? 1.0 / d : 0.0;
    }
    return;
  }
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      out[i * 3 + j] = (present[i] && present[j]) ? Minv(i, j) : 0.0;
}

// Point-block data for an ASSEMBLED level, read straight off A via its active
// map (node*3+comp -> local dof id).
BlockDiag build_block_diag(const SpMat& A, const std::vector<int>& active) {
  BlockDiag B;
  const std::size_t nnodes = active.size() / 3;
  for (std::size_t nd = 0; nd < nnodes; ++nd) {
    int d[3];
    bool present[3];
    bool any = false;
    for (int c = 0; c < 3; ++c) {
      d[c] = active[nd * 3 + static_cast<std::size_t>(c)];
      present[c] = d[c] >= 0;
      any = any || present[c];
    }
    if (!any) continue;
    double blk[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        if (present[i] && present[j]) blk[i * 3 + j] = A.coeff(d[i], d[j]);
    double inv[9];
    invert_node_block(blk, present, inv);
    for (int c = 0; c < 3; ++c) B.dof.push_back(d[c]);
    for (int k = 0; k < 9; ++k) B.inv.push_back(inv[k]);
  }
  return B;
}

// One point-block Jacobi sweep given a precomputed residual r:
//   x[node] <- x[node] + omega * Binv[node] * r[node].
inline void block_apply(const BlockDiag& B, double omega, const Vec& r, Vec& x) {
  const std::size_t nb = B.dof.size() / 3;
  for (std::size_t b = 0; b < nb; ++b) {
    const int* d = &B.dof[b * 3];
    const double* M = &B.inv[b * 9];
    double rv[3];
    for (int i = 0; i < 3; ++i) rv[i] = d[i] >= 0 ? r[d[i]] : 0.0;
    for (int i = 0; i < 3; ++i) {
      if (d[i] < 0) continue;
      x[d[i]] += omega * (M[i * 3 + 0] * rv[0] + M[i * 3 + 1] * rv[1] +
                          M[i * 3 + 2] * rv[2]);
    }
  }
}

// Actual active DOFs the UNPADDED halving walk would leave at its structural
// stop depth (mg_unpadded_stop_depth): the kept fine DOFs whose node
// coordinates are all multiples of 2^d — exactly the coincident-node injection
// rule every level applies (see build_hierarchy / build_mf_hierarchy), applied
// transitively. Active counts are monotone non-increasing in depth and the
// builder walks until they fit kMgCoarseDofCap or the structure blocks, so
// `this count <= kMgCoarseDofCap` predicts EXACTLY whether the unpadded build
// succeeds — except the vanishing corner (actives hitting 0 at some level
// makes the builder reject while the count reads 0 <= cap); there the
// prediction errs toward NOT padding, i.e. today's rejection is preserved.
// Returns -1 when the question does not arise (an odd fine axis, a grid the
// conservative bound already accepts, or no halving possible). O(ng), no
// allocation — run once per hierarchy build, only on the deep-block branch.
template <class GetGdof>
std::int64_t mg_unpadded_stop_active(int fex, int fey, int fez, int ng,
                                     GetGdof&& gdof_of) {
  if ((fex & 1) || (fey & 1) || (fez & 1)) return -1;
  if (mg_grid_coarsenable(fex, fey, fez)) return -1;
  const int d = mg_unpadded_stop_depth(fex, fey, fez);
  if (d < 1) return -1;
  const int nnx = fex + 1, nny = fey + 1;
  const int step = 1 << d;
  std::int64_t n = 0;
  for (int r = 0; r < ng; ++r) {
    const int node = gdof_of(r) / 3;
    const int a = node % nnx;
    const int b = (node / nnx) % nny;
    const int c = node / (nnx * nny);
    if (a % step == 0 && b % step == 0 && c % step == 0) ++n;
  }
  return n;
}

// The element extents the hierarchy is BUILT on: the real (fex,fey,fez), or the
// padded index-space extents when the parity pad engages. The padded extents
// only ever add virtual HIGH-side planes whose nodes stay inactive (-1), so the
// operator, RHS and kept-DOF numbering are untouched; only the hierarchy's
// geometric bookkeeping grows. Returns true when padding engaged.
// `unpadded_stop_active` is mg_unpadded_stop_active for this solve's kept-DOF
// map (or -1 when not applicable): the deep-block branch consults it so a
// bound-rejected grid whose ACTUAL active set still fits the cap at the walk
// stop — a build that succeeds today — is left byte-identically alone.
bool mg_effective_extents(int fex, int fey, int fez, int& pex, int& pey,
                          int& pez, std::int64_t unpadded_stop_active = -1) {
  pex = fex;
  pey = fey;
  pez = fez;
  const SolverSettings* so = fea_detail::mf_settings_override();  // E-01
  const int mode = so != nullptr ? so->mg_parity_pad_mode : g_mg_parity_pad_mode;
  if (mode == kMgPadOff) return false;
  // Engage only when the UNPADDED grid would be rejected: an odd fine axis
  // (structural — no halving is ever possible), or an all-even deep block
  // whose actual actives at the walk stop exceed the cap. A grid that already
  // coarsens — by the conservative bound or by its actual active count —
  // keeps the legacy path byte-identically; the acceptance rule itself
  // (all-axes-even + DOF cap) is never relaxed: padded extents halve cleanly
  // at every level. Widening the scope to deep blocks re-tested PR #151's
  // harm finding first (task: multigrid-deep-block-pad — see that handoff);
  // the 127 stagnation latch and the 128 budget-300 raise stand unchanged
  // and bound any field where the padded hierarchy cannot contract.
  if (mode != kMgPadForce) {
    const bool fine_odd = (fex & 1) || (fey & 1) || (fez & 1);
    if (!fine_odd) {
      if (mg_grid_coarsenable(fex, fey, fez)) return false;
      if (unpadded_stop_active >= 0 && unpadded_stop_active <= kMgCoarseDofCap)
        return false;  // the unpadded build succeeds today: leave it alone
    }
  }
  int px, py, pz;
  const int L = mg_pad_target(fex, fey, fez, px, py, pz);
  if (L == 0) return false;  // too small to host any hierarchy: legacy rejection
  if (mode == kMgPadForce) {
    // Grow every axis by a full 2^L block so the pad is genuinely exercised
    // even when the real extents are already multiples of 2^L.
    const int step = 1 << L;
    px += step;
    py += step;
    pz += step;
  }
  pex = px;
  pey = py;
  pez = pz;
  return pex != fex || pey != fey || pez != fez;
}

// Wall-clock deadline for a single MG-CG attempt (handoff 128). steady_clock is
// monotone (unaffected by wall-clock adjustments). Returns time_point::max() when
// the guard is disabled (guard_sec <= 0) so the comparison in the loop is a cheap
// always-false and the attempt runs to the cycle budget.
std::chrono::steady_clock::time_point mg_attempt_deadline(double guard_sec) {
  if (!(guard_sec > 0.0)) return std::chrono::steady_clock::time_point::max();
  return std::chrono::steady_clock::now() +
         std::chrono::duration_cast<std::chrono::steady_clock::duration>(
             std::chrono::duration<double>(guard_sec));
}

// One grid level of the hierarchy. Active DOFs are the free, non-void DOFs at
// this level, numbered 0..n-1 (matching the rows/cols of A).
struct Level {
  int nx = 0, ny = 0, nz = 0;  // node dims (elements + 1)
  int n = 0;                   // number of active DOFs
  SpMat A;                     // operator (n x n), SPD
  Vec Dinv;                    // 1/diag(A) for the Jacobi smoother (0 where guarded)
  SpMat P;                     // prolongation coarse(level+1) -> this (n x n_coarse)
  std::vector<int> active;     // (node*3+comp) -> local dof id, or -1
  BlockDiag pbd;               // point-block smoother data; EMPTY on the shipped path
  Vec Dl1inv;                  // 1/rowsum|A| (l1-Jacobi); EMPTY unless the safe retry ran
  // Stage 5: the upper bound on lambda_max(Dinv A) the Chebyshev and per-level
  // Jacobi smoothers use; 0 = not computed (the shipped path never computes it).
  double lambda = 0.0;
  bool coarsest = false;
  // coarsest-level exact solve; held by pointer so Level stays movable in a
  // std::vector (Eigen's factorisation objects are not moveable).
  std::shared_ptr<Eigen::SimplicialLDLT<SpMat>> chol;

  int node_index(int a, int b, int c) const { return (c * ny + b) * nx + a; }
};

// Trilinear (vertex-coarsening) interpolation weights along one axis: which
// coarse indices contribute to fine index f, and with what weight. A fine node
// at an even index coincides with a coarse node (weight 1); an odd fine node is
// the average of its two coarse neighbours (0.5 each).
inline int axis_weights(int f, int (&ci)[2], double (&cw)[2]) {
  if ((f & 1) == 0) {
    ci[0] = f / 2;
    cw[0] = 1.0;
    return 1;
  }
  ci[0] = (f - 1) / 2;
  cw[0] = 0.5;
  ci[1] = (f + 1) / 2;
  cw[1] = 0.5;
  return 2;
}

// Compute 1/diag(A), guarding non-positive diagonals (shouldn't occur on an SPD
// operator, but a zero would poison the Jacobi smoother — leave it at 0 so that
// DOF is simply not relaxed).
Vec inverse_diagonal(const SpMat& A) {
  const Vec d = A.diagonal();
  Vec dinv(d.size());
  for (int i = 0; i < d.size(); ++i)
    dinv[i] = (d[i] > 0.0) ? 1.0 / d[i] : 0.0;
  return dinv;
}

// Memory-frugal Galerkin coarse operator A_c = P^T A P, computed one COLUMN BLOCK
// of P at a time so the A*P intermediate is only a block wide instead of the full
// (peak-doubling) product. Each coarse column A_c[:,j] = P^T A P[:,j] is computed
// independently, so the result equals P.transpose()*(A*P) to summation roundoff.
// Used by the matrix-free path, where the level-1 operator A1 (~O(voxels) nnz) is
// large enough that the full A1*P intermediate is a couple hundred MB on the
// design box; blocking cuts that transient to tens of MB. (The assembled path
// keeps the plain product, byte-for-byte.)
SpMat galerkin_pt_a_p_frugal(const SpMat& A, const SpMat& P) {
  const int nc = static_cast<int>(P.cols());
  constexpr int kBlockCols = 4096;
  const SpMat Pt = P.transpose();
  std::vector<Trip> trips;
  for (int c0 = 0; c0 < nc; c0 += kBlockCols) {
    const int w = std::min(kBlockCols, nc - c0);
    const SpMat APblk = A * P.middleCols(c0, w);   // A.rows x w
    const SpMat Acblk = Pt * APblk;                 // nc x w (block of A_c columns)
    for (int j = 0; j < w; ++j)
      for (SpMat::InnerIterator it(Acblk, j); it; ++it)
        trips.emplace_back(static_cast<int>(it.row()), c0 + j, it.value());
  }
  SpMat Ac(nc, nc);
  Ac.setFromTriplets(trips.begin(), trips.end());
  return Ac;
}

// Build the multigrid hierarchy from the finest active operator A0 whose active
// DOFs sit on the node grid (nx0,ny0,nz0) with the given active map. Returns the
// levels finest-first, or an empty vector if a usable hierarchy (>= kMinLevels
// with a small enough coarsest level) cannot be built — the caller then falls
// back to Jacobi-CG. `frugal` selects the column-blocked coarse Galerkin product
// (matrix-free path, lower peak); default false keeps the plain product the
// assembled path has always used, byte-for-byte.
//
// `max_levels_here` caps the number of levels in THIS vector (0 = uncapped, the
// shipped behaviour); `global_level0` is the depth the first of them sits at in
// the whole hierarchy, which the point-block build and the caller's level
// accounting need. Both default to the production values, so the shipped call
// is unchanged.
std::vector<Level> build_hierarchy(const SpMat& A0, int nx0, int ny0, int nz0,
                                   std::vector<int> active0, bool frugal = false,
                                   int max_levels_here = 0,
                                   int global_level0 = 0) {
  const fea_detail::MgTuning& t = g_mg_tuning;
  const int dof_cap = t.coarse_dof_cap;
  const bool point_block = (t.smoother == fea_detail::MgSmoother::PointBlockJacobi);
  // A single-level request cannot seed a hierarchy at all; the caller's
  // coarsest-alone path is what expresses it.
  if (max_levels_here == 1) return {};
  (void)global_level0;
  std::vector<Level> levels;
  Level fine;
  fine.nx = nx0;
  fine.ny = ny0;
  fine.nz = nz0;
  fine.n = static_cast<int>(A0.cols());
  fine.A = A0;
  fine.Dinv = inverse_diagonal(A0);
  fine.active = std::move(active0);
  levels.push_back(std::move(fine));

  while (true) {
    // Depth cap (sweep A): stop before the level that would exceed it.
    if (max_levels_here > 0 &&
        static_cast<int>(levels.size()) >= max_levels_here)
      break;
    const Level& f = levels.back();
    const int fex = f.nx - 1, fey = f.ny - 1, fez = f.nz - 1;  // fine element dims
    // Coarsen only while every axis is even and stays >= kMinCoarseElems.
    if ((fex & 1) || (fey & 1) || (fez & 1)) break;
    const int cex = fex / 2, cey = fey / 2, cez = fez / 2;
    if (cex < kMinCoarseElems || cey < kMinCoarseElems || cez < kMinCoarseElems)
      break;
    const int cnx = cex + 1, cny = cey + 1, cnz = cez + 1;

    // Coarse active DOFs: a coarse node-DOF is active iff its coincident fine
    // node-DOF (2a,2b,2c) is active. Number them 0..nc-1.
    std::vector<int> cactive(static_cast<std::size_t>(cnx) * cny * cnz * 3, -1);
    int nc = 0;
    for (int c = 0; c < cnz; ++c)
      for (int b = 0; b < cny; ++b)
        for (int a = 0; a < cnx; ++a) {
          const int fnode = f.node_index(2 * a, 2 * b, 2 * c);
          const int cnode = (c * cny + b) * cnx + a;
          for (int comp = 0; comp < 3; ++comp)
            if (f.active[static_cast<std::size_t>(fnode) * 3 + comp] >= 0)
              cactive[static_cast<std::size_t>(cnode) * 3 + comp] = nc++;
        }
    if (nc == 0) break;

    // Prolongation P (fine active rows x coarse active cols): each fine active
    // DOF interpolates from up to 8 coarse nodes (same component). Coarse nodes
    // that are inactive (fixed/void) are dropped from the stencil (weight 0), the
    // standard Dirichlet/void treatment; the coincident-node identity rows keep P
    // full column rank, so A_c = P^T A P stays SPD.
    std::vector<Trip> ptrips;
    ptrips.reserve(static_cast<std::size_t>(f.n) * 8);
    for (int fc = 0; fc < f.nz; ++fc)
      for (int fb = 0; fb < f.ny; ++fb)
        for (int fa = 0; fa < f.nx; ++fa) {
          const int fnode = f.node_index(fa, fb, fc);
          int hasActive = 0;
          for (int comp = 0; comp < 3; ++comp)
            if (f.active[static_cast<std::size_t>(fnode) * 3 + comp] >= 0)
              hasActive = 1;
          if (!hasActive) continue;
          int ia[2], ib[2], ic[2];
          double wa[2], wb[2], wc[2];
          const int na = axis_weights(fa, ia, wa);
          const int nb = axis_weights(fb, ib, wb);
          const int ncz = axis_weights(fc, ic, wc);
          for (int comp = 0; comp < 3; ++comp) {
            const int row =
                f.active[static_cast<std::size_t>(fnode) * 3 + comp];
            if (row < 0) continue;
            for (int x = 0; x < na; ++x)
              for (int y = 0; y < nb; ++y)
                for (int z = 0; z < ncz; ++z) {
                  const int cnode = (ic[z] * cny + ib[y]) * cnx + ia[x];
                  const int col =
                      cactive[static_cast<std::size_t>(cnode) * 3 + comp];
                  if (col < 0) continue;  // inactive coarse node -> weight 0
                  ptrips.emplace_back(row, col, wa[x] * wb[y] * wc[z]);
                }
          }
        }
    SpMat P(f.n, nc);
    P.setFromTriplets(ptrips.begin(), ptrips.end());
    P.makeCompressed();

    // Galerkin coarse operator A_c = P^T A P. The assembled path materialises the
    // product stepwise (plain Eigen sparse*sparse, byte-for-byte unchanged); the
    // matrix-free path uses the column-blocked frugal form to bound the A*P peak.
    SpMat Ac;
    if (frugal) {
      Ac = galerkin_pt_a_p_frugal(f.A, P);
    } else {
      const SpMat AP = f.A * P;        // n x nc
      Ac = P.transpose() * AP;         // nc x nc, symmetric
    }
    Ac.makeCompressed();

    levels.back().P = std::move(P);

    Level coarse;
    coarse.nx = cnx;
    coarse.ny = cny;
    coarse.nz = cnz;
    coarse.n = nc;
    coarse.A = std::move(Ac);
    coarse.Dinv = inverse_diagonal(coarse.A);
    coarse.active = std::move(cactive);
    levels.push_back(std::move(coarse));

    // Small enough for a direct coarse solve. `deepest` (sweep A's "maximum the
    // builder allows") suppresses this stop so coarsening continues until an
    // axis structurally blocks — a smaller, cheaper bottom solve, more levels.
    if (nc <= dof_cap && !t.deepest) break;
  }

  // Reject a hierarchy too shallow to help, or whose coarsest level is still too
  // big for a direct factorisation (the caller falls back to Jacobi-CG).
  if (static_cast<int>(levels.size()) < kMinLevels) return {};
  if (levels.back().n > dof_cap) return {};

  // Point-block smoother data, built only when that smoother is selected (so
  // the shipped path allocates none of it). The coarsest level is solved
  // directly and never smoothed, hence is skipped.
  if (point_block)
    for (std::size_t i = 0; i + 1 < levels.size(); ++i)
      levels[i].pbd = build_block_diag(levels[i].A, levels[i].active);

  // Factor the coarsest operator for the exact bottom solve.
  Level& bottom = levels.back();
  bottom.coarsest = true;
  bottom.chol = std::make_shared<Eigen::SimplicialLDLT<SpMat>>();
  bottom.chol->compute(bottom.A);
  if (bottom.chol->info() != Eigen::Success) return {};  // fall back
  return levels;
}

// The HYBRID sub-hierarchy (task: hybrid-amg-coarsening-probe): levels 1.. built
// from A1 and a caller-supplied list of PROLONGATORS instead of by halving the
// grid. Never reached unless a harness installed a coarse-space hook; production
// calls build_hierarchy above, unchanged.
//
// Only the coarse SPACES come from outside. Every operator is still this file's
// own Galerkin product A_c = P^T A P (the same frugal, column-blocked one the
// matrix-free path already uses), the restriction is still R = P^T, and the
// bottom level is still factored here — so the cycle stays symmetric positive
// definite and remains a valid CG preconditioner whatever aggregation produced
// the P's. Returns {} on ANY malformed input, and the caller then falls back to
// the geometric builder: a hook cannot make the solver do something unsound, at
// worst it declines to help.
//
// Algebraic levels carry no node grid. `nx/ny/nz` and `active` stay unset on
// them, which is safe because the cycle reads only A, Dinv, P and chol —
// `active` is consulted solely by build_block_diag, and the POINT-BLOCK smoother
// (which needs a nodal structure a general aggregation does not have) is
// REFUSED on this path rather than approximated.
std::vector<Level> build_hierarchy_from_prolongators(
    const SpMat& A1, int cnx, int cny, int cnz, std::vector<int> cactive,
    const std::vector<fea_detail::MgCoo>& Ps, int bottom_cap = 0) {
  const fea_detail::MgTuning& t = g_mg_tuning;
  if (Ps.empty()) return {};
  if (t.smoother == fea_detail::MgSmoother::PointBlockJacobi) return {};

  std::vector<Level> levels;
  Level one;
  one.nx = cnx;
  one.ny = cny;
  one.nz = cnz;
  one.n = static_cast<int>(A1.cols());
  one.A = A1;
  one.Dinv = inverse_diagonal(A1);
  one.active = std::move(cactive);
  levels.push_back(std::move(one));

  for (const fea_detail::MgCoo& coo : Ps) {
    const Level& f = levels.back();
    // Shape and content are CHECKED, not trusted.
    if (coo.rows != f.n || coo.cols <= 0 || coo.cols >= f.n) return {};
    if (coo.row.size() != coo.col.size() || coo.row.size() != coo.val.size())
      return {};
    if (coo.val.empty()) return {};
    std::vector<Trip> trips;
    trips.reserve(coo.val.size());
    for (std::size_t k = 0; k < coo.val.size(); ++k) {
      const int r = coo.row[k], c = coo.col[k];
      if (r < 0 || r >= coo.rows || c < 0 || c >= coo.cols) return {};
      trips.emplace_back(r, c, coo.val[k]);
    }
    SpMat P(coo.rows, coo.cols);
    P.setFromTriplets(trips.begin(), trips.end());
    P.makeCompressed();

    SpMat Ac = galerkin_pt_a_p_frugal(f.A, P);
    Ac.makeCompressed();
    levels.back().P = std::move(P);

    Level coarse;
    coarse.n = coo.cols;
    coarse.A = std::move(Ac);
    coarse.Dinv = inverse_diagonal(coarse.A);
    levels.push_back(std::move(coarse));
  }

  // The same two acceptance rules the geometric builder applies.
  if (static_cast<int>(levels.size()) < kMinLevels) return {};
  // The algebraic chain may end on a stalled bottom up to
  // fea_detail::kAlgBottomCap (its caller passes it); every other caller keeps
  // the plain cap.
  if (levels.back().n > (bottom_cap > 0 ? bottom_cap : t.coarse_dof_cap)) return {};

  Level& bottom = levels.back();
  bottom.coarsest = true;
  bottom.chol = std::make_shared<Eigen::SimplicialLDLT<SpMat>>();
  bottom.chol->compute(bottom.A);
  if (bottom.chol->info() != Eigen::Success) return {};
  return levels;
}

// One smoother sweep. SCALAR damped Jacobi — x <- x + omega * Dinv .* (b - A x)
// — is the shipped path and the only one a default-tuned process takes; the
// point-block branch applies the per-node 3x3 inverse to the same residual.
inline void jacobi_sweep(const Level& L, const Vec& b, Vec& x, const MgOpts& o) {
  const Vec r = b - L.A * x;
  if (o.l1) {  // safe retry only (see g_mg_safe_retry)
    x += (L.Dl1inv.array() * r.array()).matrix();
    return;
  }
  if (o.point_block && !L.pbd.empty()) {
    block_apply(L.pbd, o.omega, r, x);
    return;
  }
  x += level_weight(o, L.lambda) * (L.Dinv.array() * r.array()).matrix();
}

// One smoothing step at an assembled level: the stage-5 Chebyshev when selected
// and the level has its lambda bound (never on the l1 safe retry), else one
// Jacobi sweep exactly as before. `x_zero` = x is still the cycle's zero start.
inline void level_smooth(const Level& L, const Vec& b, Vec& x, const MgOpts& o,
                         bool x_zero) {
  if (o.cheb && !o.l1 && L.lambda > 0.0) {
    Vec r, d, ad;
    cheb4_smooth([&L](const Vec& v, Vec& y) { y = L.A * v; }, L.Dinv, L.lambda,
                 o.cheb_degree, b, x, x_zero, r, d, ad);
    return;
  }
  jacobi_sweep(L, b, x, o);
}

// Recursive symmetric gamma-cycle: return an approximate solution of A_l x = b.
// gamma == 1 is the V-cycle (shipped); gamma == 2 the W-cycle, which repeats the
// coarse-grid correction — recomputing the residual between repetitions — before
// post-smoothing. Equal pre/post smoothing (a self-adjoint smoother) + R = P^T +
// an SPD coarse solve keep the cycle a symmetric positive-definite operator at
// every gamma, so it stays a valid CG preconditioner. `global_level` is this
// level's depth in the WHOLE hierarchy (the matrix-free path's coarse vector
// starts at global level 1), which is what decides whether the extra coarse
// smoothing applies.
Vec v_cycle(const std::vector<Level>& levels, int l, const Vec& b,
            const MgOpts& o, int global_level) {
  const Level& L = levels[static_cast<std::size_t>(l)];
  if (L.coarsest) return L.chol->solve(b);

  Vec x = Vec::Zero(L.n);
  const int npre = sweeps_at(o.pre, o, global_level);
  const int npost = sweeps_at(o.post, o, global_level);
  for (int s = 0; s < npre; ++s) level_smooth(L, b, x, o, /*x_zero=*/s == 0);

  for (int g = 0; g < o.gamma; ++g) {
    const Vec r = b - L.A * x;
    const Vec bc = L.P.transpose() * r;            // restrict residual (R = P^T)
    const Vec ec = v_cycle(levels, l + 1, bc, o, global_level + 1);
    x += L.P * ec;                                  // prolongate + correct
  }

  for (int s = 0; s < npost; ++s) level_smooth(L, b, x, o, /*x_zero=*/false);
  return x;
}

// MG-preconditioned CG on A x = b (A == levels[0].A). Stops on relative residual
// ||b - A x|| / ||b|| <= tol (matching Eigen's CG criterion). Returns false and
// leaves diagnostics in *iters/*resid if it does not converge within max_it or
// the iterate goes non-finite (the caller then falls back).
void set_level_lambdas(std::vector<Level>& levels, const MgOpts& o, int iters, double safety);

bool mgpcg(const std::vector<Level>& levels, const Vec& b, double tol,
           int max_it, Vec& x, int& iters, double& resid) {
  const SpMat& A = levels[0].A;
  const double bnorm = b.norm();
  iters = 0;
  resid = 0.0;
  if (!(bnorm > 0.0)) {          // zero RHS -> zero solution, trivially converged
    x = Vec::Zero(A.cols());
    return true;
  }
  const double threshold = tol * bnorm;

  const MgOpts opts = mg_opts_now();
  x = Vec::Zero(A.cols());
  Vec r = b;                              // r = b - A*0
  Vec z = v_cycle(levels, 0, r, opts, 0);  // z = M^{-1} r
  Vec p = z;
  double rz = r.dot(z);
  if (!std::isfinite(rz)) return false;

  const auto deadline = mg_attempt_deadline(kMgAttemptWallGuardSec);
  for (int k = 1; k <= max_it; ++k) {
    // Wall-clock safety net (handoff 128): bail this attempt to the exact
    // Jacobi-CG fallback if it has run past the guard. `iters` already reflects
    // the cycles done, so mg_cycles_attempted is honest on the guarded exit.
    if (std::chrono::steady_clock::now() > deadline) return false;
    const Vec Ap = A * p;
    const double pAp = p.dot(Ap);
    if (!(pAp > 0.0) || !std::isfinite(pAp)) return false;  // breakdown -> fall back
    const double alpha = rz / pAp;
    x += alpha * p;
    r -= alpha * Ap;
    iters = k;
    const double rn = r.norm();
    resid = rn / bnorm;
    if (rn <= threshold) return x.allFinite();
    Vec znew = v_cycle(levels, 0, r, opts, 0);
    const double rznew = r.dot(znew);
    if (!std::isfinite(rznew)) return false;
    const double beta = rznew / rz;
    p = znew + beta * p;
    rz = rznew;
    z.swap(znew);
  }
  return false;  // hit the iteration cap without converging
}

// Jacobi-preconditioned CG on the survivor system (Kgg, rg) — the exact fallback,
// numerically identical to fea_solve_cg's inner solve. Throws std::runtime_error
// on non-convergence (same guard as fea_solve_cg).
Vec jacobi_cg_fallback(const SpMat& Kgg, const Vec& rg, double tolerance,
                       int max_iterations, CgInfo* info) {
  Eigen::ConjugateGradient<SpMat, Eigen::Lower | Eigen::Upper,
                           Eigen::DiagonalPreconditioner<double>>
      cg;
  cg.setTolerance(tolerance);
  if (max_iterations > 0) cg.setMaxIterations(max_iterations);
  cg.compute(Kgg);
  if (cg.info() != Eigen::Success)
    throw std::runtime_error("fea_solve_mgcg: preconditioner setup failed on K_ff");
  const Vec xg = cg.solve(rg);
  if (info) {
    info->iterations = static_cast<int>(cg.iterations());
    info->residual = cg.error();
    info->converged = (cg.info() == Eigen::Success) && xg.allFinite();
    info->used_multigrid = false;
    info->mg_levels = 0;
  }
  if (cg.info() != Eigen::Success || !xg.allFinite())
    throw SolverNonConvergence(
        "fea_solve_mgcg: CG did not reach the requested tolerance within "
        "max_iterations",
        info ? info->iterations : static_cast<int>(cg.iterations()),
        info ? info->residual : cg.error());
  return xg;
}

// Solve the assembled, BC-reduced system with MG-preconditioned CG, falling back
// to Jacobi-CG when a multigrid hierarchy is not applicable or does not converge.
// Mirrors solve_reduced_cg's void-gate + scatter so the result matches
// fea_solve_cg exactly.
FeaSolution solve_reduced_mgcg(const ReducedSystem& s, const VoxelGrid& grid,
                               double tolerance, int max_iterations,
                               CgInfo* info) {
  const int nf = static_cast<int>(s.freedofs.size());

  CgInfo diag;
  diag.converged = true;  // no free DOFs -> trivially converged

  Vec u = s.up;
  if (nf > 0) {
    // --- M3.1 void-DOF safety gate (identical to the Jacobi-CG path) ---------
    std::vector<int> kept;
    try {
      kept = fea_detail::void_dof_survivors(s.Kff, s.rf, "fea_solve_mgcg");
    } catch (...) {
      diag.converged = false;
      diag.iterations = 0;
      diag.residual = 0.0;
      if (info) *info = diag;
      throw;
    }
    const int ng = static_cast<int>(kept.size());

    // Reduce onto the surviving (non-void) free DOFs -> SPD operator Kgg, rg.
    SpMat Kgg;
    Vec rg;
    if (ng != nf) {
      SpMat Q(ng, nf);
      std::vector<Trip> qtrips;
      qtrips.reserve(static_cast<std::size_t>(ng));
      for (int r = 0; r < ng; ++r) qtrips.emplace_back(r, kept[r], 1.0);
      Q.setFromTriplets(qtrips.begin(), qtrips.end());
      const SpMat KQt = s.Kff * Q.transpose();
      Kgg = Q * KQt;
      Kgg.makeCompressed();
      rg = Q * s.rf;
    } else {
      Kgg = s.Kff;
      rg = s.rf;
    }

    // Active-DOF map on the fine node grid: (node*3+comp) -> survivor id (== row
    // of Kgg). The survivor id r maps back to global DOF s.freedofs[kept[r]], from
    // which the node and component are recovered. The map lives on the parity-
    // padded INDEX-SPACE node grid (identical to the real grid whenever the
    // grid already coarsens — tasks multigrid-odd-axis-cliff /
    // multigrid-deep-block-pad); the virtual pad nodes stay -1, so the
    // hierarchy involves exactly the real active DOFs.
    const int nnx = grid.nx + 1, nny = grid.ny + 1, nnz = grid.nz + 1;
    int pex, pey, pez;
    mg_effective_extents(
        grid.nx, grid.ny, grid.nz, pex, pey, pez,
        mg_unpadded_stop_active(grid.nx, grid.ny, grid.nz, ng, [&](int r) {
          return s.freedofs[static_cast<std::size_t>(kept[static_cast<std::size_t>(r)])];
        }));
    const int pnnx = pex + 1, pnny = pey + 1, pnnz = pez + 1;
    std::vector<int> active(static_cast<std::size_t>(pnnx) * pnny * pnnz * 3, -1);
    for (int r = 0; r < ng; ++r) {
      const int gdof = s.freedofs[static_cast<std::size_t>(kept[r])];
      const int node = gdof / 3;
      const int comp = gdof % 3;
      const int a = node % nnx;
      const int b = (node / nnx) % nny;
      const int c = node / (nnx * nny);
      const std::size_t pnode =
          (static_cast<std::size_t>(c) * pnny + b) * pnnx + a;
      active[pnode * 3 + comp] = r;
    }

    const int cap = max_iterations > 0 ? max_iterations
                                       : std::max(1000, 2 * ng);

    // The assembled hierarchy IS the whole hierarchy (level 0 is A0 itself), so
    // the tuning's total depth request passes straight through. 0 — the shipped
    // value — is the cap-driven depth this call has always produced.
    std::vector<Level> levels =
        build_hierarchy(Kgg, pnnx, pnny, pnnz, std::move(active),
                        /*frugal=*/false, g_mg_tuning.max_levels,
                        /*global_level0=*/0);
    diag.hier_built = !levels.empty();  // fallback-mode diagnostics (handoff 128)
    set_level_lambdas(levels, mg_opts_now(), g_mg_tuning.lambda_iters,
                      g_mg_tuning.lambda_safety);  // B-05: the same smoother as the matrix-free path

    bool solved = false;
    Vec xg;
    if (!levels.empty()) {
      // Cap MG-CG at a modest budget: if it hasn't converged by then, geometric
      // multigrid is not helping on this operator (adversarial contrast) and the
      // Jacobi-CG fallback below will be faster. Never exceed the caller's cap.
      const int mg_cap = std::min(cap, kMgIterBudget);
      int it = 0;
      double res = 0.0;
      const bool ok = mgpcg(levels, rg, tolerance, mg_cap, xg, it, res);
      diag.mg_cycles_attempted = it;
      if (ok) {
        diag.iterations = it;
        diag.residual = res;
        diag.converged = true;
        diag.used_multigrid = true;
        diag.mg_levels = static_cast<int>(levels.size());
        solved = true;
      }
      // MG did not converge / broke down -> fall through to the Jacobi-CG fallback.
    }

    if (!solved) {
      // Exact fallback: numerically identical to fea_solve_cg's inner solve.
      // Reports the Jacobi attempt in *info (used_multigrid=false); throws on
      // non-convergence just like fea_solve_cg.
      try {
        xg = jacobi_cg_fallback(Kgg, rg, tolerance, cap, &diag);
      } catch (...) {
        if (info) *info = diag;
        throw;
      }
    }

    for (int r = 0; r < ng; ++r) u[s.freedofs[static_cast<std::size_t>(kept[r])]] = xg[r];
  }

  if (info) *info = diag;

  FeaSolution sol;
  sol.u.assign(u.data(), u.data() + s.ndof);
  return sol;
}

// ===========================================================================
// Matrix-free geometric multigrid (handoff: matrix-free multigrid).
//
// The FINEST level is MATRIX-FREE: its matvecs, residuals and damped-Jacobi
// smoother use fea_detail's element-by-element apply (mf_apply_full via
// MatfreeReduced::apply_kgg) and matrix-free Jacobi diagonal — the assembled
// fine operator A0 (the sparse K that OOMs on the ~623k-voxel design box) is
// NEVER built. Only the (>=8x smaller) COARSE operators are assembled.
//
// STEP 0 coarse-operator strategy (see docs/handoffs/078): matrix-free GALERKIN
// via an element-local triple product. The level-1 operator A1 = P0^T A0 P0 is
// formed by projecting each solid element's reference block factor*Ke through
// the trilinear prolongation restricted to that element's <=24 local coarse
// DOFs, then scattering the small projected block. This reproduces the assembled
// Galerkin A1 DOF-for-DOF (to summation roundoff) WITHOUT ever assembling A0, so
// it keeps Galerkin's robustness under the SIMP soft-void modulus contrast
// (rho_min^p high contrast) — the documented reason Galerkin was chosen over
// rediscretisation — while removing the fine matrix. Levels 2.. are the ordinary
// assembled Galerkin products on the (small) A1 via the shared build_hierarchy.
// The V-cycle structure (equal pre/post damped-Jacobi, R = P0^T, exact coarse
// solve) is preserved, so the preconditioner stays SPD and CG-valid.
// ===========================================================================

using fea_detail::MatfreeReduced;
using fea_detail::MfCubElem;
using fea_detail::MfElem;
using fea_detail::MfLatticeArrays;

// A matrix-free multigrid hierarchy: level 0 is the matrix-free fine operator
// `m`; levels 1.. are the assembled `coarse` Levels (coarse[0] == level 1).
struct MfHierarchy {
  const MatfreeReduced* m = nullptr;  // fine (level 0), matrix-free
  Vec fine_dinv;                      // 1/diag(A0) at the fine level
  SpMat P0;                           // prolongation level1 -> fine (ng x nc1)
  std::vector<Level> coarse;          // assembled levels 1..L (coarse[0]==lvl 1)
  // Point-block smoother data for the FINE (matrix-free) level: EMPTY on the
  // shipped scalar path. Coarse levels carry their own on Level::pbd.
  BlockDiag fine_pbd;
  // l1-Jacobi inverse diagonal of the FINE level (safe retry only; empty on the
  // shipped path).
  Vec fine_dl1inv;
  // Stage 5: the fine level's lambda_max(D^-1 A) bound (see Level::lambda); 0 =
  // not computed, which the shipped path never does.
  double fine_lambda = 0.0;
  int levels() const { return 1 + static_cast<int>(coarse.size()); }
};

}  // namespace

// STAGE 7 STEP 10b: THE KEPT MAP (fea.hpp MgMapKeeper). The halved map a solve ran on, between solves: its fine
// level's pointer is stale until the solve that takes it re-points it; the grid, the kept-DOF set and the element
// list it was built on decide whether a solve may take it, and `factors` says which stiffness its levels hold.
// What summing level 1's stiffness again needs, made once per kept map (mg_a1_parts): each element's coarse DOFs
// (sorted), each coarse DOF's elements (in element order), and each element's Galerkin block S = W^T Ke W in its
// sorted coarse order: one block per colour for the generic cubes (all 24 coarse DOFs kept, every fine DOF kept:
// the same W for every cube of a colour, as the build's colour cache), each other cube its own.
// CARVE MEMORY (brief_carve_memory B4): the other cubes' blocks are no longer kept (4,608 bytes each, one for every
// cube at the edge of the solid or at an anchor): mf_a1_update works out the few it reads, exactly as here.
struct A1Parts {
  std::vector<int> e_off, e_cds;  // element e's coarse DOFs: e_cds[e_off[e] .. e_off[e+1])
  std::vector<int> c_off, c_el;   // coarse DOF j's elements: c_el[c_off[j] .. c_off[j+1]), rising
  std::vector<long long> s_at;    // element e's block: s_color + s_at[e] (generic, s_at < 0: -1 - colour * 576) or
                                  // kA1Own (its own block, worked out when read: a1_own_block)
  std::vector<double> s_color;
};
constexpr long long kA1Own = 1;

// CARVE MEMORY (B4): a non-generic element's Galerkin block S = W^T Ke W in its sorted coarse order (cds, mloc), made
// exactly as mg_a1_parts made it: W's rows are P0's rows for the element's kept fine DOFs (one entry each, so W holds
// P0's own values), then the same two sums in the same order. `active`: global DOF -> kept DOF, or -1.
void a1_own_block(const MatfreeReduced& m, const SpMat& P0, const std::vector<int>& active, const MfElem& el,
                  const int* cds, int mloc, std::vector<double>& W, std::vector<double>& KW, std::vector<double>& S) {
  constexpr int kDof = Hex8Stiffness::kDof;
  const int* Po = P0.outerIndexPtr();
  const int* Pi = P0.innerIndexPtr();
  const double* Pv = P0.valuePtr();
  W.assign(static_cast<std::size_t>(kDof) * mloc, 0.0);
  KW.assign(static_cast<std::size_t>(kDof) * mloc, 0.0);
  S.assign(static_cast<std::size_t>(mloc) * mloc, 0.0);
  for (int r = 0; r < kDof; ++r) {
    const int kg = active[static_cast<std::size_t>(el.edof[r])];
    if (kg < 0) continue;
    for (int idx = 0; idx < mloc; ++idx) {  // P0(kg, cds[idx]): column cds[idx], its rows rising
      const int c = cds[idx];
      const int* lo = Pi + Po[c];
      const int* hi = Pi + Po[c + 1];
      const int* at = std::lower_bound(lo, hi, kg);
      if (at != hi && *at == kg) W[static_cast<std::size_t>(r) * mloc + idx] += Pv[at - Pi];
    }
  }
  for (int r = 0; r < kDof; ++r)
    for (int cl = 0; cl < mloc; ++cl) {
      double sum = 0.0;
      for (int c = 0; c < kDof; ++c) sum += m.Ke(r, c) * W[static_cast<std::size_t>(c) * mloc + cl];
      KW[static_cast<std::size_t>(r) * mloc + cl] = sum;
    }
  for (int cl = 0; cl < mloc; ++cl)
    for (int dl = 0; dl < mloc; ++dl) {
      double sum = 0.0;
      for (int r = 0; r < kDof; ++r)
        sum += W[static_cast<std::size_t>(r) * mloc + cl] * KW[static_cast<std::size_t>(r) * mloc + dl];
      S[static_cast<std::size_t>(cl) * mloc + dl] = sum;
    }
}

struct MgMapKeeper::Impl {
  MfHierarchy H;                // the halved map; its coarse stiffness is that of `factors`
  A1Parts parts;                // for summing level 1 again where cubes changed
  std::vector<double> factors;  // the element factors H's level-1 stiffness holds
  std::vector<int> elem_dof0;   // each element's first DOF: the element list the map was built on
  bool have = false;
  int nnx = 0, nny = 0, nnz = 0;
  std::vector<int> kept_global;
  MgMapKeeper::Counts counts;
  std::atomic<int> in_scope{0};  // the keeper's own scopes open now (no set-aside while one is)
  void drop() {
    H = MfHierarchy{};
    parts = A1Parts{};
    std::vector<double>().swap(factors);
    std::vector<int>().swap(elem_dof0);
    have = false;
    std::vector<int>().swap(kept_global);
  }
};
MgMapKeeper::MgMapKeeper() : impl_(new Impl()) {}
MgMapKeeper::~MgMapKeeper() = default;
bool MgMapKeeper::has_map() const { return impl_->have; }
void MgMapKeeper::clear() { impl_->drop(); }
MgMapKeeper::Counts MgMapKeeper::counts() const { return impl_->counts; }

namespace {
thread_local MgMapKeepScope* g_mg_keep = nullptr;  // the innermost scope on this thread; null: none
// CARVE MEMORY (B2, fea.hpp MgMapAsideScope): the keeper whose idle map a solve outside its scope sets aside, and
// the lock a set-aside and a keeper's scope opening take (a map is never dropped under a scope that has opened).
std::atomic<MgMapKeeper*> g_mg_aside{nullptr};
std::mutex g_mg_aside_mu;
}  // namespace

MgMapKeepScope::MgMapKeepScope(MgMapKeeper* keeper, bool reuse) {
  if (keeper == nullptr) return;
  keeper_ = keeper;
  reuse_ = reuse;
  on_ = true;
  prev_ = g_mg_keep;
  g_mg_keep = this;
  std::lock_guard<std::mutex> lock(g_mg_aside_mu);
  ++keeper_->impl()->in_scope;
}
MgMapKeepScope::~MgMapKeepScope() {
  if (!on_) return;
  {
    std::lock_guard<std::mutex> lock(g_mg_aside_mu);
    --keeper_->impl()->in_scope;
  }
  g_mg_keep = prev_;
}

namespace {
// Called as a solve outside every keeper scope begins: the idle kept map goes first.
void mg_set_aside() {
  if (g_mg_aside.load() == nullptr) return;
  std::lock_guard<std::mutex> lock(g_mg_aside_mu);
  MgMapKeeper* const keeper = g_mg_aside.load();  // read again under the lock: the scope may have just ended
  if (keeper == nullptr) return;
  MgMapKeeper::Impl& k = *keeper->impl();
  if (!k.have || k.in_scope.load() > 0) return;
  k.drop();
  ++k.counts.set_aside;
}
}  // namespace
MgMapAsideScope::MgMapAsideScope(MgMapKeeper* keeper) {
  if (keeper == nullptr) return;
  on_ = true;
  g_mg_aside.store(keeper);
}
MgMapAsideScope::~MgMapAsideScope() {
  if (!on_) return;
  std::lock_guard<std::mutex> lock(g_mg_aside_mu);
  g_mg_aside.store(nullptr);
}

// The solve's side of the scope (fea.hpp declares it a friend).
struct MgMapKeepAccess {
  static MgMapKeeper::Impl& keeper(MgMapKeepScope& s) { return *s.keeper_->impl(); }
  static bool& reuse(MgMapKeepScope& s) { return s.reuse_; }
  static int& built(MgMapKeepScope& s) { return s.built_; }
};

namespace {

// Preallocated scratch for the matrix-free V-cycle + MG-CG, sized once per solve
// and reused across every iteration so the numerically-hot path performs NO
// per-iteration heap allocation (handoff 079's named lever). Every buffer is
// written in full before it is read, so reuse is bit-for-bit identical to the
// previous allocate-fresh-each-call code — the arithmetic and its ordering are
// unchanged; only the storage is recycled.
struct MfScratch {
  // Fine-level (ng) work vectors.
  Vec Ax;    // A0 * x from the fine matvec / jacobi sweep
  Vec vr;    // V-cycle fine residual b - A0 x
  Vec prol;  // P0 * ec (prolongated coarse correction)
  Vec Ap;    // MG-CG: A0 * p
  Vec zc;    // MG-CG: preconditioned residual (z / znew are ping-ponged here)
  // Coarse (nc) work vectors.
  Vec bc;    // restricted residual P0^T r
  Vec ec;    // coarse-grid correction (FP64, from the exact coarse solve)

  // Stage 5 Chebyshev fine-level work (residual, direction); sized on first
  // use, so the shipped path allocates none of it. `Ax` above is the A*d image.
  Vec chr, chd;

  void resize(int ng, int nc) {
    Ax.resize(ng); vr.resize(ng); prol.resize(ng); Ap.resize(ng); zc.resize(ng);
    bc.resize(nc); ec.resize(nc);
  }
};

// Fine-level matrix-free matvec y = A0 x (restricted to the kept DOFs), writing
// into the caller-owned `y` (reused across calls). Eigen vectors store their
// entries contiguously, so apply_kgg_raw drives the element apply straight off
// x.data()/y.data() with NO marshalling copies (the previous version allocated
// two std::vectors and an output Vec every call).
inline void mf_fine_matvec(const MfHierarchy& H, const Vec& x, Vec& y) {
  const int n = H.m->ng;
  y.resize(n);
  H.m->apply_kgg_raw(x.data(), y.data());
}

// One fine-level smoother sweep, matrix-free: x <- x + omega*Dinv.*(b-A0 x) on
// the shipped scalar path, or the per-node 3x3 block inverse applied to the same
// residual when the point-block smoother is selected. Either way exactly ONE
// operator apply per sweep — the sweep count is the honest cost currency.
inline void mf_jacobi_sweep(const MfHierarchy& H, MfScratch& S, const Vec& b,
                            Vec& x, const MgOpts& o) {
  mf_fine_matvec(H, x, S.Ax);
  if (o.l1) {  // safe retry only (see g_mg_safe_retry)
    x += (H.fine_dl1inv.array() * (b - S.Ax).array()).matrix();
    return;
  }
  if (o.point_block && !H.fine_pbd.empty()) {
    S.vr = b - S.Ax;
    block_apply(H.fine_pbd, o.omega, S.vr, x);
    return;
  }
  x += level_weight(o, H.fine_lambda) * (H.fine_dinv.array() * (b - S.Ax).array()).matrix();
}

// One fine smoothing step: the stage-5 Chebyshev when selected and the fine
// level has its lambda bound (never on the l1 safe retry), else one sweep as
// before. With x still zero the Chebyshev skips the A*0 apply.
inline void mf_smooth(const MfHierarchy& H, MfScratch& S, const Vec& b, Vec& x,
                      const MgOpts& o, bool x_zero) {
  if (o.cheb && !o.l1 && H.fine_lambda > 0.0) {
    cheb4_smooth([&H](const Vec& v, Vec& y) { mf_fine_matvec(H, v, y); }, H.fine_dinv,
                 H.fine_lambda, o.cheb_degree, b, x, x_zero, S.chr, S.chd, S.Ax);
    return;
  }
  mf_jacobi_sweep(H, S, b, x, o);
}

// Symmetric V-cycle with a matrix-free finest level, writing the result into the
// caller-owned `x` (reused). The coarse-grid correction reuses the assembled
// v_cycle on the coarse hierarchy, so this is a valid SPD preconditioner (equal
// pre/post smoothing, R = P0^T, exact coarse solve).
void mf_v_cycle(const MfHierarchy& H, MfScratch& S, const Vec& b, Vec& x,
                const MgOpts& o) {
  x.setZero(H.m->ng);
  for (int s = 0; s < o.pre; ++s) mf_smooth(H, S, b, x, o, /*x_zero=*/s == 0);

  // gamma == 1 is the shipped V-cycle: one coarse-grid correction. gamma == 2
  // repeats it against a freshly recomputed fine residual (the W-cycle).
  for (int g = 0; g < o.gamma; ++g) {
    mf_fine_matvec(H, x, S.Ax);
    S.vr = b - S.Ax;                            // fine residual
    S.bc.noalias() = H.P0.transpose() * S.vr;   // restrict (R = P0^T)
    S.ec = v_cycle(H.coarse, 0, S.bc, o, 1);    // coarse-grid correction
    S.prol.noalias() = H.P0 * S.ec;             // prolongate + correct
    x += S.prol;
  }

  for (int s = 0; s < o.post; ++s) mf_smooth(H, S, b, x, o, /*x_zero=*/false);
}

// MG-preconditioned CG with the matrix-free finest level. Identical algorithm
// and stopping criterion to mgpcg (||b - A x|| / ||b|| <= tol), only the fine
// matvec and preconditioner are matrix-free. Returns false (with diagnostics) on
// non-convergence within max_it or a non-finite iterate -> caller falls back.
// All work vectors come from `S` (sized once), so the loop heap-allocates nothing.
//
// THE SWITCH'S PROBE (TO stage 5, section 4). At its checkpoints the
// halved-grid PCG may ask try_switch() to build the algebraic hierarchy BESIDE
// the one in use. Built: the PCG ends (returns false with `switched` set) and
// the caller restarts on the new hierarchy. Refused: nothing changes and the
// SAME PCG carries on, so a refusal costs no cycles. One attempt per solve.
struct SwitchProbe {
  int window = 0;              // cycles per checkpoint (fixed K: the attempt's cycle)
  bool auto_mode = false;      // false: attempt at the first checkpoint (fixed K)
  double min_remaining = 0.0;  // auto: attempt when at least this many cycles are predicted
  std::function<bool()> try_switch;
  bool tried = false, switched = false;
  int at = 0;  // the cycle of the attempt
  static constexpr int kRecent = 3;
  double recent[kRecent] = {1.0, 1.0, 1.0};  // the last windows' per-cycle contraction
  int nrecent = 0;
};

bool mf_mgpcg(const MfHierarchy& H, MfScratch& S, const Vec& b, double tol,
              int max_it, Vec& x, int& iters, double& resid,
              fea_detail::RecycleReport* rec = nullptr,
              const Vec* x0 = nullptr, const MgOpts* opts_in = nullptr,
              int progress_window = 0, double progress_gain = 0.0,
              int first_window = 0, SwitchProbe* probe = nullptr) {
  // `opts_in` is the safe retry's l1 recipe; null (every shipped call) reads the
  // tuning exactly as before.
  const MgOpts opts = opts_in != nullptr ? *opts_in : mg_opts_now();
  auto precondition = [&](const Vec& rr, Vec& zz) {
    mf_v_cycle(H, S, rr, zz, opts);
  };
  const int n = H.m->ng;
  const double bnorm = b.norm();
  iters = 0;
  resid = 0.0;
  if (!(bnorm > 0.0)) {          // zero RHS -> zero solution, trivially converged
    x = Vec::Zero(n);
    return true;
  }
  const double threshold = tol * bnorm;

  // Krylov recycling (handoff 133): the SPD additive coarse correction wrapping
  // the V-cycle. Recycling is OUTSIDE the preconditioner, so the FP64 and FP32
  // V-cycles are both untouched and both keep whatever they do today. Inert (and
  // allocation-free) when recycling is off.
  fea_detail::RecycleSession recycle(
      n, H.m->invdiag.data(),
      [&H](const double* xin, double* yout) { H.m->apply_kgg_raw(xin, yout); },
      fea_detail::rc_wrap_multigrid());
  if (rec != nullptr) {
    rec->dim = recycle.dim();
    rec->setup_matvecs += recycle.setup_matvecs();
  }

  // WARM START (task 2026-08-10-plsm-production, S3): x0 == nullptr is the
  // pre-feature path, byte-for-byte — `x = 0` and `r = b - A*0 = b`, with no
  // matvec spent. With a guess, one extra fine matvec buys the true initial
  // residual; everything after this is the identical recurrence, and the
  // stopping test below is still ||r|| <= tol*||b|| — relative to the RHS, not
  // to the initial residual — so a warm solve satisfies the same criterion a
  // cold one does.
  Vec r(n);
  if (x0 != nullptr && x0->size() == n && x0->allFinite()) {
    x = *x0;
    mf_fine_matvec(H, x, S.Ap);
    r = b - S.Ap;
  } else {
    x = Vec::Zero(n);
    r = b;                                // r = b - A*0
  }
  // The STARTING relative residual is what an attempt that breaks down before
  // its first update reports (the early returns below fire before the loop sets
  // `resid`): reporting 0 there read as "improved" / "productive" to the safe
  // retry's seeding and latch tests. Every converging solve overwrites it in
  // the loop, so no reported number of a converging solve changes.
  resid = r.norm() / bnorm;
  Vec z(n);
  precondition(r, z);                      // z = M^{-1} r
  recycle.augment(r.data(), z.data());     // + U E^-1 U^T r
  // TEST ONLY (fea_detail::mg_safe_test_force_breakdown): only the safe retry
  // passes `opts_in`, and the injector is 0 unless a test sets it.
  if (opts_in != nullptr && g_mg_safe_test_breakdown != 0) {
    if (g_mg_safe_test_breakdown == 1)
      z.setConstant(std::numeric_limits<double>::quiet_NaN());
    else
      z.setZero();
  }
  Vec p = z;
  double rz = r.dot(z);
  if (!std::isfinite(rz)) return false;
  // PROGRESS WINDOW (safe retry only; 0 on every shipped call): every
  // `progress_window` cycles the window's best relative residual must be at
  // most `progress_gain` x the previous checkpoint's (the start's for the first
  // window), else the attempt ends as not converged. Cycle-count driven, so
  // deterministic. `first_window` > 0 lengthens the FIRST window only (the
  // cold-start safe retry; see kSafeColdFirstWindow); 0 keeps every window at
  // `progress_window`, i.e. checkpoints at exactly the multiples of it.
  double prog_prev = resid;
  double prog_min = std::numeric_limits<double>::infinity();
  int prog_next = first_window > 0 ? first_window : progress_window;
  double sw_prev = resid;
  double sw_min = std::numeric_limits<double>::infinity();
  int sw_next = probe != nullptr ? probe->window : 0;

  const auto deadline = mg_attempt_deadline(kMgAttemptWallGuardSec);
  for (int k = 1; k <= max_it; ++k) {
    // Wall-clock safety net (handoff 128): bail to the exact Jacobi-CG fallback
    // if this attempt has run past the guard (see mgpcg for the rationale).
    if (std::chrono::steady_clock::now() > deadline) return false;
    // THE SOLVE DEADLINE (task 2026-08-03-preflight-feasibility-and-divergence,
    // guard 3). Disarmed by default. Bail the SAME way the guard above does —
    // to the exact Jacobi-CG fallback, whose own deadline poll then throws
    // SolverDeadlineExceeded. Bailing rather than throwing here keeps this
    // function's "false means fall back" contract intact.
    {
      const double sd = fea_detail::mf_solve_deadline();
      if (sd > 0.0 && (k % fea_detail::kSolveDeadlinePollIters) == 0 &&
          fea_detail::mf_steady_ms() >= sd)
        return false;
    }
    mf_fine_matvec(H, p, S.Ap);           // A p is FP64 (defines the residual)
    // Sample this direction with its already-computed image (no extra matvec).
    recycle.observe(k - 1, p.data(), S.Ap.data());
    const double pAp = p.dot(S.Ap);
    if (!(pAp > 0.0) || !std::isfinite(pAp)) return false;  // breakdown
    const double alpha = rz / pAp;
    x += alpha * p;
    r -= alpha * S.Ap;
    iters = k;
    const double rn = r.norm();
    resid = rn / bnorm;
    if (rn <= threshold) {
      const bool ok = x.allFinite();
      // Rebuild the carried basis only from a solve that reached tolerance.
      if (ok) recycle.commit();
      return ok;
    }
    if (progress_window > 0) {
      prog_min = std::min(prog_min, resid);
      if (k == prog_next) {
        if (!(prog_min <= progress_gain * prog_prev)) return false;
        prog_prev = prog_min;
        prog_min = std::numeric_limits<double>::infinity();
        prog_next += progress_window;
      }
    }
    if (probe != nullptr && !probe->tried && probe->window > 0) {
      sw_min = std::min(sw_min, resid);
      if (k == sw_next) {
        // ROUND 3 (2026-11-28; chosen from the per-window traces of 40 reference
        // solves and the five test shapes). Fixed K attempts at cycle K. `auto`
        // never judges the FIRST window: on nearly every solve the residual's
        // 2-norm RISES there (1.1x to 14x the start), healthy or stuck alike, so it
        // predicts nothing. From the second checkpoint on, rho = the FASTEST
        // per-cycle contraction among the last kRecent windows (a PCG residual is
        // noisy window to window and speeds up late, so the optimistic pace; an
        // early lucky window ages out), and the cycles still needed at that pace
        // are log(tol / best) / log(rho) (unbounded when rho >= 1). Attempt when
        // they are at least `min_remaining` (100: on the traces any value from 75
        // to 150 gives the same decisions). Deterministic: this solve's cycle
        // counts and residuals only.
        bool attempt = false;
        if (!probe->auto_mode) {
          attempt = true;
        } else if (k > probe->window) {
          const double w_rho = (sw_prev > 0.0 && sw_min > 0.0)
                                   ? std::pow(sw_min / sw_prev, 1.0 / probe->window)
                                   : 1.0;
          for (int i = SwitchProbe::kRecent - 1; i > 0; --i)
            probe->recent[i] = probe->recent[i - 1];
          probe->recent[0] = w_rho;
          probe->nrecent = std::min(probe->nrecent + 1, SwitchProbe::kRecent);
          double rho = 1.0;
          for (int i = 0; i < probe->nrecent; ++i) rho = std::min(rho, probe->recent[i]);
          const double left = sw_min <= tol ? 0.0
                              : rho < 1.0   ? std::log(tol / sw_min) / std::log(rho)
                                            : std::numeric_limits<double>::infinity();
          attempt = left >= probe->min_remaining;
        }
        if (attempt) {
          probe->tried = true;
          probe->at = k;
          if (probe->try_switch()) { probe->switched = true; return false; }
        } else {
          sw_prev = sw_min;
          sw_min = std::numeric_limits<double>::infinity();
          sw_next += probe->window;
        }
      }
    }
    precondition(r, S.zc);               // znew = M^{-1} r (reused buffer)
    recycle.augment(r.data(), S.zc.data());  // + U E^-1 U^T r
    const double rznew = r.dot(S.zc);
    if (!std::isfinite(rznew)) return false;
    const double beta = rznew / rz;
    p = S.zc + beta * p;
    rz = rznew;
  }
  return false;  // hit the iteration cap without converging
}

// Build the matrix-free multigrid hierarchy from the matrix-free fine operator
// `m` whose kept DOFs sit on the node grid (nnx,nny,nnz). Returns false (leaving
// `out` unusable) if a usable hierarchy cannot be built (fine not 2x-divisible,
// or the coarse operator not factorable) — the caller then falls back to the
// matrix-free Jacobi-CG. The FINE operator A0 is never assembled: A1 is formed
// by an element-local Galerkin triple product, all coarser levels by build_hierarchy.
// Every level's DOF count, finest first, recorded by BOTH hierarchy builders so
// a V-cycle can be priced in DOF-weighted operator applies whichever shape ran
// (task: algebraic-level1-coarsening, bar AH5). Pure observation.
void record_hierarchy_dims(const MatfreeReduced& m,
                           const std::vector<Level>& coarse) {
  g_mg_last_level_dims.clear();
  g_mg_last_level_dims.push_back(m.ng);  // the matrix-free fine level
  for (const Level& L : coarse) g_mg_last_level_dims.push_back(L.n);
}

// Defined below build_mf_hierarchy; declared here because both hierarchy shapes
// use them. See their definitions for what they do and why they are shared.
SpMat galerkin_a1_from_prolong(
    const MatfreeReduced& m, const std::vector<int>& active,
    const std::vector<std::vector<std::pair<int, double>>>& prolong, int nc,
    bool allow_color_cache);
void mf_build_point_block_fine(const MatfreeReduced& m,
                               const std::vector<int>& active,
                               const fea_detail::MgTuning& tune,
                               MfHierarchy& out);
bool build_mf_hierarchy_algebraic(const MatfreeReduced& m, int nnx, int nny,
                                  int nnz, MfHierarchy& out);

bool build_mf_hierarchy(const MatfreeReduced& m, int nnx, int nny, int nnz,
                        MfHierarchy& out) {
  // ALGEBRAIC LEVEL-1 COARSENING (task: algebraic-level1-coarsening), DISARMED
  // by default. When armed, level 1 is an AGGREGATION of the fine operator
  // rather than a halving of the fine grid — the space PR 283 measured at
  // 56.3293 % capture against the geometric 1.5954 % on the maintainer's dilute
  // field. A refusal (aggregation declined, coarsening control rejected a level,
  // the byte cap would be exceeded) falls straight through to the geometric
  // builder below, which is untouched. With the flag off — the library default,
  // and what every reference run sees — this `if` is the only added instruction
  // and the rest of this function is byte-for-byte the shipped path.
  const SolverSettings* so = fea_detail::mf_settings_override();  // E-01
  const bool alg_level1 = so != nullptr ? so->mg_algebraic_level1 : g_mg_alg_level1;
  if (alg_level1 && build_mf_hierarchy_algebraic(m, nnx, nny, nnz, out))
    return true;

  const fea_detail::MgTuning& tune = g_mg_tuning;
  const int fex = nnx - 1, fey = nny - 1, fez = nnz - 1;  // fine element dims
  // Parity pad (task: multigrid-odd-axis-cliff / multigrid-deep-block-pad): a
  // grid the coarsening rule rejects — odd fine axis or all-even deep block —
  // used to fail this gate outright; the whole run then rode Jacobi-CG. The
  // hierarchy is
  // instead built on the padded INDEX SPACE extents; the virtual high-side
  // nodes are inactive everywhere below, so P0's rows, A1 and every coarse
  // operator involve exactly the real active DOFs. Grids that already coarsen
  // leave (pex,pey,pez) == (fex,fey,fez) and this function byte-identical.
  int pex, pey, pez;
  mg_effective_extents(fex, fey, fez, pex, pey, pez,
                       mg_unpadded_stop_active(fex, fey, fez, m.ng, [&](int r) {
                         return m.kept_global[static_cast<std::size_t>(r)];
                       }));
  if ((pex & 1) || (pey & 1) || (pez & 1)) return false;
  const int cex = pex / 2, cey = pey / 2, cez = pez / 2;
  if (cex < kMinCoarseElems || cey < kMinCoarseElems || cez < kMinCoarseElems)
    return false;
  const int cnx = cex + 1, cny = cey + 1, cnz = cez + 1;

  // Fine active map: global DOF (node*3+comp) -> kept id (0..ng-1), or -1.
  std::vector<int> active(static_cast<std::size_t>(m.ndof), -1);
  for (int kg = 0; kg < m.ng; ++kg)
    active[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(kg)])] =
        kg;

  auto fnode_index = [&](int a, int b, int c) { return (c * nny + b) * nnx + a; };

  // Coarse (level-1) active DOFs: active iff the coincident fine node-DOF is.
  // A coarse node whose coincident fine node lies in the virtual pad (beyond
  // the real node grid) has no fine DOF and stays inactive; on an unpadded
  // grid the bounds test never fires and the enumeration is byte-identical.
  std::vector<int> cactive(static_cast<std::size_t>(cnx) * cny * cnz * 3, -1);
  int nc = 0;
  for (int c = 0; c < cnz; ++c)
    for (int b = 0; b < cny; ++b)
      for (int a = 0; a < cnx; ++a) {
        if (2 * a >= nnx || 2 * b >= nny || 2 * c >= nnz) continue;  // pad node
        const int fnode = fnode_index(2 * a, 2 * b, 2 * c);
        const int cnode = (c * cny + b) * cnx + a;
        for (int comp = 0; comp < 3; ++comp)
          if (active[static_cast<std::size_t>(fnode) * 3 + comp] >= 0)
            cactive[static_cast<std::size_t>(cnode) * 3 + comp] = nc++;
      }
  if (nc == 0) return false;

  // Prolongation P0 (fine kept rows x coarse cols) + per-kept-DOF coarse weight
  // list `prolong` (the rows of P0, used by the element-local Galerkin below).
  // Identical trilinear stencil to build_hierarchy's fine-level P.
  std::vector<Trip> ptrips;
  ptrips.reserve(static_cast<std::size_t>(m.ng) * 8);
  std::vector<std::vector<std::pair<int, double>>> prolong(
      static_cast<std::size_t>(m.ng));
  for (int fc = 0; fc < nnz; ++fc)
    for (int fb = 0; fb < nny; ++fb)
      for (int fa = 0; fa < nnx; ++fa) {
        const int fnode = fnode_index(fa, fb, fc);
        int hasActive = 0;
        for (int comp = 0; comp < 3; ++comp)
          if (active[static_cast<std::size_t>(fnode) * 3 + comp] >= 0)
            hasActive = 1;
        if (!hasActive) continue;
        int ia[2], ib[2], ic[2];
        double wa[2], wb[2], wc[2];
        const int na = axis_weights(fa, ia, wa);
        const int nb = axis_weights(fb, ib, wb);
        const int ncz = axis_weights(fc, ic, wc);
        for (int comp = 0; comp < 3; ++comp) {
          const int row = active[static_cast<std::size_t>(fnode) * 3 + comp];
          if (row < 0) continue;
          for (int x = 0; x < na; ++x)
            for (int y = 0; y < nb; ++y)
              for (int z = 0; z < ncz; ++z) {
                const int cnode = (ic[z] * cny + ib[y]) * cnx + ia[x];
                const int col = cactive[static_cast<std::size_t>(cnode) * 3 + comp];
                if (col < 0) continue;  // inactive coarse node -> weight 0
                const double w = wa[x] * wb[y] * wc[z];
                ptrips.emplace_back(row, col, w);
                prolong[static_cast<std::size_t>(row)].emplace_back(col, w);
              }
        }
      }
  SpMat P0(m.ng, nc);
  P0.setFromTriplets(ptrips.begin(), ptrips.end());
  P0.makeCompressed();
  std::vector<Trip>().swap(ptrips);  // P0 is built; free the triplet scratch

  SpMat A1 = galerkin_a1_from_prolong(m, active, prolong, nc,
                                      /*allow_color_cache=*/true);
  std::vector<std::vector<std::pair<int, double>>>().swap(prolong);  // done with W

  // Coarser levels 2.. via the shared assembled Galerkin builder, seeded at A1.
  // Frugal (column-blocked) coarse products keep the design-box peak in budget.
  // A TOTAL depth cap of N leaves N-1 levels for this sub-hierarchy (level 0 is
  // the matrix-free fine one); 0 keeps the shipped, cap-driven depth.
  const int sub_cap = tune.max_levels > 0 ? tune.max_levels - 1 : 0;
  std::vector<Level> coarse;
  // The coarse-space seam (task: hybrid-amg-coarsening-probe). A harness may
  // supply the prolongators for levels 2.. from A1 by ALGEBRAIC aggregation
  // instead of by halving the grid. Nothing below the `if` runs — and nothing is
  // even copied out of the solver — unless a hook is installed, which no
  // production path does; a hook that declines or returns a hierarchy this file
  // rejects falls straight through to the geometric builder.
  if (g_mg_coarse_hook) {
    fea_detail::MgCoarseSeam seam;
    seam.n1 = static_cast<int>(A1.cols());
    seam.a1_outer = A1.outerIndexPtr();
    seam.a1_inner = A1.innerIndexPtr();
    seam.a1_val = A1.valuePtr();
    seam.p0.rows = static_cast<int>(P0.rows());
    seam.p0.cols = static_cast<int>(P0.cols());
    for (int j = 0; j < P0.outerSize(); ++j)
      for (SpMat::InnerIterator it(P0, j); it; ++it) {
        seam.p0.row.push_back(static_cast<int>(it.row()));
        seam.p0.col.push_back(static_cast<int>(it.col()));
        seam.p0.val.push_back(it.value());
      }
    seam.cnx = cnx;
    seam.cny = cny;
    seam.cnz = cnz;
    seam.cactive = &cactive;
    coarse = build_hierarchy_from_prolongators(A1, cnx, cny, cnz, cactive,
                                               g_mg_coarse_hook(seam));
  }
  if (coarse.empty())
    coarse = build_hierarchy(A1, cnx, cny, cnz, cactive,
                             /*frugal=*/true, sub_cap,
                             /*global_level0=*/1);
  if (coarse.empty()) {
    // A1 alone could not seed a >=2-level sub-hierarchy. Use A1 as the sole
    // (directly factored) coarse level if small enough, giving a 2-level
    // matrix-free cycle (fine matrix-free + A1 direct); else no usable hierarchy.
    if (static_cast<int>(A1.cols()) > tune.coarse_dof_cap) return false;
    Level only;
    only.nx = cnx;
    only.ny = cny;
    only.nz = cnz;
    only.n = static_cast<int>(A1.cols());
    only.A = A1;
    only.Dinv = inverse_diagonal(A1);
    only.active = cactive;
    only.coarsest = true;
    only.chol = std::make_shared<Eigen::SimplicialLDLT<SpMat>>();
    only.chol->compute(only.A);
    if (only.chol->info() != Eigen::Success) return false;
    coarse.push_back(std::move(only));
  }

  out.m = &m;
  out.fine_dinv = Eigen::Map<const Vec>(m.invdiag.data(),
                                        static_cast<Eigen::Index>(m.invdiag.size()));
  out.P0 = std::move(P0);
  out.coarse = std::move(coarse);
  record_hierarchy_dims(m, out.coarse);
  mf_build_point_block_fine(m, active, tune, out);
  return true;
}

// The ELEMENT-LOCAL Galerkin product A1 = P0^T A0 P0, formed WITHOUT assembling
// A0 — shared by the GEOMETRIC hierarchy (whose P0 is the trilinear halving
// stencil) and the ALGEBRAIC one (task: algebraic-level1-coarsening, whose P0 is
// an aggregation prolongator). It reads P0 only as `prolong`, the per-kept-fine-
// DOF list of (coarse column, weight) pairs, so it never cared HOW those rows
// were produced; factoring it out is what lets the algebraic level-1 space reuse
// the exact arithmetic the geometric path has always used.
//
// Per element: gather its distinct local coarse DOFs, build the 24 x mloc
// local prolongation W (rows of P0 for the element's kept fine DOFs), and
// scatter W^T (factor*Ke) W. Summing these over all elements yields exactly
// P0^T A0 P0 (A0 = sum_e factor_e S_e^T Ke S_e).
//
// `allow_color_cache` MUST be false for a non-geometric P0. The colour cache
// below is sound only because the trilinear stencil is parity-based and
// translation-invariant, so every element of a colour has the same W; an
// aggregation prolongator has no such property and a cached block would be
// simply wrong. See the cache's own note.
//
// LOCAL BLOCK WIDTH. The geometric stencil gives every element exactly 2x2x2
// coarse nodes = 24 coarse DOFs, so this pass historically used fixed 24x24
// stack arrays. An aggregation can put an element's 8 nodes in up to 8 different
// aggregates of up to 6 modes each — 48 coarse DOFs — so the scratch is sized
// from the measured maximum `mloc` instead. The arithmetic, the loop order and
// the summation order are UNCHANGED; only the row stride differs, so A1 is
// bit-identical to the fixed-array version on the geometric path.
SpMat galerkin_a1_from_prolong(
    const MatfreeReduced& m, const std::vector<int>& active,
    const std::vector<std::vector<std::pair<int, double>>>& prolong, int nc,
    bool allow_color_cache) {
  // ASSEMBLY — TWO-PASS CSR (handoff 085 follow-up). Naively streaming each
  // element's <=kDof^2 = 576 (i,j,v) triplets into a single array is ~576*elements
  // ~= 359M triplets ~= 5.5 GB at the design box (the measured OOM 079 avoided). 079
  // instead accumulated in place via A1.coeffRef, which is memory-bounded but pays an
  // insert cost: the FIRST touch of each (i,j) inserts into a sorted sparse column
  // and shifts its tail, and the column is pre-reserved at the full 81-wide stencil.
  // The two-pass CSR keeps 079's bounded memory, drops that over-reservation, and
  // removes the insert-shifting:
  //   Pass 0  cache each element's distinct coarse DOFs (cds) once (CSR ecds).
  //   Pass 1  SYMBOLIC: build the exact CSC structure (colptr + row-sorted rowidx)
  //           via an inverse map (coarse DOF -> elements) and a column mark, so each
  //           (i,j) is discovered once with O(1) dedup — no triplet array, no insert.
  //           A1 is then created at EXACTLY this structure (values 0), and the scratch
  //           colptr/rowidx freed, so no second nnz-sized array is copied into Eigen.
  //   Pass 2  NUMERIC: recompute each element's block (same W/KW/W^T KW as before) and
  //           add v straight into A1's OWN value array by BINARY SEARCH over A1's
  //           sorted inner indices — a pure search, never an insertion.
  // Pass 2 loops elements in the same order and adds the same nonzero v's to each
  // (i,j) in the same order coeffRef did, so A1 is BIT-FOR-BIT identical to 079's —
  // same values, and the same pattern (every structural (i,j) receives a nonzero
  // contribution; verified by the unchanged nnz). The 078 iteration-count parity
  // (18 == 18) is thus preserved by construction, not merely to roundoff. NOTE: the
  // build is dominated by the element block arithmetic below (~73% of build time,
  // measured), which this assembly change does not touch; coeffRef was ~2 s of it.
  constexpr int kDof = Hex8Stiffness::kDof;  // 24
  // CUBIC LATTICE (multiscale production wiring): the Galerkin product runs
  // over BOTH element lists — the iso elements first (indices [0, niso), the
  // path below unchanged so a cubic-free build is bit-identical), then the
  // cubic elements (indices [niso, nelems)), whose projected block is
  // W^T (a*K_A + b*K_B + c*K_C) W — the coarse-block decomposition PR 252
  // proved identical to the assembled Galerkin product.
  const int niso = static_cast<int>(m.elems.size());
  const int ncub = static_cast<int>(m.cub_elems.size());
  const int nelems = niso + ncub;
  const auto elem_edof = [&](int e) -> const int* {
    return e < niso ? m.elems[static_cast<std::size_t>(e)].edof
                    : m.cub_elems[static_cast<std::size_t>(e - niso)].edof;
  };

  // Pass 0: per-element distinct coarse DOFs (CSR ecds_off/ecds), same discovery
  // order the old per-element loop used, so the projected blocks are identical.
  std::vector<int> ecds_off;
  ecds_off.reserve(static_cast<std::size_t>(nelems) + 1);
  ecds_off.push_back(0);
  std::vector<int> ecds;
  ecds.reserve(static_cast<std::size_t>(nelems) * 8);
  {
    std::vector<int> cds;
    cds.reserve(kDof);
    for (int e = 0; e < nelems; ++e) {
      const int* edof = elem_edof(e);
      cds.clear();
      for (int r = 0; r < kDof; ++r) {
        const int kgr = active[static_cast<std::size_t>(edof[r])];
        if (kgr < 0) continue;
        for (const auto& pr : prolong[static_cast<std::size_t>(kgr)]) {
          bool found = false;
          for (int t : cds)
            if (t == pr.first) { found = true; break; }
          if (!found) cds.push_back(pr.first);
        }
      }
      for (int c : cds) ecds.push_back(c);
      ecds_off.push_back(static_cast<int>(ecds.size()));
    }
  }

  // Pass 1a: inverse map coarse DOF -> elements touching it (CSR inv_off/inv), the
  // column view the symbolic dedup needs.
  std::vector<int> inv_off(static_cast<std::size_t>(nc) + 1, 0);
  for (int e = 0; e < nelems; ++e)
    for (int k = ecds_off[static_cast<std::size_t>(e)];
         k < ecds_off[static_cast<std::size_t>(e) + 1]; ++k)
      ++inv_off[static_cast<std::size_t>(ecds[static_cast<std::size_t>(k)]) + 1];
  for (int j = 0; j < nc; ++j) inv_off[static_cast<std::size_t>(j) + 1] += inv_off[static_cast<std::size_t>(j)];
  std::vector<int> inv(ecds.size());
  {
    std::vector<int> cur(inv_off.begin(), inv_off.end());
    for (int e = 0; e < nelems; ++e)
      for (int k = ecds_off[static_cast<std::size_t>(e)];
           k < ecds_off[static_cast<std::size_t>(e) + 1]; ++k)
        inv[static_cast<std::size_t>(cur[static_cast<std::size_t>(ecds[static_cast<std::size_t>(k)])]++)] = e;
  }

  // Pass 1b: symbolic structure. A column mark (monotone j needs no per-column
  // reset within a sweep) discovers each distinct row once. First sweep counts
  // nnz/col -> colptr; second fills rowidx, then sorts each column's rows.
  std::vector<int> colptr(static_cast<std::size_t>(nc) + 1, 0);
  std::vector<int> mark(static_cast<std::size_t>(nc), -1);
  for (int j = 0; j < nc; ++j) {
    int cnt = 0;
    for (int p = inv_off[static_cast<std::size_t>(j)]; p < inv_off[static_cast<std::size_t>(j) + 1]; ++p) {
      const int e = inv[static_cast<std::size_t>(p)];
      for (int k = ecds_off[static_cast<std::size_t>(e)];
           k < ecds_off[static_cast<std::size_t>(e) + 1]; ++k) {
        const int i = ecds[static_cast<std::size_t>(k)];
        if (mark[static_cast<std::size_t>(i)] != j) { mark[static_cast<std::size_t>(i)] = j; ++cnt; }
      }
    }
    colptr[static_cast<std::size_t>(j) + 1] = cnt;
  }
  for (int j = 0; j < nc; ++j) colptr[static_cast<std::size_t>(j) + 1] += colptr[static_cast<std::size_t>(j)];
  const int a1nnz = colptr[static_cast<std::size_t>(nc)];
  std::vector<int> rowidx(static_cast<std::size_t>(a1nnz));
  std::fill(mark.begin(), mark.end(), -1);
  for (int j = 0; j < nc; ++j) {
    int w = colptr[static_cast<std::size_t>(j)];
    for (int p = inv_off[static_cast<std::size_t>(j)]; p < inv_off[static_cast<std::size_t>(j) + 1]; ++p) {
      const int e = inv[static_cast<std::size_t>(p)];
      for (int k = ecds_off[static_cast<std::size_t>(e)];
           k < ecds_off[static_cast<std::size_t>(e) + 1]; ++k) {
        const int i = ecds[static_cast<std::size_t>(k)];
        if (mark[static_cast<std::size_t>(i)] != j) {
          mark[static_cast<std::size_t>(i)] = j;
          rowidx[static_cast<std::size_t>(w++)] = i;
        }
      }
    }
    std::sort(rowidx.begin() + colptr[static_cast<std::size_t>(j)],
              rowidx.begin() + w);
  }
  std::vector<int>().swap(inv);       // symbolic done; free the column view
  std::vector<int>().swap(inv_off);
  std::vector<int>().swap(mark);

  // Build A1's STRUCTURE from the symbolic CSC (row-sorted, all values 0), then
  // free the scratch colptr/rowidx and accumulate straight into A1's OWN value
  // storage in Pass 2 — no second nnz-sized values array, so peak stays near the
  // final operator (unlike a separate CSC that is then copied into Eigen). Insertion
  // is in increasing (col, row) order into an exact per-column reservation, so it is
  // O(1) amortised (no shifting — the very cost the coeffRef path paid).
  SpMat A1(nc, nc);
  {
    Eigen::VectorXi cnt(nc);
    for (int j = 0; j < nc; ++j)
      cnt[j] = colptr[static_cast<std::size_t>(j) + 1] - colptr[static_cast<std::size_t>(j)];
    A1.reserve(cnt);
    for (int j = 0; j < nc; ++j)
      for (int k = colptr[static_cast<std::size_t>(j)];
           k < colptr[static_cast<std::size_t>(j) + 1]; ++k)
        A1.insert(rowidx[static_cast<std::size_t>(k)], j) = 0.0;
  }
  A1.makeCompressed();
  std::vector<int>().swap(rowidx);   // structure now lives in A1; free the scratch
  std::vector<int>().swap(colptr);

  // Pass 2: numeric. Recompute each element block (W/KW/W^T KW, unchanged) and add v
  // into A1's value array by binary search over A1's (sorted) inner indices — a pure
  // search, never an insertion. The element loop order and the per-(i,j) add order
  // match the old coeffRef path exactly, so A1 is BIT-IDENTICAL to 079's. Every
  // structural (i,j) receives a nonzero contribution (verified: the resulting nnz
  // equals the coeffRef path's), so no explicit zeros are introduced.
  //
  // GALERKIN BLOCK CACHE (handoff 090, opt-in via fea_set_matfree_galerkin_block
  // _cache, default OFF). The block S = W^T Ke W formed here is purely GEOMETRIC:
  // W comes from the trilinear prolongation stencil and Ke is the single reference
  // element stiffness — the element's modulus enters only below, as `el.factor *
  // S`. Since axis_weights is parity-based and translation-invariant, every
  // element whose 24 fine DOFs are all free AND whose 8 coarse nodes are all
  // active (mloc == kDof; see below) has the SAME W — and hence the same S — as
  // any other element of the same (i,j,k) parity, i.e. of the same COLOUR (the key
  // m.elems is already sorted by). Such elements are the interior majority, and on
  // the design box ~94% of them are the soft void the optimizer may grow into: the
  // build was recomputing a handful of identical blocks ~638,000 times. Measured
  // (090): this pass 6.32 s -> 2.25 s, the build 7.81 s -> 3.73 s, on the real
  // 96x80x96 case; what is left of the pass is the scatter, not the arithmetic.
  //
  // mloc == kDof is exactly the genericity test. An element's 8 nodes span 2 coarse
  // indices per axis whatever its parity (an even fine index maps to 1 coarse node,
  // an odd one to 2, and the union over {i, i+1} is 2 either way), so its coarse
  // support is always 2x2x2 nodes x 3 components = 24 coarse DOFs. mloc is the
  // count of DISTINCT coarse DOFs actually discovered, so mloc < kDof iff some
  // coarse DOF was inactive (dropped by `col < 0` in the P0 build); mloc == kDof
  // therefore certifies that no stencil entry was dropped. Combined with every
  // kg[r] >= 0 (no fine row zeroed by a fixed/void DOF), W is fully determined by
  // the colour. Elements failing either test — the BC-fixed and void-gated ones at
  // the boundary — take the unchanged full per-element path.
  //
  // BIT-IDENTICAL: the cached S is the same arithmetic on the same inputs, each
  // element still scales by its OWN el.factor, and the element loop order and the
  // per-(i,j) add order are untouched — so A1, the V-cycle and the iteration count
  // are unchanged. This saves compute; it does not approximate. Nothing is skipped
  // or frozen, so growth into the void is entirely unaffected.
  //
  // The cache is GEOMETRY-ONLY and `allow_color_cache` is how that is enforced:
  // an aggregation prolongator's W depends on which aggregates the element's
  // nodes landed in, which is emphatically NOT a function of the element's
  // parity, so on the algebraic path the caller passes false and every element
  // takes the full per-element path.
  {
    const int* Aouter = A1.outerIndexPtr();
    const int* Ainner = A1.innerIndexPtr();
    double* Aval = A1.valuePtr();
    // Coarse-local width. The geometric stencil always gives exactly kDof; an
    // aggregation can give more (up to 8 aggregates x 6 modes), so the scratch is
    // sized from the measured maximum rather than assumed. Row stride is `mcap`;
    // the arithmetic below is otherwise the historical fixed-array code verbatim.
    int mcap = 0;
    for (int e = 0; e < nelems; ++e)
      mcap = std::max(mcap, ecds_off[static_cast<std::size_t>(e) + 1] -
                                ecds_off[static_cast<std::size_t>(e)]);
    if (mcap < 1) mcap = 1;
    std::vector<double> Wbuf(static_cast<std::size_t>(kDof) * mcap, 0.0);
    std::vector<double> KWbuf(static_cast<std::size_t>(kDof) * mcap, 0.0);
    std::vector<double> Sbuf(static_cast<std::size_t>(mcap) * mcap, 0.0);
    double* const W = Wbuf.data();    // W[r * mcap + cl]
    double* const KW = KWbuf.data();  // KW[r * mcap + cl]
    double* const S = Sbuf.data();    // S[cl * mcap + dl]
    int kg[kDof];

    const bool use_cache = allow_color_cache &&
                           fea_detail::mf_galerkin_block_cache_enabled() &&
                           static_cast<int>(m.color_offsets.size()) ==
                               fea_detail::kNumColors + 1;
    std::vector<double> cacheS;
    std::vector<char> cache_valid;
    if (use_cache) {
      cacheS.assign(
          static_cast<std::size_t>(fea_detail::kNumColors) * mcap * mcap, 0.0);
      cache_valid.assign(static_cast<std::size_t>(fea_detail::kNumColors), 0);
    }
    int color = 0;  // m.elems is colour-sorted; walk the colour ranges alongside e

    // Per-element COMBINED cubic block scratch (row-major, matching m.Ke's
    // access pattern below): Kcomb = a*K_A + b*K_B + c*K_C, the same fuse the
    // apply kernel performs, formed only for cubic elements.
    double Kcomb[kDof][kDof];

    for (int e = 0; e < nelems; ++e) {
      const bool is_cubic = e >= niso;
      if (use_cache && !is_cubic)
        while (color + 1 < fea_detail::kNumColors &&
               e >= m.color_offsets[static_cast<std::size_t>(color) + 1])
          ++color;
      const int cb = ecds_off[static_cast<std::size_t>(e)];
      const int mloc = ecds_off[static_cast<std::size_t>(e) + 1] - cb;
      if (mloc == 0) continue;
      const int* edof = elem_edof(e);
      for (int r = 0; r < kDof; ++r)
        kg[r] = active[static_cast<std::size_t>(edof[r])];

      // The colour cache is an ISO-only optimisation: a cubic element's block
      // depends on its own (a,b,c), so it is never generic.
      bool generic = use_cache && !is_cubic && mloc == kDof;
      if (generic)
        for (int r = 0; r < kDof; ++r)
          if (kg[r] < 0) { generic = false; break; }

      const bool hit = generic && cache_valid[static_cast<std::size_t>(color)] != 0;
      if (hit) {
        const double* src =
            &cacheS[static_cast<std::size_t>(color) * mcap * mcap];
        for (int cl = 0; cl < mloc; ++cl)
          for (int dl = 0; dl < mloc; ++dl)
            S[cl * mcap + dl] = src[cl * mcap + dl];
      } else {
        if (is_cubic) {
          const MfCubElem& cel = m.cub_elems[static_cast<std::size_t>(e - niso)];
          for (int r = 0; r < kDof; ++r)
            for (int c = 0; c < kDof; ++c)
              Kcomb[r][c] = cel.a * m.KA(r, c) + cel.b * m.KB(r, c) +
                            cel.c * m.KC(r, c);
        }
        for (int r = 0; r < kDof; ++r)
          for (int cl = 0; cl < mloc; ++cl) W[r * mcap + cl] = 0.0;
        for (int r = 0; r < kDof; ++r) {
          if (kg[r] < 0) continue;
          for (const auto& pr : prolong[static_cast<std::size_t>(kg[r])]) {
            int idx = 0;
            while (ecds[static_cast<std::size_t>(cb + idx)] != pr.first) ++idx;
            W[r * mcap + idx] += pr.second;
          }
        }
        for (int r = 0; r < kDof; ++r)
          for (int cl = 0; cl < mloc; ++cl) {
            double s = 0.0;
            if (is_cubic) {
              for (int c = 0; c < kDof; ++c)
                s += Kcomb[r][c] * W[c * mcap + cl];
            } else {
              for (int c = 0; c < kDof; ++c) s += m.Ke(r, c) * W[c * mcap + cl];
            }
            KW[r * mcap + cl] = s;
          }
        for (int cl = 0; cl < mloc; ++cl)
          for (int dl = 0; dl < mloc; ++dl) {
            double s = 0.0;
            for (int r = 0; r < kDof; ++r)
              s += W[r * mcap + cl] * KW[r * mcap + dl];
            S[cl * mcap + dl] = s;
          }
        if (generic) {  // first generic element of this colour seeds the cache
          double* dst = &cacheS[static_cast<std::size_t>(color) * mcap * mcap];
          for (int cl = 0; cl < mloc; ++cl)
            for (int dl = 0; dl < mloc; ++dl)
              dst[cl * mcap + dl] = S[cl * mcap + dl];
          cache_valid[static_cast<std::size_t>(color)] = 1;
        }
      }

      // The cubic block already carries its coefficients; its scatter factor is
      // 1. The iso path keeps el.factor * S untouched.
      const double factor =
          is_cubic ? 1.0 : m.elems[static_cast<std::size_t>(e)].factor;
      for (int cl = 0; cl < mloc; ++cl) {
        const int i = ecds[static_cast<std::size_t>(cb + cl)];
        for (int dl = 0; dl < mloc; ++dl) {
          const double v = factor * S[cl * mcap + dl];
          if (v == 0.0) continue;
          const int j = ecds[static_cast<std::size_t>(cb + dl)];
          int lo = Aouter[j], hi = Aouter[j + 1];
          while (lo < hi) {  // binary search: Ainner[.] sorted, i present
            const int mid = (lo + hi) >> 1;
            if (Ainner[mid] < i) lo = mid + 1; else hi = mid;
          }
          Aval[lo] += v;
        }
      }
    }
  }
  // REAL BOLTS — the bearing springs' own P^T S P. A spring couples only its node's
  // DOFs, and every element holding that node already couples all the coarse DOFs
  // they prolong to, so each (i, j) is in A1's pattern (coeffRef finds it).
  for (const fea_detail::MfSpring& sp : m.springs) {
    double S[9];
    fea_detail::mf_spring_block(sp, S);
    const std::size_t d = 3 * static_cast<std::size_t>(sp.node);
    for (int a = 0; a < 3; ++a) {
      const int ka = active[d + static_cast<std::size_t>(a)];
      if (ka < 0) continue;
      for (int b = 0; b < 3; ++b) {
        const int kb = active[d + static_cast<std::size_t>(b)];
        const double sab = S[3 * a + b];
        if (kb < 0 || sab == 0.0) continue;
        for (const auto& pi : prolong[static_cast<std::size_t>(ka)])
          for (const auto& pj : prolong[static_cast<std::size_t>(kb)])
            A1.coeffRef(pi.first, pj.first) += pi.second * sab * pj.second;
      }
    }
  }
  if (!m.springs.empty()) A1.makeCompressed();
  return A1;
}

// THE ALGEBRAIC HIERARCHY (task: algebraic-level1-coarsening). Level 0 stays
// matrix-free and untouched; level 1 is an AGGREGATION of the fine operator
// instead of a halving of the fine grid, and levels 2.. are aggregations of the
// assembled A1.
//
// WHY THIS SHAPE. PR 283 measured that the geometric level-1 space captures
// 1.5954 % of the exact solution's energy on the maintainer's dilute field
// (99.2959 % on a healthy control), and that EVERY space below level 1 is a
// subspace of it — so the fix has to be level 1 itself. Aggregating from the
// fine operator lifts that to 56.3293 % at a SMALLER coarse dimension and
// converges in 86 PCG iterations where the shipped V-cycle stagnates at 300.
//
// *** A0 IS NEVER ASSEMBLED. *** The aggregation streams the strength graph off
// the production element table (see algebraic_coarsen.cpp) and the level-1
// operator is formed by the SAME element-local Galerkin product the geometric
// path uses — `galerkin_a1_from_prolong`, which reads P0 only as its rows and so
// never cared how they were produced. PR 230 priced fine-level assembly at
// 20-35 GB at 8.44M DOF; nothing here goes near it.
//
// EVERYTHING THAT MAKES THE CYCLE SOUND IS UNCHANGED. Only the coarse SPACES are
// algebraic: the Galerkin products, R = P^T and the bottom factorisation are
// this file's own, so the cycle stays SPD and remains a valid CG preconditioner
// whatever the aggregation produced — and the outer FP64 CG's residual test
// still defines convergence, so a different coarse space can only change the
// ITERATION COUNT, never the answer.
//
// REFUSALS ARE FREE. Any decline — a system too small, a non-scalar smoother,
// the coarsening control rejecting a level, the byte cap, a chain that never
// reaches the direct-solve cap, a bottom that will not factor — returns false
// and the caller builds the geometric hierarchy exactly as it always has.
bool build_mf_hierarchy_algebraic(const MatfreeReduced& m, int nnx, int nny,
                                  int nnz, MfHierarchy& out) {
  if (fea_detail::g_test_refuse_algebraic) return false;  // TEST ONLY
  const fea_detail::MgTuning& tune = g_mg_tuning;
  fea_detail::AlgCoarsenStats st;

  // The POINT-BLOCK smoother needs a nodal structure a general aggregation does
  // not have below level 1, so it is REFUSED here rather than approximated —
  // the same rule build_hierarchy_from_prolongators applies.
  if (tune.smoother == fea_detail::MgSmoother::PointBlockJacobi) {
    st.refused = true;
    st.refuse_reason = "point-block smoother is not available on algebraic levels";
    g_mg_alg_stats = st;
    return false;
  }
  if (m.ng <= 0 || nnx <= 0 || nny <= 0 || nnz <= 0) {
    // Publish the refusal rather than leaving the PREVIOUS build's numbers
    // standing: an observability field that silently goes stale is worse than
    // one that is absent, because it reads as this run's answer.
    st.refused = true;
    st.refuse_reason = "degenerate system or node grid";
    g_mg_alg_stats = st;
    return false;
  }

  // Fine active map: global DOF (node*3+comp) -> kept id, or -1. Same map the
  // geometric path builds, and the only fine-level bookkeeping either needs.
  std::vector<int> active(static_cast<std::size_t>(m.ndof), -1);
  for (int kg = 0; kg < m.ng; ++kg)
    active[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(kg)])] =
        kg;

  std::vector<std::vector<std::pair<int, double>>> prolong;
  int nc = 0;
  std::vector<int> coarse_block;
  std::vector<double> bcoarse;
  if (!fea_detail::alg_level1_prolongator(m, active, nnx, nny, nnz, prolong, nc,
                                          coarse_block, bcoarse, st)) {
    g_mg_alg_stats = st;
    return false;
  }
  const int naggs = st.naggregates;

  // P0 from the aggregation's rows — the same object the geometric path builds,
  // differing only in what its rows say.
  std::vector<Trip> ptrips;
  {
    std::size_t nnzP = 0;
    for (const auto& row : prolong) nnzP += row.size();
    ptrips.reserve(nnzP);
  }
  for (int r = 0; r < m.ng; ++r)
    for (const auto& pr : prolong[static_cast<std::size_t>(r)])
      ptrips.emplace_back(r, pr.first, pr.second);
  SpMat P0(m.ng, nc);
  P0.setFromTriplets(ptrips.begin(), ptrips.end());
  P0.makeCompressed();
  std::vector<Trip>().swap(ptrips);

  const double t_gal = fea_detail::mf_steady_ms();
  // allow_color_cache=false: the colour cache is sound only for the parity-based
  // trilinear stencil (see the cache's note); an aggregation's W is not a
  // function of element colour and a cached block would be wrong.
  SpMat A1 = galerkin_a1_from_prolong(m, active, prolong, nc,
                                      /*allow_color_cache=*/false);
  st.t_coarse_ms += fea_detail::mf_steady_ms() - t_gal;
  std::vector<std::vector<std::pair<int, double>>>().swap(prolong);

  std::vector<fea_detail::MgCoo> Ps = fea_detail::alg_coarse_prolongators(
      static_cast<int>(A1.cols()), A1.outerIndexPtr(), A1.innerIndexPtr(),
      A1.valuePtr(), coarse_block, naggs, bcoarse, st);

  // Algebraic levels carry no node grid, so (nx,ny,nz) and `active` stay unset
  // on them. build_hierarchy_from_prolongators (PR 283) is the consumer: it
  // still forms every coarse operator by its OWN Galerkin product, still uses
  // R = P^T, still factors its own bottom level, and CHECKS rather than trusts
  // every prolongator's shape — so an aggregation cannot make the cycle unsound.
  std::vector<Level> coarse;
  if (!Ps.empty())
    coarse = build_hierarchy_from_prolongators(
        A1, /*cnx=*/0, /*cny=*/0, /*cnz=*/0, std::vector<int>(), Ps,
        fea_detail::kAlgBottomCap);

  if (coarse.empty()) {
    // No chain below level 1. If A1 is small enough to be factored directly,
    // that is still a usable TWO-LEVEL cycle (matrix-free fine + A1 direct) —
    // exactly the fallback the geometric builder takes in the same situation,
    // and on a small grid it is the ordinary outcome rather than a failure.
    // Otherwise there is no algebraic hierarchy and the geometric builder runs.
    if (static_cast<int>(A1.cols()) > tune.coarse_dof_cap) {
      st.refused = true;
      if (st.refuse_reason.empty())
        st.refuse_reason = "solver rejected the algebraic prolongator chain";
      g_mg_alg_stats = st;
      return false;
    }
    Level only;
    only.n = static_cast<int>(A1.cols());
    only.A = A1;
    only.Dinv = inverse_diagonal(A1);
    only.coarsest = true;
    only.chol = std::make_shared<Eigen::SimplicialLDLT<SpMat>>();
    only.chol->compute(only.A);
    if (only.chol->info() != Eigen::Success) {
      st.refused = true;
      st.refuse_reason = "algebraic level-1 operator would not factor";
      g_mg_alg_stats = st;
      return false;
    }
    st.refuse_reason.clear();  // a 2-level cycle is a RESULT, not a refusal
    coarse.push_back(std::move(only));
  }

  st.levels = 1 + static_cast<int>(coarse.size());  // + the matrix-free level 0
  st.bytes += static_cast<std::size_t>(P0.nonZeros()) *
              (sizeof(double) + sizeof(int));
  st.refused = false;
  g_mg_alg_stats = st;

  out.m = &m;
  out.fine_dinv = Eigen::Map<const Vec>(
      m.invdiag.data(), static_cast<Eigen::Index>(m.invdiag.size()));
  out.P0 = std::move(P0);
  out.coarse = std::move(coarse);
  record_hierarchy_dims(m, out.coarse);
  mf_build_point_block_fine(m, active, tune, out);
  return true;
}

// FINE-level point-block smoother data (and the FP32 copies), built only when
// those options are selected — the shipped path skips both blocks entirely.
// Factored out of build_mf_hierarchy alongside the Galerkin product so the
// geometric and algebraic hierarchy shapes share one copy; the body is the
// historical code verbatim, so the shipped path is byte-identical.
//
// The point-block data is built by the same element sweep
// mf_build_reduced runs for the scalar diagonal, but keeping the whole 3x3
// NODAL block instead of just Ke(r,r): a local index r carries component r%3
// of node edof[r]/3, so two local indices sharing a node contribute to that
// node's block at (r%3, c%3). Summed over elements this is exactly the 3x3
// diagonal block of A0 — the fine operator is never assembled to get it.
void mf_build_point_block_fine(const MatfreeReduced& m,
                               const std::vector<int>& active,
                               const fea_detail::MgTuning& tune,
                               MfHierarchy& out) {
  if (tune.smoother == fea_detail::MgSmoother::PointBlockJacobi) {
    constexpr int kDofL = Hex8Stiffness::kDof;
    const std::size_t nnodes_full = static_cast<std::size_t>(m.ndof) / 3;
    std::vector<double> blockfull(nnodes_full * 9, 0.0);
    for (const MfElem& el : m.elems)
      for (int r = 0; r < kDofL; ++r)
        for (int c = 0; c < kDofL; ++c) {
          if (el.edof[r] / 3 != el.edof[c] / 3) continue;
          blockfull[static_cast<std::size_t>(el.edof[r] / 3) * 9 +
                    static_cast<std::size_t>(r % 3) * 3 +
                    static_cast<std::size_t>(c % 3)] += el.factor * m.Ke(r, c);
        }
    for (const MfCubElem& el : m.cub_elems)
      for (int r = 0; r < kDofL; ++r)
        for (int c = 0; c < kDofL; ++c) {
          if (el.edof[r] / 3 != el.edof[c] / 3) continue;
          blockfull[static_cast<std::size_t>(el.edof[r] / 3) * 9 +
                    static_cast<std::size_t>(r % 3) * 3 +
                    static_cast<std::size_t>(c % 3)] +=
              el.a * m.KA(r, c) + el.b * m.KB(r, c) + el.c * m.KC(r, c);
        }
    for (const fea_detail::MfSpring& sp : m.springs) {  // REAL BOLTS: the spring's own block
      double S[9];
      fea_detail::mf_spring_block(sp, S);
      for (int k = 0; k < 9; ++k)
        blockfull[static_cast<std::size_t>(sp.node) * 9 + static_cast<std::size_t>(k)] += S[k];
    }
    // Compress to one entry per node that owns at least one KEPT DOF, using the
    // same active map the prolongation was built from.
    for (std::size_t nd = 0; nd < nnodes_full; ++nd) {
      int d[3];
      bool present[3];
      bool any = false;
      for (int c = 0; c < 3; ++c) {
        d[c] = active[nd * 3 + static_cast<std::size_t>(c)];
        present[c] = d[c] >= 0;
        any = any || present[c];
      }
      if (!any) continue;
      double inv[9];
      invert_node_block(&blockfull[nd * 9], present, inv);
      for (int c = 0; c < 3; ++c) out.fine_pbd.dof.push_back(d[c]);
      for (int k = 0; k < 9; ++k) out.fine_pbd.inv.push_back(inv[k]);
    }
  }

}

// ===========================================================================
// SAFE-SMOOTHER RETRY helpers (see g_mg_safe_retry). None of these runs on the
// shipped path: they are called only after the shipped MG-CG has stalled, or by
// the test/diagnostic probes in fea_detail.
// ===========================================================================

// 1 / rowsum|A| over an assembled level, guarded like inverse_diagonal.
Vec l1_inverse_diagonal(const SpMat& A) {
  Vec s = Vec::Zero(A.rows());
  for (int k = 0; k < A.outerSize(); ++k)
    for (SpMat::InnerIterator it(A, k); it; ++it)
      s[it.row()] += std::fabs(it.value());
  Vec inv(s.size());
  for (int i = 0; i < s.size(); ++i) inv[i] = (s[i] > 0.0) ? 1.0 / s[i] : 0.0;
  return inv;
}

// l1-Jacobi data on every smoothed level of `H`. FINE level, matrix-free: each
// element adds factor_e * sum_c |Ke(r,c)| to its row r's DOF (cubic elements
// their exact |a K_A + b K_B + c K_C| row sums). Summing per-element absolute row
// sums gives D >= the true l1 diagonal, and every element matrix is dominated by
// its own l1 diagonal, so A = sum A_e <= sum D_e = D: lambda_max(D^-1 A) <= 1 is
// guaranteed, not estimated. Coarse levels use the exact assembled row sums.
void build_l1_smoother(MfHierarchy& H) {
  const MatfreeReduced& m = *H.m;
  constexpr int kD = Hex8Stiffness::kDof;
  std::vector<double> full(static_cast<std::size_t>(m.ndof), 0.0);
  double rowabs[kD];
  for (int r = 0; r < kD; ++r) {
    double a = 0.0;
    for (int c = 0; c < kD; ++c) a += std::fabs(m.Ke(r, c));
    rowabs[r] = a;
  }
  for (const MfElem& el : m.elems)
    for (int r = 0; r < kD; ++r)
      full[static_cast<std::size_t>(el.edof[r])] += el.factor * rowabs[r];
  for (const MfCubElem& el : m.cub_elems)
    for (int r = 0; r < kD; ++r) {
      double a = 0.0;
      for (int c = 0; c < kD; ++c)
        a += std::fabs(el.a * m.KA(r, c) + el.b * m.KB(r, c) + el.c * m.KC(r, c));
      full[static_cast<std::size_t>(el.edof[r])] += a;
    }
  // REAL BOLTS: each spring's absolute row sums, so lambda_max(D^-1 A) <= 1 still
  // holds by construction (A = sum A_e + sum S_s <= sum D_e + sum D_s = D).
  for (const fea_detail::MfSpring& sp : m.springs) {
    double S[9];
    fea_detail::mf_spring_block(sp, S);
    for (int a = 0; a < 3; ++a)
      full[3 * static_cast<std::size_t>(sp.node) + static_cast<std::size_t>(a)] +=
          std::fabs(S[3 * a]) + std::fabs(S[3 * a + 1]) + std::fabs(S[3 * a + 2]);
  }
  H.fine_dl1inv.resize(m.ng);
  for (int k = 0; k < m.ng; ++k) {
    const double d =
        full[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])];
    H.fine_dl1inv[k] = (d > 0.0) ? 1.0 / d : 0.0;
  }
  for (Level& L : H.coarse)
    if (!L.coarsest) L.Dl1inv = l1_inverse_diagonal(L.A);
}

// Deterministic power iteration for lambda_max(Dinv A) (Dinv a diagonal, A SPD):
// the D-inner-product Rayleigh quotient x'Ax / x'Dx, which approaches
// lambda_max from BELOW. Fixed, index-hashed start vector; no randomness.
template <class ApplyA>
double power_lambda_dinv_a(int n, const Vec& dinv, ApplyA apply_a, int iters) {
  if (n <= 0) return 0.0;
  Vec x(n), y(n);
  for (int i = 0; i < n; ++i) {
    const double h = std::fmod((i + 1) * 0.6180339887498949, 1.0);
    x[i] = dinv[i] > 0.0 ? 0.5 + h : 0.0;
  }
  double nx = x.norm();
  if (!(nx > 0.0)) return 0.0;
  x /= nx;
  double lam = 0.0;
  for (int it = 0; it < iters; ++it) {
    apply_a(x, y);
    double xdx = 0.0;
    for (int i = 0; i < n; ++i)
      if (dinv[i] > 0.0) xdx += x[i] * x[i] / dinv[i];
    if (!(xdx > 0.0)) break;
    lam = x.dot(y) / xdx;
    x = (dinv.array() * y.array()).matrix();
    nx = x.norm();
    if (!(nx > 0.0) || !std::isfinite(nx)) break;
    x /= nx;
  }
  return lam;
}

// The reduced fine operator applied WITHOUT bumping the matvec counter (and
// without touching m's own scratch), so the S7 lambda probe on the shipped path
// leaves every reported number — the `matvecs` column included — unchanged.
// Same element kernels as apply_kgg_raw.
struct UncountedFineApply {
  const MatfreeReduced& m;
  std::vector<double> xf, yf;
  explicit UncountedFineApply(const MatfreeReduced& mm)
      : m(mm), xf(static_cast<std::size_t>(mm.ndof), 0.0),
        yf(static_cast<std::size_t>(mm.ndof), 0.0) {}
  void operator()(const Vec& x, Vec& y) {
    std::fill(xf.begin(), xf.end(), 0.0);
    for (int k = 0; k < m.ng; ++k)
      xf[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])] = x[k];
    fea_detail::mf_apply_full(m.elems, m.color_offsets, m.Ke, xf, yf);
    if (m.has_cubic)
      fea_detail::mf_apply_cubic_add(m.cub_elems, m.cub_color_offsets, m.KA, m.KB,
                                     m.KC, xf, yf);
    if (!m.springs.empty()) fea_detail::mf_apply_springs(m.springs, xf.data(), yf.data());
    y.resize(m.ng);
    for (int k = 0; k < m.ng; ++k)
      y[k] = yf[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])];
  }
};

// lambda_max(Dinv A) on every SMOOTHED level of H (fine first; the coarsest,
// solved directly, is skipped). l1 == true measures the l1 diagonal (must have
// been built), false the shipped Jacobi diagonal.
std::vector<double> hierarchy_lambdas(const MfHierarchy& H, bool l1, int iters) {
  std::vector<double> out;
  const int n0 = H.m->ng;
  UncountedFineApply fine(*H.m);
  out.push_back(power_lambda_dinv_a(
      n0, l1 ? H.fine_dl1inv : H.fine_dinv,
      [&fine](const Vec& x, Vec& y) { fine(x, y); }, iters));
  for (const Level& L : H.coarse) {
    if (L.coarsest) continue;
    const Vec dinv = l1 ? L.Dl1inv : inverse_diagonal(L.A);
    out.push_back(power_lambda_dinv_a(
        L.n, dinv, [&L](const Vec& x, Vec& y) { y = L.A * x; }, iters));
  }
  return out;
}

// TO stage 5 (B-05): the per-level lambda_max(D^-1 A) bounds the Chebyshev and
// per-level Jacobi smoothers read, computed on THIS solve's hierarchy (so no
// state crosses solves; test K). The fine estimate uses the COUNTED production
// apply, so the run's matvec column carries the cost honestly. Deterministic:
// fixed start vector, fixed iteration count. No-op on the shipped path.
void set_smoother_lambdas(MfHierarchy& H, const MgOpts& o, int iters, double safety) {
  if (!o.lambda_smoother() || H.m == nullptr) return;
  if (iters < 1) iters = 1;
  if (!(safety >= 1.0)) safety = 1.0;
  const int n0 = H.m->ng;
  const double l0 = power_lambda_dinv_a(
      n0, H.fine_dinv,
      [&H, n0](const Vec& x, Vec& y) {
        y.resize(n0);
        H.m->apply_kgg_raw(x.data(), y.data());
      },
      iters);
  H.fine_lambda = (l0 > 0.0 && std::isfinite(l0)) ? safety * l0 : 0.0;
  for (Level& L : H.coarse) {
    if (L.coarsest) continue;
    const double lc = power_lambda_dinv_a(
        L.n, L.Dinv, [&L](const Vec& x, Vec& y) { y = L.A * x; }, iters);
    L.lambda = (lc > 0.0 && std::isfinite(lc)) ? safety * lc : 0.0;
  }
}

// The same per-level bounds for an ASSEMBLED hierarchy (fea_solve_mgcg), so the
// assembled reference smooths exactly as the matrix-free path does (B-05).
void set_level_lambdas(std::vector<Level>& levels, const MgOpts& o, int iters, double safety) {
  if (!o.lambda_smoother()) return;
  if (iters < 1) iters = 1;
  if (!(safety >= 1.0)) safety = 1.0;
  for (Level& L : levels) {
    if (L.coarsest) continue;
    const double l = power_lambda_dinv_a(
        L.n, L.Dinv, [&L](const Vec& x, Vec& y) { y = L.A * x; }, iters);
    L.lambda = (l > 0.0 && std::isfinite(l)) ? safety * l : 0.0;
  }
}

// D4 on the V-cycle B as a stationary iteration: e <- (I - B A) e, normalised
// in the A-norm. Returns rho_A(I - BA) (growth factor of the last step) and the
// Rayleigh quotient of BA at the dominant error, <BAe, e>_A / <e, e>_A. A
// positive-definite B gives Rayleigh in (0, 2) and rho < 1; the shipped omega on
// a hex8 at nu = 0.38 gives a negative Rayleigh and rho >> 1.
void vcycle_quality(const MfHierarchy& H, const MgOpts& o, int iters,
                    double& rho, double& rayleigh) {
  const int n = H.m->ng;
  MfScratch S;
  S.resize(n, static_cast<int>(H.P0.cols()));
  Vec e(n), Ae(n), BAe(n);
  for (int i = 0; i < n; ++i) e[i] = std::fmod((i + 1) * 0.7548776662466927, 1.0) - 0.5;
  auto anorm = [&](const Vec& v) {
    Vec t(n);
    H.m->apply_kgg_raw(v.data(), t.data());
    return std::sqrt(std::max(0.0, v.dot(t)));
  };
  double na = anorm(e);
  e /= na;
  rho = 0.0;
  rayleigh = 0.0;
  for (int it = 0; it < iters; ++it) {
    H.m->apply_kgg_raw(e.data(), Ae.data());
    mf_v_cycle(H, S, Ae, BAe, o);
    rayleigh = Ae.dot(BAe) / e.dot(Ae);  // <BAe,e>_A / <e,e>_A
    e -= BAe;
    na = anorm(e);
    rho = na;  // e had unit A-norm
    if (!(na > 0.0) || !std::isfinite(na)) break;
    e /= na;
  }
}

// --- THE CONNECTION RULE: loose pieces (ruling 2026-10-25) -------------------
// "It shouldn't hang at all." His Fine strengthen run (Carriage Arms, job
// 8bc1e265) sat 40 minutes in the Jacobi-CG fallback: its first fine solve held
// 2,031 unanchored pieces, the old arm G kept 326 of them because they were
// bigger than an ABSOLUTE 27 voxels (a coarse speck is 8x bigger on the fine
// grid) and 406 because they were hinged to each other, and their near-rigid
// modes broke the l1 MG-PCG. The rule is now CONNECTION, not size:
//
//   * A PIECE is a FACE-connected (6-connected) component of the SOLID voxels
//     (solid = E >= kIslandSolidThreshold x Emax). Only a shared face (4 nodes)
//     connects: a piece hanging on an EDGE (2 nodes) or a CORNER (1 node) is a
//     hinge in a hex8 model — it rotates about that edge or node, resisted only
//     by the void — so it carries no load, and hundreds of such near-zero modes
//     are what the l1 MG cannot handle (reviewer's ruling, 2026-10-26 00:08 UTC).
//   * A piece is ANCHORED iff one of its element nodes carries a Dirichlet BC or
//     a non-zero load (so a chain of face-sharing solid voxels reaches an engaged
//     support or a load). Everything else is LOOSE, whatever its size: no size
//     rule, no share cap, no frozen keep, no hinge keep. The export's bridge /
//     item-47 rules are unchanged; edge / corner-only joints in the exported
//     part are REPORTED as fragile for printing (report.json).
//   * EVERY matrix-free solve (the graded isotropic operator) takes the loose
//     voxels OUT OF THE SYSTEM by solving them at the FLOOR modulus — the void
//     modulus every solve already carries, which reaches the anchors through void
//     elements. The shipped MG-CG, the l1 safe retry and the Jacobi-CG fallback
//     all solve that one system. No DOF-set change, no BC change, no cache-key
//     change. The DESIGN is not touched: a loose piece may reconnect; if it does
//     not, its zero sensitivity lets the optimizer drop it.
//   * Frozen (protected) pieces that are loose follow the same solve rule; the
//     census counts them (frozen_loose). At the end they go to the export's
//     bridge / item-47 rules as before.
//   * More than half the solid loose is REPORTED (a broken design), never a
//     refusal to clean.
// An empty loose set leaves the solve exactly as it was (same operator, same
// iterations, same output). Deterministic: ascending seeds, fixed neighbour
// order, no clock in any decision (the census's wall time is reported only).
// THE CONNECTION RULE, support-only form (the reviewer's ruling 2026-11-26,
// maintainer-approved; fea.hpp FeaAnchorBySupportOnly). Inside the scope a piece
// is HELD only when one of its element nodes carries an engaged (not released)
// Dirichlet BC or spring; a load no longer holds it (under self-weight every
// solid node carries one, so the rule above took no floating piece out: demo
// solve 10, 0 of 11). A loose piece with only its registered BODY load leaves
// the solve with that load; a loose piece touching a node with an APPLIED load
// (its load beyond its registered weight) makes the solve throw FeaLoadUnheld
// before any iteration. Off (depth 0) = the rule above, byte-identical.
thread_local int g_anchor_support_only = 0;
thread_local const std::vector<double>* g_body_force = nullptr;  // FeaBodyLoadScope
thread_local Vec3 g_body_dir{0.0, 0.0, 0.0};                      // unit
thread_local long long g_load_unheld_count = 0;  // FeaLoadUnheld throws, only grows
thread_local int g_last_unheld_pieces = 0;
thread_local long long g_last_unheld_voxels = 0;

struct IslandScan {
  std::vector<int> drop;        // LOOSE voxels, solved at the floor, ascending
  double floor_e = 0.0;         // the floor modulus they are solved at
  long long elements = 0;       // elements in the system
  long long solid = 0;          // voxels with E >= threshold * Emax
  int pieces = 0;               // face-connected solid pieces
  int unanchored = 0;           // LOOSE pieces (touch no Dirichlet / loaded node)
  long long unanchored_voxels = 0;
  int largest_unanchored = 0;
  int frozen_loose = 0;         // loose pieces holding a frozen voxel (report only)
  bool keep_mask = false;       // frozen = the registered mask (else the proxy)
  bool majority_loose = false;  // more than half the solid voxels are loose
  double ms = 0.0;              // the census's own wall time (one flood fill)
  bool face_only = true;        // faces (search) or 26-connected (certified)
  bool support_only = false;    // held = reaches a support (support-only rule)
  int loaded_loose = 0;         // loose pieces touching an APPLIED load (support-only)
  long long loaded_loose_voxels = 0;
  // TO stage 5, section 7 (the failure notice): the voxel box of the loaded loose
  // pieces, for "Show me" (lo/hi voxel indices, inclusive; valid when loaded_loose > 0).
  int loaded_lo[3] = {0, 0, 0}, loaded_hi[3] = {-1, -1, -1};
};

// Deterministic FACE-connected (6-connected) census of the solid voxels
// (E >= 1e-3 * Emax) in ascending voxel order. A piece is ANCHORED if any of its voxels has a node
// carrying a Dirichlet BC or a non-zero load; every other piece is LOOSE and all
// its voxels are returned in `drop`. "Frozen" is reported only: a Load / Fixture
// tagged voxel, or a voxel of the run's registered frozen mask
// (FeaIslandKeepMask); with no mask registered the proxy is a full-modulus voxel.
IslandScan scan_islands(const VoxelGrid& grid, const std::vector<double>& ey,
                        const std::vector<DirichletBC>& bcs,
                        const std::vector<NodalLoad>& loads,
                        const std::vector<char>* active_mask,
                        bool face_only = true) {
  const double t0 = fea_detail::mf_steady_ms();
  IslandScan R;
  R.face_only = face_only;
  const std::size_t nv = grid.voxel_count();
  if (ey.size() != nv) return R;
  auto present = [&](std::size_t e) {
    return grid.tags[e] != VoxelTag::Empty &&
           (active_mask == nullptr || (*active_mask)[e] != 0) && ey[e] > 0.0;
  };
  double emax = 0.0, emin = 0.0;
  bool any = false;
  for (std::size_t e = 0; e < nv; ++e) {
    if (!present(e)) continue;
    ++R.elements;
    if (!any || ey[e] > emax) emax = ey[e];
    if (!any || ey[e] < emin) emin = ey[e];
    any = true;
  }
  R.floor_e = emin;
  if (!any || !(emin < kIslandSolidThreshold * emax)) {  // no floor phase
    R.ms = fea_detail::mf_steady_ms() - t0;
    return R;
  }
  const std::vector<char>* keep =
      (g_island_keep_mask != nullptr && g_island_keep_mask->size() == nv)
          ? g_island_keep_mask
          : nullptr;
  R.keep_mask = keep != nullptr;
  auto frozen_voxel = [&](std::size_t e) {
    if (grid.tags[e] == VoxelTag::Load || grid.tags[e] == VoxelTag::Fixture)
      return true;
    return keep != nullptr ? (*keep)[e] != 0 : ey[e] >= emax;
  };
  const double thr = kIslandSolidThreshold * emax;
  std::vector<char> solid(nv, 0);
  for (std::size_t e = 0; e < nv; ++e)
    if (present(e) && ey[e] >= thr) { solid[e] = 1; ++R.solid; }

  const int nnodes = fea_node_count(grid);
  std::vector<char> anchor(static_cast<std::size_t>(nnodes), 0);
  for (const DirichletBC& b : bcs)  // a RELEASED bearing spring holds nothing (REAL BOLTS)
    if (!b.released && b.node >= 0 && b.node < nnodes)
      anchor[static_cast<std::size_t>(b.node)] = 1;
  R.support_only = g_anchor_support_only > 0;
  std::vector<char> loaded;  // support-only: nodes with an APPLIED load (not anchors)
  if (R.support_only) {
    // A node's applied load = its load minus its registered body load (an eighth
    // of each present voxel's force around it); without a registration every
    // load counts as applied. "Non-zero" against 1e-9 of the largest component.
    std::vector<double> net(static_cast<std::size_t>(nnodes) * 3, 0.0);
    for (const NodalLoad& l : loads)
      if (l.node >= 0 && l.node < nnodes && l.component >= 0 && l.component < 3)
        net[static_cast<std::size_t>(l.node) * 3 + static_cast<std::size_t>(l.component)] += l.value;
    double scale = 0.0;
    for (double v : net) scale = std::max(scale, std::fabs(v));
    if (g_body_force != nullptr && g_body_force->size() == nv) {
      const double dir[3] = {g_body_dir.x, g_body_dir.y, g_body_dir.z};
      for (std::size_t e = 0; e < nv; ++e) {
        const double f = (*g_body_force)[e];
        if (f == 0.0 || grid.tags[e] == VoxelTag::Empty) continue;
        const int i = static_cast<int>(e % static_cast<std::size_t>(grid.nx));
        const int j = static_cast<int>((e / static_cast<std::size_t>(grid.nx)) % static_cast<std::size_t>(grid.ny));
        const int k = static_cast<int>(e / (static_cast<std::size_t>(grid.nx) * static_cast<std::size_t>(grid.ny)));
        for (int nd : fea_element_nodes(grid, i, j, k))
          for (int c = 0; c < 3; ++c)
            net[static_cast<std::size_t>(nd) * 3 + static_cast<std::size_t>(c)] -= f / 8.0 * dir[c];
      }
    }
    loaded.assign(static_cast<std::size_t>(nnodes), 0);
    const double eps = 1e-9 * scale;
    for (int nd = 0; nd < nnodes; ++nd)
      for (int c = 0; c < 3; ++c)
        if (std::fabs(net[static_cast<std::size_t>(nd) * 3 + static_cast<std::size_t>(c)]) > eps)
          loaded[static_cast<std::size_t>(nd)] = 1;
  } else {
    for (const NodalLoad& l : loads)
      if (l.value != 0.0 && l.node >= 0 && l.node < nnodes)
        anchor[static_cast<std::size_t>(l.node)] = 1;
  }

  std::vector<int> label(nv, -1);
  std::vector<int> queue;
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  for (std::size_t seed = 0; seed < nv; ++seed) {
    if (!solid[seed] || label[seed] >= 0) continue;
    const int id = R.pieces++;
    queue.clear();
    queue.push_back(static_cast<int>(seed));
    label[seed] = id;
    bool anchored = false, frozen = false, touches_load = false;
    for (std::size_t q = 0; q < queue.size(); ++q) {
      const int e = queue[q];
      const int i = e % nx, j = (e / nx) % ny, k = e / (nx * ny);
      if (!frozen && frozen_voxel(static_cast<std::size_t>(e))) frozen = true;
      if (!anchored) {
        const std::array<int, 8> en = fea_element_nodes(grid, i, j, k);
        for (int nd : en)
          if (anchor[static_cast<std::size_t>(nd)]) { anchored = true; break; }
        if (R.support_only && !touches_load)
          for (int nd : en)
            if (loaded[static_cast<std::size_t>(nd)]) { touches_load = true; break; }
      }
      // The 6 FACE neighbours only (the default, every trajectory / search
      // solve): a face shares 4 nodes and transmits load; an edge (2 nodes) or
      // a corner (1 node) is a hinge — a near-zero mode the void alone resists
      // — so it does not connect. A CERTIFIED solve (face_only false) walks all
      // 26 neighbours: there a hinge to the anchored body keeps its true
      // stiffness, the connectivity load_path_connected accepts the part on.
      for (int dz = -1; dz <= 1; ++dz) {
        const int c = k + dz;
        if (c < 0 || c >= nz) continue;
        for (int dy = -1; dy <= 1; ++dy) {
          const int b = j + dy;
          if (b < 0 || b >= ny) continue;
          for (int dx = -1; dx <= 1; ++dx) {
            const int a = i + dx;
            if (a < 0 || a >= nx) continue;
            const int manhattan = (dx != 0) + (dy != 0) + (dz != 0);
            if (manhattan == 0 || (face_only && manhattan != 1)) continue;
            const std::size_t f = grid.index(a, b, c);
            if (solid[f] && label[f] < 0) {
              label[f] = id;
              queue.push_back(static_cast<int>(f));
            }
          }
        }
      }
    }
    if (anchored) continue;
    ++R.unanchored;
    const int sz = static_cast<int>(queue.size());
    R.unanchored_voxels += sz;
    R.largest_unanchored = std::max(R.largest_unanchored, sz);
    if (frozen) ++R.frozen_loose;
    if (touches_load) {
      ++R.loaded_loose;
      R.loaded_loose_voxels += sz;
      for (int e : queue) {  // TO stage 5, section 7: the piece's box
        const int ci[3] = {e % nx, (e / nx) % ny, e / (nx * ny)};
        for (int d = 0; d < 3; ++d) {
          if (R.loaded_hi[d] < R.loaded_lo[d]) { R.loaded_lo[d] = ci[d]; R.loaded_hi[d] = ci[d]; }
          R.loaded_lo[d] = std::min(R.loaded_lo[d], ci[d]);
          R.loaded_hi[d] = std::max(R.loaded_hi[d], ci[d]);
        }
      }
    }
    for (int e : queue) R.drop.push_back(e);
  }
  std::sort(R.drop.begin(), R.drop.end());
  R.majority_loose = 2 * R.unanchored_voxels > R.solid;
  R.ms = fea_detail::mf_steady_ms() - t0;
  return R;
}

// The bounded [loose] stderr report. Per run: the first kLooseLogFirst solves
// that took loose pieces out print a full line (counts, voxels, the census's
// wall time); after that one summary per kLooseLogEvery such solves; the
// "more than half the solid is loose" warning prints once per run. A solve with
// no loose piece prints nothing, so a run that never had one is byte-identical
// on stderr too. Stderr only: no number depends on any of this.
constexpr int kLooseLogFirst = 5;
constexpr int kLooseLogEvery = 50;
struct LooseLogWindow {
  long long first_seq = 0, last_seq = 0;
  int solves = 0, max_pieces = 0;
  long long max_voxels = 0;
  double ms = 0.0, ms_max = 0.0;
};
thread_local LooseLogWindow g_loose_log_win;
thread_local fea_detail::MgLooseStats g_loose_stats;
thread_local bool g_loose_majority_warned = false;
thread_local bool g_loose_rule = true;  // TEST ONLY switch (fea_detail)
thread_local int g_loose_rule_off = 0;  // FeaLoosePieceRuleOff depth
void loose_log_flush_window() {
  LooseLogWindow& w = g_loose_log_win;
  if (w.solves == 0) return;
  std::fprintf(stderr,
               "[loose] solves %lld-%lld: %d took loose pieces out (up to %d pieces "
               "/ %lld voxels), flood fill %.0f ms in all, %.1f ms at most ; "
               "per-solve lines: the first %d of a run, then one summary per %d\n",
               w.first_seq, w.last_seq, w.solves, w.max_pieces, w.max_voxels, w.ms,
               w.ms_max, kLooseLogFirst, kLooseLogEvery);
  w = LooseLogWindow();
}
struct LooseLogTail {
  ~LooseLogTail() { loose_log_flush_window(); }
};
thread_local LooseLogTail g_loose_log_tail;
void loose_record(const IslandScan& s) {
  fea_detail::MgLooseStats& st = g_loose_stats;
  const long long seq = ++st.scanned;
  st.ms_total += s.ms;
  st.ms_max = std::max(st.ms_max, s.ms);
  st.last_pieces = s.pieces;
  st.last_loose = s.unanchored;
  st.last_loose_voxels = s.unanchored_voxels;
  st.last_frozen_loose = s.frozen_loose;
  st.last_body_removed = 0.0;  // set by the solve when it removes loose weight
  st.last_loaded_loose = s.loaded_loose;
  st.last_loaded_loose_voxels = s.loaded_loose_voxels;
  st.loaded_loose_solves += s.loaded_loose > 0 ? 1 : 0;
  st.last_ms = s.ms;
  if (s.drop.empty()) return;
  ++st.with_loose;
  st.max_loose = std::max(st.max_loose, s.unanchored);
  st.max_loose_voxels = std::max(st.max_loose_voxels, s.unanchored_voxels);
  if (s.majority_loose && !g_loose_majority_warned) {
    g_loose_majority_warned = true;
    ++st.majority_warnings;
    std::fprintf(stderr,
                 "[loose] WARNING: more than half the solid is loose on solve %lld "
                 "(%lld of %lld solid voxels in %d piece(s) touch no support or "
                 "load): the design is broken there; the loose material is solved "
                 "at the floor modulus (reported once per run)\n",
                 seq, s.unanchored_voxels, s.solid, s.unanchored);
  }
  if (st.with_loose <= kLooseLogFirst) {
    std::fprintf(stderr,
                 "[loose] solve %lld: %d loose piece(s) of %d (%lld voxels, largest "
                 "%d; %d frozen) solved at the floor modulus %.3g, of %lld elements ; "
                 "%s ; flood fill %.1f ms%s\n",
                 seq, s.unanchored, s.pieces, s.unanchored_voxels,
                 s.largest_unanchored, s.frozen_loose, s.floor_e, s.elements,
                 s.face_only ? "face rule" : "certified: 26-connected", s.ms,
                 st.with_loose == kLooseLogFirst
                     ? " ; further [loose] solves are summarised" : "");
    return;
  }
  static_cast<void>(&g_loose_log_tail);  // arm the thread-exit flush
  LooseLogWindow& w = g_loose_log_win;
  if (w.solves == 0) w.first_seq = seq;
  w.last_seq = seq;
  ++w.solves;
  w.max_pieces = std::max(w.max_pieces, s.unanchored);
  w.max_voxels = std::max(w.max_voxels, s.unanchored_voxels);
  w.ms += s.ms;
  w.ms_max = std::max(w.ms_max, s.ms);
  if (w.solves >= kLooseLogEvery) loose_log_flush_window();
}

// STAGE 7 STEP 10b (fea.hpp MgMapKeeper): WHAT SUMMING LEVEL 1 AGAIN NEEDS, from a freshly built halved map's P0
// and the operator it was built on (mg_keep_put). The blocks are the build's own (galerkin_a1_from_prolong: the same
// W, Ke W and W^T Ke W sums; a cube's coarse DOFs met in another order only permute its block, and every generic cube
// of a colour has the same block, which is what the build's colour cache rests on). False: not kept (no colours).
bool mg_a1_parts(const MatfreeReduced& m, const SpMat& P0, A1Parts& out) {
  constexpr int kDof = Hex8Stiffness::kDof;  // 24
  constexpr int kNc = fea_detail::kNumColors;
  if (m.has_cubic || static_cast<int>(m.color_offsets.size()) != kNc + 1) return false;
  const SpMat P0t = SpMat(P0.transpose());  // column k: the coarse weights of kept fine DOF k (rows sorted)
  const int nc = static_cast<int>(P0.cols());
  std::vector<int> active(static_cast<std::size_t>(m.ndof), -1);
  for (int kg = 0; kg < m.ng; ++kg)
    active[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(kg)])] = kg;
  const int nel = static_cast<int>(m.elems.size());
  A1Parts P;
  P.e_off.assign(static_cast<std::size_t>(nel) + 1, 0);
  P.e_cds.reserve(static_cast<std::size_t>(nel) * kDof);
  P.s_at.assign(static_cast<std::size_t>(nel), 0);
  P.s_color.assign(static_cast<std::size_t>(kNc) * kDof * kDof, 0.0);
  std::vector<char> color_done(kNc, 0);
  const int* Po = P0t.outerIndexPtr();
  const int* Pi = P0t.innerIndexPtr();
  const double* Pv = P0t.valuePtr();
  std::vector<int> cds;
  std::vector<double> W, KW, S;
  int kg[kDof];
  int color = 0;
  for (int e = 0; e < nel; ++e) {
    while (color + 1 < kNc && e >= m.color_offsets[static_cast<std::size_t>(color) + 1]) ++color;
    const MfElem& el = m.elems[static_cast<std::size_t>(e)];
    cds.clear();
    bool all_kept = true;
    for (int r = 0; r < kDof; ++r) {
      kg[r] = active[static_cast<std::size_t>(el.edof[r])];
      if (kg[r] < 0) { all_kept = false; continue; }
      for (int q = Po[kg[r]]; q < Po[kg[r] + 1]; ++q)
        if (std::find(cds.begin(), cds.end(), Pi[q]) == cds.end()) cds.push_back(Pi[q]);
    }
    std::sort(cds.begin(), cds.end());
    const int mloc = static_cast<int>(cds.size());
    for (int c : cds) P.e_cds.push_back(c);
    P.e_off[static_cast<std::size_t>(e) + 1] = static_cast<int>(P.e_cds.size());
    const bool generic = all_kept && mloc == kDof;
    if (generic) P.s_at[static_cast<std::size_t>(e)] = -1 - static_cast<long long>(color) * kDof * kDof;
    else if (mloc > 0) P.s_at[static_cast<std::size_t>(e)] = kA1Own;  // B4: worked out when read (a1_own_block)
    if (mloc == 0 || !generic || color_done[static_cast<std::size_t>(color)]) continue;
    W.assign(static_cast<std::size_t>(kDof) * mloc, 0.0);
    KW.assign(static_cast<std::size_t>(kDof) * mloc, 0.0);
    S.assign(static_cast<std::size_t>(mloc) * mloc, 0.0);
    for (int r = 0; r < kDof; ++r) {
      if (kg[r] < 0) continue;
      for (int q = Po[kg[r]]; q < Po[kg[r] + 1]; ++q) {
        const int idx = static_cast<int>(std::lower_bound(cds.begin(), cds.end(), Pi[q]) - cds.begin());
        W[static_cast<std::size_t>(r) * mloc + idx] += Pv[q];
      }
    }
    for (int r = 0; r < kDof; ++r)
      for (int cl = 0; cl < mloc; ++cl) {
        double sum = 0.0;
        for (int c = 0; c < kDof; ++c) sum += m.Ke(r, c) * W[static_cast<std::size_t>(c) * mloc + cl];
        KW[static_cast<std::size_t>(r) * mloc + cl] = sum;
      }
    for (int cl = 0; cl < mloc; ++cl)
      for (int dl = 0; dl < mloc; ++dl) {
        double sum = 0.0;
        for (int r = 0; r < kDof; ++r)
          sum += W[static_cast<std::size_t>(r) * mloc + cl] * KW[static_cast<std::size_t>(r) * mloc + dl];
        S[static_cast<std::size_t>(cl) * mloc + dl] = sum;
      }
    std::copy(S.begin(), S.end(), P.s_color.begin() + static_cast<std::ptrdiff_t>(color) * kDof * kDof);
    color_done[static_cast<std::size_t>(color)] = 1;
  }
  P.c_off.assign(static_cast<std::size_t>(nc) + 1, 0);
  for (int c : P.e_cds) ++P.c_off[static_cast<std::size_t>(c) + 1];
  for (int j = 0; j < nc; ++j) P.c_off[static_cast<std::size_t>(j) + 1] += P.c_off[static_cast<std::size_t>(j)];
  P.c_el.assign(P.e_cds.size(), 0);
  std::vector<int> cur(P.c_off.begin(), P.c_off.end() - 1);
  for (int e = 0; e < nel; ++e)
    for (int k = P.e_off[static_cast<std::size_t>(e)]; k < P.e_off[static_cast<std::size_t>(e) + 1]; ++k)
      P.c_el[static_cast<std::size_t>(cur[static_cast<std::size_t>(P.e_cds[static_cast<std::size_t>(k)])]++)] = e;
  out = std::move(P);
  return true;
}

// STAGE 7 STEP 10b (fea.hpp MgMapKeeper): LEVEL 1's STIFFNESS MADE AGAIN FOR THIS SOLVE'S ELEMENT FACTORS, EXACTLY
// AS A BUILD MAKES IT. The build sums each entry of A1 from zero over the elements in their order
// (galerkin_a1_from_prolong, its numeric pass: factor_e x S_e, a zero term skipped). Only the columns a changed
// cube touches can change (a few % of the cubes change a round), so only they are summed again: from zero, over
// their elements in element order, the same terms. Every entry is then the build's, byte for byte, and so is every
// level below (mf_refresh_levels makes them as the build does): the solve is the one a fresh map gives. Returns the
// elements whose factor changed, or -1 (the caller builds afresh) if an entry is not in A1's pattern.
int mf_a1_update(const MatfreeReduced& m, const A1Parts& P, const SpMat& P0, std::vector<double>& factors,
                 SpMat& A1, long long* columns) {
  constexpr int kDof = Hex8Stiffness::kDof;
  const int nel = static_cast<int>(m.elems.size());
  if (static_cast<int>(factors.size()) != nel || static_cast<int>(P.s_at.size()) != nel) return -1;
  const int nc = static_cast<int>(A1.cols());
  if (static_cast<int>(P.c_off.size()) != nc + 1) return -1;
  std::vector<char> col(static_cast<std::size_t>(nc), 0);
  int changed = 0;
  for (int e = 0; e < nel; ++e) {
    if (m.elems[static_cast<std::size_t>(e)].factor == factors[static_cast<std::size_t>(e)]) continue;
    ++changed;
    for (int k = P.e_off[static_cast<std::size_t>(e)]; k < P.e_off[static_cast<std::size_t>(e) + 1]; ++k)
      col[static_cast<std::size_t>(P.e_cds[static_cast<std::size_t>(k)])] = 1;
  }
  if (changed == 0) return 0;
  for (int j = 0; j < nc; ++j) *columns += col[static_cast<std::size_t>(j)];
  const int* Ao = A1.outerIndexPtr();
  const int* Ai = A1.innerIndexPtr();
  double* Av = A1.valuePtr();
  std::vector<int> rowpos(static_cast<std::size_t>(nc), -1);
  // B4: the own blocks of the elements these columns read, each worked out once for this update (a1_own_block).
  std::vector<int> active;
  std::vector<long long> own_at;
  std::vector<double> own, W, KW, Sb;
  for (int j = 0; j < nc; ++j) {
    if (!col[static_cast<std::size_t>(j)]) continue;
    for (int k = Ao[j]; k < Ao[j + 1]; ++k) {
      rowpos[static_cast<std::size_t>(Ai[k])] = k;
      Av[k] = 0.0;
    }
    for (int q = P.c_off[static_cast<std::size_t>(j)]; q < P.c_off[static_cast<std::size_t>(j) + 1]; ++q) {
      const int e = P.c_el[static_cast<std::size_t>(q)];
      const double f = m.elems[static_cast<std::size_t>(e)].factor;
      const int b = P.e_off[static_cast<std::size_t>(e)];
      const int mloc = P.e_off[static_cast<std::size_t>(e) + 1] - b;
      const int* cds = &P.e_cds[static_cast<std::size_t>(b)];
      const long long sa = P.s_at[static_cast<std::size_t>(e)];
      if (sa >= 0 && (own_at.empty() || own_at[static_cast<std::size_t>(e)] < 0)) {
        if (active.empty()) {
          active.assign(static_cast<std::size_t>(m.ndof), -1);
          for (int kg = 0; kg < m.ng; ++kg)
            active[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(kg)])] = kg;
          own_at.assign(static_cast<std::size_t>(nel), -1);
        }
        a1_own_block(m, P0, active, m.elems[static_cast<std::size_t>(e)], cds, mloc, W, KW, Sb);
        own_at[static_cast<std::size_t>(e)] = static_cast<long long>(own.size());
        own.insert(own.end(), Sb.begin(), Sb.end());
      }
      const double* S = sa < 0 ? &P.s_color[static_cast<std::size_t>(-1 - sa)]
                               : &own[static_cast<std::size_t>(own_at[static_cast<std::size_t>(e)])];
      const int dl = static_cast<int>(std::lower_bound(cds, cds + mloc, j) - cds);
      for (int cl = 0; cl < mloc; ++cl) {
        const double v = f * S[static_cast<std::size_t>(cl) * mloc + dl];
        if (v == 0.0) continue;
        const int at = rowpos[static_cast<std::size_t>(cds[cl])];
        if (at < 0) return -1;
        Av[at] += v;
      }
    }
    for (int k = Ao[j]; k < Ao[j + 1]; ++k) rowpos[static_cast<std::size_t>(Ai[k])] = -1;
  }
  (void)kDof;
  for (int e = 0; e < nel; ++e) factors[static_cast<std::size_t>(e)] = m.elems[static_cast<std::size_t>(e)].factor;
  return changed;
}

// STAGE 7 STEP 10b: the levels below level 1 made again from level 1's stiffness (made again) on the map's own
// prolongators, exactly as the build makes them (the same frugal P^T A P, level by level), every level's
// diagonal, and the bottom factored again; the smoother bounds are left to the caller (set per solve, as for a
// built map). False (the caller builds afresh) if the bottom will not factor.
bool mf_refresh_levels(MfHierarchy& H) {
  for (std::size_t l = 0; l < H.coarse.size(); ++l) {
    Level& L = H.coarse[l];
    if (l > 0) {
      SpMat A = galerkin_pt_a_p_frugal(H.coarse[l - 1].A, H.coarse[l - 1].P);
      A.makeCompressed();
      if (A.rows() != L.n || A.cols() != L.n) return false;
      L.A = std::move(A);
    }
    L.Dinv = inverse_diagonal(L.A);
    L.lambda = 0.0;
    if (L.coarsest) {
      L.chol = std::make_shared<Eigen::SimplicialLDLT<SpMat>>();
      L.chol->compute(L.A);
      if (L.chol->info() != Eigen::Success) return false;
    }
  }
  H.fine_lambda = 0.0;
  return true;
}

// STAGE 7 STEP 10b (fea.hpp MgMapKeeper). TAKE: the kept halved map, for this solve, when the scope allows it (a
// scope that asked for a fresh map has its first solve build one) and the map was built on this grid, this
// kept-DOF set and this element list; its level-1 stiffness is then made again for this solve's element factors
// (mf_a1_update), the levels below made again (mf_refresh_levels), and its fine level re-pointed to `m` (the
// diagonal; the smoother bounds are set by the caller as for a built map). Any other case drops the kept map
// first, so a fresh build never sits beside it.
bool mg_keep_take(MgMapKeepScope& s, const MatfreeReduced& m, int nnx, int nny, int nnz, MfHierarchy& H) {
  MgMapKeeper::Impl& k = MgMapKeepAccess::keeper(s);
  if (!k.have) return false;
  if (!MgMapKeepAccess::reuse(s) && MgMapKeepAccess::built(s) == 0) {
    k.drop();
    return false;
  }
  bool usable = k.nnx == nnx && k.nny == nny && k.nnz == nnz && !m.has_cubic &&
                k.kept_global == m.kept_global && k.elem_dof0.size() == m.elems.size();
  for (std::size_t e = 0; usable && e < m.elems.size(); ++e) usable = k.elem_dof0[e] == m.elems[e].edof[0];
  if (!usable) {
    k.drop();
    ++k.counts.unusable;
    return false;
  }
  H = std::move(k.H);
  k.have = false;  // the map is this solve's now; its put (or a drop) settles the keeper
  long long cols = 0;
  const int changed = H.coarse.empty() ? -1 : mf_a1_update(m, k.parts, H.P0, k.factors, H.coarse[0].A, &cols);
  if (changed < 0 || (changed > 0 && !mf_refresh_levels(H))) {
    H = MfHierarchy{};
    k.drop();
    ++k.counts.unusable;
    return false;
  }
  if (changed > 0) {
    ++k.counts.updated;
    k.counts.elements_updated += changed;
    k.counts.columns_updated += cols;
  }
  k.counts.columns = static_cast<int>(H.coarse[0].A.cols());
  H.m = &m;
  H.fine_dinv = Eigen::Map<const Vec>(m.invdiag.data(), static_cast<Eigen::Index>(m.invdiag.size()));
  record_hierarchy_dims(m, H.coarse);
  ++k.counts.kept;
  return true;
}

// PUT: the halved map this solve ran on (kept, or built by it; also when the solve went on to switch to the
// part-following map, which is never kept) stays in the keeper when the shipped MG-CG carried the solve and the
// map is the plain shipped one (scalar smoothers); otherwise the keeper is left empty and the next solve builds.
void mg_keep_put(MgMapKeepScope& s, MfHierarchy&& H, const MatfreeReduced& m, int nnx, int nny, int nnz,
                 bool ok, bool was_kept) {
  MgMapKeeper::Impl& k = MgMapKeepAccess::keeper(s);
  A1Parts parts;
  std::vector<double> factors;
  if (was_kept) {
    parts = std::move(k.parts);
    factors.swap(k.factors);
  }
  k.drop();
  bool plain = ok && H.m == &m && !m.has_cubic && m.springs.empty() && H.fine_pbd.empty() &&
               H.fine_dl1inv.size() == 0 && !H.coarse.empty() && H.P0.rows() == m.ng && H.P0.cols() > 0 &&
               H.coarse[0].A.cols() == H.P0.cols();
  for (const Level& L : H.coarse)
    if (L.Dl1inv.size() != 0 || !L.pbd.empty()) plain = false;
  if (!plain) return;
  if (!was_kept) {
    const double t0 = fea_detail::mf_steady_ms();
    const bool made = mg_a1_parts(m, H.P0, parts);
    k.counts.ms_built += fea_detail::mf_steady_ms() - t0;
    if (!made) return;
    factors.resize(m.elems.size());
    for (std::size_t e = 0; e < m.elems.size(); ++e) factors[e] = m.elems[e].factor;
  }
  k.elem_dof0.resize(m.elems.size());
  for (std::size_t e = 0; e < m.elems.size(); ++e) k.elem_dof0[e] = m.elems[e].edof[0];
  k.H = std::move(H);
  k.parts = std::move(parts);
  k.factors.swap(factors);
  k.have = true;
  k.nnx = nnx;
  k.nny = nny;
  k.nnz = nnz;
  k.kept_global = m.kept_global;
  if (!was_kept) {
    ++k.counts.built;
    ++MgMapKeepAccess::built(s);
  }
}

// Matrix-free MG-CG solve, falling back to the exact matrix-free Jacobi-CG when
// a hierarchy is not applicable or MG does not converge. Mirrors
// solve_reduced_mgcg's fallback discipline and scatter, but the FINE level is
// never assembled. `elem_youngs` selects the graded path when non-null.
FeaSolution solve_mgcg_matfree(const VoxelGrid& grid, double youngs_modulus,
                               double poisson,
                               const std::vector<DirichletBC>& bcs,
                               const std::vector<NodalLoad>& loads,
                               double tolerance, int max_iterations, CgInfo* info,
                               const std::vector<double>* elem_youngs,
                               const std::vector<char>* active_mask,
                               const MfLatticeArrays* lattice = nullptr,
                               const FeaSolution* initial_guess = nullptr) {
  // Build the reduced, void-gated matrix-free system (throws + sets *info on a
  // void-gate rejection, exactly like solve_reduced_mgcg's gate). `active_mask`
  // (active-domain phase 1) restricts WHICH solid voxels contribute an element;
  // everything below — the void gate, the kept-DOF numbering, the Jacobi
  // diagonal, this hierarchy build and every V-cycle — then operates on the
  // surviving system unchanged and exactly. Null = the pre-feature path.
  // `lattice` (multiscale production wiring) selects the composite
  // isotropic-or-cubic operator; every stage below is operator-agnostic and
  // needs no per-stage lattice handling.
  // Per-solve phase timing (task 2026-08-02-iteration-phase-timing): the reduced
  // build, the HIERARCHY build (the expensive part the 127 latch exists to skip),
  // the V-cycle loop and the Jacobi fallback are timed separately, because a
  // solve's `iterations` count describes only the last of those.
  // CARVE MEMORY (B2, fea.hpp MgMapAsideScope): a solve outside every keeper's scope (a probe, a frame's estimate)
  // sets the idle kept map aside before it builds anything; no scope set: nothing happens.
  if (g_mg_keep == nullptr) mg_set_aside();
  const double t_entry = fea_detail::mf_steady_ms();
  const long long mv_entry = fea_matvec_count();
  {  // observation only: did THIS solve run with the island drop permitted?
    const bool permitted = g_island_drop_permit > 0 && g_island_drop_forbid == 0;
    g_mg_permit_stats.last_permitted = permitted;
    if (permitted) ++g_mg_permit_stats.permitted;
    else ++g_mg_permit_stats.not_permitted;
  }
  // THE CONNECTION RULE (see scan_islands): find this solve's LOOSE pieces —
  // one flood fill — and solve them at the floor modulus, so no path below
  // (shipped MG-CG, l1 safe retry, Jacobi-CG fallback, GenEO) ever sees an
  // unsupported piece. The plain graded isotropic operator only: a lattice /
  // cubic solve and a uniform-modulus solve keep their system untouched. An
  // empty loose set passes `elem_youngs` itself on, so the solve is exactly
  // what it was.
  IslandScan loose;
  std::vector<double> ey_loose;
  const std::vector<double>* ey_solve = elem_youngs;
  std::vector<NodalLoad> loads_body;               // support-only: minus loose weight
  const std::vector<NodalLoad>* loads_solve = &loads;
  if (g_loose_rule && g_loose_rule_off == 0 && elem_youngs != nullptr &&
      lattice == nullptr) {
    // A CERTIFIED solve (a FeaIslandDropForbid is held: certification, final
    // compliance, analysis) classifies by 26-connectivity; every other solve by
    // faces (fea.hpp, review 2026-10-26 R4).
    const bool certified = g_island_drop_forbid > 0;
    loose = scan_islands(grid, *elem_youngs, bcs, loads, active_mask,
                         /*face_only=*/!certified);
    if (!loose.drop.empty()) {
      ey_loose = *elem_youngs;
      for (int e : loose.drop) ey_loose[static_cast<std::size_t>(e)] = loose.floor_e;
      ey_solve = &ey_loose;
    }
    loose_record(loose);
    // SUPPORT-ONLY RULE (fea.hpp FeaAnchorBySupportOnly): an applied load on a
    // piece that reaches no support is never dropped and never solved on void:
    // the solve refuses at once, before any iteration.
    if (loose.support_only && loose.loaded_loose > 0) {
      g_mg_last_dropped.clear();
      g_mg_last_dropped_floor = 0.0;
      char msg[256];
      std::snprintf(msg, sizeof msg,
                    "the load has no path to a mount: %d piece(s) carrying an applied load "
                    "(%lld voxels) reach no support",
                    loose.loaded_loose, loose.loaded_loose_voxels);
      std::fprintf(stderr, "[loose] REFUSED: %s\n", msg);
      ++g_load_unheld_count;
      g_last_unheld_pieces = loose.loaded_loose;
      g_last_unheld_voxels = loose.loaded_loose_voxels;
      FeaLoadUnheld unheld(msg, loose.loaded_loose, loose.loaded_loose_voxels);
      {  // TO stage 5, section 7: "Show me" the loaded loose piece(s)
        const double o[3] = {grid.origin.x, grid.origin.y, grid.origin.z};
        for (int d = 0; d < 3; ++d) {
          unheld.place.lo[d] = o[d] + loose.loaded_lo[d] * grid.spacing;
          unheld.place.hi[d] = o[d] + (loose.loaded_hi[d] + 1) * grid.spacing;
        }
        unheld.place.has_box = loose.loaded_hi[0] >= loose.loaded_lo[0];
        fea_detail::g_failure_place = unheld.place;
      }
      throw unheld;
    }
    // ...and a loose piece's own registered weight leaves the solve with it.
    if (loose.support_only && !loose.drop.empty() && g_body_force != nullptr &&
        g_body_force->size() == grid.voxel_count()) {
      const double dir[3] = {g_body_dir.x, g_body_dir.y, g_body_dir.z};
      double removed = 0.0;
      loads_body = loads;
      for (int e : loose.drop) {
        const double f = (*g_body_force)[static_cast<std::size_t>(e)];
        if (f == 0.0) continue;
        removed += f;
        const int i = e % grid.nx, j = (e / grid.nx) % grid.ny, k = e / (grid.nx * grid.ny);
        for (int nd : fea_element_nodes(grid, i, j, k))
          for (int c = 0; c < 3; ++c)
            if (dir[c] != 0.0) loads_body.push_back({nd, c, -f / 8.0 * dir[c]});
      }
      g_loose_stats.last_body_removed = removed;
      if (removed != 0.0) loads_solve = &loads_body;
    }
  }
  MatfreeReduced m = fea_detail::mf_build_reduced(
      grid, youngs_modulus, poisson, bcs, *loads_solve, ey_solve,
      lattice != nullptr ? "fea_solve_cg_lattice_matfree"
                         : "fea_solve_mgcg_matfree",
      info, active_mask, lattice);
  const double t_built = fea_detail::mf_steady_ms();
  // The loose voxels THIS solve held at the floor modulus (whichever path then
  // carried it: they all solve this one system), for the caller's energy /
  // sensitivity / stress accounting. Empty when there were none.
  g_mg_last_dropped = loose.drop;
  g_mg_last_dropped_floor = loose.drop.empty() ? 0.0 : loose.floor_e;

  CgInfo diag;
  diag.converged = true;  // no free DOFs -> trivially converged
  diag.t_build_ms = t_built - t_entry;

  std::vector<double> u = m.up;
  if (m.ng > 0) {
    const int nnx = grid.nx + 1, nny = grid.ny + 1, nnz = grid.nz + 1;
    // The iteration cap: the caller's, else min(max(1000, 2 ng),
    // kFallbackIterCap) — the safety net's backstop count (review 2026-10-26).
    // Reaching it is a SolverNonConvergence (a rejected rung), never a stop.
    const int cap = max_iterations > 0
                        ? max_iterations
                        : std::min(std::max(1000, 2 * m.ng), fea_detail::kFallbackIterCap);

    // Per-run stagnation latch (handoff 127): once MG has stagnated on
    // kMgLatchThreshold consecutive solves this run, stop even BUILDING the
    // hierarchy (the build is the expensive part) — go straight to Jacobi. The
    // latch is reset per run by the driver; a converging solve clears it below.
    MfHierarchy H;
    // MEASUREMENT-ONLY re-arm (see g_mg_rearm_period). Unreachable when the
    // period is 0, which is the production default, so the shipped path below
    // reads exactly as it did: try_mg = !mgs().latched.
    bool rearmed_this_solve = false;
    const SolverSettings* so = fea_detail::mf_settings_override();  // E-01
    const int rearm_period = so != nullptr ? so->mg_rearm_period : g_mg_rearm_period;
    const bool safe_retry = so != nullptr ? so->mg_safe_retry : g_mg_safe_retry;
    if (mgs().latched && rearm_period > 0 &&
        ++mgs().latched_solves >= rearm_period) {
      mgs().latched = false;
      mgs().latched_solves = 0;
      // One stagnation re-latches; see the comment at the declaration.
      mgs().consecutive_stagnations = kMgLatchThreshold - 1;
      rearmed_this_solve = true;
      ++g_mg_rearm_attempts;
    }
    // SAFE RETRY gate (see g_mg_safe_retry). `safe_ok` = the retry may run on
    // this solve; `safe_direct` = the shipped attempt is already latched off for
    // the run, so build the hierarchy for the safe path alone. With the retry
    // disabled or latched, both are false and the line below reads exactly as
    // the shipped `try_mg = !mgs().latched`.
    const bool safe_ok = safe_retry && !mgs().safe_latched;
    const bool safe_direct = mgs().latched && safe_ok;
    const bool try_mg = !mgs().latched || safe_direct;
    const double t_h0 = fea_detail::mf_steady_ms();
    // STAGE 7 STEP 10b (fea.hpp MgMapKeeper): inside a keeper's scope, and only while the shipped path is not
    // latched off, the map kept from an earlier solve is taken instead of building one (mg_keep_take says when).
    // No scope (every solve but the carve route's state solves): `keep` is null, and the line reads as before.
    // Only the shipped halved map is kept: not with the opt-in algebraic level 1, a coarse-space hook (tests)
    // or cubic lattice terms.
    MgMapKeepScope* const keep =
        (g_mg_keep != nullptr && !(so != nullptr ? so->mg_algebraic_level1 : g_mg_alg_level1) &&
         !g_mg_coarse_hook && !m.has_cubic)
            ? g_mg_keep
            : nullptr;
    bool map_kept = false;
    MfHierarchy Hhalved;  // a keeper's solve that switches: its halved map, held for the put
    if (keep != nullptr && !mgs().latched)
      map_kept = mg_keep_take(*keep, m, nnx, nny, nnz, H);
    const bool have_h = map_kept || (try_mg && build_mf_hierarchy(m, nnx, nny, nnz, H));
    diag.mg_map_kept = map_kept;
    if (keep != nullptr && have_h)  // stage 7 step 10b: the keeper's record of where the map's time went
      (map_kept ? MgMapKeepAccess::keeper(*keep).counts.ms_kept : MgMapKeepAccess::keeper(*keep).counts.ms_built) +=
          fea_detail::mf_steady_ms() - t_h0;
    // 0 when the latch short-circuited the build — which is exactly the reading
    // a latched rung needs: the hierarchy cost is NOT where its wall time went.
    diag.t_mg_build_ms = try_mg ? fea_detail::mf_steady_ms() - t_h0 : 0.0;
    // Fallback-mode diagnostics (handoff 128): whether a hierarchy built this
    // solve, and how many MG-CG cycles it attempted. hier_built==false when the
    // grid is not coarsenable (build-rejection) OR the 127 latch skipped the build.
    diag.hier_built = have_h;
    // Stage 5: this solve's per-level lambda bounds for the Chebyshev / per-level
    // Jacobi smoother (no-op on the shipped path), before the first cycle.
    const MgOpts stage_opts = mg_opts_now();
    if (have_h)
      set_smoother_lambdas(H, stage_opts, g_mg_tuning.lambda_iters,
                           g_mg_tuning.lambda_safety);
    // S7 observability on the SHIPPED path: once per run, on the first
    // hierarchy built, log lambda_max(D^-1 A) per smoothed level against the
    // shipped weight's bound 2/omega. Read-only: an uncounted operator apply
    // on private scratch, so the solve below and every reported number
    // (matvecs included) are unchanged; it costs ~20 fine applies per run.
    if (have_h && !g_mg_lambda_logged && stage_opts.lambda_smoother()) {
      // Stage 5's smoothers are stable by construction (weight F/lambda with
      // F < 2; Chebyshev on [0, rho >= lambda]): say which, with the bounds.
      g_mg_lambda_logged = true;
      if (stage_opts.cheb)
        std::fprintf(stderr, "[mg] smoother (stage 5): 4th-kind Chebyshev degree %d",
                     stage_opts.cheb_degree);
      else
        std::fprintf(stderr, "[mg] smoother (stage 5): Jacobi weight %.3f / lambda",
                     stage_opts.omega_over_lambda);
      std::fprintf(stderr, ", %d levels, lambda bound per smoothed level: %.3f",
                   H.levels(), H.fine_lambda);
      for (const Level& L : H.coarse)
        if (!L.coarsest) std::fprintf(stderr, " %.3f", L.lambda);
      std::fprintf(stderr, "\n");
    }
    if (have_h && !g_mg_lambda_logged) {
      g_mg_lambda_logged = true;
      const double om = mg_opts_now().omega;
      const std::vector<double> lj = hierarchy_lambdas(H, false, 20);
      std::fprintf(stderr,
                   "[mg] smoother check (S7): %d levels, lambda_max(D^-1 A) per "
                   "smoothed level:",
                   H.levels());
      bool unsafe = false;
      for (double v : lj) {
        std::fprintf(stderr, " %.3f", v);
        unsafe = unsafe || om * v >= 2.0;
      }
      std::fprintf(stderr, " ; omega=%.2f => safe <= %.3f : %s\n", om, 2.0 / om,
                   unsafe ? "UNSAFE (omega*lambda >= 2; the safe retry covers a stall)"
                          : "safe");
    }

    std::vector<double> xkept(static_cast<std::size_t>(m.ng), 0.0);
    // WARM START (task 2026-08-10-plsm-production, S3). `m.kept_global[k]` is the
    // GLOBAL dof the kept index k stands for, so a previous solution on the same
    // grid seeds the reduced vector by a gather and nothing else. A guess of the
    // wrong length is IGNORED rather than diagnosed: the caller holds a solution
    // from a grid it may since have changed, a silently-cold solve is correct,
    // and throwing here would turn an accelerator into a failure mode. Null (the
    // default) leaves xkept at zero — the pre-feature path, byte-for-byte.
    bool warm = false;
    if (initial_guess != nullptr && initial_guess->u.size() == u.size()) {
      warm = true;
      for (int k = 0; k < m.ng; ++k) {
        const double g =
            initial_guess
                ->u[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])];
        if (!std::isfinite(g)) { warm = false; break; }
        xkept[static_cast<std::size_t>(k)] = g;
      }
      if (!warm)
        std::fill(xkept.begin(), xkept.end(), 0.0);
    }
    // Krylov recycling accounting for THIS solve (handoff 133). A solve that
    // attempts MG-CG and then falls back to Jacobi-CG pays the k setup matvecs
    // twice; the report ACCUMULATES them so the charged cost is honest.
    fea_detail::RecycleReport rec;
    bool solved = false;
    bool shipped_ok = false;  // solved by the shipped MG-CG (stage 7 step 10b: only such a map is kept)
    const double t_mg0 = fea_detail::mf_steady_ms();
    int shipped_it = 0;
    double shipped_res = 0.0;
    if (have_h && !safe_direct) {
      Vec rgv = Eigen::Map<const Vec>(m.rg.data(),
                                      static_cast<Eigen::Index>(m.ng));
      // The 300-cycle budget exists to abandon a DIVERGING shipped cycle. Stage
      // 5's smoothers are stable, so a slow-but-converging solve (his parts on
      // the geometric hierarchy: 700-1,200 cycles) must not be cut there; a
      // stall is caught instead by the progress window (kStage5FirstWindow,
      // then kStage5Window).
      const bool stage5 = stage_opts.lambda_smoother();
      const int mg_cap = stage5 ? cap : std::min(cap, kMgIterBudget);
      Vec xg;
      int it = 0;
      double res = 0.0;
      MfScratch scratch;
      scratch.resize(m.ng, static_cast<int>(H.P0.cols()));
      // The warm guess, as an Eigen vector the MG-CG loop can start from.
      Vec x0;
      if (warm) x0 = Eigen::Map<const Vec>(xkept.data(),
                                           static_cast<Eigen::Index>(m.ng));
      const Vec* x0p = warm ? &x0 : nullptr;
      const int win = stage5 ? kStage5Window : 0;
      const double gain = stage5 ? kStage5Gain : 0.0;
      const int first = stage5 ? kStage5FirstWindow : 0;
      // TO stage 5, section 4: THE PER-SOLVE COARSE-GRID SWITCH (on by default;
      // fea_set_mg_coarse_switch). The halved (geometric) hierarchy runs with a
      // PROBE (SwitchProbe above): at its checkpoint the algebraic hierarchy is
      // built BESIDE it. Built: the halved hierarchy is freed and PCG RESTARTS
      // from the current iterate on the algebraic one (one switch, so a restart,
      // not flexible CG: Notay 2001; Knyazev & Lashuk 2007). Refused: the same
      // PCG carries on untouched, so the solve is exactly the one without the
      // switch. Peak memory during the attempt = both hierarchies. Every decision
      // uses this solve only: no run state (test K). Not when the hierarchy is
      // already algebraic (the opt-in level 1) or the system carries cubic
      // lattice terms the algebraic builder does not take.
      // THE STATED EXCEPTION (stage 7 step 10b, fea.hpp MgMapKeeper): inside a
      // keeper's scope the halved map may be run state, kept from an earlier
      // solve of the same scope's run (its stiffness made again for this solve);
      // the decisions here still read this solve only.
      const bool switch_on = stage5 && !m.has_cubic &&
                             (so != nullptr ? so->mg_coarse_switch : g_mg_coarse_switch) &&
                             !(so != nullptr ? so->mg_algebraic_level1 : g_mg_alg_level1);
      const int switch_k = g_mg_tuning.coarse_switch_cycles;  // tests only
      const bool switch_auto = switch_k <= 0 && g_mg_tuning.coarse_switch_window > 0;
      bool ok = false;
      if (switch_on && (switch_auto || switch_k < mg_cap)) {
        MfHierarchy Halg;
        SwitchProbe probe;

        probe.window = switch_auto ? g_mg_tuning.coarse_switch_window : switch_k;
        probe.auto_mode = switch_auto;
        probe.min_remaining = switch_auto ? g_mg_tuning.coarse_switch_min_remaining : 0.0;
        probe.try_switch = [&]() {
          if (!build_mf_hierarchy_algebraic(m, nnx, nny, nnz, Halg) || Halg.m == nullptr) {
            Halg = MfHierarchy{};
            return false;
          }
          set_smoother_lambdas(Halg, stage_opts, g_mg_tuning.lambda_iters,
                               g_mg_tuning.lambda_safety);
          return true;
        };
        ok = mf_mgpcg(H, scratch, rgv, tolerance, mg_cap, xg, it, res,
                      &rec, x0p, nullptr, win, gain, first, &probe);
        diag.coarse_switch_cycles = probe.tried ? (probe.switched ? probe.at : -probe.at) : it;
        if (probe.switched) {
          const Vec xk = xg;
          const int used = it;
          if (keep != nullptr) Hhalved = std::move(H);  // stage 7 step 10b: held for the keeper
          H = std::move(Halg);  // the halved hierarchy is freed here (a keeper's solve: held above)
          diag.coarse_switched = true;
          scratch.resize(m.ng, static_cast<int>(H.P0.cols()));
          int it2 = 0;
          ok = mf_mgpcg(H, scratch, rgv, tolerance, mg_cap - used, xg, it2, res,
                        &rec, &xk, nullptr, win, gain, first);
          it = used + it2;
        }
      } else {
        ok = mf_mgpcg(H, scratch, rgv, tolerance, mg_cap, xg, it, res,
                      &rec, x0p, nullptr, win, gain, first);
        diag.coarse_switch_cycles = it;
      }
      // Cycles this solve burned on MG-CG: honest whether it converged or stagnated.
      diag.mg_cycles_attempted = it;
      shipped_it = it;
      shipped_res = res;
      if (ok) {
        for (int k = 0; k < m.ng; ++k) xkept[static_cast<std::size_t>(k)] = xg[k];
        diag.iterations = it;
        diag.residual = res;
        diag.converged = true;
        diag.used_multigrid = true;
        diag.mg_levels = H.levels();
        solved = true;
        shipped_ok = true;
      }
      // MG did not converge / broke down -> fall through to the exact fallback.
    }
    // STAGE 7 STEP 10b (fea.hpp MgMapKeeper): a KEPT map that did not carry this solve is dropped, and the solve
    // is made again from the start on a fresh map, exactly as without the keeper: its attempt counts toward no
    // latch, and nothing it did is kept.
    if (map_kept && !solved) {
      ++MgMapKeepAccess::keeper(*keep).counts.redone;
      std::fprintf(stderr,
                   "[map] a kept coarse map did not carry this solve (%d cycles, rel res %.3e): made again on a "
                   "fresh map\n",
                   shipped_it, shipped_res);
      H = MfHierarchy{};
      struct Fresh {  // the solve below builds afresh; the scope's own setting comes back after it
        MgMapKeepScope& s;
        bool reuse;
        int built;
        explicit Fresh(MgMapKeepScope& k)
            : s(k), reuse(MgMapKeepAccess::reuse(k)), built(MgMapKeepAccess::built(k)) {
          MgMapKeepAccess::reuse(k) = false;
          MgMapKeepAccess::built(k) = 0;
        }
        ~Fresh() {
          MgMapKeepAccess::reuse(s) = reuse;
          MgMapKeepAccess::built(s) += built;
        }
      } fresh(*keep);
      return solve_mgcg_matfree(grid, youngs_modulus, poisson, bcs, loads, tolerance, max_iterations, info,
                                elem_youngs, active_mask, lattice, initial_guess);
    }
    // The V-cycle loop's wall, whether it carried or stagnated (0 when no
    // hierarchy was attempted at all). Re-stamped below if the safe retry runs.
    diag.t_mg_ms = have_h ? fea_detail::mf_steady_ms() - t_mg0 : 0.0;

    // Latch bookkeeping (handoff 127): only when a hierarchy was actually built
    // and attempted. A converging solve clears the counter (so a healthy run never
    // latches and is bit-identical); a stagnated one advances it, latching MG off
    // for the rest of the run once kMgLatchThreshold consecutive stagnations pile
    // up. A build-FAILURE (never coarsenable) is neither — leave the counter alone.
    if (have_h && !safe_direct) {
      if (solved) {
        mgs().consecutive_stagnations = 0;
        // Measurement accounting only (0 in production): a re-armed retry that
        // CARRIED is the single observation the re-arm question turns on.
        if (rearmed_this_solve) ++g_mg_rearm_carries;
      } else if (++mgs().consecutive_stagnations >= kMgLatchThreshold) {
        mgs().latched = true;
      }
    }

    // SAFE RETRY (S3 + S5 gate + arm G). Reached ONLY when a hierarchy built and
    // the shipped MG-CG did not converge (or was latched off for the run), so no
    // solve that converges on the shipped path can see it. See g_mg_safe_retry.
    if (!solved && have_h && safe_ok) {
      const long long seq = ++g_mg_safe_solve_seq;
      ++g_mg_safe_engagements;
      const double t_s0 = fea_detail::mf_steady_ms();
      // (The old arm G scanned and rebuilt a second system here. The loose
      // pieces are now out of `m` from the start — THE CONNECTION RULE at the
      // top of this solve — so the retry solves the shipped attempt's system.)
      MfHierarchy& HS = H;
      bool ok = false;
      bool seeded_fallback = false;
      bool cold_fallback = false;  // fallback starts from 0, not the warm start
      bool cold_start = false;     // the RETRY starts from 0, not the warm start
      double warm_rel_x = -1.0, warm_J_x = 0.0;  // the dropped guess (exact system)
      double r0 = 1.0;     // start, on the system the retry solves (HS)
      double r0x = 1.0;    // start, on the EXACT system m
      double resx = -1.0;  // end, on the EXACT system m (-1 = not evaluated)
      int it = 0;
      double res = 0.0;
      if (HS.m != nullptr) {
        build_l1_smoother(HS);
        // S7 observability: lambda_max per smoothed level, shipped Jacobi vs
        // l1, once per run (20 power iterations each, deterministic start).
        if (!g_mg_safe_lambda_logged) {
          g_mg_safe_lambda_logged = true;
          const std::vector<double> lj = hierarchy_lambdas(HS, false, 20);
          const std::vector<double> ll = hierarchy_lambdas(HS, true, 20);
          std::fprintf(stderr,
                       "[mg-safe] lambda_max(D^-1 A) per smoothed level "
                       "(omega=%.2f => safe <= %.2f):",
                       mg_opts_now().omega, 2.0 / mg_opts_now().omega);
          for (double v : lj) std::fprintf(stderr, " %.3f", v);
          std::fprintf(stderr, " ; lambda_max(D_l1^-1 A):");
          for (double v : ll) std::fprintf(stderr, " %.3f", v);
          std::fprintf(stderr, "\n");
        }
        MgOpts o = mg_opts_now();
        o.l1 = true;
        o.point_block = false;
        Vec rgv = Eigen::Map<const Vec>(HS.m->rg.data(),
                                        static_cast<Eigen::Index>(HS.m->ng));
        MfScratch scratch;
        scratch.resize(HS.m->ng, static_cast<int>(HS.P0.cols()));
        Vec x0;
        if (warm) x0 = Eigen::Map<const Vec>(xkept.data(),
                                             static_cast<Eigen::Index>(m.ng));
        // Starting relative residuals (1 when cold). Seeding the fallback and
        // the latch's PRODUCTIVE test (>= 10x reduction) are judged on `m`, the
        // system the Jacobi-CG fallback solves — which is also the system the
        // retry solves (HS.m is &m: the loose pieces are out of both).
        // Uncounted applies, so no matvec count moves. The apply's two
        // full-DOF work vectors live only for the evaluation (not through the
        // l1 solve), so the retry's peak memory is unchanged.
        const Eigen::Map<const Vec> bx(m.rg.data(), static_cast<Eigen::Index>(m.ng));
        const double bxn = bx.norm();
        //
        // Each evaluation also yields the energy functional
        // J(x) = x'Ax/2 - b'x, for which J(x) - J(x*) = ||x* - x||_A^2 / 2: the
        // norm CG minimizes. A COLD start has rel res 1 and J = 0 exactly, so
        // the fallback's three candidate starts (cold, the caller's warm guess,
        // the retry's iterate) are compared on the exact system in BOTH the
        // fallback's stopping norm and its energy norm (see the seeding below).
        struct StartQuality {
          double rel = 1.0;  // ||b - Ax|| / ||b||
          double J = 0.0;    // x'Ax/2 - b'x
        };
        auto quality = [](const MatfreeReduced& sys, const Eigen::Ref<const Vec>& b,
                          double bn, const Vec& x) {
          UncountedFineApply A(sys);
          Vec ax;
          A(x, ax);
          StartQuality q;
          q.rel = (b - ax).norm() / bn;
          q.J = 0.5 * x.dot(ax) - b.dot(x);
          return q;
        };
        StartQuality q0x;  // the warm start on the solved system (cold: 1, 0)
        if (warm && rgv.norm() > 0.0) {
          q0x = quality(*HS.m, rgv, rgv.norm(), x0);
          r0 = q0x.rel;
        }
        if (warm && bxn > 0.0) r0x = q0x.rel;
        // THE RETRY'S OWN START (CI core-linux cli_demo 2026-10-25): the better
        // of the warm guess and zero, judged on the EXACT system in the same
        // two norms as the fallback's start below. A guess worse than zero in
        // BOTH (rel res > 1 AND J > 0) is dropped and the retry starts cold.
        // From the demo's warm starts (exact rel res 1e8-1e10) the stopping
        // test ||r|| <= tol*||b|| asked the retry for 12-14 orders of
        // reduction: 7 of 14 retries stopped short, none of their iterates
        // beat a cold start ("0 seeded"), and the cold Jacobi-CG fallback ran
        // out its cap at rel res 8.21e-4 on Linux (rung 2 rejected). A cold
        // retry is then also the attempt's own start for the latch's
        // PRODUCTIVE test (r0 = r0x = 1) and the fallback's base start.
        if (warm && bxn > 0.0 && q0x.rel > 1.0 && q0x.J > 0.0) {
          cold_start = true;
          warm_rel_x = q0x.rel;
          warm_J_x = q0x.J;
          q0x = StartQuality{};  // cold: rel 1, J 0
          r0 = 1.0;
          r0x = 1.0;
        }
        Vec xg;
        const int safe_max =
            g_mg_safe_test_max_cycles > 0 ? g_mg_safe_test_max_cycles : kSafeMaxCycles;
        ok = mf_mgpcg(HS, scratch, rgv, tolerance, std::min(cap, safe_max),
                      xg, it, res, &rec,
                      warm && !cold_start ? &x0 : nullptr, &o, kSafeWindow,
                      kSafeMinGain, (cold_start || !warm) ? kSafeColdFirstWindow : 0);
        diag.mg_cycles_attempted = shipped_it + it;
        if (ok) {
          for (int k = 0; k < m.ng; ++k) xkept[static_cast<std::size_t>(k)] = xg[k];
          diag.iterations = it;
          diag.residual = res;
          diag.converged = true;
          diag.used_multigrid = true;
          diag.mg_levels = HS.levels();
          solved = true;
        } else if (bxn > 0.0) {
          // Did not reach tolerance: choose the Jacobi-CG fallback's START.
          // PCG never raises the energy-norm error of its start, and it stops
          // on ||r|| <= tol*||b|| on the EXACT system, so a start is judged on
          // that system in both norms; the answer is unchanged in kind
          // whichever start wins.
          //
          // (1) The BASE start is the retry's own start: the caller's warm
          // guess (cold when none), EXCEPT when that guess is worse than zero
          // in both norms (rel res > 1 AND J > 0; decided above, before the
          // retry): then the fallback starts cold too. A PLSM warm start
          // can be: the previous design's field moves a region that has since
          // turned solid (the demo L-bracket measured exact rel res 1e8-1e10,
          // J up to 1e12), and Jacobi-CG from such a start pays iterations
          // AND attainable accuracy — its recurrence residual drifts from the
          // true one in proportion to the start's size (demo: "converged" at
          // 1e-4 on the recurrence with a true residual of 1.6e-1).
          //
          // (2) The retry's iterate SEEDS the fallback only if it beats the
          // base start in BOTH norms. Beating the warm start is not enough:
          // the demo's iterates (rel res 1.7e3-3e4) beat warm starts of 1e8+
          // yet were thousands of times worse than zero in the fallback's own
          // norm; seeded, the fallback needed 33k-92k iterations against ~13k
          // cold, and on Linux ran past its 124,362-iteration cap (rel res
          // 0.0253; rung 2 rejected). An island-DROPPED iterate is judged on
          // the system the fallback solves, not on the one it came from.
          // A stopped retry therefore never leaves the fallback with a start
          // worse than zero or worse than the caller's guess.
          const StartQuality base = q0x;  // warm guess, or cold (1, 0)
          cold_fallback = cold_start;
          if (xg.size() == m.ng && xg.allFinite()) {
            const StartQuality qx = quality(m, bx, bxn, xg);
            resx = qx.rel;
            if (qx.rel < base.rel && qx.J < base.J) {
              for (int k = 0; k < m.ng; ++k) xkept[static_cast<std::size_t>(k)] = xg[k];
              seeded_fallback = true;
              cold_fallback = false;
            }
          }
          if (cold_fallback) std::fill(xkept.begin(), xkept.end(), 0.0);
        }
      }
      // Latch: an attempt that carried, or that cut the EXACT-system residual
      // >= 10x from its own start, is productive; kMgLatchThreshold
      // consecutive unproductive attempts latch the safe path off for the run.
      // (Judged against the attempt's own start: the warm guess, or zero when
      // the retry started cold — r0x is then 1.)
      const bool productive =
          ok || (resx >= 0.0 && resx < r0x && resx <= 0.1 * r0x);
      if (ok) ++g_mg_safe_carries;
      if (productive) {
        mgs().safe_consecutive_failures = 0;
      } else if (++mgs().safe_consecutive_failures >= kMgLatchThreshold) {
        mgs().safe_latched = true;
      }
      {  // observation only (fea_detail::mg_last_safe_attempt)
        fea_detail::MgSafeAttemptReport& rep = g_mg_last_safe;
        rep.seq = seq;
        rep.dropped = !loose.drop.empty();
        rep.converged = ok;
        rep.seeded_fallback = seeded_fallback;
        rep.cold_fallback = cold_fallback;
        rep.cold_start = cold_start;
        rep.productive = productive;
        rep.cycles = it;
        rep.res = res;
        rep.r0 = r0;
        rep.res_exact = resx;
        rep.r0_exact = r0x;
        rep.consecutive_failures = mgs().safe_consecutive_failures;
      }
      // The seeding decision, stated on the system it was judged on.
      char exact_note[192] = "";
      char start_note[160] = "";
      if (cold_start)
        std::snprintf(start_note, sizeof start_note,
                      " ; the multigrid retry started COLD (warm guess worse than "
                      "zero: rel res %.3e, J %.3e)", warm_rel_x, warm_J_x);
      if (resx >= 0.0 && seeded_fallback)
        std::snprintf(exact_note, sizeof exact_note,
                      " ; the Jacobi-CG fallback starts from the multigrid iterate "
                      "(rel res %.3e < start %.3e)", resx, r0x);
      else if (resx >= 0.0)
        std::snprintf(exact_note, sizeof exact_note,
                      " ; multigrid iterate NOT handed over (rel res %.3e, start "
                      "%.3e%s)", resx, r0x,
                      cold_fallback ? "; Jacobi-CG fallback starts COLD" : "");
      else if (cold_fallback)
        std::snprintf(exact_note, sizeof exact_note,
                      " ; Jacobi-CG fallback starts COLD");
      const double safe_ms = fea_detail::mf_steady_ms() - t_s0;
      // Bounded (see kSafeLogFirst): the full line for the first attempts of a
      // run and for the one that latches the safe path off; a summary per
      // kSafeLogEvery attempts otherwise.
      // An attempt that did NOT converge always prints its full line (it seeds
      // or precedes a Jacobi-CG fallback, the case a run needs explained),
      // with the solve's tolerance and how the retry started.
      if (seq <= g_mg_safe_log_first || mgs().safe_latched || !ok) {
        if (mgs().safe_latched || (!ok && seq > g_mg_safe_log_first))
          mg_safe_log_flush_window();
        std::fprintf(stderr,
                     "[mg-safe] solve %lld: shipped %s (%d cycles, rel res %.3e) -> "
                     "multigrid (l1 smoother) %s in %d cycles, rel res %.3e, %.0f ms%s ; "
                     "tol %.0e, %s ; "
                     "loose pieces at the floor: %d of %d pieces (%lld vox, largest "
                     "%d, %d frozen) of %lld elements%s%s%s%s\n",
                     seq, safe_direct ? "latched off" : "stalled", shipped_it,
                     shipped_res, ok ? "CONVERGED" : "did not converge", it, res,
                     safe_ms, ok ? "" : " ; a Jacobi-CG FALLBACK follows", tolerance,
                     !warm ? "no guess (cold)"
                           : (cold_start ? "warm guess dropped (cold)" : "warm start"),
                     loose.unanchored, loose.pieces, loose.unanchored_voxels,
                     loose.largest_unanchored, loose.frozen_loose, loose.elements,
                     mgs().safe_latched ? " ; safe path LATCHED OFF for the run" : "",
                     start_note, exact_note,
                     (seq == g_mg_safe_log_first && !mgs().safe_latched)
                         ? " ; further [mg-safe] solves are summarised" : "");
        ++g_mg_safe_log_lines;
      } else {
        static_cast<void>(&g_mg_safe_log_tail);  // arm the thread-exit flush
        SafeLogWindow& w = g_mg_safe_log_win;
        if (w.attempts == 0) w.first_seq = seq;
        w.last_seq = seq;
        ++w.attempts;
        if (ok) ++w.converged;
        if (seeded_fallback) ++w.seeded;
        if (!loose.drop.empty()) ++w.dropped;
        if (cold_start) ++w.cold;
        w.cycles += it;
        w.ms += safe_ms;
        if (w.attempts >= g_mg_safe_log_every) mg_safe_log_flush_window();
      }
      diag.t_mg_ms = fea_detail::mf_steady_ms() - t_mg0;
    }

    if (!solved) {
      // Exact matrix-free fallback (Jacobi-CG). Reports the Jacobi attempt in
      // *info (used_multigrid=false); throws on non-convergence, parity with
      // fea_solve_cg and the assembled fea_solve_mgcg fallback. This is the
      // high-contrast stagnation regime the two-level GenEO preconditioner targets;
      // the context lets an installed hook (default none => byte-identical) build
      // its coarse basis / decomposition for THIS system.
      fea_detail::MfSolveContext pc;
      pc.grid = &grid;
      // The moduli of the system `m` actually holds (loose voxels at the floor),
      // so a GenEO coarse space is built from — and keyed on — that one system.
      pc.elem_youngs = ey_solve;
      pc.youngs_modulus = youngs_modulus;
      pc.poisson = poisson;
      // Lattice fields (multiscale production wiring): GenEO assembles its
      // local operators from the true composite blocks AND keys its moduli
      // fingerprint on these — a tensor-only design change must refresh the
      // held coarse operator, never silently reuse it.
      if (lattice != nullptr) pc.lattice = *lattice;
      fea_detail::MfCgTimes tm;
      const double t_fb0 = fea_detail::mf_steady_ms();
      fea_detail::mf_cg_solve(m, tolerance, cap, xkept, diag.iterations,
                              diag.residual, diag.converged, &rec, &pc, &tm);
      // After a safe attempt, say how the Jacobi-CG fallback it led to went
      // (stderr only; never printed on a solve the safe retry did not reach).
      if (have_h && safe_ok)
        std::fprintf(stderr,
                     "FALLBACK: [mg-safe] solve %lld fell back to Jacobi-CG: %s in %d "
                     "iterations, rel res %.3e, %.0f ms (tol %.0e, cap %d)\n",
                     g_mg_safe_solve_seq, diag.converged ? "CONVERGED" : "did not converge",
                     diag.iterations, diag.residual, fea_detail::mf_steady_ms() - t_fb0,
                     tolerance, cap);
      diag.used_multigrid = false;
      diag.mg_levels = 0;
      diag.recycle_dim = rec.dim;
      diag.recycle_setup_matvecs = rec.setup_matvecs;
      diag.t_cg_ms = tm.cg_ms;
      diag.t_geneo_setup_ms = tm.geneo_setup_ms;
      diag.t_geneo_apply_ms = tm.geneo_apply_ms;
      diag.t_recycle_ms = tm.recycle_ms;
      {
        // GenEO two-level diagnostics for THIS fallback solve (all 0 when the
        // deflation is off or never engaged — the library default).
        fea_detail::geneo_fill_cg_info(diag, fea_detail::geneo_last_report());
      }
      diag.t_total_ms = fea_detail::mf_steady_ms() - t_entry;
      diag.matvecs = fea_matvec_count() - mv_entry;
      if (info) *info = diag;
      // Reaching the cap is a SolverNonConvergence (the rung is rejected and
      // the search goes on); only the safety net's wall clock, inside
      // mf_cg_solve, throws SolverStopped.
      if (!diag.converged) {
        SolverNonConvergence nc(
            "fea_solve_mgcg_matfree: CG did not reach the requested tolerance "
            "within max_iterations",
            diag.iterations, diag.residual);
        nc.place = fea_detail::mf_stall_place(grid, m, xkept.data());  // TO stage 5, section 7
        fea_detail::g_failure_place = nc.place;
        throw nc;
      }
    }

    diag.recycle_dim = rec.dim;
    diag.recycle_setup_matvecs = rec.setup_matvecs;

    for (int k = 0; k < m.ng; ++k)
      u[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])] =
          xkept[static_cast<std::size_t>(k)];
    // STAGE 7 STEP 10b (fea.hpp MgMapKeeper): the halved map this solve ran on (held aside if it switched)
    // stays for the scope's next solve, when the shipped MG-CG carried the solve.
    if (keep != nullptr)
      mg_keep_put(*keep, diag.coarse_switched ? std::move(Hhalved) : std::move(H), m, nnx, nny, nnz,
                  shipped_ok && have_h, map_kept);
  }

  diag.t_total_ms = fea_detail::mf_steady_ms() - t_entry;
  diag.matvecs = fea_matvec_count() - mv_entry;
  if (info) *info = diag;

  FeaSolution sol;
  sol.u = std::move(u);
  return sol;
}

// --- Memory evidence (diagnostic) ------------------------------------------
// Total nonzeros stored across the ASSEMBLED operators of the multigrid
// hierarchy each solver builds, for a solid or graded grid. For the assembled
// fea_solve_mgcg this INCLUDES the fine operator A0 (the big one); for the
// matrix-free path only the coarse operators are assembled (the fine level
// stores just the 576-double reference Ke). The gap — and how it widens with
// grid size — demonstrates the fine matrix is absent on the matrix-free path.
std::size_t assembled_hierarchy_nonzeros(const VoxelGrid& grid,
                                         double youngs_modulus, double poisson,
                                         const std::vector<DirichletBC>& bcs,
                                         const std::vector<NodalLoad>& loads,
                                         const std::vector<double>* elem_youngs) {
  ReducedSystem s = fea_detail::assemble_reduced(
      grid, elem_youngs != nullptr ? 1.0 : youngs_modulus, poisson, bcs, loads,
      "assembled_hierarchy_nonzeros", elem_youngs);
  const int nf = static_cast<int>(s.freedofs.size());
  if (nf == 0) return 0;
  std::vector<int> kept =
      fea_detail::void_dof_survivors(s.Kff, s.rf, "assembled_hierarchy_nonzeros");
  const int ng = static_cast<int>(kept.size());

  SpMat Kgg;
  if (ng != nf) {
    SpMat Q(ng, nf);
    std::vector<Trip> qtrips;
    qtrips.reserve(static_cast<std::size_t>(ng));
    for (int r = 0; r < ng; ++r) qtrips.emplace_back(r, kept[r], 1.0);
    Q.setFromTriplets(qtrips.begin(), qtrips.end());
    Kgg = Q * s.Kff * Q.transpose();
    Kgg.makeCompressed();
  } else {
    Kgg = s.Kff;
  }

  const int nnx = grid.nx + 1, nny = grid.ny + 1, nnz = grid.nz + 1;
  std::vector<int> active(static_cast<std::size_t>(nnx) * nny * nnz * 3, -1);
  for (int r = 0; r < ng; ++r) {
    const int gdof = s.freedofs[static_cast<std::size_t>(kept[r])];
    active[static_cast<std::size_t>(gdof)] = r;
  }
  std::vector<Level> levels =
      build_hierarchy(Kgg, nnx, nny, nnz, active, /*frugal=*/false,
                      g_mg_tuning.max_levels, /*global_level0=*/0);
  if (levels.empty())
    return static_cast<std::size_t>(Kgg.nonZeros());  // fallback: only Kgg
  std::size_t total = 0;
  for (const Level& L : levels) total += static_cast<std::size_t>(L.A.nonZeros());
  return total;
}

std::size_t matfree_hierarchy_nonzeros(const VoxelGrid& grid,
                                       double youngs_modulus, double poisson,
                                       const std::vector<DirichletBC>& bcs,
                                       const std::vector<NodalLoad>& loads,
                                       const std::vector<double>* elem_youngs) {
  MatfreeReduced m = fea_detail::mf_build_reduced(
      grid, youngs_modulus, poisson, bcs, loads, elem_youngs,
      "matfree_hierarchy_nonzeros", nullptr);
  if (m.ng == 0) return 0;
  MfHierarchy H;
  const int nnx = grid.nx + 1, nny = grid.ny + 1, nnz = grid.nz + 1;
  if (!build_mf_hierarchy(m, nnx, nny, nnz, H)) return 0;  // no assembled ops
  std::size_t total = 0;  // fine level (level 0) is matrix-free: 0 assembled nnz
  for (const Level& L : H.coarse)
    total += static_cast<std::size_t>(L.A.nonZeros());
  return total;
}

}  // namespace

// --- Component tuning accessors (task: multigrid-component-sweep) ------------
// Production never calls the setter, so mg_tuning() returns the shipped recipe
// and every solve above takes exactly the path it took before this task. The
// static_asserts near g_mg_tuning bind the header's defaults to the constants
// this file's V-cycle is documented against; tests/unit/test_mg_tuning.cpp
// re-asserts them against literals so a coordinated drift still fails.
namespace fea_detail {

const MgTuning& mg_tuning() { return g_mg_tuning; }
void mg_set_tuning(const MgTuning& t) { g_mg_tuning = t; }
void mg_reset_tuning() { g_mg_tuning = MgTuning{}; }

// --- Coarse-space seam accessors (task: hybrid-amg-coarsening-probe) ---------
// Production never installs a hook, so `mg_coarse_space_hook_installed()` is
// false and build_mf_hierarchy's seam block is never entered.
MgCoarseSpaceHook mg_set_coarse_space_hook(MgCoarseSpaceHook hook) {
  MgCoarseSpaceHook prev = g_mg_coarse_hook;
  g_mg_coarse_hook = std::move(hook);
  return prev;
}
bool mg_coarse_space_hook_installed() {
  return static_cast<bool>(g_mg_coarse_hook);
}

// --- Algebraic level-1 accessors (task: algebraic-level1-coarsening) ---------
const AlgCoarsenStats& mg_algebraic_level1_stats() { return g_mg_alg_stats; }
void mg_reset_algebraic_level1_stats() { g_mg_alg_stats = AlgCoarsenStats{}; }

MgSmootherProbe mg_smoother_probe(const VoxelGrid& grid, double poisson,
                                  const std::vector<DirichletBC>& bcs,
                                  const std::vector<NodalLoad>& loads,
                                  const std::vector<double>& elem_youngs,
                                  int power_iters, int vcycle_iters) {
  MgSmootherProbe P;
  MatfreeReduced m = mf_build_reduced(grid, 1.0, poisson, bcs, loads,
                                      &elem_youngs, "mg_smoother_probe", nullptr);
  if (m.ng <= 0) return P;
  MfHierarchy H;
  if (!build_mf_hierarchy(m, grid.nx + 1, grid.ny + 1, grid.nz + 1, H)) return P;
  build_l1_smoother(H);
  P.built = true;
  P.levels = H.levels();
  P.lambda_jacobi = hierarchy_lambdas(H, false, power_iters);
  P.lambda_l1 = hierarchy_lambdas(H, true, power_iters);
  MgOpts shipped = mg_opts_now();
  MgOpts l1 = shipped;
  l1.l1 = true;
  l1.point_block = false;
  vcycle_quality(H, shipped, vcycle_iters, P.rho_shipped, P.rayleigh_shipped);
  vcycle_quality(H, l1, vcycle_iters, P.rho_l1, P.rayleigh_l1);
  return P;
}

MgIslandCensus mg_island_census(const VoxelGrid& grid,
                                const std::vector<double>& elem_youngs,
                                const std::vector<DirichletBC>& bcs,
                                const std::vector<NodalLoad>& loads) {
  const IslandScan S = scan_islands(grid, elem_youngs, bcs, loads, nullptr);
  MgIslandCensus C;
  C.elements = S.elements;
  C.solid = S.solid;
  C.pieces = S.pieces;
  C.unanchored = S.unanchored;
  C.largest_unanchored = S.largest_unanchored;
  C.unanchored_voxels = S.unanchored_voxels;
  C.frozen_loose = S.frozen_loose;
  C.droppable = S.unanchored;
  C.droppable_voxels = S.unanchored_voxels;
  C.majority_loose = S.majority_loose;
  C.floor_e = S.floor_e;
  C.ms = S.ms;
  C.loaded_loose = S.loaded_loose;
  C.loaded_loose_voxels = S.loaded_loose_voxels;
  C.drop = S.drop;
  return C;
}

const MgLooseStats& mg_loose_stats() { return g_loose_stats; }
void mg_test_loose_rule(bool enable) { g_loose_rule = enable; }

const MgSafeAttemptReport& mg_last_safe_attempt() { return g_mg_last_safe; }
const MgIslandPermitStats& mg_island_permit_stats() { return g_mg_permit_stats; }
MgSafeLogCounts mg_safe_log_counts() {
  MgSafeLogCounts c;
  c.lines = g_mg_safe_log_lines;
  c.summaries = g_mg_safe_log_summaries;
  c.pending = g_mg_safe_log_win.attempts;
  return c;
}
void mg_safe_test_log_periods(int first, int every) {
  g_mg_safe_log_first = first > 0 ? first : kSafeLogFirst;
  g_mg_safe_log_every = every > 0 ? every : kSafeLogEvery;
}
void mg_safe_test_force_breakdown(int mode) {
  g_mg_safe_test_breakdown = (mode == 1 || mode == 2) ? mode : 0;
}
void mg_safe_test_max_cycles(int cycles) {
  g_mg_safe_test_max_cycles = cycles > 0 ? cycles : 0;
}

}  // namespace fea_detail

// Per-run multigrid stagnation latch (handoff 127, Amendment 2). The driver
// calls the reset once at the start of a run so consecutive-stagnation counting
// starts fresh; the getter is for tests/diagnostics. Thread-local: valid on the
// thread that issues the run's solves. Off the matrix-free multigrid path these
// are inert (nothing reads the latch).
void fea_matfree_reset_mg_safe_failures() { mgs().safe_consecutive_failures = 0; }

namespace fea_detail {
MgRunState* mg_new_run_state() { return new MgRunState(); }
void mg_delete_run_state(MgRunState* r) { delete r; }
MgRunState* mg_set_run_override(MgRunState* r) {
  MgRunState* prev = g_mg_run;
  g_mg_run = r;
  return prev;
}
}  // namespace fea_detail

void fea_matfree_reset_mg_stagnation_latch() {
  mgs().consecutive_stagnations = 0;
  mgs().latched = false;
  // The safe retry's per-run state resets with the latch it extends (the
  // enable switch and the island-drop permit are not per-run state).
  mgs().safe_consecutive_failures = 0;
  mgs().safe_latched = false;
  g_mg_safe_lambda_logged = false;
  g_mg_lambda_logged = false;
  g_mg_safe_engagements = 0;
  g_mg_safe_carries = 0;
  g_mg_safe_solve_seq = 0;
  g_mg_last_dropped.clear();
  g_mg_last_dropped_floor = 0.0;
  g_mg_last_safe = fea_detail::MgSafeAttemptReport();
  g_mg_permit_stats = fea_detail::MgIslandPermitStats();
  mg_safe_log_flush_window();  // the previous run's tail, if any
  g_mg_safe_log_win = SafeLogWindow();
  loose_log_flush_window();    // likewise the connection rule's [loose] tail
  g_loose_log_win = LooseLogWindow();
  g_loose_stats = fea_detail::MgLooseStats();
  g_loose_majority_warned = false;
  g_mg_safe_log_lines = 0;
  g_mg_safe_log_summaries = 0;
  mgs().latched_solves = 0;
  g_mg_rearm_attempts = 0;
  g_mg_rearm_carries = 0;
}

bool fea_matfree_mg_stagnation_latched() { return mgs().latched; }

// THE CONNECTION RULE on a design: the solve's own classifier (scan_islands),
// fed a two-phase modulus field — 1 on the design's material, 1e-9 elsewhere in
// the part — so a design is cleaned by exactly the rule its solves apply.
LoosePieceCensus fea_loose_pieces(const VoxelGrid& grid,
                                  const std::vector<char>& solid,
                                  const std::vector<DirichletBC>& bcs,
                                  const std::vector<NodalLoad>& loads) {
  LoosePieceCensus out;
  const std::size_t nv = grid.voxel_count();
  if (solid.size() != nv) return out;
  std::vector<double> ey(nv, 0.0);
  for (std::size_t e = 0; e < nv; ++e)
    if (grid.tags[e] != VoxelTag::Empty) ey[e] = solid[e] != 0 ? 1.0 : 1e-9;
  // No registered keep mask is consulted for anything but the frozen COUNT,
  // which this census does not report; clear it so the proxy cannot vary.
  const std::vector<char>* prev = g_island_keep_mask;
  g_island_keep_mask = nullptr;
  const IslandScan S = scan_islands(grid, ey, bcs, loads, nullptr);
  g_island_keep_mask = prev;
  out.pieces = S.pieces;
  out.loose = S.unanchored;
  out.loose_voxels = S.unanchored_voxels;
  out.largest_loose = S.largest_unanchored;
  out.loose_voxel = S.drop;
  out.ms = S.ms;
  return out;
}

void fea_matfree_set_mg_safe_retry(bool enable) { g_mg_safe_retry = enable; }
bool fea_matfree_mg_safe_retry_enabled() { return g_mg_safe_retry; }
long long fea_matfree_mg_safe_engagements() { return g_mg_safe_engagements; }
long long fea_matfree_mg_safe_carries() { return g_mg_safe_carries; }
bool fea_matfree_mg_safe_latched() { return mgs().safe_latched; }
const std::vector<int>& fea_matfree_last_dropped_islands() {
  return g_mg_last_dropped;
}
double fea_matfree_last_dropped_floor_youngs() { return g_mg_last_dropped_floor; }
const std::vector<char>* fea_matfree_set_island_keep_mask(const std::vector<char>* m) {
  const std::vector<char>* prev = g_island_keep_mask;
  g_island_keep_mask = m;
  return prev;
}
void fea_matfree_loose_rule_off_enter() { ++g_loose_rule_off; }
void fea_matfree_anchor_support_only_enter() { ++g_anchor_support_only; }
long long fea_matfree_load_unheld_count() { return g_load_unheld_count; }
void fea_matfree_last_load_unheld(int* pieces, long long* voxels) {
  if (pieces != nullptr) *pieces = g_last_unheld_pieces;
  if (voxels != nullptr) *voxels = g_last_unheld_voxels;
}
void fea_matfree_anchor_support_only_exit() {
  if (g_anchor_support_only > 0) --g_anchor_support_only;
}
void fea_matfree_set_body_load(const std::vector<double>* voxel_force, Vec3 direction,
                               const std::vector<double>** prev_force, Vec3* prev_direction) {
  if (prev_force != nullptr) *prev_force = g_body_force;
  if (prev_direction != nullptr) *prev_direction = g_body_dir;
  const double len = std::sqrt(direction.x * direction.x + direction.y * direction.y +
                               direction.z * direction.z);
  g_body_force = voxel_force;
  g_body_dir = len > 0.0 ? Vec3{direction.x / len, direction.y / len, direction.z / len}
                         : Vec3{0.0, 0.0, 0.0};
}
void fea_matfree_loose_rule_off_exit() {
  if (g_loose_rule_off > 0) --g_loose_rule_off;
}
void fea_matfree_island_drop_scope_enter(bool permit) {
  if (permit) ++g_island_drop_permit;
  else ++g_island_drop_forbid;
}
void fea_matfree_island_drop_scope_exit(bool permit) {
  if (permit) { if (g_island_drop_permit > 0) --g_island_drop_permit; }
  else if (g_island_drop_forbid > 0) --g_island_drop_forbid;
}

// The MEASUREMENT-ONLY latch re-arm period (task
// solver-speed-arm-and-diagnose; closes handoff
// 2026-07-27-mg-stagnation-phase0 §7's named gap). Production never calls this
// setter — 0 is the default and no production caller exists — so the shipped
// latch policy is unchanged and every production artifact is byte-identical.
// The period deliberately SURVIVES fea_matfree_reset_mg_stagnation_latch()
// (which the driver calls at run start and which clears the latch state and the
// re-arm counters), for the same reason the GenEO probe config survives
// fea_reset_geneo_basis: a harness sets the posture around a run and must not
// have it erased by the run's own start. See the declaration for the semantics
// of a re-armed attempt.
void fea_matfree_set_mg_rearm_period(int period) {
  g_mg_rearm_period = period > 0 ? period : 0;
  mgs().latched_solves = 0;
}

int fea_matfree_mg_rearm_period() { return g_mg_rearm_period; }
long long fea_matfree_mg_rearm_attempts() { return g_mg_rearm_attempts; }
long long fea_matfree_mg_rearm_carries() { return g_mg_rearm_carries; }

// Parity-pad mode (task: multigrid-odd-axis-cliff). Production never calls the
// setter (AUTO is the default); tests use OFF to exercise the legacy rejection
// path with its assertions intact, and FORCE to prove on a fully-coarsenable
// control grid that the pad is bit-identical. Thread-local like the latch.
void fea_set_mg_parity_pad_mode(int mode) {
  g_mg_parity_pad_mode =
      (mode == kMgPadOff || mode == kMgPadForce) ? mode : kMgPadAuto;
}

int fea_mg_parity_pad_mode() { return g_mg_parity_pad_mode; }

// --- Algebraic level-1 coarsening: the arming dial and its report ------------
// The LIBRARY default is OFF (g_mg_alg_level1's initialiser, tripwired by the
// static_assert beside it), so a process that never calls this setter takes the
// geometric hierarchy on every solve and is byte-identical to before this
// feature existed.
bool fea_set_mg_algebraic_level1(bool enable) {
  const bool prev = g_mg_alg_level1;
  g_mg_alg_level1 = enable;
  return prev;
}
bool fea_mg_algebraic_level1_enabled() {
  if (const SolverSettings* o = fea_detail::mf_settings_override()) return o->mg_algebraic_level1;
  return g_mg_alg_level1;
}

// The per-solve coarse-grid switch's dial (TO stage 5, section 4): ON by default.
bool fea_set_mg_coarse_switch(bool enable) {
  const bool prev = g_mg_coarse_switch;
  g_mg_coarse_switch = enable;
  return prev;
}
bool fea_mg_coarse_switch_enabled() {
  if (const SolverSettings* o = fea_detail::mf_settings_override()) return o->mg_coarse_switch;
  return g_mg_coarse_switch;
}

MgAlgebraicLevel1Info fea_mg_algebraic_level1_info() {
  const fea_detail::AlgCoarsenStats& s = g_mg_alg_stats;
  MgAlgebraicLevel1Info out;
  out.fine_dofs = s.fine_dofs;
  out.fine_nodes = s.fine_nodes;
  out.aggregates = s.naggregates;
  out.coarse_dim = s.coarse_dim;
  out.levels = s.levels;
  out.fine_nnz_per_row = s.fine_nnz_per_row;
  out.bytes = static_cast<unsigned long long>(s.bytes);
  out.setup_ms = s.t_incidence_ms + s.t_strength_ms + s.t_aggregate_ms +
                 s.t_tentative_ms + s.t_coarse_ms;
  out.armed = fea_mg_algebraic_level1_enabled();
  out.refused = s.refused;
  // Copied as a VALUE (the header's contract) — the caller may outlive the next
  // build, which would overwrite the solver's own string.
  const std::size_t cap = sizeof(out.refuse_reason) - 1;
  const std::size_t n = std::min(cap, s.refuse_reason.size());
  std::memcpy(out.refuse_reason, s.refuse_reason.data(), n);
  out.refuse_reason[n] = '\0';
  out.level_count = static_cast<int>(
      std::min(s.level_dims.size(),
               sizeof(out.level_dim) / sizeof(out.level_dim[0])));
  for (int i = 0; i < out.level_count; ++i)
    out.level_dim[i] = s.level_dims[static_cast<std::size_t>(i)];
  return out;
}

void fea_mg_reset_algebraic_level1_info() {
  fea_detail::mg_reset_algebraic_level1_stats();
}

int fea_mg_last_hierarchy_dims(int* out, int cap) {
  const int n = static_cast<int>(g_mg_last_level_dims.size());
  if (out != nullptr)
    for (int i = 0; i < n && i < cap; ++i)
      out[i] = g_mg_last_level_dims[static_cast<std::size_t>(i)];
  return n;
}

FeaSolution fea_solve_mgcg(const VoxelGrid& grid, double youngs_modulus,
                           double poisson, const std::vector<DirichletBC>& bcs,
                           const std::vector<NodalLoad>& loads, double tolerance,
                           int max_iterations, CgInfo* info) {
  ReducedSystem s = fea_detail::assemble_reduced(grid, youngs_modulus, poisson,
                                                 bcs, loads, "fea_solve_mgcg");
  return solve_reduced_mgcg(s, grid, tolerance, max_iterations, info);
}

FeaSolution fea_solve_mgcg(const VoxelGrid& grid,
                           const std::vector<double>& youngs_per_voxel,
                           double poisson, const std::vector<DirichletBC>& bcs,
                           const std::vector<NodalLoad>& loads, double tolerance,
                           int max_iterations, CgInfo* info) {
  ReducedSystem s = fea_detail::assemble_reduced(
      grid, 1.0, poisson, bcs, loads, "fea_solve_mgcg", &youngs_per_voxel);
  return solve_reduced_mgcg(s, grid, tolerance, max_iterations, info);
}

// --- Matrix-free multigrid entry points (opt-in, default OFF) --------------

FeaSolution fea_solve_mgcg_matfree(const VoxelGrid& grid, double youngs_modulus,
                                   double poisson,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   double tolerance, int max_iterations,
                                   CgInfo* info) {
  return solve_mgcg_matfree(grid, youngs_modulus, poisson, bcs, loads, tolerance,
                            max_iterations, info, nullptr, nullptr);
}

FeaSolution fea_solve_mgcg_matfree(const VoxelGrid& grid,
                                   const std::vector<double>& youngs_per_voxel,
                                   double poisson,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   double tolerance, int max_iterations,
                                   CgInfo* info,
                                   const std::vector<char>* active_mask,
                                   const FeaSolution* initial_guess) {
  return solve_mgcg_matfree(grid, 1.0, poisson, bcs, loads, tolerance,
                            max_iterations, info, &youngs_per_voxel, active_mask,
                            nullptr, initial_guess);
}

// E-01: the same solve with its settings passed in (fea.hpp SolverSettings). The
// settings are installed for this solve on this thread only and every global is
// left as it was, so nothing another caller set can reach in, and nothing this
// solve was told leaks out.
FeaSolution fea_solve_mgcg_matfree(const VoxelGrid& grid,
                                   const std::vector<double>& youngs_per_voxel,
                                   double poisson,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   double tolerance, int max_iterations,
                                   CgInfo* info,
                                   const std::vector<char>* active_mask,
                                   const FeaSolution* initial_guess,
                                   const SolverSettings& settings,
                                   SolverRunState* run) {
  const fea_detail::SolverSettingsScope scope(settings);
  const fea_detail::RunStateScope run_scope(run);
  return solve_mgcg_matfree(grid, 1.0, poisson, bcs, loads, tolerance,
                            max_iterations, info, &youngs_per_voxel, active_mask,
                            nullptr, initial_guess);
}

// Matrix-free CUBIC LATTICE solve (multiscale production wiring): the composite
// isotropic-or-cubic system of fea_solve_cg_lattice on the FULL matrix-free
// accelerator stack — multigrid-first (Galerkin coarse operators decomposed
// over the three reference blocks), exact matrix-free Jacobi-CG fallback with
// GenEO two-level deflation and Krylov recycling exactly as the scalar
// production solver runs them. Same solution within `tolerance` as the
// assembled path; a different iteration route, never a different answer (every
// preconditioner term is SPD and the stopping test is unchanged).
FeaSolution fea_solve_cg_lattice_matfree(
    const VoxelGrid& grid, const std::vector<double>& youngs_per_voxel,
    const std::vector<char>& lattice_mask, const std::vector<double>& lattice_c11,
    const std::vector<double>& lattice_c12, const std::vector<double>& lattice_c44,
    double poisson, const std::vector<DirichletBC>& bcs,
    const std::vector<NodalLoad>& loads, double tolerance, int max_iterations,
    CgInfo* info, const std::vector<char>* active_mask) {
  MfLatticeArrays lat;
  lat.mask = &lattice_mask;
  lat.c11 = &lattice_c11;
  lat.c12 = &lattice_c12;
  lat.c44 = &lattice_c44;
  return solve_mgcg_matfree(grid, 1.0, poisson, bcs, loads, tolerance,
                            max_iterations, info, &youngs_per_voxel, active_mask,
                            &lat);
}

std::size_t fea_mgcg_assembled_operator_nonzeros(
    const VoxelGrid& grid, double youngs_modulus, double poisson,
    const std::vector<DirichletBC>& bcs, const std::vector<NodalLoad>& loads) {
  return assembled_hierarchy_nonzeros(grid, youngs_modulus, poisson, bcs, loads,
                                      nullptr);
}

std::size_t fea_matfree_mgcg_assembled_operator_nonzeros(
    const VoxelGrid& grid, double youngs_modulus, double poisson,
    const std::vector<DirichletBC>& bcs, const std::vector<NodalLoad>& loads) {
  return matfree_hierarchy_nonzeros(grid, youngs_modulus, poisson, bcs, loads,
                                    nullptr);
}

}  // namespace topopt
