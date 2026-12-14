// plsm.hpp — THE PARAMETRIC LEVEL-SET OPTIMISER, on the production path.
//
// Task 2026-08-10-plsm-production. PR 324 measured that a parametric level set
// started from a plain array of holes, with SIMP nowhere in the pipeline, beats
// his shipped SIMP rung 0.68 on all three of the numbers that gate a run:
//
//     margin 3391.74 against 3254.34 (+4.2%), peak vM -4%, mass 463.0 g
//     against 543.7 g (-15%), ACCEPTED
//
// This header is that optimiser, as something `minimize_plastic` can call in
// place of `simp_optimize`. Everything downstream of it — the ladder, the
// certification, `achieved_vf`, the frozen/protect masks, the clearances, the
// design box, the lattice pass — reads a DENSITY PER VOXEL and gets exactly
// that; see the audit in the task handoff's S1(e).
//
// ★ DEFAULT OFF, AND SIMP'S DEFAULT PATH IS BYTE-IDENTICAL. `PlsmOptions::mode`
// is Off unless a job says otherwise, `minimize_plastic` branches on it and on
// nothing else, and R1 is verified by a stash-rebuild checksum rather than by
// construction (evidence/2026-08-10-plsm-production/r1_byte_identity).
//
// ── WHAT IS DIFFERENT FROM `simp_optimize`, IN ONE PARAGRAPH ────────────────
//
// The design variable is not a density per voxel. It is a vector of RBF
// coefficients alpha, and the voxel field is a VALUE of the analytic function
// phi(x) = sum_i alpha_i psi_i(x) (plsm_basis.hpp) through the ersatz
// rho = rho_min + (1 - rho_min) H_eta(-phi). There is no density filter, no
// Heaviside projection and no penalty continuation: the smoothness is a property
// of the BASIS BANDWIDTH — the knot spacing — rather than a rule policed
// afterwards. There is also no Hamilton-Jacobi advection and no reinitialisation
// (PR 324 §6): the coefficient step IS the motion.

#ifndef TOPOPT_PLSM_HPP_
#define TOPOPT_PLSM_HPP_

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/plsm_basis.hpp"
#include "topopt/plsm_topology.hpp"
#include "topopt/simp.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

// Off is the DEFAULT and is the entire existing world: `minimize_plastic` calls
// `simp_optimize` and not one line of this file executes.
enum class PlsmMode { Off, Parametric };

// ── ★ THE ERSATZ DENSITY: WHAT `rho_e` IS A FUNCTION OF ─────────────────────
//
// `VolumeFraction` is the production default and PR 327 is why: the shipped
// `--plsm` gradient — `DH_eta(phi)*|grad phi|` projected by `Psi^T` against a
// centre-sampled `H_eta` density — was measured WRONG BY UP TO 23%, flat across
// two decades of step size, in every level-set arm since PR 322 and in this
// optimiser. See plsm_frac.hpp for the derivation and the finite differences.
//
// `Heaviside` is PR 324/325/326's density, kept reachable so the change is an
// A/B on this path rather than a rewrite with nothing to compare against. It is
// no longer the default and no shipped job selects it.
enum class PlsmErsatz { Heaviside, VolumeFraction };

// ── ★★ THE COMPLIANCE SENSITIVITY'S WEIGHT ──────────────────────────────────
//
// The MEASURE says where the boundary moves; the WEIGHT says what that costs.
// They are separate choices and until 2026-08-13 only the measure had ever been
// verified.
//
// `Continuum` is the classical shape derivative's: the strain-energy density
// `q E0`, correct when material appears across the interface as a 0 -> 1 jump —
// which is the continuum picture and also the DISCRETE one when the stiffness
// law is LINEAR. GridapTopOpt's is (E = rho E0, p = 1). It is what PR 324/325/
// 326/327 and the shipped `--plsm` mode all ran.
//
// ★★ `Discrete` is the derivative of the stiffness law PRODUCTION ACTUALLY RUNS,
// which is SIMP at p = 3. R2 finite-differenced both against the same solves on
// the same design: the continuum weight reads +56.0% and +45.0% on two random
// directions, FLAT to five digits across a factor of ten in step size; the
// discrete weight reads −0.31% and +0.97%. Flatness is what makes it a gradient
// error and not noise. `Discrete` is therefore the default.
//
// ★ SINGLE COEFFICIENTS DO NOT SEPARATE THEM (6-7% against 1.5-1.8%), which is
// the same trap the sub-cell-psi ablation fell into: only a general direction,
// where many knots combine across the band, shows it.
enum class PlsmSensWeight { Continuum, Discrete };

// What a margin probe found on a candidate design. Returned by the driver's
// certification callback (`PlsmOptions::margin_probe`) so the optimiser can
// track the CERTIFIED margin without learning what a material, a build
// direction or a knockdown posture is.
struct PlsmMarginProbe {
  double margin = 0.0;        // the worst-case margin, as certified
  // TO rebuild stage 1 (ledger P-15): the same margin read WITHOUT the voxels a
  // load or an anchor sits on. Those voxels are frozen, so when one of them sets
  // the certified margin it never moves and the stop rule sees a plateau from the
  // first probe. 0 = not supplied: the rule watches `margin`, as before.
  double design_margin = 0.0;
  bool load_path_ok = false;  // ★ a severed design measures ~zero stress and
                              //   therefore an enormous, meaningless margin
  bool non_convergent = false;  // the certification solve did not converge
  double wall_s = 0.0;          // what this probe cost, measured by the driver
  // TO stage 7 step 8b (his ruling 12-09: the run's own "about" strength read about 3x the full check): the SAME
  // analysis read as the full check reads it, the gated `margin_effective` (the worst case with the job's infill
  // knockdown, f^1.5, and under the width-aware posture its wall rescue). `margin` is the raw worst case, with no
  // infill knockdown (at 50 % infill 0.5^1.5 = 0.354 of it is left out, hence about 2.8x); it stays what the stop
  // rule watches, so no decision of the run moves. For showing only. -1 = not supplied by the driver.
  double effective = -1.0;
};

