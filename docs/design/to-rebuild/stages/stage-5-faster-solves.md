# Stage 5: faster solves (TOSolver)

Branch `claude/topopt-stage-5-faster-solves-8df866`, from 2b40bcf4. CURRENT STATE (2026-11-26 ~04:00 EST, overnight; the maintainer approved tonight's list A-D directly, ~03:45 EST, "All are approved"; the list and its results: agent-scratch/tosolver/OVERNIGHT.md):
- History rewritten 2026-11-25 (the maintainer's direct OK to force-push): TOReview's commit 0ee02fda had put 29 copyrighted PDFs under docs/design/to-rebuild/papers/; the branch was rebuilt on e93dc741 with TOReview's cleaned 05f33677 (merge 78084190), cddaad04 -> 74e90f30, force-pushed with a lease on cddaad04. The PDFs stay on this worktree's disk, untracked: add files by name only, never a directory under docs/design/to-rebuild.
- Committed b9f53d5b (pushed): E-01 phase 1 + S-05 + B-06 B3 with their four new tests; build + 24 tests green under the lock (measureE, 11-26 03:31).
- Merged TOReview's tip ae438e73 (3eecfe9d). E-01 phase 2 committed 6dd4d9ab (25 added lines, settings only; built and tested OUTSIDE the lock, his yes, item A: 24 tests green). SAME-BYTES CHECK PASSED (11-26 04:55): the stand at res 64 (job 6d9b535f, read in place) with 6dd4d9ab against a build of ae438e73: variant_068.stl and variant_068_alpha.f64 identical, iterations.csv identical outside its timing columns (compliance, volume, CG iterations, multigrid flags). Script: agent-scratch/tosolver/samebytes.sh.
- Queues: requeue.sh (measureB replays, mem.sh, measureC timings, measureD switch sweep), then queue2.sh (the five test shapes, the reference table today and with the chosen smoother, the coarse warm-start levers). The lock is left empty 4 minutes after each of my holds (TOReview, 11-26).
- Side hustle: plan in section 4; the switch (fixed K and `switch=auto`) and the five test shapes are written in scratch and green; numbers from the sweep and the memory check fill it. His yes (B): into this branch, off by default, only if it passes the ship bar.
- Written ahead for the reviewer (his yes, D; scratch only until ruled): the connection rule "anchored = reaches a support" and E-01 phase 2b, each with a green test (below).

Status: step 1 (find the cause) done 2026-11-25; plan waits on the discussion with the maintainer. Nothing in the solver changed yet. Commits: f2b18bbd (bridge-way core test), 883e7e77 (the three solve functions moved to `core/src/simp/to_solve.cpp`, unchanged; 17 unit tests green before and after).

## 1. Why a solve takes about 1,500 iterations (step 1)

### What the existing logs already say (Release runs of 2026-11-20/21, ledger D and K)

| part | levels | lambda_max(D^-1 A) on the smoothed levels | shipped weight x lambda (must stay under 2) | shipped V-cycle | what runs instead | cycles per solve |
|---|---|---|---|---|---|---|
| Top Motor Mount, res 96 | 3 | 4.38 / 4.39 | 2.63 | diverges (rel res 12 to 28 after 300 cycles) on solves 1 to 3, then latched off | l1-Jacobi "safe retry", lambda(Dl1^-1 A) 0.58 / 0.93 | about 1,560 |
| Stand v4, res 96 | 4 | 7.38 / 8.96 / 9.87 | 4.4 to 5.9 | diverges (rel res 19 to 353) on solves 1 to 3, then latched off | l1-Jacobi, 0.98 / 0.81 / 0.79 | about 500 |

Reading: the shipped smoother (damped Jacobi, weight 0.6, one sweep each side) is UNSTABLE on these parts. Damped Jacobi only settles when weight x lambda_max < 2; here it is 2.6 to 5.9, so the highest-frequency error grows each sweep and the V-cycle is not a usable preconditioner. Every run therefore spends 3 x 300 wasted cycles, latches the shipped cycle off, and does every remaining solve on the l1-Jacobi retry. That one is stable but weak.

The August component sweep (handoff 2026-08-02) tried weights 0.5 and 0.6 only, both above 2 / lambda_max on these parts, so every arm it measured was unstable. That is why "nothing rescued it".

### Why the single-precision switch never ran (ledger K)

The FP32 V-cycle is used only on the shipped attempt (multigrid.cpp, `mf_mgpcg(..., mixed, ...)` at the shipped call); the safe retry hard-codes `mixed=false`. On his parts the shipped attempt runs only on solves 1 to 3, diverges, and is latched off, so every solve that produced a result was FP64. Bit-identical results follow. The 193 s extra in rung 0 (644 s against 451 s) is the doomed FP32 attempt plus its FP64 retry on those three solves, not machine load.

### The measurement (probe on dumped solves, 2026-11-25)

How: a local probe (never committed) dumps the exact inputs of chosen solves from Release `topopt-cli` runs of the two test-P jobs (Top Motor Mount, Stand v4) and of the demo fixture, then re-solves each dump with the solver's own reduced system, hierarchy and coarsest LDLT, swapping only the smoother or the coarse space. Iteration counts are PCG to the run's own tolerance (1e-4 relative). Times are the probe's single-thread ones on a shared machine: compare within a row only, never quote them as run times.

The shipped smoother, per level (stationary V-cycle, energy change of the error per cycle; above 1 = the error grows):

| solve | shipped weight 0.6 | l1 retry | stable Jacobi (4/(3 lambda)) |
|---|---|---|---|
| Top Motor Mount solve 1 / 40 | 2.03 / 1.85 (grows) | 0.84 / 0.84 | 0.75 / 0.75 |
| Stand v4 solve 1 / 40 | 4,726 / 34 (grows) | 0.85 / 0.85 | 0.83 / 0.80 |
| demo solve 9 / 10 | 1.02 / 7.5 (grows) | 0.81 / 0.80 | 0.74 / 0.76 |

PCG iterations, same solve, only the named part changed (geometric = today's halved grid; algebraic = the existing, disarmed `fea_set_mg_algebraic_level1` level 1; c4:k = 4th-kind Chebyshev of degree k):

| solve | today (l1 retry, geometric) | stable Jacobi, geometric | c4:4, geometric | stable Jacobi, algebraic | c4:2, algebraic | c4:4, algebraic |
|---|---|---|---|---|---|---|
| Top Motor Mount solve 1 | 1,560 | 1,225 | 728 | 98 | 73 | |
| Top Motor Mount solve 40 (cold / warm) | 1,584 / 1,495 | 1,227 / 1,131 | 727 / 678 | 107 / 72 | 75 / 51 | 58 |
| Stand v4 solve 1 | not in 2,000 | not in 2,000 | 928 | 481 | 267 | |
| Stand v4 solve 40 (cold / warm) | 554 / 497 | 464 / 419 | 213 / 228 | 181 / 195 | 139 / 110 | 84 |
| demo solve 9 | 250 | 211 | 127 | 69 | 47 | 36 |
| demo solve 10 | not in 2,000 (residual grows to 150x) | same | same | | 88 | |

What separates the two causes (Top Motor Mount solve 40, same code, same smoother):

| field | levels | stable Jacobi | c4:4 |
|---|---|---|---|
| the whole 96x81x50 box solid, geometric | 4 | 87 | 42 |
| the whole box solid, algebraic | 3 | 29 | 24 |
| the part's own domain, every element solid (no contrast at all) | 3 | 1,213 | 715 |
| the part's design as solved | 3 | 1,227 | 727 |

Reading:
1. The shipped smoother is unstable on every solve measured (above). That is the latch, the l1 retry and the dead single-precision path.
2. Stabilising or strengthening the smoother alone buys at most about 2x (1,584 to 727). The wall is the GEOMETRIC COARSE GRID on the part's SHAPE, not the 1e9 stiffness contrast: the same part made fully solid needs the same 1,213 iterations, while the plain box needs 87. Halving the grid cannot follow thin walls, holes and gaps of a part that fills 10 % of its box. PR 283 (2026-08) measured the same thing as energy: the geometric level 1 captured 1.6 % of the solution on a dilute field.
3. The existing algebraic level 1 (aggregates that follow the structure) removes that wall: 15 to 27x fewer iterations on Top Motor Mount and 3 to 7x on Stand v4. It is also better on the plain box once the smoother is stable (24 to 29 against 42 to 87): the August finding that it loses on healthy fields (18 V-cycles to 39 on a 32x16x32 block) came with the shipped smoother, whose weight is unstable on a solid block too (lambda 3.99 here); with a stable smoother it wins on this box.
4. Demo solve 10 is a different case: 8 LOADED pieces have no face path to any support (they hang on void at 1e-9; the connection rule keeps them because they carry load). The geometric solve cannot converge whatever the smoother; the algebraic one converges in 88. Whether the design step that cut them loose should be refused is the optimiser's question, not the solver's (named to TOReview).

## 2. Research (papers named in the brief, and newer work)

| paper | what it says | what it means here |
|---|---|---|
| Aage, Andreassen & Lazarov 2015 (SMO 51:565), code TopOpt_in_PETSc `LinearElasticity.cc` | FGMRES outer (rtol 1e-5); 4 levels, Galerkin coarse operators; on every level the smoother is 4 GMRES steps preconditioned by SOR; coarse level GMRES(30)+SOR | far stronger smoothing than ours (1 Jacobi sweep each side, at an unstable weight). Their method is the reference for "tens of iterations" |
| Amir, Aage & Lazarov 2014 (SMO 49:815) | MGCG for TO; the solve tolerance is relaxed during the optimisation with no loss in the result | a free copy exists (structopt.net.technion.ac.il/files/2015/11/SMOMGCG.pdf); to read before any tolerance change. The trajectory solves already run at 1e-4 (dumps) |
| Lottes 2023 (arXiv 2202.08830); Phillips & Fischer 2022 (arXiv 2210.03179) | 4th-kind Chebyshev smoother: quasi-optimal for the V-cycle bound; better than classical Chebyshev; one-sided V-cycles with doubled order cost the same | the modern smoother to test against damped Jacobi and classical Chebyshev |
| Alexandersen & Lazarov 2015 (CMAME 290:156, arXiv 1411.3923) | spectral coarse basis per agglomerate (K psi = lambda M psi, modes under a threshold, partition of unity); contrast tested 1e-3 to 1e-12; GMRES 4 to 10 iterations; basis rebuilt only when the count rises (7 times in 200 design steps) | the cure if the coarse space, not the smoother, is what fails on dilute designs (TOReview's demo case) |
| Wang, de Sturler & Paulino 2007 (IJNME 69:2441) | ill-conditioning = density ratio x constant-density problem; diagonal rescaling removes the first factor; Krylov recycling across the sequence | the Jacobi scaling is already in the smoother; recycling exists (`recycle.*`, measured 2026-08 in section H) |
| Spillane et al. 2014 (GenEO) | coefficient-independent coarse space from local eigenproblems | `geneo.*` is this, used only in the Jacobi-CG fallback today; settings never swept |
| Behrou et al. 2021 (CMAME 113799, arXiv 2012.02860) | elements with density at or below 0.001 to 0.1 removed from the solve, returned by projection; 3D iteration 91 s to 10.5 s | the "Active Domain" lever; also removes the 1e-9 contrast the coarse grid struggles with |
| Wang, Aage, Wu, Sigmund & Westermann 2025 (SMO 68:174, TOP3D-XL; read in full) | matrix-free GMG, trilinear, Galerkin, damped Jacobi weight 0.65 at nu 0.3 (lambda about 3: just under the bound 2/0.65 = 3.08), Emin 1e-6, CG tol 1e-3 (no visible change against 1e-12); 10-25 iterations per solve on bulky TO domains, 25-200 on porous infill | the same Jacobi recipe as ours, stable only because nu = 0.3; at our nu = 0.39 it diverges, which is cause 1. Their domains are bulky; none is thin-walled like Top Motor Mount (cause 2). Their 1e-3 tolerance is a lever to discuss, not taken |
| Khodak et al. 2026 (PCGBandit, arXiv 2509.08765) | online bandit picks the preconditioner per solve from measured wall; up to 1.5x; break-even about 1,000 solves | a run here has about 200 solves; low priority against fixing the smoother |

## 3. Plan (agreed with the maintainer 2026-11-25)

### In plain English (for Nadim)

The computer spends about three quarters of every run doing one kind of sum, over and over. That is the "solve". The brief asks me to make that sum faster without changing any answer. Six jobs, in this order:

1. **Fix the step that has been overcorrecting.** Today it makes the error bigger, so the solver gives up and uses a slow backup. I'll try two fixes, a simple one and a modern one, at three settings each, on every reference part, and keep whichever is fastest.
2. **One settings card instead of eleven hidden switches.** Today the solver's settings are scattered, and one solve can quietly affect the next. They become one card handed to each solve, so the same job always gives the same answer.
3. **Use every core of the Mac** for the step after each solve, which today runs on one core.
4. **Single precision: keep or delete.** This is a faster, less exact way of doing part of the sum. It never actually ran (it was always switched back off). Once step 1 is fixed it can run, so I measure it once. If it isn't clearly faster, it is deleted.
5. **Two ways of feeding the part to the sum:** read it from a stored list (today), or work it out on the fly. Measure both and keep the faster.
6. **Before-and-after table** on all your reference parts: run time (and how much of it is the solve), the design, the margin, the mass. Same answers, less time, or it doesn't ship.

What you will notice: shorter runs. Nothing on screen changes. Until the table passes, the new behaviour sits behind one switch and today's behaviour stays the default. Once it passes, the switch and the old path are deleted (the rebuild's rule: keep only what works).

When I stop: a change that makes any reference part slower, changes a pass/fail, or changes the design beyond rounding is not adopted. It is reported with its numbers, not forced through.

The side hustle (a better rough map) is separate and comes to you as its own write-up (section 4).

### Technical plan

Switch: `TOPOPT_SOLVER` (read once per solve in multigrid.cpp; unset = today's solver, byte-identical). Values select the settings measured below; the winner becomes the default and the switch and the old path are deleted at close-out.

1. **Smoother (B-05).** New `MgSmoother::Chebyshev4` (4th kind, Lottes 2023 / Phillips & Fischer 2022, degree k, upper bound rho = s x lambda_max(D^-1 A) per level), and damped Jacobi with a per-level weight f / lambda_max. lambda_max is computed per solve by the existing deterministic power iteration (`power_lambda_dinv_a`), so no state crosses solves. Settings: Jacobi 0.6 (today), f = 1.0 / 1.333 / 1.6; Chebyshev k = 2 / 3 / 4. Both smoothers are polynomials in D^-1 A, so pre = post keeps the V-cycle SPD. Measured by replaying dumped solves (first, middle and last solve of rung 0) of every reference part through the production solve (`fea_solve_mgcg_matfree`, production posture, cold and warm): iterations, solve wall (Release, production threads), and whether the latch or the l1 retry engaged. Then a full Release run per reference part, today against the winner.
2. **E-01: one settings value.** A `SolverSettings` value (smoother, weights, sweeps, mixed, threads, recycling, GenEO, parity pad, safe retry, re-arm period, cubic) in fea.hpp, passed to new overloads of the solve entry points. Per-run state (latches, recycle basis, GenEO basis) moves into an explicit run-state object the caller owns, so a solve's result depends only on its inputs, its settings and the state it is handed (test K). The bridge's four entry points keep their signatures as wrappers. Caller edits outside my files (production.cpp, to_run.inc, run_job.cpp, bridge) go to TOReview as exact lines.
   Design (2026-11-25, from reading every setter and caller):
   - What crosses solves today. Settings: threads (`g_mf_threads`, a PROCESS-wide atomic), Galerkin block cache, mixed precision, cubic lattice, recycling (enable, dim, cycle, wrap-multigrid: process-wide atomics), algebraic level 1, parity pad, safe retry, re-arm period (thread-locals), the solve deadline, and the harness tuning (`g_mg_tuning`). Run state: the stagnation latch and the safe-retry latch, counters and log windows (thread-local, reset by `fea_matfree_reset_mg_stagnation_latch` at run start in minimize_plastic.cpp), the Krylov recycle basis (thread-local), the GenEO basis and its lifecycle (`g_geneo`: a PLAIN GLOBAL, neither thread-local nor atomic, so two jobs solving at once in the app share and race on it).
   - Callers that set them (none of them my files): production.cpp (configure_production_options), to_run.inc (observability overrides), run_job.cpp (a scoped recycling/GenEO off), minimize_plastic.cpp (run-start resets), simp.cpp (deadline), the bridge (flexible_squish_fe.cpp posture, flexible_bridge.cpp, bridge.cpp recycle reset).
   - The value: `struct SolverSettings` in fea.hpp, one field per setting above plus the stage-5 smoother (kind, degree, F, safety, iterations); `SolverSettings::production()` holds what configure_production_options sets today, the default constructor what the library does today.
   - The run state: `class SolverRunState` (opaque, fea.hpp), owning the latches, counters, logs, the recycle basis and the GenEO basis. The caller makes one per run and passes it in; a certification or analysis solve gets a FRESH one, so its bytes cannot depend on which solves ran before it (test K), and two jobs in one process share nothing.
   - Entry points: new overloads `fea_solve_mgcg_matfree(..., const SolverSettings&, SolverRunState*)` (and the CG twin). The existing entry points, the bridge's four included, keep their signatures and meaning: they read a thread-local default SolverSettings (which the old setters now write) and a thread-local default run state (which the old resets clear). Then the callers move one by one to passing the value, and the setters are deleted when the last caller has moved.
   - Order: (1) SolverSettings + SolverRunState and the new overloads in my files, old entry points as wrappers, byte-identical (test: every existing test plus test K on two interleaved jobs); (2) the exact caller edits to TOReview for production.cpp, minimize_plastic.cpp, to_run.inc, run_job.cpp, simp.cpp; the bridge changes named to #362 through TOReview; (3) setters removed.
   Phase 1 status (2026-11-25): built in scratch and tested (SolverSettings and SolverRunState, the two new entry points, the old ones byte-identical; test_to_solver_settings 5/5, test_to_solver_run_state 4/4: two interleaved runs each get their own bytes, a fresh state cannot depend on earlier solves, the default state is untouched; the quick existing tests green with it linked in). Goes into the tree after the queued measurement build.
   Phase 2, the callers (only two call the solver: core/src/simp/to_solve.cpp, mine, and the Flexible bridge):
   - simp.hpp (not mine): SimpParams gains `const SolverSettings* solver_settings = nullptr; SolverRunState* solver_run = nullptr;`. to_solve.cpp (mine) passes them to the new entry points when set, else calls the old ones (byte-identical).
   - production.cpp (not mine): configure_production_options fills a SolverSettings with today's production values instead of calling the setters; minimize_plastic.cpp (not mine) owns one SolverRunState per run (replacing the three run-start resets) and hands a FRESH one to every certification / final compliance / analysis solve.
   - to_run.inc and run_job.cpp (not mine): the observability overrides and the scoped recycling/GenEO-off write into that SolverSettings instead of the globals.
   - The Flexible bridge (#362): Posture becomes a SolverSettings value (threads 1, pad auto, algebraic off, GenEO off, recycling off) plus its own SolverRunState, passed to the new entry points; the global flips around its solves go.
   - Phase 3: the setters and the thread-local defaults are deleted when nothing calls them.
3. **S-05: the sensitivity loop on all cores** (to_solve.cpp). Fixed z-slab chunks with partial sums added in slab order, so the bytes do not depend on the thread count. Test: identical bytes at 1 and 6 threads.
4. **Single precision (section K).** With a stable smoother the shipped attempt carries, so the FP32 V-cycle becomes reachable. Give it the same smoother, measure on the reference dumps; keep only if the solve wall drops by 15 % or more with no change in the gate; otherwise delete it (the cycle, the FP32 copies, the setter).
5. **Element product (B-06).** Stored per-element dof numbers (today: 104-byte records, 8-colour scatter, full-vector copies) against a grid stencil that derives the dofs from the voxel index. Settings: 1, 3 and 6 threads each. Measured as fine-apply time and memory on every reference part's fine operator; the faster goes in, the other is deleted.
6. **Reference table and report.** Before and after on all reference parts (04-tests.md): Release run time split into solve and the rest, iterations per solve, margins, mass, test K. Every paper and lever in the brief answered by name: coarse warm start, resolution continuation, GenEO sweep, Active Domain, MG hierarchy dropping per solve. The app-side FlexibleBatchM* tests are named for #362's gate.

Gate for every item: the bridge-way core test and the 17 solver, flexible and simp unit tests green before and after; no verdict changes; designs equal to the solve tolerance; no reference part slower.

Cases the fix is held to, besides test P's two jobs: demo solve 10 (8 loaded pieces cut off from every support, above); the demo job with `TOPOPT_FACE_LOADS=face` on TOReview's branch (7f6c9aaa or later), whose solve 19 has the design in 17 pieces. There, multigrid reaches rel res 136 after 2,500 cycles and the Jacobi-CG fallback stops at its cap of 122,682 iterations at rel res 0.092, so the 0.30 version is refused (TOReview, 11-25). The solver must converge or say plainly why not, never grow the error silently.

PROPOSAL FOR THE REVIEWER (TOReview, 11-25; a change to a ruled definition, so not built until ruled): the connection rule (multigrid.cpp, THE CONNECTION RULE above scan_islands) calls a piece ANCHORED when one of its nodes carries a Dirichlet BC OR a non-zero load. Under self-weight every solid voxel carries a load, so every piece counts as anchored and no floating piece is ever taken out (demo solve 10: "loose pieces at the floor: 0 of 11"); a piece that carries only its own weight then hangs on the 1e-9 void, the near-rigid mode the rule exists to remove (ruling 2026-10-25, "It shouldn't hang at all"). Proposed: anchored = reaches a SUPPORT (an engaged Dirichlet BC or spring) through shared faces. A piece that reaches no support is loose and its own BODY load goes with it (weight with nowhere to go). A piece that carries an APPLIED (face) load and reaches no support is a broken design: solved at the floor like the rest, but counted and reported per solve so the optimiser's step can be judged (the optimiser side is TOReview's). Expectation added to the cases above: with those pieces out, demo solve 10 converges on the geometric hierarchy too.
WRITTEN AHEAD (2026-11-26, scratch only: agent-scratch/tosolver/cr/cr_*.diff, about 30 lines in multigrid.cpp and fea_matfree.hpp, my files): inside `fea_detail::AnchorBySupportOnlyScope` a piece is anchored only through an engaged Dirichlet BC or spring; a loaded loose piece is counted (`loaded_loose`, per solve in mg_loose_stats and in mg_island_census); outside the scope every byte is today's. Test test_to_solver_connection_rule (8 checks, green): a weighted cube floating above a held block is anchored today (0 loose) and loose under the proposal (1 piece, counted as loaded); the solve converges on multigrid (115 cycles; today's 196 on this small case); an UNLOADED floating cube gives the same loose set and identical bytes under both rules. Two points for the ruling: (1) the solver receives ONE load vector, so it cannot tell a piece's weight from an applied load: the write-ahead leaves every load in place (a loose piece's weight then pushes on floor-modulus material). "Its body load goes with it" needs the caller to hand the solve its body loads separately (minimize_plastic builds them in masked_self_weight_loads), not a TOSolver file. (2) fea_loose_pieces (the design census) uses the same classifier, so under the rule a design's loaded pieces that reach no support are counted loose too.
THE CALLER CHANGE ASKED (TOReview agreed 11-26 to carry it after the ruling): the solve is told its BODY load per voxel, so a loose piece's own weight leaves the solve with it. In fea.hpp (TOSolver):
```cpp
// PROPOSAL, with the connection rule "anchored = reaches a support". The solve's
// BODY load described per voxel: voxel_force[e] (N, length voxel_count, 0 where
// nothing is weighed) is the force voxel e puts on its 8 nodes, an eighth each,
// along the unit `direction`. It describes loads the caller ALSO put in the
// solve's `loads`: the solver only ever subtracts it, never adds it.
// Thread-local and depth-counted, like FeaIslandKeepMask; held for a run.
struct FeaBodyLoadScope {
  FeaBodyLoadScope(const std::vector<double>& voxel_force, Vec3 direction);
  ~FeaBodyLoadScope();
  FeaBodyLoadScope(const FeaBodyLoadScope&) = delete;
  FeaBodyLoadScope& operator=(const FeaBodyLoadScope&) = delete;
};
```
In minimize_plastic.cpp (TOReview): beside masked_self_weight_loads, ONE helper from the same weighed tags (THE ONE RULE), `std::vector<double> masked_self_weight_voxel_force(const VoxelGrid&, const DesignMask&, double density, double gravity)` = gravity x density x voxel volume on every voxel masked_self_weight_loads weighs, else 0; the run holds `FeaBodyLoadScope body(force, options.gravity_direction)` wherever design_domain_loads returned self-weight (mode (b); external loads register nothing).
What the solver then does (TOSolver's files, under the rule only): for every loose voxel, its registered force leaves the solve's right-hand side (an eighth off each of its 8 nodes); a piece counts as LOADED loose only where a node's load exceeds its registered weight (an applied load, reported per solve); the removed loads are reported per solve (beside fea_matfree_last_dropped_islands) so to_solve.cpp's compliance and sensitivity use the loads the solve actually carried. Note: in mode (b) the weight covers every weighed voxel of the design envelope, void included (tags, not density), so today every node there is loaded: that is why no floating piece is ever taken out.

## 4. Side hustle: a coarse space that follows the part (outside the brief): round 3 of 3 passed the rule 2026-11-28; LANDED 2026-11-29 on his word ("Yes, land it"), on for every solve

Process (his, 2026-11-25): read all the code, research beyond the surface, a plan with keep / rewrite / throw out, ship and stop criteria, HIS APPROVAL, then implement and test. Waiting time only; never slows sections 3.1-3.6. Blanks [..] fill from the all-parts sweep and the memory check, both queued.

### In plain English (for Nadim)
Every solve works with a detailed map of the part and a rough map with half the detail. Today's rough map is made by halving a grid. That works on chunky, firmly held shapes, but on thin-walled parts it is 4 to 14 times slower, and on a broken design it never finishes. A second kind of rough map, built from the part's own material (the "algebraic" one made in August and switched off), follows thin walls and loose pieces. On a plain block it is 2 to 3 times slower than the halved one, though both are fast there.
Because users can import any shape, we keep both. Each solve first tries the halved map for a short budget of steps (about [20-30]). Most easy shapes finish inside that. If the solve isn't done, it switches that same solve to the material-following map and carries on from where it got to. The choice depends only on that solve, so the same job always gives the same answer. Large software (hypre, from Lawrence Livermore) uses the same idea.
What you'd notice: shorter runs on parts like yours ([..] on Top Motor Mount, [..] on Stand v4), unchanged answers and pass/fail, and no slowdown on plain shapes.
What gets cleaned out: the August idea of switching after three stuck solves (never built, and it would never fire now), and, if the reference runs show they no longer ever help, the old give-up latch and the slow backup solver.
When we stop and delete it: if, after up to three rounds of fixes, two or more reference parts or test shapes run slower than today's halved map with the new fine step, or any pass/fail flips, or its memory at your highest resolution won't fit.

### What the research and measurements found (detail in the notes; all iteration counts, PCG to 1e-4)
| case | halved grid (stage-5 smoother) | algebraic | algebraic, smoothed | keep coarse points next to the part |
|---|---|---|---|---|
| Top Motor Mount solve 40 | 727-1,227 | 58-107 | 42-77 | 337-535 |
| Stand v4 solve 40 | 213-464 | 84-181 | 66-103 | 126 |
| demo solve 9 | 127-211 | 36-69 | 26-35 | 161 |
| demo solve 10 (loaded pieces cut loose) | never | 88 | 42-71 | never |
| plain firmly held block (August's healthy case) | 6-10 | 21-25 | - | - |
| Top Motor Mount's box made solid | 42-87 | 22-29 | - | - |
Also measured: deflating the slow modes is not a cure (dozens of them, not a handful); padding the empty space with soft material cuts the halved grid 5x but makes the system 7.5x bigger; a looser tolerance saves 6-34 %.
Others' work: hypre's hybrid solver (cheap first, switch to AMG when the convergence factor is poor) is the precedent; Peetz & Elbanna 2021 name the idea; learned or run-latched switches (PCGBandit, August's latch) depend on earlier solves, against test K; for one switch mid-solve, restart CG from the current iterate (Notay 2001; Knyazev & Lashuk 2007).

### Technical plan
KEEP: algebraic_coarsen.* (aggregation, rigid-body modes, coarsening control, deterministic, refusal to geometric), build_mf_hierarchy_algebraic, the element-local Galerkin product.
REWRITE: (1) the two smoother refusals in multigrid.cpp narrowed to the point-block smoother; (2) the switch in solve_mgcg_matfree: halved grid for K cycles, then free it, build the algebraic hierarchy, restart PCG from the iterate; an algebraic refusal restarts on the halved grid; a stall reports why; switched / cycles / refusal reported per solve; (3) not my file, exact lines to TOReview: the algebraic prolongator rows as flat CSR (memory, before res 192); (4) optional: smoothed aggregation where memory allows.
THROW OUT: the August latch-switch idea; the stagnation latch, l1 safe retry and its logging, IF the reference runs show zero engagements with the new path (same evidence as the main work's close-out).
SHIP when, on every reference part AND on test shapes beyond them (a plain held block, a chunky part with a hole, a thin-walled bracket, a dilute design, a design with a loaded piece cut loose): solve time below the halved grid + stage-5 smoother; verdicts identical; designs equal to the solve tolerance; test K identical bytes; memory under the cap at res 192 of the largest reference part ([..]); the bridge-way and unit tests green.
STOP (scrap, delete the code) after up to three rounds of fixes if: two or more of those run slower than the halved grid + stage-5 smoother; or a verdict flips beyond tolerance noise; or the algebraic memory at res 192 stays over the cap after the CSR rewrite and the switch cannot be limited to sizes that fit.
Written ahead, at his request (2026-11-25), in SCRATCH ONLY (agent-scratch/tosolver/sw/; not in the tree, deleted if the plan is not approved): the switch in solve_mgcg_matfree (+47/-7 lines), the two smoother refusals narrowed to the point-block smoother, `switch=K` under TOPOPT_SOLVER, and two report fields at the end of CgInfo. Its test (9 checks, green): a plain held block never switches and gives the same bytes as without the switch; a thin-walled bracket with K = 5 switches, converges on multigrid and matches a tight reference to 1.8e-8; repeats identical; off unless asked.
Added 2026-11-26 (his yes, C): `switch=auto`, no fixed K. The halved grid keeps going while every 10 cycles its best residual falls at least 10x (a contraction of about 0.79 per cycle or better; a stable smoother on a chunky held part runs 0.4-0.5); the first missed checkpoint switches. It reuses the solve's own progress window (mf_mgpcg's), so a part the halved grid suits runs the identical iteration and gives the same bytes. Tunable for the sweep as `switchwin=` / `switchgain=`. Test now 14 checks, green on the merged tree: the bracket with `switch=auto` never switches (13 cycles, same bytes); forced at the first checkpoint it finishes in 14 (10 halved + 4 algebraic), energy diff 1.6e-8. The five test shapes of the ship bar (a plain held block, a block with a hole, a thin-walled bracket, a dilute design held at four feet, the same with a loaded cube cut loose) are a scratch program (sw/shapes_bench), run in one hold with every setting.
Measured next (queued): the REAL switch replayed on every reference dump at K = 10 / 20 / 30 / 50 and auto (cheb:2 and jacobi:1.333); the five test shapes; memory at res 128 / 192. The flat-CSR rewrite (memory) is written only if res 192 is over the cap.
CHOICE RULE for the switch point, written 11-26 05:15 before the data (with the smoother B-05 picks): among K = 10 / 20 / 30 / 50 / auto, only settings where NO dump and NO test shape runs more than 5 % slower (wall) than no switch, and none leaves multigrid; of those the lowest total wall; within 5 % of it, `auto` first (no tuning constant, and it adapts to shapes no one has measured: his rule that users import any model), then the larger K (switches less).

MEASURED 2026-11-26 (the REAL switch code, replayed on the reference dumps; CYCLES are the evidence: 1 thread at nice 10 OUTSIDE the lock, TOReview's yes, with the Mac shared, so the wall times are indicative only; timings stay for the lock):
| dump (cold) | stage-5 smoother, halved grid (cheb:2) | switch, auto | switch, K = 10 | jacobi:1.333 halved / auto |
|---|---|---|---|---|
| Top Motor Mount solves 1 / 2 / 5 / 20 / 40 | 994 / 1,070 / 982 / 981 / 984 | 81 / 92 / 82 / 79 / 84 | the same | 1,227 / 1,375 / ... -> 109 / 117 / ... |
| Stand v4 solve 1 | 1,474 | 256 | 256 | |
| Stand v4 solve 20 | 337 | | 144 | |
| Base solves 1 / 5 / 20 | 200 / 199 / 203 | 48 / 47 / 45 | the same | 277 / 269 / 273 -> 59 / 63* / 57 |
| stand at res 64, solves 1 / 5 / 20 | 93 / 77 / 76 | 52 / 48 / 48 | the same | 139 / 112 / 112 -> 71 / 65 / 68 |
| Stand v4 solve 2 | 216 | 258, NOT switched (refused) | 258 | round 1 below |
Every switched solve stayed on multigrid (no l1 retry, no fallback). `auto` switched at its first checkpoint (cycle 10) on every part above and matched K = 10; it never switches on the plain held block or the test bracket. (*K = 10.)
ROUND 1 OF 3 (fix written and tested 11-26, scratch sw/): on Stand v4 solve 2 the algebraic level was REFUSED; round 0 then rebuilt the halved grid and RESTARTED PCG, 258 cycles against 216 (+19 %), so "a refusal is never worse than today" was false as built. Now the algebraic hierarchy is built BESIDE the halved one at the checkpoint (a SwitchProbe in mf_mgpcg); built: the halved one is freed and PCG restarts on the algebraic one; refused: the SAME PCG carries on untouched. Test test_to_solver_switch now 17 checks, green: refused at K = 5 gives identical bytes and cycles to no switch (13 = 13). Cost: peak memory during the attempt is both hierarchies. Still to find: why that solve's algebraic level was refused (its stderr was discarded; replayed again with round 1).
MEMORY MEASURED (mem.sh under the lock, 11-26 ~22:00; the algebraic level 1 built from solve 1 of each job): Top Motor Mount res 128: used, adds 108.5 MB (323 B/DOF, 352k fine DOFs); res 192: used, adds 335.9 MB (322 B/DOF, 1.09M DOFs). Stand v4 (the largest part) res 128: adds 390.9 MB (243 B/DOF, 1.69M DOFs); res 192: adds 1,295 MB (242 B/DOF, 5.60M DOFs). All UNDER the 2 GB cap: the flat-CSR rewrite is NOT needed and is not written. But Stand v4's algebraic hierarchy is REFUSED at both resolutions by COARSENING CONTROL, not memory: "level 4 (res 128) / level 3 (res 192) rejected: coarsening ratio 1.80 / 1.76 < 2.0", and the WHOLE algebraic hierarchy is thrown away for one deep level (very likely Stand v4 solve 2's refusal in the sweep). ROUND 2 candidate (not written; part of the plan for his approval): keep the levels above the first that fails the ratio test when the last kept level fits the coarsest direct solve, instead of refusing everything.
Still to come: the rest of the dumps (demo, Pressing, Pillow Blocks, stand at 128), the five test shapes, the timed replays under the lock. Also on the list (TOReview 11-26): the made sample hook at res 64 (26k elements, loaded pieces at the floor), where today's shipped and l1 multigrid diverge (rel res 2.1e3 / 3.9e2) and the Jacobi-CG fallback runs 30k-106k iterations: its solves 1 / 309 / 316 are to be dumped from TOReview's local build source and replayed with cheb:2, the switch and the support-only rule.

### Round 2, measured 2026-11-28 under the lock (timed, the Mac to itself): failed the rule; he said "try one more round"

**In plain words (for Nadim).** We took 40 real solves from the reference parts (each one solve copied out of a real run) and ran each again with and without the switch, timed. Settings: today's new smoothing (cheb:2), switch `auto`.
- **About 7 times faster overall**: 938 s for all 40 without the switch, 128 s with it. Top Motor Mount's solves drop from about 8 s to about 1.2 s each. Stand v4's first solve drops from 53 s to 13 s.
- **It fixes the solves that go badly today.** 6 of the 40 (from the demo part and the made test hook) need today's emergency retry, and 5 of those then fall back to the slow backup solver. They take 38 s to 5 minutes each. With the switch, all 6 finish normally in 1 to 15 s.
- **Same answers.** Where both finish, the results agree within the solve's own tolerance. On the test shapes the largest difference is 3 parts in 10 million.
- **But three cases run slower, which breaks the rule we set before measuring** (no case more than 5 % slower):
  - Stand v4 solve 2 takes 9.0 s without the switch and 10.8 s with it (+19 %). The switch builds the second map, the map is refused (one of its deep layers fails a quality check), and the try is wasted time.
  - The "dilute" test shape takes 2.6 s without and 3.6 s with (+38 %). The second map barely helps on it (45 rounds where 50 were left), so its set-up cost is not repaid.
  - One stand solve at res 64 takes 0.59 s without and 0.63 s with (+7 %).
- The plan allows up to 3 rounds of fixes before the switch is deleted. This was round 2. (Round 1, 11-26: the second map is built beside the first, so a refused map costs no restart. Round 2, 11-26: switch only when at least 100 more rounds are predicted. Measured here, that gate never held back: on most solves the error rises during the first 10 rounds, so every prediction was "never finishes" and `auto` behaved exactly like K = 10.)

**Your decision:** a second round of fixes (two targeted changes, then one more timed run, about 1.5 hours), or stop and delete the switch now. My suggestion: one more round, because the gain on your parts is large. If two or more cases are still slower after it, it gets deleted, as the rule says.

| setting (cheb:2) | total rounds, 40 solves | total time | solves switched | needed the retry or the backup solver | slower than no switch (> 5 %) |
|---|---|---|---|---|---|
| no switch (today) | 39,718 | 938 s | 0 | 6 | - |
| K = 10 | 7,845 | 128 s | 38 | 0 | 2 solves + 2 shapes (hook_c/1, standv4/2; hole, dilute) |
| K = 20 | 8,150 | 133 s | 37 | 0 | 3 solves + 1 shape |
| K = 30 | 8,507 | 138 s | 37 | 0 | 5 solves + 1 shape |
| K = 50 | 9,133 | 146 s | 37 | 0 | 7 solves + 1 shape |
| auto | 7,845 | 128 s | 37 | 0 | 2 solves + 1 shape (6d9b535f/20 +7 %, standv4/2 +19 %; dilute +38 %) |

The same with jacobi:1.6 (a check that the result is not tied to one smoother): 922 s → 143 s with `auto`, 6 → 0 off multigrid. The five test shapes, `auto`: block 6 = 6 rounds, not switched; hole 19 = 19, not switched; bracket 217 → 30 rounds, 0.9 → 0.3 s; dilute 60 → 55, 2.6 → 3.6 s; loose 285 → 60, 7.8 → 3.7 s. Answers within 3e-7 of no switch on every shape and setting. Raw: agent-scratch/tosolver/diag/switch/all.txt and shapes.txt (summarised by agent-scratch/tosolver/py/switch_table.py).

By the CHOICE RULE written before the data, no setting qualifies (Stand v4 solve 2 is +19 % at every K). By the STOP rule, `auto` has 2 cases clearly slower (Stand v4 solve 2, dilute) plus one at +7 %. His word (11-28 ~13:50): "The gains are too big to delete. Try one more round." The candidates as written before round 3 (what was built differs; see round 3 below):
1. Stand v4 solve 2: keep the algebraic levels above the first one that fails the coarsening-ratio test, when the last kept level fits the coarsest direct solve, instead of refusing the whole hierarchy (the 11-26 candidate). A refused build would then be rare. Its cost (1.2 s here) is the 19 %.
2. dilute and the res-64 stand solve: switch only when the halved grid is clearly stuck. `auto` now switches below a 10x drop per 10 rounds (about 0.79 per round). Those two converge at about 0.86-0.89 per round, while every solve the switch rescues runs at 0.95 or slower. The candidate is a contraction of about 0.9 (switchwin=10, switchgain=2.9, keys that already exist, so no new code), measured, not assumed.
Then one timed hold: the 40 solves and the five shapes, the same table. Ship only if nothing is more than 5 % slower. Delete if two or more are.

### Round 3 (the last of three), measured 2026-11-28 17:40-18:07 under the lock (timed, the Mac to itself): passes the rule; he said "Yes, land it" (landing below)

**In plain words (for Nadim).** The same 40 real solves and the same five test shapes as round 2, each run with and without the switch, timed.
- **Nothing is slower.** The rule set before measuring allowed no solve or shape to run more than 5 % slower. The worst here is 2.6 % slower, on a solve that does not switch at all and runs the identical rounds: that is the Mac's timing noise, not the switch.
- **The speed-up is kept**: 889 s for all 40 without the switch, 129 s with it (about 7 times faster; round 2 was 128 s). Top Motor Mount's solves go from about 7.8 s to 1.3 s each; Stand v4's first solve from 53.5 s to 13.5 s.
- **The 6 solves that go badly today all finish normally**: 0.7 to 15 s each, against 33 s to 5 minutes today (where they need the emergency retry and the slow backup solver).
- **Round 2's three slow cases are fixed:**
  - Stand v4 solve 2: its second map is now built. Before, one deep layer of the map was 4 % too big for its quality check, and the whole map was thrown away. Now the layers above it are kept. Result: 216 rounds become 140, and the time is 8.9 s against 9.0 s, so it breaks even (the map takes about as long to build as the rounds it saves).
  - The "dilute" test shape no longer switches: it was already finishing steadily, and the switch now fires only when the plain map is predicted to need at least 100 more rounds. 2.6 s both ways.
  - The stand solve at res 64 no longer switches: 0.6 s both ways.
- **Same answers.** A solve that does not switch runs the identical rounds to the identical result. On the two test shapes that switch, the answers differ by at most 3 parts in 100 million.
- 32 of the 40 solves switch (37 in round 2). The 8 that stay on the plain map are the ones it already handles well.

**Your decision:** land the switch in the solver, on for every solve, or not now. Landing means three steps:
1. The tested code goes from scratch into the solver: my files, plus two small changes in a file that belongs to TOReview, which TOReview reviews.
2. One full run of each of your 8 reference parts with the switch on, under the lock, to confirm each part ends with the same pass/fail and the same design within the solve's tolerance (the ship rule). Today's runs take about 2 hours for all 8; with the switch, less.
3. Then the failure notice you asked for (the cause in plain words, plus the model edit that fixes it), planned first and shown to you.
Whole path: about half a day of my work and machine time, plus TOReview's review; the lock is shared, so it can take longer. My suggestion: land it.

| setting (cheb:2) | total rounds, 40 solves | total time | solves switched | needed the retry or the backup solver | slower than no switch (> 5 %) |
|---|---|---|---|---|---|
| no switch (today) | 39,718 | 889 s | 0 | 6 | - |
| round 2 `auto` (above) | 7,845 | 128 s | 37 | 0 | 2 solves + 1 shape |
| round 3 `auto` | 8,269 | 129 s | 32 | 0 | none (worst +2.6 %, a solve that does not switch) |

| case | no switch | round 3 `auto` |
|---|---|---|
| Top Motor Mount solves 1 / 2 / 5 / 20 / 40 | 994 / 1,070 / 982 / 981 / 984 rounds, 7.7-8.3 s | 91 / 100 / 93 / 88 / 94 rounds, 1.2-1.4 s |
| Stand v4 solves 1 / 2 / 5 / 20 / 40 | 1,474 / 216 / 310 / 337 / 334 rounds; 53.5 / 8.9 / 12.5 / 13.3 / 13.1 s | 266 / 140 / 127 / 159 / 159 rounds; 13.5 / 9.0 / 8.1 / 9.2 / 9.2 s |
| the 6 solves that go badly today (demo 10, 12; hook 2, 310, 316, 317) | 3,500-7,000 rounds, retry + backup solver; 33-301 s | 91-2,425 rounds on multigrid; 0.7-14.8 s |
| solves that do not switch (stand at res 64 x 3, Pillow Block L x 3, hook 1, plain block) | identical rounds | identical rounds |
| test shapes: block / hole / dilute | 6 / 19 / 60 rounds | the same, not switched |
| test shapes: bracket / loose | 217 / 285 rounds; 0.9 / 8.1 s | 40 / 76 rounds; 0.3 / 4.1 s |

What round 3 changed (scratch agent-scratch/tosolver/sw/, diffs sw_multigrid.cpp.diff, sw_fea_matfree.hpp.diff, sw_algebraic_coarsen.cpp/.hpp.diff; round 2 kept as *.round2):
1. The `auto` rule (multigrid.cpp, SwitchProbe). Traces of every dump (diag/r2/hist.txt) showed the PCG residual 2-norm rises 1.1-14x over the first 10 cycles on most solves, healthy or stuck, so the first window predicts nothing. Now: the first window is skipped; from cycle 20, at each window, rho = the fastest per-cycle contraction among the last 3 windows; attempt the switch when the cycles predicted to reach the tolerance, log(tol / best) / log(rho), are at least 100 (`switchmin`). A solve where the halved grid is converging (6d9b535f, dilute, Pillow Block L, hook 1) never attempts it, so its PCG is byte-identical to no switch. Chosen offline on the round-2 traces (py/gate_eval.py) before this timed run.
2. The stalled bottom (algebraic_coarsen.cpp/.hpp, NOT MY FILE: exact lines go to TOReview). When the coarsening control rejects a level, the hierarchy is no longer refused if the last level fits kAlgBottomCap = 2 x the direct-solve cap (12,000 DOFs); it stops there and keeps the levels above. Stand v4 solve 2: 67,158 -> 10,390 -> 6,239 DOFs (ratio 1.67 < 2.0, 4 % over the 6,000 cap) was refused whole; now 4 levels, built in 365 ms, bottom 6,239. build_hierarchy_from_prolongators takes that cap for the algebraic path only; the halved grid's cap is unchanged.
Tests: test_to_solver_switch 19 checks, 0 failures (diag/switch3/test.txt): plain block never switches (11 = 11 cycles); bracket refused at K = 5 gives the same bytes; bracket `auto` 13 cycles, not switched; forced at the first checkpoint 14 (10 + 4), energy diff 1.6e-8; round 3: dilute 44 = 44, not switched; loose 80 -> 48, switched at 20. Raw: diag/switch3/all.txt, shapes.txt, table.md.
Before landing: strip the scratch-only TOSOLVER_SWITCH_TRACE / TOSOLVER_SWITCH_NEVER code; the unit and bridge-way suites; the same-bytes check against the OLD build on the stand at res 64 AND the scenario job (the stand at res 64 does not switch, so it should hold); the 8 reference runs with the switch on (verdicts identical, designs equal to the solve tolerance); memory at res 192 (measured 11-26: the algebraic hierarchy adds 1,295 MB on Stand v4, under the 2 GB cap; during the attempt both hierarchies are held).

### Landed, 2026-11-28 19:15 to 2026-11-29 01:15 (his word 11-28: "Yes, land it")

**In plain words (for Nadim).** The switch is now part of the solver and on for every solve. Before it went in, four checks:
- **Your 8 reference parts, each run in full with the switch on.** All 8 end exactly as before: the same pass/fail, the same versions, the same volumes. The strength margins match to within 0.01 (the solver's own tolerance moves the design path a little). None needed the emergency retry or the slow backup solver.
- **Faster overall: 7,702 s become 4,586 s (40 % less) for all 8.** Top Motor Mount: 48 minutes become 18. Stand v4: 59 minutes become 36. The parts that were already quick stay quick.
- **Two quick parts show more wall time (the stand at res 64 +23 %, Pillow Block L +17 %), but they did the identical work.** The switch never fires on them: the same rounds, and the same processor time to within 3 %. The Mac was busier during these runs (another agent's small job ran beside them), so the parts waited longer for the processor. That is the Mac, not the switch.
- **The same bytes where the switch does not fire:** the stand at res 64 gives byte-identical files and design steps against the build without the switch, and so does the scenario job.
- **The demo test that held up release 25 (cli_demo) passes:** all 89 checks in 128 s, where the old solver failed 12 of them after 1,767 s. TOReview asked for this check first.
- **The cost is memory.** While a solve switches, both maps are held for a moment: peak memory rises by up to 0.4 GB on your largest parts (Stand v4 1.2 -> 1.6 GB). That stays under the 2 GB cap.

Commits: db0473a8 (TOReview's file algebraic_coarsen.cpp/.hpp, ONLY the stalled-bottom lines, on their ruling 11-29 04:04Z: one separate commit, reviewed by them at the merge); ceb14fc3 (the switch: multigrid.cpp, fea_matfree.hpp, matfree.cpp, fea.hpp, test_to_solver_switch.cpp and its registration); 5c6b5b9d merges TOReview's tip adf8eef6. The scratch-only TOSOLVER_SWITCH_TRACE / TOSOLVER_SWITCH_NEVER code was not carried over. The on/off is `SolverSettings::mg_coarse_switch` (default on), `fea_set_mg_coarse_switch` / `fea_mg_coarse_switch_enabled`. `CgInfo::coarse_switched` and `coarse_switch_cycles` report the cycle it switched at (negative: tried and refused). The switch stays off under algebraic level 1, cubic elements and the pre-stage-5 smoother. A test-only hook (`fea_detail::g_test_refuse_algebraic`) forces a refusal.

Tests on the switch commit, before the merge (Release, outside the lock): the 33 solver, Flexible and engine tests all pass with the switch on by default (test_to_solver_switch 23 checks, 0 failures: the default is on, a setting snapshot carries off/on, a plain block never switches and gives the same bytes, the bracket switches at K = 5 with an energy difference under 1e-4 and repeats identically, a refused build gives identical bytes and cycles, reported as -5, dilute does not switch, loose switches and saves cycles). The Flexible squish tests are green with the switch on. #362's Flexible batch gate decides; the bridge can call `fea_set_mg_coarse_switch(false)` around its solves if it must.

Same bytes (under the lock, 21:08 and 23:25): the stand at res 64 (6d9b535f), the OLD build (HEAD 3765f4d2, committed core, no switch) against the switch build. variant_068.stl and variant_068_alpha.f64 are byte-identical, and so is iterations.csv without its timing columns. test_scenario_weights in both builds: rc 0 and the same whole log, timing lines left out.

cli_demo (release 25 item 5, under the lock 23:17-23:19, test_cli on 5c6b5b9d, environment unset = release 25's face loads, size strength, lower shown): "all 89 checks passed", rc 0, 128 s, peak 366 MB. All three versions accepted (vf 0.70 / 0.50 / 0.30, margins 1176 / 437.4 / 66.13). Every solve stayed on multigrid: no safe retry, no Jacobi-CG fallback, at most 382 rounds a solve. An algebraic hierarchy was built (709 aggregates, 2 levels). TOReview's run on the pre-stage-5 smoother: 12 of 82 failed, 1,767 s, and solve 19 at vf 0.30 stalled even in Jacobi-CG (122,682 iterations, rel res 0.178). Chebyshev without the switch was not run on it.

The 8 reference parts (under the lock, one part per hold, 23:25-01:15; `ref/switch` against `ref/cheb:2`, the close-out's "new" column, both Release, 6 threads; py/ref_table.py):

| part | wall, cheb:2 -> switch | CPU (user) | design steps | CG rounds a solve (mean, max) | off multigrid / retries / fallbacks | peak memory | versions (volume, margin) |
|---|---|---|---|---|---|---|---|
| stand at res 64 (6d9b535f) | 60 -> 74 s (Mac busier) | 109 -> 113 s | 40 = 40 | 42, 93 = | 0 / 0 / 0 | 0.2 GB | 0.774 m4.70 =, same file bytes |
| Base | 87 -> 86 s | 190 -> 175 s | 40 = 40 | 146, 200 -> 130, 192 | 0 / 0 / 0 | 0.2 -> 0.3 GB | (no verdict) |
| Pressing | 302 -> 279 s | 830 -> 780 s | 40 = 40 | 138, 244 -> 112, 144 | 0 / 0 / 0 | 0.7 -> 0.8 GB | (no verdict) |
| Pillow Block L | 203 -> 237 s (Mac busier) | 313 -> 314 s | 40 = 40 | 55, 84 = | 0 / 0 / 0 | 0.4 -> 0.5 GB | (no verdict) |
| Pillow Block R | 230 -> 209 s | 357 -> 323 s | 40 = 40 | 77, 112 -> 76, 106 | 0 / 0 / 0 | 0.4 -> 0.5 GB | (no verdict) |
| stand at res 128 | 417 -> 429 s | 977 -> 948 s | 40 = 40 | 75, 161 -> 68, 113 | 0 / 0 / 0 | 1.0 -> 1.3 GB | 0.743 m2.40 = |
| Top Motor Mount | 2,868 -> 1,099 s | 6,731 -> 2,806 s | 200 -> 190 | 964, 1,119 -> 75, 113 | 0 / 0 / 0 | 0.9 -> 1.0 GB | 0.680 m1.64 =, 0.520 m1.66 -> 1.65, 0.380 m1.67 -> 1.68, 0.260 m1.69 = |
| Stand v4 | 3,535 -> 2,173 s | 9,166 -> 5,238 s | 160 -> 150 | 304, 1,474 -> 135, 266 | 0 / 0 / 0 | 1.2 -> 1.6 GB | 0.679 m1.90 -> 1.91 |
| all 8 | 7,702 -> 4,586 s | 18,673 -> 10,698 s | | | 0 / 0 / 0 | | the same pass/fail |

Raw: agent-scratch/tosolver/ref/switch/<part>/, clidemo_then_landing.out, logs/r25_cli_demo.log, samebytes/.

Next (his words 11-28): the failure notice. When a part still cannot be solved, the user gets the cause in plain words plus the model edit that fixes it. The plan goes to him and TOReview first, because the app is not my file.

## 5. Stage report (filling in as measurements land)

### Where the stage stands (2026-11-27 ~03:00 EST), in plain English (for Nadim)
- WHY SOLVES WERE SLOW: the step that smooths the error each round was unstable on your parts (it made the error grow), so every run fell back to a slow backup on almost every solve (43 of 44 saved solves). Fixed: a stable smoother (Chebyshev degree 2) is the ruled new default. On the same saved solves it halves the solving time (745 -> 428 s in total) and every one of them stays on the fast method except one broken demo design.
- WHAT IS IN THE PROJECT (merged by the lead): the solver's settings travel as one bundle (no setting can leak between jobs); a leaner core calculation (9-14 % faster at 3-6 cores, half the memory); the loose-piece rule (a piece cut off from every mount with a real load on it is refused at once, in plain words, instead of a 45-minute struggle); a test on made-up shapes beyond your parts.
- WHAT WAS TRIED AND DROPPED: single precision (saved 12 %, the bar was 15 %; deleted at the close-out); a grid-stencil core calculation (not faster where it counts); running the design update on all cores (it changed a scenario job's result in the last digits; withdrawn the same night it was found).
- STILL RUNNING: the before-and-after table on all your parts (today's solver, then the new default), one part per turn on the shared lock. When it passes, the new default is switched on (ready, tested, 26 solver tests green) and the old smoother is deleted.
- THE SIDE PROJECT (the switch to a coarse map that follows the part): round 3 of 3 (2026-11-28) is about 7 times faster on 40 real solves (889 s -> 129 s), fixes the 6 solves that go badly today, and no solve or test shape is slower. LANDED 2026-11-29 on your word: your 8 reference parts end the same, in 4,586 s instead of 7,702 s, and the release 25 demo test (cli_demo) passes with it (section 4, "Landed").

### Reference table, before and after (Release, his jobs read in place; one part per lock hold; finished 2026-11-28 03:23 EST)
In plain English (for Nadim): the new smoothing needs about half as many rounds per solve on every one of your eight parts, and no run fell back to the slow backup or to the simple solver even once (today: 5 retries per run, 2 of them for good). Seven of eight runs got faster: 2 to 48 % less time, depending on how much of the run is solving. Stand v4 took 11 minutes longer, because it took 160 design steps instead of 140 to reach the same answer; each step costs the same computer time as before (57 against 58 s). Every part that ends in a version ends in the same one: the same volume, and margins equal or 0.01 apart.

| part | run time, today -> new (solve share) | design steps | rounds per solve, mean (max), today -> new | retries (kept for good), today -> new | versions: volume, margin (today -> new) | peak memory |
|---|---|---|---|---|---|---|
| Base | 166 -> 87 s (71 -> 60 %) | 40, 40 | 275 (378) -> 146 (200) | 5 (2) -> 0 | no version either way (too weak as drawn) | 0.2 GB |
| Pressing | 360 -> 302 s (39 -> 31 %) | 40, 40 | 245 (428) -> 138 (244) | 5 (2) -> 0 | no version either way | 0.8 -> 0.7 GB |
| Pillow Block L | 207 -> 203 s (34 -> 28 %) | 40, 40 | 104 (154) -> 55 (84) | 5 (2) -> 0 | no version either way | 0.4 GB |
| Pillow Block R | 265 -> 230 s (39 -> 33 %) | 40, 40 | 139 (207) -> 77 (112) | 5 (2) -> 0 | no version either way | 0.4 GB |
| 6d9b535f (stand, res 64) | 89 -> 60 s (41 -> 31 %) | 40, 40 | 81 (138) -> 42 (93) | 5 (2) -> 0 | 0.773 m4.70 -> 0.774 m4.70 | 0.2 GB |
| Stand, res 128 | 563 -> 417 s (48 -> 39 %) | 40, 40 | 153 (277) -> 75 (161) | 5 (2) -> 0 | 0.743 m2.40 -> the same | 0.9 -> 1.0 GB |
| Top Motor Mount | 3155 -> 2868 s (62 -> 60 %) | 180 -> 200 | 1585 (1747) -> 964 (1119) | 5 (2) -> 0 | 0.680/0.520/0.380/0.260 at m1.64/1.65/1.67/1.69 -> the same, 0.520 at m1.66 | 0.8 -> 0.9 GB |
| Stand v4 | 2882 -> 3535 s (72 -> 70 %) | 140 -> 160 | 496 (2418) -> 304 (1474) | 5 (2) -> 0 | 0.679 m1.89 -> 0.679 m1.90 | 1.3 -> 1.2 GB |

- Totals: 7,687 s today, 7,702 s new; without Stand v4, 4,805 -> 4,167 s (13 % less). Solves off multigrid: 0 in all 16 runs; Jacobi-CG fallbacks: 0 in all 16 runs.
- Stand v4, read: the time is the 20 extra design steps (the solves differ in the last digits, so the design takes another path to the same volume and margin). Per step: wall 20.6 -> 22.1 s, CPU 58.0 -> 57.3 s; the Mac was shared during the new run (CPU/wall 2.6 against 2.8). Its rounds per solve fell 39 % with no fall in CPU per step, the one part where a round got dearer; not chased (lean ruling, 11-28). The side project's algebraic coarse level is the measured lever for this part (4-12x fewer rounds on the thin-walled parts).
- The four coarse warm-start runs (base, pressing, Pillow Block L, Top Motor Mount with warm_start.coarse) are under "Levers": no gain, it stays off.

### Close-out (2026-11-28)
In plain English (for Nadim): the new smoothing is now what every solve uses, and the temporary switch used to compare it with the old one is gone.
- Default: MgTuning's smoother is the 4th-kind Chebyshev of degree 2 (static_assert and test_mg_tuning updated); the assembled reference solve (fea_solve_mgcg) takes the same per-level lambda bounds; the algebraic level accepts it (it refuses only the point-block smoother).
- Deleted: the stage switch TOPOPT_SOLVER (parse_stage5_solver, Stage5SolverScope). The pre-stage-5 fixed-weight Jacobi stays reachable only through the tests-only mg_set_tuning. The harnesses per_iter_probe and block_frag_probe read their own, unrelated TOPOPT_SOLVER ("jc" = Jacobi-CG) and are untouched.
- Tests: to_solver_smoother and to_solver_shapes select their settings with mg_set_tuning (to_solver_smoother now checks that the default is cheb:2 byte for byte). mg_safe_retry, loose_pieces and loose_review pin the pre-stage-5 smoother, because the paths they check (the l1 retry, the latch, the Jacobi-CG fallback's errors) are reached only when the shipped cycle stalls, and the new default no longer stalls on their fixtures. 32 solver, Flexible, simp, parity and observability tests green (Release, separate build dir).
- Not deleted, for the reviewer's word: the l1 retry, the stagnation latch, the Jacobi-CG fallback and GenEO. None engaged in the 16 reference runs; they remain the safety net for imported models nobody has measured.

### Tests moved from failing to passing
- New: to_solver_bridge_way (12), to_solver_smoother (74, three settings each of per-level Jacobi and Chebyshev, converge on multigrid without the l1 retry); with b9f53d5b: to_solve_threads (6, S-05: identical bytes at 1/3/6 threads), to_solver_reduced_apply (6, B-06: the reduced product equals the full-length one byte for byte), to_solver_settings (5) and to_solver_run_state (4) (E-01: a passed setting reaches the solve and leaks nowhere; two runs' states stay apart). E-01 phase 2 (6dd4d9ab): the same 24 tests green, test_simp's 198 checks included.
- Today's solver on his parts: the shipped V-cycle diverges on solves 1-3 and latches; with the stage-5 smoother it carries every solve measured (replays, all reference dumps: to fill).

### The open choices, settled with their settings
- Smoother (B-05): damped Jacobi F/lambda at F = 1.0 / 1.333 / 1.6 against 4th-kind Chebyshev K = 2 / 3 / 4, on every reference dump (to fill from measureB). The stall rule: 1,000 cycles, then 2x per 500 (measured on Top Motor Mount, commit 49f28890).
  DECISION RULE, written 11-26 05:15 before the data: among the settings with NO solve off multigrid, failed or sent to the l1 retry on any dump, the lowest total wall (cold + warm, all dumps) wins; settings within 5 % of it are a tie, broken by fewer total fine operator applies (matvecs, the machine-independent cost), then by the simpler smoother (Jacobi before Chebyshev, lower degree first). If no setting is clean on every dump, the one with the fewest such solves, then the same order.
  RESULT (measureB, under the lock 11-26 17:42-18:42, Release, production threads; 44 solves = 9 parts x solves 1 / 5 / 20, cold and warm; table agent-scratch/tosolver/diag/replay/table.md):
  | setting | total cycles | total wall | fine applies (matvecs) | solves off multigrid / l1 |
  |---|---|---|---|---|
  | today | 37,212 | 745 s | 215,560 | 43 of 44 |
  | jacobi:1.0 | 25,953 | 563 s | 170,907 | 3 (demo solve 10 cold + warm, Stand v4 solve 1 cold) |
  | jacobi:1.333 | 23,310 | 467 s | 160,335 | 2 (demo solve 10 cold + warm) |
  | jacobi:1.6 | 22,092 | 435 s | 155,463 | 2 (the same) |
  | cheb:2 | 18,953 | 428 s | 156,860 | 2 (the same) |
  | cheb:3 | 16,654 | 454 s | 168,673 | 2 (the same) |
  | cheb:4 | 15,863 | 500 s | 184,862 | 2 (the same) |
  No setting is clean: demo solve 10 (8 LOADED pieces cut off from every support) leaves multigrid under every smoother; that solve is the connection rule's case (refused at once under the ruled form) and the switch's (the algebraic level converges it). Fewest such solves: 2, five settings. Lowest wall among them: cheb:2 428 s; within 5 %: jacobi:1.6 (435 s, +1.6 %). Tie broken by fewer fine applies: jacobi:1.6 (155,463 against 156,860). CHOSEN: jacobi:1.6 (damped Jacobi at weight 1.6 / lambda per level). Today's smoother: 43 of 44 solves off the shipped cycle; the chosen one halves the total wall (745 -> 435 s) and fine applies (-28 %).
  Flagged, not overridden: the tie-break margin is under 1 % (noise), and weight 1.6 sits nearer the stability edge than Chebyshev (stable while 1.6 x lambda_true / (1.1 x lambda_estimate) < 2, i.e. while the 12-step power estimate is within 27 % of the true lambda; power iteration estimates from below). Jacobi at 1.0 already failed one solve (too weak). The five test shapes beyond his parts and the timed switch sweep now run jacobi:1.6 and cheb:2 side by side (the before-and-after table runs today and jacobi:1.6); if jacobi:1.6 leaves multigrid on any shape or dump where cheb:2 does not, cheb:2 replaces it (stated here before those runs).
  RULED (the reviewer, 11-27 00:22 UTC, maintainer-approved): THE DEFAULT IS cheb:2. A tie under 1 % goes to robustness: the 12-step power estimate reads the largest eigenvalue from below and weight 1.6 leaves the least room for that; Chebyshev is the standard robust smoother (Adams, Brezina, Hu & Tuminaro 2003, https://www.osti.gov/servlets/purl/1122232). jacobi:1.6 stays measured beside it. The before-and-after table's "after" runs use cheb:2.
- Element product (B-06): stored dofs (today, full-length copies) / reduced numbering with a spare slot (B2, B3) / grid stencil (C), at 1 / 3 / 6 threads (to fill from measureC).
  MEASURED (measureC, under the lock 11-26 ~21:30; ms per fine apply summed over 8 reference parts' solve 20; every layout gives identical bytes):
  | threads | A (today) | B | B2 | B3 (in the tree, b9f53d5b) | C (grid stencil) |
  |---|---|---|---|---|---|
  | 1 | 47.5 | 49.5 (+4 %) | 44.7 (-6 %) | 47.5 (0 %) | 54.7 (+15 %) |
  | 3 | 40.3 | 37.2 (-8 %) | 36.4 (-10 %) | 36.7 (-9 %) | 41.3 (+3 %) |
  | 6 (production) | 36.9 | 29.9 (-19 %) | 30.8 (-16 %) | 31.9 (-14 %) | 28.9 (-22 %) |
  Memory summed: A 162 MB, B 74 MB, C 55 MB (with its node map). DECIDED: B3 stays; C does not go in. C leads by about 9 % over B3 at 6 threads only, inside this run's noise (single parts swing by up to 40 % between layouts at 6 threads), and is 15 % slower than today at 1 thread, where the Flexible bridge solves (its Posture sets 1 thread). B3 is as fast as today at 1 thread, 9-14 % faster at 3 and 6, with the full-length copies gone. A remains only for systems with cubic elements or springs (unchanged); C exists only in the scratch bench, so nothing is deleted from the tree.
- Single precision (section K): FP32 against FP64 cycle, same iterations; keep only at >= 15 % solve wall (to fill from measureC). The FP32 cycle had no Chebyshev (mixed was refused whenever Chebyshev was selected), so it is measured with the same smoother: an FP32 Chebyshev written in scratch (agent-scratch/tosolver/fp32/, a 75-line diff to multigrid.cpp; test test_to_solver_fp32_cheb, 10 checks green: cheb:2 13 cycles in both precisions, energy diff 6.6e-12) and timed on every reference dump (fp32time.sh). It goes into the tree only if FP32 is kept.
  MEASURED (under the lock 11-26 ~21:40; solve 20 of 8 reference parts, cold, production threads; iterations identical in both precisions everywhere): with the ruled default cheb:2, FP64 44.0 s -> FP32 38.5 s, -12 % (per part -7 % to -18 %); cheb:3 -16 %; jacobi:1.6 -24 % (79.2 -> 60.5 s, but its Top Motor Mount row alone is -56 %, an outlier). DECIDED by the rule written before the data: with the default smoother the saving is under 15 %, so SINGLE PRECISION IS DELETED (the FP32 cycle, the FP32 copies, the setter and its job / observability field) and the scratch FP32 Chebyshev never enters the tree. The deletion touches non-TOSolver files (to_run.inc, run_job.cpp, observability.{hpp,cpp}, job.hpp, test_mixed_precision.cpp, harnesses): asked of TOReview as one mixed-precision-lines-only commit, as with E-01 phase 2.

### Refused, and the rule
- S-05 (the sensitivity loop on all cores): WITHDRAWN 11-27 (e98b10a3). Its parallel loop was identical across thread counts but not to the serial loop's bytes: inside the worker lambda the compiler contracted multiply-adds differently, and a SCENARIO job's design moved with every switch unset (test_scenario_weights check (c): 94.33 / 117.83 / 118.98 -> 97.76 / 117.70 / 116.14; bisected by TOReview, isolated by mine; with `fp contract(off)` both loops give 95.63 / 117.84 / 120.00). The serial loop is back byte for byte. Rule from it: a same-bytes claim compares against the OLD build on a plain job (the stand at res 64) AND a scenario job (those three numbers), never only across thread counts (agent-scratch/tosolver/samebytes_scenario.sh). A parallel loop comes back only when shown byte-identical to the serial one on both.
- Single precision (item 4): deleted (e826135f, merges at close-out): 12 % with cheb:2, under the 15 % bar.
- The grid-stencil element product (item 5, C): not adopted; B3 stays.

### Levers named in the brief, answered (none is called "not possible"; each is measured or reported "not done yet" with what is missing)
- Trajectory warm start (warm_start.matfree; each solve starts from the previous design step's field): already on in his runs (the dumps carry a guess). Measured on the replays: today's solver gains little from it (Top Motor Mount 1,584 -> 1,495 cycles) because the slow modes dominate; with a coarse space that works it pays (algebraic + Chebyshev 2: 75 -> 51; Stand v4 139 -> 110). It stays on; its value rises with the coarse-grid work.
- Coarse warm start (warm_start.coarse, the res/2 pre-solve of the design, job.cpp 1291-1305): off, and the app never sends it. MEASURED (2026-11-28, cheb:2, his jobs with warm_start.coarse on, trajectory warm start on as shipped): it does not cut the rounds per solve, so it stays off.

| part | run time, off -> coarse (solve share) | rounds per solve, mean (max) | versions: volume, margin |
|---|---|---|---|
| Base | 87 -> 117 s (60 -> 54 %) | 146 (200) -> 151 (203) | no version either way |
| Pressing | 302 -> 345 s (31 -> 30 %) | 138 (244) -> 135 (248) | no version either way |
| Pillow Block L | 203 -> 203 s (28 -> 24 %) | 55 (84) -> 57 (83) | no version either way |
| Top Motor Mount | 2868 -> 2574 s (60 -> 58 %) | 964 (1119) -> 953 (1333) | margins 1.64/1.66/1.67/1.69 -> 1.64/1.65/1.66/1.70 |

  The rounds per solve stay within 4 % on all four parts; the half-resolution pre-run adds 30-43 s on the small parts. Top Motor Mount's 10 % shorter run comes with the same rounds per solve and the same design steps (200), so it is the shared Mac, not the setting (CPU 6,730 -> 6,403 s, 5 %). In plain words (for Nadim): starting from a quick rough version first does not make the solves any easier, so it stays off.
- Resolution continuation (solve coarse, carry the design up, finish fine): not in the code, and the optimiser loop is not my file. NOT DONE YET: its smallest form needs minimize_plastic / plsm changes; named to TOReview as an optimiser-side item.
- GenEO settings sweep (block 20, cut 0.05, 8^3 cores, overlap 1): GenEO acts only inside the Jacobi-CG FALLBACK. With the stage-5 smoother the fallback should rarely run (the replays count it). If it never engages on the reference table, GenEO is unused machinery, and the rebuild's rule is to delete it, not tune it; if it engages, sweep cut and block size at three settings each on those solves. To decide from the replay and reference-run counts. MEASURED (2026-11-28): the fallback ran 0 times in all 16 reference runs (today's smoother and the new one), so GenEO never engaged; by the rebuild's rule it is unused machinery to delete, proposed for the close-out with TOReview's word.
- Active Domain (band 0, disarmed after PR 209 measured it net-negative in the stagnation regime): the stagnation cause is now known and fixed under the switch, so the old verdict no longer stands. NOT DONE YET: the band is a production.cpp constant with no per-job switch, so measuring it needs a job or observability override (not my file; to TOReview) or a harness run; three bands (0 / auto / auto+2).
- Multigrid hierarchy dropped part-way through a run (the stagnation latch, "0 levels"): measured per solve on the replays (used_multigrid, levels, l1 retries) and on the reference runs' logs. Today: latched on solve 3 on both test-P parts; with the stage-5 smoother: 0 retries and 0 latches on all eight reference parts (table above).

### For the reviewer: E-01 phase 2b (a run's own SolverRunState), a ruling asked because it changes bytes
What: minimize_plastic owns one SolverRunState per run and hands it to the trajectory's solves; every certification, final-compliance and analysis solve gets a FRESH one.
Why (test K): today those solves share the thread's default state with the trajectory before them: the multigrid stagnation latch and the safe-retry latch, the Krylov recycle basis (carried across rungs; production keeps krylov_recycle_reset_per_rung false), the GenEO basis. A certification after a latched trajectory runs on Jacobi-CG where a fresh one would carry multigrid; a re-check of the same version later, or the same version certified in another run, can therefore give different bytes. The verdict cannot change beyond the solve tolerance (both paths solve the same system to the same relative residual), but the bytes can.
What changes: bytes of certification / analysis numbers ONLY where the trajectory left non-default state behind (the latch fired, or a recycle / GenEO basis was carried into a fallback solve). With the stage-5 smoother the latch no longer fires on the solves measured, and recycling and GenEO act only inside the Jacobi-CG fallback, so the set should be small; the reference runs will count it (latch and fallback engagements per solve before each certification) before anything is built.
Where: minimize_plastic.cpp (the run's state; a fresh one around the certification calls), plsm.cpp and analyze.cpp (their certification and analysis solves take the fresh state through SimpParams::solver_run), run_job.cpp's ScopedLadderSolverIsolation then deleted (#362). None of these is a TOSolver file: TOReview carries them after the ruling.
Ask: may certification / analysis bytes move where, and only where, they inherited a trajectory's solver state today?
WRITTEN AHEAD (2026-11-26, scratch only: agent-scratch/tosolver/cr/p2b_*.diff), a SIMPLER form in TOSolver's files only (multigrid.cpp, matfree.cpp, fea_matfree.hpp; about 40 lines; no edit to minimize_plastic, plsm or analyze): every certified solve is already marked by an FeaIslandDropForbid (simp.cpp x2, plsm.cpp, analyze.cpp), so the OUTERMOST forbid installs a fresh SolverRunState for its whole block and restores the trajectory's state when it ends; a solve handed its own SolverRunState still uses that. Test test_to_solver_certified_state (7 checks, green): behind a latched trajectory a certified solve still makes its shipped multigrid attempt and gives the same bytes as on a fresh run; a nested forbid shares the block's state; the trajectory's latch is back afterwards. Corrections and findings for the ruling: (a) a latched solve today does not drop to Jacobi-CG: it skips the SHIPPED multigrid attempt and goes straight to the l1 safe retry (multigrid); (b) on TODAY's shipped smoother a fresh state COSTS time: its shipped attempt stalls for 300 cycles before the same l1 retry (398 cycles against 98 on the test bracket, same bytes there), so 2b belongs AFTER the stage-5 smoother is the default, where the shipped attempt carries; (c) a certification then no longer clears or feeds the trajectory's latch or bases, so trajectory bytes after a certification can move too, where a certification's converging solve cleared a latch today.

### For #362 (exact replacement lines, carried by TOReview; not edited by TOSolver)
After E-01 phase 1 is merged (the new entry points taking `const SolverSettings&` and `SolverRunState*`):

app/TopOptKit/Sources/TopOptBridge/flexible_squish_fe.cpp, `struct Posture` (about 515-550): the five global flips and the two run-state resets go; the posture becomes a value plus the sim's own run state. Only the deadline stays global (it is an absolute time per call, not a setting):
```cpp
struct Posture {
  topopt::SolverSettings settings;   // the sim's solver posture, handed to every solve
  topopt::SolverRunState run;        // the sim's own latch / recycle / GenEO state
  double prev_deadline = 0.0;
  explicit Posture(double deadline_abs_ms, bool keep = false)
      : settings(topopt::fea_current_solver_settings()) {
    settings.matfree_threads = 1;
    settings.mg_parity_pad_mode = 1;
    settings.mg_algebraic_level1 = false;
    if (!keep) {
      settings.geneo_twolevel = false;
      settings.krylov_recycling = false;
    }
    prev_deadline = topopt::fea_set_solve_deadline_ms(deadline_abs_ms);
  }
  ~Posture() { topopt::fea_set_solve_deadline_ms(prev_deadline); }
  Posture(const Posture&) = delete;
  Posture& operator=(const Posture&) = delete;
};
```
and in core_solve (about 1223-1226), with `posture` the sim's Posture in scope:
```cpp
    sol = jacobi_only ? topopt::fea_solve_cg_matfree(P.fe.g, P.fe.E, P.nu, P.bcs, loads, P.tolerance, max_iterations,
                                                     &info, guess, nullptr, posture.settings, &posture.run)
                      : topopt::fea_solve_mgcg_matfree(P.fe.g, P.fe.E, P.nu, P.bcs, loads, P.tolerance, max_iterations,
                                                       &info, nullptr, guess, posture.settings, &posture.run);
```
Effect: a topology run's carried recycle / GenEO state and its switches are never touched by a squish solve (the race named 11-25 is gone), and the squish sim no longer resets the process's default state. core/tests/unit/test_to_solver_bridge_way.cpp (TOSolver's) follows the bridge in the same change.

core/src/cli/run_job.cpp, `ScopedLadderSolverIsolation` (about 4516-4534): NO change in phase 2 (its lattice post-process solves build their own SimpParams, so they keep reading the switches it flips). When the run's SolverRunState is wired through minimize_plastic (phase 2b, needs a ruling because certification solves then stop inheriting the trajectory's latch, which changes bytes where the latch fired), those solves get a fresh state and the class and its two uses are deleted.

### For #362's gate
- The app-side FlexibleBatchM* tests run in #362's gate on any change to the solver the bridge calls (app/TopOptKit/Tests/TopOptFlowsTests): FlexibleBatchM2Tests, FlexibleBatchM2VerifyTests, FlexibleBatchMDentTests, FlexibleBatchMGroupTests, FlexibleBatchMLegendTests, FlexibleBatchMStressTests, FlexibleBatchMVerifyTests, FlexibleBatchMXrayTests (the two *Probe files are harnesses). E-01 phase 2 changes the bridge's Posture (through TOReview).

## 6. Side piece: sizing a low-memory solve for the Organic strength check (measured 2026-11-28; awaiting his decision)

His word (02:46 EST, via LatticeReview and TOReview): "Size it out. But right now, just get started on everything. Code. Build." Read as: SIZE it (measure today's solver, prototype the low-memory one in scratch), not build it into the solver; the size goes back to him.

### In plain words (for Nadim)
Checking an Organic part's strength means solving the printed shape itself, every material voxel, once. Today's solver (with this week's new smoothing) does that on LatticeReview's five Organic pieces in 43 seconds to 3.6 minutes each and needs 1.3 to 2.1 GB of memory. Part of that memory goes on simplified "coarse" copies of the part that the solver stores to speed itself up. A published solver for bone scans keeps those copies light: each coarse block's stiffness is just the average of the eight smaller blocks inside it, worked out on the fly, nothing stored. I built that idea as a test program and ran it on the same five pieces:
- **Speed: about 3.6 times faster in total** (8.5 minutes for all five today, 2.4 minutes with the test program; each piece 2.5 to 4.2 times faster), because it needs about a third of the rounds (1.7 to 3.3 times fewer).
- **Memory: about a quarter less** (19 to 31 % less; the biggest piece drops from 2.1 to 1.5 GB). Less than the name "low-memory" promises: the stored coarse copies were only part of the memory; the rest goes on the part's own data, which both solvers need.
- **The hard piece is where it helps most**: the sparse Grown piece (thin vines) takes 2,396 rounds and 3.6 minutes today, 723 rounds and 52 seconds with the test program. Thin vines were the risk (averaging could lose them); they were not lost.
- It suits only finished, solid-or-empty shapes (the strength check). It does not suit the optimiser's own in-progress designs, so it would be a second, separate solve used only for checking finished shapes.

**Your decision:** build it (a separate solve for the Organic strength check: about 3.6 times faster checks, a quarter less memory), or not now. My suggestion: yes if the strength check's wait matters to you; the memory saving alone would not justify a second solve path.

### What was measured (2026-11-28 08:23-08:37, 6 threads, solve tolerance 1e-4; "today" = the production solve with the stage-5 smoother, cheb:2)
| piece (0.2 mm) | material voxels | today: rounds, time, peak memory | test program, V-cycle | test program, W-cycle |
|---|---|---|---|---|
| S (straight Traced) | 598,996 | 1,338 rounds, 130.4 s, 1,375 MB | 446 rounds, 36.7 s, 1,007 MB | 310 rounds, 52.5 s, 993 MB |
| TR (Traced) | 925,251 | 229 rounds, 43.3 s, 2,111 MB | 81 rounds, 10.8 s, 1,538 MB | 70 rounds, 16.8 s, 1,536 MB |
| W | 1,051,506 | 278 rounds, 55.1 s, 2,045 MB | 161 rounds, 22.2 s, 1,651 MB | 111 rounds, 29.0 s, 1,635 MB |
| G | 703,471 | 529 rounds, 65.2 s, 1,637 MB | 238 rounds, 22.5 s, 1,141 MB | 208 rounds, 37.6 s, 1,131 MB |
| SP (sparse Grown; 3,894 rounds with the old smoothing per LatticeReview) | 556,824 | 2,396 rounds, 217.6 s, 1,349 MB | 723 rounds, 51.7 s, 935 MB | 488 rounds, 63.0 s, 935 MB |
| all five | | 511.6 s | 143.9 s (3.6x) | 198.9 s |

- Memory per material voxel: today 2,040 to 2,540 bytes; the test program 1,650 to 1,760. Of the test program's peak, the solve's own data is 300 to 520 MB (element records 64-121 MB, vectors 132-246 MB, the level transfers 81-154 MB); the rest is outside what the test program changed.
- V-cycle wins on time on every piece (the W-cycle saves rounds but each costs more); the build would use V.
- Also: a test strut grid (32^3, 19 % fill): today 113 rounds, test program 24 (V) / 20 (W). His Top Motor Mount (a design mid-optimisation): today 981 rounds 18.3 s, test program 258 rounds 5.4 s (1 thread). His Stand v4 solve 1: the test program does not converge (the nearly-zero "void" material is averaged into the coarse blocks and bridges gaps): the method is for solid-only shapes.

### What it would take to build (if he says yes)
- A separate entry point in the solver, `fea_solve_material_only` (TOSolver's files: multigrid.cpp or a new fea/mf_rediscretized.cpp, fea.hpp), for solid-only voxel shapes: matrix-free levels made by averaging (8 children, empty = 0), the fine-level element product already in the tree (B3), the Chebyshev smoother (B-05), a direct solve at the coarsest level, W- or V-cycles, optional warm start.
- Memory levers in order: (1) no stored coarse matrices (the prototype); (2) the transfer between levels applied on the fly instead of stored (the prototype still stores it: 154 MB on the largest piece, W; about 9 % of its peak); (3) the grid-stencil element product (nothing stored per element; measured 55 MB against 74 MB on his parts) for the finest level.
- Tests: the five pieces as a benchmark (made jobs, LatticeReview's grids), each held to today's answer within the solve tolerance; the made-up shapes test; a same-bytes check that the optimiser's path is untouched (the plain job AND the scenario job).
- Risks: (a) struts thinner than a coarse block can be lost when averaged (measured: not on SP, the thinnest piece: 723 rounds against 2,396 today); (b) the coarsest direct solve's memory grows with the part; (c) a second solve path to keep in step with the first (the reason it must be small and tested against today's answers).
- Where it sits: not stage 5 (stage 5 is the optimiser's solves); a new item, his call.

## 7. The failure notice (plan 2026-11-29, TOReview's ruling folded in 2026-11-30; for his yes; nothing built; not in release 26)

His words (2026-11-28): "As long as we can clearly identify the issue and be helpful in expressing how best the user can resolve them by editing the model ... we need redundant measures to ensure that the user has a clear way forward after a failure."

### In plain words (for Nadim)
- **Today:**
  - When a run cannot finish, the Optimize button says "Couldn't finish · tap to try again". It never says why, and trying again fails the same way. The engine often knows the reason and the fix, but that text never reaches the screen.
  - When every version is refused for a reason other than strength, the app still says "Not strong enough to print", with a margin of 0.00×. The real reason could be, for example, that the design cut its own load path, or that it ran far too slowly. That is a wrong statement, so fixing it is the first step.
  - None of your runs saved on this Mac hit that wrong sheet. All 26 runs with a report were refused for strength, and that was true. Another 15 runs stopped early without a report, and their files do not say why.
- **The plan:**
  - Every failed run ends with one pop-up in the middle of the screen.
  - It has a short title, one sentence on what happened, and "Try this:" with the change to make to the model.
  - Where the engine knows the spot, "Show me" lights it up on a picture of the part.
- **Four layers, each catching what the one before misses:**
  1. The engine names the cause.
  2. The solver finds the spot.
  3. The helper program that runs the engine catches crashes the engine could not report.
  4. The app shows the pop-up.
  
  A failure nobody foresaw still gets a pop-up: "Send us the report".
- **What you will notice:** only the pop-up. Runs that pass give the same files to the last byte.
- **When:** after your yes. It goes into the first release it is ready for, on your word; not release 26.
- **One question for you:** should the pop-up open by itself when a run fails, or only when you tap the button line?
  - My recommendation is that it opens by itself. TOReview recommends the same, because of your rule that errors are centred pop-ups.
  - Your ruling of 2026-11-02 put the failure on the button line. It was made because the app had shown the engine's raw text in a warning card ("topopt-cli: job.json: face region 107 …"). It reads: "An engine failure is one plain line on the button that failed, never the raw engine text in a card."
  - The new pop-up shows only plain words, so it keeps that ruling's purpose.

### His rules for the words on screen (word for word, from his rulings)
- Positive words: "he asked for positive words, no 'don't/can't'" (11-26).
- Short: "This should be at most 5 words!" (11-20, the line under a setting). Captions are 5 words or fewer, and anything longer sits behind an (i) opened on demand. "At most 5 words for the link."
- Errors: "All errors should be nice looking Pop-ups at the centre of the screen in clear basic english. It should never be in small text and in technical language." (11-20)
- Never a bottom note: "No, never show the bottom note!" (11-21)
- No face numbers: "Please don't provide face numbers. I don't see face numbers. Show me" (10-24). "Show me" shows the place as a picture.
- The fix names the edit to the MODEL, or to the one setting that fixes it.

### The words, for his approval (title of 5 words or fewer / what happened / Try this / Show me)
The (i) link reads "Show the details" (3 words). It opens a longer plain explanation; for `unknown` it holds the engine's own words, to send to us.

**Step 1, the wrong sheet: versions refused for a reason other than strength**

| code | title | what happened | Try this | Show me |
|---|---|---|---|---|
| version_path_lost | Choose a smaller weight saving | At this weight saving the design let go of the load. | Choose a smaller weight saving, or add an anchor nearer the load. | the load and the anchors |
| version_ran_away | Choose a smaller weight saving | At this weight saving the design's maths ran away. | Choose a smaller weight saving. | none |
| version_too_slow | Lower the detail level | This version ran far slower than the first, so it was stopped. | Lower the detail level, or choose a smaller weight saving. | none |

**Steps 2 to 4, every way a run can fail**

| code | title | what happened | Try this | Show me |
|---|---|---|---|---|
| model_unreadable | Re-export as a solid | This file holds surfaces only, or its skin has gaps. | Export it again from Shapr3D as a solid body (STEP or 3MF). | none |
| no_force | Give this load a force | This load is set to zero. | Enter its force in the load settings. | the load's faces |
| face_too_small | Pick a larger load face | This load face is finer than the detail level sees. | Pick a larger face, or raise the detail level. | that face |
| anchor_too_small | Pick larger anchor faces | These anchor faces are finer than the detail level sees. | Pick larger faces, or raise the detail level. | those faces |
| path_severed | Shrink this keep-clear zone | This keep-clear zone sits across the only way from the load to an anchor. | Make it X mm or smaller, or move it aside. | the zone, the load, the anchors |
| load_unheld | Join this piece | This loaded piece stands apart from every anchor. | Join it to the rest of the part, or add an anchor on it. | the piece |
| solve_stalled | Thicken this area | This area is held so loosely that the maths keeps moving. | Thicken it or join it to the rest; an anchor near it also works. | the area |
| no_material | Choose a smaller weight saving | At this weight saving too little material is left to carry the load. | Choose a smaller weight saving. | the load's faces |
| scenario_too_light | Raise this scenario's load | This scenario is too light to shape the design. | Raise its load, or remove the scenario. | none |
| out_of_memory | Lower the detail level | At this detail level the part needs more memory than this Mac has free. | Lower the detail level, or close other apps and run it again. | none |
| stopped_unexpectedly | Run it once more | The run stopped before it could report why. | Run it again; if it stops again, send us the report. | none |
| unknown | Send us the report | Something unexpected stopped the run. | Send us the report from "Show the details". | none |

- Buttons: "Show me" (when there is a place) and "Close". "Run it again" appears only for `out_of_memory` and `stopped_unexpectedly`, where a retry can help.
- The existing pop-ups keep their words: "Not strong enough to print" (now only for a real strength refusal), "No print file passed the final check", the nozzle advice, and "Your part needs strengthening".

### Today (survey 2026-11-29, read only; the main claims checked against the code)
- **Every hard refusal ends on the button line.** That covers exit 1 (any `JobError`, a bad file, `std::bad_alloc`) and exit 4 (`SolverStopped`).
  - The button line is "Couldn't finish · tap to try again" (RunModel.swift:1810, `failureShowsOnButton = true  // ★ B1 (O1): engine text, never a card`; EngineFailureLineHostedTests.swift:1-6 holds the ruling's words).
  - The worker sends the whole stderr as the message (topopt_worker.py:644). Only a lattice report carries a plain reason and code.
  - Nothing reads report.json's `"status":"stopped"`.
- **The wrong sheet.** When every version is refused, RunModel.swift:1745-1780 reads the LAST refused version's margin and shows `.allRejectedOnMargin` ("Not strong enough to print"). The exceptions are a final-check refusal, an as-drawn failure, too small for the nozzle, and "the load has no path to a mount" (TrueLoadsReport.swift:108-134).
  - A version refused as infeasible, diverged, over the time budget or non-convergent has zero placeholders for its margin (report.hpp:268-280). So the sheet says "Not strong enough" with 0.00×.
  - The console line also prints every unanalysed version as "rung infeasible (load path lost)": main.cpp:942 and to_run.inc:2486 print kRungInfeasibleReason for any `v.infeasible`. report.json's `rejection_reason` is correct (minimize_plastic.cpp:2884-2886), but the app never reads it for these reasons.
  - On disk (his worker runs, ~/.topopt-worker, read 2026-11-30): 26 reports. Every refused version in them reads "margin below required", and run_info's rung_infeasible, rung_diverged, rung_time_budget and rung_non_convergent are all false. So no saved run of his would have read differently. 15 more runs have run_info.json but no report (1-30 iteration rows each); their files do not say why they stopped.
- **Worded with a fix in the core, never shown:**
  - the severed path at pre-flight (loadcase.cpp:1680-1846);
  - no external load (to_setup.inc:77, loadcase.cpp:1852-1880);
  - a scenario too light (loadcase.cpp:1388-1487);
  - the frozen share (to_run.inc:2616).
- **No place and no fix:**
  - not converging (to_run.inc:2530, matfree.cpp:1037);
  - no path to a mount (multigrid.cpp:3023, counts only);
  - singular (matfree.cpp:755);
  - out of memory (`std::bad_alloc`);
  - an unreadable model (part.cpp, step.cpp, to_run.inc:869).

### The build, in order (owners by TOReview's ruling of 2026-11-30)
1. **The wrong sheet (first).** The console lines print the true reason (main.cpp:942, to_run.inc:2486). Each refused version in report.json gains `failure {code, ...}`.
2. **The core block.** report.json gains `failure: {code, title, cause, fix, place, detail}` on every failed exit (1, 3, 4) and on every refused version.
   - `place` holds the faces, groups or zone the app highlights, and/or a box in model mm.
   - A top-level catch writes `unknown`, so no exit leaves without a block.
   - The words live in ONE table in the core (the catalogue above), so the app and the tests read the same strings.
3. **The solver places** (multigrid.cpp, matfree.cpp). Each is computed only after a solve has already failed.
   - `load_unheld`: the box and centre of each loaded loose piece.
   - `solve_stalled`: the box of the nodes in the top 1 % of the last preconditioned residual, after a light smoothing.
- **Steps 1-3 are built by TOSolver,** including in TOReview's files (to_run.inc, main.cpp, report.hpp, pipeline.hpp, to_setup.inc, loadcase.cpp), on a branch from TOReview's tip 27abc159. The report lists every line touched in those files.
4. **Worker and app: #362's.** TOSolver gives #362 the block's spec and edits none of its files.
   - The worker forwards the block. When the CLI dies without a report, the worker writes `out_of_memory` or `stopped_unexpectedly` from the exit status.
   - The app shows the one centred pop-up with "Show me".

### Marks
- **A run that passes gives the same bytes in every file as before, report.json included.** The block appears only on a failed run or a refused version. This is checked against the old build on the stand at res 64 and on the scenario job.
- **The core:**
  - Every catalogue entry has a title of 5 words or fewer and a "Try this".
  - One tiny job per code: its report.json carries that code, never `unknown`.
  - The console names each refused version's true reason.
- **The solver:**
  - The loose loaded cube (test_to_solver_switch's case) gives a box around its loose piece.
  - A near-mechanism bracket gives a stall box that contains its weak arm.
  - Stop rule: if the stall box misses, `solve_stalled` ships without "Show me".
- **Worker and app:** #362's own tests (one per pop-up family; a killed CLI gives `stopped_unexpectedly`).

## The caller side of the connection rule (TOReview, 2026-11-26 15:20)

DONE (syntax-checked, not yet built or run): `TOPOPT_CONNECTION=support` (`to_stage_switch.hpp`; unset = today's bytes). `minimize_plastic.cpp`: `masked_self_weight_voxel_force` (the same voxels `masked_self_weight_loads` weighs, per voxel); the run holds `FeaAnchorBySupportOnly` from the design load on, and in the self-weight mode `FeaBodyLoadScope(force, unit gravity direction)`.

NOT DONE: catching `FeaLoadUnheld` so that only the VERSION is refused. Today it would end the whole job with its plain message. The solver's failure is caught in `plsm.cpp` (TOSurface's), `simp.cpp` and `analyze.cpp` as `SolverNonConvergence`; `FeaLoadUnheld` is not that type. Plan: catch it at the rung in `minimize_plastic.cpp` and report the version as refused with its own reason, "the load has no path to a mount", handled like a rung whose solve did not converge (no analysis, no inheritance, the ladder goes on).

THE REVIEWER'S QUESTION: is weight by tag (void included) in the self-weight mode deliberate or a slip? DELIBERATE, and written down: `pipeline.hpp`, "Modeling choices": "Self-weight is the DESIGN load, computed once with self_weight_loads on the original solid grid and held fixed across rungs ... a fixed load vector gives comparable variants ... the simple, monotone first-order model for this milestone. A density-coupled self-weight iteration is intentionally out of scope here." So it is a fixed, design-independent load by choice, not an oversight. Its cost is the one TOSolver found: every node of the envelope carries load, so no loose piece was ever taken out; the rule plus the body-load scope removes that cost without changing the load model. Weight that follows the material (density x g per voxel, with the low-density fix of Bruyneel and Duysinx 2005, DOI 10.1007/s00158-004-0484-y) is a change to the OPTIMISER's problem, and belongs to its stage (4 or 6) as a measured choice, not here. Kept as it is.

### The connection rule run on a job (TOReview, 2026-11-26 16:00, build d5a32ae7): a broken version is refused in words, in minutes

The made sample hook, res 64, drawn-face loads, the automatic pad at 1.0 (the pad that broke the design in the trial build), `TOPOPT_CONNECTION=support`, one thread, alone, through the gate: three versions in 551 s (0.68: 4.74, 44.8 g; 0.52: 4.56, 35.5 g; 0.38: 4.31, 27.4 g), NO fallback to Jacobi-CG, and the 0.26 version refused: "[loose] REFUSED: the load has no path to a mount: 1 piece(s) carrying an applied load (1184 voxels) reach no support", then "rung 3 (vf 0.26) was REJECTED, the load has no path to a mount ... refused before any solving", and in the summary "vf 0.26: the load has no path to a mount, not certified". The run ended rc 0 with its report. This morning the same part at that pad, in the trial build without the rule, spent 45 minutes on that version and the job died on the solver's time limit. (The trial build also had the smooth surface on; the reviewer's own test is TOSolver's replay of that exact run.) The caller side is DONE: built, run, behaves as ruled.

### The step-back and the refused rung's reason (TOReview, 2026-11-27 04:30)

TOSurface has written the step-back in `plsm.cpp` (its commit cf6f1eac on its branch; compiled, not yet built or measured; `TOPOPT_STEP_BACK=off` turns it off under the rule for the off / on measurement). Its catch on my side: `rung_load_unheld()` judged by the solver's counter alone would label a rung "the load has no path to a mount" when it had stepped back and then failed for a REAL non-convergence. Fixed: `SimpOptimizeResult::stop_cause_load_unheld` (-1 not said, 0 a real non-convergence, 1 an unheld load); an optimiser that steps back sets it, and `minimize_plastic.cpp` takes its word for the trajectory, the counter otherwise. Syntax-checked. KNOWN GAP, small: the certification solve's own non-convergence is still judged by the counter since the rung began, so a rung whose trajectory stepped back, finished, and then failed its CERTIFICATION for a real non-convergence would be labelled as an unheld load. To close when the step-back is measured (a counter snapshot before the certification solve). CLOSED 04:30: the certification's reason is judged from a counter snapshot taken just before its solve (`load_unheld_before_cert`).
