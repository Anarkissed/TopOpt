#pragma once

#include <functional>
#include <string>
#include <vector>

#include "topopt/to_stage_switch.hpp"
#include "topopt/material_length.hpp"  // TO rebuild stage 2: the reading size per material
#include "topopt/printed_mass.hpp"     // TO rebuild stage 2: printed grams of the drawn part
#include "topopt/part_scale.hpp"       // TO rebuild: too small for the nozzle  // TO rebuild: the stage in progress
#include "topopt/clearance.hpp"    // ClearanceParams, ClearanceKind
#include "topopt/face_region.hpp"  // FaceRegionSpec, ResolvedFaceRegion
#include "topopt/fea.hpp"          // DirichletBC, NodalLoad
#include "topopt/load_void_nodes.hpp"  // TO rebuild stage 1: a load on a node with no material
#include "topopt/mesh.hpp"       // Vec3
#include "topopt/pipeline.hpp"   // MinimizePlasticOptions
#include "topopt/step.hpp"       // StepModel
#include "topopt/voxel.hpp"      // VoxelGrid, DesignBox

namespace topopt {

// Depth, in voxels, of the FrozenSolid structural pad frozen behind each
// anchor/load face on the production load-case path (M7.anchor-integrity FIX 1).
// tag_step_face freezes only a ~1-voxel BC skin, so the material behind it is a
// free design variable the optimizer carves away, leaving the anchor boss a
// paper-thin film that then gets isolated and discarded (diagnosis 064). Freezing
// a pad this deep (mask_step_face, FrozenSolid) ties the boundary condition into
// the body so the optimizer must route load through a real structural region. 3
// is conservative: deeper than the 2-voxel min-feature size (§7 V3) without
// pinning a large fraction of a small part. This lived in bridge.cpp; it moved
// here with the shared builder so the app and the CLI use the identical depth.
inline constexpr int kProductionAnchorPadDepthVoxels = 3;

// Handoff 124 — the ONE GLOBAL depth (mm) that governs EVERY Face protection in a
// project unless the front-end overrides it. A Face protection means "the
// optimizer may not TOUCH this face": it freezes the part's OWN material solid
// behind the selected face to this depth (FrozenSolid preservation — the opposite
// polarity of a keep-clear FrozenVoid). The default is ~2× the 2.5mm min-feature
// size: deep enough to keep a real skin, shallow enough not to pin a large
// fraction of a small part. The app shows ONE editable number; the CLI reads
// "face_protection_depth_mm". Converted to a voxel-layer count against the run's
// grid spacing (rounded, floored at 1) so a protection always freezes ≥ 1 layer.
inline constexpr double kFaceProtectionDepthDefaultMm = 5.0;

// Task 2026-08-03-growth-ladder — WHETHER THE ANCHOR/LOAD STRUCTURAL PAD IS FROZEN
// ON THE GROWTH PATH ("minimize plastic" unticked). true = built, exactly as on the
// reduction path.
//
// Before this task the pad was `lc.minimize_plastic` verbatim, justified in a
// comment as "the {0.9} conservative variant keeps material anyway". Two things
// were wrong with that. It made a checkbox that reads as an OBJECTIVE toggle also
// silently drop a SAFETY feature added after a real failure (diagnosis 064: an
// unpadded anchor boss is carved to a paper-thin film, then isolated and
// discarded). And its premise — "0.9 of the part keeps material anyway" — does not
// transfer to a growth run at all: a growth run is BY DEFINITION a run whose
// structure is under-strength, its anchors most of all, and its ladder targets
// 1.10-1.55x the part inside a design box several times the part's volume, where
// the optimizer is free to spend the budget out in the box and carve away the very
// boss it needs.
//
// THE VALUE HERE IS A MEASUREMENT, NOT AN ARGUMENT. The same growth ladder was run
// with the pad and without — same fixture, same load, same rungs — and both the
// gate verdicts and the growth accounting are recorded in
// evidence/2026-08-03-growth-ladder/pad_on_off.txt (handoff §G5). Flip this
// constant to re-price the decision; the pad's coupling to the mode now has a name
// and a number instead of an inherited side effect.
inline constexpr bool kGrowthPathAnchorPad = true;

// A front-end-neutral description of the user's declared load case (ARCHITECTURE
// §1 mode (a)). The iPad app maps its BridgeLoadCase to this; topopt-cli maps its
// job.json to this; both then call build_production_loadcase, so the SAME STEP +
// the SAME load case + the SAME resolution produce the SAME grid/BCs/options and
// hence the SAME design regardless of front-end (LAN-offload STEP 0 / handoff
// 093). Face ids index the imported StepModel's B-rep faces.
struct ProductionLoadCase {
  // Anchor B-rep faces: tagged Fixture and fully clamped.
  std::vector<int> anchor_face_ids;