// ── THE KNOT LATTICE, PER AXIS, DERIVED FROM THE GRID ───────────────────────
//
// ★ R4 — NEVER FROM A MINIMUM. His grid is 128 x 31 x 118, a 4:1 slab. PR 323
// lost a day because GridapTopOpt's alpha rule read `minimum(el_size)` and sized
// a regularity length for a 31³ mesh; PR 324 reproduced the same trap
// deliberately (`--knots-min`) and measured that it is an ACCIDENT of this part
// that the thin axis happened to give a usable spacing — on a 128 x 8 x 118 slab
// it gives 1 and blows the coefficient count past the voxel count.
//
// So the rule below takes NO minimum and NO maximum over the axes: the spacing
// is the SAME NUMBER OF VOXELS on every axis, because the voxels are cubic and
// the thing being controlled is a LENGTH — the smallest structure the basis can
// express. `PlsmKnots` is three numbers throughout so a future anisotropic rule
// has somewhere to land without re-plumbing anything.
struct PlsmKnots {
  double dx = 0.0, dy = 0.0, dz = 0.0;  // VOXELS, per axis
};

// The production default: the knot spacing that ships, as a function of the
// grid. See the frontier in the task handoff's S2 for what it was chosen from
// and what the three columns cost at each point.
PlsmKnots plsm_knots_for_grid(const VoxelGrid& grid);

// ── STAGE 6: THE CONSTRAINT HOOK (stage-6-generative.md 4.7, TOReview 11-28) ──
// Called once per design iteration, after the state solve and the volume sum and
// before the sensitivities. Empty (the default) = today's loop, the same bytes.
struct PlsmHookInput {
  int iteration = 0;                          // the loop's `it`, 1-based
  const VoxelGrid* grid = nullptr;            // the solve grid
  const SimpParams* params = nullptr;         // as solved
  const std::vector<double>* fill = nullptr;  // `rho`: the very field the state solve used
  const std::vector<double>* alpha = nullptr;  // the RBF coefficients that made fill
  const DesignMask* mask = nullptr;           // the EFFECTIVE mask the volume sum reads
  // one entry per load case: each scenario when there are scenarios, else one
  std::vector<const FeaSolution*> u;          // the scenario's warm field, or the solve's
  std::vector<const std::vector<DirichletBC>*> bcs;
  std::vector<const std::vector<NodalLoad>*> loads;
  double volume = 0.0;                        // active_sum, the loop's own measure
  double volume_target = 0.0;                 // target_volume
  double compliance = 0.0;                    // the solve's compliance
};
struct PlsmHookOutput {
  bool minimise_volume = false;  // true: the objective is the volume (its sensitivity is
                                 // dv) and the loop's own volume constraint is dropped
  std::vector<double> g;         // m constraint values, feasible <= 0, each scaled to about 1
  // m vectors, one value per voxel of `fill`: d g_i / d fill_v (a derivative with respect
  // to the fill, like the volume's weight 1, so it is projected as dv is, unflipped).
  std::vector<std::vector<double>> dg_dfill;
  bool stop = false;             // this level has converged
  std::string stop_reason;       // copied to PlsmRunResult::stop_reason when `stop`
  // With minimise_volume: this iterate meets the hook's own constraints. The
  // lightest such iterate is the one that ships (plsm.cpp).
  bool feasible = false;
  // > 0: the volume the loop holds from this iteration on, in its own units (active_sum:
  // the summed fill of the active voxels; today's is volume_fraction x n_active). With
  // minimise_volume false this is today's stiffness loop with a target the hook lowers.
  double target_volume = 0.0;
};
using PlsmConstraintHook = std::function<PlsmHookOutput(const PlsmHookInput&)>;

// ── REMOVE ONLY (TRIAL, grow --carve-remove-only; his words 12-05: "each round can ONLY use the
// previous round's shape and can only remove mass from it, not add any to it", a round = one
// iteration) ──
// The limit one ladder carries from rung to rung: the last iteration's shape map on the sub-cell
// samples of the volume fraction (PlsmFracCache's layout, `cells` to check it) and at the cell
// centres. Empty before the first rung. plsm_optimize reads it at a rung's start and writes it at
// the rung's end.
struct PlsmRemoveOnly {
  std::vector<double> last_samples;
  std::vector<int> last_cells;
  std::vector<double> last_grid;
  int k = 0;
};

// THE STEP-END STATE (stage 7 step 15, resume after a stop). A carve step's whole optimiser state is
// made fresh by each plsm_optimize call (the MMA history, the weight ramp, the settle and probe
// counts) except two things the step before hands it: the design (the carve's rung<r>.fill.f64) and,
// with remove only, this limit. Saved at each step end and loaded before the next, a run stopped
// between steps carries on as it would have. File: "TOPOPT-RO 1\n", then k (int32), the three
// lengths (uint64), then last_samples (float64), last_cells (int32) and last_grid (float64), all
// little-endian. Load checks the header and the length; false with *error set when it cannot.
bool plsm_remove_only_save(const PlsmRemoveOnly& state, const std::string& path, std::string* error);
bool plsm_remove_only_load(PlsmRemoveOnly* state, const std::string& path, std::string* error);

struct PlsmOptions {
  PlsmMode mode = PlsmMode::Off;

  // The basis. "gaussian" is PR 324's Arm 2 configuration and the default;
  // "wendland" is the compactly-supported C² alternative.
  std::string basis = "gaussian";

  // Knot spacing, VOXELS, PER AXIS. All three zero (the default) means "derive
  // it from the grid with plsm_knots_for_grid" — the production rule. Setting
  // them is how the S2 frontier was measured and how a job overrides the rule.
  PlsmKnots knots;

  // Support radius as a multiple of the spacing, per axis: R_a = support * D_a.
  // PR 324 measured that below 2x the supports leave gaps and the CAD-face
  // population degrades past SIMP's; 2 is the floor and the default.
  double support = 2.0;

  // ── ★ THE ERSATZ, AND WHAT eta STILL MEANS AFTER IT ──────────────────────
  PlsmErsatz ersatz = PlsmErsatz::VolumeFraction;

