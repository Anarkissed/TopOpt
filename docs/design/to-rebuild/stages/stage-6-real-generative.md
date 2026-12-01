# Real generative design: where the app stands, and the steps to get there

Written 2026-11-29 by TOGenerative for the maintainer, on TOReview's order of 10:29Z. Reading only: no code changed, nothing built, no run started. Every statement about what exists cites the code (file:line) or a run folder and is marked **VERIFIED** (read or run by me) or **INFERRED** (reasoned from what I read, not checked). Line numbers are on branch `claude/togenerative-stage6` at 5c54939d (the app's files are #362's and identical here).

The pictures are kept out of this public repository (they show his parts). They are in `~/dev/TopOpt/agent-scratch/togenerative/pics/real/` and were sent to him with this file. `render_real.py` beside them makes each one from the run folders, read in place.

---

## In plain words, for you

### The short answer

1. **Your app already has the three marks that real generative tools ask for.** "Protect" is the "keep this exactly" mark. The tools call it *preserve geometry*. "Keep-out" boxes and "Keep clear" are the "stay out of here" marks: the tools call them *obstacles*. "Allow growth" is the space the part may fill: the *design space*. I checked each one in the app's code and in your v4 stand's job file.
2. **When you draw an "Allow growth" box, the optimiser does not start from your drawn part.** It fills the whole box with a pattern of holes and grows the part from there. This is true in both modes, "Minimize plastic" and "Redesign to strengthen". I read it in the code and see it in the pictures below.
3. **Your drawn part still decides three things.**
   - The faces you tagged: loads, bolts and Protect.
   - In "Minimize plastic", how much plastic the optimiser may use: 68 %, 52 %, 38 % or 26 % of your drawn part's weight.
   - Without a box, everything: the optimiser can then only take plastic away from inside your drawn part.
4. **So the "must stay" set-up was never the missing piece.** What is missing for real generative design is:
   - aiming at **strength inside the optimiser** (today it aims at stiffness and checks strength after each try);
   - outcomes that **really differ** from each other;
   - **print rules inside the optimiser** (today they are checked after);
   - the **smooth surface** (built in stage 3 and reviewed, but not switched on in this line yet);
   - the **screens** that show the outcomes and let you pick one and carry on.

### What the runs show

"Margin" below means how many times the design load the part holds before it breaks. Your setting asks for 1.5. Above 1.5 is strong enough; below is too weak.

- **Your Base** (picture `base_below.png`, seen from underneath):
  - **As drawn: 63 g, margin 0.66.** Too weak: it holds two thirds of the load.
  - **Both methods grew a new body under the tray**, in the box you allowed. Neither copied your drawn shape.
  - **Today's method: 120 g, margin 1.68.** Strong enough.
  - **Generative: 93 g, margin 1.55.** Strong enough, and **23 % lighter than today's** for the same job. Good. (Measured from the files' own volumes, the gap is 19 %: 151 g against 187 g. Either way Generative is lighter here.)
  - Generative's second version: 177 g, margin 1.83.
  - A third version at margin 2.0 is out of reach: even the whole box filled solid holds only 1.97.
- **Your v4 stand** (pictures `stand_marks.png`, `stand_setup.png`, `stand_shapes.png`, `stand_versions.png`):
  - **As drawn: 86 g, margin 2.75.** Already strong enough, so the job is to make it lighter.
  - **Generative: version 1 44 g, margin 1.79.** About half your drawn stand's weight, and strong enough. Good.
  - Generative's versions 2 and 3: 47 g at margin 1.87, and 51 g at margin 2.12. Three different strengths.
  - **Today's method: version 1 41 g, margin 1.55.** Strong enough, and **8 % lighter than Generative's version 1**. On this part, today's method wins the lightest version.
  - Today's version 2: 48 g at margin 1.84, about level with Generative's version 2. Today's version 3 came out the same design as its version 2; Generative's version 3 is a separate, stronger one.
  - Why Generative lost version 1: **each of its versions came out too weak on the first try** (version 1: margin 1.08) and was repaired twice by adding plastic. The repairs overshot: it aimed at 1.5 and ended at 1.79. Today's method aims 10 % above your margin from the start, and its version 1 passed first time. Bad for Generative. Step 2 is meant to remove the overshoot; not yet proven.
  - All grams here are the run's own count, as for the Base. Measured from the files' volumes, today's version 1 is 11 % lighter (41.0 g against 46.3 g).
  - Time on the Mac: Generative 71 minutes, today's method 54 minutes. Generative is slower: its two extra shapes took 11 of the 17 extra minutes.
  - **What you marked decides most of the shape here.** You protected 23 faces. From where their regions sit, they are the pocket's walls, the round holes and the bottom (picture `stand_marks.png`). The pocket and a slot must stay empty. The optimiser only adds the supports between those pieces.
  - That is also why **the three starting shapes look alike**. The second and third share 57 % and 67 % of their new material with the earlier ones. They are genuinely different starts, but your marks leave little room.
- **Your older stand**: nothing to design. The protected pieces alone already hold 4 times the load, so every version came out the same.

### The steps from here (details in section 4)

1. **Your v4 stand with only its true connections kept** (your decision, no new code). You tell us which of the 23 protected faces must stay as drawn. We run Generative with only those, and you see the body it grows.
2. **Stop Generative's overshoot.** Each strength level aims a little above your margin, as today's method does, so the first try passes and no repair adds plastic. A small change in my files. Done when your v4 stand's version 1 passes first time and is no heavier than today's 41 g.
3. **Generative in the app.** The app shows the three shapes and the three strengths; you pick a shape and it carries on.
4. **The smooth surface on.** No more staircase surfaces on the printed file.
5. **Strength inside the optimiser.** One run aims straight at your margin, in place of many tries. Expected to be lighter again; not yet known how much.
6. **Print rules inside the optimiser.** Overhangs and the thinnest wall, while the shape is made, not patched after.
7. **Outcomes that really differ.** Each one from a different choice, such as print direction, style or strength.
8. **One button** for all of it.

### What I need from you

1. On the v4 stand: **which protected faces must stay exactly as drawn?** For example the pocket's walls, the bolt holes, the bottom. Everything else becomes free (step 1).
2. **Must every part keep a flat bottom plate**, or only where you protect the bottom face?
3. Later, for step 6: **the overhang angle** (45 degrees is the usual value), and whether the print direction is yours to set or the app's to choose.
4. Later, for step 7: **how many outcomes** you want to choose from, and **which choices should make them differ**.

---

## Technical part

### 1. How topology works in the app today, end to end

#### 1a. What he marks in the app, and where it lands in job.json

The app builds the job in `RunRequest` (`AppModel.swift:369-445`, `makeRunRequest`) and writes job.json in `RemoteRunner.swift:696-1113` (`buildJobJSON`).

