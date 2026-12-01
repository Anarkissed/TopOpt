# "Object here": a load given at one point, carried by the faces an object touches (desk research)

TOSolver, 2026-12-01. **Desk research only**: no code, no builds, no runs on his parts. This was assigned by TOReview on 12-01 01:34Z, from the maintainer's words of 11-30: "in the meanwhile can you pass to a helper to do research? I imagine this would be TOSolver's world".
- **Nothing here is approved.** TOReview writes the plain overview for his yes, and nothing is built before that.
- **Source tags.** Each source is marked [read in full], [part read], [abstract only], [citation only] or [from memory, not verified]. "(helper)" means a research helper of mine read it, through a fetch tool, and I did not read it myself.
- **No paywall was got around.** A paywalled paper is cited by title and DOI only. No PDF was fetched, copied or committed. None of his papers folders holds a paper on connectors, so none was read for this.

## The question

His stand v4 carries a 2040 aluminium extrusion. Today the engine knows the extrusion only as two loads he split by hand (scratch job `togenerative/standholes/run64_half/job.json`, read in place):
- 201.04 N in +y on face 50, the wall the extrusion rests on;
- 201.04 N in +y on the six M6 bores 14-19 and their countersinks 137-142.

Anchors: bores 5, 6 and 7.

He would rather:
- name the faces the object touches and the bores it is bolted through;
- give ONE load at a point (e.g. the top of the extrusion);
- have the solver share it out by stiffness, moment included.

**Variant:** the object also braces the faces it touches, so the optimiser does not thicken walls the insert already supports.

## What the engine has today (read in the code, TOReview's tip 2134008b)

- **A load group** is a total force shared over all the group's faces in proportion to node area: a uniform traction (`face_loads.cpp:241`, `face_traction_loads`; `loadcase.cpp:495`, `group_loads`).
  - **No moment.** The resultant acts at the faces' area centroid.
  - **No stiffness.** The share is fixed before the solve.
  - **Load faces are frozen solid.** They are retained, so a load never sits on design material.
- **One group or two.** One group holding face 50 and the twelve bore faces splits the 402 N by area, not 50/50. It does not "connect" the faces: they are joined only through the printed part, which they already were.
- **Anchors.** Clamped (Dirichlet), area springs (`FaceSpring`), or bolt bearings (`loads.anchor_model "bearing"`, `loadcase.cpp:628`).
  - Bearings are Winkler springs of steel through 1 mm, one per node of the bore surface, along the CAD normal.
  - They are **compression only**: a node pulling away is released (iterated); the tangential stiffness is 1e-4 of the normal.
  - They already run on the matrix-free path (`matfree.cpp:843`; test_bearing, 25 checks).
  - The app never sends `anchor_model` (`LoadScenarios.swift:84-85`), and bearings with scenarios are refused (`loadcase.cpp:1413`).
- **Keep clear** is frozen void.
- **There is no remote load, rigid link or multipoint constraint** (`git grep` of core/include and core/src: none).

## 1. How others model it

All six products build it from one piece: a **pilot or remote point**, tied to the faces the object touches by one of three couplings.