  // Sub-cell samples PER AXIS for the volume fraction: `f_v` is counted over a
  // k x k x k lattice inside each ACTIVE cell. PR 327 §S1(a) swept k and
  // established 4 as sufficient — the fraction changes by less than the run-to-
  // run floor beyond it, and the cost is O(k^3). Ignored under `Heaviside`.
  int frac_samples = 4;

  // The quadrature bandwidth multiplier: eps_q = frac_eps_mult * |grad phi| *
  // h/k. 1.0 is the DERIVED value, not a tuned one — at exactly that width the
  // tent is a partition of unity along the normal (plsm_frac.hpp), so the
  // estimator is smooth in alpha by construction.
  double frac_eps_mult = 1.0;

  // ★ THE MOLLIFIED VALUE (the production default). The hard sample indicator is
  // replaced by the exact ANTIDERIVATIVE of the mollifier the SENSITIVITY uses,
  // so the value and the gradient are two facts about ONE function. PR 327
  // §4(c)(ii): sub-1% on the volume finite difference where the hard count read
  // +182%, and 1.3-5.2% on the COMPLIANCE where the hard count was
  // noise-dominated at every affordable step. The two agree on the volume they
  // measure to 0.037%, so it buys differentiability without moving the geometry.
  bool frac_mollified = true;

  // ★ ABLATIONS, both defaulting to the MEASURED choice rather than to the
  // theoretically tidy one. `frac_sens_exact = false` factors psi_i out at the
  // cell centre and projects with `Psi^T` (worth ~15 percentage points of
  // gradient accuracy on a general direction, and NOTHING on a single
  // coefficient). `frac_eps_l1` scales the bandwidth by |grad phi|_1, which
  // Engquist-Tornberg-Tsai prove is the convergent choice in 3D and which PR 327
  // §5 M5 measured as mixed-to-negative HERE (-2.32/+7.61% against -1.33/+3.18%
  // without it). They exist so both are PRICED rather than assumed.
  bool frac_sens_exact = true;
  bool frac_eps_l1 = false;

  // ★★ THE COMPLIANCE WEIGHT. `Discrete` is the default and R2 is why (see
  // PlsmSensWeight). `Continuum` reproduces PR 324-327's gradient exactly and
  // exists so the control arm can be the control.
  PlsmSensWeight sens_weight = PlsmSensWeight::Discrete;

  // The ersatz band half-width, VOXELS, for `PlsmErsatz::Heaviside`.
  //
  // ★ 2.0 -> 1.0 (task 2026-08-13-plsm-production-settings, item 1). Measured as
  // a MATCHED PAIR at the shipped volume convention, which is the pairing that
  // was asked for because eta sits inside the perimeter functional: n_cut 28,934
  // -> 27,887 (-3.6%), carved 11.6466 -> 9.1155 (-21.7%), CAD 0.4461 -> 0.4373,
  // and margins IDENTICAL TO THREE DIGITS (3252.3 against 3251.0).
  //
  // ★ THE MAGNITUDE SUPERSEDES AN EARLIER CLAIM. -11.7% on internal surface was
  // measured at rung 0.68 on the probe path; at the shipped volume it is -3.6%.
  // Direction confirmed, magnitude a third of the earlier number.
  //
  // ★ AND UNDER `VolumeFraction` eta IS OUT OF THE DENSITY ENTIRELY. What still
  // reads it is listed at `PlsmRunResult::eta_voxels`.
  double eta_voxels = 1.0;

  // The seed fit / re-fit: Tikhonov ridge, the clamp on the target distance
  // (only the zero set carries geometry), and the CG budget.
  double ridge = 1e-6;
  double clamp_voxels = 6.0;
  int fit_cg_iterations = 2000;

  // The MMA step. `move` multiplies the DERIVED move limit (PR 324: the limit is
  // a LENGTH, gamma * hj_steps * h of interface motion, divided by how far a unit
  // coefficient move carries phi) — so 1.0 means "one voxel-arm step's worth".
  // `bound` sizes the coefficient box at +-bound x the largest seed coefficient.
  double move = 1.0;
  double bound = 4.0;
  double gamma = 0.1;
  int step_substeps = 24;

  // ── THE GENTLE STEP (stage 7, the smooth carve, stage 1; trial f4d8fc01) ──────
  // MMA's asymptotes start `mma_asymptote_boxes` move boxes from each coefficient and stay
  // within 0.5 .. 10 x that many boxes (plsm_mma_update's `asy_box`), so a step is sized by
  // how strongly the part wants it. 0 = today's step (asymptotes 0.5 of the coefficient range
  // away, about 680 mm on the v4 stand against a box of about 3 mm, so about 95 % of the skin
  // knots move a whole box every step), with today's expressions as written: the same bytes.
  // In move boxes, so it does not depend on the part. The trial value is 4. The normal
  // level-set step only: a run with a constraint hook (stage 6, Generative) keeps today's step
  // (plsm_mma_update_m is untouched; that is a later item for his call). Job key
  // "plsm.mma_asymptote_boxes".
  double mma_asymptote_boxes = 0.0;
  // How near MMA's own rule may pull the near asymptotes (mma_asymptote_boxes > 0), in move boxes: MMA moves a
  // knot's asymptotes in (x 0.7 a round) while its move keeps changing direction, which is what damps a knot
  // that flips back and forth; they stop at this distance. 0.5 = as merged (the same bytes). A careful step with
  // the calm surface off takes 0.02 (to_carve.inc carve_step_end): Svanberg's own ratio, the nearest 0.01 of the
  // range against a move of 0.5 of it (at 0.5 a flipping knot still moves about a quarter box every round, and
  // a careful step that must stop when the skin is still never does). In move boxes, so it does not depend on
  // the part. More than 0.
  double mma_asymptote_floor = 0.5;

  // ── THE SLOW WEIGHT RAMP (stage 7, stage 1; trial 489b3350 + its ship fix 2b2474e8) ──
  // Over a run's first `weight_ramp_steps` iterations the volume may not fall below a
  // straight line from the seed's own volume down to nothing, so the layout settles while
  // the weight comes down; iterates the ramp holds ABOVE the target ship only if no later
  // one reaches it. 0 = off, the same bytes. The trial value is 40. Off under a constraint
  // hook (stage 6). Job key "plsm.weight_ramp_steps".
  int weight_ramp_steps = 0;