  // ★ THE REGION LAYER (task 2026-08-14-face-regions §1). Declared once,
  // referred to by id from the anchors, the groups and the protections below.
  // build_production_loadcase resolves them against `model` ONCE, so a union
  // that three consumers read cannot resolve to three different things.
  //
  // A region is (member face ids) ∩ (half-spaces). Resolving one READS
  // `StepModel::triangle_face` and `StepModel::faces`; it never writes either,
  // so projection and every analytic-surface lookup are untouched. Empty (the
  // default) => no regions => byte-identical to the pre-region run.
  std::vector<FaceRegionSpec> face_regions;
  std::vector<int> anchor_region_ids;  // regions tagged Fixture + clamped

  // One load group: a set of B-rep faces sharing a total force (newtons) that is
  // spread as a consistent distributed traction over the group's exposed faces
  // (topopt::traction_loads) — never a lumped point force. A zero-force group (or
  // one whose faces tag no voxels) contributes nothing.
  struct LoadGroup {
    std::vector<int> face_ids;
    // Regions the group ALSO covers (ids into `face_regions`). Tagged after the
    // face ids, so a group naming no regions is byte-identical.
    std::vector<int> region_ids;
    Vec3 force{0.0, 0.0, 0.0};  // fx, fy, fz in N
    // A LOAD AT A POINT (release 28; his yes 12-01; face_loads.hpp
    // face_point_loads): when set, `force` acts at `point` (mm, model frame) and
    // the group's faces carry its moment too, shared by geometry. Unset = the
    // force spread by area, exactly as before.
    bool has_point = false;
    Vec3 point{0.0, 0.0, 0.0};
    // `point` is his MOVE from the centre of the group's faces as the engine
    // places them (the job key point_offset_mm): a zero move is today's loads.
    bool point_from_centre = false;
  };
  std::vector<LoadGroup> load_groups;
  // LOAD SCENARIOS (job loads.scenarios, two or more; empty = one load case). Each
  // scenario's own groups and the anchors ON in it. `anchor_face_ids` must hold their
  // UNION, and `anchor_region_ids` the union of their region anchors (every anchor is a
  // support somewhere, so all are tagged and padded), and `load_groups` scenario 1's
  // (the mirror). REGION anchors: when `region_anchors_named` (the job gave a
  // scenario "anchor_region_ids"), a region anchor is ON exactly in the scenarios that
  // name it; otherwise it is ON in every scenario (the jobs before the key).
  struct Scenario {
    std::string name;
    std::vector<LoadGroup> groups;
    std::vector<int> anchor_face_ids;
    std::vector<int> anchor_region_ids;
    bool region_anchors_named = false;
  };
  std::vector<Scenario> scenarios;
  // The user's safety margin (job loads.safety_margin); 0 = the production default.
  double safety_margin = 0.0;

  // WHICH LADDER (task 2026-08-03-growth-ladder). Both modes now SEARCH, both
  // recommend, and each is one line:
  //
  //   true  — REDUCE. Walk production_reduction_ladder() [0.68, 0.52, 0.38, 0.26]
  //           of the part's volume; recommend the LIGHTEST variant that still
  //           clears the required margin.
  //   false — GROW. Walk production_growth_ladder() [1.55, 1.25, 1.10] of the
  //           part's volume; recommend the SMALLEST ADDITION that clears it.
  //
  // The anchor/load structural pad is frozen in BOTH modes (kGrowthPathAnchorPad),
  // and a growth run with no design box gets a minimal one derived and reported
  // (ProductionRunSetup::growth_box_auto_derived).
  //
  // WAS: false meant a single conservative variant at {0.9} with NO pad — no
  // search, no recommendation, and a safety feature silently dropped by a checkbox
  // that reads as an objective toggle. Mirrors BridgeLoadCase::minimize_plastic.
  bool minimize_plastic = true;
  // CORE LIST item 50 — "Redesign to strengthen" (job loads.redesign): the run is
  // rebuilt inside the design box from what is frozen (strengthen_part, run_job).
  bool strengthen = false;
  // REAL BOLTS (job loads.anchor_model "bearing"): every anchor is a compression-only,
  // frictionless normal spring (DirichletBC::spring), not a clamp. False = clamped.
  bool anchor_bearing = false;
  // Install 3 (the strength check's settings): the bearing springs' steel stiffness through its 1 mm (MPa per mm of
  // length, i.e. E / L) and the tangential share of a pressing spring. The defaults are the constants every run used.
  double bearing_stiffness_mpa_per_mm = 200000.0;
  double bearing_tangent_fraction = 1e-4;

