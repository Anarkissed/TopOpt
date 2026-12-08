// test_not_held — release 29, F1: a piece is held only when it reaches a support.
//
// 1. The rule itself (solve_not_held_rule, analyze.hpp), on made grids at h = 1 mm:
//    (i) no piece reaches an anchor; (ii) a loaded piece reaches no anchor; (iii) a
//    loaded piece anchored only along a line (a hinge, one node included). No solve.
// 2. The F1b bound (moves_more_than_its_size) on a made displacement field.
// 3. The wiring through analyze_job, rule (i): the demo job analysing a made cube that
//    touches none of the demo's fixture holes is REJECTED with the reason, before any
//    solve, with no fields.bin. (Rule (ii) through finish_and_recheck is covered by
//    cli_demo's vf 0.30 version; F1b through analyze_job is not covered: no made held
//    solve moves more than ten times its size.)
// analyze_fixed_design itself is unchanged by release 29 (the rule is applied by
// analyze_job, before it calls it), so it is not exercised here.

#include "topopt/analyze.hpp"
#include "topopt/fea.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/settings.hpp"
#include "topopt/voxel.hpp"

#include <algorithm>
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
    // D (stage 1b's case, accepted until rule (iii)): clamped on one edge row, it can
    // turn about that edge.
    std::vector<DirichletBC> d;
    for (int c = 0; c <= 12; ++c) clamp_node(d, fea_node_index(g, 0, 0, c));
    CHECK(solve_not_held_rule(g, d, weight(g)) == kNotHeldAnchorLine,
          "D: clamped on one edge row: (iii), it can turn");
  }
  {  // Rule (iii), the hinge: a bar clamped on one edge row, on one node, on a face
    const VoxelGrid g = make_grid(20, 3, 3);
    std::vector<DirichletBC> hinge;  // the x = 0, z = 0 edge: nodes (0, 0..3, 0)
    for (int bb = 0; bb <= 3; ++bb) clamp_node(hinge, fea_node_index(g, 0, bb, 0));
    CHECK(solve_not_held_rule(g, hinge, tip_load(g, 0, 3)) == kNotHeldAnchorLine,
          "hinge: a bar clamped on one edge row, tip load: (iii)");
    CHECK(solve_not_held_rule(g, hinge, weight(g)) == kNotHeldAnchorLine,
          "hinge: the same under self-weight: (iii)");
    std::vector<DirichletBC> diag;  // a line across the face, not along an axis
    for (int c = 0; c <= 3; ++c) clamp_node(diag, fea_node_index(g, 0, c, c));
    CHECK(solve_not_held_rule(g, diag, weight(g)) == kNotHeldAnchorLine,
          "hinge: anchors on a diagonal line of the face: (iii)");
    std::vector<DirichletBC> one;
    clamp_node(one, fea_node_index(g, 0, 1, 1));
    CHECK(solve_not_held_rule(g, one, weight(g)) == kNotHeldAnchorLine,
          "one anchor node: (iii)");
    std::vector<DirichletBC> one_component{{fea_node_index(g, 0, 1, 1), 2, 0.0},
                                           {fea_node_index(g, 0, 1, 1), 0, 0.0}};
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
    CHECK(solve_not_held_rule(two, mixed, tip_load(two, 0, 3)) == kNotHeldAnchorLine,
          "the load moved to the piece on the line: (iii)");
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
#endif

  std::printf("test_not_held: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