  // ── SMOOTH THE PUSH (stage 7, the smooth carve, stage 4, placement P1) ─────────────
  // Before each step the push (the energy density the step reads at the skin, `raw_vel`)
  // is smoothed over this length by one solve of (I - L^2 Laplacian) v = push on the
  // design cubes, with every other cube held out (no flow across a drawn, kept or frozen
  // face), and v is handed on in its place. The shape is not blurred and no cost is put on
  // skin area: a ripple of wavelength w in the push is cut to 1 / (1 + (2 pi L / w)^2) of
  // itself (L = 4 mm: a 15 mm ripple to about a quarter, a 60 mm one to about 0.8). In mm,
  // floored at 2 cubes. 0 = off, the same bytes. The normal level-set step only: a run with
  // a constraint hook (stage 6, Generative) keeps today's push. Job key
  // "plsm.push_smooth_mm".
  double push_smooth_mm = 0.0;

  // Approximate re-initialisation: re-distance phi ON THE GRID and RE-PROJECT it
  // onto the basis every N iterations, so the design variable stays the
  // coefficients. 0 = never. PR 324's Arm 2 ran at 5 and its ablation measured
  // that this is what keeps |grad phi| near 1 and therefore keeps the volume
  // measure honest.
  int refit_every = 5;
  int reinit_sweeps = 2;

  // ── ★★ THE STOPPING RULE ──────────────────────────────────────────────────
  //
  // ★ `max_iterations = 60` WAS WRONG IN BOTH DIRECTIONS, AND BOTH WERE
  // MEASURED. At the shipped rung 60 is too FEW — production's own run of record
  // reports last-10 compliance spreads of 4.43 / 10.24 / 20.40% under a
  // 40-iteration cap. At the light rung MORE IS WORSE: both Stage A arms PEAK
  // and then FALL (control 2609 at it80 -> 2183 at it120, -16.3%; the penalty
  // arm 2385 at it60 -> 1931, -19.0%), and PR 327 measured the same shape at the
  // shipped rung — a margin peaking at iteration 80 and falling 19.4% by 120
  // while compliance was FLAT.
  //
  // ★★ SO A RAISED CAP IS NOT THE FIX. Stopping AT THE PEAK recovers 16-19%.
  //
  // ★ AND COMPLIANCE CANNOT FIND THAT PEAK. PR 326 measured one arm's margin
  // DOUBLE between iterations 40 and 60 while its compliance moved 2%. A
  // compliance-plateau stop is not an acceptable substitute here, so the rule
  // below watches the CERTIFIED MARGIN and the compliance plateau is demoted to
  // a floor that can only fire when no margin probe is attached.
  //
  // `margin_probe` is supplied by the DRIVER, not built here: certifying needs a
  // material, a build direction, a knockdown posture and an acceptance
  // threshold, none of which an optimiser should learn about. Null (the default
  // when nothing attaches one) leaves the historical compliance-plateau rule in
  // place, so this whole block is inert unless a caller opts in.
  // `warm` (may be null): the iteration's own solution for this density, a starting
  // iterate for the probe's solve. Passed only with TOPOPT_SURFACE on and no load
  // scenarios (TOReview's ruling 11-28, test P); null keeps the cold probe.
  std::function<PlsmMarginProbe(const std::vector<double>& density, const FeaSolution* warm)>
      margin_probe;

  // READ-ONLY: told each probe as it is taken (the round, within this call, and the probe as recorded),
  // so a caller can show the run's estimate while the step runs (stage 7 step 3: the carve's frames).
  // It cannot change the design or the rule. Null (the default) changes nothing.
  std::function<void(int iteration, const PlsmMarginProbe& probe)> on_margin_probe;
  // ── THE PREVIEW'S PROBE (stage 7 step 6; the plan's speed idea 4) ──
  // > 0: each probe on the cadence is an ESTIMATE, `margin_estimate`: the same reading as
  // `margin_probe`, its solve stopped at this tolerance and started from the round's own solution
  // (when the job has no load scenarios). The run's FIRST probe also takes the full probe; if the two
  // margins differ by more than `margin_estimate_band` of the full one (or either has no load path or
  // did not converge), the run goes back to the full probe, every 2 x `margin_probe_every` rounds.
  // Only with the settle stop on (settle_cubes > 0), where a probe neither stops the run nor picks
  // its shape: the run's own strength readings change, its shapes do not. 0 = off: today's probe.
  double margin_estimate_tol = 0.0;
  double margin_estimate_band = 0.10;
  // Diagnostic: the full probe beside EVERY estimate, both logged ("[probe] ... against the full
  // probe"); the estimate is still what the run records.
  bool margin_estimate_compare_all = false;
  // Set by the driver when margin_estimate_tol > 0; the same signature as margin_probe.
  std::function<PlsmMarginProbe(const std::vector<double>& density, const FeaSolution* warm)>
      margin_estimate;

  // ★ THE CADENCE, AND ITS COST. A probe is ONE tight cold certification solve.
  // On his part that is about the cost of an iteration, so probing every
  // iteration would DOUBLE the run. Every margin curve in this line of work was
  // sampled every 10 iterations and that sampling resolved the peak: the
  // control's neighbours at 70 and 90 read 3233 and 3273 against the peak's
  // 3276, so a 10-iteration grid locates it to within 1.3% of its own value.
  // 10 therefore costs about one solve per ten iterations — ~10% of a run — and
  // buys a peak located to a tenth of the span the endpoint was missing by.
  // 0 disables the rule.
  int margin_probe_every = 10;

  // How many CONSECUTIVE probes may fail to improve on the best margin before
  // the run stops. 3 probes at cadence 10 is a 30-iteration window — wide enough
  // that the control's 3233 / 3276 / 3273 / 3198 tail does not stop it early at
  // 70, and narrow enough to stop before the 19.4% fall completes.
  int margin_plateau_probes = 3;

  // The relative improvement that COUNTS as an improvement. Twenty consecutive
  // certified iterates of one converged tail spread 0.15% (sd 0.04%), so 0.5% is
  // comfortably above the reproduction floor and well below any real move.
  double margin_plateau_tol = 0.005;

