// A LOAD AT A POINT (release 28; his yes 12-01, TOReview's ruling 12-01 02:30Z;
// docs/design/to-rebuild/stages/stage-5-object-here-research.md, option 1).
// TOReview's marks, fixed before the build:
//   (1) the node forces sum to F, and their moments about the point sum to zero,
//       to 1e-9 relative: on a flat patch, a bore set (six rings in the stand's
//       bolt pattern) and, at the load-case level, one face and two faces;
//       the stand's own 13 faces are checked by a scratch harness on his model
//       (read in place, never committed);
//   (2) the point at the area-weighted centroid gives today's loads bit for bit
//       (the pure function, and the whole load case);
//   (3) a collinear patch is refused when the load turns about its line (and
//       carried when it turns across it);
// plus: what each part of the patch gets, and when it is a pull.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "topopt/face_loads.hpp"
#include "topopt/job.hpp"
#include "topopt/loadcase.hpp"
#include "topopt/mesh.hpp"
#include "topopt/step.hpp"
#include "topopt/voxel.hpp"

using namespace topopt;

namespace {

int g_failures = 0;
int g_checks = 0;
#define CHECK(cond, msg)                                       \
  do {                                                         \
    ++g_checks;                                                \
    if (!(cond)) {                                             \
      std::printf("FAIL (line %d): %s\n", __LINE__, msg);      \
      ++g_failures;                                            \
    }                                                          \
  } while (0)

constexpr double kRel = 1e-9;  // TOReview's mark (1)

Vec3 node_mm(const VoxelGrid& g, int node) {
  const int nxp = g.nx + 1, nyp = g.ny + 1;
  const int a = node % nxp, b = (node / nxp) % nyp, c = node / (nxp * nyp);
  return Vec3{g.origin.x + g.spacing * a, g.origin.y + g.spacing * b,
              g.origin.z + g.spacing * c};
}
int node_id(const VoxelGrid& g, int a, int b, int c) {
  return (c * (g.ny + 1) + b) * (g.nx + 1) + a;
}
double norm(const Vec3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

struct Balance {
  double force_err = 0.0;   // |sum f - F| / |F|
  double moment_err = 0.0;  // |sum (x - p) x f| / (|F| (|p - c| + extent))
};
// The two sums of mark (1), relative.
Balance balance(const VoxelGrid& g, const std::vector<NodalLoad>& loads, Vec3 F, Vec3 p,
                Vec3 c, double extent) {
  std::vector<Vec3> fn;  // per entry
  Vec3 sf{0, 0, 0}, sm{0, 0, 0};
  for (const NodalLoad& l : loads) {
    const Vec3 x = node_mm(g, l.node);
    Vec3 f{0, 0, 0};
    (l.component == 0 ? f.x : l.component == 1 ? f.y : f.z) = l.value;
    sf.x += f.x; sf.y += f.y; sf.z += f.z;
    const Vec3 r{x.x - p.x, x.y - p.y, x.z - p.z};
    sm.x += r.y * f.z - r.z * f.y;
    sm.y += r.z * f.x - r.x * f.z;
    sm.z += r.x * f.y - r.y * f.x;
  }
  Balance b;
  const double Fm = norm(F);
  b.force_err = norm(Vec3{sf.x - F.x, sf.y - F.y, sf.z - F.z}) / Fm;
  const double arm = norm(Vec3{p.x - c.x, p.y - c.y, p.z - c.z});
  b.moment_err = norm(sm) / (Fm * (arm + extent));
  return b;
}

bool same_loads(const std::vector<NodalLoad>& a, const std::vector<NodalLoad>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].node != b[i].node || a[i].component != b[i].component ||
        a[i].value != b[i].value)
      return false;
  return true;
}

// A plain grid for the pure function (only its size, spacing and origin are read).
VoxelGrid plain_grid(int nx, int ny, int nz, double h, Vec3 origin) {
  VoxelGrid g;
  g.nx = nx; g.ny = ny; g.nz = nz;
  g.spacing = h;
  g.origin = origin;
  return g;
}

