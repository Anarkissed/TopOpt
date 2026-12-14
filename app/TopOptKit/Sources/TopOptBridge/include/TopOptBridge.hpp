// TopOptBridge — an interoperability-clean C++ facade over the topopt core
// library (ROADMAP M7.1). The Swift TopOptKit wrapper calls these functions
// through Swift/C++ interop; the app calls the wrapper.
//
// Design rule (why this header is deliberately small): every declaration here
// is parsed by the Swift C++ importer, so it exposes ONLY std::string,
// std::vector and plain-old-data structs — never a core type (VoxelGrid,
// TriangleMesh, StepModel ...), never an OCCT/Eigen type. All of those are
// implementation details of bridge.cpp and stay out of the module the Swift
// side sees (ARCHITECTURE.md §3: OCCT is an implementation detail, not in the
// public surface). Errors are reported through a returned BridgeError value
// rather than by throwing across the language boundary.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace topoptbridge {

// Outcome of a bridge call. `ok == false` means the call failed and the other
// returned data is default/empty; `message` carries the core diagnostic (the
// what() text of the MaterialError / StlError / StepError / std::exception the
// core threw), so the app can surface it in a toast (ROADMAP M7.3).
struct BridgeError {
  bool ok = true;
  std::string message;
};

// ---------------------------------------------------------------------------
// materials.json (ARCHITECTURE §6) — the exact six fields per material.
struct MaterialInfo {
  std::string name;
  double youngs_modulus_mpa = 0.0;
  double yield_strength_mpa = 0.0;
  double density_g_cm3 = 0.0;
  double z_knockdown = 0.0;
  double poisson = 0.0;
  std::string family;  // "fdm" or "resin"
};

// Load and validate a materials.json file (core parse_materials/validate).
// Returns the materials in the core's deterministic (name-sorted) order.
std::vector<MaterialInfo> load_materials(const std::string& path,
                                         BridgeError& err);

// ---------------------------------------------------------------------------
// Imported geometry. Vertices are flattened xyz triples (size == 3 *
// vertex_count); indices are flattened triangle corner indices (size == 3 *
// triangle_count) into the vertex array — the layout a Metal vertex/index
// buffer wants (ROADMAP M7.4). `face_ids` is the per-triangle B-rep face id for
// a STEP import (size == triangle_count), empty for STL (STL has no faces).
struct ImportedMesh {
  std::vector<float> vertices;
  std::vector<int32_t> indices;
  std::vector<int32_t> face_ids;
  int32_t vertex_count = 0;
  int32_t triangle_count = 0;
  int32_t face_count = 0;   // B-rep faces (STEP); 0 for STL
  bool watertight = false;  // check_watertight on the imported mesh

  // Handoff (keep-clear v2) — per-B-rep-FACE surface geometry, ADDITIVE: the
  // EXACT numbers topopt::StepFaceInfo captured, so the app can render a
  // clearance volume from the SAME axis/radius/normal the core rasterizer
  // freezes (never an app-side tessellation fit that draws a different object).
  // Flat arrays INDEXED BY FACE ID (parallel to face_ids' values), size
  // face_count for the vec1 arrays and 3*face_count for the vec3 arrays (xyz
  // triples). Empty for STL (no B-rep). The 0-sentinel wire protocol to the core
  // is UNCHANGED — this only lets the app DISPLAY real numbers and draw volumes.
  //   face_kinds[f]        0 = Plane, 1 = Cylinder, 2 = Other (topopt::StepSurfaceKind)
  //   face_cyl_radius[f]   cylinder radius (mm); 0 unless kind == Cylinder
  //   face_axis_point[3f..] point on the cylinder axis (mm); (0,0,0) unless Cylinder
  //   face_axis_dir[3f..]   UNIT cylinder axis direction; (0,0,0) unless Cylinder
  //   face_plane_normal[3f..] OUTWARD unit plane normal; (0,0,0) unless Plane
  //   face_plane_origin[3f..] point on the plane (mm); (0,0,0) unless Plane
  std::vector<int32_t> face_kinds;
  std::vector<double> face_cyl_radius;
  std::vector<double> face_axis_point;
  std::vector<double> face_axis_dir;
  std::vector<double> face_plane_normal;
  std::vector<double> face_plane_origin;

  // Handoff 134 — true when `face_ids`/`faces` were MANUFACTURED by the core's
  // dihedral segmenter from a mesh (STL/3MF) rather than read from a B-rep.
  // For honest UI copy only: nothing in the app branches its BEHAVIOUR on this,
  // because the whole point is that a pseudo-face and a B-rep face are the same
  // contract downstream.
  bool pseudo_faces = false;
};

// Import an STL (ASCII or binary, auto-detected). Geometry only — does NOT
// require watertightness, but reports it in `watertight` so the app can warn
// (ROADMAP M7.3). On failure returns an empty mesh and sets `err`.
//
// NOTE (handoff 134): this is the RAW reader and produces NO face ids, so a
// mesh imported through it cannot be tapped. `import_part` is what the app
// uses; this remains for callers that want geometry without inspection or
// repair.
ImportedMesh import_stl(const std::string& path, BridgeError& err);

// ---------------------------------------------------------------------------
// Part import (handoff 134) — the ONE entry point the app uses for every
// supported format.
//
//   .step/.stp -> OCCT B-rep faces (unchanged)
//   .stl/.3mf  -> mesh + dihedral segmentation -> PSEUDO-faces
//
// Both fill `face_ids`, `face_count` and the per-face geometry arrays, so tap
// selection, keep-clear, protect, the design box and the optimizer all behave
// identically regardless of which file the user picked.

// Why a mesh was refused. Mirrors topopt::PartDefect one-for-one; the app turns
// these into the plain-language refusal sheet.
//   0 EmptyMesh  1 NonManifoldEdges  2 OpenBoundary  3 NonOrientable  4 ZeroThickness
struct PartDiagnostics {
  bool checked = false;      // false for STEP (the B-rep path is not inspected)
  bool acceptable = false;
  std::vector<int32_t> defects;  // empty iff acceptable
  std::vector<std::string> defect_text;  // core's one-line description, parallel

  int32_t boundary_edges = 0;
  int32_t non_manifold_edges = 0;
  int32_t degenerate_triangles = 0;
  // Repairs the importer applied. Reported so the sheet can say what changed —
  // ALL of them, including the Phase-2 repairs (duplicate-facet removal and
  // small-hole capping), which change the user's geometry just as much as a weld
  // and must not be dropped on the way to the app.
  int32_t welded_vertices = 0;
  int32_t flipped_triangles = 0;
  int32_t removed_duplicate_triangles = 0;  // redundant coincident facets dropped
  int32_t filled_holes = 0;                 // small boundary loops capped
  int32_t filled_hole_triangles = 0;        // triangles added by hole caps

  // Measured in FILE units — STL carries no unit, so the app uses the bounding
  // box to sanity-check the user's mm/inch answer.
  double volume = 0.0;
  double bbox_min[3] = {0.0, 0.0, 0.0};
  double bbox_max[3] = {0.0, 0.0, 0.0};
};

// Import any supported part. `linear_deflection` applies to STEP only (<= 0
// uses the core default). On failure returns an empty mesh and sets `err` with
// the core diagnostic; call `inspect_part` for the structured reason.
ImportedMesh import_part(const std::string& path, double linear_deflection,
                         BridgeError& err);

// Inspect a part WITHOUT throwing on a quality refusal: this is what builds the
// refusal sheet. A file that cannot be read at all still sets `err`.
PartDiagnostics inspect_part(const std::string& path, BridgeError& err);

// The paint-mode / segmentation-tuning sidecar (handoff 2026-07-24). The app
// fills this and calls `write_face_overrides` to persist it next to its
// working-copy STL; every later import (the display import, live tagging, the
// run) then reproduces the SAME faces. `paint_indices` is the flattened triangle
// indices of the painted pseudo-faces, `paint_sizes` the per-face counts (face i
// takes the next `paint_sizes[i]` entries). `dihedral_deg <= 0` and
// `cone_deg < 0` mean "leave the core default".
struct FaceOverridesInput {
  double dihedral_deg = 0.0;
  double cone_deg = -1.0;
  std::vector<int32_t> paint_indices;
  std::vector<int32_t> paint_sizes;
};

// Write (or, with an empty/default input, DELETE) the face-overrides sidecar for
// `model_path`. Deleting on empty keeps a cleared paint state from leaving a
// stale sidecar that a re-import would resurrect. On failure sets `err`.
void write_face_overrides(const std::string& model_path,
                          const FaceOverridesInput& input, BridgeError& err);

// Apply a unit choice by writing a rescaled binary-STL working copy. STL has no
// unit, so the app asks; the answer is baked into the app-owned copy ONCE and
// every later stateless call re-reads a file already in millimetres. Rejects a
// STEP input (STEP carries its own unit). On failure sets `err`.
void rescale_part(const std::string& in_path, const std::string& out_path,
                  double scale, BridgeError& err);

// Import a STEP file via OCCT, tessellated at `linear_deflection` mm (<= 0 uses
// the core default). Populates `face_ids`/`face_count` for face selection
// (ROADMAP M7.5). On failure returns an empty mesh and sets `err`.
ImportedMesh import_step(const std::string& path, double linear_deflection,
                         BridgeError& err);

// ★ B7 (his iPad notes 11-08; design note 30 / R3.2): the Lattice page's SAMPLE — core's COUPON
// (topopt::lattice_sample_mesh, shape "coupon"): the block the engine builds for `topology` and he prints, as a triangle
// soup with core's receipt. `cell_mm` <= 0 = core's 8 mm; `bead_mm` <= 0 = core's 0.42 mm. A type core cannot generate,
// or a cell/density it refuses, sets `err` with core's reason.
// ★ his iPad notes 11-10 (img 6: "nothing changes the sample"): `rho_lo`/`rho_hi` (> 0) grade the coupon between the
// page's Grade ends, held inside the type's printable band (`rho_held` says when they were moved); <= 0 = core's band.
struct LatticeSampleResult {
  ImportedMesh mesh;
  std::string receipt_json;
  bool rho_held = false;
};
// ★ his iPad notes 11-10 (later): `cube` = the page's first view, "a chunk of a bunch of lattice cells together" — core's
// cube sample (shape "cube", the production struts) at the page's cell (0 ⇒ 8 mm), 3–6 whole cells a side (~40 mm), at
// ONE density (`rho_hi`, held into the band; <= 0 = the band's middle). false = the coupon (the sample part).
LatticeSampleResult lattice_sample(const std::string& topology, double cell_mm, double bead_mm, double rho_lo,
                                   double rho_hi, bool cube, BridgeError& err);
// ★ E8 (his 11-18: the Organic samples): the BARE sample body, no lattice — `cube` the 40 mm cube on its plate
// (40 x 40 x 41.5), else the coupon (45 x 40 x 35) — for an Organic lay through a layout session.
ImportedMesh lattice_sample_body(bool cube, BridgeError& err);

// Write an ImportedMesh to an STL file (core write_stl_file; binary encoding).
// This is the M6.1 STL export path exposed to the app; 3MF export (lib3mf) is
// wired in ROADMAP M7.9. On failure sets `err`.
void export_stl(const std::string& path, const ImportedMesh& mesh,
                BridgeError& err);

// ---------------------------------------------------------------------------
// Voxelization (ROADMAP M1.5). Imports the mesh at `path` (STL or STEP by
// extension), voxelizes at `resolution` voxels along the longest axis, and
// returns the grid dimensions and solid-voxel count.
struct VoxelSummary {
  int32_t nx = 0;
  int32_t ny = 0;
  int32_t nz = 0;
  double spacing = 0.0;
  int64_t solid_voxels = 0;
};
VoxelSummary voxelize_mesh(const std::string& path, int resolution,
                           BridgeError& err);

// Face tagging (ROADMAP M1.6). Imports the STEP file, voxelizes at
// `resolution`, and tags the voxels against B-rep face `face_id` as Fixture (if
// `as_fixture`) or Load. Returns the number of voxels tagged. Exposes the
// tag_step_face plumbing the app's selection groups drive (ROADMAP M7.5).
int64_t tag_step_face(const std::string& step_path, int face_id,
                      bool as_fixture, int resolution, BridgeError& err);

// Passive-region masking (ROADMAP M3.7 / M7.6-core D7). Imports the STEP file,
// voxelizes at `resolution`, and sets the design mask of the voxels within
// `depth_voxels` layers of B-rep face `face_id` to `mask_value`, returning the
// number of voxels masked. `mask_value` matches topopt::MaskValue: 0 = Active,
// 1 = FrozenSolid (keep-in), 2 = FrozenVoid (keep-out). This is how the app
// freezes load/anchor faces as an N-voxel passive shell so the optimizer cannot
// remove the surfaces the boundary conditions sit on (MOD-F1 D7). Mirrors
// tag_step_face (stateless: re-imports + re-voxelizes per call). On failure
// (bad mask_value/depth/face_id, or STEP unavailable) returns 0 and sets `err`.
int64_t mask_step_face(const std::string& step_path, int face_id,
                       int mask_value, int depth_voxels, int resolution,
                       BridgeError& err);