  // ★ THE HARD CEILING, KEPT AS A BACKSTOP. 120, not 60: the peak is at
  // iteration 60-80 on every curve measured, and the plateau window needs 30
  // iterations past it to fire. A run that reaches this number stopped on the
  // ceiling and says so (`PlsmRunResult::stop_reason`).
  int max_iterations = 120;

  // ── SHAPE SETTLED (TRIAL, grow --carve-settle; his words 12-05: "Let's try settled shape") ──
  // > 0: every iteration the skin's move is measured: the volume between this iteration's analysed
  // shape and the last one's (the occupancy summed |f_now - f_before| over the design cells) over the
  // skin area (the occupancy's total variation, |grad f| by central differences over the design
  // cells), in cubes. The run stops once that stays under `settle_cubes` for `settle_rounds`
  // iterations in a row (counted only on iterates that may ship: after the weight ramp has reached
  // the target), and the LAST (settled) shape ships. The margin plateau no longer ends the run (the
  // probes still run; the peak is still recorded) and neither does the compliance plateau; the
  // ceiling is `max_iterations` (stop reason "iteration-ceiling"). A share of a cube, so it means
  // the same at any grid. 0 = off: nothing is measured, today's rule, the same bytes. The normal
  // level-set step only (off with a constraint hook).
  double settle_cubes = 0.0;
  int settle_rounds = 10;
  // NET MOVE (stage 7 step 5, Topology Optimization's preview rule; the plan's speed idea 2). 1 = the
  // move above, against the iteration before (today's rule, the same bytes). N > 1: the move is
  // measured against the shape N COUNTED iterations earlier instead (iterations the weight ramp
  // holds are neither counted nor kept), so a back-and-forth (the re-fit's jolt every few
  // iterations) cancels out and only real progress adds up. The first measure comes after N counted
  // iterations, so a step runs at least N + 1 of them. `settle_cubes` is then the limit on the NET
  // move over the N iterations (the preview: N = 10, 10 x the per-iteration limit, settle_rounds 1).
  // The shapes kept are the design cells' occupancy as float (N copies of the design cells).
  int settle_span = 1;
  // ★ A CAREFUL STEP WITH THE CALM SURFACE OFF (stage 7, the careful-settle study, 12-12/13; to_carve.inc
  // carve_step_end sets these for settled10 on plastic moves with the calm surface off; plsm.cpp careful_step):
  // `careful_rescale`: the skin's slope |grad phi| is held at one by rescaling every coefficient each round (phi
  // is linear in them, so the skin does not move) instead of the re-fit every `refit_every` rounds, whose fit
  // error moves the skin; a re-fit only as the backstop, once the skin's spread (its 10th and 90th percentile
  // slopes over the median) leaves `careful_spread` times the spread the last fit left, no sooner than
  // `refit_every` rounds after that fit. false: the re-fit as written (the same bytes).
  bool careful_rescale = false;
  double careful_spread = 1.5;
  // 10c's quiet count (stage 7 step 10c fix, the soft floor's) for this step too: the two moves measured across
  // a re-fit neither count as quiet nor break the quiet run. false: as written (the soft floor keeps its own).
  bool settle_skip_refit = false;

  // The seed topology. "holes" is PR 324's Arm 2 — a regular array of holes, no
  // SIMP anywhere. "inherit" seeds from SimpOptions::initial_design when the
  // driver has one (rung k+1 from rung k) and falls back to "holes" when it does
  // not, which is what makes the ladder's warm start work on this path.
  std::string seed = "inherit";
  double hole_period_voxels = 8.0;

  // ── S3: THE SOLVER WIN, ARMED ON THIS PATH BY DEFAULT ────────────────────
  // PR 324 measured 76% fewer solver steps and 59% less wall clock, on the same
  // design to seven significant figures, from LOOSENING the trajectory solve and
  // WARM STARTING it — and the two are MULTIPLICATIVE (4% and 44% alone). The
  // certification is a separate call at the production tolerance and is NOT
  // touched by either.
  double cg_tolerance_loose = 1e-4;  // 0 disables; else used for the trajectory
  bool warm_start = true;            // reuse the previous iterate's displacement

  // ── THE COARSE MAP KEPT (stage 7 step 10b; the plan's speed idea 10, his 12-09 "yes") ──────────────
  // On: the state solves of a step keep the solver's coarse map (fea.hpp MgMapKeeper) from one round to
  // the next instead of building it on every solve. It is built afresh at the step's first round (each
  // step, so a redo of one step starts exactly as the path's step did), when the shape has moved more than
  // `map_move_cubes` of a cube since the round it was built on (the settle stop's measure: the volume
  // between this round's shape and that one over the skin area, on the design cells), and every
  // `map_every` rounds. Every load scenario of a round solves on the round's map. On every solve the kept
  // map's coarse stiffness is made again for the solve exactly as a build makes it (only where cubes
  // changed), so every solve is the one a fresh map gives, byte for byte: on and off give the same run,
  // on sooner. The carve route turns it on (both processes); off (the
  // default) keeps nothing: every old route, the same bytes. A share of a cube and a count of rounds, so
  // they mean the same on any part and grid.
  bool map_reuse = false;
  double map_move_cubes = 0.25;
  int map_every = 10;

  // ── THE SOFT FLOOR (stage 7 step 10c; his 12-09 "yes"; Topology Optimization only, Off by default) ──
  // On (soft_floor_band_mm > 0): plastic near any face of the design box (soft_floor_box_min/max) buys
  // less stiffness for its volume, so it costs more. After the push smoothing, the push on a design cell
  // within the band of the nearest box face is multiplied by 1 / (1 + soft_floor_cost (1 - d / band)^2),
  // d the distance from the cell's centre to that face: up to 1 + cost times dearer on the face itself,
  // nothing from the band's inner edge. Not near kept parts: no discount within 2 mm of a kept cell, the
  // full one from 6 mm (a ramp between), so the joins into kept parts are as without it. Floor test (b)
  // (12-08, band 10 mm, cost 3) on the motor mount: floor contact 31 -> 2.8 cm2 at 0.5, strength up.
  // Off (0, the default): nothing is computed and nothing changes.
  double soft_floor_band_mm = 0.0;
  double soft_floor_cost = 3.0;
  Vec3 soft_floor_box_min{0.0, 0.0, 0.0};
  Vec3 soft_floor_box_max{0.0, 0.0, 0.0};