| Product | Distributing: load shared by fixed weights, faces deform freely | Rigid: faces keep their shape, stiffness added | Notes |
|---|---|---|---|
| Ansys Mechanical | Remote Force / Remote Point, Behavior **Deformable** (= RBE3) [A1][A2] | Behavior **Rigid** (= CERIG) [A1] | Also Coupled (CP) and Beam, with massless links that "help prevent over-constraint" [A1]. Topology optimisation: Ansys strongly recommends excluding at least "All Loads" regions from the design [A7]; only bonded and no-separation contact [A8]. Bolt Pretension [A6]. |
| Abaqus | \*COUPLING, \*DISTRIBUTING: weights uniform (area-based by default), linear, quadratic or cubic; recommended for bolt and weld patterns [B1][B2] | \*COUPLING, \*KINEMATIC (= MPC BEAM with all 6 DOF) [B1]; \*MPC BEAM/PIN/TIE [B4]; \*RIGID BODY [B3] | Collinear coupling nodes cannot pass a moment about their line [B1]. Frozen areas in Tosca [B5]. |
| Nastran / OptiStruct / Inspire | RBE3: the reference point moves as the weighted average [C2] | RBE2: infinitely stiff [C1] | Altair joins voxel design spaces to the structure with RBE3s [C3]. Inspire Connectors (Rigid/Flexible, at least 3 non-collinear points) "apply a load or support at a distance" [C5]. Inspire advises against loads directly on design spaces [C4], has finite fastener stiffness [C6], and fastener force limits inside the optimisation [C7]. |
| SolidWorks Simulation | Remote Load/Mass, Distributed connection (weights constant to cubic; the old "Direct transfer" = constant) [D2][D3] | Rigid connection: high stresses near the rigid faces [D4] | Allowed in topology studies [D1]. Bolt and pin connectors Rigid or Distributed since 2020; rigid bolts give hot spots [D5][D6]. |
| Fusion | Generative Design: remote force and moment, applied to preserve geometry only; coupling not stated [E1][E2] | Simulation: Rigid body connector (Rigid or Interpolation); collinear points act as a hinge [E6] | Every GD load and constraint must sit on preserve geometry [E2]. Bearing load and pin constraint [E2][E3]. Obstacle = void [E4]. |
| nTop | Rigid Connector, Flexible (= RBE3) [G2] | Rigid Connector, Rigid (= RBE2) [G2] | Point force and moment go through rigid elements; bearing force is sinusoidal [G1]. TO supports Tie and Rigid Connector [G3]. |
| (Creo, for comparison) | Deformable: "does not add stiffness" [F1] | Rigid: adds stiffness [F1] | Default Deformable, on preserved surfaces [F1]. |

What these products have in common:
- **(i) "Share by stiffness" needs a rigid tie or a modelled elastic object.** Every distributing option shares by fixed geometric weights: weight, and weight × distance for the moment. It never looks at how stiff each region is [B1][C2][R2a].
- **(ii) The "braces the faces" variant is the rigid option.** The vendors warn about it: over-stiffening and hot spots [A1][D4][D5][F1]. Middle grounds are Ansys Beam behaviour [A1], Inspire's finite connection stiffness [C6], or the object as a real elastic body.
- **(iii) Every product that optimises keeps loaded regions out of the design space** [A7][B5][C4][E2]. We already do (load faces are frozen solid).
- **(iv) None of the remote-load features models one-sided contact** ("resting on a face"). Ansys topology optimisation allows only bonded and no-separation contact [A8].
- **(v) Collinear or line-like attachments act as a hinge** and cannot carry the moment about their own line [B1][C5][E6].
- **RBE3's "adds no stiffness"** holds when nothing else attaches to the reference point. It is disputed when an RBE3 joins two parts [C9][R2c].

## 2. What each needs in THIS solver

The solver is matrix-free hex8 on a regular grid. It uses MG-preconditioned CG with the Chebyshev degree-2 smoother (default since d5332918) and a geometric halving hierarchy. A slow chain gets the per-solve switch to the algebraic hierarchy, with the 2× bottom cap only for a stalled chain (3145ac81). The direct coarse solve is capped at 6,000 DOFs, or 12,000 for a stalled chain.

### (a) Distributing connector (RBE3-like): a right-hand-side change only

The point force F and moment M = r × F are shared over the picked faces' nodes, with weights w_i (node area, as today):
- force: F·w_i / Σw;
- moment: forces ∝ w_i × (distance to the weighted centroid), from the weighted second-moment tensor of the node cloud [R2a].

What it costs:
- **Nothing for the operator, the smoother, the hierarchy or the coarse solve.** It is today's `face_traction_loads` plus a moment term.
- **No sensitivity term.** The weights are geometric and the faces are frozen.
- **Check the rank of the second-moment tensor:** a collinear patch cannot carry the moment about its own line, so refuse it with a reason.
- **A known approximation:** a bore loaded all round also pulls on the side a real bolt would lift off. That is what today's bore loads already do.

### (b) Rigid tie (RBE2-like multipoint constraint)

- **Penalty is out.** A huge spring raises λmax, so the Chebyshev interval, set from the λmax estimate, ends up covering mostly the penalty. Pointwise smoothers cannot smooth the tie's rigid modes [R1a][R1e][R1f]. Penalty AMG-PCG failed to converge in [R1e].
- **Lagrange multipliers make a saddle-point system.** That needs its own aggregation and transfers on every level [R1c][R1d].
- **Elimination (master-slave) keeps the operator SPD.** It is done matrix-free for hanging-node constraints [R1k]. But the constraint must be carried through every level's transfer, and the 6 master DOFs added to the coarse direct solve (they fit well inside the cap) [R1c][R1k].
- **Cost: the largest change of the four.** It touches the operator, the transfers and the coarse solve. The stress adjoint must use the same constrained operator. There is no extra density-sensitivity term while the tie geometry is fixed [R3i][R3f].

