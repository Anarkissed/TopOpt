# TO stage 5, section 7: the failure notice

Copied from stage-5-faster-solves.md section 7 (95cc1da7, on claude/topopt-stage-5-faster-solves-8df866). This branch (claude/topopt-failure-notice, from TOReview's tip 27abc159) builds it.

## The plan (plan 2026-11-29, TOReview's ruling folded in 2026-11-30; for his yes; nothing built; not in release 26)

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

## His yes (2026-11-29 ~19:20 EST): "Yes, opens by itself"

The pop-up opens by itself when a run fails. This replaces B1/O1's button-line-only rule; that rule's purpose (never the raw engine text in a card) is kept, since the raw text sits only behind "Show the details".

TOReview's ruling (2026-11-30 00:14Z):
- TOSolver builds steps 1-3 here, including in TOReview's files.
- The worker and the app are #362's, from the spec below.
- Not in release 26.

## Spec for #362 (the worker and the app)

### What the engine writes
1. **A run that ends on an error** (exit 1) writes report.json (or the job's `output.report` name):
   ```json
   {"status": "failed", "error": "<engine text>", "job": "...", "job_file": "...", "model": "...",
    "failure": {"code": "...", "title": "...", "cause": "...", "fix": "...", "show_me": true|false,
                "place": {...}, "detail": "<engine text>"}}
   ```
   - The `analyze` verb writes the same block into analysis_report.json.
   - stderr is unchanged.
2. **A solve stopped by its 45-minute net** (exit 4) writes the same `"status": "stopped"` report.json as before, plus `"failure": {"code": "solve_stalled", ...}` with the stall area's box.
3. **Every refused version** in a finished run (exit 0) carries `"failure": {...}` in `rejected_variants[i]`. Accepted versions never carry it, so a run with no refused version writes the same report.json as before.
4. **`code`** is one of the 15 in the catalogue (core/include/topopt/failure_notice.hpp, his approved words). Some codes carry the code only (no title, cause or fix), because the existing pop-ups word them: `not_strong_enough`, `anchor_let_go`, `refused_other`.
5. **`place`** has any of these parts:
   - `"faces": [ids]`: light up these faces (never show the numbers);
   - `"load_and_anchors": true`: light up the job's loads and anchors;
   - `"box_mm": [[x0,y0,z0],[x1,y1,z1]]`: a box in model millimetres. Light up the part inside it.
   
   `show_me` is true only when the code can point at a place AND a place is present.

### What the worker does (tools/topopt-worker)
- On a non-zero exit with report.json present: send the `failure` block (and its `code`) on the error event, instead of the whole stderr. Keep stderr as the log.
- On a non-zero exit with NO report:
  - killed by SIGKILL (macOS ends a process that runs out of memory this way): `{"code": "out_of_memory"}`;
  - any other exit: `{"code": "stopped_unexpectedly"}`.
  
  Take the words from the same catalogue (a copy, or a small JSON the core can emit later).
- A run the user cancelled: no failure block.

### What the app does
- **When a run fails:** ONE centred pop-up that opens by itself. It shows:
  - the title;
  - the cause;
  - "Try this:" followed by the fix;
  - buttons: "Show me" (only when `show_me` is true) and "Close", plus "Run it again" only for `out_of_memory` and `stopped_unexpectedly`;
  - the (i) link "Show the details", which opens `detail`.
  
  Never a note at the bottom; never a face number.
- **When every version is refused:** read the LAST refused version's `failure`.
  - If its code has words (title present), show that pop-up instead of "Not strong enough to print". This is the fix for the wrong 0.00× sheet.
  - Otherwise keep today's sheets ("Not strong enough to print", "No print file passed the final check", the nozzle advice, "Your part needs strengthening").
- **When some versions pass:** today's lines stay. A refused version's block may add its title to the version's line (his call; not in this plan).

## Built (TOSolver, 2026-11-30, branch claude/topopt-failure-notice from TOReview's tip 27abc159)

### What each file does
- **core/include/topopt/failure_notice.hpp** (new, header-only):
  - the catalogue of his words;
  - reason → code (`failure_code_for_rejection`, `failure_code_for_message`);
  - the JSON block (`failure_json`, `failure_json_for_rejection`);
  - the note (`failure_note`, `failure_note_for`).
- **The solver's places (my files):**
  - **matfree.cpp:** a stalled solve's box is the top 1 % of the residual, its largest 26-connected cluster, plus one voxel of margin. "No stiffness left" notes `no_material`.
  - **multigrid.cpp:** an unheld load's box is its loose piece's voxel box. The mgcg fallback's stall also carries a box.
  - **fea.hpp, fea_matfree.hpp:** `SolverNonConvergence::place`, `SolverStopped::place` and `fea_take_failure_place()`.
- **The report:** report.hpp adds `VariantReport::failure_place`; report.cpp writes the block for a refused version only.
- **minimize_plastic.cpp (TOSurface's file, TOReview's yes):** two lines, `vr.failure_place = fea_take_failure_place();`, after the two places that set an unheld or non-convergent rung's reason (lines 2954 and 3365).
- **The CLI:**
  - main.cpp: `report_failure` writes report.json on an error exit (run) and the block in analysis_report.json (analyze); report_solver_stopped adds the block; the refused-rung console line says the rung's own reason.
  - to_run.inc: the import and watertight throws note `model_unreadable`; a diverged or over-budget rung's WARNING says its own reason.
  - to_setup.inc: "no external load" notes `no_force` or `face_too_small` with the group's faces; "fixture faces tagged no voxels" notes `anchor_too_small` with the anchor faces.
  - loadcase.cpp: a pre-flight refusal whose cause is a keep-clear zone or bolt clearance notes `path_severed`, with its face (or the loads and anchors) and the size that clears it.

### A stale place cannot be read
`fea_take_failure_place()` reads a thread-local place that only a solve that GIVES UP sets. Two things clear it:
1. every matrix-free solve clears it at its start (`mf_build_reduced`);
2. taking it clears it.

So a passing solve after a failed one leaves it empty, and a second read gets nothing. The test checks both.

Limit: an assembled (Eigen) solve neither sets nor clears it. Its failures carry no box, and the job path uses the matrix-free solver.

### Checks
- **Unit:** test_to_failure_notice, 107 checks, all pass. It covers:
  - the catalogue: 5-word titles, positive words, 15 codes;
  - every refusal reason mapped to its code;
  - the JSON;
  - the note;
  - report.json, where a refused version only carries the block;
  - the unheld box, which is exactly the loose cube [8 3 9]-[14 9 14];
  - the stall box [7 2 8]-[15 10 15], which covers the soft neck and is small;
  - the place is taken once, and a passing solve leaves none.
- **The other tests on the solver, report, loadcase and CLI paths:** 30 more binaries pass.
- **test_cli:** 11 of 82 checks fail, the same 11 as TOReview's own log on the tip (b12, 11-28). They come from a vf 0.30 rung that the tip refuses without stage 5's solver, so they are not from this change.
- **Small CLI jobs (cube, res 8):** these give the right block end to end:
  - `model_unreadable` ("Re-export as a solid");
  - `no_force` ("Give this load a force", faces [1]);
  - `scenario_too_light`;
  - `unknown`.
- **Same bytes against the OLD build (27abc159), the stand at res 64 and Top Motor Mount at res 32:**
  - These files are byte-identical: report.json, design.bin, fields.bin, loadcase.json, and every variant STL and alpha.f64.
  - These are identical once clock times are removed:
    - iterations.csv (its 25 clock and memory columns);
    - run_info.json (timing and build keys);
    - build_orientation.json (`*_seconds`);
    - each alpha.meta (its own output folder's path and two wall-clock lines).
  - Neither run refused a version, so neither carries a block.

### Not covered, or left for later
- A pre-flight refusal whose cause is NOT a keep-clear zone or bolt clearance gets `unknown`.
- face_too_small, anchor_too_small and path_severed: each covered by one end-to-end job (Gap 2 below).
- Throws in the assembled path (assembly.cpp) carry no place.
- The function is named `fea_take_failure_place()`, not `fea_last_failure_place()` as approved, because reading it also clears it.

### Gap 2: one end-to-end run each (TOReview 11-30; one lock hold, 03:13)
- **face_too_small: PASS.** Top Motor Mount at res 8, the load on face 17 (finer than a voxel at that level). report.json: `face_too_small`, "Pick a larger load face", `place.faces` [17].
- **path_severed: PASS.** A two-cube model made in scratch from cube.step (never committed), a design box joining the cubes, and a drawn keep-clear slab in the gap. report.json: `path_severed`, "Shrink this keep-clear zone", "Make it smaller, or move it aside.", `load_and_anchors`.
  - A keep-clear zone never voids the part's own material (clearance.cpp, "never void PART material"). So this refusal needs a design box that gives a route outside the part.
  - A DRAWN zone has no face (face_id -1). It used to go into `place.faces` as [-1]; fixed in loadcase.cpp.
- **anchor_too_small: NOT REACHED.** Same part and level, anchors on face 17 only.
  - The voxel tag matched the face, so the "fixture faces tagged no voxels" refusal did not fire.
  - The face path then held 0 nodes ("anchors: the drawn faces' own nodes, 0 held").
  - With `any_fixture` false, loadcase.cpp falls back to clamping the min-x wall (a fallback written for jobs that declare NO anchors).
  - Every version was then refused as "linear solve did not converge", so the notice reads "Thicken this area": the wrong advice.
  - Proposed to TOReview: declared anchors that hold no node refuse up front with `anchor_too_small`. TOReview's yes 11-30 08:14Z.
- **anchor_too_small: PASS after the fix** (loadcase.cpp, `refuse_anchors_hold_nothing`; one lock hold, 07:29).
  - On both the face path and the spring path: anchors declared but holding 0 nodes (or 0 springs) now stop the job before the min-x fallback, naming the declared anchor faces (a drawn region, face_id < 0, is left out).
  - The min-x fallback stays for jobs that declare no anchors.
  - The same job now stops in 1 s (it used to run for minutes): report.json `anchor_too_small`, "Pick larger anchor faces", `place.faces` [17].
  - Same bytes against the old build (27abc159): the stand at 64 and Top Motor Mount at 32. report.json is byte-identical; iterations.csv, alpha.meta and build_orientation.json match once clock fields are removed.
  - 11 tests pass (test_to_failure_notice, loadcase_resolution, loadcase_small_face, loadcase_analyze, bearing, keep_clear_region, scenario_anchor_regions, scenario_fields, face_protection_parity, to_stage1_lattice_masks, production_parity).