  int threads = 0;  // 0 = hardware concurrency

  // Stage 6 (stage-6-generative.md 4.7): see PlsmHookInput. Empty = today's loop.
  PlsmConstraintHook constraint_hook;

  // REMOVE ONLY (TRIAL; PlsmRemoveOnly above). Null = off, today's run. Set: the shape map
  // (phi, solid where negative) is held at or above the previous iteration's map, sample by
  // sample on the volume fraction's sub-cell lattice and at the cell centres: after the volume
  // offset, after every update and after every re-fit, phi = max(phi, the previous map). So no
  // iteration puts material where the one before had none; the shape can only shrink, from the
  // rung's start (the seed, or the last rung's last map) on. Kept parts and keep-outs are
  // stamped as always. The volume fraction ersatz only (refused otherwise).
  std::shared_ptr<PlsmRemoveOnly> remove_only;

  // TO rebuild stage 3: the print profile's line width, for a knot spacing stated
  // in line widths (ledger P-03). 0 = not supplied (0.45 mm is assumed).
  double line_width_mm = 0.0;

  // ── CALM SURFACE (the maintainer 11-29; stages/calm-surface.md) ──────────────
  // The objective becomes ln C + calm_weight * S (ln V + calm_weight * S when the
  // stage 6 hook minimises the volume): S is the skin within calm_length_mm of the
  // surface as a share of the target volume (plsm_calm_skin), so a lump that adds
  // skin and no stiffness is flattened. 0 = not computed at all: the same bytes.
  // calm_length_mm 0 = the knot spacing in mm. TOPOPT_CALM=<w> in the environment
  // sets the weight, for the measuring sweep.
  double calm_weight = 0.0;
  double calm_length_mm = 0.0;
  // AUTO (EXPERIMENTAL, the maintainer 11-29): w and a per-voxel bump size chosen from
  // the run itself (calm-auto-research.md section 6); calm_weight is then ignored.
  // TOPOPT_CALM=auto in the environment does the same.
  bool calm_auto = false;
};

// THE SOFT FLOOR'S BAND (stage 7 step 10c; the reviewer's rule, approved 12-09): a tenth of the design box's shortest
// side, never under 2 cubes (so it always reaches past the box's first cube layer); never a fixed length. The motor
// mount: 9.8 mm; the stand: 5.1 mm.
inline double soft_floor_band_for_box(const Vec3& box_min, const Vec3& box_max, double cube_mm) {
  const double side = std::min(std::min(box_max.x - box_min.x, box_max.y - box_min.y), box_max.z - box_min.z);
  return std::max(0.1 * side, 2.0 * cube_mm);
}

// The frozen-set signed distances the SMOOTH BOOLEAN is built from, plus the
// three population counts the load-path assertion checks.
//
// ★ THE FROZEN SET AS A SMOOTH BOOLEAN IS MANDATORY, NOT OPTIONAL, AND PR 324 §5
// IS WHY. An analytic phi cannot be discontinuous at the frozen-material
// boundary, so a fit leaks a handful of frozen voxels below the iso — 40 of
// 40,216 was enough — and `load_path_connected` then finds no route from the
// anchor to the load. EVERY fit was rejected, on the LOAD PATH and not on the
// margin. Stamping the mask back to hard 0/1 fixes the walk and costs most of
// the surface win (midpoint share 5.54% -> 51.31%). A level set does not need
// stamping: with solid = {phi < 0}, union is `min` and intersection is `max`, so
//
//     phi_eff = max( min(phi, phi_frozen_solid), -phi_frozen_void )
//
// is "what the optimiser chose, PLUS the frozen material, MINUS the frozen void"
// — exactly, smoothly, with no tags surviving into the result. It is also
// SELF-SECURING: a FrozenSolid voxel centre is at least half a voxel inside the
// frozen region, so phi_eff <= -0.5 voxels there BY CONSTRUCTION and the ersatz
// is H_eta(0.5 h) > 0.5 for any eta <= 2 voxels. `plsm_frozen_floor_occupancy`
// returns that floor so the guarantee is a MEASUREMENT, not a claim.
struct PlsmFrozenBoolean {
  std::vector<double> phi_solid;  // signed distance to the FrozenSolid set, VOXELS
  std::vector<double> phi_void;   // signed distance to the FrozenVoid  set, VOXELS
  std::size_t n_solid = 0;
  std::size_t n_void = 0;
  std::size_t n_active = 0;
  double spacing_mm = 0.0;   // the unit phi_solid / phi_void are measured in
};

// Build the two signed distances from an EFFECTIVE mask (the one
// `effective_design_mask` returns — Load/Fixture forced FrozenSolid, Empty
// normalised to FrozenVoid), so the boolean is built from the same set the run
// holds frozen and not from a second opinion about it.
PlsmFrozenBoolean plsm_build_frozen_boolean(const VoxelGrid& grid,
                                            const DesignMask& effective,
                                            int sweeps);

// The SMALLEST ersatz occupancy any FrozenSolid voxel can take under the smooth
// boolean, at this band width. > 0.5 is the load-path guarantee; the optimiser
// asserts it before its first solve and names the offending voxel count if it
// ever fails.
double plsm_frozen_floor_occupancy(const PlsmFrozenBoolean& fb, double eta_voxels);

