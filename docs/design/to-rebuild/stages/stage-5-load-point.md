# A load at a point, shared by geometry: the engine half (release 28)

TOSolver, 2026-12-01.
- **Approvals:** his yes, relayed by TOReview 12-01 02:30Z: "We need to figure out how to implement it and get it moving ASAP". His two choices: the point is the centre of the picked faces plus a move he sets, and it is an option on an ordinary load ("acts at a point"), with today's loads unchanged.
- **Research:** option 1 of `stage-5-object-here-research.md` (branch claude/topopt-object-here-research).
- **Branch:** claude/topopt-load-point, from to-release-27 (2134008b). Core only; job.cpp, job.hpp, the bridge and the app are untouched.

## What it does

A load group may carry a point. The force then acts there, and the group's picked faces carry both the force and its moment, shared by geometry. It is an RBE3-like distributing load and adds no stiffness.
- **The force:** by node area, exactly as today (`face_traction_loads`'s own expression, in its own order).
- **The moment** M = (point − c) × F about the area-weighted centroid c of the loaded nodes: node i gets w_i (a × r_i), with r_i = node_i − c and J a = M.
  - J = Σ w_i (|r_i|² I − r_i r_iᵀ) is the area's polar second moment, solved by a 3×3 symmetric eigen-decomposition.
  - The node forces sum to F, and their moments about the point sum to zero.
- **A patch that cannot carry the moment is refused.** That means J has a direction with eigenvalue ≤ 1e-9 × the largest, and the moment turns about it beyond 1e-9 × |M|. The JobError reads: "load group N: the faces of this load lie along one line, and its point turns the load about that line. Add a face beside that line, or move the point onto it." A line turned ACROSS itself is carried.
- **The point is either absolute** (mm, model frame) or **his move from the centre** (`point_from_centre`, the job form). A zero move is today's loads, bit for bit.
- **Scenarios** use the same path (`group_loads` serves both).
- **The receipt** (loadcase.json, `groups[i].point`) is written only for a group with a point. Per picked face or region it gives the net force, its part along the outward normal (+ = a pull), the outward parts of the nodes that pull, and `pull` when the net pulls by more than 0.1 % of the load. Field names are in the spec below.
- **Sensitivity:** none new. The weights are geometric and load faces are frozen solid, as before.
- **Voxel face mode** (`TOPOPT_FACE_LOADS=voxel`, a developer switch) cannot share by drawn area, so a point load is refused there with a reason.

## What changed

- `core/include/topopt/face_loads.hpp`: `PointLoadShare`, `PointLoadUncarried`, `kPointLoadRankTol` and `kPointLoadMomentTol`, `face_point_loads` (with `point_is_move`), `PointLoadPart` and `point_load_part`; plus `<stdexcept>`.
- `core/src/fea/face_loads.cpp` (after `face_traction_loads`, from line 259): the node position, the cross product, the 3×3 Jacobi eigen, `face_point_loads` and `point_load_part`.
- `core/include/topopt/loadcase.hpp`:
  - `LoadGroup` gains `has_point`, `point`, `point_from_centre` (default off).
  - `LoadGroupReport` gains `PointFace`, `has_point`, `point`, `centroid`, `moment`, `point_faces` (default empty).
- `core/src/cli/loadcase.cpp`:
  - `group_loads` takes the group and an optional report (line 495). With no point the path is the one before.
  - The main loop fills the report (lines 630-664); the scenario loop passes the group.
- `core/src/cli/run_job.cpp`: the receipt's `point` block (line 10356), written only for a group with a point.
- `core/tests/unit/test_to_load_point.cpp` (25 checks) and its line in `core/tests/to_rebuild_tests.cmake`. It also has a hand-run mode, `--stand <model.step>`, for his stand: his model is read in place and never committed, and ctest never passes it.

## Marks (TOReview's, fixed 12-01 02:30Z), results

**(1) The sums.** Node forces sum to F, and their moments about the point to zero, within 1e-9 relative. **PASS.**
- flat patch (uneven areas, far point): 7.2e-15 / 6.6e-15;
- bore set (six rings in the stand's pattern, 12,960 nodes): 1.8e-14 / 1.2e-14;
- load case, one face and two faces: below 1e-9;
- the stand's 13 faces (face 50, bores 14-19, countersinks 137-142, his model at 64): 3.5e-15 / 5.8e-16.

**(2) The point at the weighted centroid = today's loads, bit for bit.** **PASS.**
- the pure function, on the patch and the bore set;
- the whole load case, as a point and as a zero move.

**(3) A collinear patch is refused.** **PASS.** A line of nodes turned about itself is refused, and so is a single node with the point off it. The same line turned across itself is carried and balances.

**(4) The stand's hand numbers.** The six bores alone, F = 402.07 N in +y, the point 35 mm past their centroid in +z. **PASS.**
- **Stated before looking** (in the test, 12-01): the hand numbers 268 / 67 / −134 N assume point-like bolts. Sharing by area also spreads each bore's own area, which lowers the moment part by about 4 %. So the stated numbers were 260 / 67 / −126 N, within 3 %.
- **Got:** 260.11 and 260.58 / 67.00 and 67.17 / −126.42 and −126.37 N. Worst miss 0.33 %.

**(5) No change for jobs without a point.** **PASS.**
- All 23 load and face-load tests pass, each with its own count: to_true_loads, loadcase_small_face, loadcase_resolution, loadcase_analyze, job_loadcase_copy, to_load_void_nodes, face_region, face_protection, face_protection_parity, mask_face, keep_clear_region, keep_clear_exact, anchor_integrity, load_retention_connectivity, designbox_anchor_pad, bearing, scenarios, scenario_fields, scenario_anchor_regions, scenario_weights, to_stage4_load_path, to_failure_notice, and the new to_load_point.
- **Same bytes against 2134008b on two small jobs:**
  - the demo L-bracket at 48 (self-weight);
  - a 24-voxel cube with two face loads (one on one face, one shared over two).
- **What matched:** design.bin, fields.bin, loadcase.json, report.json, every STL and alpha.f64, byte for byte. iterations.csv and alpha.meta match once their clock fields are removed.
- **The demo's 3MF files differ only in their object UUIDs,** which lib3mf draws at random on every write: the OLD build run twice differs the same way. The bodies are identical.

## What the stand says, by the rule (not a run)

All 13 faces, F = 402.07 N in +y, the point 20 mm below the centre in y and 35 mm along z (about the top of the stand).

| Faces | Force in y | Force in z | Pull |
|---|---|---|---|
| face 50 (the wall it rests on) | 301 N | −136 N | 77 N of its nodes pull: the lower part of the wall would lift |
| top bores 14, 15 | 20 N each | 11 N each | — |
| middle bores 16, 19 | 9 N each | 11 N each | — |
| bottom bores 17, 18 | −3 N each | 11 N each | — |
| top countersinks 140, 142 | 19 N each | 12 N each | — |
| middle countersinks 138, 139 | 8 N each | 12 N each | — |
| bottom countersinks 137, 141 | −2 N each | 12 N each | net pull of 1.7 N each (flagged) |

Two limits of a geometric rule, as the research notes say:
- **Sideways forces.** The moment also gives forces ALONG the faces: the 136 N along the wall and about 11 N per bore. A resting wall carries those only by friction.
- **Lift-off is reported, not modelled.** A pulled face is pointed out, but the rule still applies the pull. Only option 2 (the rigid body on one-sided springs) would let the extrusion lift there.
## Spec for #362: the job key (job.cpp / job.hpp are #362's; TOSolver writes nothing there)

**The key.** `loads.groups[i].point_offset_mm`, optional. It is also allowed in `loads.scenarios[k].groups[i]`.
- **Value:** an array of exactly 3 finite numbers, in mm, in the model frame (the frame of the face ids and of `clearances[].geometry.axis_point`).
- **Meaning:** his move from the area centre of the group's faces (and regions), as the engine places them on the grid. The load acts at that centre plus the move.
  - Absent: today's load, byte for byte.
  - `[0, 0, 0]`: the same loads, bit for bit (no moment).

Why a move and not an absolute point: the app's centre comes from the drawn triangles, while the engine's comes from the nodes the drawn area is placed on. They differ by up to about half a voxel. A move keeps his "no move = today" exact and needs no frame bookkeeping in the app.

**Validation in job.cpp** (a JobError, naming the group):
- not an array of 3 → `loads.groups[i].point_offset_mm: give three numbers in mm`;
- a NaN or infinity → the same message.

No range check: a far point is allowed, and it is a lever.

**The struct (job.hpp, #362).** `JobLoadGroup` gains `bool has_point_offset = false; Vec3 point_offset{0, 0, 0};`.

**The one core line that reads it (run_job.cpp `to_group`, TOSolver, after #362's field lands):**

    lg.has_point = g.has_point_offset; lg.point = g.point_offset; lg.point_from_centre = true;

**What comes back (loadcase.json, `groups[i]`; only when the group has the key, otherwise unchanged).**

    "point": {"point_mm": [x, y, z],        // where it acted: centre + move
              "centroid_mm": [x, y, z],     // the area centre the engine used
              "moment_nmm": [x, y, z],      // (point - centre) x force
              "faces": [{"face_id": 50, "force_n": [fx, fy, fz], "normal_n": n,
                         "pull_n": p, "pull": false}, ...]}

- **faces:** one entry per picked face; a picked region reads `"region_id"` in place of `"face_id"`.
- **force_n:** the net force the face gets.
- **normal_n:** its part along the face's outward normal; + means it pulls the face out of the part.
- **pull_n:** the summed outward parts of the nodes that pull (> 0 when part of the face pulls, even if the net is a push).
- **pull:** true when normal_n > 0.1 % of |force|. These are the faces the app points out. (A bore loaded along its axis reads about 0.01 N either way, from rounding; the stand's bottom countersinks read 1.7 N of 402 N.)
- **Scope:** reported for the load case's own groups (with scenarios: scenario 1's mirror), not for other scenarios' groups.

**The refusal.** A JobError: "load group N: the faces of this load lie along one line, and its point turns the load about that line. Add a face beside that line, or move the point onto it."

It has no failure-notice code yet. For his approval, as catalogue words:
- code `point_load_on_a_line`;
- title "Add a face beside it";
- cause "These faces lie along one line, and this load turns about it.";
- fix "Add a face beside the line, or move the point onto the line.";
- Show me: the group's faces.

## Bracing: the "Allow growth here" box tied to a load (desk only; TOReview 12-01, his words relayed 02:39Z)

**His design.** The object IS the keep-out box: its shape and place are already in the job (`keep_outs`). The load names the faces that are attached, and he says which side of the box each one is on. "BAM it's done."

**What the engine can take from that.** A box, a list of attached faces, and a side per face are enough for the rigid body of option 2 (notes, section 2d):
- **The box** becomes one rigid body with 6 DOFs. The load's force acts on it at the load's point (the release 28 key).
- **A flat face against a side presses only.**
  - One spring per node of the face, along the side's normal.
  - Stiffness: the bearing constant (steel 200 GPa through 1 mm per mm² of area, the same as the bolt bearings today).
  - Released where the face would pull away. That is the lift-off the hand split cannot show.
- **A bore through a side, with the bolt in it,** holds two ways:
  - along the bolt, it pulls the part towards the box (the head and countersink side);
  - across the bolt, the shank presses on the near side of the bore. These are the existing one-sided bearing springs, now on the box instead of on fixed ground.
- **Which faces press and which are bolted** can be read from the faces themselves: a cylinder or countersink is a bore, a plane is a resting face. So "the side" is the only new thing he gives.

**What else it would need from him.**
- **Nothing for a first version.** A later choice: bolts tightened (pretension) or snug. Today's one-shot linear solve cannot honestly carry pretension.
- **The box's material.** Aluminium extrusion by default. It only matters for the voxel stand-in below; the rigid body has no material.

**What it cannot honestly give.**
- **The box does not bend:** a rigid body. A 2040 extrusion is stiff beside PA12, but a long one does bend.
- **No bolt play or friction:** sliding is near-frictionless, as the bearing anchors are today.
- **Peaks at the edges of each attached face** in the strength check. These are singular, as at anchors today, and need the same frozen ring and separate report.
- **Run time grows.** Each solve becomes a contact solve: a few passes of the bordered CG instead of one. Not measured.

**The smallest prototype that shows how much plastic bracing saves on his stand.** Two runs of his stand v4, same everything, after release 27 and under the lock:
- **(A)** today's job: his two hand-split loads;
- **(B)** the **aluminium-voxel stand-in:** the keep-out box filled with fixed solid voxels at the aluminium modulus, bonded to the part where they touch, the load on the box.

Compare the final weights.
- **Why (B) is an upper bound:** bonded everywhere means no lift-off, tension carried across resting faces, no bolt play. A solid box is also stiffer than a hollow 2040 profile. So the real saving lies between (A) and (B). If (B) saves little, the rigid body is not worth building.
- **What (B) needs in the engine:** keep-out voxels flipped from frozen void to frozen solid, plus a stiffness multiplier on them. The lattice override can only make a voxel softer than solid, so this is a small new switch. The box is already inside the grid.
- **Cost:** about a day of engine work and tests, then two stand runs at his resolution, about as long as his normal stand run each.
- **The rigid body itself (option 2), if (B) shows it is worth it:**
  - the 6 body DOFs in the matrix-free operator;
  - CG on the bordered vector, with the 6×6 block exact;
  - the existing contact passes;
  - the strength check on the same operator.
  - About one to two weeks with tests. Run time: a few solves per design step instead of one, so measure before promising.

## The bracing trial: the switch (built 12-01; his yes "Go for the quick trial of the bracing!", TOReview's ruling 03:31Z)

Only the quick trial is approved. The rigid body is NOT.

**The switch.** `TOPOPT_BOND_KEEPOUT=<i>` or `<i>:<MPa>`. Off by default; unset means every solve is as before.
- **What it does:** keep_outs[i] is filled, for the mechanics only, with a solid bonded to the part. Every Empty voxel of a solve's grid whose centre lies in the box becomes an element at the insert's modulus, joined to the part through shared nodes.
- **Which box in the trial:** keep_outs[0], the 2040 box. keep_outs[1] (x -6.74 to 7.89, y 12.39 to 17.51, z 60 to 77) stays a keep-out.
- **The modulus:** 68,900 MPa, aluminium 6063-T5, the usual alloy of 2040 extrusions. This is the Aluminum Association typical value, from the Aerospace Metals datasheet "Aluminum 6063 T5" and Wikipedia's "6063 aluminium alloy". The insert takes the part's Poisson ratio (PA12 0.39; aluminium is 0.33), since a solve has one.
- **Where it acts:** at the three solver entries every solve of a run passes through:
  - `solve_mgcg_matfree` (multigrid.cpp line 3001): the optimisation, the strength reading and the print-file check;
  - `solve_cg_matfree_impl` (matfree.cpp line 1289): the Generative stress reading;
  - the graded `fea_solve_cg` (assembly.cpp line 570): the stress adjoint.
  - Each works on a copy of the grid and moduli with the insert voxels made solid. The node numbering is unchanged, and the copy has no Empty voxel left in the box, so it is never applied twice. Lattice solves are not covered (the trial has none).
- **The rest of the code** (`core/include/topopt/stiff_insert.hpp`, set in `to_run.inc` line 77 from the job's own box, in the model frame, which the solve also uses):
  - the loose-piece census leaves the insert out of its solid threshold (multigrid.cpp line 2744);
  - the compliance counts the insert's energy, so it stays f·u, with no sensitivity there (to_solve.cpp line 360).

**How the run treats the box, apart from the solve.**
- **No grams.** Grams come from the design density and the exported mesh. The insert is not part of the design.
- **No strength verdict of its own.** The verdict judges only the caller's grid voxels with density > 0.5, and the insert voxels are Empty there, so the part is never judged by aluminium.
- **The bonded edge is reported, not hidden.** The part voxels that touch the insert stay in the verdict, and each strength reading prints `[insert] bonded edge: N part voxels touch the insert, their peak X MPa; the rest of the part Y MPa (both judged)` (analyze.cpp line 530).
- **Seen as void:** self-weight, the export, the Generative surface and the load-path check all see the box as empty. So a design joined only through the box fails the load-path check, which is the conservative side.
- **Bore air:** the box's y range starts 1.3 mm inside the plate (y -9.8 against the plate face at -8.5). The bores' air in that slice is filled, much like the bolt shanks that are really there.

**Marks** (TOReview's, fixed 03:31Z; the beam predictions were stated in `core/tests/unit/test_to_bond_insert.cpp` before its first run).

**Same bytes with the switch off.** **PASS.** Against 2134008b, on the demo L-bracket and the two-face cube:
- design.bin, fields.bin, loadcase.json, report.json, the STLs and alpha.f64 match byte for byte;
- iterations.csv, alpha.meta and build_orientation.json match once their clock fields are removed;
- the demo's 3MF bodies match, and the files differ only in lib3mf's random UUIDs;
- no `[insert]` line is printed.

**The beam.** PA12, 64 × 4 × 8 mm, held at one end, 10 N at the tip. Aluminium is 4 mm beside it.
- **(a) Block along the whole side, held with the beam, load on the plastic strip's end: MISSED.** Ratio 0.02401 against a stated 0.022695 within 3 %: off by +5.78 %.
  - **Cause:** the hand formula assumes the load acts on the whole joined section; (a) put it on the strip only, so it enters the aluminium through shear near the tip. That local give weighs heavily against a deflection 42 times smaller than the bare beam's.
  - **(a'), written AFTER seeing (a):** the same, loaded over the whole end. Ratio 0.02300, off by +1.33 %, inside the same 3 %. The committed test checks (a') and reports (a).
- **(b) Block over the middle half, held by nothing:** ratio 0.6599. **PASS:** inside the stated bracket [0.6030, 0.8129] and near its low end, as stated.
  - The low end is full composite action over the block (EI × 44.06 there).
  - The high end is no action within one beam height of each block end.
  - The block takes its share through shear near its ends.
- **Convergence:** CG iterations to 1e-10 were bare 19, (a) 20, (b) 22, all on multigrid and all converged. The 43× insert barely moves it.
- **Also checked:**
  - the compliance with the insert on equals f·u (20.8495066 both);
  - the insert voxels carry no sensitivity;
  - an insert that is on but has no Empty voxel in the grid leaves the solve bit for bit;
  - with the switch off the mask is empty;
  - test_to_load_point, test_matfree, test_to_failure_notice, test_bearing, test_scenario_weights and test_mg_safe_retry pass;
  - a smoke run with the switch on (a keep-out beside the cube, bonded) completes in 109 s, and the insert and bonded-edge lines print.

**The two stand runs (planned; under the lock when TOReview says).**
- **The job:** `agent-scratch/togenerative/standholes/run64_half/job.json`, read in place, as TOGenerative ran it: `TOPOPT_GENERATIVE=on`, `--threads 1`, every other `TOPOPT_*` unset, detail 64.
- **Arm A:** the job as it is.
- **Arm B:** the same with `TOPOPT_BOND_KEEPOUT=0`. Both arms carry his hand-split loads, so B differs from A only by the bonded box.
- **The build:** this branch plus the voxeliser fix e38d3b73, merged locally for the runs and not pushed. Both arms use the same binary.
- **The check before B:** A must reproduce TOGenerative's v1 80.0 g at 3.32, v2 86.8 g at 3.72 and v3 95.8 g at 3.88; if it does not, stop and report.
- **To be reported:** grams, margins, where the plastic went, and pictures of A and B from the same camera (front, and through the holes).