### (c) Stiff insert: the object as extra non-design voxels at its real modulus

- **Aluminium is about 70 GPa,** against PA12 about 1.7 GPa (~40×) or PLA about 3.5 GPa (~20×).
- **That contrast is mild** next to the 1e-6 to 1e-9 void floor the solver already carries. For scalar problems only a few eigenvalues degrade with the jump, so MG-CG's asymptotic rate barely moves [R1j]. **Not shown for elasticity, and not measured here.**
- **Its risks:**
  - Halving merges thin walls across a stiffness jump [R1l]. A thin insert or thin part wall next to it could make the geometric chain slow, which is exactly when the algebraic switch (and its 2× bottom cap) comes in.
  - Peetz and Elbanna saw Chebyshev stall intermittently in topology optimisation [R1l]. Our progress window and fallback cover that today; it would need watching.
  - **Never fake "rigid" with E × 10⁶:** that brings back the penalty problem.
- **The grid must enclose the object,** or the part of it near the stand plus a distributing load (a) on its far end. So the DOF count, the memory and the time grow with it.
- **Bonded voxels pass tension across faces a real joint would open.** That is stiffer than a bolted joint with clearance and contact [R3j][R3k].
- **No sensitivity term:** the insert voxels are fixed.

### (d) Rigid body on contact springs: reuse the bolt bearings (my proposal; no source found that does exactly this)

- **The extrusion becomes ONE rigid body with 6 DOFs.** Its touched faces are joined to it by the bearing springs that exist today:
  - steel through 1 mm per mm² of true area;
  - compression only on the face it rests on (face 50), released where it lifts off;
  - on the bores, the head and countersink side.
- **The load goes on the body at its point.** This is (c) with the object made rigid and joined only where it really touches, one-sided.
- **The spring stiffness is physical, not a penalty.** The grid block, K plus the spring diagonal, is what MG already handles for bearing anchors.
- **The coupling to the 6 body DOFs is low rank.** Solve options:
  - **Bordered CG:** the 6 DOFs join the CG vector. The preconditioner is block-diagonal: MG on the grid, and the body's own 6×6 spring stiffness inverted exactly. A rank-6 coupling adds a few CG iterations in exact arithmetic. Not measured.
  - **Or the 6×6 Schur complement:** 6 extra grid solves per state, too slow for the loop.
- **Contact passes:** the one-sided springs need the engaged/released iteration the bearings already run, one solve per pass.
- **Sensitivities:** none from the springs, since their stiffness is fixed. The stress adjoint uses the same operator.
- **Bracing:** it captures the variant, but only where the object really presses.

## 3. In topology optimisation: published work and traps

**Joints and inserts in the optimisation loop.**
- **Components or rigid objects with the supporting topology:** Chickermane & Gea 1997 [R3a]; Jiang & Chirehdast 1997 [R3b]; Qian & Ananthasuresh 2004 [R3c]; Zhu, Zhang & Beckers 2009 [R3d].
- **Fasteners:**
  - Zhu et al. 2014 models them as short beams with joint-load constraints, and the joint loads depend on the layout, confirmed by test [R3e].
  - Zhu et al. 2015 treats bolts and rivets as MPCs; the position sensitivities come from the constraint equations [R3f].
  - Woischwill & Kim 2018 [R3g] and Thomas, Li & Steven 2020 [R3h] cover multi-material/joint and periodic-component layouts.
- **Ambrozkiewicz & Kriegesmann 2021** tie springs in with Lagrange multipliers. The density sensitivities come only from the material stiffness; the coupling adds only position terms [R3i].
- **Rakotondrainibe, Allaire & Orval 2020/2022:** idealised pretensioned bolts in the loop [R3l].

**Traps.**
- **The optimiser exploits ties that never fail.** Fixed-node (RBE2) joints treated as infinitely strong concentrate load paths [R3m]. Our strength check would never see the joint itself.
- **Singular stresses at the edges of tied or bonded patches.** These are peaks the optimiser cannot remove. We found no primary paper; common practice spreads loads and supports [R3n].
  - For our margin check: keep a frozen ring round each attachment, as the load faces are today.
  - Leave that ring out of the stress measure, or report it apart.
  - Check the joint loads separately.