  // The print/build direction (the interlayer-margin orientation). (0,0,0)
  // defaults to +Z. gravity_direction is set to its unit negation.
  //
  // LEGACY, and honestly named only half-right (handoff
  // 2026-08-01-build-direction-separation): because the builder derives the
  // service gravity from it, this ONE field has always answered both "which way
  // is up on the plate" and "which way is down in service". Keep setting it for
  // the SERVICE side; declare `plate_dir` below when the two differ.
  Vec3 build_dir{0.0, 0.0, 1.0};

  // THE BUILD-PLATE NORMAL, separated. When non-zero it becomes the run's build
  // direction VERBATIM (MinimizePlasticOptions::build_direction), overriding what
  // `build_dir` would have implied, while `build_dir` keeps setting the service
  // gravity. (0,0,0) — the DEFAULT — declares nothing and leaves the pre-
  // separation behaviour byte-identical.
  Vec3 plate_dir{0.0, 0.0, 0.0};

  // Arm the orientation RANKING post-pass (a recommendation on the receipt; it
  // never moves a gate verdict). false = the default = no ranking, no new output.
  bool build_orientation_report = false;

  // Sparse-infill override, percent in [0, 100]; < 0 means "no override" (use the
  // M5.1 recommendation, no knockdown). Only scales the ladder acceptance margin.
  double infill_percent = -1.0;

  // Width-aware knockdown slicer metadata (handoff 2026-07-26-width-aware-knockdown +
  // line-width-plumbing). The wall-loop (perimeter) count and the INNER / OUTER wall
  // line widths, forwarded to MinimizePlasticOptions so the accept gate can size the
  // solid wall ring t = outer + (loops-1)·inner around each member when the width-aware
  // gate is armed. 0 loops → no wall rescue; a negative inner width leaves the core
  // default (0.45 mm); a negative outer width mirrors the inner. Only read when armed.
  int wall_loops = 0;
  double wall_line_width_mm = -1.0;          // inner; < 0 = core default (0.45 mm)
  // The user's typed (Manual) pad depth in mm, from the job's loads.pad_mm: > 0 is
  // the fixed pad, as TOPOPT_PAD_MM=<number> gives; < 0 (the default) = today's
  // behaviour (TOPOPT_PAD_MM if set, else the automatic pad). Given with
  // TOPOPT_PAD_MM, the job's value wins and one stderr line says so.
  double pad_mm = -1.0;
  double wall_line_width_outer_mm = -1.0;    // outer; < 0 = mirror inner

  // Optional design-domain expansion (the "add material" feature). When
  // has_design_box is true the run voxelizes onto a larger grid spanning the
  // union of the part and design_box (model-space mm), and the optimizer may grow
  // material into the box beyond the import; keep_out_boxes become FrozenVoid.
  // Unset → byte-identical to the no-box path.
  bool has_design_box = false;
  DesignBox design_box;
  std::vector<DesignBox> keep_out_boxes;
  std::vector<KeepRegion> keep_regions;  // item KEEP: frozen exactly (job keep_regions)

  // Handoff 100 — "Keep clear" clearance regions. Each entry is a B-rep face and
  // its (editable) clearance distances; build_production_loadcase derives the
  // exact swept-cylinder (bore) / bounded-slab (plane) keep-out from the face's
  // StepFaceInfo geometry and ORs it into the effective mask as FrozenVoid. The
  // app AUTO-adds a Bolt clearance for an anchored bore and takes an EXPLICIT Face
  // clearance for a mounting plane; the CLI reads them from job.json "clearances".
  // Empty (the default) → no clearance → byte-identical to the pre-100 path.
  struct Clearance {
    int face_id = -1;
    // ★ E4 (j): a Keep clear on a CUT PIECE (a face region). `region_faces` /
    // `region_clips` are its member faces and its cuts; build_production_loadcase fills
    // them from `face_regions` when the caller left them empty (run_job fills them
    // itself, so the pre-flight probe's copy carries them too). -1 = not a region.
    int region_id = -1;
    std::vector<int> region_faces;
    std::vector<ClearanceClip> region_clips;
    ClearanceParams params;  // kind (Bolt/Face) + the editable mm distances
    // Manual (user-placed) primitives carry their own geometry because they have
    // no B-rep face (handoff group-editing). When `manual` is true the rasterizer
    // resolves `manual_geom` + `params` directly (face_id is ignored / -1);
    // otherwise the geometry is derived from `model.faces[face_id]` as before.
    bool manual = false;
    ManualClearanceGeometry manual_geom;
  };
  std::vector<Clearance> clearances;