| his mark (on-screen name) | his tap or the app's | job.json | evidence |
|---|---|---|---|
| Load (faces + force) | his tap | `loads.groups[{face_ids, force}]`; 2+ scenarios in `loads.scenarios` | `RemoteRunner.swift:986`, `:994` VERIFIED |
| Fixed / anchor | his tap | `loads.anchor_face_ids` | `RemoteRunner.swift:876-878` VERIFIED |
| "Protect" (a face's own skin kept solid, to a depth) | his tap only: "Purely explicit — absence means not protected" | `loads.face_protections` (+ `face_protection_depth_mm`, or per-face depths) | `ForceModel.swift:455-457`; `ProjectModel.swift:932-960`; `RemoteRunner.swift:1062-1110` VERIFIED. Two of his other actions also set it: the lattice "exclude" paint (`ProjectModel.swift:3553-3589`) and lattice-under (`FlexibleLatticeUnder.swift:317`) VERIFIED |
| exact Protect (the export there is the CAD itself) | **the app, from Protect**: per protected flat face a thin box slab of the Protect depth, per fully protected round hole a cylinder of bore + depth; never past the frozen Protect layer | top-level `keep_regions` | `ProtectKeepRegions.swift:5-17`, `ProjectModel.swift:915-930`, `AppModel.swift:444`, `RemoteRunner.swift:1111-1112` VERIFIED |
| "Keep clear" (a bolt's path or the space in front of a face stays empty) | **the app, automatically, for every anchored bore** (his per-group switch, on by default for an anchor); his tap for any other face; his drawn primitives | `loads.clearances[{kind, face_id or geometry, distances}]` | `ProjectModel.swift:810-880`, `:2488-2496`; `RemoteRunner.swift:1027-1060` VERIFIED |
| "Allow growth" (the design box) | his drawing | `design_box` (only the FIRST positive box) | `DesignBox.swift:424-427`; `RemoteRunner.swift:761-764` VERIFIED |
| Negative box ("Keep-out", "the optimizer must leave this region empty") | his drawing | `keep_outs` (boxes only; negative cylinders and positive boxes after the first are NOT sent, his answer of 2026-10-24) | `DesignBox.swift:429-438`; `RemoteRunner.swift:765-769` VERIFIED |
| "Minimize plastic" on / off | his switch | `mode: "minimize_plastic"`, `loads.minimize_plastic` | `RemoteRunner.swift:704`, `:864`; `LadderMode.swift:25-60` VERIFIED |
| "Redesign to strengthen" | his switch (Minimize plastic off) **and** a design box **and** the Mac worker; on the iPad it shows "Runs on your Mac" | `loads.redesign: "strengthen"` | `RedesignToStrengthen.swift:27-75`; `RemoteRunner.swift:875` VERIFIED |
| safety margin, print settings | his settings | `loads.safety_margin`, `layer_height_mm`, wall widths and loops, `infill_percent`, solid layers | `AppModel.swift:438-441`; `RemoteRunner.swift:864-873`, `:1005`, `:1020-1025` VERIFIED |

**His v4 stand's job** (`agent-scratch/toreview/baseline/standv4/job.json`, written by the app 2026-11-20; VERIFIED): mode `minimize_plastic` (Minimize plastic ON) with a design box of 127 x 65 x 70 mm; 1 load group (402 N along +y on face 50); 6 anchor faces; 23 protected faces at 1 mm; 12 bolt clearances (4 on anchored faces, 6 drawn by hand; the run's log lists them); 63 keep regions (Protect's slabs and cylinders); 2 keep-outs (the pocket, 40 x 22 x 70 mm, and a slot above it); material PA12. Picture `stand_marks.png` draws the 63 regions (cylinders drawn as their bounding boxes) and the 2 keep-outs.

#### 1b. How the core turns each into the design space and the loads

- **Parsing** (`job.cpp`): top-level keys `job.cpp:550-554`; loads keys `:654-657`; `redesign` must be "strengthen" `:1078-1083`; keep regions `:1206-1248`; design box and keep-outs (keep-outs need a box) `:1250-1259`. VERIFIED
- **Loads and anchors land on the drawn faces' own nodes.** The run log says so: "anchors: the drawn faces' own nodes, 612 held on 6 anchors" (`opt24/gen3_standv4_on/run.stdout`). VERIFIED (log). The tagging code itself I did not trace tonight. INFERRED
- **A pad of solid material behind each anchor and load face**, sized by the core: `want_pad = minimize_plastic || (growth && kGrowthPathAnchorPad)` (`loadcase.cpp:1089`). On the v4 stand: "13.39 mm of material behind the face -> pad 1.64 mm" (log). VERIFIED
- **Protect**: each protected face's skin is frozen solid to its depth (`loadcase.cpp:1094-1262`). The v4 log: "face-protection face=50 voxels_frozen=770 depth=1 ... status=ok", one line per face. VERIFIED
- **Keep regions**: the part's own material inside each region is frozen solid (`loadcase.cpp:1263-1282`). VERIFIED
- **Design box**: handed to the optimiser with the keep-outs (`loadcase.cpp:1286-1289`). A growth run with no box gets a minimal box around the part, and the receipt says so (`:1290-1311`). VERIFIED
- **Redesign to strengthen** sets `domain_box_only` and `volume_basis_domain` (`loadcase.cpp:1340-1343`): the part outside the box is emptied (`minimize_plastic.cpp:695-700`) and fractions are of the box, not of the part. VERIFIED
- **Keep clear and Protect's air** become a "must stay empty" overlay; the frozen part wins where they meet (`loadcase.cpp:1350-1376`; `minimize_plastic.cpp:766-781`). VERIFIED
- **The design space** (`minimize_plastic.cpp`):
  - no box: the part's own grid, every drawn cube free, the rest empty (`:619-631`, `:762-765`). VERIFIED
  - a box: `expand_design_domain` with `freeze_imported_part = false`, the default (`pipeline.hpp:280-290`; `minimize_plastic.cpp:636-664`). The comment reads: "handoff 080 made the imported part an Active/REMOVABLE region, so only the 1-voxel Load/Fixture BC skin is pinned". The whole box is free; pads, Protect skins and keep regions are frozen solid; keep-outs and clearances are frozen empty. VERIFIED

#### 1c. The modes, and what each starts from (the heart of his question)

| mode | design space | the start | how much plastic | where the drawn body constrains |
|---|---|---|---|---|
| Minimize plastic, **no box** | the drawn part only | a regular pattern of holes inside the drawn part (`plsm.cpp:396-420`); each later rung from the rung before | 68, 52, 38, 26 % of the drawn part (`loadcase.hpp:121-130`; the run logs it: "ladder: REDUCTION [0.68, 0.52, 0.38, 0.26 x the part]") | **everywhere**: the result can only be a subset of the drawn part. VERIFIED |
| Minimize plastic, **with a box** (his v4 job as the app sent it) | the whole box minus keep-outs | **the hole pattern over the whole box**, not the drawn part (`plsm.cpp:396-420`: the seed is the hole array unless a design is handed in; rung 0 hands none in, `minimize_plastic.cpp:1798-1811`) | the same fractions **of the drawn part's volume**, spread anywhere in the box (`minimize_plastic.cpp:1592-1609`, "part_relative") | only through his tagged faces (loads, anchors, pads, Protect, keep regions) and **the amount of plastic** (tied to the drawn part's volume). VERIFIED in code; the picture `stand_setup.png` (right) shows today's result on his v4 stand: the drawn sloping sides are gone and new supports stand in their place (`baseline/standv4/out_fix/variant_068.stl`, the 68 % rung, margin 1.89, run 2026-11-21 at res 96) |
| Redesign to strengthen (Mac, box) | the box only (the part outside it emptied) | the reference is the drawn part, certified as drawn (`to_strengthen.inc:312-322`); the ceiling is the box filled solid, certified (`:323-360`); the search runs at half resolution, at least 48 (`:365-372`); its first coarse run starts from the hole pattern over the box, later ones from the latest coarse design (`:381-388`) | searched: version 1 just meets his margin, versions 2 and 3 each 10 % over the version before on its verified margin (`:31-37`); a target above 0.95 x the ceiling is refused (`:664-690`) | only through his tagged faces and as a yardstick: the drawn part's margin is reported, and the overlap with the drawn part is measured ("essentially your original" above 0.9, `:896-898`, `:954`). VERIFIED |
| Generative (stage 6 switch `TOPOPT_GENERATIVE=on`, `to_stage_switch.hpp:151-158`; not in the app) | as Redesign to strengthen | shape 1 from the hole pattern; shapes 2 and 3 from numbered hole-pattern recipes (`shape_recipe.hpp`); one loop lowers the plastic level by level, heaviest first: margin 2.0, 1.75, 1.5 (`to_strengthen.inc:426-560`) | the lightest design the loop reaches at each level, certified per level, then verified like the others | as Redesign to strengthen. VERIFIED |

The growth ladder (1.55 / 1.25 / 1.10 x the part, `loadcase.hpp:126-128`) is the Minimize-plastic-off path without the strengthen key. When the app reaches it today I did not trace (the strengthen key goes out whenever a box exists and the Mac runs it; the iPad does not offer it). INFERRED

**What his drawn body does, in one list** (VERIFIED from the rows above):
- With no box it is the outer limit of the result.
- With a box it is **not** the start and **not** the limit. It still gives:
  - the faces the loads, bolts and Protect sit on;
  - the pads behind loaded and anchored faces;
  - the exact surface inside Protect's regions;
  - in Minimize plastic, the amount of plastic;
  - in Redesign to strengthen, the reference margin.

#### 1d. Versions, verify, finish, export

- **Fine run** at the job's resolution from the passing coarse design, its loose pieces taken out (`to_strengthen.inc:756-780`). VERIFIED
- **Verify**: the exported solid is re-cut into cubes and certified by `analyze_job`, the same check `topopt-cli analyze` runs (`:785-790`). Up to 2 repairs, each adding material by the shortfall (`:921-930`); status "verified" or "repaired" (`:953`). VERIFIED
- **Export**: `variant_export_model_mesh` with the keep regions (`:789-790`, `:838-839`). Inside each keep region the file carries the CAD's own surface: "(export − K) ∪ (part ∩ K)" (`ProtectKeepRegions.swift:5-7`). Elsewhere the surface is today's smoothed cube surface. Stage 3's smooth surface is not in this line (section 3, row 8). VERIFIED
- **Bake orientation** is off in his v4 job (`"bake_build_orientation": "off"`), so the files are in the model's frame. VERIFIED (job.json)

### 2. What real generative design is (stage 6 research, `stage-6-generative.md` section 1, and `01-research.md` 3b)

**What the commercial tools take as input.**
- *Autodesk Fusion* (its help page "Design space", read through a search summary on 2026-11-29; the page itself was not opened):
  - **preserve geometry**: bodies that must be in the final shape;
  - **obstacle geometry**: bodies that must stay empty, with an optional offset;
  - an **optional starting shape**: with none, it "will simply build one that encompasses the preserves";
  - the **design space**: the bodies that take part.
- Its objectives: **minimise mass with a safety factor**, or maximise stiffness with a mass target; an optional displacement limit (Fusion help, "Specify objectives", search summary only; `stage-6-generative.md` section 1 table).
- *Vlah, Žavbi, Vukašinović 2020* (DESIGN 2020, 10.1017/dsd.2020.165; sections 4 to 7 read):
  - the run was "minimize mass, Sf ≥ 1";
  - more than 100 designs in 8 groups, in 2.5 hours;
  - the variety came from 4 materials x 4 ways of making the part, compared side by side by mass and stress.

**What the literature adds** (each paper's reading is recorded in `stage-6-generative.md` section 1; papers in `agent-scratch/togenerative/papers`, read in place):
- **The lightest part under a strength limit is solved inside one run**, not by trial: Le et al. 2010 (10.1007/s00158-009-0440-y); Picelli et al. 2018 on a level set (10.1016/j.cma.2017.09.001, about 200 to 900 iterations); Salazar de Troya and Tortorelli 2020 in 3D (10.1007/s00158-020-02618-z, 368 iterations).
- **Stiffness first and strength fixed after "is not sufficient"**: Holmberg et al. 2013 (10.1007/s00158-012-0880-7). That is what today's search does.
- **Print rules belong inside the loop**: Langelaar 2016 and 2017, Gaynor and Guest 2016, Allaire 2017 (`01-research.md` 3b).
- **"Generative" means several outcomes to choose from**: Krish 2011; Matejka 2018; diversity constraints, Wang et al. 2018 (10.1007/s00158-017-1762-9); deflation, Papadopoulos et al. 2021 (10.1137/20M1326209); a path down from solid, Suresh 2013 (10.1007/s00158-013-0899-4).

**So "generative" differs from optimising a drawn part in seven ways.** It starts from:
1. connection geometry only (preserve);
2. obstacles;
3. a design space, not the drawn body.

And it delivers:
4. the lightest mass that meets a strength target;
5. several genuinely different outcomes;
6. print rules inside;
7. smooth bodies a CAD tool can take.

### 3. The gap, one row per capability

Columns: **App** = in the app as it is; **Core** = in the core's run path today; **Stage 6** = built in stage 6 so far, behind its switch; **Elsewhere, off** = built in the rebuild but not on; **Missing** = what has to be built and by whom.

| # | capability | App | Core | Stage 6 | Elsewhere, off | Missing, and who |
|---|---|---|---|---|---|---|
| 1 | keep this exactly (preserve) | Protect, per face, to a depth; exact Protect regions (1a) VERIFIED | frozen solid; the export carries the CAD there (1b, 1d) VERIFIED | - | - | nothing for the method. A cosmetic choice: Protect is a skin on drawn faces, not a separate body; enough for bolts, pockets and seats. INFERRED |
| 2 | stay out (obstacles) | Keep-out boxes; Keep clear, automatic for anchored bores (1a) VERIFIED | frozen empty (1b) VERIFIED | - | - | negative CYLINDERS and positive boxes after the first are drawn but not sent (`DesignBox.swift:429-438`): #362 (app, job contract) and the core (a cylinder keep-out). VERIFIED |
| 3 | design space | Allow growth, the first box only VERIFIED | the box, the drawn part free inside it (1b) VERIFIED | - | - | a design space other than a box: not asked for yet; his decision. INFERRED |
| 4 | not started from the drawn part | yes, whenever a box is drawn VERIFIED | hole pattern over the box (1c) VERIFIED | recipes for shapes 2 and 3 VERIFIED | - | nothing. Minimize plastic still ties the amount of plastic to the drawn part's volume (1c): for real generative the amount comes from strength (row 5). VERIFIED |
| 5 | lightest mass for a strength target | the safety margin (one number) VERIFIED | Redesign to strengthen: a search of up to 6 half-resolution runs per version, stiffness optimised, strength checked after (`to_strengthen.inc:20-45`) VERIFIED | the fallback: one loop lowers the plastic level by level, each level certified (`generative.cpp`; U2, U4 pass) VERIFIED. On real parts: Base version 1 23 % lighter than today's; v4 stand version 1 8 % HEAVIER, every version repaired twice (the coarse levels 1.54 to 2.06 read lower at full detail: 1.08, 1.31, 1.74) VERIFIED | stress inside the loop: designed (`stage-6-generative.md` 2, method A) and the hook described (4.7); waits for stage 3's release | the stress constraint in the loop: me (core); the hook in `plsm.cpp`: TOSurface (TOReview's routing); measured on Base and v4 against the fallback. VERIFIED (status), the gain INFERRED |
| 6 | several genuinely different outcomes | 3 versions from one search VERIFIED | they differ only in strength, so they look alike VERIFIED | 3 shapes from different hole patterns at the sturdiest level; a shape 90 % like an earlier one is hidden (`generative.cpp`, U4) VERIFIED. On real parts they look alike (v4: 57 % and 67 % shared) VERIFIED | - | variety from INPUTS (print direction, style, margin, material, as the tools do) and KeepAway (needs row 5's loop constraint): me (core); his decision on which inputs. INFERRED |
| 7 | print rules inside | checked after VERIFIED | thin spots pushed out, loose pieces joined, after the run (`stage-4-rules-in-the-optimiser.md` lines 7, 17-28) VERIFIED | - | stage 4a: one-line wall (`TOPOPT_STAGE4=wall`), sealed pockets (`pocket`), thin-member notice (`member`); overhang and load-path functions built but not called (`stage-4-rules-in-the-optimiser.md` 53-180; `to_stage_switch.hpp:108-135`) VERIFIED | stage 4b: overhang along the print direction, smallest wall and hole during the run (after stages 3 and 5): the lead; his decisions on the angle and orientation. VERIFIED (status) |
| 8 | smooth bodies | today's smoothed cube surface VERIFIED (pictures) | as the app | - | stage 3 (TOSurface): the surface from the optimiser's own function; closing report bd651611 on `claude/topopt-stage-3-surfaces-7f58fd`; NOT in this line (`git merge-base --is-ancestor` false) VERIFIED | review, merge and release: TOReview, #362 |
| 9 | show the outcomes, pick one, carry on | no VERIFIED | `strengthen/generative/shapes.json` and `.togds` saves exist only behind the switch VERIFIED | the contract (`stage-6-generative.md` 5.1: the shapes block, `shapes`, `continue_from`) VERIFIED | - | the screens and the job keys: #362, after release 25 (TOReview's word, 09:20Z); `continue_from` in the core: me |
| 10 | a strength number that holds | one number VERIFIED | stage 2's reading; for PA12 "no published stress-reading length: this material keeps today's strength reading (one voxel)" (v4 log) VERIFIED | - | - | a material length for PA12 (and his PA6): data, his question (stage 2). VERIFIED |
| 11 | a stiffness limit | not asked VERIFIED (`01-research.md` 3b inputs) | the deflection is reported (`max_deflection_mm`) VERIFIED | - | - | his decision whether to ask; then a second constraint in the loop (row 5's machinery). INFERRED |

**Honest findings from the real runs** (all VERIFIED from the run folders named):
- **Older stand** (`opt24/gen2_stand64_on`, `toreview/g2.out`):
  - as drawn margin 5.80, the box filled solid 6.90;
  - the frozen pieces alone certify 4.04 at 2.1 % of the box, which is 2.7 x the 1.5 level;
  - so all three levels are the same design: 81.0 g, verified 4.72, "held at the smallest volume".
  - Nothing is left to design there.
- **Base** (`opt24/gen2_base64_on`, `_off`; grams below are the runs' own counts, `mass_grams`; by file volume the versions 1 are 150.7 g and 186.9 g, so 19 % in place of 23 %; the on run was built before the memory fix 1995701d, so its 3.25 GB peak is the old figure):
  - as drawn 63.0 g, margin 0.66;
  - today: version 1 120.0 g at 1.68, versions 2 and 3 unreachable;
  - Generative: version 1 92.5 g at 1.55 (**23 % lighter than today's version 1**), version 2 177.1 g at 1.83, version 3 (target 2.0) refused before any run because it is above 0.95 x the box filled solid (1.97);
  - overlap with the drawn part: 0.43 and 0.27 (Generative), 0.36 (today). A new body, not the drawn tray.
- **Tiny job sensitivity** (`stage-6-generative.md`, limits): a change in the fifth digit of the strength scale moved the descent at iteration 103. The verified margin went from 3.33 to 2.74. The file check, not the loop, is the judge.
- **One design in place of three** when a floor binds: the older stand above, and the L-shaped test part's shapes 2 and 3 (floor-limited, `stage-6-generative.md` 6a.3).
- **The versions come from one loop**, so they are the same shape at three weights. The shapes come from different starts, but on his v4 stand his marks fix most of the material (picture `stand_marks.png` beside `stand_shapes.png`).
  - Which faces the 23 are: INFERRED from where the 63 keep regions sit (`job.json`, listed by position):
    - slabs on the pocket's four inner walls (faces at x = ±20.3 mm and y = 10.8 mm over z 0 to 69, and the front wall around its holes);
    - cylinders on the 6 round holes in the front wall (axis along y);
    - cylinders on the 6 upright holes in the foot (axis along z);
    - slabs on the bottom face.
  - The 6 anchors are, INFERRED, the foot's 6 upright holes: their Protect counts come in two sizes of three (56 and 84 cells), as the foot's holes do (7.1 and 9.1 mm regions). The front holes are all one size.
  - "The optimiser only adds the supports between them": INFERRED from the pictures; the frozen cells themselves are not in the run folder.
- **v4 stand** (`opt24/gen3_standv4_on`, `_off`; built from TOReview's tip with stage 6 at 5c54939d and the void-load fix 75b6644c, `toreview/g3.sh`):
  - as drawn 85.8 g, margin 2.75; the box filled solid 5.26 (`out/report.json`, strengthen block);
  - Generative's loop: levels 2.0, 1.75, 1.5 certified on the half-resolution grid at 2.06, 1.79, 1.54, keeping 4.7, 3.2 and 2.6 % of the box; shapes 2 and 3 new, sharing 57 % and 67 % (`strengthen/generative/shapes.json`);
  - versions: 44.2 g at 1.79, 46.9 g at 1.87, 51.2 g at 2.12, each **repaired twice**. The first fine files verified 1.08, 1.31 and 1.74, up to 30 % below their coarse certificates (1.54, 1.79, 2.06);
  - overlap with the drawn part 0.40, 0.41 and 0.45; deflection 0.57, 0.44 and 0.45 mm;
  - the run: 4,246 s, peak 549 MB;
  - today's method (off, `opt24/gen3_standv4_off`; `run.stderr` ends rc 0 after 3,243 s, peak 515 MB; `out/report.json`): version 1 target 1.5, verified 1.55, 40.6 g, no repair, overlap with the drawn part 0.37; version 2 target 1.71 (1.1 x 1.55), repaired once, 47.8 g at 1.84; version 3 target 2.03, merged, "the same design as version 2", 48.0 g at 2.03. Its coarse search for version 1 ran 6 runs and chose 4.06 % of the box (run.stderr). The script's limiter printed "TIME LIMIT" at 06:09 but the run went on to finish (`toreview/g3.out`; that zsh runs the trap only after the running child returns is INFERRED from the times);
  - **comparison on the runs' own counts** (`mass_grams`, printed cubes at the fine grid, `pipeline.hpp:1413-1415`): version 1 today 40.6 g at 1.55 against Generative 44.2 g at 1.79 (today 8 % lighter); version 2 47.8 g at 1.84 against 46.9 g at 1.87 (level); version 3 merged against 51.2 g at 2.12. By file volume x PA12's 1.01 g/cm3: today's version 1 41.0 g, Generative's 46.3, 49.7 and 55.5 g;
  - Generative's version 1 attempts, by file: 34.6 g (verified 1.08), 41.2 g (1.40), 46.3 g (1.79);
  - why it lost version 1, VERIFIED in part: today's search aims 10 % above the target (`kStrengthenDelta = 0.10`, `to_strengthen.inc:38`) and brackets the amount with real coarse runs; Generative's loop stops a level at 1.02 to 1.03 x the level (the log's "settled at 1.03 x the level") and kept 2.6 % of the box for version 1 against today's 4.06 %. That the coarse-to-fine gap is the deeper cause is INFERRED from the attempts above;
  - an earlier attempt at today's run (03:28, before the void-load fix 75b6644c) ended "load applied to a void DOF" after 1,011 s; its files were replaced by this run;
  - the third run TOReview named (gen4, the 63 keep regions removed) was cancelled by TOReview as low value and is left out.

### 4. The plan: from today to real generative

Ordered so that he sees a generated body on his own v4 stand as early as possible. No dates. A size only where a run supports it.

1. **"Connections only" on the v4 stand** (no code).
   - *Built*: nothing. TOReview runs Generative on a copy of his v4 job, keeping only the protected faces he names (plus the loads, bolts, keep-outs and box). I render it.
   - *Done when*: he sees, on his v4 stand, a body grown only from his connections, with its grams and verified margin beside his drawn stand's 86 g and 2.75.
   - *Depends on*: his answer (decision 1); the heavy slot.
   - *Who*: TOReview (run), me (pictures).
   - *Size*: one run. The Generative run with his marks took 71 minutes on the Mac (4,246 s, three shapes, peak 549 MB).
   - *Not known*: how much changes. If the pocket walls and the bolt holes must stay, the supports between them are what can change.
2. **Stop the fallback's overshoot.**
   - *Built*: each level's loop target set above the level by the same 10 % today's search uses (`kStrengthenDelta`, `to_strengthen.inc:38`), in my files (`generative.cpp`, `to_strengthen.inc`'s generative block), behind the switch.
   - *Done when*: on his v4 stand, Generative's version 1 passes its file check on the first try and is no heavier than today's version 1 (40.6 g at 1.55); the Base keeps its lead.
   - *Depends on*: nothing new; one v4 run and one Base run in the heavy slot.
   - *Who*: me; TOReview reviews and runs.
   - *Not known*: whether 10 % is enough on every part. The first files fell short by up to 28 % (1.08 against 1.5), so a fixed aim may not cover it; the coarse-to-fine gap itself is the deeper cause (INFERRED).
   - *Status, 2026-11-29 (TOReview's order of 11:38Z)*: built behind the switch.
     - The repair by the miss is ON: a margin miss grows the amount by (target x 1.1 / verified)^(1 / 0.75) (today's `kStrengthenDelta` and `kStrengthenGamma`), with no x1.25 floor. No small test misses, so only the v4 stand exercises it.
     - The level aim is built but OFF by default. At 0.10 the U2 bar failed on levels 2.0 and 1.75 and the plate bar on all three, even measured from the aim. The small parts came out heavier: plate 38.6 / 33.4 / 28.9 % of the space against 33.8 / 29.8 / 24.1 %; tiny job 2.49 g at 3.11 against 2.30 g at 2.74. `TOPOPT_GEN_AIM=0.10` turns it on for a measuring run.
     - `TOPOPT_GEN_SHAPES=1` runs shape 1 only (the tiny job: 138 s against 228 s).
     - With the aim off, U2, L, plate, U4, descent, shapes and state pass with the same figures as before. The switch unset gives the same bytes as before on the tiny job (only timings, paths and the build fingerprint differ).
     - Waiting: TOReview's ruling on the aim, and the v4 run against today's 40.6 g at 1.55.
   - *Status, ONE JUDGE (TOReview's orders of 12:04Z and 14:08Z)*: built behind the switch.
     - The job path certifies every level with the bracket's own coarse reading. That reading is `certify_design_on_domain` (TOSurface's extraction, merged from 131852e6), read the way the bracket reads a coarse run: accepted gives `margin_effective`, a design failing for another reason reads 0.
     - The job path aims at today's x 1.1 above each level, capped by the ceiling rule. Once the two raises are spent, a design at or above the level still ships, and its note says it landed under the aim. `generative_levels` (the small shapes, its own reading) keeps no aim: U2, L, plate, U4, descent, shapes and state pass as before.
     - Build direction: the function applies no orientation. The app sends bake "off" (`RemoteRunner.swift:973`), so every app job certifies at one fixed direction in the ceiling, the bracket and the file check alike. A job on bake "auto" with no direction declared gets the ceiling's chosen direction declared for the reading.
     - Tiny job: 2.57 g at 3.86 on the first file check, no repair (coarse reading 2.25, where Generative's own reading gave 2.72 and 2.30 g at 2.74). On this part the bracket's reading is the cautious one; the v4 stand decides. The switch unset gives the same bytes as aec226db.
3. **Generative in the app (the fallback, as built).**
   - *Built*:
     - the shapes block in report.json and the pick screen (#362, after release 25);
     - `continue_from` in the core, so a picked shape carries on to the lighter levels (me);
     - the switch's flip after its gate (TOReview).
   - *Done when*: on his iPad, his v4 stand run on the Mac shows 3 shapes, he picks one, and gets its 3 strengths with grams and verified margins.
   - *Depends on*: step 2; release 25 shipped; stage 6's gate.
   - *Who*: #362, me, TOReview.
   - *Not known*: the run time with shapes on the Base: 3 shapes add 2 runs at the sturdiest level (stage 6a.3).
4. **The smooth surface.**
   - *Built*: stage 3 merged, its switch flipped, released.
   - *Done when*: his v4 stand's version file has no staircase, and the drawn faces are exact.
   - *Depends on*: TOReview's review of bd651611; #362's release.
   - *Who*: TOSurface, TOReview, #362.
   - *Not known*: its effect on Generative's numbers. The surface changes what the file check certifies, so the margins move.
5. **Strength inside the optimiser** (method A of `stage-6-generative.md`).
   - *Built*: the hook in `plsm.cpp` (TOSurface, `stage-6-generative.md` 4.7, after stage 3's release); the stress constraint (Kennedy's induced form, normalised as Le and Picelli do) in my files.
   - *Done when*: on his Base and v4 stand, one run per shape reaches each level, verified within 5 % of the target with no repair, and is lighter than today's method's version (on the v4 stand today's version 1 is 40.6 g at 1.55).
   - *Depends on*: step 4.
   - *Who*: TOSurface, me.
   - *Not known*:
     - whether it is lighter than the fallback on his parts;
     - the run time (one extra solve per step);
     - the PA12 strength reading (gap row 10).
6. **Print rules inside the optimiser** (stage 4b).
   - *Built*: overhang along the print direction and the smallest wall and hole during the run.
   - *Done when*: his v4 stand's versions print with no supports in the free region and no wall under one line.
   - *Depends on*: steps 4 and 5; stage 5's speed.
   - *Who*: the lead.
   - *Needs his decisions*: the overhang angle; who sets the print direction.
7. **Outcomes that really differ.**
   - *Built*: shapes from different INPUTS (print direction, style, margin; material if he wants), and KeepAway (each new shape kept away from the earlier ones, using step 5's constraint machinery).
   - *Done when*: on his v4 stand the shapes share under half of their new material, each still verified.
   - *Depends on*: steps 5 and 6.
   - *Who*: me; the screens are #362's.
   - *Needs his decision*: which inputs, and how many outcomes.
   - *Not known*: how much room his marks leave. On the v4 stand they fix most of the material (gap row 6).
8. **One button** (stage 9).
   - *Built*: one small job block and one flow, with the outcomes side by side.
   - *Who*: #362 and UI-Notes.

**What needs his decision, all in one place:**
- step 1: which protected faces stay;
- the flat bottom plate (overview, decision 2);
- step 6: the overhang angle and the print direction;
- step 7: which inputs make the outcomes differ, and how many outcomes;
- gap row 10: the material data for the strength reading;
- gap row 11: whether to ask for a stiffness limit.

### 5. Evidence with pictures

> **12-01 build note (read section 8 first):** every number and picture in this file from runs on his parts came from builds WITHOUT Manifold and lib3mf. They are not what the app ships.


All read in place from `~/dev/TopOpt/agent-scratch/toreview/opt24/` and `baseline/standv4/`. Rendered by `agent-scratch/togenerative/render_real.py`. The drawn parts are shown as the analysis cubes (2 mm on the stand), so they look stepped.

- `stand_marks.png`: his v4 stand as drawn; Protect's 63 regions (red); the 2 keep-outs (sand).
- `stand_setup.png`:
  - as drawn (86 g, margin 2.75);
  - the box filled solid (margin 5.26: the strongest the space allows);
  - today's Minimize plastic on his v4 job (68 % of the drawn part, margin 1.89): the drawn sloping sides are gone, so even today the box run does not keep the drawn body.
- `stand_shapes.png`: the three Generative shapes at the sturdiest level (margin 2.0), on the rough half-resolution grid (`strengthen/generative/shape<k>_level0.togds`): margins 2.06, 2.02, 2.05; 4.7, 5.1 and 4.5 % of the box; shapes 2 and 3 new (57 % and 67 % shared).
- `stand_versions.png`: today's three (41 g at 1.55; 48 g at 1.84; version 3 the same as 2) above Generative's three (44 g at 1.79, 47 g at 1.87, 51 g at 2.12); the runs' own grams.
- `base_below.png`: his Base from underneath:
  - as drawn (63 g, 0.66);
  - today's version 1 (120 g, 1.68);
  - Generative versions 1 (93 g, 1.55) and 2 (177 g, 1.83).

### 6. Release 27 (smooth surfaces on): the floor-bound labelling fix (for release 28: approved by the reviewer 12-01 08:12Z, coded 12-01)

TOReview 2026-11-30 20:02Z, item 4. Found by `test_to_stage6_levels` on 7169607c with `TOPOPT_SURFACE` unset: it fails 4 checks; with the switch off it passes. The level rules are unchanged; the B-spline loop's iterates on the 16x6x6 beam break the 2-voxel floor from 69 % of the space down (from 42 % with the switch off).

**What goes wrong.**
- Level 2 holds at 60.9 %, where every strong-enough reading is under the floor. The descent caps those just under 1 and raises once to 62.2 %, settles and ends `Done` ("settled at 1.20 x").
- `floor_bound` in `close_level` (`generative.cpp:212`) counts only a `Refused` descent with floor misses. So level 2 ships "accepted", 19.8 % over, and fails the 5 % bar. A floor-limited level is exempt from that bar.
- Level 1.75 starts from level 2's design and ships the same 62.2 % (28 % over). It fails the 5 % bar and "lighter".

**Fix part 1: a floor raise is counted, and a Done descent built on floor raises is floor-bound.**
- `DescentState` gains `floor_raises`: a raise whose hold had at least one reading that met the level before the floor capped it. The fix keeps the hold's strongest *uncapped* headroom beside `hold_best`, and the raise counts when that is >= 1.
- `close_level` reads: floor-bound when `floor_misses > 0` and either
  - (a) the descent ended `Refused`, as today; or
  - (b) it ended `Done`, `raises > 0`, `raises == floor_raises`, and the shipped margin is over the band.
- A Done descent that raised for strength (any raise that is not a floor raise) stays "accepted", as today. The label and reason are the existing "thinnest member" text.

**Fix part 2: a floor-limited level no longer ends the search; only the smallest volume does.**
- Today `limited = floor_limited || at_smallest_volume` copies the level's design onto every lighter level with no run. That assumes the floor is a property of the volume, so a lighter level could not get under it.
- The beam shows the floor is a property of the path. With the switch on, level 1.5 reaches 59.7 % with every member 2 voxels or thicker, starting from 62.2 %.
- Change: only `at_smallest_volume` copies. After a floor-limited level, the next level starts exactly as after an accepted level does today: from the shipped design at its fraction (`restart_fill = shipped_fill`, `restart_fraction = shipped_fraction`, `descent_start(aims[k], ...)`). It never starts from the seed or from a lighter iterate that broke the floor.
- The "no heavier" rule stays. A lighter level that cannot go below the level before it ships that level's design ("the same design as level X"), never a heavier one.

**Expected on the beam with the switch on** (from the probes, not a build of this design):
- 2.0: floor-limited at 62.2 %;
- 1.75: floor-limited at 62.2 %, the same as level 2. The probe's wider test labelled it so; its 2 tightenings must still be shown to be floor raises, not a file-check raise;
- 1.5: floor-limited at 59.7 %, run from 1.75's design as before, no longer raised to 62.2 %.
- Result: 3 of the 4 checks pass.
- The 4th (level 1.5 no heavier than today's bracket, 52.5 %) still fails as the test stands. With the switch on, that bracket design breaks the 2-voxel floor, so it is held to less than Generative.
- Reviewer 2026-11-30 21:15Z: the comparison bracket is floor-checked too, like for like. Its search accepts a fraction only when the design both meets the level and holds `generative_floor_holds`. That change comes WITH this fix, not before. Release 27 lists the test as known (Generative is opt-in); this fix is for release 28.

**Cost and risk.**
- One more level run after each floor-limited level. On the beam that is seconds; on his parts, about the same as a level that is not floor-limited.
- The at-smallest-volume copy is unchanged, so his older stand (all three levels at 2 %) runs exactly as today.
- Files: `generative_descent.cpp`/`.hpp` (the counter) and `generative.cpp` (`close_level`). No file outside stage 6.
- The mark before anything ships: same bytes with the switch off (the beam and the tiny job), and the three level checks with it on.

**Coded 12-01 (reviewer 08:12Z), with the bracket fixes and the Keep-clear reason; marks on the full build (Manifold yes, 0 "no Manifold" lines):**
- Same bytes with every switch off, old build (e49f5f1c code) against new: the tiny job and the tiny job with a Keep box, 0 differences in the STL, f64, bin and csv files; no new report keys.
- `test_to_stage6_descent` PASS, with 2 new checks (a floor raise counts; a raise for strength does not).
- `test_to_stage6_levels`, smooth surfaces off: PASS. On: the three level checks pass as predicted: 2.0 and 1.75 floor-limited at 62.2 % (1.75's 2 tightenings are floor raises), 1.5 floor-limited at 59.7 %, run from 1.75's design.
- The comparison still FAILS on. Today's bracket, now floor-checked, passes at 58.4 % (its 52.5 % breaks the floor), so level 1.5 is 1.3 points of share heavier than it.
- One change from the text above: after a floor-limited level, the next one is handed on when the loop holds the shipped design, exactly as after an accepted level. A first build that always restarted left level 1.5 refused at 63.2 % and shipping 62.2 %.
- Generative on the tiny job: v1 2.60 g, the same design as v2 before, is now 2.24 g; v2 2.60 g and v3 2.72 g unchanged.

### 7. The thickness slider (his idea and his design, 11-30 / 12-01; PLAN ONLY, no code until he says yes)

#### In plain words, for you

**Your design.** Generative makes each shape once, at the strength you asked for (1.5 means it holds 1.5 times your load). Then you get a slider that thickens only the shape's own body; your faces, screw holes and keep-clear spaces stay exactly as drawn. While you drag, a quick **preview** shows what the thicker shape will look like. When you let go and press a button, the app makes it **for real** and tells you its true strength.

**What you see while you drag (the preview).**
- The thicker shape, redrawn from numbers the Mac keeps ready, and its weight.
- No strength number. The preview never shows a strength it has not measured.
- How fast. TOSurface measured it on your v4 stand at detail 64, on one Mac core:
  - About 0.55 seconds per redraw, under the 1 second you asked for.
  - Getting the numbers ready takes about 7 to 9 seconds per version. The Mac does it at the end of the run, so opening the slider costs you nothing.
- Honestly, 0.55 seconds is not yet a shape that follows your finger smoothly. It redraws about twice a second while you drag. The iPad has not been timed yet. Its graphics chip may be much faster; #362 owes that number.
- How close it is to the real thing. The preview is drawn on a grid of about 1 mm, so its surface can sit a hair off the real file's surface; how far is not measured yet. Its edges at your drawn faces are only approximate. It already removes the thin slivers the real file would remove, so it never shows something the file will not have.

**What "for real" can mean: two choices, and you can use both.**
1. **Thicken the shape you picked, exactly as previewed.** The Mac makes the exact file (about 1 second) and checks its strength. One strength check on your screw-hole stand took 1.6 to 1.7 seconds in my three tests. TOSurface's estimate from reading the code is 7 to 70 seconds. The first trial measures it. You get the true weight and the true strength in seconds, not minutes.
2. **Re-run the solver at that weight.** The solver designs a new shape for exactly that much plastic, instead of thickening the old one. It can come out stronger for the same weight, but it takes as long as a normal Generative run, about half an hour or more on your stand.
- **Both together.** You get choice 1 at once, and choice 2 runs in the background. Then you see the two side by side and keep the better one.

**Why "for real" is needed at all.**
- Thicker is always stiffer: adding plastic can never make the part bend more under the same load.
- Thicker is not always stronger. Strength depends on the weakest spot. Thickening can make a sharper inside corner, or close a hole and move where the force gathers, so the strength can even drop a little.
- So every strength number you see comes from a real check, never from a guess along the slider.

**What changes for you.**
- Versions 2 and 3 (aimed at 1.75 and 2) would be replaced by the slider on version 1's shape.
- The other shape families stay.
- Until you say yes, nothing changes.

**Your answers (12-01).**
- **"For real":** both, thickening first. Your word: "agreed".
- **Versions 2 and 3:** replaced by the slider. Your words: "that's the idea!"
- **How far the slider goes:** up to 1.5 times the weight of the 1.5 shape (+50 %), or until the design space is full, whichever comes first. Your words (12-01), asked "2.5 times or 1.5 times?": "1.5 times".
- **Next:** the work goes in this order:
  - the core part, with the switch off proven to change nothing;
  - a trial on the test beam;
  - your v4 stand, with pictures of the preview beside the real file at a few positions, and the real strength of each;
  - the slider in the app (#362).
- **How long, honestly.** Work starts only when TOReview gives the start, after release 27 has shipped and the voxeliser fix is in. Then:
  - Three of us build our parts at the same time:
    - TOSurface: the drawing of the thicker shape, 2.5 to 3 days.
    - #362: the new job on the Mac and the slider in the app, about 36 hours of work, so about 4 to 5 days.
    - Me: the "for real" steps, the reports and the checks, about 2 days.
  - Joining the parts and running the checks: about 1 day.
  - The trials, first the test beam and then your v4 stand: 1 to 2 days, because runs on your stand wait in line for the Mac.
  - A release to your iPad: about 1 day.
  - In all, about 8 working days (7 to 10) from the start. How fast the preview is on the iPad itself is only known once TOSurface's part is in the app, near the end.

#### Technical

**Preview cache** (TOSurface, 12-01, MEASURED: stand at 64, 1 thread, Mac, throwaway patch removed, file bytes unchanged 00db1403).
- Today's `function_surface_mesh` takes 5.8 s. Of that:
  - frozen bodies 0.009 s;
  - stamps + neck floor 1.05 s (neck 0.10);
  - mesh 4.26 s (1.36 M field evaluations, cell 0.99 mm, smooth factor 2);
  - cut 0.44 s;
  - carrying bodies 0.02 s.
- The cache does not depend on the offset:
  - design phi;
  - solid side = min(stamps, neck, frozen solid);
  - void side = max(−stamped void, −frozen void);
  - stored as float, read by trilinear lookup.
- Built once: 0.76 s, 438 k points, 5 MB.
- Per step from the cache: +0.5 mm 0.445 s, +1.0 mm 0.450 s, about 143 k triangles before the cut.
- Preview step with the neck floor redone: about 0.55 s. Exact step with the cut: about 1.0 s.
- One-off per version: about 7-9 s at 64, at run end on the Mac. Most of it is the even-layer distance; see the spec, A (1).
- Limits:
  - Trilinear on a 0.99 mm lattice, so preview vertices can differ from the exact field; not measured.
  - 1 thread on the Mac; the iPad is not measured (#362).
  - The trim at drawn faces in the preview is approximate.
  - A raw shift of phi moves the surface by t/|grad phi|, 0.44-1.09 t on this stand. So the even layer uses a true signed distance; see the spec, A (1).
  - The re-fit clamps at 6 voxels, about 12 mm at 64. His range is 1.5x the 1.5 shape's mass; whether that passes 6 voxels depends on the part. The clamp is set from the design box's largest inscribed distance, so the range never meets it.
- These are TOSurface's files (`plsm.cpp`, `level_surface*`): I describe the change and TOSurface makes it.

**For real, choice 1 (thicken).**
- Exact step (about 1.0 s), then the file check (`recheck_file` / `analyze --mesh`).
  - I measured the check at 1.58 / 1.66 / 1.72 s real, 188-206 MB (his screw-hole stand, 3 versions).
  - TOSurface's code-read estimate is 7 s warm and up to about 70 s cold. The trial settles it.
- Today the worker has no mode for this (modes: run, analyze, lattice_variant, lattice_part, lattice_file). It needs a new mode, or `analyze` with an offset key, taking (job, version, offset) and returning STL + mass + margin. These are #362's files (`job.*`, `run_job.cpp`, `bridge.cpp`).

**For real, choice 2 (re-optimise).**
- A Generative level run at the target volume read from the previewed mass, seeded from the picked shape (the descent's own level step).
- Cost: one level of a normal run (at 64, 1 thread, his stand: tens of minutes).
- It needs a target-volume key on the job: #362's files.

**App** (#362, 12-01, code-read).
- The app keeps the STL, `design.bin`, `fields.bin` and the scenario fields. It does not fetch the alpha files or a cache.
- Either the Mac writes the cache at run end (about 7-9 s and about 7 MB per version at 64) and the app fetches it, or the app fetches alpha + `.meta` and builds the cache itself; on the iPad the cost of that is unknown.
- Preview on the device via `function_surface_mesh_regions` (the core is in the app). Pictures swap with no animation (his rule). Weight is shown while dragging; strength only after "for real".

**Monotone or not.**
- Compliance cannot rise when material is added under fixed loads.
- Peak stress is not monotone (re-entrant corners, hole closure).
- So margins come only from checks.
- If a thicker for-real check reads lower than a thinner one he already checked, the app says so plainly.

**Fallback.** If the iPad cannot preview at a usable speed, the Mac makes and checks a few steps at run end (15 steps about 0.5 min of meshing plus the checks), and the slider snaps between them.

**Switch.** `TOPOPT_GEN_SLIDER` (TOReview adds it to `to_stage_switch.hpp`). With it off, versions 2 and 3 stay as today.

**The mark before anything ships.**
- Same bytes with the switch off, on the beam and the tiny job.
- With it on, at each of a few offsets:
  - the preview against the exact file: max and rms distance, measured and shown;
  - the exact file contains the 1.5 body;
  - keep-clears stay empty;
  - faces are untouched;
  - mass rises with the offset;
  - margin from the check only.

**Sources.**
- Wang, F., Lazarov, B.S., Sigmund, O. (2011), "On projection methods, convergence and robust formulations in topology optimization", Struct. Multidisc. Optim. 43:767-784, doi 10.1007/s00158-010-0602-y. Eroded, intermediate and dilated designs come from one field by a threshold shift. Read from the abstract and later citations; the full text is paywalled.
- Autodesk help, "Explore outcomes in the Outcome View" (Fusion Generative Design): an iterations bar, with the properties updated to the chosen iteration. It does not say how the iterations are made, and it is not a thickener.

#### Interface spec (TOReview 12-01 05:03Z: written now, NOT coded until release 27 has shipped and the voxeliser fix is placed)

The three owners start from this on the same day. Names are proposals; each owner may rename in their own files, and the spec is updated to match. Range: his answer (12-01) is "1.5 times", so `top_mass_factor` = 1.5. It stays a parameter, and the slider always stops when the design space is full.

**A. TOSurface (`level_surface*`, `plsm.cpp`).**
```cpp
struct SurfaceOffsetCache;   // offset-free, 4 float channels, trilinear on the 0.99 mm (at 64) lattice: the signed
                             // distance to the offset-0 surface (even layer), solid side, void side, drawn part's SDF
bool build_surface_offset_cache(/* the same inputs as function_surface_mesh_regions */,
                                double max_offset_mm, SurfaceOffsetCache* out, std::string* why);
TriangleMesh surface_offset_preview(const SurfaceOffsetCache&, double offset_mm,
                                    FunctionSurfaceReport* rep);  // neck floor + loose pieces; approx. trim
TriangleMesh surface_offset_exact(const SurfaceOffsetCache&, double offset_mm, const TriangleMesh& part,
                                  std::string* why, FunctionSurfaceReport* rep);  // + exact cut, file-ready
struct OffsetMeasure { double volume_mm3, free_area_mm2; };   // inside the drawn part's cut, mesh-free
std::vector<OffsetMeasure> surface_offset_volumes(const SurfaceOffsetCache&, const std::vector<double>& offsets_mm);
bool write_surface_offset_cache(const SurfaceOffsetCache&, const std::string& path);   // for the app
bool read_surface_offset_cache(const std::string& path, SurfaceOffsetCache* out);
```
- `offset_mm = 0` through `surface_offset_exact` gives the same bytes as `function_surface_mesh_regions` with the same inputs.
- TOSurface's eight changes (12-01, accepted by TOReview 05:06Z):
  1. **Even layer.** The design channel is the signed distance to the offset-0 surface: MeshDistance on the uncut `mesh_level_surface` output, sign from phi, capped at `max_offset_mm`. It is not an eikonal re-distance on the 0.99 mm lattice, which is first order (about 0.5 cell) and would likely miss M6 at t = 1 mm. The one-off grows to about 7-9 s per version at 64, at run end on the Mac.
  2. **M6 gets an absolute floor** (in D).
  3. **Offset 0 calls today's path on the exact field** (M0b). Any t > 0 reads the cache. So M5's "strictly rising" starts at the first nonzero step, and the scale's t = 0 point comes from today's file.
  4. **`surface_offset_volumes` returns volume and free-surface area** per offset, mesh-free, inside the drawn part. I convert them to printed grams with the app's wall/infill model, because volume alone would miss M5's 0.5 % (walls).
  5. **The neck floor and loose pieces** read the offset field at each step, not today's rho-based bodies. Carrying-body labels come from the cache at voxel centres.
  6. **The preview trim** is the fourth channel, the drawn part's SDF, which closes the preview. Sharp edges are the risk for M1 near faces; measured in the trial.
  7. **The cache file** is 4 float channels plus a header, about 7 MB at 64. The Mac's `thicken_variant` REBUILDS the cache from the double alpha + job, in doubles (about 14 MB at 64), so a "for real" result never depends on a fetched cache. The app's preview copy stays float. The exact step stays on the cache (TOSurface 12-01 08:17Z): the double alpha alone gives either a raw shift, which is uneven (0.44 to 1.09 t on the stand, so it fails M6), or an even layer that needs a true-distance query at every field evaluation (about 1.4 M per mesh at 64, unmeasured, likely tens of seconds per step). The rebuild with the distance channel is the 7-9 s one-off, not #362's 1.8 s, which was without it.
  8. **`max_offset_mm`** is the voxel EDT maximum over the design space, so "the space is full" is reachable. The one-off grows with the box; timed in the trial.
- TOSurface's time: 2.5-3 working days for part A plus lock time, after calm E and release 27, on TOReview's start.

**B. #362 (`job.*`, `run_job.cpp`, `bridge.cpp`, the app).**
- For real, choice 1: a new mode, `"mode": "thicken_variant"`.
  - Request keys:
    - `"variant": {"design": "design.bin", "index" | "volume_fraction" | "fingerprint"}`, as `lattice_variant` does today;
    - `"alpha"` + `"alpha_meta"`, sent as multipart UPLOADS. Worker jobs are stateless, each in its own temp folder, the way `lattice_variant` sends `design.bin`. The worker rewrites the job keys to local names.
    - `"thicken": {"offset_mm": t}`;
    - plus the run's own job keys (loads, keeps, Keep clears, material, print settings).
  - Response: `out/thicken.stl` and `out/thicken_report.json` (keys in C).
- For real, choice 2: `"mode": "minimize_plastic"` with Generative on and `"reoptimise": {"seed_alpha", "seed_alpha_meta" (both uploads), "seed_variant": {...as above}, "target_mass_grams": g}`. One level only, seeded from the picked shape. The normal run outputs come back.
- **Rule** (#362's question, answered by A 3 and A 7):
  - A request never carries the cache.
  - Offset 0 calls today's path on the exact (double) field.
  - Any t > 0 is cut from a cache the Mac rebuilds from the uploaded alpha.
- **Fetch.** The app fetches alpha + `.meta` for EVERY version, whatever the preview does, because "for real" uploads them. The only open fetch choice is the preview: also fetch `variant_NNN_offset.cache` (about 7 MB at 64), or build it on the iPad from alpha. #362 picks after timing the iPad.
- **Strict schema.** `job.cpp` adds `thicken_variant`, `"alpha"`, `"thicken"` and `"reoptimise"`. `"reoptimise"` is refused unless Generative is on. The app's job key covers thicken and reoptimise. A slider whose run inputs have changed since (loads, keeps) is shown as needing a re-run, never reused.
- **OPEN, for the reviewer.** The worker runs one job at a time, so a re-optimise (30+ min) blocks later "for real" checks. Two options:
  - (a) #362's proposal: `thicken_variant` jobs (about 3 s, 200 MB) may run beside a running job, one at a time.
  - (b) A plain "Runs after the re-run" line in the app.
- **UI.** The slider shows the preview and the weight while dragging. Strength appears only from a choice-1 or choice-2 result.
- **#362's time:** about 36 h of its work. Its core half can start on day 1 against stubs. The iPad's real preview time is known only once A is in the app's core.

**C. Me (core, outside A and B).**
- With `TOPOPT_GEN_SLIDER` on, Generative makes level 1.5 only, per shape. With it off, nothing changes.
- The run writes the cache per shipped version, through A.
- `report.json` → `strengthen.versions[]`, per version: `"slider": {"cache": "variant_NNN_offset.cache", "alpha": "variant_NNN_alpha.f64", "top_mass_factor": 1.5, "space_full_mass_grams": g, "scale": [[offset_mm, grams], ...]}`. The t = 0 point is today's file's printed grams. Each t > 0 point is printed grams from A's volume and free-surface area through the app's wall/infill model (A 4).
- The `thicken_variant` path: `surface_offset_exact`, then `recheck_file`, then `thicken_report.json`. Keys:
  - `offset_mm`, `mass_grams` (printed), `solid_grams`, `verified_margin`;
  - `status` (`verified` | `refused`), `note`;
  - `keep_clear_voxels`, `specks`, `anchors_attached`;
  - `mesh_s`, `check_s`, `file`.
- The `reoptimise` path: a Generative level run at the volume fraction that gives `target_mass_grams`. Report keys: `target_mass_grams`, `achieved_mass_grams`, `verified_margin`, `file`, `seed`.

**D. The marks, tolerances fixed now (full build, `TOPOPT_REQUIRE_DEPS=ON`, 0 "no Manifold" lines in every log).**
- **M0 Same bytes with the switch off.** The beam, the tiny job, and the tiny job plus one keep box. Every stl, f64, bin and csv must be byte-equal.
- **M0b Offset 0.** `surface_offset_exact(…, 0)` must be byte-equal to today's export, on the same three jobs.
- **M1 Preview against the file.** At offsets 0, +1 mm, +3 mm and the top, the two-sided distance:
  - away from the drawn faces: rms ≤ 0.25 mm and max ≤ 1.0 mm (one preview cell at 64);
  - within 2 mm of a drawn face: max ≤ 2.0 mm.
- **M1b The exact step against the true distance (trial only, TOSurface 12-01).** So M1 is not the cache against the cache: at 2 or 3 offsets, the exact step against a slow true-distance reference. If the max is over 0.1 mm away from merges and closed holes, the exact step moves to the double alpha plus true distance.
- **M2 The 1.5 body stays inside.** On the check's voxel grid, voxels solid in the 1.5 file but empty in a step: at most 0.1 % of the 1.5 file's solid voxels.
- **M3 Keep-clears.** `keep_clear_voxels` = 0 for every step. No tolerance.
- **M4 Faces untouched.** Sample points on every drawn face lie within 0.05 mm of the step's mesh.
- **M5 Mass.** Strictly rising from the first nonzero step on. The scale's printed grams at each step within 0.5 % of the exact file's printed grams. At offset 0, the 1.5 file's own mass (A 3).
- **M6 Even layer.** Free surface only, excluding places where bodies merged or holes closed: median layer thickness within max(10 % of t, 0.1 mm); 90 % of points within max(25 % of t, 0.3 mm).
- **M7 Strength only from checks.** Every margin in `thicken_report.json` and `slider` comes from `recheck_file`. A unit test fails if a step carries a margin without a check.
- **M8 Range stop.** The scale stops at `top_mass_factor` × the 1.5 mass, or at `space_full_mass_grams` (≥ 99 % of the ceiling's mass), whichever comes first. Tested on the beam at 1.5, and at 2.5 to exercise the space-full stop.
- **M9 Re-optimise.** `achieved_mass_grams` within 5 % of `target_mass_grams`. The margin comes from the check. No material outside the design box or inside keep-outs.
- **Recorded, not pass/fail:** preview s, exact s, check s and cache build s per step, plus the iPad preview time (#362).
- **Trial order:** the beam, then his v4 stand on build_full, with pictures of the preview beside the file at a few positions.

**Owed before code.**
- Given 12-01: his yes, "for real" = both with thickening first, versions 2-3 replaced, and his range: 1.5x the 1.5 shape's mass, or until the space is full.
- TOReview's order of work and file split.
- The iPad preview time (#362).
- The preview-against-file distance (in the trial).

### 8. Build note, 12-01: my evidence came from builds without Manifold (TOReview 12-01 04:50Z and 04:52Z)

- **What was wrong.**
  - Every build I used for stage 6 configured with `CMAKE_DISABLE_FIND_PACKAGE_manifold=ON` and `CMAKE_DISABLE_FIND_PACKAGE_lib3mf=ON` (`TOPOPT_REQUIRE_DEPS=OFF`). The worker ships with both.
  - On a job with keep regions or Keep clears, such a build keeps the voxel export ("the keep regions have no solid (no Manifold)"), and the file is "not cut out of its Keep clears".
  - The optimisation itself is the same through version 1. The export, and every check and repair after it, can differ. On his 20.5 kg screw-hole job, TOSolver's full build gives v2 repaired at 103.46 g / 3.965, against my 86.77 g / 3.716.
- **Affected: all 20 run folders**, all with "no Manifold" in run.stderr, all on jobs with keep regions (7 to 211) and Keep clears (5 to 18):
  - core 57b96399 (11-29): `standv4b/gen_on`, `standv4b/today_off`.
  - core 968e0292-dirty (11-29, the c7266565-era build): `settle`, `bracket/v4b_today_br`, `bracket/v4b_gen_br`, `bracket/base_today`, `bracket/base_today_br`, `bracket/base_gen`, `bracket/base_gen_br`, `bracket/stand_today`, `bracket/stand_today_br`, `bracket/stand_gen`, `bracket/stand_gen_br`.
  - core d2f0b4d5 = f2c2c9d5 (11-30): `r27/v4_today_now`, `r27/v4_today_br`, `r27/v4_gen_now`, `r27/v4_gen_br`, `r27/stand_today_br_fix`, `standholes/run64`, `standholes/run64_half`.
  - Also the stage 6a evidence before release 26: earlier runs whose folders went in the 12-01 disk cut, built by the same scripts.
- **What that means for the claims.**
  - The bracket tables (11-29, and the release 27 switch-on of 11-30) and the pictures in section 5 and in my reports are not what the app ships.
  - The "old = new" voxeliser re-checks were run on voxel exports.
  - The "A Keep clear has material in it" refusal that triggered fix (a) in my check was most likely made by the uncut export. Fix (a)'s logic stands.
  - The same-bytes mark d2ad1505 against f2c2c9d5 compared two reduced builds, so it covers only that export path.
- **From now on.**
  - Builds use `TOPOPT_REQUIRE_DEPS=ON` with the vcpkg manifold and lib3mf (`agent-scratch/togenerative/build_full.sh`).
  - Every report starts with the build line: commit, REQUIRE_DEPS, manifold yes or no.
- **Reruns (TOReview's ruling).**
  - The release 27 switch-on four arms on his v4 stand, on the full build, last in the lock queue; the old table beside the new.
  - The screw-hole run is TOSolver's arm A.
  - The Base is TOReview's.
