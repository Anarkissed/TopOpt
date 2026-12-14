# Calm surface: an incentive against lumps in the optimiser (plan)

Track: **calm surface** (side track, TOSurface). Asked by the maintainer 2026-11-29. Status: PLAN,
TOReview's comments folded in (11-29 18:49Z). APPROVED by the maintainer 11-29, with Auto and
Manual modes for engineers (section below).
Research: `agent-scratch/tosurface/calm-research.md` (desk research, DOIs checked; never committed).

## In plain English

**Which runs it acts on: all of them.** Your default runs (smooth surfaces off, what you ship
today), runs with smooth surfaces on, and Generative. All three use the same optimiser underneath,
so one change covers them all. You see it on your parts without waiting for the smooth-surface
switch to be turned on.

**What he sees.** The supports come out lumpy: bulges and dips a few millimetres across. They show
both on the default runs (where the file is also stair-stepped, then sanded by the finish) and with
smooth surfaces on (smooth, but still lumpy).

**Why.** The optimiser scores only two things: how stiff the part is and how much plastic it uses.
A bump that makes the part a hair stiffer, or costs nothing, stays. Nothing rewards a calm surface.
The shape is built from a grid of small rounded building blocks about 2.6-3.4 mm apart on the v4
stand, and it can wobble at that size.

**The fix.** Give the optimiser a small charge for surface area: every square millimetre of skin
costs a little. A lump adds skin without adding stiffness, so the optimiser flattens it. A real
support that carries load is worth more than its skin, so it stays. This is the standard method
in the research papers (since 1996). Typical charge: 1-3 % of the score.

**The trade.** A skin charge changes the shape, not only the skin: thin struts get slightly
thinner, very small holes may close or not form, and the part can come out a little weaker or
heavier for the same plastic level. For every setting we show pictures of his parts with the grams,
the certified strength margin, how many versions were accepted and the run time in each caption,
beside how lumpy it is. He picks the setting, or "not worth it".

**What does not change.** With the new setting unset, every file is byte for byte today's. Nothing
of this enters release 26. The shape that is checked for strength is still the exact shape that is
printed: the calming happens inside the optimiser, not as a sanding step after.

## Facts from the code (read 11-29)