  // Handoff 124 — Face protections (preserve-skin). Each id is a B-rep face whose
  // OWN part material the optimizer may not touch: build_production_loadcase walks
  // the part-solid layers behind the face (mask_step_face, the SAME primitive the
  // anchor pad uses) to `face_protection_depth_mm` and pins them FrozenSolid,
  // footprint-only — ONLY the selected face's own solid, never surrounding void.
  // This is the OPPOSITE polarity of a keep-clear (which voids space in FRONT of a
  // face): a protection NEVER frees void, it only freezes EXISTING part solid, so
  // the handoff-100 part-membership precedence runs in reverse — a protection
  // overlapping a clearance margin keeps the part solid (FrozenSolid wins over
  // FrozenVoid; see the merge in minimize_plastic). Empty (the default) → no
  // protection → byte-identical to the run before this handoff (THE ONE RULE).
  std::vector<int> face_protection_face_ids;
  double face_protection_depth_mm = kFaceProtectionDepthDefaultMm;

  // ★ PER-FACE PROTECTION DEPTH (task 2026-08-12-lattice-page-redesign §0).
  //
  // WHY THE GLOBAL DEPTH WAS NOT ENOUGH. A face marked "protect" AND "lattice
  // here" is ONE slab in the user's head: the depth he drags the primitive to is
  // both how deep TO may not cut and how deep the lattice is allowed. The global
  // depth made them two independent numbers, and on the maintainer's own run they
  // DIFFERED: 5 mm of protection (3 voxel layers at 1.705 mm spacing = 5.115 mm)
  // feeding a 7 mm lattice region. TO removed everything past 5.115 mm, so the
  // lattice pass found material only in the frozen skin — 79% of everything it
  // latticed was the protected skin, and the rest of the declared region was void
  // a lattice cannot conjure material into.
  //
  // Parallel to `face_protection_face_ids`: either EMPTY (every protection uses
  // the global depth — the pre-task behaviour, byte-identical) or exactly the same
  // length, one depth in mm per face. An entry <= 0 means "use the global depth"
  // for that face. Each depth converts to voxel layers against THIS run's grid
  // independently, so two faces dragged to different depths freeze different
  // slabs.
  std::vector<double> face_protection_depths_mm;

  // ★ PROTECTIONS BY REGION. Parallel: one region id and one depth (mm) each; a
  // depth <= 0 means "use the global". Fifty sectors of a grid split, each with
  // its own depth, is exactly this list — the hand-authored grading of §6.
  std::vector<int> face_protection_region_ids;
  std::vector<double> face_protection_region_depths_mm;

  // The depth (mm) in force for protection `i`, honouring the per-face override.
  double face_protection_depth_for(std::size_t i) const {
    if (i < face_protection_depths_mm.size() &&
        face_protection_depths_mm[i] > 0.0)
      return face_protection_depths_mm[i];
    return face_protection_depth_mm;
  }