// ★ HOW MUCH MATERIAL SURVIVES TO THE LATTICE PASS, PER FACE, BEFORE ANY RUN
// (task 2026-08-12-lattice-page-redesign §0b).
//
// The face card has to state a NUMBER — "at 7 mm this wall hands the lattice
// N mm³" — and it has to do it while the user drags. `mask_step_face` answers for
// ONE face and re-imports + re-voxelizes every call, so a part with nine role
// faces paid nine voxelizations for one drag. This answers for ALL of them in
// ONE, at whatever resolution the caller can afford.
//
// `depths_mm` is parallel to `face_ids` — each face's OWN dragged depth, which is
// the whole point (the depths are no longer one global number). Each is converted
// to voxel layers against the grid this call builds, floored at 1, EXACTLY as
// build_production_loadcase does, so the previewed number and the run's number
// come from the same rule.
//
// Fills `voxels_out` (one count per face, part-solid voxels the protection would
// pin) and `spacing_mm_out` (the grid spacing, so the caller turns counts into
// mm³ without assuming anything). On failure returns false and sets `err`.
struct FaceSlabPreview {
  // in — parallel arrays: each face and the depth ITS primitive was dragged to
  std::vector<int32_t> face_ids;
  std::vector<double> depths_mm;
  // out
  std::vector<int64_t> voxels;   // part-solid voxels the protection would pin
  double spacing_mm = 0.0;       // the grid spacing the counts are in
};
bool face_slab_preview(const std::string& step_path, FaceSlabPreview& io,
                       int resolution, BridgeError& err);

// ---------------------------------------------------------------------------
// minimize_plastic (ROADMAP M5.3) with M7.0a progress + cancellation.
//
// Progress callback: invoked once per completed OC iteration of every rung with
// (ctx, rung_index [0-based], rung_count, iteration [1-based within the rung]),
// exactly the M7.0a MinimizePlasticOptions::progress payload. `ctx` is the
// opaque pointer passed in (the Swift side threads its closure through it). May
// be null (no progress). It must not throw.
using ProgressFn = void (*)(void* ctx, uint64_t rung_index,
                            uint64_t rung_count, int iteration);

// Cancellation: `cancel_flag` (if non-null) is read once per OC iteration; when
// it becomes true the run stops cleanly and `cancelled` is set on the result
// (M7.0a semantics — the terminal rung is rejected, no partial output). The
// pointee must outlive the call. Reading is on the optimizing thread; flip the
// flag from the progress callback (same thread) to cancel mid-run.
struct OptimizeVariant {
  double requested_volume_fraction = 0.0;
  // The printed/count basis #{ρ>0.5}/part_solid the app's savings% is built from
  // (savings = 1 - achieved_volume_fraction). Handoff 104 split the core report into
  // two bases; `achieved_volume_fraction` here carries the PRINTED/count basis (its
  // historical meaning — it feeds savings, which must stay the count basis so it can
  // never disagree with mass), and `printed_fraction` names that basis explicitly.
  double achieved_volume_fraction = 0.0;
  // Handoff 104 (additive): the printed/count basis by its canonical name. Equal to
  // achieved_volume_fraction; carried so consumers can reference it distinctly from
  // the core's optimizer-achieved (continuous) volume_fraction. #{ρ>0.5}/part_solid.
  double printed_fraction = 0.0;
  double mass_grams = 0.0;              // M7.0b
  int32_t support_volume_voxels = 0;   // M7.0b
  int32_t mesh_triangle_count = 0;     // M7.0b variant mesh
  double worst_case_margin = 0.0;
  bool accepted = false;
  bool v3_passes = false;
  // M5.2b min-feature: REPORT-ONLY (DECISIONS 2026-07-06). Carried so the app can
  // surface the same advisory warning the JobReport does; it never gates
  // acceptance (`accepted` is strength-margin only).
  int32_t min_feature_violations = 0;
  std::string min_feature_warning;  // empty when violations == 0
  // M7.8 results screen. The chosen build orientation (VariantReport.orientation,
  // the M4.4 winning unit build direction) for the orientation sheet; the peak
  // stresses (max von Mises / max interlayer tension, MPa) for the stress legend's
  // shared scale and the "Layer shear" readout; and the two margin components
  // (StressMargin.in_plane / .interlayer — worst_case is `worst_case_margin`).
  double orientation_x = 0.0;
  double orientation_y = 0.0;
  double orientation_z = 0.0;
  double max_stress_mpa = 0.0;
  double max_interlayer_tension_mpa = 0.0;
  double in_plane_margin = 0.0;
  double interlayer_margin = 0.0;
  // M7.8 variant-mesh display + stress overlay. `mesh_vertices` is the extracted
  // + cleaned variant isosurface (v.mesh(), flattened xyz, size 3*vertex_count);
  // `mesh_indices` its triangle corners. `von_mises_field` is the M7.0b per-voxel
  // von Mises stress over the printed material, grid-indexed (size
  // grid.voxel_count(), see OptimizeResult grid_* / spacing), MPa — sampled at a
  // mesh vertex to color it. All empty for a cancelled rung.
  std::vector<float> mesh_vertices;
  std::vector<int32_t> mesh_indices;
  std::vector<float> von_mises_field;
  // Per-voxel Cauchy stress tensor (v.stress_tensor_field), grid-indexed and
  // flattened: voxel idx occupies entries [6*idx .. 6*idx+5] in Voigt order
  // [xx, yy, zz, xy, yz, zx] with TRUE shear stresses (tau, not doubled), MPa;
  // size 6*grid.voxel_count() (see OptimizeResult grid_*). The tensor the trusted
  // von_mises_field is derived from, exposed per voxel for load->anchor flux
  // streamlines. Zero on non-printed voxels (companion to von_mises_field);
  // empty for a cancelled rung.
  std::vector<float> stress_tensor_field;
  // M7.disp — the per-node displacement field (v.displacement_field), DOF-ordered
  // and grid-node-indexed: entries [3n, 3n+1, 3n+2] are (ux, uy, uz) of node n in
  // model units (mm). Node n is corner (a,b,c) of the run's grid at global index
  // (c*(grid_ny+1) + b)*(grid_nx+1) + a; size 3*(grid_nx+1)*(grid_ny+1)*(grid_nz+1).
  // Zero on nodes attached only to non-printed voxels (companion to
  // von_mises_field). M7.viz.3's flex animation moves mesh vertices by this;
  // empty for a cancelled rung.
  std::vector<float> displacement_field;
  // ★ LOAD SCENARIOS (core dcd4c31f, his "the scenario selector changes the views"): every scenario's own fields on this
  // design, in report scenarios[] order, flattened so only scalar vectors cross the importer: scenario k's name is
  // scenario_names[k]; its von Mises is the k-th voxel_count slice of scenario_von_mises and its displacement the k-th
  // 3*node_count slice of scenario_displacement (the layouts of the two fields above). Empty without scenarios.
  std::vector<std::string> scenario_names;
  std::vector<float> scenario_von_mises;
  std::vector<float> scenario_displacement;
  // Optimization-history keyframes for playback (M7): the isosurface at snapshots
  // from ~solid to optimized. Flattened so only scalar vectors cross the importer:
  // for keyframe f, its vertices are the `keyframe_vertex_counts[f]` xyz triples of
  // `keyframe_vertices` after the earlier frames' vertices, and its triangle-corner
  // indices (LOCAL to that frame) are the `keyframe_index_counts[f]` entries of
  // `keyframe_indices` after the earlier frames'. Empty when playback is disabled.
  std::vector<float> keyframe_vertices;
  std::vector<int32_t> keyframe_vertex_counts;
  std::vector<int32_t> keyframe_indices;
  std::vector<int32_t> keyframe_index_counts;
  // WHY this rung's verdict is what it is (handoff 2026-08-02-gate-diagnosis-
  // recommendations): the CORE's own report.json "diagnosis" object for this
  // variant, as JSON. The SAME document a LAN run's report.json carries, from the
  // same emitter, so the app decodes one shape whichever front-end ran the job.
  //
  // EMPTY unless the run armed the diagnosis (production does). It EXPLAINS
  // `accepted` / `worst_case_margin` above and can never contradict them — every
  // recommendation inside was priced by gate_margin_effective, the expression the
  // verdict itself came from.
  std::string diagnosis_json;

  // ── WHERE THIS VARIANT'S PLASTIC IS (task 2026-08-03-growth-ladder) ────────
  // On a GROWTH run this is the HEADLINE — "how much plastic did you add, and
  // where" is the whole answer the user unticked "minimize plastic" to get — so
  // it crosses the bridge as data rather than being re-derived in Swift from a
  // fraction. The core's AddedMaterialReport, verbatim.
  //
  // `added_material_evaluated` is false on every REDUCTION run (and every run
  // predating this task), and then every field below is 0 and means nothing.
  bool added_material_evaluated = false;
  int64_t added_printed_voxels = 0;   // printed voxels of this variant, total
  int64_t added_inside_part = 0;      //   ... inside the ORIGINAL part envelope
  int64_t added_outside_part = 0;     //   ... OUTSIDE it: the material GROWN
  int64_t added_part_solid_voxels = 0;  // the part's own solid count (denominator)
  double added_outside_fraction = 0.0;  // outside / printed
  double added_outside_volume_mm3 = 0.0;
  double added_net_volume_mm3 = 0.0;    // printed - part (NEGATIVE if it shrank)
  double added_outside_mass_grams = 0.0;
  double added_net_mass_grams = 0.0;
  // The growth rung asked for more material than the design box could hold, so it
  // ran at "fill the box" instead of at the fraction its line requests. Not a
  // strength verdict and it does not stop the ladder — but the UI must not read
  // the achieved fraction as though the request had been honoured.
  bool growth_target_saturated = false;
};

struct OptimizeResult {
  std::vector<OptimizeVariant> variants;  // every evaluated rung, ladder order
  // The BUILD-ORIENTATION RECEIPT for the recommended (lightest accepted) rung —
  // the SAME JSON document topopt-cli writes to build_orientation.json, produced
  // by the SAME core emitter, so the iPad and a LAN run show the identical
  // ranking through one decoder (handoff 2026-08-01-build-direction-separation).
  // EMPTY unless BridgeLoadCase::build_orientation_report armed it.
  //
  // A RECOMMENDATION. `variants[i].accepted` above is each rung's verdict for the
  // orientation ACTUALLY USED, and nothing in this string can change it.
  std::string build_orientation_json;
  // WHICH LADDER RAN (task 2026-08-03-growth-ladder). false = REDUCTION ("remove
  // as much plastic as possible while holding the required margin", recommending
  // the LIGHTEST rung that passes); true = GROWTH ("add as little plastic as
  // possible to reach the required margin", recommending the SMALLEST ADDITION
  // that passes). The two ladders optimize for opposite things and their variant
  // tables look alike, so the results screen must NAME the mode rather than let
  // the user infer it from the numbers.
  bool growth_ladder = false;
  bool stopped_on_margin = false;
  bool cancelled = false;
  int32_t accepted_count = 0;  // report.variants.size()
  // M7.8: the run's voxel volume (grid.voxel_volume(), mm^3 == spacing^3), so the
  // app can turn a variant's support_volume_voxels count into a cm^3 estimate
  // (voxels * voxel_volume_mm3 / 1000). One grid per run, so it lives here.
  double voxel_volume_mm3 = 0.0;
  // M7.8: the run's voxel grid, so the app can sample a variant's grid-indexed
  // von_mises_field at a mesh vertex position `p`: the voxel is
  // i = floor((p - origin)/spacing) clamped to [0, n), field index
  // (k*grid_ny + j)*grid_nx + i (VoxelGrid::index). One grid per run.
  int32_t grid_nx = 0;
  int32_t grid_ny = 0;
  int32_t grid_nz = 0;
  double grid_origin_x = 0.0;
  double grid_origin_y = 0.0;
  double grid_origin_z = 0.0;
  double spacing = 0.0;  // == cbrt(voxel_volume_mm3); carried explicitly for sampling

  // Handoff 100 — what each declared clearance actually did, so the results
  // screen can state HONESTLY that clearance was applied and to which faces, and
  // flag a region that fell entirely outside the solved grid. Parallel arrays,
  // one entry per applied clearance (in BridgeLoadCase order):
  //   clearance_face_ids[c]        the B-rep face the region came from
  //   clearance_kinds[c]           0 = bolt, 1 = face
  //   clearance_voxels_frozen[c]   voxels the region forbade (set FrozenVoid)
  //   clearance_in_grid[c]         1 iff the region reached the solved grid (0 =
  //                                a silent no-op the UI must SURFACE)
  // Empty when no clearance was declared.
  std::vector<int32_t> clearance_face_ids;
  std::vector<int32_t> clearance_kinds;
  std::vector<int32_t> clearance_voxels_frozen;
  std::vector<uint8_t> clearance_in_grid;
  // ★ E4 (j): clearance_region_ids[c] >= 0 when row c is a Keep clear on a CUT PIECE
  // (its face region; clearance_face_ids[c] is then -1), -1 for a face or a manual one.
  std::vector<int32_t> clearance_region_ids;

  // Handoff 124 — what each declared Face protection actually froze, so the results
  // screen states HONESTLY that preservation was applied and to which faces (the
  // applied-clearances card pattern, opposite polarity). One entry per protection
  // (in BridgeLoadCase order):
  //   protection_face_ids[p]       the B-rep face whose skin was preserved
  //   protection_voxels_frozen[p]  part voxels pinned FrozenSolid behind it
  //   protection_depth_voxels[p]   the depth (layers) used on the run's grid
  //   protection_thinner[p]        1 iff the face's own solid was thinner than the
  //                                depth (froze what exists — no silent over-claim)
  // Empty when no protection was declared.
  std::vector<int32_t> protection_face_ids;
  // ★ Parallel to the above: the REGION this protection was declared on, or -1
  // when it was declared on a face (task 2026-08-14-face-regions). A region is
  // not a face, and reporting a region protection as `face_id: -1` would be a
  // receipt claiming a face that does not exist.
  std::vector<int32_t> protection_region_ids;
  std::vector<int32_t> protection_voxels_frozen;
  std::vector<int32_t> protection_depth_voxels;
  std::vector<uint8_t> protection_thinner;
};

