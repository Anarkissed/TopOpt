#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "topopt/mesh.hpp"

namespace topopt {

// Per-voxel classification stored in the grid.
//   Empty      - outside the solid.
//   Interior   - solid, all six face-neighbours are also solid.
//   Surface    - solid, on the boundary of the solid (at least one face-
//                neighbour is Empty or lies outside the grid).
//   UserTagged - solid, claimed by a later stage. The voxelizer never emits
//                this; it exists so the grid can store a generic user tag per
//                voxel (ROADMAP M1.5: "interior / surface / user-tagged").
//   Load       - solid, on a face the user tagged as a load-application face
//                (ROADMAP M1.6). The voxelizer never emits this.
//   Fixture    - solid, on a face the user tagged as a mounting/fixture face
//                (ROADMAP M1.6). The voxelizer never emits this.
enum class VoxelTag : std::uint8_t {
  Empty = 0,
  Interior = 1,
  Surface = 2,
  UserTagged = 3,
  Load = 4,
  Fixture = 5,
};

// Per-voxel design mask for passive regions (ROADMAP M3.7). This is a SEPARATE
// classification from VoxelTag, stored in its own grid-indexed array, so a
// masked voxel keeps its Interior/Surface/Load/Fixture tag: a frozen voxel may
// also be Load or Fixture.
//   Active      - a free design variable: density is updated by the OC step.
//   FrozenSolid - "keep-in": density pinned to 1 and excluded from the OC update
//                 (the voxel is always full material).
//   FrozenVoid  - "keep-out": density pinned to 0, excluded from the design AND
//                 from the FEA stiffness (the voxel contributes no element).
// Empty voxels are never design variables, so their mask entry is ignored.
enum class MaskValue : std::uint8_t {
  Active = 0,
  FrozenSolid = 1,
  FrozenVoid = 2,
};

// A design mask: one MaskValue per grid voxel (grid-indexed, size voxel_count()).
using DesignMask = std::vector<MaskValue>;

// A dense, axis-aligned voxel grid with cubic voxels (one hex FEA element per
// voxel, ARCHITECTURE.md §4). Voxel (i,j,k) occupies the box
// [origin + (i,j,k)*spacing, origin + (i+1,j+1,k+1)*spacing]; its centre is
// origin + (i+0.5, j+0.5, k+0.5)*spacing. Tags are one byte per voxel in
// x-fastest, then y, then z order.
struct VoxelGrid {
  int nx = 0;
  int ny = 0;
  int nz = 0;
  double spacing = 0.0;  // cubic voxel edge length (model units, mm)
  Vec3 origin;           // grid minimum corner (= mesh bounding-box min)
  std::vector<VoxelTag> tags;

  std::size_t index(int i, int j, int k) const {
    return (static_cast<std::size_t>(k) * static_cast<std::size_t>(ny) +
            static_cast<std::size_t>(j)) *
               static_cast<std::size_t>(nx) +
           static_cast<std::size_t>(i);
  }

  VoxelTag tag(int i, int j, int k) const { return tags[index(i, j, k)]; }
  void set_tag(int i, int j, int k, VoxelTag t) { tags[index(i, j, k)] = t; }

  // A voxel is solid iff it is not Empty (Interior, Surface, or UserTagged).
  bool solid(int i, int j, int k) const {
    return tag(i, j, k) != VoxelTag::Empty;
  }

  std::size_t voxel_count() const { return tags.size(); }
  std::size_t solid_count() const;  // number of non-Empty voxels

  double voxel_volume() const { return spacing * spacing * spacing; }
  double solid_volume() const {
    return static_cast<double>(solid_count()) * voxel_volume();
  }

