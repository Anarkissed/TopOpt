// THE FINISH'S THIN MESH (12-11, plan-weld.md step 1): topopt/mesh_thin.hpp.
//
//   §1 a finely meshed cube (each face 8 x 8 squares) thins to its 12 triangles, closed, its volume exact;
//   §2 a sphere meshed as the finish meshes (fine::mesh_tets): closed and manifold, far fewer triangles, and an
//      INDEPENDENT measure both ways (every new vertex, edge middle and triangle centre to the old surface; every old
//      vertex to the new surface, each by the exact distance) within the bound, the volume kept within 0.01 %;
//   §3 the same sphere in small tiles (a 6 mm cube, so it spans many): closed (the tiles meet exactly), every vertex
//      on a tile seam kept where it was, within the bound, and the same bytes when run again (deterministic);
//   §4 a zone kept as meshed (ThinOptions::fixed): every vertex there kept, closed.

#include "topopt/fine_finish.hpp"
#include "topopt/mesh_distance.hpp"
#include "topopt/mesh_thin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
#include <utility>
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

// Closed, manifold and consistently wound: every directed edge once, and its reverse once.
bool closed_manifold(const TriangleMesh& m) {
  std::map<std::pair<int, int>, int> e;
  for (const auto& t : m.triangles)
    for (int k = 0; k < 3; ++k) ++e[{t[k], t[(k + 1) % 3]}];
  for (const auto& [k, n] : e) {
    if (n != 1) return false;
    const auto r = e.find({k.second, k.first});
    if (r == e.end() || r->second != 1) return false;
  }
  return !m.triangles.empty();
}

double volume(const TriangleMesh& m) {
  double v = 0.0;
  for (const auto& t : m.triangles) {
    const Vec3 &a = m.vertices[t[0]], &b = m.vertices[t[1]], &c = m.vertices[t[2]];
    v += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x);
  }
  return v / 6.0;
}

// The furthest any new vertex, edge middle or triangle centre lies from `from`'s surface, and any of `from`'s
// vertices from the new one.
std::pair<double, double> both_ways(const TriangleMesh& from, const TriangleMesh& to) {
  const MeshDistance dfrom(from), dto(to);
  double fwd = 0.0, back = 0.0;
  for (const auto& t : to.triangles) {
    const Vec3 &a = to.vertices[t[0]], &b = to.vertices[t[1]], &c = to.vertices[t[2]];
    const Vec3 pts[7] = {a, b, c, {(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2},
                         {(b.x + c.x) / 2, (b.y + c.y) / 2, (b.z + c.z) / 2}, {(c.x + a.x) / 2, (c.y + a.y) / 2, (c.z + a.z) / 2},
                         {(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3}};
    for (const Vec3& p : pts) fwd = std::max(fwd, dfrom.unsigned_distance(p));
  }
  for (const Vec3& v : from.vertices) back = std::max(back, dto.unsigned_distance(v));
  return {fwd, back};
}

TriangleMesh cube(double side, int n) {
  TriangleMesh m;
  std::map<std::tuple<long, long, long>, int> id;  // welded on an integer lattice
  auto vert = [&](long i, long j, long k) {
    const auto key = std::make_tuple(i, j, k);
    const auto it = id.find(key);
    if (it != id.end()) return it->second;
    const int v = static_cast<int>(m.vertices.size());
    m.vertices.push_back({side * i / n, side * j / n, side * k / n});
    id[key] = v;
    return v;
  };
  // each face: (axis, side 0 / n), its two in-plane axes ordered so the normal points out
  for (int ax = 0; ax < 3; ++ax)
    for (int s = 0; s <= 1; ++s) {
      const int u = (ax + 1) % 3, w = (ax + 2) % 3;
      for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
          auto P = [&](int di, int dj) {
            long c[3];
            c[ax] = s ? n : 0, c[u] = i + di, c[w] = j + dj;
            return vert(c[0], c[1], c[2]);
          };
          const int p00 = P(0, 0), p10 = P(1, 0), p11 = P(1, 1), p01 = P(0, 1);
          if (s) m.triangles.push_back({p00, p10, p11}), m.triangles.push_back({p00, p11, p01});
          else m.triangles.push_back({p00, p11, p10}), m.triangles.push_back({p00, p01, p11});
        }
    }
  return m;
}

TriangleMesh sphere(double r, double s) {
  fine::Grid G;
  const int n = static_cast<int>(std::ceil(2.0 * r / s)) + 6;
  G.nx = G.ny = G.nz = n;
  G.s = s;
  G.o = {-0.5 * (n - 1) * s + 0.013, -0.5 * (n - 1) * s + 0.029, -0.5 * (n - 1) * s + 0.007};  // off the grid's symmetry
  fine::Field phi(G.size());
  for (int k = 0; k < n; ++k)
    for (int j = 0; j < n; ++j)
      for (int i = 0; i < n; ++i)
        phi[G.at(i, j, k)] = static_cast<float>(std::sqrt(G.x(i) * G.x(i) + G.y(j) * G.y(j) + G.z(k) * G.z(k)) - r);
  return fine::mesh_tets(phi, G);
}

}  // namespace