// ── CALM SURFACE: THE SKIN MEASURE (stages/calm-surface.md) ─────────────────
// S = (l / vstar) * the sum, over voxels with in[v] != 0, of delta_eps(d_v), where
// d_v = phi_v / |grad phi_v| (central differences in mm: distance-normalised, so a
// steeper phi with the same zero set gives the same S) and the cosine delta is
// delta_eps(d) = (1 + cos(pi d / eps)) / (2 eps) for |d| < eps, else 0. l, eps and
// phi in mm, vstar in voxels (the target volume), so S is dimensionless: about the
// share of the target volume lying within l of the surface. A voxel on the grid's
// edge (a missing neighbour) does not count. When dS_dphi is given it receives
// dS/dphi_v (size n), accumulated in a fixed serial order: the same bytes at any
// thread count. `weight` (size n), when given, multiplies voxel v's term (Auto's
// r*(v) / r*); a voxel of weight 0 does not count.
double plsm_calm_skin(int nx, int ny, int nz, double h, const std::vector<double>& phi,
                      const std::vector<unsigned char>& in, double l, double vstar,
                      double eps, std::vector<double>* dS_dphi,
                      const std::vector<double>* weight = nullptr);

// ── THE CAREFUL STEP'S FILE: THE KEPT CELLS FROM THE DESIGN'S SKIN (stage 7, 12-13) ──
// The re-fit every refit_every rounds also set phi in the kept cells: the clamped distance
// from the skin (plsm_reinitialise, clamp_voxels). A careful step (careful_rescale) has no
// regular re-fit, so there phi drifts with the knots that carry the skin nearby, and only
// the file reads it (his stand at 64, step 2: a kept cell beside a screw column went
// +4.1 -> -0.22 mm and printed a lump on the column). This gives, per voxel, what that
// re-distance gives from the skin in the DESIGN voxels alone (design[v] != 0): `phi` (at the
// voxel centres) carried from the design voxels into every other voxel, each taking its
// nearest design voxel's value (breadth-first, six neighbours, index order), re-distanced
// (`sweeps` passes) and clamped at +-`clamp`. With no design voxel: phi re-distanced as is.
std::vector<double> plsm_design_skin_distance(const VoxelGrid& grid, const std::vector<char>& design,
                                              const std::vector<double>& phi, double clamp, int sweeps);

// ── the run ────────────────────────────────────────────────────────────────

struct PlsmRunResult {
  // Shaped exactly like `simp_optimize`'s result so the ladder driver needs no
  // second code path: `physical_density` is the ersatz on the grid (the field
  // every downstream instrument reads), `volume_fraction` is the achieved
  // continuous fraction over the ACTIVE set — simp's own basis — and `design` is
  // a copy of `physical_density` (an RBF coefficient has no voxel, so there is no
  // honest per-voxel "design variable" to report; the coefficients are below).
  SimpOptimizeResult optimization;

  // ★ THE ANALYTIC EXPORT. 685 KB against rho.f64's 3.75 MB on his part, and
  // re-evaluable at ANY resolution — the design itself rather than a sampling of
  // it. `plsm_evaluate(lattice, basis, alpha, ...)` reconstructs phi on any
  // lattice; `run_job` writes these as `<prefix>_<vf>_alpha.f64` / `.meta`.
  std::vector<double> alpha;
  PlsmKnotLattice lattice;
  PlsmBasisKind basis_kind = PlsmBasisKind::Gaussian;
  // REMOVE ONLY (PlsmOptions::remove_only): the shipped iterate's limited map on the sub-cell
  // samples (`limit_slot`: voxel -> cell slot or -1; `limit_k` samples per axis). The surface made
  // from `alpha` is max(alpha's phi, this map) (level_surface.cpp). Empty when off.
  std::vector<double> limit_samples;
  std::vector<int> limit_slot;
  int limit_k = 0;
  // ── ★ WHAT STILL READS eta, STATED RATHER THAN LEFT TO BE FOUND ───────────
  //
  // Under `PlsmErsatz::VolumeFraction` eta is OUT OF THE DENSITY PATH ENTIRELY.
  // These are the places it survives, each with what was done about it:
  //
  //   the PRINTED predicate `{occ > 0.5}` — eta-free ALREADY, as a set. `H` is
  //     monotone with `H(0) = 0.5` exactly, so `{H_eta(-phi) > 0.5} == {phi < 0}`
  //     for every eta; an eight-fold change in eta was measured to move the
  //     extracted triangle count by ZERO. Under the fraction it is `{f_v > 0.5}`,
  //     which is the same set to O(1/k^3). Unchanged, deliberately.
  //   the F>=1 ANALYTIC EXPORT's field VALUES — eta DOES move where marching
  //     cubes puts a vertex on a crossing edge. ★ This is the ONE place item 1's
  //     eta = 1 still acts once the density is a fraction, and it is where the
  //     surface numbers come from. Kept, and reported as its own axis.
  //   `plsm_frozen_floor_occupancy` — the load-path guarantee. ★ SUPERSEDED, not
  //     merely satisfied: under the fraction a FrozenSolid cell is STAMPED to
  //     1.0 by the mask, so the floor is exactly 1 and carries no eta. The
  //     eta-dependent form is still computed and still asserted, because it is
  //     what the `Heaviside` path rests on and R7 does not permit deleting it.
  //   the reinitialisation's reporting band — reporting only.
  //
  //   ★ AND NOT `eps_q`. The quadrature bandwidth is tied to the SAMPLE SPACING
  //     and shrinks like 1/k; eta is fixed in voxels and shrinks with nothing.
  //     plsm_frac.hpp answers that objection at length.
  double eta_voxels = 1.0;
  PlsmErsatz ersatz = PlsmErsatz::VolumeFraction;
  PlsmSensWeight sens_weight = PlsmSensWeight::Discrete;
  int frac_samples = 0;
  double spacing_mm = 0.0;

  // ── the fraction's own bookkeeping, COUNTED rather than bounded ───────────
  std::size_t frac_cut_cells = 0;    // ACTIVE cells with MIXED sample signs
  std::size_t frac_full_cells = 0;
  std::size_t frac_empty_cells = 0;
  double frac_sample_wall_s = 0.0;   // sub-cell sampling, whole run
  double frac_sens_wall_s = 0.0;     // the band + the scatter, whole run

  // ── ★ THE TOPOLOGY COUNTERS, ON EVERY RUN (plsm_topology.hpp) ────────────
  // The constraint that produced them does NOT ship; these do, because they cost
  // milliseconds and they made every other finding in this line of work legible.
  PlsmVoidTopology topology;

