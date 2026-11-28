# Stage 6: Generative, the lightest part that is strong enough

Status 2026-11-28: PLAN, for the reviewer and the maintainer. Nothing is built. No stage 6 code before the maintainer's yes. Author: TOGenerative, branch `claude/togenerative-stage6` (cut from the lead's tip `db8e33a1`). Ids like R-04 point at the ledger (`00-review.md`); "3b" at the research (`01-research.md`).

## In plain words, for the maintainer

**What you asked for.** Press once and get the lightest part that is still as strong as the margin you set, with a few versions to choose from. Your rule from 2026-11-21: if you pick 150 %, you get versions at 150, 175 and 200 %. If you pick 175 %, you get 175, 200 and 225 %. If you pick 200 %, you get 200, 225 and 250 %.

**How the app does it today.** It guesses, then checks. For each version it tries up to 6 quick designs at half the detail, then one full design, then checks the finished file. If the file misses the target it adds 25 % more plastic and tries again, up to two more times. That is up to 9 whole designs for one version and 27 for three. Three things make that bad:

- **It is slow.** Every try is a whole optimisation.
- **The quick tries can mislead.** On one part the margin read 1.85 at half detail and 1.07 at full detail. A quick try that "passes" can fail for real.
- **It overshoots.** A version that misses by 2 % gets 25 % more plastic: much heavier than it needs to be.

The other mode ("reduce") does something different. It tries four fixed weights, 68, 52, 38 and 26 % of the part, and stops at the first one that fails. The real lightest part can sit between two of those steps, and the mode never goes below 26 %.

**What I propose.** The optimiser watches the strength itself while it removes plastic, at every step. It stops when the strength reaches your margin. Then it checks the finished file. If that check misses by a little, the run carries on from where it is, a little more carefully. It never starts over, and it never adds 25 %. Version 2 starts from version 1, and version 3 from version 2, so the later versions are short runs. Your own number comes out first.