  // The same, for region protection `i`.
  double face_protection_region_depth_for(std::size_t i) const {
    if (i < face_protection_region_depths_mm.size() &&
        face_protection_region_depths_mm[i] > 0.0)
      return face_protection_region_depths_mm[i];
    return face_protection_depth_mm;
  }
};

// Permanent per-load-group instrumentation (handoff 099, small-face load loss).
// build_production_loadcase emits ONE line through this sink for every declared
// load group: the group index, its face count, |force| in newtons, the number of
// solid voxels the group's faces tagged Load, and — when the group contributes
// nothing to the run — WHY it was skipped ("zero-force" vs "zero-tagged"). A
// "zero-tagged" line is the fingerprint of the failure this handoff addresses: a
// load face smaller than a voxel footprint at a coarse resolution tags no voxels,
// so its traction never reaches the solver and `external_loads` arrives empty.
// Surfacing it here is the observability that would have caught the silent loss in
// week one — it is NOT the guard (require_external_loads stays the hard backstop).
//
// The default sink writes one line to stderr (surfaced on device via the process
// log, and by topopt-cli). A front-end MAY override it (e.g. to route to os_log),
// and a test MAY capture it. set_loadcase_log_sink installs a new sink and returns
// the previous one; passing an empty std::function silences the log. The sink is a
// process-global set up once before a run (build_production_loadcase runs one at a
// time on a background queue), so it needs no internal locking.
using LoadcaseLogFn = std::function<void(const std::string& line)>;
LoadcaseLogFn set_loadcase_log_sink(LoadcaseLogFn sink);

// Task analyze-loadcase-resolution — the STRUCTURED twin of the per-group log
// line above. build_production_loadcase already knew, for every declared load
// group, whether it contributed a traction and why not; but that knowledge only
// reached a stderr log sink, so both front-ends refused an empty load case with
// a message that named no group and no reason ("nothing to certify under").
// These reports carry the same facts on ProductionRunSetup so a refusal can be
// composed legibly (no_external_load_message below), and a front-end can show
// per-group numbers without parsing log lines.
struct LoadGroupReport {
  enum class Status {
    Ok,          // the group's faces tagged voxels; its traction is in external_loads
    ZeroForce,   // |force| == 0 — the group was skipped before resolution
    ZeroTagged,  // faces resolved but tagged NO solid voxels at this resolution
  };
  std::size_t index = 0;        // the group's position in lc.load_groups
  std::vector<int> face_ids;    // the group's declared faces
  std::vector<int> region_ids;  // and the regions it declared (task face-regions)
  double force_mag = 0.0;       // |force| in newtons
  std::size_t voxels_tagged = 0;
  Status status = Status::Ok;
  // A LOAD AT A POINT (release 28): filled only when the group gave a point, so
  // a receipt without one is unchanged. What each picked face (or region) gets
  // from the shared load, and whether it is a pull (out of the part, along its
  // outward normal): the app points such faces out.
  struct PointFace {
    int face_id = -1;    // a picked face, or -1 for a region
    int region_id = -1;  // a picked region, or -1 for a face
    Vec3 force{0.0, 0.0, 0.0};  // N, the net force on it
    double normal_n = 0.0;      // N, its part along the outward normal (+ = pull)
    double pull_n = 0.0;        // N, the outward parts of the nodes that pull
  };
  bool has_point = false;
  // mm, where the load ACTS (absolute, the grid's frame): the point as given, or, for a
  // move from the centre (point_from_centre, the job's point_offset_mm), centroid + move.
  // Release 30: the Organic break check carries its load at this same point.
  Vec3 point{0.0, 0.0, 0.0};
  Vec3 centroid{0.0, 0.0, 0.0};  // mm, area-weighted centroid of the loaded nodes
  Vec3 moment{0.0, 0.0, 0.0};    // N mm, (point - centroid) x force
  std::vector<PointFace> point_faces;
};

struct ProductionRunSetup;  // below

// Compose the legible half of an empty-load-case refusal from the per-group
// reports: WHICH group resolved to nothing and WHY ("group 0 (faces [3], |F|=100
// N): its faces tagged no voxels at resolution 64 — ..."; "group 1: zero force
// — ..."). The caller prefixes its own framing (the CLI adds the self-weight
// refusal sentence; the bridge its sim wording). The refusal itself stays as
// loud as before — this only makes it actionable.
std::string no_external_load_message(const ProductionRunSetup& setup,
                                     int resolution);

// The grid, Dirichlet BCs and fully-configured options a production load-case run
// hands to minimize_plastic. `options` already has configure_production_options
// applied (solver/projection/min-feature/Galerkin) PLUS the load case (external
// loads, gravity direction, ladder, anchor pad, design box, infill). It does NOT
// set keyframe_count (a per-front-end viz choice: the app sets 12, the CLI 0) nor
// the progress/on_variant/cancel callbacks (front-end wiring) — the caller adds
// those to `options` before calling minimize_plastic. `solved_grid` is
// minimize_plastic_solved_grid(grid, options): the grid the run actually solves
// on (the expanded domain when a design box is set), needed up front to index a
// progressive-variant stream.
struct ProductionRunSetup {
  VoxelGrid grid;                  // the PART grid, with Fixture/Load tags applied
  std::vector<DirichletBC> bcs;    // clamped anchor nodes (or min-x fallback)
  MinimizePlasticOptions options;  // production config + the load case
  VoxelGrid solved_grid;           // minimize_plastic_solved_grid(grid, options)