  Vec3 voxel_center(int i, int j, int k) const {
    return Vec3{origin.x + (static_cast<double>(i) + 0.5) * spacing,
               origin.y + (static_cast<double>(j) + 0.5) * spacing,
               origin.z + (static_cast<double>(k) + 0.5) * spacing};
  }
};

// Voxelize a closed triangle mesh into a solid-filled grid. `resolution` is the
// number of voxels along the mesh's longest bounding-box axis; the other axes
// receive enough cubic voxels of the same edge length to cover the bounding
// box, so voxels are cubic (required by the hex-element FEA, §4). Solid voxels
// are tagged Interior or Surface; voxels outside the solid are Empty.
//
// Inside/outside is decided by a vertical (+Z) signed-crossing (winding) scan
// through each voxel centre, which is robust to a ray grazing an edge shared by
// two same-facing triangles. The mesh is expected to be watertight (the §5
// pipeline voxelizes only after the watertight check); an open mesh yields an
// undefined fill. Throws std::invalid_argument if resolution < 1 or the mesh is
// empty / degenerate (zero-volume bounding box).
VoxelGrid voxelize(const TriangleMesh& mesh, int resolution);

// Voxelize `mesh` onto the SAME grid geometry as `reference` (origin, cubic
// spacing and nx*ny*nz dimensions) rather than a bbox-derived grid. Marks a voxel
// solid iff the mesh encloses that voxel's centre, by the identical +Z winding
// rule voxelize uses — so for identical geometry the two agree voxel-for-voxel.
//
// This is the re-voxelization the standalone re-certification path needs (handoff
// 2026-07-26-constrained-smooth): an EDITED / smoothed variant mesh, re-analysed on
// the exact grid the original run solved on, keeps the run's node-indexed BCs and
// loads valid (same voxel centres). The re-analysis therefore runs on the mesh's
// VOXELIZATION at this resolution, which differs from the printed surface by up to
// ~half a voxel — the quantization gap the "smoothed / re-analyzed" provenance
// discloses. Throws std::invalid_argument if the mesh is empty or `reference` is
// degenerate (non-positive spacing or a zero dimension).
VoxelGrid voxelize_onto_grid(const TriangleMesh& mesh, const VoxelGrid& reference);

// An all-Active design mask sized to `grid` (size grid.voxel_count()): every
// voxel is a free design variable, so the mask-aware SIMP path reproduces the
// unconstrained optimizer. This is the neutral base a caller fills in with
// mask_step_face selections (ROADMAP M3.7).
DesignMask make_active_mask(const VoxelGrid& grid);

// ---------------------------------------------------------------------------
// Design-domain expansion — "add material" beyond the imported part (M7.dom-core).
//
// The M3.7 mask lets the optimizer keep (FrozenSolid) / exclude (FrozenVoid) /
// choose (Active) each voxel, but the Active region has always been a SUBSET of
// the imported part: the optimizer could only REMOVE material from the import.
// This expansion lets it ADD material BEYOND the import — grow ribs, gussets and
// buttresses into empty space along the load path — by voxelizing a larger
// user-defined DESIGN VOLUME and making the space around the part Active.
//
// A DESIGN VOLUME is an axis-aligned box in model space (mm), typically larger
// than the imported part's bounding region. Expanding a part grid over it yields
// a LARGER grid (same voxel lattice/spacing as the part) whose effective mask is:
//   * imported-part voxels          -> FrozenSolid (the guaranteed-kept core: the
//                                      original part is NEVER removed),
//   * caller keep-out box voxels    -> FrozenVoid (the optimizer may not fill
//                                      these; they contribute no FEA element),
//   * the remaining design-volume   -> Active (the NEW material the optimizer can
//     voxels                          grow into),
//   * everything else               -> Empty (outside the design volume and not
//                                      part of the import).
// Running the existing mask-aware SIMP/MMA optimizer over that grid+mask adds
// material in the Active region wherever the load path needs it, on top of the
// frozen imported part.

// An axis-aligned box in model space (mm). `min` must be <= `max` componentwise.
struct DesignBox {
  Vec3 min;
  Vec3 max;
};

// CORE LIST item KEEP: a region of the part kept EXACTLY (the reviewer's ruling of
// 2026-10-25 03:58; item 7's primitive form, model space, mm). A box is its min/max;
// a cylinder is the one inscribed in that box along `axis` (0 = X, 1 = Y, 2 = Z): its
// cross-section must be square (the app's convention).
//
// The ORIENTED form (ruling 2026-10-26 23:48, so tilted holes and slanted faces are
// kept exactly too): `axes` is a right-handed orthonormal frame about `center`. A box
// is center + s*axes[0] + t*axes[1] + q*axes[2] with |s|, |t|, |q| <= half.x, half.y,
// half.z; a cylinder runs along axes[2], radius half.x, |q| <= half.z. `min`/`max`
// then hold its bounding box (a fast reject only) and `axis` is unused.
struct KeepRegion {
  bool cylinder = false;
  Vec3 min{0.0, 0.0, 0.0};
  Vec3 max{0.0, 0.0, 0.0};
  int axis = 2;
  bool oriented = false;
  Vec3 center{0.0, 0.0, 0.0};
  Vec3 axes[3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};
  Vec3 half{0.0, 0.0, 0.0};
  bool contains(const Vec3& p) const {
    if (p.x < min.x || p.x > max.x || p.y < min.y || p.y > max.y || p.z < min.z ||
        p.z > max.z)
      return false;
    if (oriented) {
      const double dx = p.x - center.x, dy = p.y - center.y, dz = p.z - center.z;
      const Vec3& w = axes[2];
      const double q = dx * w.x + dy * w.y + dz * w.z;
      if (q < -half.z || q > half.z) return false;
      if (cylinder) {
        const double rx = dx - q * w.x, ry = dy - q * w.y, rz = dz - q * w.z;
        return rx * rx + ry * ry + rz * rz <= half.x * half.x;
      }
      const double s = dx * axes[0].x + dy * axes[0].y + dz * axes[0].z;
      const double t = dx * axes[1].x + dy * axes[1].y + dz * axes[1].z;
      return s >= -half.x && s <= half.x && t >= -half.y && t <= half.y;
    }
    if (!cylinder) return true;
    const double c[3] = {0.5 * (min.x + max.x), 0.5 * (min.y + max.y), 0.5 * (min.z + max.z)};
    const double q[3] = {p.x, p.y, p.z};
    const double half[3] = {0.5 * (max.x - min.x), 0.5 * (max.y - min.y), 0.5 * (max.z - min.z)};
    const int u = (axis + 1) % 3, w = (axis + 2) % 3;
    const double r = half[u];  // square cross-section: half[w] == half[u]
    const double du = q[u] - c[u], dw = q[w] - c[w];
    return du * du + dw * dw <= r * r;
  }
};

// The expanded design domain built from a part grid and a design box: the larger
// grid, its effective mask, and the integer voxel offset at which the original
// part sits inside the expanded grid (part voxel (i,j,k) is expanded voxel
// (i+offset_i, j+offset_j, k+offset_k); part corner-node (a,b,c) is expanded
// corner-node (a+offset_i, b+offset_j, c+offset_k)).
struct DesignDomain {
  VoxelGrid grid;   // expanded grid (same spacing + lattice as the part)
  DesignMask mask;  // FrozenSolid part / FrozenVoid keep-out / Active new region
  int offset_i = 0;
  int offset_j = 0;
  int offset_k = 0;
};

// Expand `part`'s grid so it also covers `design_box`, and build the effective
// mask (rules above). The expanded grid shares the part's `spacing` and lies on
// the part's voxel lattice (the part's corners map to integer offsets), so its
// origin is `part.origin` shifted DOWN by whole voxels and it spans the union of
// the part's bounding box and `design_box`. A design_box smaller than or inside
// the part still works: the offsets are then 0 and the grid equals the part on
// the axes where no padding is needed. Membership in `design_box` / `keep_out`
// is decided by the VOXEL CENTRE (matching the voxelizer's centre-sampling).
//
// `freeze_part` selects what the imported part becomes in the effective mask:
//   * true  (default, the M7.dom-core "add material" feature): part solid voxels
//     become FrozenSolid — the import is never removed and the optimizer may only
//     GROW new material into the Active design volume.
//   * false (handoff 080, Option 2 "whole-domain optimize"): part solid voxels
//     become Active — the optimizer may REMOVE part material as well as grow into
//     the box, so "minimize plastic + a design box" can genuinely reduce plastic
//     against the part. Their original tags (incl. any Load/Fixture face tag) are
//     preserved either way, so the mask-aware simp path still pins the Load/Fixture
//     BC skin FrozenSolid — only the part's INTERIOR becomes a design variable.
// Keep-out voxels that are not part are tagged Empty (mask FrozenVoid) so they
// carry no FEA element and no self-weight; a keep-out box never carves into the
// part regardless of `freeze_part`. New Active voxels are tagged Interior (solid
// design variables at the caller's volume fraction). With a design_box that
// exactly matches the part's bounding box, no keep-out and freeze_part=true, every
// part voxel is FrozenSolid and every in-box empty voxel is Active — offsets 0.
//
// COARSENING ALIGNMENT (design-box on-device fix): `coarsen_align` is the FLOOR
// alignment; the expanded element dimensions (new_nx/ny/nz) are rounded UP to a
// common power-of-two multiple (>= coarsen_align) by APPENDING voxels on the HIGH
// side of each axis (never the low side). The appended voxels lie beyond
// `design_box` (the pre-alignment grid already reached design_box.max), so they
// are classified Empty exactly like any other out-of-box voxel: no FEA element,
// no self-weight, no design variable — the void-DOF gate removes their DOFs, so
// they add NO physics and do NOT change the solved result. Because only the high
// side grows, `offset_i/j/k` and `origin` are UNCHANGED, so remap_node_to_domain
// stays correct with no adjustment.
//
// The purpose is the geometric-multigrid solver: its hierarchy halves every axis
// per level and REJECTS the hierarchy (falling back to an effectively-hung
// Jacobi-CG on the ~1e-9-contrast design-box system) if it cannot coarsen deep
// enough to bring the coarsest level under its direct-solve DOF cap. A fixed
// multiple of 8 (=2^3) guarantees only 3 halvings, which suffices at res ~64 but
// NOT at res ~128 with a design box: there the coarsest of those 3 levels still
// holds tens of thousands of DOFs, over the cap, so multigrid silently fell back.
// The alignment is therefore COMPUTED (required_coarsen_align, topopt/coarsen.hpp)
// as the smallest power of two >= coarsen_align that makes the padded grid
// coarsenable under the cap. For the small grids that already coarsen at the floor
// the computed align equals the floor, so their dims are byte-identical to the
// pre-fix (fixed-8) behaviour. `coarsen_align <= 1` disables rounding entirely
// (byte-for-byte identical grid); the default is 1 so every existing caller and
// test is unaffected. Throws std::invalid_argument if `coarsen_align < 1`.
DesignDomain expand_design_domain(const VoxelGrid& part,
                                  const DesignBox& design_box,
                                  const std::vector<DesignBox>& keep_out = {},
                                  bool freeze_part = true, int coarsen_align = 1);

// Map a corner-node id of `part`'s node grid to the corresponding corner-node id
// of `domain.grid` (shifted by the domain's voxel offset). Use it to remap
// DirichletBC / NodalLoad node indices from the imported part onto the expanded
// grid. Throws std::invalid_argument if `node` is out of range for `part`.
int remap_node_to_domain(const VoxelGrid& part, const DesignDomain& domain,
                         int node);

// ---------------------------------------------------------------------------
// Marching cubes on a density field + Gate V3 property suite (ROADMAP M3.5).
//
// After the SIMP loop (M3.4) produces a physical density field, M3.5 extracts a
// printable surface (marching cubes at threshold 0.5) and runs the ARCHITECTURE
// §7 V3 property checks on the result. This is the "property checks" pipeline
// stage (§5) that every optimizer output must pass before export.

// Marching cubes over a grid-indexed density field (size grid.voxel_count()),
// samples at voxel centres, background-padded so the surface closes at the grid
// boundary. Thin wrapper over the mesh/ marching_cubes with the grid's geometry.
// Throws std::invalid_argument if density.size() != grid.voxel_count().
TriangleMesh marching_cubes(const VoxelGrid& grid,
                            const std::vector<double>& density, double iso = 0.5);

// ── THE PRINTED MATERIAL AS BODIES (CORE LIST items 41 + 47) ────────────────
//
// A body is a 26-connected component of PRINTED voxels (non-Empty, density > iso:
// the load-path belt's own definition, and the FEA's — hex elements sharing a
// corner node are joined). It CARRIES when it holds a Load or a Fixture voxel; a
// body holding neither is a loose speck. `decidable` is false unless the grid tags
// BOTH a Load and a Fixture voxel (the belt's own condition): on a self-weight run
// there is no declared load to tell a carrying body from a lost one, and every
// caller keeps today's single-largest-shell rule.
struct PrintedBody {
  long long voxels = 0;
  long long load_voxels = 0;
  long long anchor_voxels = 0;
  bool carries() const { return load_voxels > 0 || anchor_voxels > 0; }
};
struct PrintedBodies {
  bool decidable = false;
  // Release 29 (F2): the grid tags at least one Load / Fixture voxel. With no Load
  // voxel and at least one Fixture voxel, the carrying bodies are the ANCHORED ones (a
  // piece is held only when it reaches an anchor).
  bool any_load = false;
  bool any_anchor = false;
  std::vector<int> body_of_voxel;   // grid-indexed body id, -1 where not printed
  std::vector<PrintedBody> bodies;  // in order of each body's lowest voxel index
};
PrintedBodies printed_bodies(const VoxelGrid& grid,
                             const std::vector<double>& density, double iso);
// Release 29 (F2): true when the grid tags no Load voxel, tags at least one Fixture
// voxel, and no printed body holds one: the design reaches no anchor, so nothing of it
// is held ("not held: the part reaches no anchor"). False whenever a Load voxel is
// tagged, and whenever no Fixture voxel is (anchors that are not Fixture-tagged: both
// keep today's rule).
bool printed_bodies_none_held(const PrintedBodies& bodies);

// The shells of a marching-cubes mesh of `grid`'s field (the solve grid's own, or a
// finer resample of it) that the EXPORT keeps: for every carrying body, the largest
// shell that lies on it, and no shell of a speck. A shell is assigned to a body by
// majority over its vertices, each vertex voting for the nearest printed voxel
// centre in the 3x3x3 block around it (exact on the solve grid, where a vertex sits
// on an edge from a printed centre to an empty one). One body's inner cavity and
// any resample fragment are dropped exactly as keep_largest_component drops them.
// `same_as_largest` is true when the kept set is the single largest shell (or the
// field is not decidable), and `mesh` is then keep_largest_component(raw) byte for
// byte, so every one-body part exports exactly what it exported before.
//
// Release 29 (F2): with NO Load voxel in the grid and at least one Fixture voxel (a
// self-weight job), the carrying bodies are the bodies holding a Fixture voxel, each
// kept as above by the vertex vote, and the specks are every other body; the old
// single-largest-shell rule is gone there. When no body holds a Fixture voxel,
// `none_held` is set and `mesh` stays the largest shell, as before, for the callers
// that only read the mesh; the finish check refuses that version (finish_and_recheck:
// "not held: the part reaches no anchor"). With Load voxels, or with no Fixture voxel
// at all, nothing changed.
struct BodyShells {
  TriangleMesh mesh;
  bool same_as_largest = true;
  bool none_held = false;        // release 29 (F2): see above
  int bodies_exported = 0;       // carrying bodies with a shell in `mesh`
  int bodies_without_shell = 0;  // carrying bodies no shell was assigned to
  int specks_dropped = 0;        // bodies holding neither a load nor an anchor
  long long speck_voxels = 0;
};
BodyShells carrying_body_shells(const TriangleMesh& raw, const VoxelGrid& grid,
                                const PrintedBodies& bodies);

// Item 47: the design's bodies that hold Fixture voxels the part AS DRAWN joined to
// a load, but that hold no Load voxel themselves — anchored pieces the design let
// go of. An anchor the part as drawn never joined to a load (a separate anchored
// block) is not counted: the design did not lose it. Both fields must be over the
// same grid. Empty when the grid tags no Load voxel (a self-weight run).
struct LostAnchors {
  std::vector<int> design_bodies;  // ids into `design.bodies`
  long long voxels = 0;            // printed voxels of those bodies
  std::vector<std::size_t> fixture_voxels;  // their Fixture voxels, grid-indexed
};
LostAnchors lost_anchored_pieces(const VoxelGrid& grid, const PrintedBodies& as_drawn,
                                 const PrintedBodies& design);

// CORE LIST item 42, option B (the reviewer's ruling of 2026-10-25 03:58): ONE PIECE.
// The design's carrying bodies that the part AS DRAWN held in one body are joined
// back into one piece: from the largest such body, the cheapest path (26-neighbour
// steps costed 1 / sqrt 2 / sqrt 3) through `allowed` voxels to the nearest other
// body, thickened by `radius` voxels (within `allowed`), repeated until the group is
// one body. The bridge voxels are set to density 1 in `density`. A part drawn as
// separate bodies stays separate; a group no path can join is left as it is (the
// belt and item 47 then judge it). `allowed` is grid-indexed (non-zero = the bridge
// may pass: design space, not a keep-out or Keep Clear).
// Each laid bridge is kept (its path, thickening, the body it joined and the voxels it
// set) so the hold-itself check can thicken it or lift it again.
struct LaidBridge {
  std::vector<std::size_t> path;    // the path's voxels outside the two bodies
  int radius = 0;                   // current thickening, voxels
  std::vector<std::size_t> target;  // the joined (smaller) body's printed voxels
  std::vector<std::pair<std::size_t, double>> laid;  // voxels it set to 1, prior density
};
struct BridgeResult {
  int bridges = 0;                  // paths laid
  long long voxels = 0;             // voxels the bridges set to density 1
  int groups_left_split = 0;        // as-drawn groups no path could join
  std::vector<LaidBridge> laid;     // one per bridge, in laid order
};
BridgeResult bridge_split_bodies(const VoxelGrid& grid, std::vector<double>& density,
                                 double iso, const PrintedBodies& as_drawn,
                                 const std::vector<char>& allowed, int radius);
// Lays `b.path` thickened by `radius` voxels within `allowed` (the path itself always),
// sets `b.radius`, appends what it set to `b.laid`; returns how many voxels it newly
// printed (density from <= iso to 1).
long long lay_bridge(const VoxelGrid& grid, std::vector<double>& density, double iso,
                     const std::vector<char>& allowed, LaidBridge& b, int radius);

// Result of the Gate V3 property suite. `passes` is the conjunction of the four
// ARCHITECTURE §7 V3 gates; the individual fields expose why.
struct V3Report {
  TriangleMesh mesh;         // cleaned isosurface (largest component)
  WatertightReport watertight;  // gate 1: closed + 2-manifold
  int mesh_components_raw = 0;   // components of the raw MC output (pre-cleanup)
  int mesh_components = 0;       // gate 2: components of the cleaned mesh (== 1)
  bool load_fixture_retained = false;  // gate 3: all Load/Fixture voxels rho>=0.9
  double min_load_fixture_density = 1.0;  // min rho over Load/Fixture voxels
  int load_fixture_voxels = 0;            // number of Load/Fixture voxels checked
  // M7.anchor-integrity (FIX 3): the number of NON-largest mesh components that
  // genuinely bound frozen Load/Fixture material — a pinned anchor/hole region
  // the surrounding bulk was stripped away from, which keep_largest_component
  // would otherwise DROP from `mesh` silently. 0 in the healthy case (the frozen
  // region is part of the single main body — the FIX 1 pad keeps it there). When
  // > 0, the cleanup dropped a disconnected frozen region: `mesh` is still the
  // single largest body (so the §7 V3 single-component gate is unchanged), but
  // this count SURFACES the drop so a caller can warn instead of shipping a
  // silently-broken result (diagnosis 064). Not a §7 V3 gate; a diagnostic signal.
  int load_fixture_islands = 0;
  // CORE LIST item 41 — WHAT THE FILE CARRIES. `mesh` above stays the single
  // largest shell (the §7 gate's input, and the shell the lattice path pushes);
  // the exported solid is every carrying body (carrying_body_shells). Stored only
  // when it differs from `mesh`, so a one-body part holds one copy, not two: read
  // it through exported_mesh().
  TriangleMesh export_mesh;
  int bodies_exported = 1;
  int specks_dropped = 0;
  long long speck_voxels = 0;
  // Release 29 (R3): carrying_body_shells' none-held status for this field (Fixture
  // voxels, no Load voxel, no printed body holding a Fixture voxel). The smooth_factor
  // 1 export hands it to FinishBlock::none_held, as the other routes do.
  bool none_held = false;
  const TriangleMesh& exported_mesh() const {
    return export_mesh.triangles.empty() ? mesh : export_mesh;
  }
  int min_feature_violations = 0;  // gate 4: solid voxels not in any 2x2x2 block
  bool passes = false;

