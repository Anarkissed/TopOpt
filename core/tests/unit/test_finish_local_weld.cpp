// THE FINISH'S LOCAL WELD (12-11, plan-weld.md step 3): run_job.cpp weld_near_keeps, through finish_weld_for_test.
//
// A small part as the finish sees one: his plate (50 x 10 x 4 mm), two keep regions over its ends (reaching past its
// faces into the air, the inner face inside the plate), a bolt's Keep clear through the left one, and the design meshed
// as the finish meshes it (fine::mesh_tets, then thinned): the plate standing 0.3 mm proud, a rib on top running into
// both regions.
//   §1 the local weld runs (two clusters, no fall back), and its file is clean and one body;
//   §2 it is the whole-file weld's shape: the same volume within 1e-6, every vertex of each within 1e-4 mm of the
//      other's surface;
//   §3 a cluster whose box holds no surface and lies in the air: nothing welded there, the same file;
//   §4 the whole-file weld's memory check (check_whole_weld_memory): one plain sentence, a JobError, when the file
//      will not fit the memory free; nothing when it will, or when the memory free is unknown.

#include "topopt/fine_finish.hpp"
#include "topopt/finish.hpp"
#include "topopt/job.hpp"
#include "topopt/mesh_distance.hpp"
#include "topopt/mesh_thin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace topopt;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                           \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(cond)) {                                                 \
      ++g_failures;                                                \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                              \
  } while (0)

namespace {

double box_sdf(double x, double y, double z, const Vec3& lo, const Vec3& hi) {
  const double qx = std::max(lo.x - x, x - hi.x), qy = std::max(lo.y - y, y - hi.y), qz = std::max(lo.z - z, z - hi.z);
  const double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0), oz = std::max(qz, 0.0);
  return std::sqrt(ox * ox + oy * oy + oz * oz) + std::min(std::max({qx, qy, qz}), 0.0);
}

TriangleMesh box_mesh(const Vec3& lo, const Vec3& hi) {
  TriangleMesh m;
  for (int i = 0; i < 8; ++i) m.vertices.push_back({i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z});
  const int f[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                        {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
  for (const auto& t : f) m.triangles.push_back({t[0], t[1], t[2]});
  return m;
}

double volume(const TriangleMesh& m) {
  double v = 0.0;
  for (const auto& t : m.triangles) {
    const Vec3 &a = m.vertices[t[0]], &b = m.vertices[t[1]], &c = m.vertices[t[2]];
    v += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x);
  }
  return v / 6.0;
}

double furthest(const TriangleMesh& from, const TriangleMesh& to) {  // from's vertices to to's surface
  const MeshDistance d(to);
  double w = 0.0;
  for (const Vec3& v : from.vertices) w = std::max(w, d.unsigned_distance(v));
  return w;
}

KeepRegion keep_box(const Vec3& lo, const Vec3& hi) {
  KeepRegion k;
  k.min = lo, k.max = hi;
  return k;
}

}  // namespace