// The synthetic cube of the load-case tests, face ids: 0 = +X, 1 = -X, 2 = -Y,
// 3 = +Y, 4 = -Z, 5 = +Z (outward winding).
void add_tri(StepModel& m, int fid, Vec3 a, Vec3 b, Vec3 c) {
  const int base = static_cast<int>(m.mesh.vertices.size());
  m.mesh.vertices.push_back(a);
  m.mesh.vertices.push_back(b);
  m.mesh.vertices.push_back(c);
  m.mesh.triangles.push_back({base, base + 1, base + 2});
  m.triangle_face.push_back(fid);
}
void add_quad(StepModel& m, int fid, Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
  add_tri(m, fid, a, b, c);
  add_tri(m, fid, a, c, d);
}
StepModel make_cube(double L) {
  StepModel m;
  const Vec3 v0{0, 0, 0}, v1{L, 0, 0}, v2{L, L, 0}, v3{0, L, 0};
  const Vec3 v4{0, 0, L}, v5{L, 0, L}, v6{L, L, L}, v7{0, L, L};
  add_quad(m, 0, v1, v2, v6, v5);  // +X
  add_quad(m, 1, v0, v4, v7, v3);  // -X
  add_quad(m, 2, v0, v1, v5, v4);  // -Y
  add_quad(m, 3, v3, v7, v6, v2);  // +Y
  add_quad(m, 4, v0, v3, v2, v1);  // -Z
  add_quad(m, 5, v4, v5, v6, v7);  // +Z
  m.face_count = 6;
  m.faces.resize(6);
  m.solid_count = 1;
  return m;
}