- **Over-stiff against a real bolted joint with play and contact:** solid or coupled bolt models versus contact [R3j]; sliding contact in topology optimisation [R3k]. This applies to (b) and (c), and less to (d), which is one-sided.

## 4. His stand: what a rigid tie changes, by statics alone

The job's force is +y in the model frame: 402.07 N, i.e. 41 kg.
- **Bolt pattern** (face list, `togenerative/standholes/faces.txt`, read in place): x ∈ {−10, 10.5}, z ∈ {17.5, 35, 52.5}.
  - Centroid (x, z) = (0.25, 35).
  - Σ(z − 35)² = 4 × 17.5² = 1,225 mm²; Σ(x − 0.25)² = 6 × 10.25² = 630.4 mm².
- **Face 50's centre** is (0, 10.8, 34.5): almost exactly over the bolt centroid in z.

**What the hand split assumes.** With 201 N on face 50 and 201 N on the bores, the load acts over the middle of the pattern. The rest of the force there is ~33.5 N per bolt, if the six bores are alike. **There is no moment.**

**A y-force makes a moment only through the load point's x and z offsets** (e_x, e_z) from the centroid. An offset along y gives none.

With equal bolt stiffness, if the bolts alone carried it (the classic bolt-group rule, and also what (a) gives with equal weights on the six bores):

  F_i = F/6 + F·e_z·(z_i − 35)/1,225 + F·e_x·(x_i − 0.25)/630.4

| Load point | Top row (z 52.5) | Middle (z 35) | Bottom (z 17.5) |
|---|---|---|---|
| over the centroid (e = 0) | 67 N | 67 N | 67 N |
| at the stand's top plane, z = 70 (e_z = 35 mm) | **268 N** | 67 N | −134 N |
| 100 mm past the centroid (e_z = 100 mm) | **641 N** | 67 N | −507 N |

Per bolt; the hand split gives ~33.5.
- **A negative value is a push a bolt cannot give.** The extrusion presses the plate there instead: contact, which only (d) or a real contact model represents.
- **With face 50 sharing,** all these numbers drop. By how much depends on the stiffness of the two paths, which only a solve with (b), (c) or (d) can settle. (a) settles it by geometry (area and distance), not by stiffness.

**The point of this section:** if his "top of the extrusion" is well past the bolt centroid, the top bolts carry 8 to 19 times what the hand split gives them, and the bottom of the joint goes into contact. If the weight sits over the pattern, one combined group is a fair, simpler answer.

## 5. Ranked shortlist, least intrusive first

| # | Option | What changes in the solver | What the app must let him pick (#362's side, named, not designed) | Can be promised | Cannot be promised |
|---|---|---|---|---|---|
| 0 | **One combined Load group** (face 50 + bores + countersinks) | Nothing | Nothing new | The right total force; shared by area | No moment; no stiffness split; no bracing |
| 1 | **(a) Distributing connector with a load point** | Right-hand side only: force + moment shared by weight and distance; refuse a line-like patch | The faces and bores the object touches; one point; the force | Force AND moment exactly right; no solver, multigrid or speed change; no new sensitivity | Not a stiffness split between wall and bolts (the split is geometric); no bracing; bores still loaded all round |
| 2 | **(d) Rigid body on contact springs** (reuses the bolt bearings) | 6 body DOFs per object; bordered CG with the 6×6 block exact; existing one-sided springs and contact passes | As 1, plus which faces it rests on and which bores it is bolted through | Stiffness split, moment, lift-off where it rests, bracing only where it presses | The object's own bending (it is rigid); bolt play and pretension; the CG cost is a projection, not measured; scenarios + bearings are refused today |
| 3 | **(c) Stiff insert as aluminium voxels** | A second fixed modulus for a non-design voxel set; the grid must enclose the object | As 1, plus the object's shape (a second body or a box) | Stiffness split, moment, bracing, the object's own bending | Bonded interfaces carry tension a real joint would not (over-stiff); peaks at insert edges in the strength check; grid, memory and time grow; slow chains possible (watch the algebraic switch) |
| 4 | **(b) Rigid tie by elimination (RBE2)** | Constraint through the operator, every transfer and the coarse solve; the stress adjoint on the constrained operator | As 1 | An exact rigid tie | Over-stiff against a real joint; singular stress at tie edges; the optimiser leans on a tie that never fails; the largest solver change |