![Today's search and the new one](stage-6-pics/search-today-and-new.svg)

**What the numbers will mean.**

- **Run time.** Each step costs up to about twice what a step costs today, because the optimiser does one extra calculation per load scenario to learn where the stress comes from. That is the bad side. The good side is far fewer whole runs: one per version instead of up to nine. Whether that is faster overall is decided by measuring your parts, not by me guessing. The plan already says the faster solver (stage 5) is not optional, and this is one reason why.
- **Weight.** The goal is the same or lower printed grams than today, at the same certified margin, on every reference part. Lower is good. If any part comes out heavier, the stage does not pass.
- **Margin.** You will never be shown a version below its target. That uses stage 2's rule: the screen shows the lower of the optimiser's own check and the check on the file.

**What the big commercial tools do.** Autodesk Fusion's generative design offers the same goal: minimise mass while keeping a safety factor, with an optional limit on how far the part may move. In a published comparison it took 2.5 hours in the cloud and gave more than 100 designs in 8 groups. The variety came from different materials and different ways of making the part. So this plan matches what they do. Variety beyond your three margins is an idea for later, not part of this plan.

**The "how far it may move" limit (your yes of 2026-11-21).** It is optional and off by default. It is measured at the loaded face, for each scenario. It costs no extra calculation when it is read as the average movement along the push. Reading it at one particular spot costs one extra calculation.

**What it still cannot judge well (honest limits, carried over from stage 2).**

- A thin wall that carries load in bending reads too weak. At 2 cubes thick it reads a third of the real stress. The optimiser could lean on such walls. The stage 4 notice names them.
- For PA12 there is no published value for the strength reading. On your PA12 parts the margin still comes from the single hottest cube, and that number changes with the detail level. Your test rig settles it.
- Run time is unknown until it is measured.

**What I need from you.**

1. Yes or no on this plan.
2. Should "Reduce" and "Strengthen" become one search in the engine, "lightest strong part"? The app's buttons stay as they are until stage 9 (one button). I recommend yes: the new search can both add and remove plastic, so one search covers both.
3. "Finish fast, then keep going finer" (your idea of 11-26): I propose building it as a second half, 6b. It waits for smooth surfaces (stage 3) and the faster solver (stage 5), because it needs both. The search itself (6a) comes first.

---

## 1. Research (desk only; nothing measured)

### Sources and how much of each was read

| source | DOI | read | used for |
|---|---|---|---|
| Le, Norato, Bruns, Ha, Tortorelli 2010, Stress-based topology optimization for continua, SMO 41 | 10.1007/s00158-009-0440-y | sections 4 to 6 in full (p-norm choice, normalised measure eq. 9 and 10, regional measures); the rest through the 3b reading | the constraint and its normalisation |
| Holmberg, Torstenfelt, Klarbring 2013, Stress constrained topology optimization, SMO 48 | 10.1007/s00158-012-0880-7 | not re-read; 3b's reading (clusters by stress level, p = 8; stiffness first and stress fixed after "not sufficient") | clusters; why the bracket goes |
| da Silva, Beck, Sigmund 2019, Stress-constrained topology optimization considering uniform manufacturing uncertainties, CMAME 344 | 10.1016/j.cma.2018.10.020 | abstract, section 3 (local constraints by augmented Lagrangian, no aggregation), iteration counts, conclusions | the cost of local constraints (rejected option C) |
| Salazar de Troya, Tortorelli 2020, Three-dimensional adaptive mesh refinement in stress-constrained topology optimization, SMO | 10.1007/s00158-020-02618-z | abstract, section 5 (the 3D L-bracket) | a 3D mass-minimum with a p-norm (p = 8) stress penalty: 368 design iterations, 3,477,577 elements |
| Vlah, Žavbi, Vukašinović 2020, Evaluation of topology optimization and generative design tools as support for conceptual design, Proc. DESIGN 2020 | 10.1017/dsd.2020.165 | sections 4 to 7 and tables 1 and 2 | what commercial generative design does |
| Autodesk Fusion help, "Specify objectives" and "Design criteria" (help.autodesk.com, Fusion-GenerativeDesign) | none | search-result summary only; pages not opened | objectives: minimise mass with a safety factor, or maximise stiffness with a mass target; optional displacement limit |
| Papadopoulos, Farrell, Surowiec 2021, Computing multiple solutions of topology optimization problems, SIAM J. Sci. Comput. 43 (arXiv 2004.11797) | 10.1137/20M1326209 | sections 1 to 3.3 (read verbatim by a fetch reader); later sections only as that reader's summary | several outcomes by deflation (rejected option D) |
| Verbart, Langelaar, van Keulen 2017, A unified aggregation and relaxation approach for stress-constrained topology optimization, SMO 55 | 10.1007/s00158-016-1524-0 | abstract only | lower-bound aggregation: a later setting, not used |
| Krish 2011; Matejka 2018; Oh 2019 | 3b's register | 3b's reading | "generative" means several outcomes |
| Kreisselmeier, Steinhauser 1979 (the KS function) | 10.1016/S1474-6670(17)65584-8 | not read; recalled as a smooth maximum | named only |
| Picelli et al. 2018 (level set, stress); da Silva, Aage, Beck, Sigmund 2021 (3D, local constraints); Senhora et al. 2020; Giraldo-Londoño, Paulino 2021; Emmendoerfer, Fancello 2014 and 2016; Bruggi, Duysinx 2012; Wang et al. 2018 (diversity); Kennedy, Hicken 2015; Cai et al. 2014; Suresh, Takalloozadeh 2013; Allaire, Jouve 2008; Kambampati et al. 2020 | in the maintainer's request (TOGenerative-Group, 2026-11-28) | NOT READ (paywalled, or the open copy refused automated reading) | nothing in this plan rests on them; where they could change a choice, it is marked below |

### What the reading says, in short

- **Minimum mass under a stress limit is a solved formulation in 2D and has been shown in 3D.** Le 2010 lists the ingredients: a smallest size, a push to solid or void, a relaxed stress so that vanishing material shows no false peak, ONE aggregated stress (p-norm) per region, and a running normalisation that makes the aggregate track the true peak. Normalisation (eq. 10): c = σ_max / σ_PN from the previous iteration, damped when it oscillates. They "observed in all of [their] computations" no convergence trouble from it. Their stress-minimisation runs used about as many iterations as compliance runs. Salazar de Troya 2020 minimises mass in 3D with the same aggregate (p = 8) as a penalty: 368 iterations, with a primal and an adjoint solve each.
- **Aggregate or local?** Local constraints by augmented Lagrangian give exact local control with no p to tune. In 2D, da Silva 2019 needed 515, 897 and 1,222 design iterations, each with a solve and an adjoint. Aggregates are cheap: one adjoint per aggregate. Their cost is accuracy, which the normalisation and clustering (Holmberg 2013) recover. In 3D, da Silva 2021 handles hundreds of millions of local constraints, but it is not read; its cost could reopen this choice.
- **Stiffness first, strength after, is not enough** (Holmberg 2013, 3b). That is what today's bracket does.
- **Several outcomes.** Commercial tools (Vlah 2020): "minimize mass, Sf ≥ 1"; more than 100 designs in 8 groups; 2.5 hours. The variety comes from 4 materials × 4 ways of making the part, compared side by side by mass and stress. Deflation (Papadopoulos 2021) finds other local optima of the same problem by pushing away from the ones already found (distance: the L2 norm of the density difference). It was shown on 2D problems with Newton-type solvers; the paper also writes "there are more solutions that deflation did not find". Krish 2011: generate many, filter by limits, the designer picks.
- **On our optimiser.** The PLSM loop moves RBF coefficients through a fraction field on a fixed grid. Its sensitivities are per-voxel weights scattered to the coefficients (`plsm_frac_scatter`: compliance weight `wc`, volume weight `wv`, `plsm.cpp` about 880 to 905). A stress aggregate's sensitivity per voxel is exactly what the dead SIMP adjoint computes (`stress_aggregate_from_solution`, `simp.cpp` 3540 to 3690: a relaxed von Mises p-norm, one extra solve). So the density-style adjoint carries over to the level set unchanged: it becomes a third weight vector through the same scatter. The adjoint is a second right-hand side on the stiffness the loop already solves, so it suits the matrix-free multigrid. It needs no new solver, only one more solve per scenario per aggregate.

## 2. The method

### Recommended (A): minimum printed volume under a strength limit, inside the one optimiser run

For each version with target margin M (his number, then +0.25, then +0.50):

- **minimise** the solid volume of the design (today's volume measure and its sensitivity; printed grams from stage 2 are what is reported and judged; a printed-mass objective with a surface term is a later setting, since the surface term is stage 4b's perimeter bound).
- **subject to**, for each load scenario s and stress cluster k (k = 1 by default; Holmberg clusters as a setting):
  g_sk = c_sk · PN_sk / σ_lim − 1 ≤ 0, with σ_lim = (the material strength, cut for infill exactly as the stage 2 certificate cuts it) / M.
  PN_sk: the relaxed von Mises p-norm, P = 8 (Holmberg; Salazar de Troya; Le found 6 and 8 best), over the voxels the stage 1 stop rule watches (the design's own stress, not the voxels a load or an anchor sits on; ledger P-15). Where stage 2's size form applies, the stress inside the norm is read over the material length, a linear average, so the adjoint carries its transpose.
  c_sk: Le's normalisation with σ_max = stage 2's own reading on the loop's field. The loop aims at the number the certificate prints. Damped by one half when it oscillates.
- **optional movement limit** (his decision 3): d_s = F_s · u_s / |F_s| ≤ d_lim. This is the load-weighted movement of the loaded face along the push. It is the compliance divided by the load, so it needs no extra solve. A limit at one named point costs one extra solve per scenario and is a later setting.
- **update**: the m-constraint MMA built in stage 4a piece 2 (`plsm_mma_update_m`), m = scenarios × clusters (+ scenarios with the movement limit). Each g is scaled to about 1, the scale that update assumes.
- **start**: version 1 starts from the whole design space filled solid. That is today's "ceiling", already certified as the feasibility check, so the run starts strong enough and removes plastic. Version 2 starts from version 1 and version 3 from version 2, each tightening its limit.
- **accept**: when the constraints hold within 1 % and the volume has settled, the version is certified as today (the file check, shown-lower). If the certificate misses, σ_lim is cut by the miss ratio and the run continues from the current design, at most twice. Then the version is refused with the plain reason and the worst-stress site (`strengthen_cap_site`).
- **refuse early**: if the solid design space itself cannot reach M (today's ceiling rule, target over 0.95 × ceiling), say so in one line before any run.

Cost per design step: one primal solve and one adjoint solve per scenario (k = 1), against one solve today. The number of steps is unknown until measured.

### Rejected

- **(B) Keep today's bracket and only repair it** (R-01, R-03 to R-06). It is up to 27 optimisations per press. The half-detail answer is not the full-detail answer (R-04: PillowBlock 1.85 at res 48, 1.07 at res 96). A 2 % miss costs 25 % of the mass (R-05). It optimises stiffness and checks strength afterwards, which Holmberg 2013 found not sufficient. It stays as the switch-off path during the stage and as the comparison in the gate.
- **(C) Local stress constraints by augmented Lagrangian** (da Silva 2019; Senhora 2020; Emmendoerfer 2014). It gives the best local control, but 515 to 1,222 iterations in 2D in the one paper read, each with an adjoint solve, on a run that is already 65 to 77 % solving. If the unread 3D papers (da Silva 2021, Senhora 2020, PolyStress) show 3D iteration counts near the aggregate's, C comes back as one setting of the measurement.
- **(D) Variety by deflation or a diversity term** (Papadopoulos 2021; Wang 2018, unread). These are 2D, Newton-type or unread, and his three versions already come from his rule. Offered as a later idea: a fourth outcome with a different build direction or infill, the way the commercial tools vary their inputs.

### Settings to measure (the plan's open choice for stage 6, three settings or more, all reference parts)

(1) A with one cluster; (2) A with three clusters; (3) today's bracket; each at his three levels (150 / 175 / 200 %).

## 3. Today's code: keep, rewrite or throw out

| piece (file) | ledger | action | why |
|---|---|---|---|
| `strengthen_versions`, as a whole (`to_strengthen.inc` 266 to 759) | R-01, R-03 | keep as the switch-off path until the gate; then throw out | the baseline the gate compares against |
| its reference run on the drawn part (`as_drawn`) | | keep, move into the new driver | the "your drawing: N x, M g" information line |
| its ceiling (design space filled solid, certified; 0.95 rule) | | keep, move | feasibility check, and version 1's start |
| the half-resolution bracket (6 coarse runs) | R-04 | throw out | the coarse answer is not the fine answer |
| the first guess (target / solid margin)^(1/1.5) | R-06 | throw out | no guess: the run starts from the ceiling |
| the repair: ×max(1.25, ratio^(1/0.75)) and a rerun | R-05 | throw out | replaced by tightening and continuing from the current design |
| the ladder ×1.10, step-over 1.05 | | throw out | replaced by his +0.25 / +0.50 |
| `clean_strengthen_start` (loose pieces out before a warm start) | | keep | each version starts from the last |
| `resample_design` (coarse to fine) | | keep until stage 3, then use the function's own refinement | 6b |
| `strengthen_cap_site` (worst-stress site) | | keep | the "why it failed" line |
| the file check by re-analysis | R-07, R-08 | keep as is (stage 2's shown-lower) | one judge flips with stage 2 / 3, not here |
| `StrengthenReport`, `StrengthenVersionReport` (`report.hpp` from 443) | | rewrite as a new `GenerativeReport` (new header); the old structs go with the old path | the fields change: target, certified, shown, printed grams, movement per scenario, steps, solves, time |
| the fixed reduce ladder 68 / 52 / 38 / 26 % (`minimize_plastic.cpp`, `production.cpp` 814) | M-05 | with the switch on, reduce routes to the new search; the ladder goes in stage 10 | the answer can fall between rungs and never below 26 % |
| generative setup that can only ADD at three fixed weights (`loadcase.cpp` 718 to 720, 916 to 937) | L-04 | rewrite (owner's file; section 4) | the new search adds or removes |
| `stress_aggregate_from_solution`, `simp_stress_aggregate` (`simp.cpp` 3540 to 3720) | S-01 | port the maths into a new file; the old copy goes with SIMP in stage 10 | the adjoint G3 needs |
| `simp_optimize_stress` (`simp.cpp` 3890 onward) | S-01 | throw out (stage 10) | SIMP loop only |
| `plsm_mma_update_m` (stage 4a piece 2) | S-06 | reuse | m constraints |
| `gate_diagnosis.cpp` | | keep | explains a refusal in stage 2's terms |

## 4. Changes in files I do not own (described, not made)

1. **`to_stage_switch.hpp` (TOReview)**: add `TOPOPT_GENERATIVE`. Unset or `off`: today's bytes. `on`: the new search for `redesign = strengthen` and `reduce`. `on:k3`: three clusters (measuring only).
2. **`plsm.cpp` (TOSurface)**: an optional constraint hook in `PlsmOptions` (`plsm.hpp`), shared with stage 4's rules. Each iteration, after the solves, the hook gets the fraction field and the scenario solutions. It returns: the objective choice (compliance as today, or volume), m constraint values, and m per-voxel weight vectors. The loop scatters each weight vector with `plsm_frac_scatter`, as it does `wc` and `wv`, and calls `plsm_mma_update_m`. With no hook set, nothing changes and the bytes match today. Because the hook rides in `PlsmOptions`, `minimize_plastic.cpp` should not need a change; TOSurface to confirm.
3. **The solver (TOSolver)**: the adjoint is a second load on the same stiffness, through the call the loop already uses (`simp_compliance` with the adjoint right-hand side as nodal loads). To confirm: an extra call disturbs neither recycling nor warm-start state, nor the solver-settings value (E-01).
4. **`to_run.inc` dispatch (TOReview)**: one branch. With the switch on, `strengthen` and `reduce` call `generative_versions(...)` (new file) in place of `strengthen_versions` and the ladder.
5. **`loadcase.cpp` (stage 1 owner)**: with the switch on, no forced growth rungs for generative jobs (L-04).
6. **#362 (job and bridge)**: section 5.

## 5. Job contract changes for #362

| item | today | after |
|---|---|---|
| mode | `redesign = reduce` (ladder) or `strengthen` (bracket, design box only) | the same two values, both routed to the one search under the switch; stage 9 decides the single button |
| target margin | the safety margin key (`margin_stop`) | unchanged; the core derives +0.25 and +0.50 (his rule) |
| movement limit | none | NEW optional `max_movement_mm` (one value, applied to each scenario's loaded face); absent = off |
| per-version report | `strengthen` block | NEW `generative` block: target, certified and shown margin; printed and solid grams; movement per scenario; steps, solves, seconds; the version it started from; accepted, or refused with the plain reason and the worst-stress site |
| progress | `PROGRESS rung=<v> rungs=3 iter=<k> stage=strengthen step=<...>` | `stage=generative`, steps `ceiling`, `search`, `check`; `iter` never runs backwards within a version (today's rule) |
| streaming | each version streamed when certified | unchanged (R-07: a version is shown only after its file is checked) |

## 6. Build order (only after his yes), new files only, behind `TOPOPT_GENERATIVE`

New files: `core/include/topopt/stress_constraint.hpp` and `core/src/simp/stress_constraint.cpp` (aggregate, normalisation, adjoint right-hand side, movement; the S-01 maths ported); `core/include/topopt/generative.hpp` and `core/src/simp/generative.cpp` (versions, ceiling, warm starts, accept and tighten, report); `core/tests/unit/to_stage6_*.cpp`. CMake entries for them.

- **6a.1, now**: the stress constraint and its adjoint, standalone, checked on tiny shapes. Needs nothing from anyone.
- **6a.2, after the hook (section 4.2) and the dispatch (4.4)**: the driver and the three versions.
- **6a.3**: the movement limit.
- **6b, after stages 3 and 5 are released**: "finish fast, then keep going finer". The first result comes at the preview resolution (part and machine, `part_scale.hpp auto_resolution` plus stage 5's speed and memory figures). One button continues the same design at a finer grid, with the strength limit re-read there. Open choices, settled by measurement: the time budget for the first result; ×1.5 or ×2 per step; whether a finer pass may change the topology. Ledger: a new item, proposed id R-10.

Quick checks: tiny shapes only, under a minute and about 0.5 GB, one thread, builds `-j2`, the memory gate before each build. No reference-part runs until the heavy-job slot has room.

## 7. Tests that close the stage (kept few, by his preference)

Small, on my side:
- **U1**: on a 12 × 6 × 4 cantilever with two scenarios, the adjoint of the aggregate and of the movement agree with finite differences within 1e-4 relative.
- **U2**: on a tiny end-loaded beam, the search reaches the target margin within 2 % (certificate), lighter than today's bracket on the same beam.
- **U3**: switch unset, the same bytes as today (the 15 mm sample bracket, small resolution).

The gate (needs the heavy slot; all reference parts):
- **G1**: at his three levels, every accepted version is certified at or above its target, shown-lower. Printed grams are at or below today's bracket on every part.
- **G2**: time per press at or below today's strengthen on every part.
- **G3**: test K (the same job twice gives the same bytes) and test P (the same bytes at 1 and 6 threads) with the switch on.
- **G4**: a target the solid design space cannot reach is refused in one plain line, with no run.
- **G5**: stage 4's print checks (tests G, H, I) still hold on the versions.

## 8. What it depends on

- **Stage 2 (closed on a reduced basis; suite pending)**: the strength reading the constraint normalises to, the infill cut, printed grams, shown-lower. Limits carried over: A-06 (thin members in bending read low), A-08 (tight corners), PA12 with no material length (the one-voxel peak, which does not converge with resolution), and the strength side of infill (R-04 in stage 2's hand-over) still open.
- **Stage 3 (TOSurface)**: the constraint hook in `plsm.cpp` (the plan's "one loop with a pluggable objective and constraints"); later, the file check on the function's own surface, and 6b's refinement.
- **Stage 4**: the m-constraint update (built, not yet called from the loop); the hook shared with its rules; the load-path rule (4a piece 5) so that removing plastic cannot cut a path; the member notice for A-06. Stage 6's constraints and stage 4's rules run in the same update, so the order of landing in the hook is to be agreed.
- **Stage 5 (TOSolver)**: run time. The adjoint doubles the solves per step. The second-right-hand-side question in section 4.3.

## 9. Risks and open questions

- **Run time**: the main risk (plan section 6). Settled only by G2.
- **Normalisation oscillation**: Le reports none; damping is the remedy; to watch in U2.
- **Infeasible near frozen features**: a stress peak in drawn, protected material may not be fixable by the design. Today's ceiling rule refuses up front. A peak at a load or an anchor is outside the watched voxels (P-15) and is judged by the certificate.
- **The loop leaning on thin members (A-06)**: the stage 4 member notice names them. No floor in voxels without his word (the reviewer's ruling of 2026-11-28 08:23Z).
- **For the reviewer**: (a) one switch with the values above, or `on` only; (b) the hook shared with stage 4, and who lands it; (c) whether `reduce` routes to the search in 6a or waits for his answer to question 2.
