// fine_finish.hpp -- THE FINISH ON THE PICK, the geometry (stage 7 step 12; docs/design/to-rebuild/stages/
// stage-7-app-plan.md, row 12, and the Finish section). The engine rewrite of the Python finish of 12-05..12-08
// (agent-scratch s7/finish: sm_walls2.py WL1 with sm_lib.py and sm_zone2.py, tube_reskin.py with tube_lib.py, and
// test (a)'s round_box4.py), which is the reference for every number here. Pure geometry on a fine grid: no job,
// no solve, no file. The carve's finish (carve_finish_job, to_carve_finish.inc) feeds it the step's shipped file
// and the job's own kept cubes, allowed cubes, keep-outs and Keep clears, and checks every file it makes.
//
// The fine grid is a quarter of a solve cube (h / 4, about 0.53 mm at Fast on the motor mount), laid over the solve
// grid's own cubes (each solve cube is 4 x 4 x 4 fine cells), around the file with two solve cubes to spare. Every
// map is a signed distance in mm, NEGATIVE INSIDE (the material, or the zone). A fine cell (i, j, k) has its centre at
// o + (i, j, k) s.
//
// For ANY imported model: nothing is placed by hand; every rule reads the job's own cubes, boxes and Keep clears.
// The lengths the reference used are kept as it stated them (its own constants, kFinish* below), so the port can
// be held to its numbers; the one new length, the Rounded edges radius, is a share of the design box (round_box_mm).
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "topopt/mesh.hpp"
#include "topopt/voxel.hpp"