// HIS STAND, run by hand only (`test_to_load_point --stand <model.step>`): the
// model is read in place and never committed; ctest never passes it.
//   mark (1) on the stand's 13 faces (face 50, bores 14-19, countersinks 137-142);
//   mark (4): the six bores alone, F = 402.07 N in +y at 35 mm past their
//   centroid in +z. STATED BEFORE LOOKING (12-01): the hand numbers 268 / 67 /
//   -134 N per bolt assume point-like bolts; sharing by area also spreads each
//   bore's own area (radius 3.1 mm, about 6 mm long: R^2/2 + L^2/12 ~ 8 mm^2 per
//   mm^2 of area against 1225/6 for the pattern), which lowers the moment part by
//   ~4 %: 67 + 193 = 260 / 67 / 67 - 193 = -126 N. PASS when every bolt is within
//   3 % of those (the placed areas of six equal bores differ by the voxel grid).
int stand(const char* path) {
  const StepModel model = import_step_file(path);
  const Vec3 F{0.0, 402.0726623535156, 0.0};
  auto group = [&](std::vector<int> faces, bool point, Vec3 p) {
    ProductionLoadCase lc;
    lc.anchor_face_ids = {7, 6, 5};
    lc.minimize_plastic = true;
    ProductionLoadCase::LoadGroup g;
    g.face_ids = std::move(faces);
    g.force = F;
    g.has_point = point;
    g.point = p;
    lc.load_groups.push_back(g);
    return build_production_loadcase(model, 64, lc);
  };
  const std::vector<int> bores = {14, 15, 16, 17, 18, 19};
  std::vector<int> all = {50};
  for (int f : bores) all.push_back(f);
  for (int f = 137; f <= 142; ++f) all.push_back(f);
  // Mark (1) on the 13 faces: a point above the pattern and 35 mm along z.
  {
    const ProductionRunSetup c = group(all, true, Vec3{0, 0, 0});
    const Vec3 c0 = c.load_group_reports[0].centroid;
    const Vec3 p{c0.x, c0.y - 20.0, c0.z + 35.0};
    const ProductionRunSetup s = group(all, true, p);
    const LoadGroupReport& r = s.load_group_reports[0];
    const Balance b = balance(s.grid, s.options.external_loads, F, p, r.centroid, 60.0);
    std::printf("stand, 13 faces: centroid (%.3f %.3f %.3f), point (%.3f %.3f %.3f); "
                "force %.2e, moment %.2e (relative)\n", r.centroid.x, r.centroid.y,
                r.centroid.z, p.x, p.y, p.z, b.force_err, b.moment_err);
    CHECK(b.force_err < kRel && b.moment_err < kRel,
          "stand, 13 faces: F and its moment about the point are carried exactly");
    for (const LoadGroupReport::PointFace& pf : r.point_faces)
      std::printf("  face %3d: force (%8.2f %8.2f %8.2f) N, normal %8.2f N, pulling %7.2f N%s\n",
                  pf.face_id, pf.force.x, pf.force.y, pf.force.z, pf.normal_n, pf.pull_n,
                  pf.normal_n > 1e-3 * norm(F) ? "  PULL" : "");  // the receipt's rule
  }
  // Mark (4): the bores alone.
  {
    const ProductionRunSetup c = group(bores, true, Vec3{0, 0, 0});
    const Vec3 c0 = c.load_group_reports[0].centroid;
    const Vec3 p{c0.x, c0.y, c0.z + 35.0};
    const ProductionRunSetup s = group(bores, true, p);
    const LoadGroupReport& r = s.load_group_reports[0];
    std::printf("stand, bores alone: centroid (%.3f %.3f %.3f), point 35 mm past it in +z\n",
                r.centroid.x, r.centroid.y, r.centroid.z);
    const Balance b = balance(s.grid, s.options.external_loads, F, p, r.centroid, 60.0);
    CHECK(b.force_err < kRel && b.moment_err < kRel, "stand, bores: exact sums");
    // The rows by the bore axes' z (17.5 / 35 / 52.5), from the face list.
    const double row_z[6] = {52.5, 52.5, 35.0, 17.5, 17.5, 35.0};  // faces 14..19
    const double expect_top = 260.0, expect_mid = 67.0, expect_bot = -126.0;
    for (std::size_t i = 0; i < r.point_faces.size(); ++i) {
      const LoadGroupReport::PointFace& pf = r.point_faces[i];
      const double want = row_z[i] > 50 ? expect_top : row_z[i] > 30 ? expect_mid : expect_bot;
      const double hand = row_z[i] > 50 ? 268.0 : row_z[i] > 30 ? 67.0 : -134.0;
      std::printf("  bore %d (row z %.1f): %8.2f N in y; stated %7.1f (hand %6.1f), off %+.2f %%\n",
                  pf.face_id, row_z[i], pf.force.y, want, hand,
                  100.0 * (pf.force.y - want) / std::fabs(want));
      CHECK(std::fabs(pf.force.y - want) <= 0.03 * std::fabs(want),
            "stand, mark (4): a bolt within 3 % of the stated number");
    }
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--stand") return stand(argv[2]);
  // ---- (1) a flat patch, uneven node areas, a far point.
  {
    const VoxelGrid g = plain_grid(40, 40, 40, 0.5, Vec3{-3.0, 1.0, 2.0});
    std::vector<NodeArea> areas;
    unsigned s = 12345u;
    for (int b = 5; b <= 15; ++b)
      for (int a = 5; a <= 20; ++a) {
        s = s * 1664525u + 1013904223u;
        areas.push_back({node_id(g, a, b, 12), 0.05 + 0.2 * ((s >> 8) % 1000) / 1000.0,
                         Vec3{0, 0, 1}});
      }
    const Vec3 F{3.0, -7.0, 11.0};
    const Vec3 p{2.3, 40.1, -5.7};
    PointLoadShare sh;
    const std::vector<NodalLoad> l = face_point_loads(g, areas, F, p, &sh);
    const Balance b = balance(g, l, F, p, sh.centroid, 15 * 0.5);
    std::printf("flat patch: force %.2e, moment %.2e (relative)\n", b.force_err, b.moment_err);
    CHECK(b.force_err < kRel, "flat patch: the node forces sum to F");
    CHECK(b.moment_err < kRel, "flat patch: their moments about the point sum to zero");
    // (2) the point at the centroid: today's loads, bit for bit.
    const std::vector<NodalLoad> at_c = face_point_loads(g, areas, F, sh.centroid);
    CHECK(same_loads(at_c, face_traction_loads(areas, F)),
          "flat patch: the point at the centroid gives face_traction_loads bit for bit");
    // The job's form: a MOVE from the centroid. A zero move is today, bit for bit;
    // a move m acts where the point centroid + m acts.
    CHECK(same_loads(face_point_loads(g, areas, F, Vec3{0, 0, 0}, nullptr, true),
                     face_traction_loads(areas, F)),
          "flat patch: a zero move gives face_traction_loads bit for bit");
    const Vec3 mv{p.x - sh.centroid.x, p.y - sh.centroid.y, p.z - sh.centroid.z};
    PointLoadShare shm;
    const std::vector<NodalLoad> lm = face_point_loads(g, areas, F, mv, &shm, true);
    const Balance bm = balance(g, lm, F, shm.point, shm.centroid, 15 * 0.5);
    CHECK(bm.force_err < kRel && bm.moment_err < kRel &&
              norm(Vec3{shm.point.x - p.x, shm.point.y - p.y, shm.point.z - p.z}) < 1e-9 * norm(p),
          "flat patch: a move from the centroid acts at centroid + move and balances");
    // Parts: two halves add up to the whole; a pull is read along the outward normal.
    std::vector<NodeArea> h1(areas.begin(), areas.begin() + areas.size() / 2);
    std::vector<NodeArea> h2(areas.begin() + areas.size() / 2, areas.end());
    const PointLoadPart p1 = point_load_part(g, h1, sh), p2 = point_load_part(g, h2, sh);
    const Vec3 sum{p1.force.x + p2.force.x, p1.force.y + p2.force.y, p1.force.z + p2.force.z};
    CHECK(norm(Vec3{sum.x - F.x, sum.y - F.y, sum.z - F.z}) < kRel * norm(F),
          "the parts' forces add up to F");
    PointLoadShare up, down;
    face_point_loads(g, areas, Vec3{0, 0, 10}, sh.centroid, &up);
    face_point_loads(g, areas, Vec3{0, 0, -10}, sh.centroid, &down);
    const PointLoadPart pu = point_load_part(g, areas, up), pd = point_load_part(g, areas, down);
    CHECK(std::fabs(pu.normal_n - 10.0) < 1e-9 && std::fabs(pu.pull_n - 10.0) < 1e-9,
          "a force out of the face is a pull of 10 N");
    CHECK(std::fabs(pd.normal_n + 10.0) < 1e-9 && pd.pull_n == 0.0,
          "a force into the face is a push, no pulling node");
    PointLoadShare lever;
    face_point_loads(g, areas, Vec3{0, 0, -10}, Vec3{sh.centroid.x + 40.0, sh.centroid.y,
                                                     sh.centroid.z}, &lever);
    const PointLoadPart pl = point_load_part(g, areas, lever);
    CHECK(pl.normal_n < 0.0 && pl.pull_n > 0.0,
          "a push far off the patch: a push overall, with a pulling edge");
  }
  // ---- (1) a bore set: six rings (radius ~3.1 mm, 6.5 mm long, axis along y)
  // in the stand's bolt pattern, x {-10, 10.5} by z {17.5, 35, 52.5}.
  {
    const double h = 0.25;
    const VoxelGrid g = plain_grid(160, 60, 320, h, Vec3{-20.0, -15.0, 0.0});
    std::vector<NodeArea> areas;
    const double cx[2] = {-10.0, 10.5}, cz[3] = {17.5, 35.0, 52.5};
    for (double x0 : cx)
      for (double z0 : cz)
        for (int c = 0; c <= g.nz; ++c)
          for (int b = 0; b <= g.ny; ++b)
            for (int a = 0; a <= g.nx; ++a) {
              const Vec3 x = node_mm(g, node_id(g, a, b, c));
              if (x.y < -15.0 || x.y > -8.5) continue;
              const double rx = x.x - x0, rz = x.z - z0, r = std::sqrt(rx * rx + rz * rz);
              if (std::fabs(r - 3.1) > 0.5 * h) continue;
              areas.push_back({node_id(g, a, b, c), h * h, Vec3{-rx / r, 0.0, -rz / r}});
            }
    const Vec3 F{0.0, 402.07, 0.0};
    PointLoadShare at;
    face_point_loads(g, areas, F, Vec3{0, 0, 0}, &at);
    const Vec3 p{at.centroid.x, at.centroid.y - 20.0, at.centroid.z + 35.0};
    PointLoadShare sh;
    const std::vector<NodalLoad> l = face_point_loads(g, areas, F, p, &sh);
    const Balance b = balance(g, l, F, p, sh.centroid, 50.0);
    std::printf("bore set: %zu nodes, force %.2e, moment %.2e (relative)\n", areas.size(),
                b.force_err, b.moment_err);
    CHECK(b.force_err < kRel, "bore set: the node forces sum to F");
    CHECK(b.moment_err < kRel, "bore set: their moments about the point sum to zero");
    const std::vector<NodalLoad> at_c = face_point_loads(g, areas, F, sh.centroid);
    CHECK(same_loads(at_c, face_traction_loads(areas, F)),
          "bore set: the point at the centroid gives face_traction_loads bit for bit");
  }
  // ---- (3) a line of nodes along z.
  {
    const VoxelGrid g = plain_grid(20, 20, 40, 0.5, Vec3{0, 0, 0});
    std::vector<NodeArea> line;
    for (int c = 5; c <= 30; ++c) line.push_back({node_id(g, 10, 10, c), 0.25, Vec3{1, 0, 0}});
    PointLoadShare sh;  // the line's centroid (equal areas: the mean node)
    for (const NodeArea& n : line) {
      const Vec3 x = node_mm(g, n.node);
      sh.centroid.x += x.x / line.size();
      sh.centroid.y += x.y / line.size();
      sh.centroid.z += x.z / line.size();
    }
    bool refused = false;
    try {  // y force, point off the line in x: the load turns ABOUT the line (z)
      face_point_loads(g, line, Vec3{0, 5, 0},
                       Vec3{sh.centroid.x + 10.0, sh.centroid.y, sh.centroid.z});
    } catch (const PointLoadUncarried&) {
      refused = true;
    }
    CHECK(refused, "a line of nodes turned about its own line is refused");
    // y force, point along the line: the load turns ACROSS the line (about x).
    const Vec3 p{sh.centroid.x, sh.centroid.y, sh.centroid.z + 20.0};
    PointLoadShare sh2;
    const std::vector<NodalLoad> l = face_point_loads(g, line, Vec3{0, 5, 0}, p, &sh2);
    const Balance b = balance(g, l, Vec3{0, 5, 0}, p, sh2.centroid, 12.5);
    CHECK(b.force_err < kRel && b.moment_err < kRel,
          "the same line turned across itself is carried and balances");
    bool one = false;
    try {
      face_point_loads(g, {{node_id(g, 3, 3, 3), 1.0, Vec3{1, 0, 0}}}, Vec3{0, 5, 0},
                       Vec3{9, 9, 9});
    } catch (const PointLoadUncarried&) {
      one = true;
    }
    CHECK(one, "a single node with the point off it is refused");
  }
  // ---- The load case: a 20 mm cube held on -Z, loaded on +Z (and +X).
  {
    const StepModel model = make_cube(20.0);
    auto run = [&](std::vector<int> faces, bool point, Vec3 p) {
      ProductionLoadCase lc;
      lc.anchor_face_ids = {4};
      lc.minimize_plastic = true;
      ProductionLoadCase::LoadGroup gr;
      gr.face_ids = std::move(faces);
      gr.force = Vec3{40.0, -25.0, -100.0};
      gr.has_point = point;
      gr.point = p;
      lc.load_groups.push_back(gr);
      return build_production_loadcase(model, 16, lc);
    };
    const ProductionRunSetup today = run({5}, false, Vec3{});
    CHECK(!today.load_group_reports.empty() && !today.load_group_reports[0].has_point,
          "no point: the report carries none");
    const Vec3 F{40.0, -25.0, -100.0};
    const Vec3 p{10.0, 35.0, 60.0};
    const ProductionRunSetup s = run({5}, true, p);
    CHECK(s.load_group_reports.size() == 1 && s.load_group_reports[0].has_point,
          "a point: the report carries it");
    const LoadGroupReport& r = s.load_group_reports[0];
    const Balance b = balance(s.grid, s.options.external_loads, F, p, r.centroid, 20.0);
    std::printf("cube +Z: force %.2e, moment %.2e (relative); centroid (%.3f %.3f %.3f)\n",
                b.force_err, b.moment_err, r.centroid.x, r.centroid.y, r.centroid.z);
    CHECK(b.force_err < kRel && b.moment_err < kRel,
          "load case, one face: F and its moment about the point are carried exactly");
    CHECK(r.point_faces.size() == 1 && r.point_faces[0].face_id == 5 &&
              norm(Vec3{r.point_faces[0].force.x - F.x, r.point_faces[0].force.y - F.y,
                        r.point_faces[0].force.z - F.z}) < 1e-9 * norm(F),
          "the one picked face gets all of F");
    // (2) the point at the reported centroid: today's load case, bit for bit.
    const ProductionRunSetup c = run({5}, true, r.centroid);
    CHECK(same_loads(c.options.external_loads, today.options.external_loads),
          "load case: the point at the centroid gives today's external loads bit for bit");
    // The job's form: a zero move from the centre is today's load case, bit for bit.
    {
      ProductionLoadCase lc;
      lc.anchor_face_ids = {4};
      lc.minimize_plastic = true;
      ProductionLoadCase::LoadGroup gr;
      gr.face_ids = {5};
      gr.force = F;
      gr.has_point = true;
      gr.point_from_centre = true;
      lc.load_groups.push_back(gr);
      const ProductionRunSetup z = build_production_loadcase(model, 16, lc);
      CHECK(same_loads(z.options.external_loads, today.options.external_loads),
            "load case: a zero move gives today's external loads bit for bit");
      lc.load_groups[0].point = Vec3{p.x - r.centroid.x, p.y - r.centroid.y, p.z - r.centroid.z};
      const ProductionRunSetup mv = build_production_loadcase(model, 16, lc);
      const LoadGroupReport& rm = mv.load_group_reports[0];
      const Balance bm = balance(mv.grid, mv.options.external_loads, F, rm.point, rm.centroid, 20.0);
      CHECK(bm.force_err < kRel && bm.moment_err < kRel &&
                norm(Vec3{rm.point.x - p.x, rm.point.y - p.y, rm.point.z - p.z}) < 1e-9 * norm(p),
            "load case: a move from the centre acts at centre + move and balances");
    }
    // Two faces: their shares add up to F.
    const ProductionRunSetup two = run({5, 0}, true, p);
    const LoadGroupReport& r2 = two.load_group_reports[0];
    const Balance b2 = balance(two.grid, two.options.external_loads, F, p, r2.centroid, 20.0);
    Vec3 sum{0, 0, 0};
    for (const LoadGroupReport::PointFace& pf : r2.point_faces) {
      sum.x += pf.force.x; sum.y += pf.force.y; sum.z += pf.force.z;
    }
    std::printf("cube +Z +X: force %.2e, moment %.2e; +Z gets (%.2f %.2f %.2f) normal %.2f, "
                "+X gets (%.2f %.2f %.2f) normal %.2f\n",
                b2.force_err, b2.moment_err, r2.point_faces[0].force.x,
                r2.point_faces[0].force.y, r2.point_faces[0].force.z,
                r2.point_faces[0].normal_n, r2.point_faces[1].force.x,
                r2.point_faces[1].force.y, r2.point_faces[1].force.z,
                r2.point_faces[1].normal_n);
    CHECK(b2.force_err < kRel && b2.moment_err < kRel,
          "load case, two faces: F and its moment are carried exactly");
    CHECK(r2.point_faces.size() == 2 &&
              norm(Vec3{sum.x - F.x, sum.y - F.y, sum.z - F.z}) < 1e-6 * norm(F),
          "the two faces' shares add up to F");
    // The old voxel tagging cannot share by drawn area: a point load is refused.
    setenv("TOPOPT_FACE_LOADS", "voxel", 1);
    bool refused = false;
    try {
      run({5}, true, p);
    } catch (const JobError&) {
      refused = true;
    }
    unsetenv("TOPOPT_FACE_LOADS");
    CHECK(refused, "TOPOPT_FACE_LOADS=voxel with a point: refused with a reason");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
