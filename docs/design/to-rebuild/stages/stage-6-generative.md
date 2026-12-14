# Stage 6: Generative, the lightest part that is strong enough

Status 2026-11-28: PLAN, for the reviewer and the maintainer, revised the same evening after the 15 fetched papers and the reviewer's A-06 question. Nothing is built. No stage 6 code before the maintainer's yes. Author: TOGenerative, branch `claude/togenerative-stage6` (cut from the lead's tip `db8e33a1`). Ids like R-04 point at the ledger (`00-review.md`); "3b" at the research (`01-research.md`).

## In plain words, for the maintainer

**What you asked for.** Press once and get the lightest part that is still as strong as the margin you set, with a few versions to choose from. Your rule from 2026-11-21: if you pick 150 %, you get versions at 150, 175 and 200 %. If you pick 175 %, you get 175, 200 and 225 %. If you pick 200 %, you get 200, 225 and 250 %.

**How the app does it today.** It guesses, then checks. For each version it tries up to 6 quick designs at half the detail, then one full design, then checks the finished file. If the file misses the target it adds 25 % more plastic and tries again, up to two more times. That is up to 9 whole designs for one version and 27 for three. Three things make that bad:

- **It is slow.** Every try is a whole optimisation.
- **The quick tries can mislead.** On one part the margin read 1.85 at half detail and 1.07 at full detail. A quick try that "passes" can fail for real.
- **It overshoots.** A version that misses by 2 % gets 25 % more plastic: much heavier than it needs to be.

The other mode ("reduce") does something different. It tries four fixed weights, 68, 52, 38 and 26 % of the part, and stops at the first one that fails. The real lightest part can sit between two of those steps, and the mode never goes below 26 %.

**What I propose.** The optimiser checks the strength at every step while it carves plastic away from a solid block. It stops at each strength level, finishes that version and checks the file. If the check falls a hair short, it adds a little and carries on. It never starts over, and it never adds 25 %.

**Your decisions of 2026-11-28 (evening), now in the plan.**

- **Heaviest first.** One carving path from the solid block. It stops first at the sturdiest version (for 150 %: 200 %), then carries on carving to 175 %, then to 150 %. Each version picks up where the last one stopped, and the carving only ever removes plastic.
- **Shapes first, then strengths.** The app first makes a few genuinely different SHAPES, each at the sturdiest level. You pick the shape you like. Then only that shape is carved on to the lighter levels. Shapes are the expensive part (each one is a full run from the solid block); strength levels are cheap (they carry on from a finished shape).
- **Still "same job, same answer".** Each shape gets a numbered recipe that is saved with it, such as a starting pattern or "keep away from shape 1". Running shape 2 again gives exactly shape 2. If two shapes come out nearly the same, the app says so in one line and shows one, never two copies.

![Today's search and the new one](stage-6-pics/search-today-and-new.svg)

**What the numbers will mean.**

- **Run time.** Each step costs up to about twice what a step costs today, because the optimiser does one extra calculation per load scenario to learn where the stress comes from. That is the bad side. The good side is far fewer whole runs: one per version instead of up to nine. Whether that is faster overall is decided by measuring your parts, not by me guessing. The plan already says the faster solver (stage 5) is not optional, and this is one reason why.
- **Weight.** The goal is the same or lower printed grams than today, at the same certified margin, on every reference part. Lower is good. If any part comes out heavier, the stage does not pass.
- **Margin.** You will never be shown a version below its target. That uses stage 2's rule: the screen shows the lower of the optimiser's own check and the check on the file.

**After reading the 15 papers you fetched (2026-11-28 evening).** The method stands, with two changes:

- **A steadier way to add up the stress.** The usual way of adding up the stress across the part gives a bigger number at finer detail, even when nothing real has changed. A 2015 paper gives a form that settles to the same number at any detail level. I switch to it. That matters for "keep going finer", where the detail changes in the middle of a run.
- **The main rival method stays in the race.** One rival checks every little cube separately, with no adding up. I had set it aside as too slow. The papers show each step costs the same as mine. It only takes more steps: about 500 to 700 in the large 3D cases, against about 200 to 900 for my kind in 2D. So it becomes the second method measured on your parts, and the numbers decide.

The papers also confirm the danger with thin walls (next section of the technical part) and that nobody has a cheap trick for very different-looking designs. Variety stays your three margins.

**A change you approved (2026-11-28 late evening: "Yes, go with the simpler version").** Tonight's tests showed that the strength-driven search is not ready: on a small test beam it kept far more plastic than today's method. So the first version keeps today's proven optimiser and finds the weight in one run per version; the strength-driven search stays switched off as the next improvement. Section 2b explains it in plain words: what you get, what it gives up, and how it is measured against today.

**What the big commercial tools do.** Autodesk Fusion's generative design offers the same goal: minimise mass while keeping a safety factor, with an optional limit on how far the part may move. In a published comparison it took 2.5 hours in the cloud and gave more than 100 designs in 8 groups. The variety came from different materials and different ways of making the part. So this plan matches what they do. Variety beyond your three margins is an idea for later, not part of this plan.

**The "how far it may move" limit (your yes of 2026-11-21).** It is optional and off by default. It is measured at the loaded face, for each scenario. It costs no extra calculation when it is read as the average movement along the push. Reading it at one particular spot costs one extra calculation.

**What it still cannot judge well (honest limits, carried over from stage 2).**

- A thin wall that carries load in bending reads too weak. At 2 cubes thick it reads a third of the real stress. The optimiser could lean on such walls. The stage 4 notice names them.
- For PA12 there is no published value for the strength reading. On your PA12 parts the margin still comes from the single hottest cube, and that number changes with the detail level. Your test rig settles it.
- Run time is unknown until it is measured.
- *Added 2026-11-29 (TOReview, measured on tiny shapes).* Strength does not always rise with weight from one optimiser step to the next: two designs can differ in shape, not only in weight. Each version ships the lightest design that passed the strength check, so a version can come out up to about 6 % stronger than its level while also being lighter (the plate, level 1.75: 1.85 at 29.8 % against the 1.76 at 30.8 % it ended on). The tests accept this when either the shipped design or the one the level ended on is within 5 % of the level.
- *Added 2026-11-29 (TOReview, the tiny test job).* The search reacts to very small differences. The strength checks moved to a solver that needs far less memory, which changed the strength scale only in the 5th digit. The tiny test job's checked margin still went from 3.33 to 2.74, at the same share of the space (12.35 %; 2.32 g against 2.30 g). Both pass. The search's own reading only steers it; the final check on the file is the judge.

**What I need from you.**

1. Yes or no on this plan. **Answered 2026-11-28 ~20:25Z: "Yes, approve".** Questions 2 to 4 stay open; they block nothing yet.
2. Should "Reduce" and "Strengthen" become one search in the engine, "lightest strong part"? The app's buttons stay as they are until stage 9 (one button). I recommend yes: the new search can both add and remove plastic, so one search covers both.
3. "Finish fast, then keep going finer" (your idea of 11-26): I propose building it as a second half, 6b. It waits for smooth surfaces (stage 3) and the faster solver (stage 5), because it needs both. The search itself (6a) comes first.
4. The "pick a shape, then carry on" screen is app work for #362. The plan puts it in stage 9 (one button), which is weeks later. Pull it forward as a small job of its own right after 6a? I recommend yes. Without it, the first release shows one shape at three strengths.

**How long (his request: days of actual work on this stage only).** The new search is about 12.5 to 20 working days. "Keep going finer" adds 5 to 8, so all of stage 6 is about 17.5 to 28 working days. That counts only work on generative. Waiting is not counted: most of it waits for smooth surfaces (stage 3) to be released, and nobody can date that yet. Section 9 has the breakdown. An earlier version gave "around New Year"; that rested on an unconfirmed stage 3 date, so it is withdrawn.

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
| Krish 2011; Matejka 2018; Oh 2019 | 3b's register | 3b's reading | "generative" means several outcomes |
| Kreisselmeier, Steinhauser 1979 (the KS function) | 10.1016/S1474-6670(17)65584-8 | not read; recalled as a smooth maximum | named only |
| da Silva, Aage, Beck, Sigmund 2021, Three-dimensional manufacturing tolerant topology optimization with hundreds of millions of local stress constraints, IJNME 122 | 10.1002/nme.6548 | abstract, introduction, section 3 (augmented Lagrangian; solver), tables 1 to 3, the compliance comparison, conclusions | local constraints in 3D: cost and scale |
| Senhora, Giraldo-Londoño, Menezes, Paulino 2020, Topology optimization with local stress constraints: a stress aggregation-free approach, SMO 62 | 10.1007/s00158-020-02573-9 | abstract, parameter table, conclusions | local constraints need ONE adjoint; mass minimum; crisp boundaries matter |
| Giraldo-Londoño, Paulino 2021, PolyStress, SMO 63 | 10.1007/s00158-020-02760-8 | abstract, parameter table | step counts of the local method (2D) |
| Picelli, Townsend, Brampton, Norato, Kim 2018, Stress-based shape and topology optimization with the level set method, CMAME 329 | 10.1016/j.cma.2017.09.001 | abstract, figure 1, sections 2.3 and 4.1 to 4.2 (sensitivities, minimum volume, scaling, load cases), conclusions | the level-set form of method A; iteration counts across 14 level-set stress methods |
| Emmendoerfer, Fancello 2014, A level set approach for topology optimization with local stress constraints, IJNME 99 | 10.1002/nme.4676 | abstract, the stopping passages | local constraints on a level set (2D) |
| Emmendoerfer, Fancello 2016, ... level set evolution via reaction-diffusion, CMAME 305 | 10.1016/j.cma.2016.02.024 | abstract, conclusions | the same, 2D only |
| Kennedy, Hicken 2015, Improved constraint-aggregation methods, CMAME 289 | 10.1016/j.cma.2015.02.017 | abstract, sections 2 and 3 (conservativeness; induced aggregates; mesh independence), conclusions | the aggregate's form |
| Verbart, Langelaar, van Keulen 2017, A unified aggregation and relaxation approach..., SMO 55 | 10.1007/s00158-016-1524-0 | abstract, section 3.2, conclusions | a lower-bound aggregate; tested on a 2D cantilever and L-bracket |
| Suresh, Takalloozadeh 2013, Stress-constrained topology optimization: a topological level-set approach, SMO 48 | 10.1007/s00158-013-0899-4 | abstract, section 4 (PareTO) | a descending path from solid to the stress limit (the order of versions) |
| Wang, Zhou, Zhou, Xu, Niu 2018, Diverse competitive design for topology optimization, SMO 57 | 10.1007/s00158-017-1762-9 | abstract, section 4 end, conclusions | variety by diversity constraints |
| Bruggi, Duysinx 2012, Topology optimization for minimum weight with compliance and stress constraints, SMO 46 | 10.1007/s00158-012-0759-7 | abstract | a stiffness limit beside the stress limit; Drucker–Prager for unequal tension and compression |
| Cai, Zhang, Zhu, Gao 2014, ... B-spline finite cell method combined with level set function, CMAME 278 | 10.1016/j.cma.2014.06.007 | abstract, introduction | a compactly supported RBF level set with stress constraints, like ours |
| Allaire, Jouve 2008, Minimum stress optimal design with the level set method, EABE 32 | 10.1016/j.enganabound.2007.05.007 | abstract | stress objective with shape and topological derivatives, 2D and 3D |
| Kambampati, Jauregui, Museth, Kim 2020, Large-scale level set topology optimization for elasticity and heat conduction, SMO 61 | 10.1007/s00158-019-02440-2 | abstract, sizes | compliance only (5.9 to 19.9 million elements); no stress |
| Sigmund, Maute 2013, Topology optimization approaches: a comparative review, SMO 48 | 10.1007/s00158-013-0978-6 | the local-minima passages only | named only |

### What the reading says, in short

- **Minimum mass under a stress limit is a solved formulation in 2D and has been shown in 3D.** Le 2010 lists the ingredients: a smallest size, a push to solid or void, a relaxed stress so that vanishing material shows no false peak, ONE aggregated stress (p-norm) per region, and a running normalisation that makes the aggregate track the true peak. Normalisation (eq. 10): c = σ_max / σ_PN from the previous iteration, damped when it oscillates. They "observed in all of [their] computations" no convergence trouble from it. Their stress-minimisation runs used about as many iterations as compliance runs. Salazar de Troya 2020 minimises mass in 3D with the same aggregate (p = 8) as a penalty: 368 iterations, with a primal and an adjoint solve each.
- **Aggregate or local? (revised after the fetched papers)** The cost PER STEP is the same. The augmented Lagrangian folds every local constraint into one function, so it needs ONE adjoint vector (Senhora 2020 abstract; da Silva 2021: "three state and three adjoint analyses" per iteration for three robust fields, so one each). The difference is the number of steps and the tuning:
  - local, 3D: da Silva 2021 ran 500 iterations on 16.4 million elements (7.1 h on 2 nodes of 2 × 16 cores, table 1) and 702 on 128 million. Multipliers were updated every 20 iterations and the penalty every 60, a schedule "fine-tuned based on experience"; a stricter stopping rule took more than 30,000 iterations in an earlier paper. PolyStress (2D) allows 150 steps × 5 MMA iterations.
  - local on a level set (2D): Emmendoerfer 2014 stopped after 19 × 10 and 17 × 20 iterations; Picelli's figure 1 puts the 2016 paper at about 1,200.
  - aggregated on a level set (2D): Picelli 2018, about 200 to 900; Salazar de Troya 2020 (3D, density), 368. Minimum compliance: about 100 (Picelli figure 1).
  - Aggregates have a known flaw. KS and p-norm are not conservative, and they grow as the mesh is refined (Kennedy 2015). Kennedy's induced aggregates, e.g. the induced power c_IP = Σ w g^(P+1) / Σ w g^P with w the voxel volume, converge independently of the mesh. They cost the same and need the same one adjoint. On a run whose resolution is chosen per part, and changes in "keep going finer", that decides the form.
  - Da Silva 2021 found aggregation fails to "accurately handle the locality" at more than 100 million elements. Our grids are 10 to 100 times smaller.
  - **Verdict: the aggregate stays for 6a, in Kennedy's induced form, normalised as Le and Picelli do. Local constraints (Senhora's mass-minimum form) become the second measured setting, no longer rejected.**
- **Sensitivities on a level set must be smooth.** Picelli 2018 reports that boundary sensitivities read straight from the shape functions oscillate where the stress concentrates: one run was stopped at iteration 1,500 unconverged. A least-squares smoothing of the Gauss-point values fixed it. In our loop the per-voxel weights pass through the RBF basis (`plsm_frac_scatter`), which also averages. Whether that is enough is to be seen in U2.
- **Crisp boundaries matter for stress.** Senhora 2020 found grey interfaces spoil the von Mises field at joints and corners on fine meshes. The level set keeps a band about one voxel wide, and stage 2 reads cut voxels at their real stiffness; this favours us.
- **Stiffness first, strength after, is not enough** (Holmberg 2013, 3b). That is what today's bracket does.
- **Several outcomes.** Commercial tools (Vlah 2020): "minimize mass, Sf ≥ 1"; more than 100 designs in 8 groups; 2.5 hours. The variety comes from 4 materials × 4 ways of making the part, compared side by side by mass and stress. Diversity constraints (Wang 2018) were shown on 2D compliance, mechanism and heat problems; the authors do not recommend their greedy variant for more than two designs. Suresh 2013 walks DOWN from solid in volume steps until the stress limit binds, collecting a design at each step: one path that passes through every heavier version first. Deflation (Papadopoulos 2021) finds other local optima of the same problem by pushing away from the ones already found (distance: the L2 norm of the density difference). It was shown on 2D problems with Newton-type solvers; the paper also writes "there are more solutions that deflation did not find". Krish 2011: generate many, filter by limits, the designer picks.
- **On our optimiser.** The PLSM loop moves RBF coefficients through a fraction field on a fixed grid. Its sensitivities are per-voxel weights scattered to the coefficients (`plsm_frac_scatter`: compliance weight `wc`, volume weight `wv`, `plsm.cpp` about 880 to 905). A stress aggregate's sensitivity per voxel is exactly what the dead SIMP adjoint computes (`stress_aggregate_from_solution`, `simp.cpp` 3540 to 3690: a relaxed von Mises p-norm, one extra solve). So the density-style adjoint carries over to the level set unchanged: it becomes a third weight vector through the same scatter. The adjoint is a second right-hand side on the stiffness the loop already solves, so it suits the matrix-free multigrid. It needs no new solver, only one more solve per scenario per aggregate.

## 2. The method

### Recommended (A): minimum printed volume under a strength limit, inside the one optimiser run

For each version with target margin M (his number, then +0.25, then +0.50):

- **minimise** the solid volume of the design (today's volume measure and its sensitivity; printed grams from stage 2 are what is reported and judged; a printed-mass objective with a surface term is a later setting, since the surface term is stage 4b's perimeter bound).
- **subject to**, for each load scenario s and stress cluster k (k = 1 by default; Holmberg clusters as a setting):
  g_sk = c_sk · PN_sk / σ_lim − 1 ≤ 0, with σ_lim = (the material strength, cut for infill exactly as the stage 2 certificate cuts it) / M.
  PN_sk: the relaxed von Mises stress, aggregated in Kennedy's induced power form, Σ w σ^(P+1) / Σ w σ^P with w the voxel volume (mesh independent, unlike the plain p-norm in today's SIMP copy), P = 8 (Holmberg; Salazar de Troya; Le found 6 and 8 best; Picelli found 6 the least that removes a re-entrant corner), over the voxels the stage 1 stop rule watches (the design's own stress, not the voxels a load or an anchor sits on; ledger P-15). Where stage 2's size form applies, the stress inside the norm is read over the material length, a linear average, so the adjoint carries its transpose.
  c_sk: Le's normalisation with σ_max = the largest value of the loop's own reading, the same field the norm sums. That reading is stage 2's, except on found thin members (next subsection). So the loop is never kinder than the certificate, and the certificate still judges. Damped by one half when it oscillates.
- **optional movement limit** (his decision 3): d_s = F_s · u_s / |F_s| ≤ d_lim. This is the load-weighted movement of the loaded face along the push. It is the compliance divided by the load, so it needs no extra solve. A limit at one named point costs one extra solve per scenario and is a later setting. Minimum weight under both a stiffness and a stress limit is Bruggi & Duysinx 2012's formulation.
- **update**: the m-constraint MMA built in stage 4a piece 2 (`plsm_mma_update_m`), m = scenarios × clusters (+ scenarios with the movement limit). Each g is scaled to about 1, the scale that update assumes.
- **start and order (his decision, 2026-11-28: heaviest first)**: every shape starts from the whole design space filled solid. That is today's "ceiling", already certified as the feasibility check, so the run starts strong enough and only removes plastic. The limit steps DOWN: M + 0.5 first, then M + 0.25, then M. Each level starts from the finished design of the level above and relaxes the limit (Suresh 2013's descending path, with a converged stop at each level).
- **shapes first (his decision, 2026-11-28)**: phase 1 makes N shapes (N = 3 to start) at M + 0.5. Each is a full run from the solid start, with a numbered, saved recipe. Phase 2 carries only the shape he picks on to M + 0.25 and M. Two recipes are measured (section 2, settings):
  (i) **starting patterns**: shape 1 starts solid; shapes 2 and 3 start from the solid block with a fixed pattern of holes (recipe = pattern number; the pattern is defined on the design box in mm, never per part);
  (ii) **keep away**: shapes 2 and 3 add one constraint, the overlap of the new shape with each earlier one (a volume-weighted shared fraction) at most a set level (Wang 2018's diversity constraint, shown only in 2D, so new ground in 3D).
  Either way, a shape whose overlap with an earlier one is above a set level (to start: 90 %) is reported as "the same as shape k" in one line and not shown. How different real 3D parts come out is unknown until measured: for simple parts, physics often has one clear best layout.
- **accept**: when the constraints hold within 1 % and the volume has settled, the version is certified as today (the file check, shown-lower). If the certificate misses, σ_lim is cut by the miss ratio and the run continues from the current design, at most twice. Then the version is refused with the plain reason and the worst-stress site (`strengthen_cap_site`).
- **refuse early**: if the solid design space itself cannot reach M (today's ceiling rule, target over 0.95 × ceiling), say so in one line before any run.

Cost per design step: one primal solve and one adjoint solve per scenario (k = 1), against one solve today. The number of steps is unknown until measured.

### Thin members in bending (ledger A-06; the reviewer's question of 2026-11-28)

**The danger.** The constraint is normalised to stage 2's reading. On a wall 2 voxels through in bending, that reading is about one third of the true stress (0.33; 0.68 at 4 through, 0.80 at 6, 0.91 at 12: the A-06 table). So a thin bending wall looks three times stronger than it is. The optimiser removes plastic wherever the reading has room, so it is drawn towards exactly those walls. Normalisation does not save it. It scales the whole aggregate to the largest reading, and that largest reading is the low one.

**The working rule (TOReview, 2026-11-28 20:24Z).** On his real parts (Top Motor Mount, the stand) the thin regions are PLATES (walls and floors), not rods. The member finder reads a plate as a winding curve with arbitrary cuts, so the section-force route (1 below) fits strut-like parts only. Route (2), the bending factor by thickness, is the working rule for walls. TOReview is having the finder tell plate from rod and report wall thickness, which gives (2) a clean input; until then (2) uses the local thickness from `local_thickness_voxels`.

**What the constraint can take, in order of accuracy.**

1. **Stage 4's section-force reading** (`member_find.hpp`: `find_members`, then `section_force_stress`; within 0.4 % at 2.5 voxels through on the statically indeterminate case). Every K iterations (K = 10 to start, the same rhythm as c), the loop finds the members on its own fraction field and fixes their cuts. Between finds, each member's voxels leave the norm, and the member's section stress enters it once, weighted by the member's volume. So it stays ONE aggregate per scenario and ONE adjoint, with no extra solve. The section stress is |N| / A + |g| c: N and the moment are sums of internal nodal forces on the cut, so the adjoint picks up a right-hand side on the cut nodes, plus explicit terms through A, I and c on the cut's fills. The |·| is smoothed. Members and cuts are held fixed between finds and treated as constants, as Le treats c. A member that appears or vanishes at a find is a jump like a change of c; it is to be watched in U2. Limits carried over from `member_find.hpp`: curved and tapered members are read as straight prisms, and junctions are not read. The cost of a find (distance transform and thinning, serial) is unknown until timed.
2. **Until (1) passes on a general shape (stage 4a's open item)**, the loop reads each thin voxel at the A-06 bending value: the voxel reading divided by the table's ratio at its local thickness (`local_thickness_voxels`, the same header), interpolated, held fixed between finds. That is ×3 at 2 through and ×1.25 at 6. It is conservative: an axial member reads too high, so the result is heavier than it needs to be, never weaker. It needs no new reading, so it can ship first.
3. **A thickness floor** (a member at least N voxels through, by stage 4b's robust triple) only with his word, by the reviewer's ruling of 2026-11-28 08:23Z. If he asks, measure what a 6-voxel floor costs in grams and margin on his two parts.

In every case the certificate keeps stage 2's reading, and the shown margin stays the lower of the two checks. The loop is only stricter, and the readout still names a thin load-bearing member as a stated limit until (1) is in the certificate too. Test U2 gains one case: a two-bar frame where the light answer is a 2-voxel bending bar. The search must come back with the bar thickened, or with the true stress (by section force) under the limit.

### Rejected, and the second setting

- **(B) Keep today's bracket and only repair it** (R-01, R-03 to R-06). It is up to 27 optimisations per press. The half-detail answer is not the full-detail answer (R-04: PillowBlock 1.85 at res 48, 1.07 at res 96). A 2 % miss costs 25 % of the mass (R-05). It optimises stiffness and checks strength afterwards, which Holmberg 2013 found not sufficient. It stays as the switch-off path during the stage and as the comparison in the gate.
- **(C) Local stress constraints by augmented Lagrangian: NOT rejected; the second setting** (Senhora 2020's mass-minimum form; da Silva 2021 in 3D; Emmendoerfer 2014 on a level set). The cost per step equals A's: one adjoint. It gives exact local control, with no aggregate and no normalisation. Against it: 500 to 700 iterations in the 3D runs read, and a multiplier and penalty schedule tuned by experience. It is built only if A misses the gate, or the reviewer asks for both. The driver, report and accept rule are shared; only the constraint object differs.
- **(D) Variety by deflation or a diversity term** (Papadopoulos 2021; Wang 2018). Both were shown on 2D problems; deflation relies on Newton-type solvers, not MMA; Wang's authors limit their greedy variant to two designs. His three versions already come from his rule. Offered as a later idea: a fourth outcome with a different build direction or infill, the way the commercial tools vary their inputs.

### Settings to measure (the plan's open choice for stage 6, three settings or more, all reference parts)

(1) A, one cluster, heaviest first (his order), shape 1 only; (2) today's bracket; each at his three levels (150 / 175 / 200 %). Shapes: recipe (i) starting patterns against recipe (ii) keep away, three shapes each, judged by overlap and by printed grams at M + 0.5. Then, if A misses the gate or the reviewer asks: (3) C, local constraints; (4) A with three clusters.

## 2b. 6a's first release: the fallback (APPROVED 2026-11-28 late evening: his words, "Yes, go with the simpler version")

**In plain words.** The first version of the new search would keep today's optimiser exactly as it is: the one that makes the stiffest shape for a given amount of plastic, which is proven and stable. What changes is how the weight is found. Today the app guesses a weight, builds a whole design, checks it, and repeats, up to nine times per version. The new way makes one run per version. During that run the app removes a little plastic at a time and checks the strength at every step. It stops when the strength reaches your level, finishes the shape, and checks the file. The next, lighter version carries on from there, so the order stays heaviest first, as you decided. Shapes first, the saved recipes and "carry on from a finished design" all stay as planned.

*What you get:* far fewer runs per press, full detail all the way (no half-detail guesses that can mislead), small steps in place of the 25 % plastic jumps, and the shapes-first and heaviest-first order you chose.

*What it gives up, for now:* the shape is still chosen for stiffness, as today's is. It cannot yet round off a stress hot spot the way a shape chosen for strength could. That stronger, possibly lighter search stays switched off behind the same switch as the next improvement. It needs a better way of reading the stress on smooth surfaces first; tonight's tests showed the current reading misleads it.

*How it is measured against today's method:* on your five reference parts, at your three levels. It passes only if (1) every version is certified at or above its level; (2) its printed grams are the same as or lighter than today's at the same level (a heavier part fails); and (3) a press takes less time than today's. It should match today's weight, but that is not guaranteed in advance: one continuous run can end on a slightly different shape than a fresh run at the same weight, so the measurement decides.

**Technical.**
- *The loop*: today's PLSM stiffness loop (compliance at a volume pinned every iteration by `solve_offset`), unchanged except ONE optional hook field, `PlsmHookOutput::target_volume` (TOSurface): when set, `solve_offset` aims at it in place of `volume_fraction x n_active`. `minimise_volume` stays false; the hook returns no constraints, so the update is today's one-constraint MMA.
- *The hook, each iteration*: the FORWARD strength reading per load case, the reading the certificate uses (no adjoint, no normalisation), and the loaded-face movement when a limit is set. Margin m = strength / largest reading, worst load case.
- *The descent rule*: above the level by more than a band (m > 1.03 L): lower the target by a step proportional to the headroom, min(2 %, max(0.25 %, (m / L - 1) x 10 %)) of the current volume. Within the band: hold the target and converge (stop when the volume is held and the compliance has settled over 5 iterations). Under the level: raise the target one step and converge from the current design, at most twice. The movement limit is a second stop with the same rule.
- *Levels, shapes, start*: level M + 0.5 starts from the shape's recipe start (the loop's hole seed at 95 % for shape 1); M + 0.25 and M continue the descent from the converged design of the level above. Each shape runs its own descent.
- *Accept*: the certificate on the file as today (shown-lower). A miss raises the target one step and re-converges from the current design, at most twice; then a refusal with the plain reason.
- *Cost*: per iteration, today's state solves plus one forward reading (no extra solve). Per level, the descent (a few percent per step) plus about 20 converging iterations, against today's up to 9 full runs per version.
- *Code*: a second mode of `generative_levels`, selected by the switch's value (`TOPOPT_GENERATIVE=on` the fallback; `=stress` the stress-driven update, kept for the refinement). It carries over unchanged: the driver's levels, the ceiling check, the recipes, the saved design, the report block, and the forward reading of `stress_constraint`. It does not use (kept for the refinement): the adjoint, the normalisation, the m-constraint update, `refresh_every`.
- *Tests*: U2 retargeted (each level certified at or above its level and within 5 %; each level lighter; level M no heavier than today's method in miniature on the same beam, 52 %); U3 (switch unset, same bytes). The gate G1 to G5 as before.
- *Work*: about 2 to 3 of my working days once `target_volume` lands, before the gate.
- *Status 2026-11-29 (built on tiny shapes only)*: `generative_descent.hpp` (the rules) and the fallback mode of `generative_levels` (the switch's "on"). Three changes from the text above, all measured on the 16 x 6 x 6 beam: (1) ONE loop run carries every level (a restart from a re-fitted design came back weaker and needed raises); (2) the loop's step is held to `move` 0.1, because at today's full step one fixed target read margins from 0.02 to 4; (3) a hold keeps and is judged on its STRONGEST iterate (the loop pins the volume, so all weigh the same; they still jitter by about 15 %), and a hold that does not settle is judged after 15 iterations. U2 passes: 2.0 / 1.75 / 1.5 certified at 2.08 / 1.77 / 1.54, plastic kept 37.9 / 32.3 / 28.2 %, one run of 212 iterations, against today's method in miniature at 52.5 % (4 runs). Part of that gain is the smaller step and keeping the strongest iterate, not only the single run. Open: the loop ships its best-compliance iterate, so the driver keeps the hook's own copy of the design and no coefficients (TOSurface to ship the hook's choice); U3 (switch unset, the same bytes) comes with the dispatch.
- *Status 2026-11-29, later (TOReview's rulings on two more tiny shapes)*: two rules added, nothing else changed. (a) A raise is sized from the hold's MEDIAN reading, not its strongest (the strongest is optimistic by construction). (b) A level never throws away a design that met it: the lightest designs read at or above the level (at most 3, one per target) are kept, and on a refusal, or when the final design fails the file check, they are certified lightest first and the first that passes ships; the level is refused only when none does. Today's 52.5 % was certified at 2.28, so at equal margin the fallback's 2.0 level keeps 37.9 % where today keeps 52.5 %. Tiny shapes, one thread: the beam 2.03 / 1.79 / 1.52 at 38.3 / 31.9 / 27.8 %; the L bracket with a notch 2.05 / 1.77 / 1.52 at 46.1 / 36.7 / 34.1 %; the plate with two loads 2.04 / 1.76 / 1.58 at 33.8 / 30.8 / 25.2 %, its 1.5 level now accepted but 5.3 % over (the test allows 5 %), so that test stays off. Then (TOReview): one rule for every ending, a level ships the lightest design it has seen that certifies at or above the level (the met designs lighter than the one it ended on, lightest first). The beam 2.08 / 1.79 / 1.52 at 37.9 / 31.9 / 27.8 %; the L unchanged; the plate 2.04 / 1.85 / 1.56 at 33.8 / 29.8 / 24.3 %: its 1.5 level now within 5 %, but its 1.75 level ships a lighter design that certifies 6.0 % over (lighter and stronger than the one it ended on), so the plate's test stays off pending TOReview.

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

### 4.7 The exact hook (TOReview's request of 2026-11-28 20:30Z), for ONE small change after stage 3 is released

Two new types and ONE new field in `PlsmOptions` (`plsm.hpp`, TOSurface's file). With the field empty, the loop runs exactly as today: the same bytes.

```cpp
// plsm.hpp
struct PlsmHookInput {
  int iteration = 0;                         // the loop's `it`, 1-based
  const VoxelGrid* grid = nullptr;           // the solve grid
  const SimpParams* params = nullptr;        // as solved
  const std::vector<double>* fill = nullptr; // `rho`: the very field the state solve used
  const DesignMask* mask = nullptr;
  // one entry per load case: each scenario when there are scenarios, else one
  std::vector<const FeaSolution*> u;         // scenario_state.warm[s], or sc.solution
  std::vector<const std::vector<DirichletBC>*> bcs;
  std::vector<const std::vector<NodalLoad>*> loads;
  double volume = 0.0;                       // active_sum, the loop's own measure
  double volume_target = 0.0;                // target_volume
  double compliance = 0.0;                   // sc.compliance
};
struct PlsmHookOutput {
  bool minimise_volume = false;  // true: the objective is the volume (its sensitivity is
                                 // dv) and the loop's own volume constraint is dropped
  std::vector<double> g;         // m constraint values, feasible <= 0, each scaled to about 1
  std::vector<std::vector<double>> dg_dfill;  // m vectors, one value per voxel of `fill`
  bool stop = false;             // this level has converged
  std::string stop_reason;       // copied to PlsmRunResult::stop_reason when `stop`
};
using PlsmConstraintHook = std::function<PlsmHookOutput(const PlsmHookInput&)>;

struct PlsmOptions {
  // ... every field as today ...
  PlsmConstraintHook constraint_hook;  // empty = today's loop, the same bytes
};
```

Where it is called, inside `plsm_optimize`'s design loop (`for (int it = 1; it <= plsm.max_iterations; ++it)`; line numbers at `db8e33a1`):

1. **Call once per iteration,** right after the state solve (the `simp_scenarios_compliance` / `simp_compliance` call, about line 718) and the volume sum (`active_sum`, about line 745). The sensitivity block has not run yet at that point. A solver non-convergence `break`s before the call, as today.
2. **If `stop` is true,** leave the loop as the margin probe's plateau does, with `stop_reason` copied.
3. **Scatter each `dg_dfill[i]`** exactly as `wc` and `wv` are scattered (about lines 885 to 900). In the fraction path it is one more weight vector through `plsm_frac_scatter`. In the band path it is `plsm_spmv(PsiT, dg_dfill[i] * delta, dg_i)`. This gives each constraint's gradient on the coefficients. The same sign flip as `dc` applies (the update works on beta = -alpha).
4. **Update** with `plsm_mma_update_m` (stage 4a piece 2) in place of `plsm_mma_update` (about line 918). The objective is the volume `active_sum` with gradient `dv` when `minimise_volume` is set, else today's compliance with `dc`. The constraints are the hook's `g` with their scattered gradients, plus today's volume constraint `g0` only when `minimise_volume` is false. Bounds and the move limit are as today.

Nothing else changes: the re-initialisation, the refit, the final tight solve and the certification are as today. For a warm start the driver uses what exists: `SimpOptions::initial_design` with `seed = "inherit"`. 6b will need one more optional field later, a start from saved coefficients (`initial_alpha` with its lattice); it is not part of this change.

## 5. Job contract changes for #362

| item | today | after |
|---|---|---|
| mode | `redesign = reduce` (ladder) or `strengthen` (bracket, design box only) | the same two values, both routed to the one search under the switch; stage 9 decides the single button |
| target margin | the safety margin key (`margin_stop`) | unchanged; the core derives +0.25 and +0.50 (his rule) |
| movement limit | none | NEW optional `max_movement_mm` (one value, applied to each scenario's loaded face); absent = off |
| shapes | none | NEW `shapes` (how many, default 3) and a recipe id per shape in the report |
| carry on | none | NEW "continue from a finished design": phase 2 (the picked shape to the lighter levels) and 6b ("keep going finer") are the SAME mechanism, a job that names the finished shape and what to change (the level, or the resolution) |
| who waits | | whether the app stops after phase 1 for his pick, or carries on with every shape: a stage 9 screen question for #362 and him |
| per-version report | `strengthen` block | NEW `generative` block: target, certified and shown margin; printed and solid grams; movement per scenario; steps, solves, seconds; the version it started from; accepted, or refused with the plain reason and the worst-stress site |
| progress | `PROGRESS rung=<v> rungs=3 iter=<k> stage=strengthen step=<...>` | `stage=generative`, steps `ceiling`, `search`, `check`; `iter` never runs backwards within a version (today's rule) |
| streaming | each version streamed when certified | unchanged (R-07: a version is shown only after its file is checked) |

### 5.1 The keys and one sample (TOReview's request of 2026-11-28 20:30Z)

New job keys, all in the `loads` block beside `safety_margin`, all optional; absent = today:

| key | type | meaning |
|---|---|---|
| `max_movement_mm` | number > 0 | the movement limit at each scenario's loaded face (the load-weighted movement along the push) |
| `shapes` | integer 1 to 5, default 3 | how many shapes phase 1 makes (1 = shape 1 only, the solid start) |
| `shape_family` | `"holes"` or `"keep_away"`, default `"holes"` | the recipe family for shapes 2 and on (the gate measures both; may stay hidden) |
| `continue_from` | object | carry on from a saved design: `{"state": "<path to .togds>", "level": 1.75}` for the lighter levels of a picked shape, or `{"state": "...", "resolution": 192}` for 6b |

Sample job fragment:

```json
"loads": {
  "redesign": "strengthen",
  "safety_margin": 1.5,
  "max_movement_mm": 0.4,
  "shapes": 3
}
```

The report block (`report.json`, top level), one entry per shape and per finished level:

```json
"generative": {
  "schema": 1,
  "target_margin": 1.5,
  "levels": [2.0, 1.75, 1.5],
  "max_movement_mm": 0.4,
  "shapes": [
    {
      "shape": 1,
      "recipe": {"id": 1, "kind": "solid"},
      "same_as": null,
      "overlap_max": null,
      "versions": [
        {
          "level": 2.0,
          "status": "accepted",
          "certified_margin": 2.04,
          "shown_margin": 2.03,
          "printed_grams": 41.2,
          "solid_grams": 55.0,
          "movement_mm": [0.21, 0.08],
          "steps": 140,
          "solves": 560,
          "seconds": 812,
          "started_from": "ceiling",
          "state": "generative/shape1_level0.togds",
          "reason": null,
          "worst_site_mm": null
        }
      ]
    },
    {
      "shape": 2,
      "recipe": {"id": 2, "kind": "holes", "holes_per_short_side": 3, "period_mm": 2.0, "hole_diameter_mm": 1.2, "staggered": false},
      "same_as": 1,
      "overlap_max": 0.93,
      "versions": []
    }
  ]
}
```

Key meanings: `status` is `"accepted"` or `"refused"`; on a refusal, `reason` is the plain line and `worst_site_mm` is the worst-stress point `[x, y, z]`. `movement_mm` has one value per scenario. `started_from` is `"ceiling"`, or `"shape k level j"`. `state` is the saved design file, relative to the job folder. `same_as` names the earlier shape a shape repeats; such a shape has no versions and is not shown. The numbers in the sample are made up to show the shape of the data; none is measured.

## 6. Build order (only after his yes), new files only, behind `TOPOPT_GENERATIVE`

New files: `core/include/topopt/stress_constraint.hpp` and `core/src/simp/stress_constraint.cpp` (aggregate, normalisation, adjoint right-hand side, movement; the S-01 maths ported); `core/include/topopt/generative.hpp` and `core/src/simp/generative.cpp` (versions, ceiling, warm starts, accept and tighten, report); `core/tests/unit/to_stage6_*.cpp`. CMake entries for them.

- **6a.1, now**: the stress constraint and its adjoint, standalone, checked on tiny shapes. Needs nothing from anyone. BUILT 2026-11-28 (`stress_constraint.hpp`, test `to_stage6_stress`, U1 passes).
- **6a.2, after the hook (section 4.2) and the dispatch (4.4)**: the driver, one shape, the three levels heaviest first.
  STATUS 2026-11-28 (built, not passing; `generative.hpp`, test `to_stage6_levels` kept OFF in the suite). On the hook (TOSurface a003a6f9 + d5611075) and a 16 x 6 x 6 cantilever (ceiling margin 4 by construction):
  - the volume moves now (the pin is fixed) and the lightest iterate that holds ships;
  - a FULLY SOLID start cannot open holes on this loop (the sensitivity lives on the fill band only: volume 504 of 504, no change in 6 steps), so each shape starts from the loop's hole seed; the first level starts at 95 % so that it already holds;
  - with the loop's default move (1.0) a volume objective cuts the beam apart within a few steps (even with no strength limit at all); the driver uses 0.1;
  - with ONE constraint the update (delegated to the one-constraint MMA, no artificial variables) holds the strength limit but see-saws around it; result: levels 2.0 / 1.75 / 1.5 keep 95 / 89 / 89 % of the plastic at certified 2.29 / 1.78 / 1.93, against today's method in miniature at 52 % (4 runs, certified 2.28). NOT good enough;
  - with TWO OR MORE constraints (two stress groups; or one real constraint plus an always-satisfied one; or every constraint scaled by 1000) the general update lets the volume fall while the strength constraints are broken (gmax 1.1 to 3.4 by iteration 9), so it does not hold them on this problem. That update is stage 4's (`plsm_mma_update_general`); the evidence is with TOReview;
  - under the hook the loop's own compliance-plateau stop can still fire; for a volume objective it should not.
  WORKING SETTINGS, accepted by TOReview 2026-11-28 21:43Z: each shape starts from the loop's hole seed (a solid start cannot open holes), the first level at 95 % (a start that holds), the loop's move 0.1 under the volume objective. The lightest feasible iterate wins over a margin probe (TOReview, agreed).
  THE GENERAL UPDATE (handed to me by TOReview 21:43Z; `plsm_mma.hpp`, test `to_stage4_mma`): reproduced OUTSIDE the loop by a new check (d), linear objective with two active nonlinear constraints and a known optimum: exact at variable scale 1, but at scale 1000 (the loop's coefficients) f = 64.5 against 218.75 with the constraints broken by 2.95. Cause: the objective was rescaled to max |grad| = 1 in RAW variables, which inflates it against the constraints by the range, so the multipliers needed passed c_art. Fix 1: rescale so that max |grad| x range = 1 (Svanberg's normalised variables): (d) exact at both scales. Fix 2: the dual line search reads the slope, not the value (the value lost the rise to rounding): the cantilever's error 4e-11 -> 4e-16. m = 1 still delegates, bitwise the same (check (a)). Check (a2) compared x with a 1e-6 bar; after fix 1 the subproblem is flat along its constraint and x differs by up to 1.1e-5 of the range while both points solve it (the general step sits exactly on the constraint; the objectives agree to 1e-10); (a2) now judges the subproblem (objectives within 1e-8, both on the constraint): 3 of 4 seeds pass, seed 13 at 1.9e-8, the gap explained by the bisection's own constraint error of 3.2e-7. That was the third attempt; left for TOReview's ruling.
  TOReview's ruling 21:59Z: both fixes accepted; (a2) judged on the subproblem objective with a 1e-7 bar. In-loop check (finite differences through the fill, at the hook's own state, iterations 1, 5, 10, 15): the hook's dG/dfill matches finite differences within 1e-5 to 4e-4, and the loop's displacement equals an exact solve of the same fill within 2e-6 (same stiffness law, p = 3): what the hook is handed and returns is right. Attempt 4 (granted 22:01Z, TOSurface's reading): scaling each constraint row by max |dg_i| x range. It cured the new check (d6), constraints with gradients 1e-6 of the objective's (unscaled: f 4.20 against 218.75, violation 249), but moved the general step off its own linearised constraint ((a2): 5e-5 to 5e-4 against about 1e-13) and left the beam unchanged (95 / 89 / 89 %); reverted. (d6) is kept in the test as a printed KNOWN weakness, not counted, for TOReview's ruling.
  SUBSOLV (approved 22:17Z): the general update now solves its subproblem by Svanberg's primal-dual interior-point method (from the equations of his 2007 notes, section 5); m = 1 delegates bitwise as before; a failure flag (`converged`) and the KKT residual in the info; new check (e), most variables on their move bounds (move 0.001 of the range): every subproblem solved, the broken constraint's violation falls every step, its variables never give material back. All of (a) to (e) pass; (d6) still fails (f 4.20 against 218.75) and stays a printed KNOWN weakness. (b3)'s slack multiplier is reported as 0 when the slack is clear and lambda s is at the last eps (interior points leave eps / s, 3e-12). On the two-group beam the constraints STILL do not hold: g above 0 from iteration 2 (0.30 to 0.53), volume see-sawing 479 -> about 310, then from iteration 21 the design breaks up (g to 9, volume to 200); levels keep 95 / 89 / 89 % against today's method at 52 %. The trace shows a model fault more than a step-size fault: at iteration 10 -> 11 material was ADDED (volume 361 -> 374) and the strength measure ROSE 37 % (g 0.49 -> 0.88).
  STEP 1 of TOReview 22:27Z (one group; groups and c FROZEN for 10 iterations, c never lowered within a level; option `refresh_every`): the constraint still does not hold. With c fixed at 1.206, g passes 0 at iteration 2 and climbs while the volume falls (479 -> 338 by iteration 16), then the design collapses (volume 34, g about 1e4, iteration 28). Levels 95 / 92 / 89 % (certified 2.29 / 2.05 / 1.73) against 52 %. So the measure moving is not the cause; the update keeps finding that removing material lowers the measure. Likely why: the relaxed reading in the half-filled surface voxels lets thinning the band lower the aggregate while the true peak inside rises (the measure's gradient is right, per the finite-difference check, but the measure is not the peak on a level set).
  IN THE LOOP the general update still does not hold the strength constraints (two stress groups: the volume falls to about 165 to 225 of 504 while the constraints reach 1e6), although the same update now solves (d) at the loop's scale. So the remaining fault is in how the loop feeds it (scaling, move limits, asymptote state, or the projected gradients), not in the update.
  Pictures: `agent-scratch/togenerative/pics` (never committed).
- **6a.3**: shapes: the two recipes, the overlap measure, "the same as shape k", and "continue from a finished design".
  BUILT AHEAD OF THE HOOK (2026-11-28, TOReview's order; standalone, new files): the recipes, the overlap and its gradient, "the same as shape k" (`shape_recipe.hpp`, test `to_stage6_shapes`); the saved design format and its save and load (`design_state.hpp`, test `to_stage6_state`). Left for after the hook: running the shapes and the carry-on inside the driver.
  BUILT 2026-11-29 (TOReview's order, the fallback): N = 3 shapes at the sturdiest level the ceiling lets run (M + 0.5, or the next when the box filled solid cannot reach it). Shape 1 is today's run, unchanged in bytes: the loop's seed, every level, and it carries on to the versions until the pick screen exists. Shapes 2 and 3 start from their hole-pattern recipe and run that one level. A shape whose design overlaps an earlier new shape's at 0.9 or more is "the same as shape k" and not shown. Every accepted design is saved (`strengthen/generative/shape<k>_level<i>.togds`, the fill on the coarse grid; no coefficients, since the fallback ships none), and the block of section 5.1 goes to `strengthen/generative/shapes.json` until #362 folds it into `report.json` and adds the `shapes` key (N is fixed at 3 until then). Keep away needs a constraint in the loop, which the fallback does not have, so it waits for the stress-driven search. U4 passes on the L and the plate (each recipe twice gives the same bytes; shape 1 the same bytes as one shape alone). Each extra shape costs one more coarse run: the tiny bar job went from 83 s to 160 s. Left: carry-on for a picked shape other than 1 (`continue_from`, a #362 key).
- **6a.4**: the movement limit.
- **6b, after stages 3 and 5 are released**: "finish fast, then keep going finer". The first result comes at the preview resolution (part and machine, `part_scale.hpp auto_resolution` plus stage 5's speed and memory figures). One button continues the same design at a finer grid, with the strength limit re-read there. Open choices, settled by measurement: the time budget for the first result; ×1.5 or ×2 per step; whether a finer pass may change the topology. Ledger: a new item, proposed id R-10.

Quick checks: tiny shapes only, under a minute and about 0.5 GB, one thread, builds `-j2`, the memory gate before each build. No reference-part runs until the heavy-job slot has room.

## 7. Tests that close the stage (kept few, by his preference)

Small, on my side:
- **U1**: on a 12 × 6 × 4 cantilever with two scenarios, the adjoint of the aggregate and of the movement agree with finite differences within 1e-4 relative.
- **U2**: on a tiny end-loaded beam, the search reaches the target margin within 2 % (certificate), lighter than today's bracket on the same beam.
- **U4**: on a tiny bracket, each shape recipe run twice gives the same bytes, and the overlap between shapes is reported.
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

## 9. Days of work on stage 6 alone (his request of 2026-11-28: "a timeline of work in days of actual work on THIS stage")

Working days on generative and nothing else. NOT counted: waiting for stage 3's release (the hook, section 4.2, cannot land before it, and TOReview cannot date it yet: stage 3's speed test still fails), waiting for the heavy-job slot, pauses for the weekly usage limit, and other lanes' work (#362's release gate of about 8 hours, the shape-pick screen). Machine time for one pass of today's path over the five reference parts, from stage 2's final build: about 3.2 hours (stand 433 s, Top Motor Mount 2,776 s, bracket 1,712 s, beam 157 s, hook 6,498 s).

| # | piece | working days |
|---|---|---|
| 1 | 6a.1: the strength check and its adjoint, standalone, tiny check U1 (started 2026-11-28) | 1 |
| 2 | 6a.2: one shape, three levels heaviest first; start from the ceiling, accept and tighten, the A-06 wall factor, the report; tiny checks U2, U3 | 3 to 4 |
| 3 | 6a.3: shapes: the two recipes, the overlap measure, "the same as shape k", carry on from a finished design; tiny check U4 | 3 to 4 |
| 4 | 6a.4: the movement limit wired in (the function exists from 6a.1) | 0.5 to 1 |
| 5 | the gate on the five reference parts against today (G1 to G5): running and reading | 2 to 4 |
| 6 | fixes the gate finds, one or two rounds | 2 to 5 |
| 7 | the closing report for him in plain words, and the hand-over to #362 | 1 |
| | **6a, the new search, done** | **12.5 to 20** |
| 8 | 6b: finish fast, then keep going finer | 5 to 8 |
| | **all of stage 6** | **17.5 to 28** |

What can add days, largest first: (a) the gate finds the new search slower or heavier than today, which means building the second setting (local constraints), about 5 to 10 days more; (b) shapes that come out nearly the same, which means more work on the "keep away" recipe, about 2 to 3 days more.

## 10. Risks and open questions

- **Run time**: the main risk (plan section 6). Settled only by G2.
- **Normalisation oscillation**: Le reports none; Picelli's scaling "slowly approximates" the true peak; damping is the remedy; to watch in U2.
- **Oscillating sensitivities where stress concentrates** (Picelli 2018: 1,500 iterations unconverged without smoothing): the RBF scatter averages; if U2 oscillates, add Picelli's least-squares smoothing of the per-voxel weights before the scatter.
- **Infeasible near frozen features**: a stress peak in drawn, protected material may not be fixable by the design. Today's ceiling rule refuses up front. A peak at a load or an anchor is outside the watched voxels (P-15) and is judged by the certificate.
- **The loop leaning on thin members (A-06)**: the answer is in section 2, "Thin members in bending". No floor in voxels without his word (the reviewer's ruling of 2026-11-28 08:23Z).
- **For the reviewer**: (a) one switch with the values above, or `on` only; (b) the hook shared with stage 4, and who lands it; (c) whether `reduce` routes to the search in 6a or waits for his answer to question 2.