namespace topopt {
namespace fine {

// ── The reference's own lengths (mm), as the Python stated them ───────────────────────────────────────────────
inline constexpr int kUp = 4;                     // fine cells per solve cube along each axis (sm_lib.UP)
inline constexpr double kRimMm = 2.5;             // the cut's rims are rounded at this radius (sm_walls2 RR)
inline constexpr double kL1CloseMm = 2.0;         // L1: the closing (clay_pass RC)
inline constexpr double kL1SigmaMm = 3.5;         // L1: the Gaussian (SIG)
inline constexpr double kL1GuardMm = 0.4;         // L1: the guard (DELTA)
inline constexpr double kKeptBlendMm = 1.5;       // kept cubes restored from the file, blended over this
inline constexpr double kShiftOffMm = 2.0;        // the even shift is off within this of a kept cube ...
inline constexpr double kShiftFullMm = 6.0;       // ... and full from this
inline constexpr double kBoxBlendMm = 1.5;        // the design box planes as shipped, blended over this
// STAGE 7 FIX (2), 12-10: the even shift is searched within +-this many fine cells (the bisection's bounds; the exact
// distance reaches as far). The Python's 3.0 mm was stated at its 2.1 mm cube (5.7 fine cells), here rounded up to whole
// cells so it is the same share of every part's cube: a fixed 3 mm was short on the bracket's 2.19 mm cube (its 50 mm
// box's wall cut stopped on -3.0000 mm, 0.5 % of the printed proxy short).
inline constexpr double kShiftSearchCells = 6.0;
// STAGE 7 STEP 12 FIX: the mesher draws a sharp crease that the grid does not follow as a saw-tooth one cell deep.
// Where the wall cut meets the zone's wall the crease is rounded at kCreaseCells fine cells (half a cube), and the
// last pass's map is softened at kSoftenCells fine cells before it is meshed (fine_finish_internal.hpp, soften: twice
// a Gaussian less a Gaussian of 1.41 x it): a flat face stays where it is, a curved one all but stays, a crease gets a
// round about a cell wide and a wiggle a cell or two long goes.
inline constexpr double kCreaseCells = 2.0;
inline constexpr double kSoftenCells = 1.0;
// STAGE 7 STEP 12B: next to his anchors the softening's thinning is taken back (fine_finish_internal.hpp,
// hold_near_anchors; what it added stays): in full within kHoldFullCubes solve cubes of an anchor (Fixture) cube,
// blended out over kHoldRampCubes more, through a Gaussian of kHoldSoftenCells fine cells (the hard map's steps stay
// soft).
inline constexpr double kHoldFullCubes = 1.0;
inline constexpr double kHoldRampCubes = 1.0;
inline constexpr double kHoldSoftenCells = 0.5;
// STAGE 7 STEP 12B FIX (TOSolver 12-12, "the nub must not ship"): what the hold takes back is measured against the
// hard map OPENED by a box of kHoldOpenCells fine cells (open_solid), so a tooth of the hard map narrower than that,
// which the softening rightly took off, is not put back as a nub; its broad thinning, a staircase's steps and the
// convex edges stay held.
inline constexpr int kHoldOpenCells = 2;

// ── The grid ────────────────────────────────────────────────────────────────────────────────────────────────────
struct Grid {
  int nx = 0, ny = 0, nz = 0;  // fine cells
  double s = 0.0;              // the fine spacing (h / kUp)
  Vec3 o{};                    // the centre of fine cell (0, 0, 0)
  // The solve grid it is laid over.
  double h = 0.0;              // the solve cube
  Vec3 co{};                   // the solve grid's corner (VoxelGrid::origin)
  int cn[3] = {0, 0, 0};       // the solve grid's cubes
  int c0[3] = {0, 0, 0};       // the solve cubes this grid covers: [c0, c0 + n / kUp) (may reach past the solve grid)
  std::size_t size() const { return static_cast<std::size_t>(nx) * ny * nz; }
  std::size_t at(int i, int j, int k) const {
    return (static_cast<std::size_t>(k) * ny + j) * nx + i;
  }
  double x(int i) const { return o.x + i * s; }
  double y(int j) const { return o.y + j * s; }
  double z(int k) const { return o.z + k * s; }
};
using Field = std::vector<float>;
using Mask = std::vector<char>;

// The fine grid around `file` (its bounding box, two solve cubes to spare), laid over `sg`'s cubes (sm_lib.setup).
// `cover` (sg-indexed), when given, is held inside too: the finish passes the kept cubes, so a kept part the step's
// file lost is still on the grid to be put back.
Grid grid_around(const TriangleMesh& file, const VoxelGrid& sg, const std::vector<char>* cover = nullptr);
// A solve-grid mask (sg-indexed) repeated onto the fine grid; a cube past the solve grid reads `fill` (sm_lib.up).
Mask up(const Grid& G, const std::vector<char>& coarse, bool fill);

// Threads for every fine pass (deterministic whatever the count: each cell is written by one task, and every sum is
// taken per layer and added in layer order). <= 0: the machine's cores, at most 8.
void set_threads(int n);

// ── Distances ───────────────────────────────────────────────────────────────────────────────────────────────────
// The exact signed distance of a closed mesh at every fine cell (sm_lib.phi0 / mesh_sdf): inside by the engine's own
// +Z winding rule (voxelize_onto_grid, the check's rule), the distance exact inside, and outside within the shift's
// reach (kShiftSearchCells and two cells) of the surface; further out, the distance to the exact nearest surface point of
// the nearest cell within two cells of it (a feature transform). The Python's open3d query is exact everywhere.
Field mesh_sdf(const TriangleMesh& m, const Grid& G);
// The signed distance of a cell set (sm_lib.sdf): (edt(~m) - edt(m)) s, the zero half a cell off the cell faces.
Field mask_sdf(const Mask& m, const Grid& G);
// The exact Euclidean distance (in cells) from each cell where `m` is true to the nearest cell where it is false
// (scipy's distance_transform_edt); 0 where it is false.
std::vector<float> edt(const Mask& m, const Grid& G);
// A Gaussian of `sigma` cells (edges repeated, truncated at 4 sigma: scipy's gaussian_filter, mode "nearest"),
// derivative order per axis (x, y, z) 0, 1 or 2.
Field gaussian(const Field& f, const Grid& G, double sigma, int ox = 0, int oy = 0, int oz = 0);
// A map's solid (phi < 0) OPENED by a box `cells` fine cells on a side: whatever of the solid no such box lying wholly
// inside it reaches is taken off, so a tooth or a ridge narrower than the box goes, while a flat face, a staircase's
// step and a convex corner stay exactly where they are (grey-scale: the largest value over the box, the solid eroded,
// then the smallest over the box mirrored, dilated back; edges repeated). Never adds to the solid: the result is >= phi.
// `cells` 1 or less: phi as it is.
Field open_solid(const Field& phi, const Grid& G, int cells);
// How many cells past a cell `gaussian` reads along each axis (scipy's truncate 4: int(4 sigma + 0.5)).
int gaussian_reach(double sigma);
// STAGE 7 STEP 12B, ITS MEMORY (TOSurface 12-13, 362's ruling): the hold's weight is kept only where it is under 1,
// next to his anchors. The fine grid is cut into tiles of kHoldTile cells a side; a tile with any weight under 1 keeps
// all of its weights, every other tile reads 1. The numbers are the whole-grid map's to the bit (each tile's distances
// come from a box reaching past it farther than any weight under 1 looks), at the memory of the anchors' tiles only
// (the whole-grid map and its distance transform were a full fine map each: the motor mount's finish at 96 peaked at
// 3.99 GiB against release 30's 3.52).
inline constexpr int kHoldTile = 32;
struct HoldWeight {
  int tn[3] = {0, 0, 0};    // tiles along x, y, z
  std::vector<int> slot;    // per tile (x fastest): -1, every weight 1; else where its weights start in `w`
  std::vector<float> w;     // each kept tile's weights, its cells clipped to the grid, x fastest
  bool any() const { return !w.empty(); }
};
// The weight from his anchor (Fixture) cubes (sg-indexed, as up() reads them): 0 within kHoldFullCubes solve cubes of
// one, rising to 1 over kHoldRampCubes more.
HoldWeight hold_weight(const Grid& G, const std::vector<char>& fixture_c);
// The same from a whole-grid map (tests): the tiles with any weight under 1 keep theirs.
HoldWeight hold_weight_from(const Grid& G, const std::vector<float>& w);
// Trilinear sample at fine-cell coordinates (i, j, k as reals), edges repeated (map_coordinates order 1 "nearest").
double sample(const Field& f, const Grid& G, double fi, double fj, double fk);
// The volume (mm^3) of {phi < 0}, a cell cut by the surface counted by its share (sm_lib.vol).
double volume(const Field& phi, const Grid& G);
// The round intersection of two maps, radius r (sm_lib.round_max; hg_sdf fOpIntersectionRound).
inline double round_max(double a, double b, double r) {
  const double m = a > b ? a : b;
  const double ra = r + a > 0.0 ? r + a : 0.0, rb = r + b > 0.0 ? r + b : 0.0;
  return (m < -r ? m : -r) + std::sqrt(ra * ra + rb * rb);
}

// ── The mesher, the mesher's own neighbours, and the shape's topology ──────────────────────────────────────────────
// Marching tetrahedra on the Kuhn split of each fine cell (sm_lib.mesh): one closed 2-manifold skin of {phi < 0},
// welded, wound outward (positive volume). The grid's border reads as outside.
TriangleMesh mesh_tets(const Field& phi, const Grid& G);
// Components of `m` joined by the mesher's own neighbours (the Kuhn complex's 14). Labels 1..n, 0 outside.
std::vector<int> label_kuhn(const Mask& m, int nx, int ny, int nz, int* count);
struct Topo {
  int pieces = 0, sealed_voids = 0, windows = 0;
};
// Pieces, sealed voids and windows (tunnels) of the meshed solid {inside}, exactly, by the Euler characteristic of
// its Kuhn complex (sm_lib.topo).
Topo topo(const Mask& inside, int nx, int ny, int nz);

// ── The job's space on the fine grid ────────────────────────────────────────────────────────────────────────────
struct Tube {  // a bolt's Keep clear, exactly: a capped cylinder
  Vec3 p{}, a{};
  double R = 0.0, tlo = 0.0, thi = 0.0;
};
struct SpaceIn {
  const VoxelGrid* sg = nullptr;     // the solve grid (its tags: Fixture = anchor, Load = load)
  std::vector<char> allowed_c;       // sg-indexed: solid and not FrozenVoid
  std::vector<char> kept_c;          // sg-indexed: allowed and (FrozenSolid, Load or Fixture)
  std::vector<char> anchor_c;        // sg-indexed: every Fixture or Load cube (held as kept by Rounded edges)
  std::vector<char> fixture_c;       // sg-indexed: every Fixture cube (his anchors: no thinning next to them, Space::hold)
  bool has_box = false;
  DesignBox box{};
  int plate_axis = 2, plate_side = -1;  // the box face on the plate side: axis 0..2, side -1 (min) or +1 (max)
  std::vector<DesignBox> keep_outs;
  std::vector<Tube> tubes;           // the bolt Keep clears made exactly (sm_zone2: the other forbidden cubes smoothed)
  double shell_mm = 1.5;             // the printed-grams proxy: the skin printed full ...
  double infill = 0.5;               // ... and the rest at the job's infill
};
struct ZoneInfo {
  int tubes = 0, keep_outs = 0;
  long long forbidden_cubes_in_box = 0, explained = 0, smoothed = 0;
};
struct Space {
  Grid G;
  SpaceIn in;
  std::vector<float> dk;  // the distance (mm) to the nearest kept cube, 0 inside one
  Mask K;        // the kept cubes on the fine grid
  Mask Nf;       // every forbidden cube (not allowed, not kept) on the fine grid; past the solve grid: forbidden
  Field phiZ;    // the exact "don't grow here" zone (sm_zone2.zone_exact), < 0 inside it
  Field phiX;    // the exact shapes alone (Keep clears and keep-outs): the zone the cubes do not stand for
  Field phiDB;   // the design box (max of its planes), < 0 inside; without a box: -1e3 everywhere
  // STAGE 7 STEP 12B (TOSolver's 12-10 ruling): his anchors keep their material. The weight the softening's thinning
  // of the skin is kept with: 0 within kHoldFullCubes solve cubes of an anchor (Fixture) cube, rising to 1 over
  // kHoldRampCubes more (hold_near_anchors: the motor mount's coarse 0.5 step read 6 % under the Python where the
  // softening thinned the back plate beside its screw anchors by 0.05 to 0.4 mm; the zone crease's rounding,
  // switched off, changed it by 0.1 %; held next to the loads as well, the motor face read rougher for no strength).
  // Kept in the anchors' tiles only (HoldWeight, above).
  HoldWeight hold;
  ZoneInfo zone;
};
// The space around `file` (the fine grid, the masks, the exact zone).
Space make_space(const TriangleMesh& file, SpaceIn in);

// The printed-grams proxy (mm^3 of printed-equivalent material): the skin's first shell_mm full, the rest at infill.
double printed(const Field& phi, const Space& S);

// ── The passes. Each is made once (its fixed fields) and run at a target: PT = the input's proxy x `factor`
// (the engine check is the judge: the caller runs it, and runs the pass again at the factor that lands). ─────────
struct PassReport {
  std::string name;
  double shift_mm = 0.0, shift_first_mm = 0.0, proxy_in = 0.0, proxy_target = 0.0, proxy_out = 0.0;
  double shift_soft_mm = 0.0;  // the part of the shift that puts back what the softening took
  long long thin_points = 0;
  double thin_gaps_mm3 = 0.0, thin_swept_mm3 = 0.0;
  int kept_pieces_rejoined = 0;
  int windows_blocks = 0, windows_blocks_left = 0, windows_put_back = 0;
  double windows_added_mm3 = 0.0, windows_taken_mm3 = 0.0;
  int windows_smooth = -1;  // the window edits drawn smooth: 1, kept as cells: 0, none made: -1
  int voids_filled = 0;
  double voids_mm3 = 0.0;
  int specks = 0;
  double speck_mm3 = 0.0;
  int sealed_filled = 0;
  Topo topo_in, topo_out;
  double seconds = 0.0;
  // Rounded edges
  double round_mm = 0.0;
  std::string faces;
  long long floor_cubes_before = -1, floor_cubes_after = -1;
  double floor_cm2_before = 0.0, floor_cm2_after = 0.0;
  // The tube re-skin
  int members = 0, not_members = 0;
  double old_member_cm3 = 0.0;
  std::vector<std::string> member_lines;
  std::string log;  // the pass's own lines, as they were printed
};

// The specks off the body and the sealed voids under 1 mm^3 (sm_lib.hygiene), with the mesher's neighbours.
void hygiene(Field& phi, const Grid& G, PassReport* r);
// The end of every pass (sm_lib.finish, its numbers): hygiene, then the topology of the result and of the input.
void finish_pass(Field& phi, const Field& p0, const Grid& G, PassReport* r);

// THE WALL CUT (sm_walls2.py WL1, Test A v2): L1 (closing 2 mm, Gaussian 3.5 mm, guard 0.4 mm), the design's cross-
// section carried to every zone wall, the exact "don't grow here" cut with its rims rounded at kRimMm, the same
// grams by one even shift, thin skins at walls made a cube thick, kept pieces rejoined, no new windows, voids the
// pass made filled, hygiene. Made once (its fixed fields); run(factor) aims the proxy at the input's x factor.
class WallCut {
 public:
  // `smooth` false (STAGE 7 STEP 12B, "Keep it as it is"): the wall cut alone on the frame's own surface: no L1
  // (closing, Gaussian) and the last pass not softened; the let-in, the footprint into the zone, the exact cut with
  // its rims, the same grams by one even shift, thin skins, kept pieces, windows, voids and hygiene as ever.
  WallCut(const Space& S, const Field& p0, bool smooth = true);
  Field run(double factor, PassReport* r) const;
  double proxy_in() const { return P0_; }

