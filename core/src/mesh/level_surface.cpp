// level_surface.cpp -- see level_surface.hpp.
#include "topopt/level_surface.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <thread>

#include <memory>
#include <set>
#include <cstdint>
#include <unordered_map>

#include "topopt/finish.hpp"
#include "topopt/clearance.hpp"
#include "topopt/frozen_sets.hpp"
#include "topopt/keep_solids.hpp"
#include "topopt/mesh_distance.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/plsm_kernel.hpp"
#include "topopt/step.hpp"
#include "topopt/stl.hpp"

#ifdef TOPOPT_HAVE_MANIFOLD
#include "manifold/manifold.h"
#endif

namespace topopt {

namespace {
// Edges shorter than this are collapsed before a mesh is handed on (see
// mesh_level_surface). 0.2 um: ten float steps at 200 mm, far below a print.
constexpr double kAsWrittenTol = 2e-4;
}  // namespace

bool plsm_parse_basis(const std::string& s, PlsmBasisKind& out) {
  if (s == "gaussian") out = PlsmBasisKind::Gaussian;
  else if (s == "wendland" || s == "wendland_c2") out = PlsmBasisKind::Wendland;
  else if (s == "wendland_c4") out = PlsmBasisKind::WendlandC4;
  else if (s == "bspline") out = PlsmBasisKind::BSpline3;
  else return false;
  return true;
}

SurfaceSwitch to_surface_switch() {
  SurfaceSwitch s;
  // Release 27 flip: unset is "on", exactly as if TOPOPT_SURFACE=on were set;
  // only an explicit "off" (or any value not starting "on") keeps the old path.
  const char* v = std::getenv("TOPOPT_SURFACE");
  s.raw = v != nullptr ? v : "on";
  if (s.raw.rfind("on", 0) != 0) return s;
  s.on = true;
  std::vector<std::string> parts;
  std::stringstream ss(s.raw);
  for (std::string p; std::getline(ss, p, ':');) parts.push_back(p);
  if (parts.size() >= 2 && plsm_parse_basis(parts[1], s.basis)) s.basis_set = true;
  if (parts.size() >= 3) s.reach = std::atof(parts[2].c_str());
  if (parts.size() >= 4) {
    if (!parts[3].empty() && parts[3][0] == 'v') s.knot_voxels = std::atof(parts[3].c_str() + 1);
    else s.knot_line_widths = std::atof(parts[3].c_str());
  }
  // Default: the band-weighted fit (test A: B-spline worst 0.119 -> 0.049 mm at
  // two voxels, 0.075 -> 0.040 at 1.5; stages/stage-3-surfaces.md).
  s.fit_band_voxels = 1.5;
  if (parts.size() >= 5) s.fit_band_voxels = std::atof(parts[4].c_str());
  if (!(s.reach >= 1.0)) s.reach = 2.0;
  if (!(s.knot_line_widths >= 0.0)) s.knot_line_widths = 0.0;
  return s;
}

bool to_surface_on() { return to_surface_switch().on; }

double plsm_band_far_weight() {
  const char* v = std::getenv("TOPOPT_SURFACE_FAR_WEIGHT");
  return v != nullptr ? std::atof(v) : 0.01;
}

double PlsmFieldView::value(const Vec3& p, Vec3* grad) const {
  const double x = (p.x - origin.x) / h - 0.5;
  const double y = (p.y - origin.y) / h - 0.5;
  const double z = (p.z - origin.z) / h - 0.5;
  double g[3];
  const double v = plsm_value_grad(*lattice, basis, *alpha, x, y, z, grad ? g : nullptr);
  if (grad) *grad = Vec3{g[0] / h, g[1] / h, g[2] / h};
  return v;
}

TriangleMesh mesh_level_surface(const std::function<double(const Vec3&)>& f,
                                const Vec3& lo, const Vec3& hi, double cell_mm,
                                double tol_mm, LevelSurfaceStats* stats) {
  const auto t0 = std::chrono::steady_clock::now();
  TriangleMesh out;
#ifdef TOPOPT_HAVE_MANIFOLD
  long long n = 0;
  // Manifold's convention is positive INSIDE; ours is negative inside.
  auto sdf = [&](manifold::vec3 q) {
    ++n;
    return -f(Vec3{q.x, q.y, q.z});
  };
  const manifold::Box box(manifold::vec3(lo.x, lo.y, lo.z), manifold::vec3(hi.x, hi.y, hi.z));
  // The file stores float corners (about 2e-5 mm apart at 200 mm): edges shorter
  // than kAsWrittenTol are collapsed by Manifold itself, which keeps the solid
  // valid, so nothing meets in float that was apart in double.
  const manifold::Manifold M =
      manifold::Manifold::LevelSet(sdf, box, cell_mm, 0.0, tol_mm, /*canParallel=*/false)
          .SetTolerance(kAsWrittenTol);
  const manifold::MeshGL64 g = M.GetMeshGL64();
  out.vertices.reserve(g.NumVert());
  for (std::size_t v = 0; v < g.NumVert(); ++v)
    out.vertices.push_back({g.vertProperties[v * g.numProp], g.vertProperties[v * g.numProp + 1],
                            g.vertProperties[v * g.numProp + 2]});
  out.triangles.reserve(g.NumTri());
  for (std::size_t t = 0; t < g.NumTri(); ++t)
    out.triangles.push_back({static_cast<int>(g.triVerts[3 * t]),
                             static_cast<int>(g.triVerts[3 * t + 1]),
                             static_cast<int>(g.triVerts[3 * t + 2])});
  if (stats) {
    stats->evaluations = n;
    stats->used_manifold = true;
  }
#else
  (void)f; (void)lo; (void)hi; (void)cell_mm; (void)tol_mm;
#endif
  if (stats) {
    stats->vertices = static_cast<long long>(out.vertices.size());
    stats->triangles = static_cast<long long>(out.triangles.size());
    stats->seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  }
  return out;
}

SurfaceError surface_error(const TriangleMesh& m,
                           const std::function<double(const Vec3&)>& sd,
                           const Vec3& lo, const Vec3& hi, double ignore_mm) {
  SurfaceError e;
  double s2 = 0.0;
  auto take = [&](const Vec3& p) {
    if (p.x < lo.x || p.x > hi.x || p.y < lo.y || p.y > hi.y || p.z < lo.z || p.z > hi.z) return;
    const double d = std::fabs(sd(p));
    if (d > ignore_mm) return;
    e.worst = std::max(e.worst, d);
    s2 += d * d;
    ++e.points;
  };
  auto mid = [](const Vec3& a, const Vec3& b) {
    return Vec3{0.5 * (a.x + b.x), 0.5 * (a.y + b.y), 0.5 * (a.z + b.z)};
  };
  for (const Vec3& v : m.vertices) take(v);
  for (const auto& t : m.triangles) {
    const Vec3 &a = m.vertices[t[0]], &b = m.vertices[t[1]], &c = m.vertices[t[2]];
    take(Vec3{(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0, (a.z + b.z + c.z) / 3.0});
    take(mid(a, b));
    take(mid(b, c));
    take(mid(c, a));
  }
  if (e.points > 0) e.rms = std::sqrt(s2 / static_cast<double>(e.points));
  return e;
}

#ifdef TOPOPT_HAVE_MANIFOLD
namespace {
manifold::Manifold to_manifold64(const TriangleMesh& m) {
  manifold::MeshGL64 g;
  g.numProp = 3;
  g.vertProperties.reserve(3 * m.vertices.size());
  for (const Vec3& v : m.vertices) {
    g.vertProperties.push_back(v.x);
    g.vertProperties.push_back(v.y);
    g.vertProperties.push_back(v.z);
  }
  g.triVerts.reserve(3 * m.triangles.size());
  for (const auto& t : m.triangles)
    for (int k = 0; k < 3; ++k) g.triVerts.push_back(static_cast<uint64_t>(t[k]));
  return manifold::Manifold(g);
}
TriangleMesh from_manifold64(const manifold::Manifold& M) {
  const manifold::MeshGL64 g = M.GetMeshGL64();
  TriangleMesh out;
  out.vertices.reserve(g.NumVert());
  for (std::size_t v = 0; v < g.NumVert(); ++v)
    out.vertices.push_back({g.vertProperties[v * g.numProp], g.vertProperties[v * g.numProp + 1],
                            g.vertProperties[v * g.numProp + 2]});
  out.triangles.reserve(g.NumTri());
  for (std::size_t t = 0; t < g.NumTri(); ++t)
    out.triangles.push_back({static_cast<int>(g.triVerts[3 * t]),
                             static_cast<int>(g.triVerts[3 * t + 1]),
                             static_cast<int>(g.triVerts[3 * t + 2])});
  return out;
}
}  // namespace
#endif

TriangleMesh mesh_intersection(const TriangleMesh& a, const TriangleMesh& b, std::string* why) {
#ifdef TOPOPT_HAVE_MANIFOLD
  const manifold::Manifold A = to_manifold64(a), B = to_manifold64(b);
  if (A.Status() != manifold::Manifold::Error::NoError ||
      B.Status() != manifold::Manifold::Error::NoError) {
    if (why)
      *why = std::string("the ") +
             (A.Status() != manifold::Manifold::Error::NoError ? "surface" : "drawn part") +
             " mesh is not a closed manifold";
    return {};
  }
  return from_manifold64((A ^ B).SetTolerance(kAsWrittenTol));
#else
  (void)a; (void)b;
  if (why) *why = "this build has no Manifold";
  return {};
#endif
}

namespace {
// One frozen body by true distance: within `depth` of its own drawn triangles and
// inside its cuts. Value < 0 inside, clamped at `cap` far from it (far values
// never decide a surface).
struct FrozenBody {
  TriangleMesh tri;  // its own triangles (an open surface; unsigned distance only)
  std::unique_ptr<MeshDistance> dist;
  std::vector<RegionCut> cuts;
  double depth = 0.0;
  bool solid = true;
  Vec3 lo, hi;  // the triangles' box grown by depth + cap
  // Stage 3 (TOReview 11-28): the same faces on the import's own mesh, and a bound on
  // how far its distance can differ from the 0.01 mm one. Where the coarse distance is
  // beyond depth + cap + slack, the 0.01 mm distance is beyond depth + cap too, so the
  // value is `cap` either way (the cuts only raise it): the SAME value, without the
  // 0.01 mm query. Null without a coarse mesh (switch off).
  TriangleMesh tri_c;
  std::unique_ptr<MeshDistance> dist_c;
  double slack = 0.0;
  double value(const Vec3& p, double cap) const {
    if (p.x < lo.x || p.y < lo.y || p.z < lo.z || p.x > hi.x || p.y > hi.y || p.z > hi.z)
      return cap;
    if (dist_c && dist_c->unsigned_distance(p) - slack - depth >= cap) return cap;
    double v = dist->unsigned_distance(p) - depth;
    for (const RegionCut& c : cuts) {
      const double nn = std::sqrt(c.normal.x * c.normal.x + c.normal.y * c.normal.y +
                                  c.normal.z * c.normal.z);
      if (!(nn > 0.0)) continue;
      v = std::max(v, -((p.x - c.point.x) * c.normal.x + (p.y - c.point.y) * c.normal.y +
                        (p.z - c.point.z) * c.normal.z) / nn);
    }
    return std::min(v, cap);
  }
};

// The bodies of `sets`, each from the part's own triangles in the set (with the
// stage 3 switch on, the part's mesh is already the 0.01 mm one: step.cpp, I-02).
std::vector<FrozenBody> make_frozen_bodies(const std::vector<FrozenFaceSet>& sets,
                                           const StepModel& model, double cap) {
  std::vector<FrozenBody> out;
  // Each body's MeshDistance points at the body's own `tri`: the vector must never
  // reallocate after a body is placed, or every earlier pointer dangles.
  out.reserve(sets.size());
  // Sets without cuts that share a depth and a kind are one body: one distance
  // query instead of one per face (his stand: 91 sets, 47 s of queries).
  std::vector<FrozenFaceSet> merged;
  for (const FrozenFaceSet& fs : sets) {
    if (fs.triangles.empty() || !(fs.depth_mm > 0.0)) continue;
    bool joined = false;
    if (fs.cuts.empty())
      for (FrozenFaceSet& m : merged)
        if (m.cuts.empty() && m.solid == fs.solid && std::fabs(m.depth_mm - fs.depth_mm) < 1e-9) {
          m.triangles.insert(m.triangles.end(), fs.triangles.begin(), fs.triangles.end());
          joined = true;
          break;
        }
    if (!joined) merged.push_back(fs);
  }
  out.reserve(merged.size());
  for (const FrozenFaceSet& fs : merged) {
    FrozenBody b;
    b.cuts = fs.cuts;
    b.depth = fs.depth_mm;
    b.solid = fs.solid;
    const TriangleMesh& src = model.mesh;
    const std::vector<int>& pick = fs.triangles;
    std::map<int, int> remap;
    for (int t : pick) {
      if (t < 0 || t >= static_cast<int>(src.triangles.size())) continue;
      std::array<int, 3> tri{};
      for (int c = 0; c < 3; ++c) {
        const int vi = src.triangles[static_cast<std::size_t>(t)][c];
        auto it = remap.find(vi);
        if (it == remap.end()) {
          it = remap.emplace(vi, static_cast<int>(b.tri.vertices.size())).first;
          b.tri.vertices.push_back(src.vertices[static_cast<std::size_t>(vi)]);
        }
        tri[c] = it->second;
      }
      b.tri.triangles.push_back(tri);
    }
    if (b.tri.triangles.empty()) continue;
    bounding_box(b.tri, b.lo, b.hi);
    const double g = b.depth + cap;
    b.lo = Vec3{b.lo.x - g, b.lo.y - g, b.lo.z - g};
    b.hi = Vec3{b.hi.x + g, b.hi.y + g, b.hi.z + g};
    // The same faces on the import's own mesh, picked by face id (step.cpp keeps it
    // with the switch on). slack: both meshes lie within their chords of the drawn
    // faces, so their distances differ by at most the sum; doubled for margin.
    if (!model.coarse_mesh.empty()) {
      std::vector<char> want;
      for (int t : pick) {
        if (t < 0 || t >= static_cast<int>(model.triangle_face.size())) continue;
        const int f = model.triangle_face[static_cast<std::size_t>(t)];
        if (f < 0) continue;
        if (static_cast<std::size_t>(f) >= want.size()) want.resize(static_cast<std::size_t>(f) + 1, 0);
        want[static_cast<std::size_t>(f)] = 1;
      }
      const TriangleMesh& cs = model.coarse_mesh;
      std::map<int, int> cremap;
      for (std::size_t t = 0; t < model.coarse_triangle_face.size() && t < cs.triangles.size(); ++t) {
        const int f = model.coarse_triangle_face[t];
        if (f < 0 || static_cast<std::size_t>(f) >= want.size() || !want[static_cast<std::size_t>(f)]) continue;
        std::array<int, 3> tri{};
        for (int c = 0; c < 3; ++c) {
          const int vi = cs.triangles[t][c];
          auto it = cremap.find(vi);
          if (it == cremap.end()) {
            it = cremap.emplace(vi, static_cast<int>(b.tri_c.vertices.size())).first;
            b.tri_c.vertices.push_back(cs.vertices[static_cast<std::size_t>(vi)]);
          }
          tri[c] = it->second;
        }
        b.tri_c.triangles.push_back(tri);
      }
      b.slack = 2.0 * (model.coarse_chord_mm + 0.01);
    }
    out.push_back(std::move(b));
    out.back().dist = std::make_unique<MeshDistance>(out.back().tri);
    if (!out.back().tri_c.triangles.empty())
      out.back().dist_c = std::make_unique<MeshDistance>(out.back().tri_c);
  }
  return out;
}
}  // namespace

namespace {
// ★ PINCHES. Where the surface pinches to zero thickness (a saddle of the field
// that the mesher snapped onto a grid point), Manifold keeps one point per sheet:
// valid in double, but the copies share one float position, and a file read by
// position has four triangles on an edge there. Each copy moves 1 um INTO its own
// solid (against its normal): the zero-thickness joint, which no print holds,
// becomes a 2 um gap. Returns how many copies moved.
int unpinch_as_written(TriangleMesh& m) {
  struct Key {
    float x, y, z;
    bool operator<(const Key& o) const {
      return x != o.x ? x < o.x : (y != o.y ? y < o.y : z < o.z);
    }
  };
  std::map<Key, std::vector<int>> at;
  for (std::size_t v = 0; v < m.vertices.size(); ++v) {
    const Vec3& p = m.vertices[v];
    at[Key{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}]
        .push_back(static_cast<int>(v));
  }
  std::vector<Vec3> nrm(m.vertices.size(), Vec3{0, 0, 0});
  bool need = false;
  for (const auto& kv : at) need = need || kv.second.size() > 1;
  if (!need) return 0;
  for (const auto& t : m.triangles) {
    const Vec3 &a = m.vertices[t[0]], &b = m.vertices[t[1]], &c = m.vertices[t[2]];
    const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, w{c.x - a.x, c.y - a.y, c.z - a.z};
    const Vec3 n{u.y * w.z - u.z * w.y, u.z * w.x - u.x * w.z, u.x * w.y - u.y * w.x};
    for (int k = 0; k < 3; ++k) {
      Vec3& q = nrm[static_cast<std::size_t>(t[k])];
      q = Vec3{q.x + n.x, q.y + n.y, q.z + n.z};
    }
  }
  constexpr double kStep = 1e-3;  // mm
  int moved = 0;
  for (const auto& kv : at) {
    if (kv.second.size() < 2) continue;
    for (int v : kv.second) {
      const Vec3& n = nrm[static_cast<std::size_t>(v)];
      const double len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
      if (!(len > 0.0)) continue;
      Vec3& p = m.vertices[static_cast<std::size_t>(v)];
      p = Vec3{p.x - kStep * n.x / len, p.y - kStep * n.y / len, p.z - kStep * n.z / len};
      ++moved;
    }
  }
  return moved;
}
}  // namespace

int split_shared_edges_as_written(TriangleMesh& m) {
  auto key = [](int a, int b) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(std::min(a, b))) << 32) |
           static_cast<std::uint32_t>(std::max(a, b));
  };
  auto edge_uses = [&]() {
    std::unordered_map<std::uint64_t, int> u;
    u.reserve(m.triangles.size() * 2);
    for (const auto& t : m.triangles)
      for (int e = 0; e < 3; ++e) ++u[key(t[e], t[(e + 1) % 3])];
    return u;
  };
  std::unordered_map<std::uint64_t, int> uses = edge_uses();
  std::set<int> corners;  // ascending: the same order, and the same file, every time
  for (const auto& kv : uses)
    if (kv.second > 2) {
      corners.insert(static_cast<int>(kv.first >> 32));
      corners.insert(static_cast<int>(kv.first & 0xffffffffu));
    }
  if (corners.empty()) return 0;
  std::vector<std::vector<int>> inc(m.vertices.size());
  for (std::size_t t = 0; t < m.triangles.size(); ++t)
    for (int k = 0; k < 3; ++k)
      inc[static_cast<std::size_t>(m.triangles[t][k])].push_back(static_cast<int>(t));
  constexpr double kStep = 1e-3;  // mm, as unpinch_as_written
  int added = 0;
  for (int v : corners) {
    uses = edge_uses();  // the previous corner's split changed the counts
    const std::vector<int> ts = inc[static_cast<std::size_t>(v)];
    std::vector<int> par(ts.size());
    for (std::size_t i = 0; i < ts.size(); ++i) par[i] = static_cast<int>(i);
    auto find = [&](int x) {
      while (par[static_cast<std::size_t>(x)] != x) x = par[static_cast<std::size_t>(x)];
      return x;
    };
    // Two of v's triangles are in one fan when they share an edge (v, w) that exactly two
    // triangles use. A triangle that no longer holds v (an earlier copy took it) is skipped.
    auto holds = [&](int t, int x) {
      const auto& tri = m.triangles[static_cast<std::size_t>(t)];
      return tri[0] == x || tri[1] == x || tri[2] == x;
    };
    for (std::size_t i = 0; i < ts.size(); ++i)
      for (std::size_t j = i + 1; j < ts.size(); ++j) {
        if (!holds(ts[i], v) || !holds(ts[j], v)) continue;
        const auto& a = m.triangles[static_cast<std::size_t>(ts[i])];
        for (int ka = 0; ka < 3; ++ka) {
          const int w = a[ka];
          if (w == v || !holds(ts[j], w)) continue;
          const auto it = uses.find(key(v, w));
          if (it != uses.end() && it->second == 2) {
            const int ri = find(static_cast<int>(i)), rj = find(static_cast<int>(j));
            if (ri != rj) par[static_cast<std::size_t>(std::max(ri, rj))] = std::min(ri, rj);
          }
        }
      }
    std::vector<int> roots;  // fans in the order of their first triangle
    std::vector<std::vector<int>> fans;
    for (std::size_t i = 0; i < ts.size(); ++i) {
      if (!holds(ts[i], v)) continue;
      const int r = find(static_cast<int>(i));
      std::size_t f = 0;
      while (f < roots.size() && roots[f] != r) ++f;
      if (f == roots.size()) {
        roots.push_back(r);
        fans.emplace_back();
      }
      fans[f].push_back(ts[i]);
    }
    if (fans.size() < 2) continue;
    const Vec3 p = m.vertices[static_cast<std::size_t>(v)];
    for (std::size_t f = 0; f < fans.size(); ++f) {
      Vec3 n{0, 0, 0};
      for (int t : fans[f]) {
        const auto& tri = m.triangles[static_cast<std::size_t>(t)];
        const Vec3& a = m.vertices[static_cast<std::size_t>(tri[0])];
        const Vec3& b = m.vertices[static_cast<std::size_t>(tri[1])];
        const Vec3& c = m.vertices[static_cast<std::size_t>(tri[2])];
        const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, w{c.x - a.x, c.y - a.y, c.z - a.z};
        n = Vec3{n.x + u.y * w.z - u.z * w.y, n.y + u.z * w.x - u.x * w.z,
                 n.z + u.x * w.y - u.y * w.x};
      }
      int id = v;
      if (f > 0) {  // the first fan keeps v; every other fan gets its own copy
        id = static_cast<int>(m.vertices.size());
        m.vertices.push_back(p);
        ++added;
        for (int t : fans[f])
          for (int k = 0; k < 3; ++k)
            if (m.triangles[static_cast<std::size_t>(t)][k] == v)
              m.triangles[static_cast<std::size_t>(t)][k] = id;
      }
      const double len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
      if (len > 0.0)
        m.vertices[static_cast<std::size_t>(id)] =
            Vec3{p.x - kStep * n.x / len, p.y - kStep * n.y / len, p.z - kStep * n.z / len};
    }
  }
  return added;
}