  // Handoff 100 — what each declared clearance actually did on the solved grid,
  // so a front-end can report HONESTLY: which face, which kind, how many voxels
  // it forbade, and whether the region reached the grid at all. `in_grid == false`
  // means the region fell entirely outside the solved domain (a silent no-op the
  // UI must SURFACE, not hide — e.g. a clearance in unreachable void with no design
  // box). Numbers shown to the user are these numbers. Empty when no clearance was
  // declared.
  struct ClearanceReport {
    int face_id = -1;
    int region_id = -1;  // ★ E4 (j): >= 0 for a cut piece; face_id is then -1
    ClearanceKind kind = ClearanceKind::Bolt;
    std::size_t voxels_frozen = 0;  // voxels this clearance set FrozenVoid
    bool in_grid = false;           // the region intersected the solved grid
  };
  std::vector<ClearanceReport> clearance_reports;

  // Handoff 124 — what each declared Face protection actually froze, so a
  // front-end reports HONESTLY (no silent over-claim): which face, how many part
  // voxels it pinned FrozenSolid, the depth (in voxels) it used, and — the honest
  // edge — whether the face's own solid was THINNER than that depth (so the
  // protection froze what exists, not a full `depth` layers everywhere). `frozen`
  // is the real footprint×depth intersected with the part solid, deduped against
  // itself; a protection whose face tags no solid voxels reports frozen == 0.
  // Numbers shown to the user are these numbers. Empty when none was declared.
  struct FaceProtectionReport {
    int face_id = -1;
    // ★ >= 0 when this protection was declared on a REGION rather than a face
    // (task 2026-08-14-face-regions). `face_id` stays -1 in that case: a region
    // is not a face and must never be reported as one — that conflation is the
    // whole defect this task exists to fix.
    int region_id = -1;
    std::size_t voxels_frozen = 0;   // part voxels this protection set FrozenSolid
    int depth_voxels = 0;            // the depth (layers) used on this run's grid
    bool thinner_than_depth = false; // the face's solid was shallower than depth
    // The depth REQUESTED in mm (per-face override, else the global) and what
    // `depth_voxels` layers actually reach on this grid. They differ by the
    // rounding to whole voxel layers, and that difference is exactly what made a
    // 5 mm protection feed a 7 mm lattice region with 5.115 mm of material — so
    // both are reported, never just the request (task 2026-08-12 §0).
    double depth_requested_mm = 0.0;
    double depth_effective_mm = 0.0;
  };
  std::vector<FaceProtectionReport> face_protection_reports;

  // ★ WHAT EACH DECLARED REGION RESOLVED TO ON THIS IMPORT (task
  // 2026-08-14-face-regions §3c). A union is persisted as a FILTER plus a hand
  // add/remove list and re-evaluated every import, so the one thing a receipt
  // must never do is absorb a change: if the filter matched seven blend faces
  // when the union was authored and matches five today, that is a CAD edit the
  // user has to see. `filter_drift_known` says whether an author-time count was
  // recorded at all; `filter_drift` is (now - then).
  struct FaceRegionReport {
    int id = -1;
    std::string name;
    int parent_id = -1;
    std::size_t member_faces = 0;   // faces in the region on THIS import
    std::size_t cuts = 0;           // half-spaces bounding it
    double area_mm2 = 0.0;
    int filter_matched = 0;         // what the filter alone matched, now
    int filter_drift = 0;           // now - at authoring
    bool filter_drift_known = false;
  };
  std::vector<FaceRegionReport> face_region_reports;

  // ★ THE ANCHOR/LOAD STRUCTURAL PAD, REPORTED SEPARATELY (task 2026-08-12 §1f).
  //
  // build_production_loadcase freezes a kProductionAnchorPadDepthVoxels skin
  // behind every anchor and retained load face. That is NOT a user "Face
  // protection" — it is the structural pad the boundary conditions sit on, and
  // removing it FLIPS run verdicts (evidence/2026-08-03-growth-ladder). But it
  // freezes with the same FrozenSolid value at the same depth 3, so a maintainer
  // reading "21 faces frozen at depth 3" when he had protected ONE wall could not
  // tell the two apart. They are now counted apart: `face_protection_reports`
  // holds ONLY what the user declared, and this holds the pad.
  struct AnchorPadReport {
    bool applied = false;              // want_pad was true for this run
    int depth_voxels = 0;              // kProductionAnchorPadDepthVoxels
    std::size_t anchor_faces = 0;      // anchor faces padded
    std::size_t load_faces = 0;        // retained load faces padded
    std::size_t voxels_frozen = 0;     // voxels the pad alone set FrozenSolid
  };
  AnchorPadReport anchor_pad_report;