// Progressive results: invoked once per ACCEPTED variant as it completes (before
// the next lighter rung is optimized), so the app can show the first optimized
// variant while the rest still run. `partial` is a ONE-variant OptimizeResult
// carrying that variant + the run's grid metadata; it (and its buffers) are valid
// only for the duration of the call — copy what you need. Runs on the optimizing
// thread. `ctx` is the opaque pointer passed in. May be null (no streaming).
using VariantFn = void (*)(void* ctx, const OptimizeResult* partial);

// Run minimize_plastic on the part at `stl_path`: import (STL), voxelize at
// `resolution`, tag the minimum-x boundary slab as the Fixture/mounting face
// and clamp its nodes, then walk the self-weight volume-fraction ladder using
// `material_name` from `materials_path` and the settings table at `rules_path`.
// This is the M7.7 run seam; the app supplies the tagged grid in later tasks,
// but M7.1 proves the driver + progress path end-to-end. On failure returns an
// empty result and sets `err`.
// `calm_weight` / `calm_length_mm`: the Calm surface (release 27), as BridgeLoadCase's
// plsm_calm_* fields; 0 / 0 is Off, byte-identical to before.
OptimizeResult run_minimize_plastic(const std::string& stl_path,
                                    const std::string& material_name,
                                    const std::string& materials_path,
                                    const std::string& rules_path,
                                    int resolution, ProgressFn progress,
                                    void* ctx, const bool* cancel_flag,
                                    VariantFn variant_fn, void* variant_ctx,
                                    double calm_weight, double calm_length_mm,
                                    BridgeError& err);

// ---------------------------------------------------------------------------
// analyze_selfweight — the re-certification "receipt" (handoff
// 2026-07-26-constrained-smooth). ONE FEA analysis solve on a FIXED design, no
// optimization: the app hands over an EDITED / smoothed mesh and gets back the
// NEW stress / mass / margin / gate verdict for that geometry. The pre-edit
// numbers never come back — the result IS the re-analysed geometry's, tagged as
// such by the caller. This is the seam a smoothing UI calls after Taubin; it does
// NOT yet have a Swift caller (the UI is deferred), but the seam is here so that
// when it lands there is one place, sharing analyze_fixed_design with the CLI and
// the optimizer's own per-rung certification.

// The re-certification result. Scalars the results screen shows, plus the run's
// grid metadata and the re-analysed von Mises / displacement fields (float, same
// layout as OptimizeVariant) so the "smoothed - re-analyzed" stress/flex overlay
// draws the NEW field, never the pre-edit one.
struct AnalyzeResult {
  bool accepted = false;
  // The certification solve did NOT converge (handoff 2026-07-27-nonconvergence-
  // rejection): the re-voxelized field was too ill-conditioned for the production
  // multigrid-CG at the tight cert tolerance. When true EVERY number below is
  // meaningless (the solve never finished) and `accepted` is forced false — this is
  // NOT a genuine "weaker, rejected" verdict, it is "could not certify". The UI must
  // distinguish the two: a non-convergent re-cert shows "couldn't re-certify at this
  // strength — try lower", never a fabricated margin. The re-cert reports this rather
  // than emitting a false receipt (the honesty rule at the solver boundary).
  bool non_convergent = false;
  double margin_worst_case = 0.0;      // the SOLID margin (displayed value)
  // The two components the worst case is the MIN of (report.hpp StressMargin,
  // the locked margin definition). Surfaced for the smoothing page's before/after
  // table, which must show WHICH failure mode moved — a worst case that fell
  // because the interlayer term fell is a different story from one that fell
  // because the in-plane term did.
  double margin_in_plane = 0.0;        // yield / max von Mises
  double margin_interlayer = 0.0;      // (z_knockdown * yield) / interlayer tension
  double margin_effective = 0.0;       // infill-adjusted margin the gate compares
  double margin_required = 0.0;
  double max_stress_mpa = 0.0;
  double max_interlayer_tension_mpa = 0.0;
  double voxel_mass_grams = 0.0;       // re-analysed voxel-count mass
  double mesh_mass_grams = 0.0;        // analysed mesh's surface-enclosed mass (0 if solid)
  int32_t support_volume_voxels = 0;
  int32_t min_feature_violations = 0;  // the melt detector on the re-voxelized geometry
  bool analyzed_mesh = false;          // true iff an edited mesh was re-voxelized (vs solid)
  // Re-analysis runs on the mesh's VOXELIZATION at `resolution`; the analysed and
  // printed geometry differ by up to ~half a voxel (the quantization footnote the
  // provenance tag must disclose).
  int32_t grid_nx = 0, grid_ny = 0, grid_nz = 0;
  double grid_origin_x = 0.0, grid_origin_y = 0.0, grid_origin_z = 0.0;
  double spacing = 0.0;
  double voxel_volume_mm3 = 0.0;
  // The number of voxels the certification actually solved on — the size of the
  // RE-VOXELIZED design, which is not the mesh (H3). Reported so a caller can
  // state the analyzed-vs-printed gap rather than assume it away.
  int64_t solid_voxels = 0;
  std::vector<float> von_mises_field;    // grid-indexed, MPa (0 off the printed set)
  // ★ The per-voxel Cauchy tensor `von_mises_field` is derived from — 6 per voxel,
  // Voigt [xx,yy,zz,xy,yz,zx], TRUE shear, MPa. The ORGANIC tracer's required input.
  std::vector<double> stress_tensor_field;
  std::vector<float> displacement_field; // DOF-ordered (3*node), mm

  // Constrained-smoothing receipt (handoff 2026-07-26-constrained-smooth-ui).
  // Populated only by smooth_and_recertify_selfweight; on the plain analyze path
  // `smoothed` stays false and these are zero. When true, EVERY scalar above
  // describes the SMOOTHED geometry — the pre-smoothing numbers never come back
  // (the honesty rule). The results screen renders the "smoothed · re-analyzed"
  // provenance tag from these, and the quantization footnote from `spacing`.
  bool smoothed = false;
  double smooth_strength = 0.0;          // the strength knob used (0,1]
  int32_t smooth_pairs_requested = 0;
  int32_t smooth_pairs_applied = 0;
  int64_t frozen_vertices = 0;           // vertices held bit-identical (bores/pads)
  int64_t total_vertices = 0;
  double volume_before_mm3 = 0.0;
  double volume_after_mm3 = 0.0;
  double volume_drift_fraction = 0.0;    // |Δ vol| / vol
  double volume_drift_bound = 0.0;       // Taubin's stated transfer-function bound
  int32_t min_feature_baseline = -1;
  bool min_feature_limited = false;      // the constraint stopped smoothing early
  std::string smoothed_mesh_path;        // the exported smoothed STL (task item 5)

  // The BRUSH receipt (handoff 2026-08-02-smoothing-page). All zero / false on the
  // uniform path, so a page that never paints reads exactly as it did before.
  bool brush_weighted = false;           // a per-vertex weight vector was supplied
  int64_t brushed_vertices = 0;          // free vertices the brush could move
  int64_t unbrushed_vertices = 0;        // free vertices left bit-identical
  double max_vertex_weight = 0.0;        // the strongest region strength applied
  // THE H3 DISCLOSURE. The certified object is the RE-VOXELIZATION of the smoothed
  // mesh, not the mesh: the mesh is the 0.5 iso-surface of a grayscale field and
  // the two are NOT identical (PR 274). Both volume fractions are reported so the
  // size of that gap is visible rather than assumed — `mesh_volume_fraction` is the
  // smoothed mesh's own enclosed volume over the grid's bounding volume, and
  // `voxel_volume_fraction` is what the certification actually solved on.
  double mesh_volume_fraction = 0.0;
  double voxel_volume_fraction = 0.0;
};

// Freeze regions for the constrained smoother, supplied by the app as the SAME
// manual-primitive geometry PR 190 already threads through the job schema
// (ManualClearanceGeometry: keep-clear bores, protected/anchor faces). Flattened
// to scalar vectors so the Swift C++ importer builds it member-wise (no nested
// struct vectors), exactly like BridgeLoadCase. Region g is a Bolt when
// kind[g]==0 (a swept cylinder: axis_point + axis_dir, radius, half_length) and a
// Face when kind[g]==1 (a bounded slab: origin + normal, half_u × half_w). Every
// vector is indexed by g; the point/dir triples are 3*g. A vertex within the
// smoother's tolerance of ANY region is FROZEN (bit-identical). Empty => only the
// mount slab is frozen.
struct BridgeFreezeRegions {
  std::vector<int32_t> kind;         // 0 = Bolt (bore), 1 = Face (pad/protect)
  std::vector<double> axis_point;    // 3*g (Bolt)
  std::vector<double> axis_dir;      // 3*g (Bolt)
  std::vector<double> radius_mm;     // g   (Bolt)
  std::vector<double> half_length_mm;// g   (Bolt)
  std::vector<double> origin;        // 3*g (Face)
  std::vector<double> normal;        // 3*g (Face)
  std::vector<double> half_u_mm;     // g   (Face)
  std::vector<double> half_w_mm;     // g   (Face)
};

// Re-certify a FIXED design under self-weight. Imports `model_path` (the geometry
// the fixture/mount is defined on: the minimum-x boundary slab is clamped, exactly
// as run_minimize_plastic), builds the self-weight load case, then runs ONE
// analyze_fixed_design solve and returns the NEW numbers. The design analysed is:
//   * `analyze_mesh_path` empty — the model as a SOLID part; else
//   * `analyze_mesh_path` set   — that mesh (e.g. the smoothed variant) re-voxelized
//     onto the model's grid via voxelize_onto_grid, so the model's clamp still
//     applies. NEVER optimizes. On failure returns an empty result and sets `err`.
AnalyzeResult analyze_selfweight(const std::string& model_path,
                                 const std::string& analyze_mesh_path,
                                 const std::string& material_name,
                                 const std::string& materials_path,
                                 const std::string& rules_path, int resolution,
                                 double margin_stop, BridgeError& err);

// Constrained-smooth `input_mesh_path` then re-certify the RESULT (handoff
// 2026-07-26-constrained-smooth-ui) — the seam a smoothing UI calls after the
// user picks a strength. Taubin-smooths the mesh under `freeze` (plus the mount
// slab, always frozen) with the min-feature hard constraint, writes the smoothed
// mesh to `smoothed_out_path`, then runs analyze_selfweight on THAT — so the
// returned numbers describe the smoothed geometry and share analyze_fixed_design
// with the CLI and the optimizer's own certification. `strength` ∈ (0,1];
// `enforce_min_feature` gates the melt constraint. On failure returns an empty
// result and sets `err`. (Like analyze_selfweight, this has no Swift caller yet —
// the UI is deferred — but the seam and its provenance fields are here so the tag
// has one source of truth when it lands.)
AnalyzeResult smooth_and_recertify_selfweight(
    const std::string& model_path, const std::string& input_mesh_path,
    const std::string& smoothed_out_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, double margin_stop, double strength, bool enforce_min_feature,
    const BridgeFreezeRegions& freeze, BridgeError& err);

// ---------------------------------------------------------------------------
// Optimize under the user's DECLARED load case (ARCHITECTURE §1 mode (a)),
// instead of self-weight. This is the path the app's M7.6 anchors/loads drive so
// the reported margins/stresses reflect the forces the user actually set — not
// the part's own weight.

// The user's declared load case. Laid out with only scalar vectors so the Swift
// C++ importer builds it member-wise (push_back) — no nested struct vectors.
//   * `anchor_face_ids`: the anchor B-rep faces (tagged Fixture + clamped).
//   * Load groups are flattened: group g's face ids are the `load_group_sizes[g]`
//     entries of `load_face_ids` starting at the sum of earlier sizes, and its
//     total force (newtons) is (load_forces[3g], load_forces[3g+1],
//     load_forces[3g+2]). Each group's force is spread as a consistent,
//     distributed traction over its exposed faces (topopt::traction_loads) —
//     never a lumped point force.
//   * `minimize_plastic`: on → the reduction ladder; off → one conservative variant.
//   * `build_dir_*`: the print/build direction (the interlayer-margin orientation).
struct BridgeLoadCase {
  std::vector<int32_t> anchor_face_ids;
  std::vector<int32_t> load_face_ids;
  std::vector<int32_t> load_group_sizes;
  std::vector<double> load_forces;  // 3 per group (fx, fy, fz)

  // ── THE REGION LAYER (task 2026-08-14-face-regions §1) ────────────────────
  //
  // ★ The ON-DEVICE run must see the same selections the LAN job.json carries,
  // or a user who unions and splits and then taps Optimize gets a run that
  // quietly ignores every one of them — a green run that measures nothing.
  //
  // Flat parallel arrays, the same idiom the clearances use, so the POD stays
  // trivially copyable across the language boundary. R regions:
  //
  //   region_ids[R], region_parent_ids[R]
  //   region_add_sizes[R]      -> region_add_faces[sum]
  //   region_remove_sizes[R]   -> region_remove_faces[sum]
  //   region_cut_sizes[R]      -> region_cut_point_xyz[3*sum],
  //                               region_cut_normal_xyz[3*sum],
  //                               region_cut_strict[sum]
  //   region_filter_*[R]       (a value <= 0 / -1 means UNSET)
  //
  // Region NAMES do not cross: they are UI copy, and the core log names a region
  // by its id. Empty arrays => no regions => byte-identical POD to before.
  std::vector<int32_t> region_ids;
  std::vector<int32_t> region_parent_ids;
  std::vector<int32_t> region_add_sizes;
  std::vector<int32_t> region_add_faces;
  std::vector<int32_t> region_remove_sizes;
  std::vector<int32_t> region_remove_faces;
  std::vector<int32_t> region_cut_sizes;
  std::vector<double> region_cut_point_xyz;
  std::vector<double> region_cut_normal_xyz;
  std::vector<uint8_t> region_cut_strict;
  std::vector<double> region_filter_max_area_mm2;
  std::vector<double> region_filter_min_area_mm2;
  std::vector<int32_t> region_filter_min_larger_neighbours;
  std::vector<double> region_filter_larger_ratio;
  std::vector<int32_t> region_filter_kind;  // -1 unset, 0 plane, 1 cylinder, 2 other
  std::vector<double> region_filter_cyl_radius_mm;
  std::vector<double> region_filter_cyl_tol_mm;
  std::vector<int32_t> region_filter_matched_at_author;  // -1 = not recorded