TriangleMesh function_surface_mesh(const MinimizePlasticVariant& v, const VoxelGrid& sg,
                                   const TriangleMesh& part, int smooth_factor,
                                   double printed_iso, std::string* why,
                                   FunctionSurfaceReport* rep,
                                   const std::vector<FrozenFaceSet>* frozen,
                                   const StepModel* model,
                                   const std::vector<KeepRegion>* keeps,
                                   const TriangleMesh* keep_solid,
                                   const DesignBox* box,
                                   const TriangleMesh* box_cut,
                                   double neck_line_mm) {
  FunctionSurfaceReport local;
  FunctionSurfaceReport& R = rep ? *rep : local;
  R = FunctionSurfaceReport{};
  auto fail = [&](const char* w) {
    if (why) *why = w;
    return TriangleMesh{};
  };
  const std::size_t n = sg.voxel_count();
  const std::vector<double>& rho = v.optimization.physical_density;
  if (v.plsm_alpha.empty()) return fail("the version has no analytic design");
  if (part.triangles.empty()) return fail("there is no drawn part");
  if (rho.size() != n) return fail("the density does not match the grid");
  const int nx = sg.nx, ny = sg.ny, nz = sg.nz;
  const double h = sg.spacing;
  const Vec3 o = sg.origin;
  const Vec3 top{o.x + nx * h, o.y + ny * h, o.z + nz * h};
  {  // A design-box run prints outside the drawn part: not this path (yet). Its
     // grid tags material more than a voxel outside the part's box; a run on the
     // part alone tags only voxels whose centre is inside the part.
    Vec3 lo, hi;
    bounding_box(part, lo, hi);
    if (box != nullptr) {  // the run may grow inside its box: the domain is part + box
      lo = Vec3{std::min(lo.x, box->min.x), std::min(lo.y, box->min.y), std::min(lo.z, box->min.z)};
      hi = Vec3{std::max(hi.x, box->max.x), std::max(hi.y, box->max.y), std::max(hi.z, box->max.z)};
    }
    for (int kz = 0; kz < nz; ++kz)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          if (sg.tags[(static_cast<std::size_t>(kz) * ny + j) * nx + i] == VoxelTag::Empty) continue;
          const Vec3 c = sg.voxel_center(i, j, kz);
          if (c.x < lo.x - h || c.y < lo.y - h || c.z < lo.z - h || c.x > hi.x + h ||
              c.y > hi.y + h || c.z > hi.z + h)
            return fail("a design-box run (material outside the drawn part)");
        }
  }
  const PlsmKnotLattice& L = v.plsm_lattice;
  const PlsmBasisKind B = v.plsm_basis_kind;
  const std::vector<double>& alpha = v.plsm_alpha;
  // REMOVE ONLY (trial; MinimizePlasticVariant::plsm_limit): the run held phi at or above its
  // limit map on the volume fraction's sub-cell samples (x = i + (p + 0.5)/k - 0.5 in cell i), so
  // the surface is max(phi, the map), the map read between samples by trilinear interpolation on
  // that sample lattice (exact at the samples). Cells the run never sampled (kept parts, keep-outs,
  // outside the space) take the value of the nearest sampled point (breadth-first, face steps), so
  // the map is continuous everywhere: a map that stopped at the sampled cells left a jump there, and
  // a jump in the field makes a wall in the mesh (the first smoke test: 11 edges shared by three
  // triangles on the box bottom). Kept parts, keep-outs and the box are applied after, as always.
  // Empty: phi as always.
  const int lk = v.plsm_limit_k;
  const bool lim_on = !v.plsm_limit.empty() && lk > 0 && v.plsm_limit_slot.size() == n;
  const long LX = static_cast<long>(nx) * lk, LY = static_cast<long>(ny) * lk, LZ = static_cast<long>(nz) * lk;
  std::vector<double> lim_dense;
  if (lim_on) {
    const std::size_t N = static_cast<std::size_t>(LX) * static_cast<std::size_t>(LY) * static_cast<std::size_t>(LZ);
    const std::size_t kk = static_cast<std::size_t>(lk) * lk * lk;
    lim_dense.assign(N, 0.0);
    std::vector<char> have(N, 0);
    std::vector<std::size_t> queue;
    queue.reserve(N);
    for (std::size_t c = 0; c < n; ++c) {
      const int slot = v.plsm_limit_slot[c];
      if (slot < 0) continue;
      const long ci = static_cast<long>(c % nx), cj = static_cast<long>((c / nx) % ny),
                 ck = static_cast<long>(c / (static_cast<std::size_t>(nx) * ny));
      for (int r3 = 0; r3 < lk; ++r3)
        for (int q3 = 0; q3 < lk; ++q3)
          for (int p3 = 0; p3 < lk; ++p3) {
            const std::size_t d = (static_cast<std::size_t>(ck * lk + r3) * LY + (cj * lk + q3)) * LX + (ci * lk + p3);
            lim_dense[d] = v.plsm_limit[static_cast<std::size_t>(slot) * kk + (static_cast<std::size_t>(r3) * lk + q3) * lk + p3];
            have[d] = 1;
          }
    }
    for (std::size_t d = 0; d < N; ++d)
      if (have[d]) queue.push_back(d);
    for (std::size_t q = 0; q < queue.size(); ++q) {
      const std::size_t d = queue[q];
      const long x = static_cast<long>(d % LX), y = static_cast<long>((d / LX) % LY), z = static_cast<long>(d / (LX * LY));
      const long nb[6][3] = {{x - 1, y, z}, {x + 1, y, z}, {x, y - 1, z}, {x, y + 1, z}, {x, y, z - 1}, {x, y, z + 1}};
      for (const auto& e : nb) {
        if (e[0] < 0 || e[1] < 0 || e[2] < 0 || e[0] >= LX || e[1] >= LY || e[2] >= LZ) continue;
        const std::size_t m = (static_cast<std::size_t>(e[2]) * LY + e[1]) * LX + e[0];
        if (have[m]) continue;
        have[m] = 1;
        lim_dense[m] = lim_dense[d];
        queue.push_back(m);
      }
    }
  }
  auto lim_at = [&](double x, double y, double z) {
    const double fx = (x + 0.5) * lk - 0.5, fy = (y + 0.5) * lk - 0.5, fz = (z + 0.5) * lk - 0.5;
    auto axis = [](double f, long m, long& i0, double& t) {
      i0 = std::min(m - 2, std::max(0L, static_cast<long>(std::floor(f))));
      t = std::min(1.0, std::max(0.0, f - i0));
    };
    long ax, ay, az;
    double tx, ty, tz;
    axis(fx, LX, ax, tx);
    axis(fy, LY, ay, ty);
    axis(fz, LZ, az, tz);
    double acc = 0.0;
    for (int c = 0; c < 2; ++c)
      for (int b = 0; b < 2; ++b)
        for (int a = 0; a < 2; ++a)
          acc += (a ? tx : 1.0 - tx) * (b ? ty : 1.0 - ty) * (c ? tz : 1.0 - tz) *
                 lim_dense[(static_cast<std::size_t>(az + c) * LY + (ay + b)) * LX + (ax + a)];
    return acc;
  };
  // ★ THE CAREFUL STEP'S FILE (stage 7, 12-13; MinimizePlasticVariant::plsm_kept_phi): in a kept
  // voxel whose surface a drawn body makes (the voxels the stamps below leave to it: its centre in a
  // declared frozen body, or in a keep region with its solid), the field is what the old re-fit made
  // phi there, from the skin in the design voxels: within its band (fit_band_voxels, 1.5 cubes) of
  // that skin phi's own surface (its target there was phi renormalised: the same zero set), beyond it
  // the clamped distance D (read trilinearly between voxel centres). As one continuous field:
  // min(max(phi, D - b), D + b), b the band, so the two never meet in a step (D alone, everywhere,
  // moved the skin where the design meets a kept body by up to a voxel: notches on his stand's
  // bosses, his bracket's plate face 0.6 mm out). There phi is read by nothing else (a careful step
  // re-fits only as a backstop, so it drifts with the knots that carry the skin nearby) and the body's
  // surface is min(field, body): phi under zero past the body printed a lump on it (his stand at 64,
  // step 2: a kept cell beside a screw column, phi +4.1 at round 11, -0.22 mm at the end; about 1 mm
  // proud of the column), phi over zero a pocket in a fillet (his motor mount at 32, step 2).
  // Every other sample: phi as always.
  const bool kept_on = v.plsm_kept_phi.size() == n && v.plsm_kept_cells.size() == n;
  const double kept_band = kept_on ? std::max(0.0, to_surface_switch().fit_band_voxels) * h : 0.0;
  std::vector<char> kept_owned;  // filled below, once the frozen bodies are made
  auto kept_at = [&](double x, double y, double z) {
    auto axis = [](double f, int m, int& i0, double& t) {
      i0 = std::min(std::max(0, m - 2), std::max(0, static_cast<int>(std::floor(f))));
      t = m < 2 ? 0.0 : std::min(1.0, std::max(0.0, f - i0));
    };
    int ax, ay, az;
    double tx, ty, tz;
    axis(x, nx, ax, tx);
    axis(y, ny, ay, ty);
    axis(z, nz, az, tz);
    double acc = 0.0;
    for (int c = 0; c < 2; ++c)
      for (int b = 0; b < 2; ++b)
        for (int a = 0; a < 2; ++a) {
          const int ii = std::min(ax + a, nx - 1), jj = std::min(ay + b, ny - 1), kk = std::min(az + c, nz - 1);
          acc += (a ? tx : 1.0 - tx) * (b ? ty : 1.0 - ty) * (c ? tz : 1.0 - tz) *
                 v.plsm_kept_phi[(static_cast<std::size_t>(kk) * ny + jj) * nx + ii];
        }
    return acc;
  };
  auto phi_vox = [&](double x, double y, double z) {  // voxel coordinates
    if (!kept_owned.empty()) {  // the voxel holding the sample (centres at integers)
      const double fi = std::floor(x + 0.5), fj = std::floor(y + 0.5), fk = std::floor(z + 0.5);
      if (fi >= 0.0 && fj >= 0.0 && fk >= 0.0 && fi < nx && fj < ny && fk < nz) {
        const std::size_t c = (static_cast<std::size_t>(fk) * ny + static_cast<std::size_t>(fj)) * nx +
                              static_cast<std::size_t>(fi);
        if (kept_owned[c]) {
          const double d = kept_at(x, y, z);
          return std::min(std::max(plsm_value_grad(L, B, alpha, x, y, z, nullptr), d - kept_band), d + kept_band);
        }
      }
    }
    const double f = plsm_value_grad(L, B, alpha, x, y, z, nullptr);
    return lim_on ? std::max(f, lim_at(x, y, z)) : f;
  };

  // 0) The frozen bodies the run declared as drawn-face geometry, by true distance.
  const double cap = 2.0 * h;
  std::vector<FrozenBody> bodies;
  if (frozen != nullptr && model != nullptr && !frozen->empty())
    bodies = make_frozen_bodies(*frozen, *model, cap);
  R.frozen_sets = static_cast<int>(bodies.size());
  auto exact_set = [&](const Vec3& p, bool solid) {
    double f = cap;
    for (const FrozenBody& b : bodies)
      if (b.solid == solid) f = std::min(f, b.value(p, cap));
    return f;
  };
  // ★ SPEED (his Top Motor Mount at res 32: 56-238 s of exact distance queries). The
  // exact distance is taken once per node of a lattice at the mesh's own cell size,
  // only at the nodes something asks for, and blended trilinearly between them:
  // exact on a flat protected face (a distance to a plane is linear), about 0.01 mm
  // on a curved one at this cell.
  const double fc = h / static_cast<double>(std::max(1, smooth_factor));
  const Vec3 f0{o.x - 2 * h, o.y - 2 * h, o.z - 2 * h};
  const int fx = static_cast<int>(std::ceil((top.x + 2 * h - f0.x) / fc)) + 1,
            fy = static_cast<int>(std::ceil((top.y + 2 * h - f0.y) / fc)) + 1,
            fz = static_cast<int>(std::ceil((top.z + 2 * h - f0.z) / fc)) + 1;
  std::vector<float> cache_s, cache_v;
  auto lattice_set = [&](const Vec3& p, bool solid) {
    std::vector<float>& cache = solid ? cache_s : cache_v;
    if (cache.empty())
      cache.assign(static_cast<std::size_t>(fx) * fy * fz, std::numeric_limits<float>::quiet_NaN());
    const double x = (p.x - f0.x) / fc, y = (p.y - f0.y) / fc, z = (p.z - f0.z) / fc;
    const int i = std::min(std::max(static_cast<int>(std::floor(x)), 0), fx - 2);
    const int j = std::min(std::max(static_cast<int>(std::floor(y)), 0), fy - 2);
    const int k = std::min(std::max(static_cast<int>(std::floor(z)), 0), fz - 2);
    const double tx = x - i, ty = y - j, tz = z - k;
    double acc = 0.0;
    for (int c = 0; c < 8; ++c) {
      const int a = i + (c & 1), b = j + ((c >> 1) & 1), d = k + ((c >> 2) & 1);
      float& v = cache[(static_cast<std::size_t>(d) * fy + b) * fx + a];
      if (std::isnan(v))
        v = static_cast<float>(exact_set(Vec3{f0.x + a * fc, f0.y + b * fc, f0.z + d * fc}, solid));
      acc += v * ((c & 1) ? tx : 1 - tx) * (((c >> 1) & 1) ? ty : 1 - ty) * (((c >> 2) & 1) ? tz : 1 - tz);
    }
    return acc;
  };
  // A frozen body is "everything OF THE PART within this true distance of the
  // triangles" (frozen_sets.hpp), as the mask freezes only part voxels. The band
  // alone is two-sided: on a design-box run, whose domain reaches past the part, its
  // air-side half printed (his stand, stage 1 + 3: rounded caps over the bolts' keep
  // layers, proud of his slanted face). So the band is held to the part by the part's
  // own signed distance (closed, wound outward; MeshDistance measures that, > 0
  // inside), max(band, -sd): the exact intersection, taken at each point (the side of
  // the body's own faces alone cannot tell where its patch ends: a countersink's rim)
  // and only where the band is solid (elsewhere the max cannot change the answer).
  // ONLY on a design-box run: without a box the one cut by the drawn part trims the
  // band exactly, and a band ending ON the part's other faces would leave its corner
  // there to the mesher, which rounds it by about a cell (test B: 1 mm at the bore).
  std::unique_ptr<MeshDistance> part_sd;
  if (!bodies.empty() && box != nullptr) part_sd = std::make_unique<MeshDistance>(part);
  auto of_the_part = [&](double v, const Vec3& p) {
    return v < 0.0 && part_sd ? std::max(v, -part_sd->signed_distance(p)) : v;
  };
  auto frozen_solid = [&](const Vec3& p) { return of_the_part(lattice_set(p, true), p); };
  auto frozen_void = [&](const Vec3& p) { return of_the_part(lattice_set(p, false), p); };
  bool any_solid_body = false, any_void_body = false;
  for (const FrozenBody& b : bodies) (b.solid ? any_solid_body : any_void_body) = true;
  if (kept_on) {  // the kept voxels the stamps below leave to a body: the same two tests, in the same order
    std::vector<char> owned(n, 0);
    long long cells = 0, flipped = 0, flipped_solid = 0;
    for (int kz = 0; kz < nz; ++kz)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          const std::size_t c = (static_cast<std::size_t>(kz) * ny + j) * nx + i;
          if (!v.plsm_kept_cells[c] || sg.tags[c] == VoxelTag::Empty || rho[c] < 1.0 - 1e-9) continue;
          const Vec3 p = sg.voxel_center(i, j, kz);
          bool by_body = any_solid_body && frozen_solid(p) <= 0.0;
          if (!by_body && keeps != nullptr && keep_solid != nullptr)
            for (const KeepRegion& kr : *keeps) by_body = by_body || kr.contains(p);
          if (!by_body) continue;
          owned[c] = 1;
          ++cells;
          const double f = plsm_value_grad(L, B, alpha, i, j, kz, nullptr), d = v.plsm_kept_phi[c];
          if ((f < 0.0) != (std::min(std::max(f, d - kept_band), d + kept_band) < 0.0)) {
            ++flipped;
            if (f < 0.0) ++flipped_solid;
          }
        }
    if (cells > 0) kept_owned.swap(owned);
    std::fprintf(stderr,
                 "[surface] the careful step's file: %lld kept voxels a drawn body makes read phi within %.2f mm of "
                 "the design skin, its distance beyond (%lld of them of the other sign at the centre, %lld were "
                 "under zero)\n",
                 cells, kept_band, flipped, flipped_solid);
  }

  // 1) The stamped voxels the function does not explain, sample for sample on the
  //    optimiser's own sub-cell lattice (plsm_frac.hpp: x = i + (p + 0.5)/k - 0.5).
  //    A cell is stamped solid when its density is 1 and some sample of phi is not
  //    solid; stamped void when its density is the floor and some sample is solid.
  const int k = v.plsm_frac_samples > 0 ? v.plsm_frac_samples : 4;
  double rho_lo = 1.0;
  for (std::size_t c = 0; c < n; ++c)
    if (sg.tags[c] != VoxelTag::Empty) rho_lo = std::min(rho_lo, rho[c]);
  std::vector<char> st_solid(n, 0), st_void(n, 0);
  for (int kz = 0; kz < nz; ++kz)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        const std::size_t c = (static_cast<std::size_t>(kz) * ny + j) * nx + i;
        if (sg.tags[c] == VoxelTag::Empty) continue;
        const bool full = rho[c] >= 1.0 - 1e-9;
        const bool none = rho[c] <= rho_lo + 1e-12 && rho_lo < 0.5;
        if (!full && !none) continue;
        // A voxel a declared frozen body holds (its centre inside the body, the
        // rule the mask was made by) is that body's, by true distance, not a stamp.
        if (any_solid_body && full && frozen_solid(sg.voxel_center(i, j, kz)) <= 0.0) continue;
        if (any_void_body && none && frozen_void(sg.voxel_center(i, j, kz)) <= 0.0) continue;
        if (full && keeps != nullptr && keep_solid != nullptr) {  // the keep solid's own
          bool in_keep = false;
          const Vec3 c = sg.voxel_center(i, j, kz);
          for (const KeepRegion& kr : *keeps) in_keep = in_keep || kr.contains(c);
          if (in_keep) continue;
        }
        // The first sample that contradicts the stamp decides; most cells read all.
        bool stamped = false;
        for (int r = 0; r < k && !stamped; ++r)
          for (int q = 0; q < k && !stamped; ++q)
            for (int p = 0; p < k && !stamped; ++p) {
              const bool solid = phi_vox(i + (p + 0.5) / k - 0.5, j + (q + 0.5) / k - 0.5,
                                         kz + (r + 0.5) / k - 0.5) < 0.0;
              stamped = full ? !solid : solid;
            }
        if (stamped) (full ? st_solid : st_void)[c] = 1;
      }
  // A stamped region on the drawn surface reaches two voxels past it, so the cut by
  // the drawn part, not the voxel, makes that face. Both kinds: a stamped VOID that
  // stopped at its own 0.5 level would leave a skin of the function between it and
  // the drawn face -- where a bolt's Keep clear meets the drawn bolt hole, that skin
  // closes the clearance off (his stand, stage 1 + 3: "A Keep clear is sealed inside
  // the part"); carried past the face, the clearance opens where the voxels open it.
  auto grow_past_drawn_faces = [&](std::vector<char>& set) {
    for (int pass = 0; pass < 2; ++pass) {
      std::vector<char> grow = set;
      for (int kz = 0; kz < nz; ++kz)
        for (int j = 0; j < ny; ++j)
          for (int i = 0; i < nx; ++i) {
            const std::size_t c = (static_cast<std::size_t>(kz) * ny + j) * nx + i;
            if (set[c] || sg.tags[c] != VoxelTag::Empty) continue;
            const int d[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            for (const auto& e : d) {
              const int a = i + e[0], b = j + e[1], cc = kz + e[2];
              if (a < 0 || b < 0 || cc < 0 || a >= nx || b >= ny || cc >= nz) continue;
              if (set[(static_cast<std::size_t>(cc) * ny + b) * nx + a]) { grow[c] = 1; break; }
            }
          }
      set.swap(grow);
    }
  };
  grow_past_drawn_faces(st_solid);
  grow_past_drawn_faces(st_void);
  // The stamped sets as smooth fields: each set's 0/1 indicator interpolated by
  // the Catmull-Rom tricubic today's export uses on the fill (mesh.cpp), level
  // 0.5, scaled by h so its slope is about one, like a distance. Only what a run
  // declares as geometry (frozen_sets) is exact; a stamp is a voxel decision and
  // comes out as smooth as today's export, never rougher.
  auto count = [](const std::vector<char>& m) {
    long long c = 0;
    for (char x : m) c += x;
    return c;
  };
  R.stamped_solid = count(st_solid);
  R.stamped_void = count(st_void);
  auto cr = [](double t, double* w) {  // Catmull-Rom weights (Keys a = -1/2)
    const double t2 = t * t, t3 = t2 * t;
    w[0] = -0.5 * t3 + t2 - 0.5 * t;
    w[1] = 1.5 * t3 - 2.5 * t2 + 1.0;
    w[2] = -1.5 * t3 + 2.0 * t2 + 0.5 * t;
    w[3] = 0.5 * t3 - 0.5 * t2;
  };
  auto smooth_set = [&](const std::vector<char>& m, double x, double y, double z,
                        bool* any = nullptr) {
    // x, y, z in voxel coordinates (centres at integers); outside the grid is 0.
    // `any` (may be null): set when a voxel of the set is in the 4x4x4 support.
    const int i0 = static_cast<int>(std::floor(x)), j0 = static_cast<int>(std::floor(y)),
              k0 = static_cast<int>(std::floor(z));
    double wx[4], wy[4], wz[4];
    cr(x - i0, wx);
    cr(y - j0, wy);
    cr(z - k0, wz);
    double f = 0.0;
    for (int c = 0; c < 4; ++c) {
      const int kk = k0 - 1 + c;
      if (kk < 0 || kk >= nz) continue;
      for (int b = 0; b < 4; ++b) {
        const int jj = j0 - 1 + b;
        if (jj < 0 || jj >= ny) continue;
        for (int a = 0; a < 4; ++a) {
          const int ii = i0 - 1 + a;
          if (ii < 0 || ii >= nx) continue;
          if (m[(static_cast<std::size_t>(kk) * ny + jj) * nx + ii]) {
            f += wx[a] * wy[b] * wz[c];
            if (any) *any = true;
          }
        }
      }
    }
    // < 0 inside the set. 0.01 mm fuller than the 0.5 level: two stamped voxels
    // that share only an edge sit exactly at 0.5 along it by symmetry, and would
    // leave two sheets meeting on a line (four triangles on one edge as written);
    // fuller, they fuse, as their hexes share nodes in the solve.
    return (0.5 - f) * h - 0.01;
  };

  // ★ THE NECK FLOOR (stage 3 limit 4: TOReview 11-26 09:27, the maintainer's word
  // 13:01, the release 27 ruling 11-29 20:58). Where the optimiser's own solid (phi
  // and its stamped voxels) necks thinner than w = max(one wall line, one voxel), the
  // voxel nearest the middle of the neck is stamped solid: the file holds about one
  // voxel there (a stamped voxel's 0.5 level is about 1.1 h across) and that voxel's
  // centre is inside it by h/2. Why a voxel: the finished file is re-checked on voxel
  // centres (file_loose_pieces), and a neck thinner than a voxel that no centre falls
  // in read as a loose piece although the mesh is one body (TOReview's bracket at
  // res 64, vf 0.26: "After finishing, a piece is loose"). So print and check agree.
  // Stamps that meet only on an edge or a corner are joined face to face (a corner
  // pair's smooth sets do not fuse: 0.36 at the shared corner against the 0.5 level),
  // and where a wall line is wider than a voxel they are grown face by face to about
  // one line.
  // A neck is read on a lattice of kq = max(4, 2 x smooth_factor) samples per voxel
  // side: a solid sample is in a neck when, along one of the 13 lattice directions,
  // the solid chord through it is shorter than w AND the surface faces the chord at
  // both ends (outward normals within 32 deg of it, opposite ways). A convex corner's
  // cut-off chord meets its faces at 45 deg or more, so corners and edges are not
  // thickened; a wedge sharper than about 64 deg with a tip under w is.
  // Frozen bodies are the drawn part's and are not read; Keep clears and other voids
  // are applied after, so a stamp never puts material in them.
  // Nothing found: the field is today's, byte for byte.
  std::vector<char> st_neck;
  std::vector<std::size_t> neck_place_list;  // the places found (before joins), index order
  {
    const auto tn = std::chrono::steady_clock::now();
    const double w = std::max(neck_line_mm, h);
    R.neck_floor_mm = w;
    const int kq = std::max(4, 2 * std::max(1, smooth_factor));
    const double c = h / kq;
    const int Nx = nx * kq, Ny = ny * kq, Nz = nz * kq;
    const std::size_t N = static_cast<std::size_t>(Nx) * Ny * Nz;
    auto vc = [&](int a) { return (a + 0.5) / kq - 0.5; };  // sample -> voxel coordinate
    const unsigned hc = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<float> s(N);
    {
      std::vector<std::thread> pool;
      for (unsigned t = 0; t < hc; ++t)
        pool.emplace_back([&, t] {
          for (int d = static_cast<int>(t); d < Nz; d += static_cast<int>(hc))
            for (int b = 0; b < Ny; ++b)
              for (int a = 0; a < Nx; ++a) {
                const double x = vc(a), y = vc(b), z = vc(d);
                double f = phi_vox(x, y, z);
                if (R.stamped_solid > 0) f = std::min(f, smooth_set(st_solid, x, y, z));
                s[(static_cast<std::size_t>(d) * Ny + b) * Nx + a] = static_cast<float>(f);
              }
        });
      for (std::thread& th : pool) th.join();
    }
    // Off the lattice reads as void, a little outside (the grid's own border).
    const float off = static_cast<float>(0.5 * h);
    auto at = [&](int a, int b, int d) -> float {
      if (a < 0 || b < 0 || d < 0 || a >= Nx || b >= Ny || d >= Nz) return off;
      return s[(static_cast<std::size_t>(d) * Ny + b) * Nx + a];
    };
    auto unit_grad = [&](int a, int b, int d, double g[3]) {
      g[0] = at(a + 1, b, d) - at(a - 1, b, d);
      g[1] = at(a, b + 1, d) - at(a, b - 1, d);
      g[2] = at(a, b, d + 1) - at(a, b, d - 1);
      const double l = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
      if (l > 0.0)
        for (int q = 0; q < 3; ++q) g[q] /= l;
      return l > 0.0;
    };
    static const int kDirs[13][3] = {{1, 0, 0},  {0, 1, 0},  {0, 0, 1},  {1, 1, 0},  {1, -1, 0},
                                     {1, 0, 1},  {1, 0, -1}, {0, 1, 1},  {0, 1, -1}, {1, 1, 1},
                                     {1, 1, -1}, {1, -1, 1}, {1, -1, -1}};
    constexpr double kFace = 0.85;  // cos 32 deg
    std::vector<std::vector<std::size_t>> found(hc);
    {
      std::vector<std::thread> pool;
      for (unsigned t = 0; t < hc; ++t)
        pool.emplace_back([&, t] {
          std::vector<std::size_t>& mk = found[t];
          for (int d = static_cast<int>(t); d < Nz; d += static_cast<int>(hc))
            for (int b = 0; b < Ny; ++b)
              for (int a = 0; a < Nx; ++a) {
                if (!(at(a, b, d) < 0.0f)) continue;
                for (const auto& e : kDirs) {
                  const double len = std::sqrt(static_cast<double>(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]));
                  const double el = c * len;
                  const int lim = static_cast<int>(std::ceil(w / el)) + 1;
                  int nf = 0;
                  while (nf < lim && at(a + (nf + 1) * e[0], b + (nf + 1) * e[1], d + (nf + 1) * e[2]) < 0.0f) ++nf;
                  if (nf >= lim) continue;
                  int nb = 0;
                  while (nb < lim && at(a - (nb + 1) * e[0], b - (nb + 1) * e[1], d - (nb + 1) * e[2]) < 0.0f) ++nb;
                  if (nb >= lim) continue;
                  // Where the chord leaves the solid, between samples (linear).
                  const double fi = at(a + nf * e[0], b + nf * e[1], d + nf * e[2]),
                               fo = at(a + (nf + 1) * e[0], b + (nf + 1) * e[1], d + (nf + 1) * e[2]);
                  const double bi = at(a - nb * e[0], b - nb * e[1], d - nb * e[2]),
                               bo = at(a - (nb + 1) * e[0], b - (nb + 1) * e[1], d - (nb + 1) * e[2]);
                  const double tf = fi / (fi - fo), tb = bi / (bi - bo);
                  if ((nf + nb + tf + tb) * el >= w) continue;
                  // One mark per chord: only the sample nearest its middle.
                  const double mid = 0.5 * ((nf + tf) - (nb + tb));  // in steps along e
                  if (std::fabs(mid) > 0.5) continue;
                  double gf[3], gb[3];
                  if (!unit_grad(a + nf * e[0], b + nf * e[1], d + nf * e[2], gf) ||
                      !unit_grad(a - nb * e[0], b - nb * e[1], d - nb * e[2], gb))
                    continue;
                  const double df = (gf[0] * e[0] + gf[1] * e[1] + gf[2] * e[2]) / len,
                               db = (gb[0] * e[0] + gb[1] * e[1] + gb[2] * e[2]) / len;
                  if (df < kFace || db > -kFace) continue;
                  const long i = std::lround(vc(a) + mid * e[0] / kq),
                             j = std::lround(vc(b) + mid * e[1] / kq),
                             k2 = std::lround(vc(d) + mid * e[2] / kq);
                  if (i < 0 || j < 0 || k2 < 0 || i >= nx || j >= ny || k2 >= nz) break;
                  mk.push_back((static_cast<std::size_t>(k2) * ny + j) * nx + i);
                  break;  // one direction is enough for this sample
                }
              }
        });
      for (std::thread& th : pool) th.join();
    }
    std::vector<float>().swap(s);
    st_neck.assign(n, 0);
    long long places = 0;
    for (const auto& mk : found)
      for (std::size_t q : mk)
        if (sg.tags[q] != VoxelTag::Empty && !st_neck[q]) {
          st_neck[q] = 1;
          neck_place_list.push_back(q);
          ++places;
        }
    if (places > 0) {
      // Join stamps that meet only on an edge or a corner, face to face, through the
      // voxels where phi is most solid (index order: the same bytes on any thread count).
      auto idx = [&](int i, int j, int k2) {
        return (static_cast<std::size_t>(k2) * ny + j) * nx + i;
      };
      auto in = [&](int i, int j, int k2) {
        return i >= 0 && j >= 0 && k2 >= 0 && i < nx && j < ny && k2 < nz;
      };
      auto marked = [&](int i, int j, int k2) { return in(i, j, k2) && st_neck[idx(i, j, k2)] != 0; };
      std::vector<std::size_t> add;
      for (int k2 = 0; k2 < nz; ++k2)
        for (int j = 0; j < ny; ++j)
          for (int i = 0; i < nx; ++i) {
            if (!st_neck[idx(i, j, k2)]) continue;
            for (int dz = -1; dz <= 1; ++dz)
              for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                  const int l1 = std::abs(dx) + std::abs(dy) + std::abs(dz);
                  if (l1 < 2 || !marked(i + dx, j + dy, k2 + dz)) continue;
                  if (idx(i + dx, j + dy, k2 + dz) < idx(i, j, k2)) continue;  // each pair once
                  // The unit steps of the offset, and every order of taking them.
                  int st[3][3], ns = 0;
                  if (dx) { st[ns][0] = dx; st[ns][1] = 0; st[ns][2] = 0; ++ns; }
                  if (dy) { st[ns][0] = 0; st[ns][1] = dy; st[ns][2] = 0; ++ns; }
                  if (dz) { st[ns][0] = 0; st[ns][1] = 0; st[ns][2] = dz; ++ns; }
                  static const int kOrd2[2][3] = {{0, 1, 2}, {1, 0, 2}};
                  static const int kOrd3[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                                  {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
                  const int nord = ns == 3 ? 6 : 2;
                  bool joined = false;
                  double best = std::numeric_limits<double>::infinity();
                  std::array<std::array<int, 3>, 2> best_path{};
                  for (int oi = 0; oi < nord && !joined; ++oi) {
                    const int* perm = ns == 3 ? kOrd3[oi] : kOrd2[oi];
                    int p[3] = {i, j, k2};
                    std::array<std::array<int, 3>, 2> path{};
                    bool all = true, ok = true;
                    double cost = 0.0;
                    for (int q = 0; q + 1 < ns; ++q) {  // the voxels between the pair
                      for (int r = 0; r < 3; ++r) p[r] += st[perm[q]][r];
                      path[q] = {p[0], p[1], p[2]};
                      if (!in(p[0], p[1], p[2]) || sg.tags[idx(p[0], p[1], p[2])] == VoxelTag::Empty) {
                        ok = false;
                        break;
                      }
                      all = all && marked(p[0], p[1], p[2]);
                      cost += phi_vox(p[0], p[1], p[2]);
                    }
                    if (ok && all) joined = true;
                    if (ok && cost < best) {
                      best = cost;
                      best_path = path;
                    }
                  }
                  if (joined || !std::isfinite(best)) continue;
                  for (int q = 0; q + 1 < ns; ++q)
                    add.push_back(idx(best_path[q][0], best_path[q][1], best_path[q][2]));
                }
          }
      for (std::size_t q : add) st_neck[q] = 1;
      // A wall line wider than a voxel: grown face by face to about one line.
      const int grow = w > 1.1 * h ? static_cast<int>(std::ceil((w / h - 1.1) / 2.0)) : 0;
      for (int pass = 0; pass < grow; ++pass) {
        std::vector<char> g2 = st_neck;
        for (int k2 = 0; k2 < nz; ++k2)
          for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
              if (!st_neck[idx(i, j, k2)]) continue;
              const int d6[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
              for (const auto& e : d6)
                if (in(i + e[0], j + e[1], k2 + e[2]) &&
                    sg.tags[idx(i + e[0], j + e[1], k2 + e[2])] != VoxelTag::Empty)
                  g2[idx(i + e[0], j + e[1], k2 + e[2])] = 1;
            }
        st_neck.swap(g2);
      }
    }
    R.neck_places = places;
    std::sort(neck_place_list.begin(), neck_place_list.end());
    if (places == 0) std::vector<char>().swap(st_neck);
    for (char x : st_neck) R.neck_voxels += x;
    R.neck_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - tn).count();
  }

  auto field = [&](const Vec3& p) {
    const double x = (p.x - o.x) / h - 0.5, y = (p.y - o.y) / h - 0.5, z = (p.z - o.z) / h - 0.5;
    double f = phi_vox(x, y, z);
    if (R.stamped_solid > 0) f = std::min(f, smooth_set(st_solid, x, y, z));
    if (R.neck_voxels > 0) {  // only near a stamp: elsewhere the field is today's
      bool near_neck = false;
      const double fn = smooth_set(st_neck, x, y, z, &near_neck);
      if (near_neck) f = std::min(f, fn);
    }
    // Far from zero the exact value never decides the surface: skip the distance
    // queries there.
    if (any_solid_body && f > -cap) f = std::min(f, frozen_solid(p));
    if (R.stamped_void > 0) f = std::max(f, -smooth_set(st_void, x, y, z));
    if (any_void_body && f < cap) f = std::max(f, -frozen_void(p));
    return f;
  };

  // TOPOPT_NECK_DIAG (TOReview 11-30 08:34Z: where each neck place is and why it changed
  // nothing): one stderr line per place found. The stamp's own set is sampled on a 7^3
  // lattice over +-0.6 h about the place's centre; each sample inside it (fn < 0) is read
  // in the field's own order: already solid by phi (or a stamped solid), already solid
  // by a frozen band, outside the drawn part (the cut takes it), voided (a stamped void
  // or Keep clear wins), else ADDED (the stamp puts material in the file there).
  // Logging only: the field and the file are unchanged.
  if (!neck_place_list.empty() && std::getenv("TOPOPT_NECK_DIAG") != nullptr) {
    MeshDistance psd(part);
    int pi = 0;
    for (std::size_t q : neck_place_list) {
      const int i = static_cast<int>(q % nx), j = static_cast<int>((q / nx) % ny),
                k2 = static_cast<int>(q / (static_cast<std::size_t>(nx) * ny));
      const Vec3 c = sg.voxel_center(i, j, k2);
      long long nin = 0, by_phi = 0, by_frozen = 0, outside = 0, voided = 0, added = 0;
      for (int dz = -3; dz <= 3; ++dz)
        for (int dy = -3; dy <= 3; ++dy)
          for (int dx = -3; dx <= 3; ++dx) {
            const Vec3 p{c.x + 0.2 * h * dx, c.y + 0.2 * h * dy, c.z + 0.2 * h * dz};
            const double x = (p.x - o.x) / h - 0.5, y = (p.y - o.y) / h - 0.5, z = (p.z - o.z) / h - 0.5;
            if (!(smooth_set(st_neck, x, y, z) < 0.0)) continue;
            ++nin;
            double fb = phi_vox(x, y, z);
            if (R.stamped_solid > 0) fb = std::min(fb, smooth_set(st_solid, x, y, z));
            if (fb < 0.0) ++by_phi;
            else if (any_solid_body && frozen_solid(p) <= 0.0) ++by_frozen;
            else if (psd.signed_distance(p) <= 0.0) ++outside;
            else if (field(p) >= 0.0) ++voided;
            else ++added;
          }
      std::fprintf(stderr,
                   "[neck diag] place %d: voxel (%d,%d,%d) at (%.2f, %.2f, %.2f) mm, tag %d: of %lld "
                   "samples in its stamp, solid by phi %lld, by a frozen band %lld, outside the part "
                   "%lld, voided %lld, ADDED %lld\n",
                   ++pi, i, j, k2, c.x, c.y, c.z, static_cast<int>(sg.tags[q]), nin, by_phi, by_frozen,
                   outside, voided, added);
    }
  }

  if (const char* pr = std::getenv("TOPOPT_SURFACE_PROBE")) {  // "x,y,z;x,y,z;..."
    std::stringstream ss(pr);
    for (std::string item; std::getline(ss, item, ';');) {
      double x = 0, y = 0, z = 0;
      if (std::sscanf(item.c_str(), "%lf,%lf,%lf", &x, &y, &z) != 3) continue;
      const Vec3 p{x, y, z};
      const int i = static_cast<int>(std::floor((x - o.x) / h)),
                j = static_cast<int>(std::floor((y - o.y) / h)),
                k2 = static_cast<int>(std::floor((z - o.z) / h));
      std::string vx = "outside the grid";
      if (i >= 0 && j >= 0 && k2 >= 0 && i < nx && j < ny && k2 < nz) {
        const std::size_t c = (static_cast<std::size_t>(k2) * ny + j) * nx + i;
        char b[200];
        std::snprintf(b, sizeof b, "voxel (%d,%d,%d) tag %d rho %.4f stamped %d/%d", i, j, k2,
                      static_cast<int>(sg.tags[c]), rho[c], st_solid[c], st_void[c]);
        vx = b;
      }
      std::fprintf(stderr, "[surface probe] (%.1f,%.1f,%.1f): %s; phi %.3f; field %.3f\n", x, y, z,
                   vx.c_str(), phi_vox((x - o.x) / h - 0.5, (y - o.y) / h - 0.5, (z - o.z) / h - 0.5),
                   field(p));
    }
  }
  // 2) Mesh the zero surface, one voxel past the grid on every side so the drawn
  //    part, not the box, closes it.
  const double cell = h / static_cast<double>(std::max(1, smooth_factor));
  LevelSurfaceStats ls;
  const TriangleMesh S = mesh_level_surface(field, Vec3{o.x - h, o.y - h, o.z - h},
                                            Vec3{top.x + h, top.y + h, top.z + h}, cell,
                                            1e-3, &ls);
  R.evaluations = ls.evaluations;
  R.mesh_s = ls.seconds;
  if (S.triangles.empty()) return fail(ls.used_manifold ? "the function has no solid"
                                                        : "this build has no Manifold");
  // 3) Cut by the drawn part: the drawn faces come from the part itself.
  const auto t1 = std::chrono::steady_clock::now();
  std::string w;
  TriangleMesh cut;
  if ((keep_solid != nullptr && !keep_solid->triangles.empty()) || box != nullptr) {
#ifdef TOPOPT_HAVE_MANIFOLD
    manifold::Manifold A = to_manifold64(S), P = to_manifold64(part);
    const bool keep = keep_solid != nullptr && !keep_solid->triangles.empty();
    const manifold::Manifold K = keep ? to_manifold64(*keep_solid) : manifold::Manifold();
    if (A.Status() == manifold::Manifold::Error::NoError &&
        K.Status() == manifold::Manifold::Error::NoError &&
        P.Status() == manifold::Manifold::Error::NoError) {
      if (box != nullptr) {  // the design box joins the domain: its faces are exact
        manifold::Manifold Bx =
            manifold::Manifold::Cube(manifold::vec3(box->max.x - box->min.x,
                                                    box->max.y - box->min.y,
                                                    box->max.z - box->min.z))
                .Translate(manifold::vec3(box->min.x, box->min.y, box->min.z));
        // Less what the box may not hold outside the part: its keep-outs and the keep
        // regions' air. Without this the function's value there printed (his stand,
        // stage 1 + 3: 3.7e4 mm3 in its Keep clears, two left sealed inside the part).
        if (box_cut != nullptr && !box_cut->triangles.empty()) {
          const manifold::Manifold C = to_manifold64(*box_cut);
          if (C.Status() != manifold::Manifold::Error::NoError) {
            if (why) *why = "the box's keep-outs and keep regions are not a closed manifold";
            return {};
          }
          Bx = Bx - C;
        }
        P = P + Bx;
      }
      if (keep) A = A + K;
      cut = from_manifold64((A ^ P).SetTolerance(kAsWrittenTol));
    } else {
      w = "the surface, keep regions or drawn part is not a closed manifold";
    }
#endif
  } else {
    cut = mesh_intersection(S, part, &w);
  }
  R.cut_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
  if (cut.triangles.empty()) {
    if (why) *why = w.empty() ? "nothing of the design lies inside the drawn part" : w;
    return {};
  }
  // 4) Only the bodies that carry a load or an anchor, as the voxel export keeps.
  BodyShells shells = carrying_body_shells(cut, sg, printed_bodies(sg, rho, printed_iso));
  R.none_held = shells.none_held;  // release 29 (F2): handed forward to the finish check
  if (std::getenv("TOPOPT_SURFACE_DEBUG") != nullptr) {
    auto say = [](const char* what, const TriangleMesh& m) {
      const WrittenAudit a = audit_as_written(m);
      const WatertightReport w = check_watertight(m);
      std::fprintf(stderr, "[surface debug] %s: %zu tris; as written: open %d, 3+ %d, point %d, "
                   "bodies %d; in double: open %zu, 3+ %zu\n", what, m.triangles.size(),
                   a.boundary_edges, a.non_manifold_edges, a.non_manifold_vertices, a.bodies,
                   static_cast<std::size_t>(w.boundary_edges), static_cast<std::size_t>(w.non_manifold_edges));
    };
    say("level set", S);
    say("cut by part", cut);
    say("carrying shells", shells.mesh);
    const std::string dir = std::getenv("TOPOPT_SURFACE_DEBUG");
    if (dir.size() > 1) {
      static int seq = 0;
      write_stl_file(dir + "/cut_" + std::to_string(seq) + ".stl", cut);
      write_stl_file(dir + "/part_" + std::to_string(seq++) + ".stl", part);
    }
  }
  // 5) As written: the file stores float corners, and an exact cut can leave a
  //    sliver whose corners meet in float. Welded the way the finished file is.
  R.unpinched = unpinch_as_written(shells.mesh);
  TriangleMesh out = weld_as_written(shells.mesh);
  // ★ THE GUARD (TOReview 12-01 07:14Z; TOSolver's trial bt/C, version 1: one edge on four
  // triangles as written, the run lost with "Send us the report"). An edge used by more than
  // two triangles as written is split per fan (split_shared_edges_as_written), welded and
  // audited again; if one is still there, or the split opened an edge, this version keeps the
  // voxel export (the caller says why) instead of writing a file its own import refuses. A
  // clean surface is untouched: the same bytes.
  {
    bool shared = false;
    {
      std::unordered_map<std::uint64_t, int> u;
      u.reserve(out.triangles.size() * 2);
      for (const auto& t : out.triangles)
        for (int e = 0; e < 3; ++e) {
          const int a = std::min(t[e], t[(e + 1) % 3]), b = std::max(t[e], t[(e + 1) % 3]);
          if (++u[(static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) |
                  static_cast<std::uint32_t>(b)] > 2)
            shared = true;
        }
    }
    if (shared) {  // the full audit (it drops what a reader drops) only when the count says so
      const WrittenAudit a0 = audit_as_written(out);
      R.shared_edges = a0.non_manifold_edges;
      if (a0.non_manifold_edges > 0) {
        R.split_copies = split_shared_edges_as_written(out);
        out = weld_as_written(out);
        const WrittenAudit a1 = audit_as_written(out);
        const bool fixed = a1.non_manifold_edges == 0 && a1.boundary_edges <= a0.boundary_edges;
        std::fprintf(stderr,
                     "[surface] %d edge(s) on more than two triangles as written: %d fan "
                     "cop(ies) split, %s (open edges %d -> %d)\n",
                     a0.non_manifold_edges, R.split_copies, fixed ? "fixed" : "NOT fixed",
                     a0.boundary_edges, a1.boundary_edges);
        if (!fixed)
          return fail("an edge of the smooth surface is shared by more than two triangles (a "
                      "sliver where it meets a drawn face) and could not be split");
      }
    }
  }
  if (std::getenv("TOPOPT_SURFACE_DEBUG") != nullptr) {
    const WrittenAudit a = audit_as_written(out);
    std::fprintf(stderr, "[surface debug] final (%d unpinched): as written: open %d, 3+ %d, "
                 "point %d, bodies %d\n", R.unpinched, a.boundary_edges, a.non_manifold_edges,
                 a.non_manifold_vertices, a.bodies);
  }
  // The slope of phi at the surface (the band rule 4 of the stage asks for), where it
  // is PRINTED: on the file's own corners, so the part of phi's zero set that the cut
  // by the drawn part throws away (outside the part, where phi is only carried across
  // the faces) does not count.
  {
    std::vector<double> sl;
    sl.reserve(out.vertices.size());
    for (std::size_t q = 0; q < out.vertices.size(); q += 7) {
      const Vec3& p = out.vertices[q];
      double g[3];
      const double ph = plsm_value_grad(L, B, alpha, (p.x - o.x) / h - 0.5,
                                        (p.y - o.y) / h - 0.5, (p.z - o.z) / h - 0.5, g);
      if (std::fabs(ph) > 0.01) continue;  // a vertex of a frozen set, not of phi
      sl.push_back(std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]) / h);
    }
    if (!sl.empty()) {
      std::sort(sl.begin(), sl.end());
      R.slope_min = sl.front();
      R.slope_median = sl[sl.size() / 2];
      R.slope_max = sl.back();
    }
  }
  R.triangles = static_cast<long long>(out.triangles.size());
  return out;
}