int main() {
  // §1 the cube
  {
    const TriangleMesh in = cube(10.0, 8);
    CHECK(closed_manifold(in), "§1 the input cube is closed");
    ThinStats st;
    const TriangleMesh out = thin_mesh(in, ThinOptions{}, &st);
    std::printf("§1 cube: %lld -> %lld triangles, %lld vertices, %lld collapses, %.3f s\n", st.triangles_in,
                st.triangles_out, st.vertices_out, st.collapses, st.seconds);
    CHECK(out.triangles.size() == 12, "§1 the cube thins to 12 triangles");
    CHECK(out.vertices.size() == 8, "§1 the cube keeps its 8 corners");
    CHECK(closed_manifold(out), "§1 the thinned cube is closed and manifold");
    CHECK(std::fabs(volume(out) - 1000.0) < 1e-9, "§1 the thinned cube's volume is exact");
  }
  // §2 the sphere, one tile
  const TriangleMesh ball = sphere(10.0, 0.2);
  CHECK(closed_manifold(ball), "§2 the meshed sphere is closed");
  const double v0 = volume(ball);
  {
    ThinStats st;
    const TriangleMesh out = thin_mesh(ball, ThinOptions{}, &st);
    const auto [fwd, back] = both_ways(ball, out);
    const double dv = (volume(out) - v0) / v0;
    std::printf("§2 sphere: %lld -> %lld triangles (%.1f %%), %lld collapses, refused %lld topology / %lld shape / %lld "
                "move; measured: new to old %.4f mm, old to new %.4f mm (own: %.4f / %.4f); volume %+.2e; %.2f s\n",
                st.triangles_in, st.triangles_out, 100.0 * st.triangles_out / st.triangles_in, st.collapses,
                st.refused_topology, st.refused_shape, st.refused_move, fwd, back, st.max_vertex_off_mm,
                st.max_original_off_mm, dv, st.seconds);
    CHECK(closed_manifold(out), "§2 the thinned sphere is closed and manifold");
    CHECK(st.triangles_out < st.triangles_in / 2, "§2 the sphere thins to under half its triangles");
    CHECK(fwd <= 0.035 + 1e-9, "§2 the new surface within 0.035 mm of the old");
    CHECK(back <= 0.035 + 1e-9, "§2 the old vertices within 0.035 mm of the new surface");
    CHECK(std::fabs(dv) < 1e-4, "§2 the volume kept within 0.01 %");
  }
  // §3 the sphere in 6 mm tiles
  {
    ThinOptions o;
    o.tile_mm = 6.0;
    ThinStats st;
    const TriangleMesh out = thin_mesh(ball, o, &st);
    const TriangleMesh again = thin_mesh(ball, o);
    const auto [fwd, back] = both_ways(ball, out);
    std::printf("§3 sphere in 6 mm tiles: %d tiles, %lld locked, %lld -> %lld triangles (%.1f %%); measured: new to old "
                "%.4f mm, old to new %.4f mm; %.2f s\n",
                st.tiles, st.locked, st.triangles_in, st.triangles_out, 100.0 * st.triangles_out / st.triangles_in, fwd,
                back, st.seconds);
    CHECK(st.tiles > 8, "§3 the sphere spans many tiles");
    CHECK(closed_manifold(out), "§3 the tiles meet: closed and manifold");
    CHECK(fwd <= 0.035 + 1e-9 && back <= 0.035 + 1e-9, "§3 within 0.035 mm both ways");
    // the seam vertices (on triangles of two tiles, the tiles counted as thin_mesh counts them) kept where they were
    Vec3 lo = ball.vertices[0];
    for (const Vec3& v : ball.vertices) lo.x = std::min(lo.x, v.x), lo.y = std::min(lo.y, v.y), lo.z = std::min(lo.z, v.z);
    std::vector<long> vt(ball.vertices.size(), -1);
    std::vector<char> seam(ball.vertices.size(), 0);
    for (const auto& t : ball.triangles) {
      const Vec3 &a = ball.vertices[t[0]], &b = ball.vertices[t[1]], &c = ball.vertices[t[2]];
      auto cell = [&](double s, double l) { return static_cast<long>(std::floor((s / 3.0 - l) / 6.0)); };
      const long key = cell(a.x + b.x + c.x, lo.x) + 1000 * (cell(a.y + b.y + c.y, lo.y) + 1000 * cell(a.z + b.z + c.z, lo.z));
      for (int k = 0; k < 3; ++k) {
        if (vt[t[k]] < 0) vt[t[k]] = key;
        else if (vt[t[k]] != key) seam[t[k]] = 1;
      }
    }
    std::set<std::tuple<double, double, double>> kept;
    for (const Vec3& v : out.vertices) kept.insert({v.x, v.y, v.z});
    long seams = 0, missing = 0;
    for (std::size_t v = 0; v < ball.vertices.size(); ++v)
      if (seam[v]) ++seams, missing += kept.count({ball.vertices[v].x, ball.vertices[v].y, ball.vertices[v].z}) ? 0 : 1;
    std::printf("§3 seam vertices %ld, missing from the output %ld\n", seams, missing);
    CHECK(seams > 0 && seams == st.locked, "§3 the seam vertices are the locked ones");
    CHECK(missing == 0, "§3 every seam vertex kept where it was");
    bool same = again.vertices.size() == out.vertices.size() && again.triangles == out.triangles;
    for (std::size_t v = 0; same && v < out.vertices.size(); ++v)
      same = again.vertices[v].x == out.vertices[v].x && again.vertices[v].y == out.vertices[v].y &&
             again.vertices[v].z == out.vertices[v].z;
    CHECK(same, "§3 the same bytes when run again");
  }
  // §4 a kept zone (x > 3 mm): every vertex there kept where it was, closed, still thinner elsewhere
  {
    ThinOptions o;
    o.fixed = [](const Vec3& p) { return p.x > 3.0; };
    ThinStats st;
    const TriangleMesh out = thin_mesh(ball, o, &st);
    std::set<std::tuple<double, double, double>> kept;
    for (const Vec3& v : out.vertices) kept.insert({v.x, v.y, v.z});
    long zone = 0, missing = 0;
    for (const Vec3& v : ball.vertices)
      if (v.x > 3.0) ++zone, missing += kept.count({v.x, v.y, v.z}) ? 0 : 1;
    std::printf("§4 a kept zone: %lld fixed, %ld in the zone, %ld missing; %lld -> %lld triangles\n", st.fixed, zone,
                missing, st.triangles_in, st.triangles_out);
    CHECK(st.fixed == zone && missing == 0, "§4 every vertex in the zone kept where it was");
    CHECK(closed_manifold(out), "§4 closed and manifold");
    CHECK(st.triangles_out < st.triangles_in, "§4 thinner elsewhere");
  }
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