int main() {
  const Vec3 plo{0, 0, 0}, phi{50, 10, 4};
  const TriangleMesh part = box_mesh(plo, phi);
  // the design: the plate 0.3 mm proud, and a rib on top into both regions
  fine::Grid G;
  G.s = 0.25;
  G.nx = 220, G.ny = 60, G.nz = 60;
  G.o = {-2.4, -2.4, -2.4};
  fine::Field f(G.size());
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const double x = G.x(i), y = G.y(j), z = G.z(k);
        const double plate = box_sdf(x, y, z, plo, phi) - 0.3;
        const double rib = box_sdf(x, y, z, {5.0, 4.0, 3.0}, {45.0, 6.0, 10.0});
        f[G.at(i, j, k)] = static_cast<float>(std::min(plate, rib));
      }
  ThinStats ts;
  const TriangleMesh file = thin_mesh(fine::mesh_tets(f, G), ThinOptions{}, &ts);
  std::printf("the design: %lld -> %lld triangles\n", ts.triangles_in, ts.triangles_out);
  const std::vector<KeepRegion> keeps{keep_box({-1.0, -1.0, -1.0}, {8.0, 11.0, 5.0}),
                                      keep_box({42.0, -1.0, -1.0}, {51.0, 11.0, 5.0})};
  ClearanceGeometry bolt;
  bolt.kind = ClearanceKind::Bolt;
  bolt.valid = true;
  bolt.axis_point = {4.0, 5.0, 0.0};
  bolt.axis_dir = {0.0, 0.0, 1.0};
  bolt.radius = 1.5;
  bolt.t_lo = -2.0, bolt.t_hi = 12.0;
  const std::vector<ClearanceGeometry> clears{bolt};
  std::string nw, nl;
  const TriangleMesh whole = finish_weld_for_test(file, part, keeps, clears, 1.0, 0.25, 0.4, false, &nw);
  const TriangleMesh local = finish_weld_for_test(file, part, keeps, clears, 1.0, 0.25, 0.4, true, &nl);
  const WrittenAudit aw = audit_as_written(whole), al = audit_as_written(local);
  const double vw = volume(whole), vl = volume(local);
  const double dlw = furthest(local, whole), dwl = furthest(whole, local);
  std::printf("§1 local: %s\n§1 whole %zu triangles, %d body(ies), volume %.6f; local %zu triangles, %d body(ies), "
              "volume %.6f (%+.2e)\n§2 local's vertices to whole %.2e mm, whole's to local %.2e mm\n",
              nl.c_str(), whole.triangles.size(), aw.bodies, vw, local.triangles.size(), al.bodies, vl, (vl - vw) / vw,
              dlw, dwl);
  CHECK(nl.find("welded near 2 cluster(s)") == 0, "§1 the local weld ran in two clusters, no fall back");
  CHECK(!al.non_manifold_edges && !al.boundary_edges && !al.non_manifold_vertices, "§1 the local file is clean");
  CHECK(al.bodies == 1 && aw.bodies == 1, "§1 one body each");
  CHECK(std::fabs(vl - vw) <= 1e-6 * vw, "§2 the same volume within 1e-6");
  CHECK(dlw < 1e-4 && dwl < 1e-4, "§2 the same shape within 1e-4 mm both ways");
  CHECK(local.triangles.size() < file.triangles.size() * 2, "§2 no runaway cut");
  // §3 a keep region in the air, far from the design (its cluster's box holds nothing): the plate's own clusters as
  // before, this one empty
  {
    std::vector<KeepRegion> k3 = keeps;
    k3.push_back(keep_box({20.0, 30.0, 30.0}, {22.0, 32.0, 32.0}));
    const TriangleMesh part3 = part;
    std::string n3;
    const TriangleMesh l3 = finish_weld_for_test(file, part3, k3, clears, 1.0, 0.25, 0.4, true, &n3);
    const WrittenAudit a3 = audit_as_written(l3);
    std::printf("§3 %s; %d body(ies), volume %.6f\n", n3.c_str(), a3.bodies, volume(l3));
    CHECK(n3.find("welded near 3 cluster(s)") == 0, "§3 three clusters, no fall back");
    CHECK(a3.bodies == 1 && std::fabs(volume(l3) - vl) <= 1e-6 * vl, "§3 the empty cluster changes nothing");
  }
  // §4 the whole-file weld's memory check: 10 million triangles (about 9 GB) against 1 GB free
  {
    std::string msg;
    try {
      check_whole_weld_memory(10'000'000, 1024.0);
    } catch (const JobError& e) {
      msg = e.what();
    }
    std::printf("§4 the memory check says: %s\n", msg.c_str());
    CHECK(!msg.empty() && msg.find("free memory") != std::string::npos && msg.find('\n') == std::string::npos,
          "§4 too big for the memory free: one plain sentence, a JobError");
    bool quiet = true;
    try {
      check_whole_weld_memory(1'000'000, 1024.0);   // about 0.9 GB: fits
      check_whole_weld_memory(10'000'000, -1.0);    // the memory free unknown: no check
    } catch (const JobError&) {
      quiet = false;
    }
    CHECK(quiet, "§4 nothing said when it fits, or when the memory free is unknown");
    // §4b the iPad (TOSolver's review 12-12): the host says 8 GB free, the app's own room is 1.5 GB. The check reads the
    // smaller, so 2 million triangles (about 1.8 GB) stop with the sentence instead of the app being stopped by iOS.
    CHECK(weld_memory_available_mb(8192.0, 1536.0) == 1536.0 && weld_memory_available_mb(8192.0, -1.0) == 8192.0 &&
              weld_memory_available_mb(-1.0, 1536.0) == 1536.0 && weld_memory_available_mb(-1.0, -1.0) < 0.0,
          "§4b the smaller of the host's and the app's room; either unknown left out");
    std::string msg_ipad;
    try {
      check_whole_weld_memory(2'000'000, weld_memory_available_mb(8192.0, 1536.0));
    } catch (const JobError& e) {
      msg_ipad = e.what();
    }
    CHECK(!msg_ipad.empty(), "§4b the app's smaller room refuses where the host's alone would let it run");
    CHECK(app_memory_available_mb() < 0.0 || app_memory_available_mb() > 0.0, "§4b the app's room reads (-1 on the Mac)");
  }
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