  // Regions tagged FIXTURE, and per load group the regions it also covers
  // (parallel to `load_group_sizes`: one count per group, flattened into
  // `load_region_ids`). An EMPTY `load_group_region_sizes` means "no group names
  // a region", which is the pre-region wire.
  std::vector<int32_t> anchor_region_ids;
  std::vector<int32_t> load_region_ids;
  std::vector<int32_t> load_group_region_sizes;

  // Protections declared on a region, and their per-region depths (mm; <= 0 =>
  // the global `face_protection_depth_mm`).
  std::vector<int32_t> face_protection_region_ids;
  std::vector<double> face_protection_region_depths_mm;
  bool minimize_plastic = true;
  double build_dir_x = 0.0;
  double build_dir_y = 0.0;
  double build_dir_z = 1.0;
  // ── THE BUILD-PLATE NORMAL, SEPARATED (handoff 2026-08-01-build-direction-
  // separation). `build_dir_*` above is the LEGACY field: the core sets the
  // service gravity to its unit negation, so it has always answered "which way
  // is down in service" as much as "which way is up on the plate". Those are
  // different questions. `plate_dir_*` answers ONLY the second one.
  //
  // (0,0,0) — the DEFAULT — means the app declared no plate orientation, and the
  // core applies the documented fallback (build = -gravity), i.e. exactly
  // today's behaviour. Every existing caller keeps its result to the byte.
  double plate_dir_x = 0.0;
  double plate_dir_y = 0.0;
  double plate_dir_z = 0.0;
  // Arm the orientation RANKING (a post-pass on the certification solve that
  // already runs — 0.1-0.4% of it, PR 266). A RECOMMENDATION: it never moves the
  // gate verdict, which is always computed from the orientation actually used.
  // false (the default) => no ranking, byte-identical output.
  bool build_orientation_report = false;
  // M7.params — the user's infill-density override (0–100 %), or < 0 when the user
  // set no override (use the M5.1 recommendation). ADDITIVE + DEFAULTED so this is
  // source-compatible: `run_minimize_plastic_loadcase`'s signature is unchanged
  // (BridgeLoadCase is passed by const ref) and existing callers keep the default.
  // The app captures it from the print-parameters sheet; M7.infill-margin (the
  // ladder knockdown) is what CONSUMES it in the core. That consumption needs a
  // field on the core's MinimizePlasticOptions, which is OUT OF SCOPE for M7.params
  // (a /core/ change M7.infill-margin owns) — so today this value reaches the bridge
  // and stops there. See the M7.params handoff.
  int infill_percent = -1;

  // Width-aware knockdown slicer metadata (handoff 2026-07-27-wall-loops-plumbing +
  // line-width-plumbing). The user's perimeter wall-loop count and the INNER / OUTER
  // wall LINE WIDTHS from the Print Parameters sheet (0 loops = none). The shell+core
  // composite accept gate sizes the solid wall ring around each member as
  // t = outer + (wall_loops - 1)·inner; without these the bridge left the geometry at
  // the POD defaults, so the LAN worker's run_info showed the modelling assumption
  // rather than the user's real settings the moment the width-aware gate is armed.
  // ADDITIVE + DEFAULTED, so a caller that omits them is byte-identical to before AND
  // (because the shipped gate is OFF) to a run that sets them.
  //
  // The line widths are BEAD widths (a slicer setting, ~1.0–1.2× nozzle), NOT the
  // nozzle diameter. `wall_line_width_mm` is the inner loops' width and
  // `wall_line_width_outer_mm` the single outer loop's; a value < 0 means "unset" —
  // inner falls back to the core default (0.45 mm), outer mirrors inner — so both paths
  // collapse to the old t = loops·inner. The CLI job schema's
  // `loads.{wall_loops, wall_line_width_mm, wall_line_width_outer_mm}` are the LAN twins
  // of these fields (asserted equal in JobJSONEquivalenceTests).
  int wall_loops = 0;
  double wall_line_width_mm = -1.0;          // inner; < 0 = core default (0.45 mm)
  double wall_line_width_outer_mm = -1.0;    // outer; < 0 = mirror inner

  // M7.dom-app — the design-domain expansion (the "ADD MATERIAL" feature). When
  // `has_design_box` is true the run voxelizes the part onto a LARGER grid spanning
  // the union of the part and this design box (model-space mm, axis-aligned), and
  // the optimizer may GROW material into the box beyond the import (dom-core's
  // expand_design_domain: imported part → FrozenSolid, kept forever; design box →
  // Active growable region; keep-out boxes → FrozenVoid, left empty). The box may
  // extend BEYOND the part's bounds — that empty space is the grow room.
  //
  // ADDITIVE + DEFAULTED: `has_design_box` defaults false, so an unset box means the
  // fields are ignored and the run is BYTE-IDENTICAL to today (the default no-box
  // path — see MinimizePlasticOptions::design_box). The whole feature is opt-in.
  //
  // Model space matches the voxelizer/mesh frame (mm), the same coordinates the
  // anchors/loads use, so no transform is needed. `min` must be <= `max`
  // componentwise (the app enforces this before the call).
  bool has_design_box = false;
  double design_box_min_x = 0.0, design_box_min_y = 0.0, design_box_min_z = 0.0;
  double design_box_max_x = 0.0, design_box_max_y = 0.0, design_box_max_z = 0.0;
  // Keep-out boxes (model space, mm), flattened as one (x,y,z) triple per box:
  // keep-out box b spans (keep_out_min[3b], keep_out_min[3b+1], keep_out_min[3b+2])
  // to (keep_out_max[3b], …). Only consulted when `has_design_box` is true. A
  // keep-out never carves into the imported part (part voxels stay FrozenSolid).
  std::vector<double> keep_out_min;
  std::vector<double> keep_out_max;

  // Handoff 100 — "Keep clear" clearance regions, flattened POD (one entry per
  // region, so the Swift C++ importer builds it member-wise). The app derives a
  // clearance's exact geometry NOWHERE — it ships only the face id + kind + the
  // editable mm distances, and the bridge/core re-read the bore axis/radius or
  // plane normal from the STEP (design 095 STEP 0c). Region c is:
  //   clearance_face_ids[c]     the B-rep face the region is built from
  //   clearance_kinds[c]        0 = bolt (swept cylinder), 1 = face (bounded slab)
  //   clearance_margin_mm[c]    bolt: keep-out radius = bore_radius + this
  //   clearance_axial_mm[c]     bolt: sweep this far past the bore each side
  //   clearance_slab_mm[c]      face: extrude the outline outward this far
  // Empty (the default) → no clearance → byte-identical to today. Independent of
  // has_design_box: a bolt clearance keeps a hole open on any run.
  std::vector<int32_t> clearance_face_ids;
  std::vector<int32_t> clearance_kinds;
  std::vector<double> clearance_margin_mm;
  std::vector<double> clearance_axial_mm;
  std::vector<double> clearance_slab_mm;
  // ★ E4 (j), ruling 2026-11-07 19:55: a Keep clear on a CUT PIECE names its face region
  // (one of this load case's region_ids) in clearance_region_ids[c], with
  // clearance_face_ids[c] = -1; core clears in front of the piece only (its member
  // faces' own Keep clear, clipped by its cuts). -1 = not a piece. EMPTY when no
  // clearance is on a piece => byte-identical to before E4.
  std::vector<int32_t> clearance_region_ids;

  // Handoff group-editing — MANUAL (user-placed) primitive geometry. The finder
  // OVER-finds and MISSES; the user hand-places a keep-out primitive that has NO
  // B-rep face, so its geometry can NOT be re-read from the STEP and must ship
  // here. `clearance_manual[c] == 1` means region c is manual: for a bolt the
  // axis_point/axis_dir (stride-3 into the *_xyz arrays), radius_mm and half_len_mm
  // are read; for a face the origin/normal (stride-3), half_u_mm and half_w_mm.
  // For an AUTO region (`clearance_manual[c] == 0`, or the arrays empty) these are
  // ignored and the face-id path runs exactly as before. All-empty / all-zero =>
  // byte-identical to today (BAR B4). Same model/voxel frame + mm as the geometry
  // the core re-reads from the STEP.
  std::vector<uint8_t> clearance_manual;         // N  (1 = manual, 0 = auto)
  std::vector<double> clearance_axis_point_xyz;  // 3N (bolt)
  std::vector<double> clearance_axis_dir_xyz;    // 3N (bolt)
  std::vector<double> clearance_radius_mm;       // N  (bolt: bore radius)
  std::vector<double> clearance_half_len_mm;     // N  (bolt: half axial extent)
  std::vector<double> clearance_origin_xyz;      // 3N (face)
  std::vector<double> clearance_normal_xyz;      // 3N (face)
  std::vector<double> clearance_half_u_mm;       // N  (face)
  std::vector<double> clearance_half_w_mm;       // N  (face)

  // Handoff 124 — Face protections (preserve-skin), flattened POD. Each id is a
  // B-rep face whose OWN material the optimizer may not touch: the core freezes the
  // part-solid skin behind it FrozenSolid (footprint-only, never frees void — the
  // opposite polarity of a keep-clear). ONE global depth (mm) governs all of them;
  // `face_protection_depth_mm <= 0` means "use the core default". Empty (the
  // default) → no protection → byte-identical to today. Independent of
  // has_design_box: a protection preserves a face's skin on any run.
  std::vector<int32_t> face_protection_face_ids;
  double face_protection_depth_mm = -1.0;  // <= 0 => core default
  // ★ PER-FACE depths (task 2026-08-12 §0a). Either empty (every protection uses
  // the global depth — the pre-task POD, byte-identical) or parallel to
  // `face_protection_face_ids`. For a face that is BOTH protected and latticed
  // this is the depth the user dragged its lattice primitive to, so the device
  // freezes exactly the slab the lattice will fill. An entry <= 0 => the global.
  std::vector<double> face_protection_depths_mm;

  // ★ CALM SURFACE (release 27): the job's "plsm.calm" on the device. Manual sends
  // strength_pct / 100 as the weight and the bump size in mm (0 = the knot spacing),
  // as core's job parser stores them (job.cpp, plsm_calm_weight / plsm_calm_length_mm).
  // Off (the default): both 0, the run is byte-identical to before.
  double plsm_calm_weight = 0.0;
  double plsm_calm_length_mm = 0.0;
};

// Voxelize the STEP part once, tag the anchor faces Fixture (clamped) and each
// load group's faces Load, assemble the load groups' tractions as the design load
// (ARCHITECTURE §1 mode (a)), and walk the ladder. `minimize_plastic` on → the
// reduction ladder {0.7,0.5,0.3} (save material while staying strong under the
// forces); off → a single conservative variant (mostly-solid, just strong enough
// — "handle the forces, minimal removal"). Degenerate fallbacks that keep a run
// well-posed: with NO load groups the design load falls back to self-weight; with
// NO anchor faces the minimum-x boundary is auto-clamped (mirroring
// run_minimize_plastic). `build_dir_*` (0,0,0) defaults to +Z. Needs OCCT (STEP
// face selection); on a platform without it, sets `err`.
// ---------------------------------------------------------------------------
// ★ LATTICE THE PART, ON DEVICE (maintainer, 2026-08-17: "Can you please make it
// run on the iPad as well. I imagine that the lattice work is much less
// intensive than optimization").
//
// ★ HE IS RIGHT ABOUT THE COST: a lattice run has NO LADDER. It runs a small
// fixed number of certification solves — minutes, not hours — which is exactly
// why `RelatticeRunner` polls instead of streaming. There was never a
// performance reason for it to be LAN-only; there was a PLUMBING reason, and
// this is it.
//
// ★ IT TAKES A JOB DOCUMENT, NOT A PARAMETER LIST, AND THAT IS THE POINT. Every
// other on-device entry point (`run_minimize_plastic_loadcase` above) re-authors
// the load case from a flat `BridgeLoadCase`, which is how a front-end drifts
// from the CLI. This one runs THE SAME job.json the LAN path already builds
// (`RemoteRunner.buildJobJSON`), through core's OWN parser and core's OWN
// `lattice_variant_job`. One document, two executors — so an on-device lattice
// and a worker lattice cannot produce different parts, by construction rather
// than by keeping two mappings in step.
//
// `job_path` is the job.json; `job_dir` is what its relative `model` resolves
// against; `out_dir` receives the meshes and receipts. Accepts modes
// "lattice_part" (lattice the imported part, no optimization) and
// "lattice_variant" (lattice a finished design) — it is the same core entry
// point for both. On failure returns an empty result and sets `err`.
struct LatticeJobResult {
  std::vector<std::string> mesh_paths;   // the latticed file(s)
  std::string report_path;
  std::string lattice_receipt_path;
  long long latticed_voxels = 0;
  double achieved_volume_fraction = 0.0;
  double reproduced_margin_worst_case = 0.0;
  bool graded = false;
  double cell_size_mm = 0.0;
  double rho_min_used = 0.0;
  double rho_max_used = 0.0;
  int analysis_solves = 0;
  double wall_seconds = 0.0;
};