  // Task analyze-loadcase-resolution — one report per DECLARED load group (in
  // declaration order, always parallel to lc.load_groups), the structured twin
  // of the per-group log line. When external_loads comes back empty these are
  // what make the refusal legible (no_external_load_message).
  std::vector<LoadGroupReport> load_group_reports;
  // options.external_loads in consecutive runs, one per live group (entries, and
  // the group's declared number), so a re-check can tell its groups apart
  // (load_void_nodes.hpp). Receipt only: nothing in the run reads it.
  std::vector<std::size_t> external_load_group_sizes;
  std::vector<std::size_t> external_load_group_ids;

  // ── WHICH LADDER THIS RUN IS, AND WHAT IT NEEDED (task
  // 2026-08-03-growth-ladder). Reported so a front-end NAMES the mode instead of
  // inferring it, and so the two facts that used to travel silently with the
  // "minimize plastic" checkbox — the pad, and now the box — arrive as data.
  //
  //   growth_ladder          true iff lc.minimize_plastic was false, i.e. the run
  //                          walks production_growth_ladder() and recommends the
  //                          SMALLEST ADDITION that clears the margin.
  //   growth_box_auto_derived  the user drew no design box and one was DERIVED
  //                          (minimal_growth_design_box) so the growth had
  //                          somewhere to go. Always false when the user drew one,
  //                          and always false on the reduction path. A receipt
  //                          that shows growth MUST show this — material grown
  //                          into a domain the user never drew is exactly the fact
  //                          that must not be silent.
  //   growth_box             that derived box (meaningless unless the flag is set).
  //   growth_anchor_pad      the anchor/load structural pad was frozen on this
  //                          GROWTH run (kGrowthPathAnchorPad). False on the
  //                          reduction path, where the pad is unconditional and
  //                          this flag would say nothing.
  bool growth_ladder = false;
  bool growth_box_auto_derived = false;
  DesignBox growth_box;
  bool growth_anchor_pad = false;
};

// Build the production run setup for `lc` from the imported `model`, voxelized at
// `resolution`. This is the SINGLE code path the iPad app (TopOptBridge) and
// topopt-cli both use for a declared load case, so neither can drift into a
// different part. Behavior is the exact geometry the bridge's
// run_minimize_plastic_loadcase performed before the extraction:
//   * anchors → Fixture; each non-zero load group → a distributed traction over
//     its faces (assembled against an anchors-only base grid so groups don't
//     bleed into each other), with the load faces retained on the main grid;
//   * Dirichlet BCs clamp all 8 corner nodes of every Fixture voxel (deduped);
//     with NO anchors, the min-x boundary is auto-clamped so the system is
//     well-posed (mirrors the self-weight path);
//   * configure_production_options + external loads + gravity direction (−build
//     dir) + ladder (the REDUCTION ladder when minimize_plastic, else the GROWTH
//     ladder — task 2026-08-03-growth-ladder);
//   * a kProductionAnchorPadDepthVoxels FrozenSolid pad behind every anchor and
//     retained load face (design_mask), in BOTH modes (kGrowthPathAnchorPad);
//   * the design box + keep-outs and the infill override when set — and, on a
//     GROWTH run with no box drawn, a minimal derived one, flagged on the setup.
// Degenerate fallbacks keep a run well-posed: no load groups → self-weight (empty
// external loads); no anchors → min-x clamp. Needs OCCT (STEP face selection).
ProductionRunSetup build_production_loadcase(const StepModel& model,
                                             int resolution,
                                             const ProductionLoadCase& lc);

// The "Keep clear" FrozenVoid overlay for `clearances`, rasterized onto
// `solved_grid` (the part sits inside it at the whole-voxel offset derived from
// the two origins). This IS the loop build_production_loadcase runs — it was
// extracted so a COUNTERFACTUAL can be MEASURED rather than guessed.
//
// WHY `skip_index` EXISTS (task 2026-08-03-preflight-feasibility-and-divergence,
// bar P2). When the pre-flight refuses a job because the load path is severed,
// "infeasible" is not a message: the refusal has to name the clearance that did
// it and say what would fix it. PR 276 established that a stated remedy must be
// CHECKED. So the refusal path rebuilds this overlay once per declared
// clearance with that clearance OMITTED (`skip_index == k`) and re-runs the
// pre-flight: a clearance whose removal RECONNECTS the path is a verified
// cause, not a plausible one. `skip_index < 0` includes every clearance, which
// is what the ordinary build passes.
//
// `reports` (optional) receives one entry per clearance ACTUALLY rasterized, in
// declaration order. Same rasterizer, same precedence guard, same skips (an
// out-of-range AUTO face id contributes nothing) as the production build.
// `keeps` (PROTECT, ruling 2026-10-27 03:57): every solved-grid element whose centre
// is inside a keep region and outside the part joins the overlay, never skipped (a
// protected hole stays open whatever the counterfactual); `keep_air_voxels` gets how
// many it added.
// THE PRE-FLIGHT REFUSAL, in words a person can act on (task 2026-08-03-
// preflight-feasibility-and-divergence, bar P2). Call it when
// `preflight_load_path(domain, options).walk` came back DECIDABLE and NOT
// CONNECTED; it returns the message a front-end shows and a log records.
//
// It names WHICH load groups lost their path and WHICH anchor faces the walk
// started from, then MEASURES the cause: one re-check per declared clearance
// with that clearance omitted, and — when a bolt clearance is the cause — a
// bisection for the largest axial_clearance_mm that still leaves a path. Every
// remedy it prints has been run through the real rasterizer and the real belt.
// Nothing here is a guess, and nothing here refuses anything on its own: the
// verdict is the caller's `walk.connected`, and this only explains it.
//
// ONE message, shared by topopt-cli and the on-device bridge, so a user who
// hits this on the iPad and a user who hits it on the CLI read the same words.
// Costs a handful of rasterizations and flood fills, and runs ONLY on the
// refusal path.
std::string preflight_refusal_report(
    const StepModel& model, const VoxelGrid& part_grid,
    const SolvedDesignDomain& domain, const MinimizePlasticOptions& options,
    const ProductionLoadCase& lc, const PreflightLoadPath& pf,
    const std::vector<int>& anchor_face_ids);

// ★ E4 (j): fill a cut-piece Keep clear's member faces and clips from its resolved
// region, and refuse -- std::invalid_argument, in his words, naming the piece -- a piece
// that gives no Keep clear of the clearance's kind (a bolt on a piece with no round face,
// a face Keep clear on a piece with no flat face).
void resolve_clearance_region(ProductionLoadCase::Clearance& c,
                              const ResolvedFaceRegion& region, const StepModel& model);

DesignMask build_clearance_overlay(
    const StepModel& model, const VoxelGrid& part_grid,
    const VoxelGrid& solved_grid,
    const std::vector<ProductionLoadCase::Clearance>& clearances,
    int skip_index,
    std::vector<ProductionRunSetup::ClearanceReport>* reports,
    const std::vector<KeepRegion>& keeps = {}, long long* keep_air_voxels = nullptr);

// TO rebuild stage 1: tag one face's voxels the way the stage switch says
// (to_stage_switch.hpp): today's centre-within-half-a-voxel rule, or the voxels
// the drawn face lies on. For the simple-job path (job.fixture_faces), which does
// not go through build_production_setup. Works for a mesh pseudo-face too.
std::size_t tag_face_by_stage(VoxelGrid& grid, const StepModel& model, int face_id,
                              VoxelTag tag);
// The same for a protection depth: `depth_voxels` layers on today's path,
// `depth_mm` of true distance from the drawn face with stage 1 on. For callers
// outside build_production_setup that preview what a run will freeze (the app
// bridge's face_slab_preview), so the previewed count is the run's own.
std::size_t mask_face_by_stage(const VoxelGrid& grid, const StepModel& model, int face_id,
                               MaskValue value, int depth_voxels, double depth_mm,
                               DesignMask& mask);
// The same for a region. This is THE function a protection on a region is
// frozen with (build_production_setup), and the one the lattice's region mask is
// built with (region_lattice_mask), so with either switch value the lattice
// region's voxels ARE the protection's voxels (bar R5) by construction.
std::size_t mask_region_by_stage(const VoxelGrid& grid, const StepModel& model,
                                 const ResolvedFaceRegion& region, MaskValue value,
                                 int depth_voxels, double depth_mm, DesignMask& mask);

}  // namespace topopt
