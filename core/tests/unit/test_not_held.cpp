// test_not_held — release 29, F1: a piece is held only when it reaches a support.
//
// 1. The rule itself (solve_not_held_rule, analyze.hpp), on made grids at h = 1 mm:
//    (i) no piece reaches an anchor; (ii) a loaded piece reaches no anchor; (iii) a
//    loaded piece anchored only along a line (a hinge, one node included). No solve.
// 2. The F1b bound (moves_more_than_its_size) on a made displacement field.
// 3. The wiring through analyze_job, rule (i): the demo job analysing a made cube that
//    touches none of the demo's fixture holes is REJECTED with the reason, before any
//    solve, with no fields.bin. Rule (iii) (case 8): a made bar anchored on a thin
//    chamfer (one row of nodes) is solved when its load runs along the row and
//    refused when the load turns it. (Rule (ii) through finish_and_recheck is covered by
//    cli_demo's vf 0.30 version; F1b through analyze_job is not covered: no made held
//    solve moves more than ten times its size.)
// analyze_fixed_design itself is unchanged by release 29 (the rule is applied by
// analyze_job, before it calls it), so it is not exercised here.

#include "topopt/analyze.hpp"
#include "topopt/fea.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/part.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/settings.hpp"
#include "topopt/step.hpp"
#include "topopt/voxel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace topopt;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                          \
  do {                                                            \
    ++g_checks;                                                   \
    if (!(cond)) {                                                \
      ++g_failures;                                               \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                             \
  } while (0)

namespace {

VoxelGrid make_grid(int nx, int ny, int nz) {
  VoxelGrid g;
  g.nx = nx;
  g.ny = ny;
  g.nz = nz;
  g.spacing = 1.0;
  g.origin = Vec3{0.0, 0.0, 0.0};
  g.tags.assign(static_cast<std::size_t>(nx) * ny * nz, VoxelTag::Interior);
  return g;
}
void clamp_node(std::vector<DirichletBC>& b, int n) {
  for (int c = 0; c < 3; ++c) b.push_back({n, c, 0.0});
}
// The x = 0 face's nodes with z index in [c0, c1].
void clamp_x0(const VoxelGrid& g, std::vector<DirichletBC>& b, int c0, int c1) {
  for (int c = c0; c <= c1; ++c)
    for (int bb = 0; bb <= g.ny; ++bb) clamp_node(b, fea_node_index(g, 0, bb, c));
}
// A downward load on the x = nx face's nodes with z index in [c0, c1].
std::vector<NodalLoad> tip_load(const VoxelGrid& g, int c0, int c1) {
  std::vector<NodalLoad> l;
  for (int c = c0; c <= c1; ++c)
    for (int bb = 0; bb <= g.ny; ++bb) l.push_back({fea_node_index(g, g.nx, bb, c), 2, -1.0});
  return l;
}
std::vector<NodalLoad> weight(const VoxelGrid& g) {
  return self_weight_loads(g, 1.24, 9810.0 * 1e-9, Vec3{0.0, 0.0, -1.0});
}
void empty_box(VoxelGrid& g, int i0, int i1, int j0, int j1, int k0, int k1) {
  for (int k = k0; k <= k1; ++k)
    for (int j = j0; j <= j1; ++j)
      for (int i = i0; i <= i1; ++i) g.tags[g.index(i, j, k)] = VoxelTag::Empty;
}
// A held block z 0..11, a 2-layer gap, a floating block z 14..25.
VoxelGrid held_plus_floating() {
  VoxelGrid g = make_grid(24, 12, 26);
  empty_box(g, 0, 23, 0, 11, 12, 13);
  return g;
}

void write_cube_stl(const std::string& path, Vec3 lo, Vec3 hi) {
  const Vec3 p[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z},
                     {lo.x, hi.y, lo.z}, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z},
                     {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
  const int t[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
                        {1, 2, 6}, {1, 6, 5}, {2, 3, 7}, {2, 7, 6}, {3, 0, 4}, {3, 4, 7}};
  std::ofstream f(path);
  f << "solid cube\n";
  for (const auto& tri : t) {
    f << " facet normal 0 0 0\n  outer loop\n";
    for (int v : tri) f << "   vertex " << p[v].x << " " << p[v].y << " " << p[v].z << "\n";
    f << "  endloop\n endfacet\n";
  }
  f << "endsolid cube\n";
}

// A bar [0, l] x [0, w] x [0, h] mm with its x = 0, z = 0 edge cut by a 45-degree
// chamfer of leg c: the profile in (x, z) is (c, 0) (l, 0) (l, h) (0, h) (0, c),
// run along y. Outward-facing triangles.
void write_chamfered_bar_stl(const std::string& path, double l, double w, double h, double c) {
  const double px[5] = {c, l, l, 0.0, 0.0}, pz[5] = {0.0, 0.0, h, h, c};
  std::vector<std::array<Vec3, 3>> tris;
  // Sides: each profile edge (a -> b, counter-clockwise seen from -y) as a quad.
  for (int a = 0; a < 5; ++a) {
    const int b = (a + 1) % 5;
    const Vec3 a0{px[a], 0.0, pz[a]}, b0{px[b], 0.0, pz[b]}, a1{px[a], w, pz[a]},
        b1{px[b], w, pz[b]};
    tris.push_back({a0, a1, b1});
    tris.push_back({a0, b1, b0});
  }
  // The y = 0 cap (normal -y) and the y = w cap (normal +y), fanned from vertex 0.
  for (int a = 1; a < 4; ++a) {
    tris.push_back({Vec3{px[0], 0.0, pz[0]}, Vec3{px[a], 0.0, pz[a]}, Vec3{px[a + 1], 0.0, pz[a + 1]}});
    tris.push_back({Vec3{px[0], w, pz[0]}, Vec3{px[a + 1], w, pz[a + 1]}, Vec3{px[a], w, pz[a]}});
  }
  std::ofstream f(path);
  f << "solid bar\n";
  for (const auto& t : tris) {
    f << " facet normal 0 0 0\n  outer loop\n";
    for (const Vec3& v : t) f << "   vertex " << v.x << " " << v.y << " " << v.z << "\n";
    f << "  endloop\n endfacet\n";
  }
  f << "endsolid bar\n";
}

int face_facing(const StepModel& model, double nx, double ny, double nz) {
  for (int f = 0; f < model.face_count; ++f) {
    const StepFaceInfo& fi = model.faces[static_cast<std::size_t>(f)];
    const Vec3& n = fi.plane_normal;
    if (fi.kind == StepSurfaceKind::Plane && n.x * nx + n.y * ny + n.z * nz >= 0.99) return f;
  }
  return -1;
}

// The chamfered bar as an applied-load job: anchored on the chamfer, 10 N on the
// x = 40 end, along y (the anchor row) or down (-z, across it).
JobDescription chamfer_hinge_job(int anchor_face, int end_face, bool along_the_row) {
  JobDescription job;
  job.model = "bar.stl";
  job.material = "PLA";
  job.mode = "minimize_plastic";
  job.resolution = 20;
  job.loads.present = true;
  job.loads.minimize_plastic = true;
  job.loads.anchor_face_ids = {anchor_face};
  JobLoadGroup g;
  g.face_ids = {end_face};
  g.force = along_the_row ? Vec3{0.0, 10.0, 0.0} : Vec3{0.0, 0.0, -10.0};
  job.loads.groups.push_back(g);
  job.loads.build_dir = Vec3{0.0, 0.0, 1.0};
  job.margin_stop = 1.5;
  job.bake_build_orientation = "off";
  job.output.report = "report.json";
  job.output.mesh_format = "stl";
  job.output.mesh_prefix = "variant";
  return job;
}

}  // namespace

int main() {
  // ── 1. The rule ──────────────────────────────────────────────────────────────
  {  // C: no BCs, self-weight
    const VoxelGrid g = make_grid(24, 12, 12);
    CHECK(solve_not_held_rule(g, {}, weight(g)) == kNotHeldNoAnchor, "C: no BCs, self-weight: (i)");
    CHECK(solve_not_held_rule(g, {}, {}) == kNotHeldNoAnchor, "C0: no BCs, no load: (i)");
  }
  {  // F: BCs on the x = 0 face, the body only at x >= 6 (no node shared)
    VoxelGrid g = make_grid(30, 12, 12);
    empty_box(g, 0, 5, 0, 11, 0, 11);
    std::vector<DirichletBC> b;
    clamp_x0(g, b, 0, 12);
    CHECK(solve_not_held_rule(g, b, weight(g)) == kNotHeldNoAnchor, "F: BCs away from the body: (i)");
  }
  {  // E / E1: held block + floating block
    const VoxelGrid g = held_plus_floating();
    std::vector<DirichletBC> b;
    clamp_x0(g, b, 0, 12);
    CHECK(solve_not_held_rule(g, b, weight(g)) == kNotHeldLoadedPiece,
          "E: held + floating block under self-weight: (ii)");
    CHECK(solve_not_held_rule(g, b, tip_load(g, 0, 12)) == 0,
          "E1: held + an UNLOADED floating block: held");
    CHECK(solve_not_held_rule(g, b, tip_load(g, 14, 26)) == kNotHeldLoadedPiece,
          "E2: the load on the floating block: (ii)");
  }
  {  // A: cantilever, tip load; D: one row of clamped nodes, self-weight
    const VoxelGrid g = make_grid(24, 12, 12);
    std::vector<DirichletBC> b;
    clamp_x0(g, b, 0, 12);
    CHECK(solve_not_held_rule(g, b, tip_load(g, 0, 12)) == 0, "A: cantilever, tip load: held");
    // D (stage 1b's case): clamped on one edge row, the vertical edge (0, 0, 0..12).
    // Its weight pulls straight down, ALONG that row, so it has no moment about it:
    // the weight does not turn it, and it goes to the solve (the reviewer's ruling of
    // 12-09; it was refused under the first form of rule (iii)).
    std::vector<DirichletBC> d;
    for (int c = 0; c <= 12; ++c) clamp_node(d, fea_node_index(g, 0, 0, c));
    CHECK(solve_not_held_rule(g, d, weight(g)) == 0,
          "D: clamped on one vertical edge row, weight along the row: held");
  }
  {  // Rule (iii), the hinge: a bar clamped on one edge row, on one node, on a face
    const VoxelGrid g = make_grid(20, 3, 3);
    std::vector<DirichletBC> hinge;  // the x = 0, z = 0 edge: nodes (0, 0..3, 0)
    for (int bb = 0; bb <= 3; ++bb) clamp_node(hinge, fea_node_index(g, 0, bb, 0));
    // Kept: the tip load pulls down (-z) at x = 20, across the y row, with a 20-node
    // arm: it turns the bar about the row.
    CHECK(solve_not_held_rule(g, hinge, tip_load(g, 0, 3)) == kNotHeldAnchorLine,
          "hinge: a bar clamped on one edge row, tip load: (iii)");
    // Kept: the weight pulls down along the whole bar, across the y row, its centre
    // 10 nodes out: it turns.
    CHECK(solve_not_held_rule(g, hinge, weight(g)) == kNotHeldAnchorLine,
          "hinge: the same under self-weight: (iii)");
    std::vector<DirichletBC> diag;  // a line across the face, not along an axis
    for (int c = 0; c <= 3; ++c) clamp_node(diag, fea_node_index(g, 0, c, c));
    // Kept: about d = (0, 1, 1) the weight's moment is w x summed (the weight is along
    // z, so only its arm in x counts), and the bar's nodes reach x = 20: it turns.
    CHECK(solve_not_held_rule(g, diag, weight(g)) == kNotHeldAnchorLine,
          "hinge: anchors on a diagonal line of the face: (iii)");
    std::vector<DirichletBC> one;
    clamp_node(one, fea_node_index(g, 0, 1, 1));
    // Kept: one node, and the weight hangs up to 20 nodes out from it: a moment.
    CHECK(solve_not_held_rule(g, one, weight(g)) == kNotHeldAnchorLine,
          "one anchor node: (iii)");
    std::vector<DirichletBC> one_component{{fea_node_index(g, 0, 1, 1), 2, 0.0},
                                           {fea_node_index(g, 0, 1, 1), 0, 0.0}};
    // Kept: the same node and the same weight.
    CHECK(solve_not_held_rule(g, one_component, weight(g)) == kNotHeldAnchorLine,
          "one node with two entries counts once: (iii)");
    std::vector<DirichletBC> face;
    clamp_x0(g, face, 0, 3);
    CHECK(solve_not_held_rule(g, face, tip_load(g, 0, 3)) == 0, "the same bar clamped on a face: held");
    std::vector<DirichletBC> three;  // three nodes, not on one line
    clamp_node(three, fea_node_index(g, 0, 0, 0));
    clamp_node(three, fea_node_index(g, 0, 3, 0));
    clamp_node(three, fea_node_index(g, 0, 0, 3));
    CHECK(solve_not_held_rule(g, three, weight(g)) == 0, "three anchor nodes off one line: held");
    // A piece anchored on a line that carries no load is left as it is: the load sits
    // on another piece, held on a face.
    VoxelGrid two = make_grid(20, 3, 9);
    empty_box(two, 0, 19, 0, 2, 3, 5);  // bar z 0..2 and bar z 6..8
    std::vector<DirichletBC> mixed;
    for (int bb = 0; bb <= 3; ++bb) clamp_node(mixed, fea_node_index(two, 0, bb, 0));
    clamp_x0(two, mixed, 6, 9);
    CHECK(solve_not_held_rule(two, mixed, tip_load(two, 6, 9)) == 0,
          "an unloaded piece on a line beside a loaded one on a face: held");
    // Kept: the tip load (-z at x = 20) is across the lower bar's y row, with an arm.
    CHECK(solve_not_held_rule(two, mixed, tip_load(two, 0, 3)) == kNotHeldAnchorLine,
          "the load moved to the piece on the line: (iii)");
  }
  {  // Rule (iii) looks at the load (the reviewer's ruling, 12-09)
    const VoxelGrid g = make_grid(20, 3, 3);
    std::vector<DirichletBC> row;  // the x = 0, z = 0 edge: nodes (0, 0..3, 0), along y
    for (int bb = 0; bb <= 3; ++bb) clamp_node(row, fea_node_index(g, 0, bb, 0));
    auto tip = [&](int component, double value) {
      std::vector<NodalLoad> l;
      for (int c = 0; c <= 3; ++c)
        for (int bb = 0; bb <= 3; ++bb) l.push_back({fea_node_index(g, 20, bb, c), component, value});
      return l;
    };
    // 1.
    CHECK(solve_not_held_rule(g, row, tip(1, 1.0)) == 0,
          "1: edge row of anchor nodes, load along the row: held");
    // 2.
    CHECK(solve_not_held_rule(g, row, tip(2, -1.0)) == kNotHeldAnchorLine,
          "2: the same row, load across it with an arm: (iii)");
    // 3. One anchor node, (0, 1, 1).
    std::vector<DirichletBC> one;
    clamp_node(one, fea_node_index(g, 0, 1, 1));
    CHECK(solve_not_held_rule(g, one, {{fea_node_index(g, 20, 1, 1), 0, 1.0}}) == 0,
          "3: one anchor node, a load whose line passes through it: held");
    CHECK(solve_not_held_rule(g, one, {{fea_node_index(g, 20, 1, 1), 2, 1.0}}) ==
              kNotHeldAnchorLine,
          "3: the same load turned across, with an arm: (iii)");
    // 4. Self-weight only: a bar symmetric about y = 2 hung from the row of nodes along
    // its top centre line (i, 2, 3), along x: the weight has no moment about it.
    const VoxelGrid h = make_grid(20, 4, 3);
    std::vector<DirichletBC> top_centre, top_edge;
    for (int a = 0; a <= 20; ++a) {
      clamp_node(top_centre, fea_node_index(h, a, 2, 3));
      clamp_node(top_edge, fea_node_index(h, a, 0, 3));
    }
    CHECK(solve_not_held_rule(h, top_centre, weight(h)) == 0,
          "4: a symmetric bar hung from its top centre line, self-weight: held");
    CHECK(solve_not_held_rule(h, top_edge, weight(h)) == kNotHeldAnchorLine,
          "4: the same bar hung from a top edge row (the weight has an arm): (iii)");
    // 5. Two pieces: bar z 0..2 on a line along y, bar z 6..8 clamped on its x = 0 face.
    VoxelGrid two = make_grid(20, 3, 9);
    empty_box(two, 0, 19, 0, 2, 3, 5);
    std::vector<DirichletBC> mixed;
    for (int bb = 0; bb <= 3; ++bb) clamp_node(mixed, fea_node_index(two, 0, bb, 0));
    clamp_x0(two, mixed, 6, 9);
    std::vector<NodalLoad> across = tip_load(two, 6, 9), along = tip_load(two, 6, 9);
    for (int c = 0; c <= 3; ++c)
      for (int bb = 0; bb <= 3; ++bb) {
        across.push_back({fea_node_index(two, 20, bb, c), 2, -1.0});
        along.push_back({fea_node_index(two, 20, bb, c), 1, 1.0});
      }
    CHECK(solve_not_held_rule(two, mixed, across) == kNotHeldAnchorLine,
          "5: a piece held on a face beside a line-held piece whose load turns it: (iii)");
    CHECK(solve_not_held_rule(two, mixed, along) == 0,
          "5: the same with the line-held piece's load along its row: held");
    // 6. Batches: 300 one-voxel pieces along x (voxels at even i), each anchored at its
    // node (2p, 0, 0) and loaded through it: down on that node, and along x at (2p+1, 0,
    // 0). Candidates are marked 250 at a time, so the last 50 are a second batch; a
    // mark left over from the first batch would give the far pieces' downward loads an
    // arm of hundreds of nodes.
    VoxelGrid beads = make_grid(600, 1, 1);
    for (int a = 1; a < 600; a += 2) beads.tags[beads.index(a, 0, 0)] = VoxelTag::Empty;
    std::vector<DirichletBC> pins;
    std::vector<NodalLoad> through;
    for (int p = 0; p < 300; ++p) {
      clamp_node(pins, fea_node_index(beads, 2 * p, 0, 0));
      through.push_back({fea_node_index(beads, 2 * p, 0, 0), 2, -1.0});
      through.push_back({fea_node_index(beads, 2 * p + 1, 0, 0), 0, 1.0});
    }
    CHECK(solve_not_held_rule(beads, pins, through) == 0,
          "6: 300 pieces, each loaded through its one anchor node: held");
    std::vector<NodalLoad> last_turns = through;
    last_turns[2 * 299] = {fea_node_index(beads, 599, 0, 0), 2, -1.0};
    CHECK(solve_not_held_rule(beads, pins, last_turns) == kNotHeldAnchorLine,
          "6: the same with the last piece's downward load given an arm: (iii)");
    // 7. A two-node anchor (a bolt on a coarse grid): nodes (0, 1, 1) and (0, 2, 1).
    std::vector<DirichletBC> bolt;
    clamp_node(bolt, fea_node_index(g, 0, 1, 1));
    clamp_node(bolt, fea_node_index(g, 0, 2, 1));
    CHECK(solve_not_held_rule(g, bolt, tip(1, 1.0)) == 0,
          "7: a two-node anchor, load along the two nodes' line: held");
    CHECK(solve_not_held_rule(g, bolt, tip(2, -1.0)) == kNotHeldAnchorLine,
          "7: the same anchor, load across with an arm: (iii)");
  }
  {  // A held cantilever beside a one-voxel crumb, under self-weight: (ii), by design
    // (every piece is loaded under self-weight; analyze.hpp says so).
    VoxelGrid g = make_grid(24, 12, 12);
    empty_box(g, 18, 23, 0, 11, 0, 11);
    g.tags[g.index(21, 5, 5)] = VoxelTag::Interior;
    std::vector<DirichletBC> b;
    clamp_x0(g, b, 0, 12);
    CHECK(solve_not_held_rule(g, b, weight(g)) == kNotHeldLoadedPiece,
          "crumb: a held part beside a floating one-voxel crumb under self-weight: (ii)");
    std::vector<NodalLoad> tip;
    for (int bb = 0; bb <= 12; ++bb) tip.push_back({fea_node_index(g, 18, bb, 6), 2, -1.0});
    CHECK(solve_not_held_rule(g, b, tip) == 0,
          "crumb: the same with a load on the held part only: held");
  }
  {  // Springs on three nodes off one line: held; all released: no anchor
    const VoxelGrid g = make_grid(8, 4, 4);
    std::vector<DirichletBC> held;
    for (const int n : {fea_node_index(g, 0, 0, 0), fea_node_index(g, 0, 4, 0),
                        fea_node_index(g, 0, 0, 4)}) {
      DirichletBC s;
      s.node = n;
      s.spring = 1.0;
      s.spring_tangent = 1.0;
      held.push_back(s);
    }
    CHECK(solve_not_held_rule(g, held, weight(g)) == 0, "a spring entry is an anchor");
    for (DirichletBC& s : held) s.released = true;
    CHECK(solve_not_held_rule(g, held, weight(g)) == kNotHeldNoAnchor,
          "a released spring entry is not an anchor");
  }
  {  // Out-of-range entries are ignored, never read
    const VoxelGrid g = make_grid(8, 4, 4);
    const int nn = fea_node_count(g);
    std::vector<DirichletBC> b{{-5, 0, 0.0}, {nn, 0, 0.0}, {nn + 1000, 2, 0.0}};
    std::vector<NodalLoad> l{{-1, 2, -1.0}, {nn + 7, 2, -1.0}};
    CHECK(solve_not_held_rule(g, b, l) == kNotHeldNoAnchor,
          "out-of-range bc / load nodes: ignored, no crash: (i)");
    std::vector<DirichletBC> b2 = b;
    clamp_node(b2, fea_node_index(g, 0, 0, 0));
    CHECK(solve_not_held_rule(g, b2, l) == 0,
          "the same with one in-range anchor, nothing loaded in range: held");
  }
  {  // No element at all: the solver's own refusal speaks
    VoxelGrid g = make_grid(4, 4, 4);
    for (VoxelTag& t : g.tags) t = VoxelTag::Empty;
    CHECK(solve_not_held_rule(g, {}, {}) == 0, "an empty grid: 0 (the solver's refusal)");
  }

  // ── 2. F1b on a made field ───────────────────────────────────────────────────
  {
    // 10 x 4 x 4 printed voxels at h = 1: the diagonal is sqrt(100 + 16 + 16) mm.
    VoxelGrid g = make_grid(10, 4, 4);
    std::vector<double> rho(g.voxel_count(), 1.0);
    std::vector<double> u(3 * static_cast<std::size_t>(fea_node_count(g)), 0.0);
    const double diag = std::sqrt(132.0);
    const std::size_t n = 3 * static_cast<std::size_t>(fea_node_index(g, 10, 4, 4));
    u[n + 2] = -9.9 * diag;
    CHECK(!moves_more_than_its_size(g, rho, u), "F1b: 9.9 times the diagonal: held");
    u[n + 2] = -10.1 * diag;
    CHECK(moves_more_than_its_size(g, rho, u), "F1b: 10.1 times the diagonal: refused");
    // |u| is the whole vector's length: 6 diagonals on each axis is 6 sqrt(3) = 10.39.
    u[n] = u[n + 1] = u[n + 2] = 6.0 * diag;
    CHECK(moves_more_than_its_size(g, rho, u), "F1b: |u| is the length of the whole vector");
    // Only printed voxels (non-Empty, density > 0.5) make the size: the box shrinks to
    // 5 x 4 x 4 (diagonal sqrt(57)), so 6 times the old diagonal is beyond.
    for (int k = 0; k < 4; ++k)
      for (int j = 0; j < 4; ++j)
        for (int i = 5; i < 10; ++i) {
          if (i < 8) rho[g.index(i, j, k)] = 0.3;
          else g.tags[g.index(i, j, k)] = VoxelTag::Empty;
        }
    std::fill(u.begin(), u.end(), 0.0);
    u[n + 2] = -7.0 * diag;  // 7 x 11.49 = 80.4 mm; 10 x sqrt(57) = 75.5 mm
    CHECK(moves_more_than_its_size(g, rho, u), "F1b: the size is the printed voxels' box");
    // The spacing scales the size: at h = 2 the same field is under the bound.
    g.spacing = 2.0;
    CHECK(!moves_more_than_its_size(g, rho, u), "F1b: the size is in mm (h = 2)");
    // No printed voxel: never refused.
    for (double& r : rho) r = 0.0;
    CHECK(!moves_more_than_its_size(g, rho, u), "F1b: no printed voxel: not refused");
  }
  CHECK(!displacement_beyond_sanity(9.9, 1.0) && displacement_beyond_sanity(10.1, 1.0) &&
            kDisplacementSanityRatio == 10.0,
        "F1b: the bound is ten times the size");

  // ── The reasons, word for word ─────────────────────────────────────────────────
  CHECK(std::string(not_held_reason(kNotHeldNoAnchor)) == "not held: the part reaches no anchor",
        "reason (i)");
  CHECK(std::string(not_held_reason(kNotHeldLoadedPiece)) ==
            "not held: a loaded piece reaches no anchor",
        "reason (ii)");
  CHECK(std::string(not_held_reason(kNotHeldAnchorLine)) ==
            "not held: the part touches its anchors only along a line, so it can turn",
        "reason (iii)");
  CHECK(std::string(not_held_reason(kNotHeldMovesTooFar)) ==
            "not held: the part moves more than ten times its own size under the load",
        "reason (F1b)");
  CHECK(scenario_not_held_reason("Side load", kNotHeldLoadedPiece) ==
            "Scenario “Side load”: not held: a loaded piece reaches no anchor",
        "reason under a scenario names it");

  // ── 3. The wiring through analyze_job, rule (i) ─────────────────────────────────
#if defined(DEMO_FIXTURE_DIR) && defined(MATERIALS_JSON_PATH) && defined(SETTINGS_RULES_PATH) && \
    defined(CLI_TMP_DIR)
  {
    const std::string dir = DEMO_FIXTURE_DIR;
    const std::string tmp = std::string(CLI_TMP_DIR) + "/not_held_out";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    // A cube in the air above the base plate, far from both fixture holes (the holes'
    // voxels reach z 7.5 mm; the cube starts at z 30).
    const std::string cube = tmp + "/cube.stl";
    write_cube_stl(cube, Vec3{18.0, -5.0, 30.0}, Vec3{26.0, 5.0, 40.0});
    try {
      const JobDescription job = load_job_file(dir + "/job.json");
      const MaterialLibrary materials = load_materials_file(MATERIALS_JSON_PATH);
      const SettingsRules rules = load_settings_rules_file(SETTINGS_RULES_PATH);
      const AnalyzeJobResult r = analyze_job(job, dir, tmp + "/a", materials, rules, cube, {});
      CHECK(r.not_held == "not held: the part reaches no anchor",
            "analyze_job: a cube away from every anchor is refused, rule (i)");
      CHECK(!r.analysis.accepted && !r.analysis.non_convergent &&
                r.analysis.solve_iterations == 0 && r.analysis.von_mises_field.empty(),
            "analyze_job: no solve ran, no stress, not called non-convergent");
      CHECK(r.fields_path.empty() && !std::filesystem::exists(tmp + "/a/fields.bin"),
            "analyze_job: no fields.bin for a refused analysis");
      std::ifstream in(r.report_path);
      const std::string rep((std::istreambuf_iterator<char>(in)), {});
      CHECK(rep.find("not held: the part reaches no anchor") != std::string::npos,
            "analyze_job: analysis_report.json carries the reason");
    } catch (const std::exception& e) {
      ++g_checks;
      ++g_failures;
      std::fprintf(stderr, "FAIL: analyze_job threw: %s\n", e.what());
    }
    std::filesystem::remove_all(tmp);
  }
  {
    // 8. Rule (iii) through analyze_job (the reviewer's ruling, 12-09): a made bar
    // 40 x 10 x 10 mm whose only anchor is a 0.8 mm chamfer along its x = 0, z = 0
    // edge (the drawn face holds one row of nodes along y at a 2 mm voxel), loaded on
    // its x = 40 end. (a) The load along the row (+y): no moment about the row, so it
    // is not refused and the solve converges. (b) The load across (-z, a 40 mm arm):
    // refused with the reason, no solve.
    const std::string tmp = std::string(CLI_TMP_DIR) + "/not_held_hinge";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    write_chamfered_bar_stl(tmp + "/bar.stl", 40.0, 10.0, 10.0, 0.8);
    try {
      const StepModel bar = import_part(tmp + "/bar.stl").model;
      const int anchor = face_facing(bar, -std::sqrt(0.5), 0.0, -std::sqrt(0.5));
      const int end = face_facing(bar, 1.0, 0.0, 0.0);
      CHECK(anchor >= 0 && end >= 0, "8: the made bar's chamfer and end faces are found");
      const MaterialLibrary materials = load_materials_file(MATERIALS_JSON_PATH);
      const SettingsRules rules = load_settings_rules_file(SETTINGS_RULES_PATH);
      for (const bool along : {true, false}) {
        const JobDescription job = chamfer_hinge_job(anchor, end, along);
        const AnalyzeJobResult r = analyze_job(job, tmp, tmp + (along ? "/a" : "/b"), materials, rules);
        if (along) {
          CHECK(r.not_held.empty(), "8a: edge row, load along the row: not refused");
          CHECK(!r.analysis.non_convergent && r.analysis.solve_iterations > 0 &&
                    !r.analysis.von_mises_field.empty(),
                "8a: the solve ran and converged");
        } else {
          CHECK(r.not_held == kNotHeldAnchorLineReason,
                "8b: edge row, load across with an arm: refused, rule (iii)");
          CHECK(!r.analysis.accepted && r.analysis.solve_iterations == 0,
                "8b: no solve ran");
        }
      }
    } catch (const std::exception& e) {
      ++g_checks;
      ++g_failures;
      std::fprintf(stderr, "FAIL: 8: analyze_job threw: %s\n", e.what());
    }
    std::filesystem::remove_all(tmp);
  }
#endif

  std::printf("test_not_held: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