LatticeJobResult run_lattice_job(const std::string& job_path,
                                 const std::string& job_dir,
                                 const std::string& out_dir,
                                 const std::string& materials_path,
                                 const std::string& rules_path,
                                 BridgeError& err);

// ---------------------------------------------------------------------------
// ★ STAGE 7 STEP 15 (the engine half): THE CARVE ON THE IPAD. The same job.json the worker runs
// (`topopt-cli run <job.json> --runs DIR`; modes carve_path, carve_redo, carve_finish, B2), through core's own
// parser and core's own carve_mode_job, so an on-device carve and a worker carve are the same run. Its files go
// under `runs_dir`/<carve.run>/ (run.json, start<seed>/frames.bin and carve.json, ...), exactly as the worker's.
//
// `frame_fn` (may be null): once per frame as it goes to frames.bin, with its numbers and where its record sits
// (read it from start<start_seed>/frames.bin at `offset`, `bytes` long). `round_fn` (may be null): once per
// optimiser round (start_seed, step, round), for progress. Both run on the carving thread, must not throw, and
// the pointer they get lives only for the call. `cancel_flag` (may be null): read once a round (in the round
// callback's turn); when it is true the round under way ends, the run's record says "cancelled", `cancelled` is
// set and NOTHING is thrown (err stays ok). A finish is not cancelled part way (it ends in 1-4 minutes at Fast).
// The solver runs on the performance cores only (carve_performance_threads). On failure returns an empty
// result and sets `err`: its `message` is ONE plain sentence for the screen (release 30, his words 12-12; core
// carve_words.hpp): "The setup changed: run again", "Free space, then run again", else "The carve stopped early".
// The technical reason goes to the bridge's log (and, for a core refusal, stays in bridge_last_refusal()).
struct CarveFrameInfo {
  int32_t start_seed = 0;
  int32_t step = 0;
  int32_t round = 0;
  uint32_t flags = 0;    // frames.bin's: step end 1, grams checked 2, margin checked 4, margin about 8,
                         // first split 16, path end 32, fails 64, breaks 128
  int32_t pieces = 0;
  double share = 0.0;    // its weight, a share of the start's
  double grams = -1.0;   // printed grams (-1 = none)
  double margin = -1.0;  // strength, x the load (-1 = none)
  double seconds = 0.0;  // since the carve began
  uint64_t offset = 0;   // its record in frames.bin
  uint32_t bytes = 0;
};
using CarveFrameFn = void (*)(void* ctx, const CarveFrameInfo* frame);
using CarveRoundFn = void (*)(void* ctx, int32_t start_seed, int32_t step, int32_t round);
struct CarveRunResult {
  std::string run_json;                // <runs_dir>/<carve.run>/run.json
  std::vector<std::string> summaries;  // each start's carve.json that was made
  std::string state;                   // "done", "cancelled" or "failed" (as run.json says)
  bool passes = false;                 // carve_redo / carve_finish: the result passes (B2)
  int32_t failed_starts = 0;
  bool cancelled = false;
  bool resumed = false;                // resume_carve_job carried a stopped run on
  int32_t threads_used = 0;
  double wall_seconds = 0.0;
};
CarveRunResult run_carve_job(const std::string& job_path, const std::string& job_dir,
                             const std::string& runs_dir, const std::string& materials_path,
                             const std::string& rules_path, CarveRoundFn round_fn,
                             CarveFrameFn frame_fn, void* ctx, const bool* cancel_flag,
                             BridgeError& err);
// Carry on the STOPPED run the job names (`carve.run`; carve_run_state "stopped", a carve_path only), with the
// run's own job.json: its finished starts are kept, a start stopped after a step end carries on from it (the
// same step designs as an unbroken run, byte for byte), a start with none runs from its beginning. Any other
// state, or a job whose setup changed since, is refused (err).
CarveRunResult resume_carve_job(const std::string& job_path, const std::string& job_dir,
                                const std::string& runs_dir, const std::string& materials_path,
                                const std::string& rules_path, CarveRoundFn round_fn,
                                CarveFrameFn frame_fn, void* ctx, const bool* cancel_flag,
                                BridgeError& err);
// The performance cores (hw.perflevel0.physicalcpu; else the physical cores; at least 1): the carve's threads.
int32_t carve_performance_threads();
// About how much memory a carve run of this job takes, in GB (2^30 bytes): the measured rule (carve.hpp
// carve_memory_estimate_gb, 12-12) on the job's own grid at its root resolution, the part read from the job's
// folder (no solve). Its starts run one after another, so they do not add. 0 and `err` set when the job does not
// read or its part does not import.
double carve_memory_estimate_gb(const std::string& job_path, BridgeError& err);
// The same rule when only the resolution is known: a cube-shaped grid (resolution^3 cubes). A slim part takes far
// less, a part with a large design box can take more: prefer the job's own figure above.
double carve_memory_estimate_gb_for_resolution(int32_t resolution);
// A run's state from its files alone: "none", "done", "cancelled", "failed" or "stopped" (it was running and
// nothing runs it now; it kept work to carry on from: resume_carve_job). Do not ask about a run this app is
// running now. "" and `err` set only when the folder cannot be read.
std::string carve_run_state(const std::string& runs_dir, const std::string& run, BridgeError& err);

OptimizeResult run_minimize_plastic_loadcase(
    const std::string& step_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, const BridgeLoadCase& load_case, ProgressFn progress,
    void* ctx, const bool* cancel_flag, VariantFn variant_fn, void* variant_ctx,
    BridgeError& err);

// Re-certify a FIXED design under the user's DECLARED LOAD CASE (anchors + tractions),
// the loadcase twin of analyze_selfweight (handoff 2026-07-28-constrained-smooth-ui).
// Builds the grid / BCs / traction through the SAME build_production_loadcase the
// optimizer and the CLI use, so the re-certification runs under the identical load the
// run did. A declared external load is what lets the receipt LOWER a margin when
// smoothing removes load-bearing material (bar S3) — self-weight can only ever raise
// it. `analyze_mesh_path` empty => the model solid; set => that mesh re-voxelized. On
// failure returns an empty result and sets `err`; a certification that cannot converge
// returns `non_convergent = true` with `accepted = false` (never a false receipt).
AnalyzeResult analyze_loadcase(const std::string& model_path,
                               const std::string& analyze_mesh_path,
                               const std::string& material_name,
                               const std::string& materials_path,
                               const std::string& rules_path, int resolution,
                               const BridgeLoadCase& load_case, BridgeError& err);

// Constrained-smooth `input_mesh_path` then re-certify the RESULT under the DECLARED
// LOAD CASE — the seam the smoothing UI calls for a load-bearing part (handoff
// 2026-07-28-constrained-smooth-ui). Taubin-smooths under `freeze` PLUS the anchor and
// load faces of `load_case` (both structural — kept bit-identical so the clamp and the
// traction stay attached) with the min-feature hard constraint, writes the smoothed
// mesh to `smoothed_out_path`, then runs analyze_loadcase on THAT — so the returned
// numbers describe the smoothed geometry and can drop below the gate. `strength` ∈
// (0,1]; `enforce_min_feature` gates the melt constraint. On failure returns an empty
// result and sets `err`.
AnalyzeResult smooth_and_recertify_loadcase(
    const std::string& model_path, const std::string& input_mesh_path,
    const std::string& smoothed_out_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, double strength, bool enforce_min_feature,
    const BridgeLoadCase& load_case, const BridgeFreezeRegions& freeze,
    BridgeError& err);

// ---------------------------------------------------------------------------
// THE BRUSH — per-region smoothing strength (handoff 2026-08-02-smoothing-page).
//
// The maintainer's reason for wanting a smoothing page at all: "smoothing to not
// be on the entire model and only on parts that need it". So strength stops being
// one global knob and becomes a PER-VERTEX weight the page paints.

// One weight per mesh vertex of `input_mesh_path`, in vertex order, each in [0,1]:
// 0 = untouched (returned bit-identical), 1 = the full uniform melt. EMPTY means
// "no brush" and the call is byte-identical to the uniform seam above — that is
// what keeps every shipped caller unchanged. A non-empty vector whose length is
// not the mesh's vertex count is REFUSED (it would weight the wrong vertices).
struct BridgeVertexWeights {
  std::vector<double> weight;
};

// The per-vertex FREEZE MASK the smoother will apply to `mesh_path`, computed from
// EXACTLY the regions `smooth_brush_and_recertify_loadcase` freezes: the load
// case's anchor + load faces, plus every app-supplied bore/pad primitive. The page
// asks for this BEFORE the user paints, so the brush can refuse a frozen vertex at
// the geometry level instead of moving it and putting it back. One predicate, one
// answer — the mask here and the mask inside the smoother come from the same
// `compute_freeze_mask` call on the same resolved `ClearanceGeometry` list.
struct BridgeFreezeMask {
  // `frozen[v] != 0` iff vertex v of the mesh lies within the smoother's tolerance
  // of a freeze region. Size == the mesh's vertex count.
  std::vector<int32_t> frozen;
  int64_t frozen_count = 0;
  int64_t total_vertices = 0;
  // The tolerance actually used (mm) — 0.75 × the analysis grid spacing, the same
  // value the smoother derives — so the page can state it.
  double freeze_tol_mm = 0.0;
};

BridgeFreezeMask smooth_freeze_mask(const std::string& model_path,
                                    const std::string& mesh_path,
                                    int resolution,
                                    const BridgeLoadCase& load_case,
                                    const BridgeFreezeRegions& freeze,
                                    BridgeError& err);

// The brush twin of `smooth_and_recertify_loadcase`. Identical in every respect
// except that each vertex melts by `strength * brush.weight[v]` instead of
// `strength`. An empty `brush` reproduces the uniform call byte for byte.
//
// FROZEN OUTRANKS THE BRUSH: a weight on a vertex the freeze predicates claim is
// discarded inside the smoother, which recomputes the mask itself and tests it
// first. There is no ordering of these arguments that lets a caller melt a bore.
AnalyzeResult smooth_brush_and_recertify_loadcase(
    const std::string& model_path, const std::string& input_mesh_path,
    const std::string& smoothed_out_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, double strength, bool enforce_min_feature,
    const BridgeLoadCase& load_case, const BridgeFreezeRegions& freeze,
    const BridgeVertexWeights& brush, BridgeError& err);

// ---------------------------------------------------------------------------
// THE LIVE BRUSH PREVIEW (task 2026-08-04-variant-volume-fraction-mismatch,
// failure C).
//
// THE DEFECT THIS CLOSES. The smoothing page offered an Original/Smoothed toggle
// that was INERT until a re-certification had run: with a brush region carrying
// 71,752 triangles at strength 0.49, both tabs drew the same geometry and the
// page said "Nothing smoothed yet". The maintainer painted, toggled, saw no
// difference and concluded the brush was broken. It was not — the page was
// offering a comparison it could not make.
//
// This is the SAME smoother (`constrained_taubin_smooth`) under the SAME
// per-vertex weights, with two things deliberately left out so it can run at
// interactive rates:
//
//   * NO model import, NO voxelization, NO load case. The freeze predicates are
//     not re-resolved here; the caller supplies its already-computed freeze mask
//     as weight 0, which the smoother treats on the SAME bit-identical
//     copy-verbatim path as a frozen vertex (see SmoothConstraints::vertex_weight).
//   * NO min-feature constraint. The certified pass may therefore stop EARLIER
//     than this preview — `min_feature_limited` on that receipt says when it did.
//
// So this is the deformation the brush ASKS FOR, and re-certification is what
// APPLIES it under the constraint. The page must say so; a preview presented as
// the certified result would be the same dishonesty one layer down.
struct BridgeSmoothPreview {
  std::vector<float> vertices;   // flattened xyz
  std::vector<int32_t> indices;  // flattened triangle corners
  int64_t total_vertices = 0;
  int64_t moved_vertices = 0;    // vertices whose position actually changed
  double max_displacement_mm = 0.0;
  double seconds = 0.0;
  // ★ THE COST, SPLIT (task 2026-08-08, S1b/S1c). `seconds` is the whole call;
  // these two say where it went. `seconds_import` is the STL re-read — 0 on the
  // in-memory overload, which is the entire point of that overload existing —
  // and `seconds_smooth` is the operator. Reported rather than asserted, so the
  // handoff can state the split from a run instead of quoting PR 299.
  double seconds_import = 0.0;
  double seconds_smooth = 0.0;
};

BridgeSmoothPreview smooth_brush_preview(const std::string& input_mesh_path,
                                         double strength,
                                         const BridgeVertexWeights& brush,
                                         BridgeError& err);

// ★ THE SAME PREVIEW, FROM GEOMETRY THE CALLER ALREADY HAS
// (task 2026-08-08-smoothing-that-works-and-is-usable, S1b).
//
// The path-taking overload above re-imports the variant's STL on EVERY settled
// stroke. On the maintainer's own part that file is 14.4 MB / 164,228 triangles,
// and PR 299 measured the re-import at 93% of the preview's cost against 7% for
// the smoothing it exists to do. The app is holding those exact vertices — it is
// drawing them — so the import is not fetching anything the caller lacks.
//
// `vertices` is flattened xyz (3 per vertex) and `indices` flattened triangle
// corners (3 per triangle), the same layout `BridgeSmoothPreview` returns and the
// same layout `ImportedMesh` carries. Nothing about the smoothing differs: both
// overloads build the same `SmoothConstraints` and call the same operator, so a
// preview taken through either route is bit-identical for the same geometry.
struct BridgeMeshGeometry {
  std::vector<float> vertices;   // flattened xyz
  std::vector<int32_t> indices;  // flattened triangle corners
};

BridgeSmoothPreview smooth_brush_preview_mesh(const BridgeMeshGeometry& mesh,
                                              double strength,
                                              const BridgeVertexWeights& brush,
                                              BridgeError& err);