  // Gate accessors (each true iff that §7 V3 gate holds).
  bool gate_watertight() const { return watertight.watertight; }
  bool gate_single_component() const {
    return !mesh.triangles.empty() && mesh_components == 1;
  }
  bool gate_load_fixture_retained() const { return load_fixture_retained; }
  bool gate_min_feature() const { return min_feature_violations == 0; }
};

// The minimum retained-density threshold for Load/Fixture voxels (§7 V3: ">=
// 0.9"). A voxel counts as a feature-support voxel when its tag is Load or
// Fixture (M1.6). With no such voxels the retention gate is vacuously satisfied.
constexpr double kV3RetentionThreshold = 0.9;

// Number of solid voxels (density > iso) that are NOT covered by any fully-solid
// 2x2x2 block of voxels — i.e. features thinner than 2 voxels in some direction
// (§7 V3: "Minimum feature size >= 2 voxels"). 0 means every solid voxel sits in
// at least one solid 2x2x2 block. Throws std::invalid_argument on size mismatch.
int min_feature_violations(const VoxelGrid& grid,
                           const std::vector<double>& density, double iso = 0.5);

// Run the full Gate V3 property suite on an optimizer output: extract + clean
// the marching-cubes surface and evaluate all four §7 V3 gates. `iso` is the
// density threshold (0.5 for M3.5). Throws std::invalid_argument if
// density.size() != grid.voxel_count().
V3Report check_v3(const VoxelGrid& grid, const std::vector<double>& density,
                  double iso = 0.5);

// LOCAL MEMBER THICKNESS (mm), per voxel, of the printed set (density > iso), for
// the width-aware knockdown gate (handoff 2026-07-26-width-aware-knockdown). The
// Hildebrand inscribed-sphere thickness: τ(v) = the diameter of the largest sphere
// that fits inside the printed material AND contains v — so every voxel of a rib is
// assigned the rib's full width, including the outer-fibre voxels where bending
// stress peaks (a plain 2·EDT would under-size those and over-credit the walls).
// Computed as a granulometric opening driven by a seeded squared Euclidean distance
// transform: for r = 1,2,… the opening by a radius-r ball keeps v iff some point
// with EDT-to-void >= r lies within r of v; τ(v) = 2·(largest surviving r)·spacing.
//
// ★ `grid_outside_is_void` (reviewer's ruling 11-09 (2)): the grid is the part's bounding
// box with no padding, so for the LATTICE's member width (the cells-per-member floor, where
// "thick" is the unsafe side) a member reaching a grid face is measured to it; a part that
// filled its own grid used to read infinitely thick. False (the default): the outside is
// not void, as the width-aware knockdown and the smoothing policy have always read it.
//
// Void voxels (and non-solid tags) return 0. The radius sweep is capped at
// `cap_radius_voxels` for a BOUNDED cost (bar K6): any voxel still covered at the
// cap is at least that thick and returns +infinity — a "thicker than we measured"
// sentinel that wall_area_fraction() treats as NO wall rescue (the conservative
// direction, bar K4; it also means the thick-region gate is never made LESS
// conservative than today's f^1.5). Cost is O(cap_radius_voxels · voxel_count): one
// seeded EDT per radius level. Throws std::invalid_argument on a size mismatch or a
// non-positive cap.
std::vector<double> local_member_thickness_mm(const VoxelGrid& grid,
                                              const std::vector<double>& density,
                                              double iso, int cap_radius_voxels,
                                              bool grid_outside_is_void = false);

// ★ THE SAME THICKNESS, MEASURED ON THE PART'S REAL SURFACE (reviewer's ruling 11-09,
// the rim coupon's SOLID). On a curved face the voxel staircase above reads its own
// steps as members: a ridge voxel at an arch's apex is one voxel wide by the staircase,
// so it fell back to solid as a ROD, and the steps of the curved top as a COMB of fins.
// Here a printed voxel's ball radius is read from `surface` (the part's own mesh,
// exact signed distance): radius = depth below the surface + half a voxel, which on a
// face lying on voxel boundaries is EXACTLY the staircase's radius (the distance to
// the nearest void centre), so a grid-aligned box reads as before. Void voxels INSIDE
// the surface (a design cut, a clearance) still bound the radius by the staircase, as
// above. The outside of the grid is the surface's outside, so a part that fills its
// own grid is measured too. The granulometry, the cap and the +inf sentinel are the
// ones above. `surface` must be in the grid's frame.
class MeshDistance;
std::vector<double> local_member_thickness_mm(const VoxelGrid& grid,
                                              const std::vector<double>& density,
                                              double iso, int cap_radius_voxels,
                                              const MeshDistance& surface);

// ★ THE LATTICE'S MEMBER WIDTH, WITH CONVEX CORNERS JOINED TO THEIR MEMBER (reviewer's
// ruling 11-09 20:10Z, the rim coupon's SOLID). The inscribed-ball width reads the corner
// of a THICK member as thin: along a 90-degree convex edge the balls of the floor's radius
// r leave a wedge reaching (sqrt 2 - 1) r from them, so every convex edge of every part fell
// back to solid, about 10 mm wide at octet's floor on a 4 mm cell. That residue is not a
// thin member; the cut-cell population in each type's law covers boundary cells.
//
// THE RULE: a voxel under the floor whose residue, measured from the floor-holding
// material outward to the free surface, ends within the REACH is a convex corner of that
// member and JOINS it (its width becomes the floor's). The reach is the further of a
// right-angle edge's residue plus one cell, (sqrt 2 - 1) r + cell, and a three-face
// corner's plus one voxel, (sqrt 3 - 1) r + h. A junction between
// two members does not: there the thin member CONTINUES past that reach (the coupon's
// tongue, 12 mm on), so its root stays thin and solid. "Ends": the largest distance from
// the floor-holding material reachable from the voxel through under-floor material along
// strictly rising distance. A right-angle edge's residue ends at (sqrt 2 - 1) r and a
// three-face corner's at (sqrt 3 - 1) r, both inside the reach. A tip sharper than about
// 75 degrees keeps its point solid, because there the faces really do converge. A stub
// shorter than the reach joins too.
//
// The width is local_member_thickness_mm's: on `surface` when given, else on the voxel
// staircase with the grid's outside void. `floor_mm` <= 0 or `cell_mm` <= 0 disables the
// join (the width alone). Deterministic.
struct CornerJoinStats {
  long long residue_voxels = 0;  // printed, under the floor, within reach of the floor-holding set
  long long joined_voxels = 0;   // of those, joined to their member
  double floor_mm = 0.0, reach_mm = 0.0;
};
std::vector<double> lattice_member_width_mm(const VoxelGrid& grid,
                                            const std::vector<double>& density, double iso,
                                            int cap_radius_voxels, double floor_mm,
                                            double cell_mm,
                                            const MeshDistance* surface = nullptr,
                                            CornerJoinStats* stats = nullptr,
                                            std::vector<char>* joined = nullptr);

// ---------------------------------------------------------------------------
// The CONNECTIVITY BELT (handoff 2026-07-23-gate-honesty-connectivity-rejection).
//
// True iff EVERY Load-tagged voxel of `grid` is reachable from SOME Fixture-tagged
// voxel by a walk over PRINTED voxels of `density` (non-Empty tag AND density >
// iso). False means the design carries no path from the anchor to the load — the
// force has nowhere to go.
//
// WHY THIS EXISTS. A severed design has NO STRESS, and no stress reads as an
// INFINITE margin: the motivating 96³ run measured margin 680.9 on a rung whose
// structure carried nothing, and the acceptance gate certified and exported it as
// variant_038.stl (handoff 131 §evidence). The rung-infeasibility fast-fail
// (simp.hpp rung_infeasible) wins that race whenever the severance is SUSTAINED —
// it needs 5 frozen iterations at >= 100x the starting compliance to fire — but a
// design that breaks LATE and then converges never shows that signature. This is
// the belt for that window: a direct, read-only statement about the geometry, so
// "no stress" can never again be read as "safe".
//
// ADJACENCY is 26-connectivity (any two voxels differing by at most 1 on each
// axis), which is exactly the FE model's own load transmission: two hex8 elements
// that touch at a single CORNER still share that node and still pass force through
// it. Restricting to face adjacency would reject designs the very FEA that
// produced the margin considers connected — a false alarm against our own physics.
// The belt's job is to catch TOTAL severance, not to grade how good a connection
// is (min-feature and the V3 suite already speak to thinness).
//
// VACUOUSLY TRUE when the grid has no Load voxels or no Fixture voxels: there is
// no load path to certify (a self-weight run tags no Load faces at all), and this
// function reports connectivity — it never invents a verdict it cannot measure.
// A Load voxel that is not itself printed is unreachable by construction, hence
// false: the load face has been carved away.
//
// Deterministic (a reachable-set membership test — no traversal order affects the
// answer) and READ-ONLY on `density`. O(voxel_count) — free next to a stress solve.
// Throws std::invalid_argument if density.size() != grid.voxel_count().
// `connectivity` (Install 3, the strength check's settings): which neighbours count as joined: 26 (faces, edges and
// corners: the default, every caller before it), 18 (faces and edges) or 6 (faces only).
bool load_path_connected(const VoxelGrid& grid,
                         const std::vector<double>& density, double iso = 0.5,
                         int connectivity = 26);

// The BELT'S OWN WALK, reported rather than reduced to a bool (task
// 2026-08-03-preflight-feasibility-and-divergence). `load_path_connected` above is
// a one-line wrapper over this — there is ONE flood fill in the project and this is
// it. The extra fields exist because a REFUSAL has to be actionable: "infeasible"
// is not a message, so the caller needs to be able to say how many load voxels
// could not be reached and how narrow the surviving path is.
struct LoadPathWalk {
  // False when the belt is VACUOUS — the grid has no Load voxels or no Fixture
  // voxels, so there is no load path to decide. `connected` is then true (the
  // belt never invents a verdict it cannot measure) and every count below is a
  // plain fact about the grid rather than a judgement.
  bool decidable = false;
  bool connected = true;  // the belt's verdict (== load_path_connected)
  std::size_t load_voxels = 0;      // Load-tagged
  std::size_t anchor_voxels = 0;    // Fixture-tagged
  std::size_t load_voxels_printed = 0;    // ... and above `iso`
  std::size_t anchor_voxels_printed = 0;  // ... and above `iso`
  std::size_t printed_voxels = 0;   // the walkable set
  std::size_t reached_voxels = 0;   // reached from the printed anchors
  std::size_t reached_load_voxels = 0;
  std::size_t unreached_load_voxels = 0;  // load_voxels - reached_load_voxels
  // MARGINALITY — INFORMATION, NEVER A REFUSAL. `geodesic_levels` is the BFS
  // distance (in 26-connected steps) from the anchor set to the NEAREST reached
  // Load voxel. `narrowest_separator_voxels` is the smallest BFS LEVEL SET
  // strictly between the two (level 1 .. geodesic_levels-1), which is a genuine
  // SEPARATOR — a path can only advance one level per step, so deleting that
  // level disconnects the anchor from the load. It is therefore an UPPER BOUND on
  // the true minimum cut, not the cut itself; it says "the path is at most this
  // wide somewhere", which is exactly the honest form of a narrowness warning.
  // Both are -1 when the walk did not reach a Load voxel, and
  // `narrowest_separator_voxels` is additionally -1 when the load is adjacent to
  // the anchor (geodesic_levels <= 1: there is no intermediate level to measure).
  int geodesic_levels = -1;
  int narrowest_separator_voxels = -1;
  int narrowest_separator_level = -1;
  // The separator's area at this grid's spacing: voxels * spacing^2 (mm^2), or
  // -1 alongside a -1 separator.
  double narrowest_separator_mm2 = -1.0;
};

// Walk the belt over `density` and REPORT it. Same set, same 26-connected
// adjacency, same vacuity rule and same verdict as `load_path_connected` — this
// is the function that computes it. Breadth-first (so the level sets the
// marginality fields need exist); the reachable SET, and therefore the verdict, is
// independent of traversal order, so the walk stays deterministic.
// O(voxel_count). Throws std::invalid_argument on a size mismatch.
LoadPathWalk walk_load_path(const VoxelGrid& grid,
                            const std::vector<double>& density, double iso = 0.5,
                            int connectivity = 26);

}  // namespace topopt