  // ── ★ THE STOPPING RULE'S OWN RECORD ─────────────────────────────────────
  // "compliance-plateau" | "margin-plateau" | "iteration-ceiling" |
  // "non-convergent" | "cancelled". A run that stopped on the ceiling must not
  // read like one that converged.
  std::string stop_reason = "iteration-ceiling";
  std::vector<int> margin_probe_iterations;
  std::vector<double> margin_probe_values;
  std::vector<char> margin_probe_load_path_ok;
  double margin_probe_wall_s = 0.0;  // what the cadence cost, measured
  int margin_peak_iteration = 0;     // 0 = no probe was ever accepted
  double margin_peak = 0.0;
  // SHAPE SETTLED (PlsmOptions::settle_cubes; empty / 0 when off): one record per iteration from the
  // second on: the volume between this iteration's shape and the last one's (mm^3), the skin area
  // (mm^2), their quotient (the mean move, mm), and the quiet count after it. settle_iteration = the
  // iteration the run settled on (0 = it did not: the ceiling, or a stop of another kind).
  std::vector<int> settle_iterations;
  std::vector<double> settle_symdiff_mm3, settle_skin_mm2, settle_move_mm;
  std::vector<int> settle_quiet;
  int settle_iteration = 0;

  // The frozen-set guarantee, measured on this run.
  double frozen_floor_occupancy = 0.0;
  std::size_t frozen_solid_voxels = 0;
  std::size_t frozen_void_voxels = 0;
  std::size_t active_voxels = 0;

  // Per-iteration trajectory (compliance, achieved fraction, CG iterations,
  // wall) — the same observability the SIMP path emits, so a PLSM run is
  // readable with the instruments that already exist.
  std::vector<double> history_compliance;
  std::vector<double> history_volume_fraction;
  std::vector<int> history_cg_iterations;
  std::vector<double> history_wall_s;
  int best_iteration = 0;
  double total_solve_wall_s = 0.0;
  double total_wall_s = 0.0;

  // Stage 6 DIAGNOSTIC (TOReview 11-28 21:59Z): one record per iteration in which the
  // constraint hook returned constraints; empty otherwise (no hook = no record).
  struct HookDiag {
    int iteration = 0;
    bool delegated = false;          // m = 1 went to plsm_mma_update (no lambda / y)
    std::vector<double> lambda, y;   // per constraint: [g0 when kept, then the hook's]
    double obj_scale = 0.0;          // max |objective gradient|; lambda * this = true multiplier
    int dual_iters = 0;
    double dual_proj_grad = 0.0;
    double move = 0.0;               // the move limit passed (fraction of the coefficient range)
    double asym_span_min = 0.0, asym_span_max = 0.0;  // min / max of upp - low after the step
    std::vector<double> dg_max;      // per constraint: max |d g / d coefficient| after the scatter
    double dobj_max = 0.0;           // the same for the objective's gradient (dv or dc)
    bool converged = true;           // PlsmMmaMInfo::converged (false: a stage hit its cap)
  };
  std::vector<HookDiag> hook_diag;

  // ── ★ THE RE-FIT, RECORDED (ledger P-11) ──────────────────────────────────
  // How many re-fits ran and how far the worst one moved the surface (max and RMS
  // over the ACTIVE cells the surface passes near, |dphi| / |grad phi|).
  int refits = 0;
  // A CAREFUL STEP with PlsmOptions::careful_rescale: how many rounds rescaled every coefficient to bring the
  // skin's median slope back to one (the skin does not move). 0 in every other run.
  int rescales = 0;
  double refit_move_max_mm = 0.0;
  double refit_move_rms_mm = 0.0;
  double refit_move_p90_mm = 0.0;
  // A CAREFUL STEP's end (settled10 on plastic moves; logged only): |grad phi| over the design cubes the skin of
  // the shipped shape passes through (10th percentile, median, 90th percentile) and how many cubes that is (0: not
  // measured). One is a true distance.
  int skin_slope_cubes = 0;
  double skin_slope_p10 = 0.0;
  double skin_slope_median = 0.0;
  double skin_slope_p90 = 0.0;

  // The calm-surface term as used (both 0 when it is off) and its skin measure S on
  // the first and the last iteration it was computed.
  double calm_weight = 0.0;
  double calm_length_mm = 0.0;
  double calm_skin_first = 0.0;
  double calm_skin_last = 0.0;
  // Auto (experimental): what it chose. calm_weight above is its last w; r* the bump
  // size, rmin the smallest r*(v) on a member (thin members are capped at 0.1 x their
  // thickness), beta and eta the smoothed readings; resolution_limited when r* hit the
  // knot spacing (smaller bumps need a finer grid).
  bool calm_auto = false;
  double calm_auto_rstar_mm = 0.0;
  double calm_auto_rmin_mm = 0.0;
  double calm_auto_beta = 0.0;
  double calm_auto_eta = 0.0;
  bool calm_auto_resolution_limited = false;
  // The end-of-run check (logged runs only): the tightest inside rounding on the
  // optimised surface (1st and 5th percentiles of -1/H, mm) and the knot-scale ripple (mm).
  double calm_check_inside_p1_mm = 0.0;
  double calm_check_inside_p5_mm = 0.0;
  double calm_check_ripple_mm = 0.0;
  // the first iteration whose iterate may ship with the calm term on (the full weight has
  // acted for 5 updates); 0 if it never did, and then the stop reason ends "+calm-not-reached"
  int calm_ship_from = 0;
};

// Optimise `alpha` under the volume constraint of `options.volume_fraction` over
// the ACTIVE voxels — the identical constraint `simp_optimize`'s mask-aware
// overload imposes, so a ladder rung means the same thing on both paths.
//
// Throws std::invalid_argument on the same argument errors as `simp_optimize`
// (bad params, mask size), plus a non-positive knot spacing or an unknown basis.
PlsmRunResult plsm_optimize(const VoxelGrid& grid, const SimpParams& params,
                            const std::vector<DirichletBC>& bcs,
                            const std::vector<NodalLoad>& loads,
                            const SimpOptions& options, const DesignMask& mask,
                            const PlsmOptions& plsm);

}  // namespace topopt

#endif  // TOPOPT_PLSM_HPP_