// ---------------------------------------------------------------------------
// Bridge smoke summary — the M7.1 deliverable "material count + imported-mesh
// triangle count". Loads the materials file and imports the mesh, returning
// both counts in one call so the app's smoke screen and the headless test share
// exactly one code path.
struct SmokeResult {
  int32_t material_count = 0;
  int32_t triangle_count = 0;
  bool watertight = false;
  bool ok = false;
  std::string message;
};
SmokeResult bridge_smoke(const std::string& materials_path,
                         const std::string& mesh_path);

// The core library version string (topopt::version()), a trivial no-argument
// call used as the most basic bridge liveness check.
std::string core_version();

// ★ THE LINKED CORE'S IDENTITY, STATED ONCE (#358, 349053df + 23e6154e). `run_lattice_job`
// runs core's `lattice_variant_job` IN-PROCESS, and core stamps every receipt's
// `fingerprint` / `build_time` from `topopt::build_identity()`, which only the executable that
// owns the binary can state. Unstated, an in-app relattice receipt says "unknown". The app
// states CoreFingerprint.value + .buildTime here before its first bridge run.
// Set-once in core: the same identity again is a no-op; a DIFFERENT one throws (two binaries'
// identities in one process), reported through `err`, never across the bridge.
void state_core_build_identity(const std::string& fingerprint,
                               const std::string& build_time, BridgeError& err);
// The identity core holds now: {fingerprint, build_time} ({"unknown", ""} when unstated).
std::vector<std::string> core_build_identity();

// ★★ THE ONE GUARD'S REASON CHANNEL (maintainer, 2026-10-03: "no core exception ever
// crosses the bridge"). Every exported function runs through one guard in bridge.cpp: a
// core exception becomes the function's invalid/error result, and its reason is kept
// here, per thread, until the next bridge call on that thread returns normally (which
// clears it). Read it right after a call whose result says it could not answer; a
// result type with its own reason field (BridgeError, `reason`, `message`) carries the
// same words. "" = the last call answered.
std::string bridge_last_refusal();
// The guard's own test hook: 0 → "answered"; 1 → a std::exception; 2 → a non-std
// exception. 1 and 2 return "" with the reason in bridge_last_refusal().
std::string bridge_guard_self_test(int kind);
// ★ notes30 (his crash 11-26: the app logged on every render and per strut): how many lines the bridge has
// written to the log this process — the tests' counting sink. A lookup's refusal (a per-type number, a limit, a
// readiness) writes none; a press's refusal (import, run, lay) writes each different one once.
long long bridge_log_line_count();
// RED CONTROL (tests): every refusal written to the log, as before notes30.
void bridge_set_control_log_every_refusal(bool on);
// ★ stage 3, release 27 (tests only): how many displayed meshes this process came from the function, the print
// file's surface (TOPOPT_SURFACE on); and the RED CONTROL that keeps the voxel surface, as before release 27.
long long bridge_display_from_function_count();
void bridge_set_control_display_voxel_surface(bool on);
// ★ Calm surface, release 27 (tests only): the calm weight and the bump size (mm) the last on-device optimize handed
// core's PlsmOptions, on either path.
double bridge_last_plsm_calm_weight();
double bridge_last_plsm_calm_length_mm();

// ---------------------------------------------------------------------------
// Lattice certification limits (lattice mode UI, handoff 2026-07-29-lattice-mode-
// ui). The app's lattice controls MUST be bounded by what the core actually
// certifies, read at RUNTIME — never a number hardcoded in the app — so the UI
// widens automatically the moment core's measurement widens. These accessors
// FORWARD core's own values (topopt::lattice_rho_min/max, lattice_topology_name);
// they add no logic and touch neither the grading law nor the generator.
struct LatticeLimits {
  // The certifiable relative-density band for the queried topology, straight from
  // topopt::lattice_rho_min / lattice_rho_max. Meaningful only when `certifiable`.
  double rho_min = 0.0;
  double rho_max = 0.0;
  // True iff core calls the type LIVE — it carries the homogenized tensor (and thus a
  // band) AND can build it — so a run may lattice + certify it. Octet is the only true
  // value today; the set widens as core's readiness widens, with no app change. A type
  // core certifies but cannot build yet is false here with core's words in `reason`
  // (2026-10-03): its floor would otherwise be octet's placeholder.
  bool certifiable = false;
  // The minimum number of cells that must span a member for the homogenized
  // certification to hold (the scale-separation ceiling: max printable cell =
  // member_width / this). 0.0 == the core does NOT yet expose a certified value
  // (that measurement is landing in a parallel task) — the UI then treats
  // cells-per-member as ADVISORY (a readout, not a hard clamp) and the clamp
  // engages automatically once core returns a positive value here. This is NOT an
  // app-side limit: it is exactly whatever the core reports.
  double min_cells_per_member = 0.0;
  // ★ Core's reason when it gives no numbers (maintainer, 2026-10-03): "" when it
  // does. `certifiable` is true ONLY for a type core calls live — a type whose tensor
  // core holds but cannot build yet gets its readiness words here, never octet's floor.
  std::string reason;
};

// The certifiable limits for a lattice topology named as the job schema names it
// ("octet"). An unknown / not-yet-certified name returns `certifiable == false`
// with a zero band (the UI greys that topology and says why). Never throws.
LatticeLimits lattice_limits(const std::string& topology);

// ★★ THE STRUT DIAMETER, FROM CORE'S MEASURED LAW (task 2026-08-20).
//
// The app had its own closed form — `r = cell * sqrt(rho / K)`, K = 48 — while core
// interpolates `kOctetDia`, a table MEASURED at vpc48 (see
// evidence/2026-07-28-graded-cell-size-phase0/b3_printability.csv). They are not the
// same function, and the gap is not a constant:
//
//     rho    core d(4mm)   app d(4mm)   app/core
//     0.05     0.3632        0.2582       0.71
//     0.20     0.7592        0.5164       0.68
//     0.60     1.5343        0.8944       0.58
//
// So the preview drew every strut 1.4-1.7x thinner than the run builds, and quoted
// those thin numbers in millimetres. This forwards the real law.
//
// Returns 0 for a topology core carries no diameter law for (only octet today), for
// a non-positive cell, or for a non-finite / negative rho — the caller then says it
// has no core number rather than substituting one.
/// Core's dyadic cell-size plan (`plan_cell_sizes`, Swept), flattened.
/// Header then payload: [ok, nx, ny, nz, ox, oy, oz, base_cell_mm, max_level,
/// level per base cell (x fastest, -1 = not latticed)]. Empty ⇒ core refused.
/// The base-cell grid it reports is the ONLY grid the levels are aligned to.
// ★ core's organic cell-size BAND (organic_recommend_band), rows of 5 per include
// region: face_id, depth_mm, extent_short_mm, stress_p50, stress_p99. See bridge.cpp.
std::vector<double> organic_recommend_band(const double* regions, std::size_t region_count,
                                           double min_extrudable_width_mm, double voxel_mm,
                                           double look_cells_across, int steps);

std::vector<double> lattice_cell_size_plan(
    int nx, int ny, int nz, double spacing, double ox, double oy, double oz,
    const std::uint8_t* candidate, std::size_t candidate_count,
    const double* rho, std::size_t rho_count,
    const double* width, std::size_t width_count,
    double min_cell_mm, double max_cell_mm, double min_extrudable_width_mm,
    int cap_radius_voxels, const std::string& topology,
    const double* desired_cell_mm = nullptr, std::size_t desired_count = 0,
    // ★ The floor core CULLS by. 0 keeps its accuracy floor (5). See bridge.cpp.
    double cells_per_member_floor = 0.0);

/// Core's sub-floor retention stress-fraction ceiling (see grading.hpp).
double lattice_subfloor_retention_fraction();

double lattice_strut_diameter_mm(const std::string& topology, double rho,
                                 double cell_size_mm);
/// ★★ CORE'S PRINTABLE FLOOR AT THE JOB'S CAP (reviewer, 2026-10-05, Q3(i)): the smallest cell
/// whose strut prints one `min_extrudable_width_mm` bead at the densest density the job allows —
/// the band top capped by `max_relative_density` (0 = not sent = uncapped), composed as
/// grade_lattice does (core/src/simp/grading.cpp:184-187, 258-260). 2.25 mm at a 0.45 mm bead
/// with the octet's aesthetic cap, 1.173 mm uncapped (Allow quilt on). Live types only: 0 and
/// `bridge_last_refusal()` with core's readiness words otherwise.
double lattice_min_printable_cell_mm(const std::string& topology,
                                     double min_extrudable_width_mm,
                                     double max_relative_density);
/// ★ CORE'S LIGHTEST PRINTABLE DENSITY AT A CELL, UNDER THE JOB'S CAP: core's
/// `lattice_min_density_for_strut` — the band floor when it already prints, the lightest density
/// whose strut is one bead across otherwise, never above min(rho_max, cap) (0 = cap not sent).
/// Negative = no density the job allows prints at this cell. 0 and `bridge_last_refusal()` when
/// core refuses (a type it does not call live, a cap below the band floor, a bad argument).
double lattice_min_density_for_strut(const std::string& topology, double cell_mm,
                                     double min_extrudable_width_mm,
                                     double max_relative_density);
/// ★ CORE'S ONE PRINTS-OPEN RULE (#358 588672f5; ruling 2026-10-10: "the app replaces its two call
/// sites with it through the bridge"): does a bead-wide strut leave a cell of this size at or under
/// core's 0.20 relative density? 1 = open, −1 = not open, 0 = a refusal (a type core does not call
/// live; `bridge_last_refusal()` keeps core's words).
double lattice_prints_open(const std::string& topology, double cell_size_mm, double bead_mm);
/// ★ CORE'S AESTHETIC DENSITY CEILING for a topology (maintainer, 2026-10-02, ruling 5: R12, one
/// definition). The linked core carries it for OCTET only, as the inline
/// `octet_aesthetic_density_ceiling()` (the diameter table's preimage of strut/cell 0.20; core's
/// own test asserts the per-type `lattice_aesthetic_density_ceiling(octet)` equals it exactly).
/// Returns 0 when core has no ceiling for the type ("none measured"). Since the #358 sync this
/// is core's per-type `lattice_aesthetic_density_ceiling(topo)`, which returns exactly the octet
/// number above (the swap moved no bytes) and refuses every unmeasured type, read here as 0.
double lattice_aesthetic_density_ceiling(const std::string& topology);
/// The forward law: the relative density a strut RADIUS produces at a cell (octet
/// only; 0 = no core law, 1 = the radius fills the cell). Core reply 5, 2026-09-20.
double lattice_relative_density(const std::string& topology, double strut_radius_mm,
                                double cell_size_mm);

// ★ notes30 SA1 (Structural Auto, REMOVE.md; structural_auto_bridge.cpp): the strut law TURNED ROUND, over a whole
// stress field (core's strut_size_field): per voxel
// of a Voigt stress tensor field (6 per voxel, core's stress_tensor_field order, MPa) the lightest strut / cell whose law
// margin reaches `target` (the Safety margin he set, x the sizing cushion) — the law the strength check judges a cell by —
// written into the caller's arrays (`ratio_out`, `rho_out`, `short_out`, each tensor_count / 6 long; null skips one).
// `ok` false with core's reason (an unknown type, a type with no law, a bad material) and nothing written.
struct StrutSizeFieldSummary {
  bool ok = false;
  std::string reason;
  std::size_t voxels = 0, loaded = 0, at_floor = 0, short_of_target = 0;
  double rho_floor = 0.0, rho_ceiling = 0.0, ratio_floor = 0.0, ratio_ceiling = 0.0, highest_ratio = 0.0, rho_sum = 0.0;
  double touch = 0.0, open_look = 0.0;   // the type's (lattice_width_bounds), strut / cell
};
StrutSizeFieldSummary lattice_strut_size_field(const std::string& topology, const double* tensor, std::size_t tensor_count,
                                               double build_x, double build_y, double build_z, double yield_mpa,
                                               double z_knockdown, double target, float* ratio_out, float* rho_out,
                                               std::uint8_t* short_out);
// The law's margin at one voxel and density (core's strut_law_margin_at, the check's formula). 0 with a refusal.
double lattice_strut_law_margin(const std::string& topology, double rho, double vm, double pressure, double build_x,
                                double build_y, double build_z, double yield_mpa, double z_knockdown);
// ★ notes30 SA1 end

// ★★ CORE'S LOCAL MEMBER THICKNESS, for the preview (task 2026-08-20).
//
// Core refuses to lattice a member too thin to hold `lattice_cells_per_member_min`
// cells — it stays SOLID (grading.hpp bar L4). The preview had no notion of member
// width at all, so it drew lattice on thin ribs the run leaves solid.
//
// Rather than re-implement the granulometric opening app-side (which is how the app
// ended up with a second strut law), this forwards `topopt::local_member_thickness_mm`
// over a grid built from the caller's own occupancy.
//
// `solid` is one byte per voxel, non-zero = solid, in x-fastest order matching
// nx/ny/nz. Returns one thickness in mm per voxel; +inf means "thicker than the cap
// measured", which callers must treat as clearing any ceiling. Returns EMPTY on a
// size mismatch, a non-positive spacing or cap, or if core throws — the caller then
// says it has no core answer rather than inventing one.
//
// NOTE the grid core takes is CUBIC (one `spacing`). The preview's occupancy is built
// with dims proportional to the extents, so its per-axis spacings agree to rounding;
// the Swift wrapper checks that before calling and refuses otherwise.
std::vector<double> lattice_member_thickness_mm(int nx, int ny, int nz, double spacing,
                                                const std::uint8_t* solid,
                                                std::size_t solid_count,
                                                int cap_radius_voxels);