- Every rung runs `plsm_optimize` (`minimize_plastic.cpp:2316`), switch on or off, and so does
  Generative (stage 6's hook lives in it). The design is a parametric level set
  `phi = sum alpha_i psi_i` updated by MMA (`plsm.cpp:316`):
  - switch UNSET (the default he ships): a Gaussian RBF basis, knots 2 voxels, support 4 voxels
    (`variant_*_alpha.meta` of the v4 stand runs; about 2.6 mm on the v4 stand at 96);
  - switch ON: a cubic B-spline basis, knots 2.58 voxels at 96 on the v4 stand (about 3.4 mm),
    2.00 at 64.
  So one term in `plsm.cpp` covers both paths and Generative. (Correction of my 11-29 note to
  TOReview: the density filter I named belongs to the SIMP trajectory, not to the shape he gets.)
- `plsm.hpp:26`: "There is no density filter, no Heaviside projection and no penalty continuation:
  the smoothness is a property of the BASIS BANDWIDTH". No perimeter, curvature or slope term
  exists (stage 3 limit 3 names the slope penalty as not built).
- MMA (`plsm_mma_update`) divides `dc` by max|dc| on every call (`plsm_mma.hpp:76-83`). A penalty
  gradient is added to `dc` before the call. The volume constraint (`g0`, `dv`) is unchanged.
- Switch on: every `refit_every = 5` iterations the re-fit re-distances phi (clamped at +-6 voxels)
  and projects it back onto the basis (`plsm.cpp:1099-1146`); between re-fits MMA steepens phi:
  median slope 2.5-6 (`plsm.cpp:1091`). The default path has no re-fit at all, so its slope is
  whatever MMA leaves. Either way the term must not depend on phi's slope.
- Likely source of the 3-4 mm lumps (hypothesis): a coefficient pattern that alternates every knot
  survives the cubic B-spline at 1/3 amplitude, a wave of 2 knots, i.e. bumps of about one knot
  spacing. Nothing in the objective resists it.

## The method (option 1 of the research: perimeter penalty)

- Objective: `J = ln C + w S`, with C the compliance and S a dimensionless skin measure. A 1 %
  stiffness loss trades for 0.01/w units of S at every iteration, so the pull does not drift as C
  falls 2-5x over a run. For the stage 6 volume-minimisation hook: `ln V + w S`, its own weight.
- Skin measure: `S = (l / V*) sum over Active band voxels of h^3 delta_eps(d_v)`, with
  `d_v = phi_v / |grad phi_v|` (distance-normalised, so slope changes from MMA do not move it),
  phi and grad phi from the B-spline (analytic, `plsm_bspline3_d`), `eps = 1.5 h`, a C1 delta
  (cosine). `l` = knot spacing in mm (aims at the knot-scale artefact; part size cancels because the
  grid is sized to the part). `V*` = the target volume.
- Gradient: `dS/dalpha_i = (l/V*) sum_v h^3 delta'_eps(d_v) [psi_i - d_v n_v . grad psi_i] / |grad phi_v|`,
  on `Psi`'s sparsity pattern; cost of the order of the existing `Psi^T` sensitivity pass, no solve.
  grad psi is analytic for both bases (`plsm_bspline3_d`; the Gaussian's derivative is one line).
- Generative (the stage 6 hook, volume as the objective): `ln V + w S` with the same S.
- Mask: Active voxels only. Frozen bodies, Keep regions, drawn faces and design-box faces get no push.
- Deterministic: the same fixed-order reductions as the existing passes (same bytes at 1 and 6
  threads).
- Setting: the job's `plsm.calm` block (below); `TOPOPT_CALM=<w>` also, for the sweep. Absent or
  off = not computed at all (same bytes).

**Held in reserve (only if option 1 leaves lumps or costs too much stiffness):**
- Option 2, a bending penalty on the coefficients (second differences on the knot lattice, banded
  to the surface). Far more selective for 3-4 mm lumps (cost grows as 1/wavelength^4 against
  1/wavelength^2), but derived here, not from a paper, and it can make MMA oscillate.
- A smoothing re-fit (`mu D^T D` in the re-fit's normal equations in place of `ridge = 1e-6`), the
  right fix if step A shows the lumps come from the re-fit rather than MMA.
- Rejected: smoothing the gradient (changes the path, not the result), thickness constraints
  (a lump on a thick member breaks no thickness bound), Willmore/fairness flows (fourth
  derivatives, singular in level-set form).

## Auto and Manual (the maintainer, 11-29: "a manual setting for engineers to define in the app")

In plain English: one row in the app, **Calm surface**, with three choices.
- **Off**: no charge; every file as today. What a job gets when it says nothing.
- **Auto**: the app chooses. The strength is the one he picks from the pictures in step F; the bump
  size is the shape's own building-block spacing for this part at this resolution. Nothing to set.
- **Manual**: the engineer sets two numbers.
  - **Strength, %** (0-20): how strongly it prefers a calm surface over the last bit of stiffness.
    0 is the same as Off; the research papers use 1-3 %. Step D shows what each value costs.
  - **Bump size, mm**: the smallest bump it should smooth out. It starts at Auto's value for the part.

Engine (mine):
- Job keys inside `"plsm"`: `"calm": {"mode": "off" | "manual", "strength_pct": x,
  "bump_mm": y}`. `strength_pct` (0-200) is required with `manual`; `bump_mm` is optional there
  (absent = the knot spacing, which follows the grid: 3.41 mm on the v4 stand at 96); both are
  refused with `off`. Release 27 (TOReview 11-30 12:37Z): the key refuses `auto`; the experimental
  Auto stays behind `TOPOPT_CALM=auto` only. Unknown keys are refused
  (`reject_unknown_keys`). The block absent = off.
- `PlsmOptions::calm_weight` (w = strength_pct / 100) and `calm_length_mm` (l; 0 = the knot spacing).
  Auto resolves to `kCalmAutoWeight` and l = 0. Until step F sets `kCalmAutoWeight`, a job asking for
  `auto` is refused with a plain message, so no provisional number reaches a part.
- The run report states the mode, w and l used (one line), so an engineer sees what Auto chose.

App (Swift: `RemoteRunner.swift` writes the `plsm` block; the settings view; #362's files, routed by
TOReview): the row "Calm surface" Off / Auto / Manual; Manual opens two lines, "Strength" (%) and
"Bump size" (mm). Captions of five words or fewer, the detail in an (i). Auto is offered once step F
fixes its number.

## His ruling, 11-29 (after the true-Auto research)

In his words: "stick with percentages for now with an (i) that explains in a table or something
that 'on a part this big, this percentage removed this size bumps'. At least until we have
confirmed things from a larger pool of test models."

- **Manual stays "Strength, %".** The research (`calm-auto-research.md`) shows 1-3 % calms bumps of
  about 0.1 mm only; the useful range is about 10-100 %. The range in the job schema is 0-200 from 11-30
  (TOReview 12:37Z): the range he has run (the v4 stand at 96: 100, 150 and 200 %).
- **The (i) holds a measured table:** part, its size, strength %, the bump size it removed (mm),
  and the grams and certified margin against Off. Measured on a POOL of test parts (TOReview's
  baseline: the v4 stand, stand128, Top Motor Mount, base, carriage, the two pillows, pressing,
  pressing box), at low resolution, switch unset (his default), then the v4 stand and Top Motor
  Mount at full size.
- **Auto stays the plan's:** the strength he picks from the pictures (step F). The self-adjusting
  Auto of the research (the bump size from the part's own member thickness and the printer's line
  width) waits for the pool to confirm it. Its two readings (beta, eta) are logged in every
  measuring run (`TOPOPT_CALM_LOG`), so the pool tests it at no extra cost.
- "Bump size removed" is measured, not predicted: the lump gauge at several patch sizes, Off
  against each strength, and the tightest inside rounding on the optimised surface.

## Steps and marks

| | step | mark |
|---|---|---|
Every line names its stand. "v4" = baseline/standv4 (his latest stand); "stand128" only for the
same-bytes checks, for continuity with the recorded hashes.

| | step | mark |
|---|---|---|
| A | Baseline lump gauge, no code (stage 3's `measure_area.py`: the share of 3 mm patches over 0.05 mm from a smooth fit), on the files he looked at: the v4 stand Generative runs `agent-scratch/toreview/opt24/gen3_standv4_off` and `gen6_standv4_on` (read in place), plus the v4 stand at 96 off and on (`runs/standv4-V96off`, `-V96on`) and Top Motor Mount at 96 off and on | numbers and pictures recorded |
| B | Write the term and its gradient in `plsm.cpp` (both bases); one unit check in `test_plsm`: the gradient against finite differences, Gaussian and B-spline | FD agreement within 1e-4 relative |
| C | Same bytes with `TOPOPT_CALM` unset: the stand128 at 64 and Top Motor Mount at 32, switch unset and on, 1 thread | all files the same bytes |
| D | Sweep w in {0, 0.01, 0.03, 0.1} at low resolution: the v4 stand at 64 and Top Motor Mount at 32, switch unset and on, 1 thread, outside the lock | per w: lump gauge, grams, certified margin (`margin_effective`, after the infill knockdown, not the VARIANT line's raw margin), accepted versions, wall time; pictures side by side with these in the captions |
| E | The best w (a second only if D is close) at the reference resolutions: the v4 stand at 96 and Top Motor Mount at 96, switch unset and on, in the lock; and one Generative run of the v4 stand as TOReview runs it | the same table and captioned pictures; 1 thread = 6 threads at the chosen w |
| F | Pictures and numbers to him; he picks Auto's strength (or "not worth it") | his decision; `kCalmAutoWeight` set |
| G | The job keys (`plsm.calm`, Off / Auto / Manual) with the schema checks, written with B; the app row by #362 after F | a Manual job with strength 0 is the same bytes as Off; a bad key is refused |

Done = lumps visibly gone on both parts at a stiffness cost he accepts, the same bytes with the
setting off, and a plain-English report with pictures.

## Cost (the whole path)

- Code: B is about 40-60 lines plus one test, one session.
- Machine: A none (files on disk); C about 20 min; D 16 runs (4 settings x 2 parts x 2 switch
  arms) of about 2-5 min each, about 1.5 h with the memory gate; E 4 runs of 50-75 min each plus
  one Generative run, 4-6 h of lock time, queued behind other agents' lock work.
- Elapsed: one to two days, most of it waiting for the lock in E.

## Risks

- Too narrow a smoothing band (eps) gives a noisy push that locks the surface to the voxel grid.
  eps = 1.5 voxels and the FD check guard it.
- Thin load paths get thinner; in the volume-minimisation hook (stage 6) area and volume both
  push to shrink. The existing load-path check and the strength certificate still gate every
  version.
- The weight scale (`l` = knot spacing) acts slightly less on very large parts at a fixed grid
  size. Acceptable; measured in D and E.
- The lumps may come from the re-fit, not MMA. Then the smoothing re-fit (reserve) is the fix;
  A plus one look at alpha's knot-to-knot sign pattern tells which.

## Not in this track

- The flip of `TOPOPT_SURFACE` and anything in release 26 (unset = the same bytes is the mark).
- The finished-file margin gap on v4 (TOReview's, stage 2 ground).