 private:
  double cut_cell(std::size_t c, double shift, const Field* add) const;
  double final_cell(std::size_t c, double shift, const Field* add) const;
  double shift_for(const Field* add, double PT) const;
  const Space& S_;
  const Field& p0_;
  Field phiE_, a_ext_, wR_, ux_, uy_, uz_;
  double P0_ = 0.0;
  bool smooth_ = true;
  std::string prep_log_;
};

// ROUNDED EDGES (round_box4.py, test (a); his 12-08 ruling): where the shape lies flat against the design box, the
// cross-section one cube + 0.5 mm in is carried to the wall and the edge rounded at R; `all_faces` false: the face on
// the plate side only ("floor"), true: every face ("walls"). The anchor and load cubes and the kept cubes are left as
// they are (no round within 6 mm, full from 12 mm), nothing new inside the exact zone, the same grams by one even shift.
class RoundBox {
 public:
  RoundBox(const Space& S, const Field& p0, bool all_faces, double R);
  Field run(double factor, PassReport* r) const;
  double proxy_in() const { return P0_; }

 private:
  double final_cell(std::size_t c, double shift) const;
  const Space& S_;
  const Field& p0_;
  Field ext_, phiR_, wround_;
  double P0_ = 0.0, R_ = 0.0, D_ = 0.0;
  bool all_ = false;
};
// The Rounded edges radius (the rule step 12 sets, a length tied to the part): a tenth of the design box's smallest
// side, never under the cut's own rim (kRimMm).
double round_box_mm(const DesignBox& box);
// The floor contact (round_box4 floor_contact): the design box floor's lowest cube layer, cubes over half full.
long long floor_cubes(const Field& phi, const Space& S);

// ROUND TUBE MEMBERS (tube_reskin.py RETRIM=shift KR=0.25 with tube_lib.py, the 12-05 trial his "Smoothed + round
// tubes" pictures showed): the free-standing members found on the ridge of the inside distance (bar-like by the
// Hessian at their own scale and twice it, round across by rays, long, free-standing), each redrawn as a chain of
// round cones along its smoothed axis with an even taper, joined by smooth minimums, the old member material taken
// out first; the same printed grams by one even shift. A shape with no free-standing member comes back unchanged
// (report->members 0).
Field tube_reskin(const Space& S, const Field& p0, PassReport* r);

// The kept-part rejoin, the window guarantee and the voids, the reference's steps 7b, 8 and the 1-50 mm3 fill, for a
// field the caller made (used by the passes; exposed for the tests).
int repair_windows(Field& phi, const Field& p0, const Grid& G, const Mask& may_fill, const Mask* may_cut,
                   const Mask* may_restore, PassReport* r);

// The coarse fill of a fine field (sm_lib.write_fill): each solve cube's share inside, on the solve grid.
std::vector<double> coarse_fill(const Field& phi, const Grid& G);

}  // namespace fine
}  // namespace topopt