// ★ WHY CORE LEAVES EACH VOXEL SOLID (release (4), the reviewer's 11-09 20:10Z item 2:
// the Structural thin-wall glow is core's own mask, not an app guess). Forwards
// `topopt::lattice_solid_fallback_reasons` (LatticeTypes' SOLID 7def1f22) over the
// caller's occupancy at ONE cell for the part (Fixed): 0 latticed, 1 too thin for this
// cell, 2 too thin for any cell, 3 strut unprintable at every cell, 4 other, 5 sliver
// latticed, 6 corner joined, 255 not part. Measured on the voxel staircase (no surface).
// EMPTY on a size mismatch, a non-positive spacing / cell / line width, a type core does
// not call live, or a core throw — the caller then draws no glow rather than a guess.
std::vector<std::uint8_t> lattice_solid_fallback_reasons(int nx, int ny, int nz, double spacing,
                                                         const std::uint8_t* solid,
                                                         std::size_t solid_count,
                                                         const std::string& topology,
                                                         double cell_mm, double line_width_mm,
                                                         bool organic);

// The topology names the core certification library covers (can be RUN and
// certified), in the core's own order — the seven cubic topologies today. The UI
// reads this to know which picker entries are certifiable rather than assuming a
// set. Never throws.
// The CELL-SIZE bounds the app's Auto / Fixed / Swept control must respect, both read
// from CORE (handoff 2026-08-01-lattice-cell-size-sweep, bar R6):
//   printability_floor_mm — the SMALLEST cell at which this topology's thinnest
//     certifiable strut still prints at `min_extrudable_width_mm`. It is the lower
//     bound of the cell-size control AND the value core picks in AUTO mode.
//   cells_per_member_floor — N*, the scale-separation floor; the control's upper
//     bound on a member of width W is W / N*.
// `valid` is false for a topology the certification library does not carry, or a
// non-positive width — the UI then states it has no core number rather than guessing.
struct LatticeCellBounds {
  double printability_floor_mm = 0.0;
  double cells_per_member_floor = 0.0;
  bool valid = false;
  // printability_floor_densest_mm — THE OTHER END OF THE SAME LAW (task
  // 2026-08-05-lattice-retention-app-control, S3). `printability_floor_mm` above is
  // core's own floor evaluated at the band's LIGHTEST density: the smallest cell at
  // which even a rho_min lattice still prints. Nothing forces a user to lattice at
  // the lightest density, and core's pre-flight refusals quote the DENSEST-end
  // number instead ("this region admits cells from 1.09 mm"). Using the light floor
  // as a control's lower bound therefore made those refusals name a value the user
  // could not type.
  //
  // Same core function on the same law, evaluated at lattice_rho_max:
  //   floor(w) = w / phi(rho, 1), phi = topopt::octet_strut_diameter_mm.
  // 0 when core carries no strut-diameter law for the topology (only octet today) —
  // the caller then has no densest-end number and says so rather than deriving one.
  double printability_floor_densest_mm = 0.0;
  // percolation_cells_per_member_floor — THE OTHER FLOOR, and the one that decides
  // whether a member can be BUILT at all (task 2026-08-05-lattice-retention-app-
  // control, review P2). `cells_per_member_floor` above is the ACCURACY floor:
  // below it the homogenized tensor stops describing the member and the certificate
  // is out of regime — but the part still prints. This one protects the OBJECT:
  // below it there is no connected strut network and the generator emits debris.
  //
  // A member between them is BUILDABLE AND UNCERTIFIABLE — the regime sub-floor
  // retention exists for. Core's own header says a pipeline that refuses both with
  // one message is collapsing two verdicts that need different answers, and the
  // app's per-region receipt was doing exactly that. 0 ⇒ core states no percolation
  // floor for the topology.
  double percolation_cells_per_member_floor = 0.0;
  // ★ Core's reason when `valid` is false (maintainer, 2026-10-03); "" when valid.
  std::string reason;
};
LatticeCellBounds lattice_cell_bounds(const std::string& topology,
                                      double min_extrudable_width_mm);

// ★ ONE REGION'S DERIVATION, EVALUATED BY CORE (task
// 2026-08-16-per-sector-density-override, §2d/§3).
//
// The per-region density field needs four numbers to be honest about what the
// user is dialling: the cell that region's thickness derives, the LIGHTEST
// density that prints at that cell (the floor of the valid range), the band
// ceiling, and — for whatever the user has typed — the strut it produces and
// whether it still prints.
//
// Every one of them is computed HERE, by the same core functions
// `fill_fit_region_cell` calls in run_job.cpp, in the same order:
//   lattice_derive_cell_for_member → cell = max(extent/N*, min_printable_cell)
//   lattice_min_density_for_strut  → the derived density at that cell
//   octet_strut_diameter_mm        → the strut at the density in force
// so the field's live readout and the run's refusal cannot quote different
// numbers. The app deriving any of this itself is precisely the mistake that
// put its octet law 1.4x off core's (see lattice_cell_bounds above).
//
// `stated_relative_density` <= 0 means AUTO: `relative_density` then equals
// `derived_relative_density` and `prints` is true by construction.
struct LatticeRegionDerivation {
  bool valid = false;          // known topology, positive width and extent
  bool feasible = false;       // a printing AND percolating pair exists at all
  double cell_mm = 0.0;
  double derived_relative_density = 0.0;   // the FLOOR of the valid range
  double rho_max = 0.0;                    // the CEILING of the valid range
  double relative_density = 0.0;           // the one in force
  double strut_mm = 0.0;                   // at the one in force
  double cells_per_member = 0.0;
  bool out_of_regime = false;  // under the ACCURACY floor: buildable, uncertified
  // ★ Whether the density in force PRINTS at this region's cell. False is exactly
  // the condition core refuses the job on (refuse_unprintable_stated_density), so
  // the field can say so before the run rather than after.
  bool prints = false;
  // ★ Core's reason when `valid` is false (maintainer, 2026-10-03); "" when valid.
  std::string reason;
};
// ★ `cells_per_member_floor` — 0 keeps core's ACCURACY floor (5), which is what every
// pre-existing caller gets. Pass the mode's own floor to derive the cell the mode
// actually allows: on an 11 mm wall, 5 gives a 2.20 mm cell and 2 gives 5.50 mm.
// ★ `cell_mm` (item 5, 2026-10-05): > 0 states the cell — the one the preview lays at the
// measured width — and the density, strut and cells-across are core's at that cell; 0 derives
// it as before (max(width / floor, core's printable minimum)).
LatticeRegionDerivation lattice_region_derivation(
    const std::string& topology, double member_width_mm,
    double min_extrudable_width_mm, double stated_relative_density,
    double cells_per_member_floor, double cell_mm,
    // ★ the job's density cap (#358 E1/D1): every floor at min(rho_max, cap); 0 = not sent
    double max_relative_density);

// ★★★ THE ORGANIC LATTICE'S TRACED CENTRELINES, for the preview. See bridge.cpp for
// the flat layout and for why the tensor — not a scalar — is the input that gates this.
// ★ Organic's own (spacing, density, strut) law and its printability floor — see
// bridge.cpp. Organic's strut is NOT an octet's and must never be reported as one.
double organic_strut_diameter_mm(double spacing_mm, double rho);
double organic_spacing_for_mm(double rho, double strut_diameter_mm);
double organic_min_printable_spacing_mm(double rho, double min_extrudable_width_mm);
double organic_default_strut_diameter_mm(double grid_spacing_mm,
                                         double resolution_floor_voxels, double rho_max,
                                         double min_extrudable_width_mm);

std::vector<double> organic_preview_field(
    int nx, int ny, int nz, double spacing, double ox, double oy, double oz,
    const std::uint8_t* candidate, std::size_t candidate_count,
    const double* tensor, std::size_t tensor_count,
    const double* spacing_mm, std::size_t spacing_count,
    double min_extrudable_width_mm,
    double build_x, double build_y, double build_z,
    double overhang_angle_deg, double rho_min, double rho_max,
    double strut_diameter_mm, int grow, double layer_height_mm,
    int anchor_at_boundary,
    // ★ the ties the RUN applies — `OrganicParams::transfer_ties` defaults FALSE
    int transfer_ties, double tie_swirl,
    // ★ the run's per-voxel bead (`op.strut_diameter_field`); null ⇒ the scalar
    const double* bead_mm, std::size_t bead_count,
    int emit_repairs,
    // ★ SYNTHETIC STRESS ON UNLOADED WALLS — CORE'S OWN FUNCTION (brief 2026-09-05,
    // B.5: "the preview bridge ... must call synthesize_focal_stress() on its tensor
    // with the same per-region config, or preview and run disagree on a dead wall").
    // region_id: one int per voxel, 0 = none, else the 1-based include region.
    // synth: rows of 4 doubles [region_id, face_id, foci, soft_mm]. The dead test is
    // the RUN's call, verbatim (0.02 and core's kOrganicSyntheticDeadFloorMPa); the
    // caller supplies no threshold. Nothing runs when region_id_count != n or
    // synth_count < 4.
    const int* region_id, std::size_t region_id_count,
    const double* synth, std::size_t synth_count,
    // ★ THE SEEDING BOOST (his 2026-09-21: "modify the algorithm being used by the beams
    // to create the preview. Add the required seeding boost"). Core's Jobard–Lefer
    // ratios, as multiples of the local separation: where the next seed is offered
    // off an accepted curve, how close two curves may pass, how short a curve may be
    // before it is culled. 0 ⇒ core's own default for that ratio. Preview only.
    double seed_ratio, double test_ratio, double min_length_ratio,
    int fnx, int fny, int fnz, double fspacing,
    double fox, double foy, double foz, double band_mm);

// ★ Core's dead-wall verdict without a trace (ruling C, 2026-09-29): the same call the
// trace makes, returning only the report — see bridge.cpp for the layout.
std::vector<double> organic_synthetic_report(
    int nx, int ny, int nz, double spacing, double ox, double oy, double oz,
    const std::uint8_t* candidate, std::size_t candidate_count,
    const double* tensor, std::size_t tensor_count,
    const int* region_id, std::size_t region_id_count,
    const double* synth, std::size_t synth_count);
// core's own absolute floor under the dead test (kOrganicSyntheticDeadFloorMPa)
double organic_synthetic_dead_floor_mpa();

// Bake a span list (7 doubles each: a, b, r) into the two-channel centreline field —
// see `organic_spans_field` in bridge.cpp for the layout.
std::vector<double> organic_spans_field(const double* spans7, std::size_t span_count,
                                        int fnx, int fny, int fnz, double fspacing,
                                        double fox, double foy, double foz, double band_mm);

std::vector<std::string> lattice_certifiable_topologies();

// The topology names the core GEOMETRY GENERATOR can emit (topopt::
// LatticeGenTopology) — ["octet"] today. Certifiability and generatability are
// INDEPENDENT properties: core certifies seven topologies but can generate
// geometry for only this set, so a picker must read BOTH and never infer one
// from the other. Read directly from core's own enumerator
// (topopt::lattice_gen_topology_names) — no mirrored list remains app-side, so
// core enum growth reaches the picker with zero app changes. Never throws.
std::vector<std::string> lattice_generatable_topologies();

// ★ CORE'S READINESS for a lattice type and its PLAIN WORDS (brief item a; #358
// `lattice_type_readiness` + `lattice_type_readiness_plain`). The two sets are passed in,
// newline-joined, so the app's pure form (tests hand their own sets) and production ask core
// the same question. Returns core's enum as its ordinal: 0 Live, 1 NotGeneratable,
// 2 NotCertifiable, 3 NotEither, 4 UnknownId (the app pins the mapping with core's own sets).
int lattice_type_readiness(const std::string& id, const std::string& generatable_lines,
                           const std::string& certifiable_lines);
// Core's plain line for a readiness ordinal; "" for an ordinal core does not have.
std::string lattice_type_readiness_plain(int readiness);

// ---------------------------------------------------------------------------
// SUB-FLOOR RETENTION: what CORE's job schema accepts, and core's own ceiling
// (task 2026-08-05-lattice-retention-app-control).
//
// WHY THIS IS A RUNTIME PROBE AND NOT AN APP-SIDE CONSTANT. Core's grading schema
// grows one key at a time, and the app is built against whichever core the
// maintainer last built. A mirrored boolean would be right on the day it was
// written and a lie the day after — that is exactly the shape of the design-box
// refusal the app kept asserting for two PRs after core dropped it (see
// LatticeCoreCapability's own scar). So the app ASKS THE PARSER: it hands
// topopt::parse_job a document carrying the key and reads whether the schema
// refused it by name.
//
// A key core does not accept must never be emitted: `reject_unknown_keys` fails
// the WHOLE job, so one unrecognised grading key does not degrade the run — it
// kills it before any work. Never throws; returns false when it cannot tell.
bool grading_schema_accepts(const std::string& key);

// True iff the probe itself is trustworthy on this build — a two-sided control:
// a key core has always accepted must probe TRUE and a nonsense key must probe
// FALSE. When this is false, `grading_schema_accepts` answers false for
// everything (the safe direction) and the UI says the app could not ask.
bool grading_schema_probe_is_reliable();

// The same question about a cell_mode VALUE rather than a grading KEY (task
// 2026-08-07-cell-mode-fit-and-swept-floor). `grading_schema_accepts` cannot answer
// it: "cell_mode" has been an accepted key since the cell-size sweep landed, while
// the set of values it takes has grown since — "fit" arrived with PR 302. A core
// that predates it fails the whole job with `grading "cell_mode" must be …`, which
// is the same fatal-at-validation shape one unknown key has.
//
// Never throws; false when it cannot tell (including when the two-sided control
// above says the probe is not reaching the grading block at all).
bool grading_schema_accepts_cell_mode(const std::string& mode);