**My reading:**
- Option 0 or 1 covers his stand if the weight sits near the pattern.
- Option 1 is the first that carries "one load at a point, moment included", at no solver risk.
- Option 2 is the honest form of "share it by stiffness, and brace": one-sided, reusing tested parts. But the bordered CG is new and unmeasured.
- 3 and 4 add stiffness that a bolted, resting extrusion does not really have.

## Sources

Products (helper; vendor pages unless marked):
- [A1] Ansys Mechanical 2024 R2, 12.2 Geometry Behaviors. https://ansyshelp.ansys.com/public/Views/Secured/corp/v242/en/wb_sim/ds_Geometry_Behavior.html [read in full, helper]
- [A2] Ansys 2024 R2, 17.6.2.7 Remote Force. …/v242/en/wb_sim/ds_Remote_Force_Load.html [read in full, helper]
- [A3] Ansys 2025 R1, 12.1 Remote Point Application. …/v251/en/wb_sim/ds_remote_point_overview.html [read in full, helper]
- [A4] Ansys 2026 R1, 17.6.6 Remote Boundary Conditions. …/v261/en/wb_sim/ds_remote_loads.html [read in full, helper]
- [A6] Ansys 2026 R1, 17.6.2.9 Bolt Pretension. …/v261/en/wb_sim/ds_Pretension.html [read in full, helper]
- [A7] Ansys 2024 R2, Structural Optimization 2.4 Define Optimization Method and Regions. …/v242/en/mech_struct_opt/ds_topo_opt_region.html [read in full, helper]
- [A8] Ansys 2024 R2, 3.2.1 Topology Optimization – Density Based (limitations). …/v242/en/mech_struct_opt/ds_topo_opt_limitations.html [read in full, helper]
- [B1] Abaqus 2016 Analysis User's Guide 35.3.2 Coupling constraints. https://ceae-server.colorado.edu/v2016/books/usb/pt08ch35s03aus135.html [read in full, helper]
- [B2] Abaqus 2016 Keywords, \*DISTRIBUTING. https://ceae-server.colorado.edu/v2016/books/key/ch04abk28.html [read in full, helper]
- [B3] Abaqus 2016, 35.1.1 Kinematic constraints: overview. …/usb/pt08ch35s01abo32.html [read in full, helper]
- [B4] Abaqus 2016, 35.2.2 General multi-point constraints. …/usb/pt08ch35s02aus132.html [abstract only, helper]
- [B5] Abaqus 2017, Creating a frozen area restriction. https://abaqus-docs.mit.edu/2017/English/SIMACAECAERefMap/simacae-t-opztopofrozenrestrict.htm [abstract only, helper]
- [C1] OptiStruct, RBE2 Bulk Data. https://help.altair.com/hwsolvers/os/topics/solvers/os/rbe2_bulk_r.htm [abstract only, helper]
- [C2] OptiStruct, RBE3 Bulk Data. https://help.altair.com/hwsolvers/os/topics/solvers/os/rbe3_bulk_r.htm [abstract only, helper]
- [C3] HyperWorks, Connect Design Spaces to Structures with RBE3s. https://help.altair.com/hwdesktop/hwx/topics/pre_processing/meshing/connect_design_space_to_structure_with_rbe3_t.htm [read in full, helper]
- [C4] Inspire, Design Spaces for Optimization. https://help.altair.com/inspire/en_us/topics/inspire/structure/optimization_design_space_c.htm [read in full, helper]
- [C5] Inspire 2021, Connectors. https://2021.help.altair.com/2021/inspire/en_us/topics/inspire/structure/connectors_inspire_c.htm [read in full, helper]
- [C6] Inspire, Connection Stiffness. https://help.altair.com/inspire/en_us/topics/shared/glossary/gloss_connection_stiffness_c.htm [read in full, helper]
- [C7] Inspire, Fastener and Hole Constraints. https://help.altair.com/inspire/en_us/topics/inspire/structure/optimization_fastener.htm [abstract only, helper]
- [C9] Predictive Engineering, NX Nastran RBE2/RBE3/CBUSH white paper (not vendor). https://www.predictiveengineering.com/sites/default/files/predictive_engineering_white_paper_on_nx_nastran_connection_elements_rbe2_rbe3_and_cbush_rev-1.pdf [abstract only, helper]
- [D1] SOLIDWORKS 2021, Remote Loads/Mass PropertyManager. https://help.solidworks.com/2021/English/SolidWorks/cworks/IDC_HELP_REMOTE_LOAD.htm [abstract only, helper; page did not render]
- [D2] SOLIDWORKS 2019 What's New, Enhanced Remote Load/Mass. https://help.solidworks.com/2019/English/WhatsNew/c_remote_load_mass.htm [abstract only, helper]
- [D3] SOLIDWORKS 2019 What's New, Distributed coupling. https://help.solidworks.com/2019/English/WhatsNew/c_distributed_coupling.htm [abstract only, helper]
- [D4] SOLIDWORKS 2019, Remote Load (Rigid Connection). https://help.solidworks.com/2019/English/SolidWorks/cworks/c_Remote_Load_(Rigid_Connection).htm [abstract only, helper]
- [D5] SOLIDWORKS 2020 What's New, distributed coupling for connectors. https://help.solidworks.com/2020/English/WhatsNew/c_distributed_coupling_connectors.htm [abstract only, helper]
- [D6] GoEngineer blog (reseller), Distributed connectors 2020. https://www.goengineer.com/en-us/blog/distributed-connectors-in-solidworks-simulation-whats-new-2020 [read in full, helper]
- [E1] Fusion GD, Remote force load. https://help.autodesk.com/cloudhelp/ENU/Fusion-GenerativeDesign/files/GD-TERM-REMOTE-FORCE-LOAD.htm [read in full, helper]
- [E2] Fusion GD, Structural loads. …/Fusion-GenerativeDesign/files/GD-STR-LOADS.htm [read in full, helper]
- [E3] Fusion GD, Structural constraints. …/Fusion-GenerativeDesign/files/GD-STR-CONSTRAINTS.htm [read in full, helper]
- [E4] Fusion GD, Obstacle geometry. …/Fusion-GenerativeDesign/files/GD-OBSTACLE-GEOM.htm [read in full, helper]
- [E6] Fusion Simulation, Rigid body connector. https://help.autodesk.com/cloudhelp/ENU/Fusion-Simulate/files/SIM-RIGID-BODY-CONNECTOR.htm [read in full, helper]
- [F1] PTC Creo 10, Remote Force Loads in Generative Design. https://support.ptc.com/help/creo/creo_pma/r10.0/usascii/whats_new_pma/gto_remote_force_loads.html [read in full, helper]
- [G1] nTop, FE Forces. https://docs.ntop.com/lessons/intro-to-structural-analysis/fe-forces.md [read in full, helper]
- [G2] nTop, Connectors. https://docs.ntop.com/lessons/intro-to-structural-analysis/connectors [read in full, helper]
- [G3] nTop support, Methods for connecting multiple FE meshes. https://support.ntop.com/hc/en-us/articles/1500004967341 [abstract only, helper; 403]