#ifdef TOPOPT_HAVE_MANIFOLD
// A keep region as a solid, grown by `grow` mm. Its round side is a 128-gon; `cover`
// CIRCUMSCRIBES it (the polygon's edges touch the circle from outside, so the solid
// holds all of the true region), as a cutter must.
manifold::Manifold keep_region_solid(const KeepRegion& k, double grow, bool cover) {
  constexpr int kSeg = 128;
  const double rs = cover ? 1.0 / std::cos(3.14159265358979323846 / kSeg) : 1.0;
  if (k.oriented) {  // centred primitive, then the region's own (right-handed) frame
    const manifold::Manifold prim =
        k.cylinder ? manifold::Manifold::Cylinder(2.0 * (k.half.z + grow), rs * (k.half.x + grow),
                                                  -1.0, kSeg, true)
                   : manifold::Manifold::Cube({2.0 * (k.half.x + grow),
                                               2.0 * (k.half.y + grow),
                                               2.0 * (k.half.z + grow)},
                                              true);
    auto col = [](const Vec3& v) { return manifold::vec3{v.x, v.y, v.z}; };
    return prim.Transform(manifold::mat3x4(col(k.axes[0]), col(k.axes[1]), col(k.axes[2]),
                                           col(k.center)));
  }
  const manifold::vec3 lo{k.min.x - grow, k.min.y - grow, k.min.z - grow};
  const manifold::vec3 ext{k.max.x - k.min.x + 2 * grow, k.max.y - k.min.y + 2 * grow,
                           k.max.z - k.min.z + 2 * grow};
  manifold::Manifold prim;
  if (!k.cylinder) {
    prim = manifold::Manifold::Cube(ext).Translate(lo);
  } else {
    const double len = k.axis == 0 ? ext.x : k.axis == 1 ? ext.y : ext.z;
    const double r = rs * 0.5 * (k.axis == 0 ? ext.y : ext.x);
    prim = manifold::Manifold::Cylinder(len, r, r, kSeg);  // along +Z from 0
    if (k.axis == 0) prim = prim.Rotate(0.0, 90.0, 0.0);   // +Z -> +X
    if (k.axis == 1) prim = prim.Rotate(-90.0, 0.0, 0.0);  // +Z -> +Y
    const manifold::vec3 c{lo.x + 0.5 * ext.x, lo.y + 0.5 * ext.y, lo.z + 0.5 * ext.z};
    prim = prim.Translate({k.axis == 0 ? lo.x : c.x, k.axis == 1 ? lo.y : c.y,
                           k.axis == 2 ? lo.z : c.z});
  }
  return prim;
}