// Validate a whole job document against CORE'S OWN SCHEMA (topopt::parse_job).
// Returns "" when core accepts it, else core's diagnostic verbatim.
//
// This is what lets a test assert that the bytes the app's serializer produces are
// bytes THIS core will run, rather than that they contain the keys the test
// expected. The app's job documents have died at schema validation before — every
// re-lattice of a growth variant, in 48 ms, on a key whose value was the wrong
// SHAPE rather than the wrong name. Never throws.
std::string job_schema_error(const std::string& job_json);

// ★ CORE'S FACE-PLANE BASIS FOR A RAW NORMAL, AND ITS VERDICT ON A STATED FRAME (maintainer,
// 2026-10-01, item b). Core derives a face region's in-plane axes with `plane_basis`, which is
// file-local (clearance.cpp's anonymous namespace); the public route that runs it — and core's
// own frame-agreement check, which on a stage job only refuses AFTER the solve — is
// `resolve_clearance_manual`. This calls it as the run does: kind Face, the RAW normal (core
// normalises it), a unit slab, a unit rectangle, and the stated frame (all zero = "derive").
// Returns [valid, frame_conflict, u.x, u.y, u.z, w.x, w.y, w.z]: the derived axes when no frame
// is stated, the stated ones when core accepts them. Never throws.
std::vector<double> core_face_plane_basis(double nx, double ny, double nz,
                                          double fux, double fuy, double fuz,
                                          double fwx, double fwy, double fwz);

// ★★ CORE'S OWNER OF EACH POINT (reviewer, 2026-10-08, approved by the maintainer: "Swap R7's
// owner to core's exported stepped_region_owner through the guarded bridge, with a parity test
// on 68BF7B74"). `job_json` is a whole job document; core's own parser reads it, and its
// `lattice.regions` are resolved into the run's include list exactly as the run resolves them
// (a mirror of the file-local lattice_role_regions_from_job, run_job.cpp:939-1023 at 36f5fdde:
// face and bolt through `resolve_clearance_manual`, zero margins, the region's own depth; a frame
// core refuses is a refusal; an INVALID geometry is skipped where the run skips it, so the ids
// are the run's). `xyz` holds `point_count` points. Returns [include count, owner per point…]:
// each owner a 1-based include id, 0 = inside no include prism. Empty, with the reason in
// `bridge_last_refusal`, when core cannot answer (a "region"-kind include needs the model and the
// run's grid). Never throws.
std::vector<int32_t> stepped_region_owners(const std::string& job_json, const double* xyz,
                                           std::size_t point_count);

// ★★ ONE OUTLINE AS SIMPLE LOOPS (reviewer, 2026-10-10, ruling P4, approved by the maintainer): a face
// region's offset rings, unioned into simple, non-overlapping loops through Clipper2 (vendored, Boost
// licence), because core reads `outline_uv` even-odd, so two overlapping rings read their overlap as
// a HOLE. `uv` holds `point_count` [u, w] points; the k-th of `loop_count` rings takes the next
// `loop_sizes[k]` of them and is a HOLE when `loop_is_hole[k]` is non-zero. Each ring is oriented
// positive; the solid is the union of the outer rings' POSITIVE-winding area (a swallowtail's reversed
// lobe drops out) minus the union of the holes'. Coordinates are rounded to 1/`scale` mm. Returns
// [loop count, then per loop: point count, u0, w0, u1, w1, …]; [0] when nothing is left (every ring
// shrunk away). Empty, with the reason in `bridge_last_refusal`, on a bad argument. Never throws.
std::vector<double> outline_union(const double* uv, std::size_t point_count, const int32_t* loop_sizes,
                                  const int32_t* loop_is_hole, std::size_t loop_count, double scale);

// ★★ THE ONE OUTLINE (reviewer, 2026-10-10, P1/P6, approved by the maintainer): a face region's generated
// polygon, the ONLY outline every reader uses — the wire, the bake, the shader's prism, the side rims and
// the owner query. `uv`/`loop_sizes`/`loop_count`: the raw outline loops, read EVEN-ODD (holes and all, as
// the preview's own sign reads them). `seg`: `seg_count` true-outline edges, 4 doubles each (a.u a.w b.u
// b.w). `strip`: `strip_count` seam strips, 8 doubles each (four corners). `expand_mm` > 0 adds the
// capsule of that radius round every true edge (round joins and ends: the Minkowski sum the preview's
// distance draws); < 0 removes it (a shrink, measured to the true edges only). Arcs are chords within
// `arc_tolerance_mm`, with their vertices ON the arc (inside chords). Coordinates rounded to 1/`scale` mm.
// Returns [loop count, then per loop: point count, u0, w0, …] — simple, non-overlapping loops (outers
// positive, holes negative); [0] when nothing is left. Empty, with `bridge_last_refusal`, on a bad argument.
std::vector<double> outline_polygon(const double* uv, std::size_t point_count, const int32_t* loop_sizes,
                                    std::size_t loop_count, const double* seg, std::size_t seg_count,
                                    const double* strip, std::size_t strip_count, double expand_mm,
                                    double arc_tolerance_mm, double scale);

// Core's OWN default stress-fraction ceiling for sub-floor retention
// (topopt::lattice_subfloor_retention_stress_fraction(), the number
// `grading.subfloor_stress_fraction` overrides). Forwarded so the app can SHOW
// what it would be without ever authoring it — and, critically, so the app can
// tell "the user moved it" from "the user left core's number alone" and omit the
// key in the second case. Never throws.
double lattice_subfloor_stress_fraction_default();

// ── ★ THE DEMAND MIRROR, BRIDGED FROM CORE (amendment bar R15) ─────────────────
// The lattice preview shades struts by "demand". It used to compute that itself, as
// `vonMises / field.peak()` — the PEAK-RELATIVE law, which core no longer uses. The
// preview would therefore draw one lattice while core built another, which is the
// exact drift that has already cost this project a 1.4-1.7x disagreement in the
// strut-diameter law.
//
// So the normalisation is taken from CORE: this calls `grading_demand_fraction`,
// the same inline function `grade_lattice` calls, and derives the denominator the
// same way — the material allowable for STRUCTURAL, or a full-sort percentile of the
// field for AESTHETIC. Nothing about the law is restated in Swift.
//
//   intent 0 = structural, 1 = aesthetic.
//   `allowable_mpa` is yield / margin_stop; used by STRUCTURAL only.
//   `percentile` in (0,1]; used by AESTHETIC only (<= 0 takes core's constant).
//   `utilisation_target` is §3's goal; STRUCTURAL only.
// Returns a 0..1 value per input sample, same length and order. Empty in, empty out.
// POINTER form: Swift passes buffers, not std::vector, so the interop stays trivial.
// `out` must have room for `n` floats.
void grading_demand_fraction_into(const float* von_mises, std::size_t n, int intent,
                                  double allowable_mpa, double percentile,
                                  double utilisation_target, float* out);

// The denominator that field used, so a caller can SHOW it — and so a test can
// compare it against core's receipt to the digit (bar R15).
double grading_demand_reference(const float* von_mises, std::size_t n, int intent,
                                double allowable_mpa, double percentile);

// ── ★ THE AESTHETIC CELLS-PER-MEMBER FLOOR, FORWARDED (never restated) ─────────
// The fixed floor of 5 is an ACCURACY threshold — where the homogenised model's
// transverse-stiffness error crosses a 2.4 % band — not a buildability one. For a
// lattice graded for LOOKS the accuracy it buys is worth exactly as much as the load
// the material carries, so core computes the floor from the measured error curve and
// the voxel's own utilisation (`aesthetic_cells_per_member_floor`, lattice.hpp).
//
// ★ THE APP MUST NOT DERIVE THIS. The strut-diameter law was re-derived in Swift once
// and came out 1.4-1.7x adrift; the same discipline applies here. These forward core's
// own functions so the preview's floor and the run's floor are one number.
//
// `utilisation` is the voxel's demand as a fraction of the allowable. A non-finite or
// non-positive utilisation returns the ACCURACY floor — absence of measurement is not
// permission to relax. `error_budget <= 0` takes core's own default policy.
// Never throws; returns 0 when the topology is unknown.
double lattice_aesthetic_cells_per_member_floor(const std::string& topology,
                                                double utilisation,
                                                double error_budget);

// The lowest the adaptive rule may ever go: 2, because that is the lowest cell count
// MEASURED under the same bending case the accuracy floor uses (+8.5 %). Notably NOT
// the percolation floor of 1.0, whose own declaration warns it was measured axially at
// rho ~= 0.199 and "must not be quoted unconditionally".
double lattice_aesthetic_cells_per_member_hard_floor(const std::string& topology,
                                                     bool boundary_finish_written = false);

// Core's default error budget for the rule above, so the app can SHOW it without
// authoring it.
double lattice_aesthetic_error_budget_default();

// ★ WHAT AN AESTHETIC DENSITY MEANS, IN CORE'S OWN WORDS (`kAestheticDensityMeaning`).
// The app shows this sentence verbatim wherever it offers the aesthetic mode, so what
// the chooser promises and what the receipt promises cannot drift apart. Paraphrasing
// it in Swift would be the same class of duplication as re-deriving the strut law.
std::string lattice_aesthetic_density_meaning();

// ── ★ THE THREE LATTICE ALGORITHMS, FORWARDED (never restated) ─────────────────
// `lattice_algorithm.hpp`'s own enum order: "doubled" (the dyadic ladder, and the
// DEFAULT), "stepped" (one cell per declared region, verbatim, no transition
// handling), "organic" (struts traced along the stress field).
//
// ★ THE APP MUST NOT HOLD ITS OWN LIST. A picker built from a Swift enum drifts the
// moment core gains a fourth; this is core's `lattice_algorithm_names()` verbatim.
std::vector<std::string> lattice_algorithm_names();

// True iff `name` is one core will accept. False for anything else — including "",
// which the JOB treats as "not stated" but a PICKER must never present as a choice.
bool lattice_algorithm_is_known(const std::string& name);

// ★★ WHETHER THE ALGORITHM MAY BE RUN UNDER A STRUCTURAL CLAIM.
//
// `run_job` REFUSES organic + structural: a traced lattice is anisotropic by
// construction and the certification library carries exactly one CUBIC tensor per
// topology, so there is nothing for a structural claim to certify against. The app
// asks core rather than encoding "organic is special" in Swift, so a future
// algorithm with the same property is handled without an app change.
bool lattice_algorithm_allows_structural(const std::string& name);

// ── ★ STAGE 7 STEP 20: A RUN'S FRAMES, LISTED AND MESHED (core carve_frames_read.hpp) ─────────────────────────
// The carve writes every frame to the run's frames.bin as it is made. The app lists them and shows any one, meshed
// at 0.5 by the engine's own marching cubes, so the app shows the surface the engine's read-back shows. A run that is
// still going: list again for the frames written since. Display only: `watertight` is not measured (false).
struct CarveFrameSummary {
  int32_t step = 0;
  int32_t round = 0;
  uint32_t flags = 0;     // core CarveFrameReadFlag bits: 1 step end, 2 grams checked, 4 margin checked,
                          // 8 margin about, 16 first split, 32 path end, 64 fails, 128 breaks
  int32_t pieces = 0;
  double share = 0.0;     // of the start's weight
  double grams = -1.0;    // printed grams (-1 = none)
  double margin = -1.0;   // strength, x the load (-1 = none)
  double seconds = 0.0;   // since the carve began
};
struct CarveFramesListing {
  std::vector<CarveFrameSummary> frames;   // in file order; a frame's index here is its index for carve_frame_mesh
  int32_t nx = 0, ny = 0, nz = 0;
  double spacing = 0.0;                    // mm
};
// Every frame written whole in `frames_path` (a run's frames.bin). On failure: empty, `err` says why.
CarveFramesListing carve_frames_list(const std::string& frames_path, BridgeError& err);
// Frame `index` meshed at 0.5: the frame as shown (`shown`: trimmed under his drawn faces; drawn_parts.stl goes
// with it) or the design. The last few meshes are kept, so stepping back and forth costs nothing. On failure: an
// empty mesh, `err` says why.
ImportedMesh carve_frame_mesh(const std::string& frames_path, int32_t index, bool shown, BridgeError& err);

// ── ★ RELEASE 30, THE LIVE TO SETUP SAMPLE (the screen side): a frame's values, and values meshed by the engine ──
// The sample glides from one real frame to the next (his 12-10: "animate between the engine's real steps, smooth"):
// the app blends two frames' values (and, for the opening pour, grows the first frame out from his plates) and the
// ENGINE meshes the blend at 0.5 with the same marching cubes as carve_frame_mesh, so at a real frame the surface is
// exactly the engine's. Read only: nothing here writes a file or touches a run.
struct CarveFrameField {
  int32_t nx = 0, ny = 0, nz = 0;
  double spacing = 0.0;                 // mm
  double ox = 0.0, oy = 0.0, oz = 0.0;  // the grid's origin, mm
  std::vector<double> values;           // one per cube, cube order i + nx (j + ny k); the frame as shown when `shown`
};
// Frame `index`'s values (CarveFramesReader::values). On failure: empty, `err` says why.
CarveFrameField carve_frame_field(const std::string& frames_path, int32_t index, bool shown, BridgeError& err);
// `count` values on an nx × ny × nz grid meshed at 0.5 by the engine's marching cubes (count must be nx·ny·nz).
// On failure: an empty mesh, `err` says why.
ImportedMesh carve_field_mesh(int32_t nx, int32_t ny, int32_t nz, double spacing, double ox, double oy, double oz,
                              const double* values, int64_t count, BridgeError& err);

}  // namespace topoptbridge