Papers and references (helper; Springer, Wiley and Elsevier read as abstracts only; the HAL bot wall was not got around). The titles of R1i, R3d, R3e and R3f are from my memory, not verified; the DOIs and venues are the helper's:
- [R1a] C. A. Felippa, Introduction to Finite Element Methods (course notes, Univ. Colorado), ch. 8-9 "MultiFreedom Constraints I/II". No DOI. [citation only, helper]
- [R1b] C. A. Felippa (1977), Error analysis of penalty function techniques for constraint definition in linear algebraic systems, IJNME 11(4):709-728. DOI 10.1002/nme.1620110408 [abstract only, helper]
- [R1c] M. F. Adams (2004), Algebraic multigrid methods for constrained linear systems with applications to contact problems in solid mechanics, Numer. Linear Algebra Appl. 11(2-3):141-153. DOI 10.1002/nla.374 [abstract only, helper]
- [R1d] T. A. Wiesner, M. Mayr, A. Popp, M. W. Gee, W. A. Wall (2021), Algebraic multigrid methods for saddle point systems arising from mortar contact formulations, IJNME. DOI 10.1002/nme.6680 [abstract only, helper]
- [R1e] Petrides et al. (2025), Algebraic Multigrid with Filtering…, arXiv:2505.18576 [part read, helper]
- [R1f] J. Schöberl (1999), Multigrid methods for a parameter dependent problem in primal variables, Numer. Math. 84:97-119. DOI 10.1007/s002110050465; Y.-J. Lee, J. Wu, J. Xu, L. Zikatanov (2007), Robust subspace correction methods for nearly singular systems, M3AS 17(11):1937-1963 [citation only, helper]
- [R1i] R. E. Alcouffe, A. Brandt, J. E. Dendy, J. W. Painter (1981), The multi-grid method for the diffusion equation with strongly discontinuous coefficients, SIAM J. Sci. Stat. Comput. 2(4):430-454 [abstract only, helper]
- [R1j] J. Xu, Y. Zhu (2008), Uniform convergent multigrid methods for elliptic problems with strongly discontinuous coefficients, M3AS 18(1) [abstract only, helper]
- [R1k] P. Munch, K. Ljungkvist, M. Kronbichler (2022), ISC High Performance. DOI 10.1007/978-3-031-07312-0_7 [abstract only, helper]
- [R1l] D. Peetz, A. Elbanna (2021), On the use of multigrid preconditioners for topology optimization, Struct. Multidisc. Optim. 63(2):835-853 (arXiv:2001.01655) [read in full, helper]
- [R2a] Ansys MAPDL Command Reference, RBE3 [read in full, helper]
- [R2c] MSC Nastran Quick Reference Guide, RBE3, and Siemens/PTC notes [citation only, helper]
- [R3a] K. Chickermane, H. C. Gea (1997), Design of multi-component structural systems for optimal layout topology and joint locations, Eng. Comput. 13(4):235-243. DOI 10.1007/BF01200050 [abstract only, helper]
- [R3b] T. Jiang, M. Chirehdast (1997), A systems approach to structural topology optimization: designing optimal connections, J. Mech. Des. 119(1):40-47. DOI 10.1115/1.2828787 [abstract only, helper]
- [R3c] Z. Qian, G. K. Ananthasuresh (2004), Optimal embedding of rigid objects in the topology design of structures, Mech. Based Des. Struct. Mach. 32(2):165-193 [citation only, helper]
- [R3d] J. Zhu, W. Zhang, P. Beckers (2009), Integrated layout design of multi-component system, IJNME 78(6):631-651. DOI 10.1002/nme.2499 [abstract only, helper]
- [R3e] J. Zhu, J. Hou, W. Zhang, Y. Li (2014), Structural topology optimization with constraints on multi-fastener joint loads, Struct. Multidisc. Optim. 50(4):561-571. DOI 10.1007/s00158-014-1071-5 [abstract only, helper]
- [R3f] J. Zhu, H. Gao, W. Zhang, Y. Zhou (2015), A multi-point constraints based integrated layout and topology optimization design of multi-component systems, Struct. Multidisc. Optim. 51(2):397-407. DOI 10.1007/s00158-014-1134-7 [abstract only, helper]
- [R3g] C. Woischwill, I. Y. Kim (2018), Multimaterial multijoint topology optimization, IJNME 115(13):1552-1579. DOI 10.1002/nme.5908 [abstract only, helper]
- [R3h] Thomas, Li, Steven (2020), Struct. Multidisc. Optim. DOI 10.1007/s00158-019-02481-7 [abstract only, helper]
- [R3i] O. Ambrozkiewicz, B. Kriegesmann (2021), IJNME 122(1):294-319. DOI 10.1002/nme.6538 [read in full to §7.2, helper]
- [R3j] Kim, Yoon, Kang (2007), Appl. Math. Model. 31(5):895-911. DOI 10.1016/j.apm.2006.03.020 [abstract only, helper]
- [R3k] M. Lawry, K. Maute (2015), Struct. Multidisc. Optim. DOI 10.1007/s00158-015-1301-5 [abstract only, helper]
- [R3l] L. Rakotondrainibe, G. Allaire, P. Orval (2020), Struct. Multidisc. Optim. 61(6):2253-2269. DOI 10.1007/s00158-020-02511-9 (DOI from an aggregator); Rakotondrainibe et al. (2022), Eur. J. Mech. A/Solids 93:104499 [abstract only, helper]
- [R3m] Soika, Schenk, Zimmermann (2025), Topology optimization with limits on joint loads, Sim-AM 2025 [part read, helper]
- [R3n] O. Sigmund (2022), Struct. Multidisc. Optim. 65:315. DOI 10.1007/s00158-022-03427-2 (cited for common practice; not read) [citation only, helper]

Not verified: the SolidWorks Bearing Load and Rigid connector pages (they did not render). The RBE3 "adds no stiffness" claim holds only when nothing else is attached [C9][R2c]. No paper was found on RBE2 or RBE3 sensitivities in density topology optimisation. The statements above are standard algebra, consistent with [R3f] and [R3i].