// A Keep clear primitive as a solid (clearance.hpp's region, grown by `grow` mm), in its
// own right-handed frame: the bolt's swept cylinder about its axis (circumscribed, as
// above), the face's slab on its plane. A voxel-set or outlined region (an include's,
// never a Keep clear's) has no primitive: empty.
manifold::Manifold clearance_solid(const ClearanceGeometry& g, double grow) {
  if (!g.valid || g.mask != nullptr || !g.outline_uv.empty()) return manifold::Manifold();
  auto col = [](const Vec3& v) { return manifold::vec3{v.x, v.y, v.z}; };
  auto add = [](const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; };
  auto mul = [](const Vec3& a, double k) { return Vec3{a.x * k, a.y * k, a.z * k}; };
  auto dot = [](const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
  auto cross = [](const Vec3& a, const Vec3& b) {
    return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
  };
  auto normalize = [&](const Vec3& a) { return mul(a, 1.0 / std::sqrt(dot(a, a))); };
  // ★ E4 (j): a cut piece's Keep clear is trimmed to its clips' half-spaces, each
  // pushed out by `grow` as the primitive is. No clips: the primitive, as before E4.
  auto clip = [&](manifold::Manifold m) {
    for (const ClearanceClip& c : g.clips) {
      const Vec3 n = normalize(c.normal);
      m = m.TrimByPlane(col(n), dot(c.point, n) - grow);
    }
    return m;
  };
  if (g.kind == ClearanceKind::Bolt) {
    constexpr int kSeg = 128;
    const Vec3 a = normalize(g.axis_dir);
    const Vec3 e1 = normalize(cross(a, std::fabs(a.x) < 0.9 ? Vec3{1.0, 0.0, 0.0} : Vec3{0.0, 1.0, 0.0}));
    const Vec3 e2 = cross(a, e1);  // e1 x e2 = a
    const manifold::Manifold prim = manifold::Manifold::Cylinder(
        g.t_hi - g.t_lo + 2.0 * grow,
        (g.radius + grow) / std::cos(3.14159265358979323846 / kSeg), -1.0, kSeg);
    return clip(prim.Transform(manifold::mat3x4(col(e1), col(e2), col(a),
                                                col(add(g.axis_point, mul(a, g.t_lo - grow))))));
  }
  Vec3 u = g.u, w = g.w;
  double u_lo = g.u_lo, u_hi = g.u_hi, w_lo = g.w_lo, w_hi = g.w_hi;
  if (dot(cross(u, w), g.normal) < 0.0) {  // the frame (u, w, normal) right-handed
    std::swap(u, w);
    std::swap(u_lo, w_lo);
    std::swap(u_hi, w_hi);
  }
  const manifold::Manifold prim = manifold::Manifold::Cube(
      {u_hi - u_lo + 2.0 * grow, w_hi - w_lo + 2.0 * grow, g.depth + 2.0 * grow});
  const Vec3 o = add(add(add(g.origin, mul(u, u_lo - grow)), mul(w, w_lo - grow)),
                     mul(g.normal, -grow));
  return clip(prim.Transform(manifold::mat3x4(col(u), col(w), col(g.normal), col(o))));
}
#endif

// The export's surface with the switch on, keep regions, keep-outs and Keep clears
// included (moved from to_export.inc, TOReview 11-30 12:46Z): the CLI export and the
// device bridge call this one function, so a design-box run is smooth on both.
TriangleMesh function_surface_mesh_regions(const MinimizePlasticVariant& v, const VoxelGrid& sg,
                                           const TriangleMesh& part, int smooth_factor,
                                           double printed_iso, std::string* why,
                                           FunctionSurfaceReport* rep,
                                           const std::vector<FrozenFaceSet>* frozen,
                                           const StepModel* model,
                                           const std::vector<KeepRegion>& keeps,
                                           const std::vector<DesignBox>* keep_outs,
                                           const std::vector<ClearanceGeometry>* keep_clears,
                                           const DesignBox* box, double neck_line_mm) {
  TriangleMesh keep_solid, box_cut;
#ifdef TOPOPT_HAVE_MANIFOLD
  if (box != nullptr && (!keeps.empty() || (keep_outs != nullptr && !keep_outs->empty()) ||
                         (keep_clears != nullptr && !keep_clears->empty()))) {
    // What the box may not hold outside the part: the keep regions grown 0.02 mm
    // (past keep_solid's 0.01, so no face of one lies on the other), the keep-outs
    // grown 0.01 mm (past the box's faces they share), and the declared Keep clears
    // (a bolt's swept cylinder, a face's slab) grown 0.01 mm, the solids the finish
    // cuts with: the surface is then exact there, not a smoothed voxel stamp the
    // finish cuts afterwards. (A Keep clear given as voxels or an outline has no
    // solid here; its stamp and the finish's cut still hold it.)
    manifold::Manifold C;
    for (const KeepRegion& k : keeps) C = C + keep_region_solid(k, 0.02);
    if (keep_clears != nullptr)
      for (const ClearanceGeometry& kc : *keep_clears) C = C + clearance_solid(kc, 0.01);
    if (keep_outs != nullptr)
      for (const DesignBox& b : *keep_outs)
        C = C + manifold::Manifold::Cube(manifold::vec3(b.max.x - b.min.x + 0.02,
                                                        b.max.y - b.min.y + 0.02,
                                                        b.max.z - b.min.z + 0.02))
                    .Translate(manifold::vec3(b.min.x - 0.01, b.min.y - 0.01, b.min.z - 0.01));
    const manifold::MeshGL64 g = C.GetMeshGL64();
    for (std::size_t q = 0; q < g.NumVert(); ++q)
      box_cut.vertices.push_back({g.vertProperties[q * g.numProp],
                                  g.vertProperties[q * g.numProp + 1],
                                  g.vertProperties[q * g.numProp + 2]});
    for (std::size_t t = 0; t < g.NumTri(); ++t)
      box_cut.triangles.push_back({static_cast<int>(g.triVerts[3 * t]),
                                   static_cast<int>(g.triVerts[3 * t + 1]),
                                   static_cast<int>(g.triVerts[3 * t + 2])});
  }
  if (!keeps.empty()) {
    manifold::Manifold K;
    // Grown 0.01 mm, as keep_regions_exact's kCut: two regions that meet only along
    // an edge then overlap instead of leaving four triangles on that edge.
    for (const KeepRegion& k : keeps) K = K + keep_region_solid(k, 0.01);
    const manifold::MeshGL64 g = K.GetMeshGL64();
    for (std::size_t q = 0; q < g.NumVert(); ++q)
      keep_solid.vertices.push_back({g.vertProperties[q * g.numProp],
                                     g.vertProperties[q * g.numProp + 1],
                                     g.vertProperties[q * g.numProp + 2]});
    for (std::size_t t = 0; t < g.NumTri(); ++t)
      keep_solid.triangles.push_back({static_cast<int>(g.triVerts[3 * t]),
                                      static_cast<int>(g.triVerts[3 * t + 1]),
                                      static_cast<int>(g.triVerts[3 * t + 2])});
  }
#else
  (void)keep_outs;
  (void)keep_clears;
#endif
  if (!keeps.empty() && keep_solid.triangles.empty()) {
    if (why != nullptr) *why = "the keep regions have no solid (no Manifold)";
    return {};
  }
  return function_surface_mesh(v, sg, part, smooth_factor, printed_iso, why, rep, frozen, model,
                               keeps.empty() ? nullptr : &keeps,
                               keep_solid.triangles.empty() ? nullptr : &keep_solid, box,
                               box_cut.triangles.empty() ? nullptr : &box_cut, neck_line_mm);
}

}  // namespace topopt
