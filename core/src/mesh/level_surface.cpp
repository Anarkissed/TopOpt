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

#include <memory>
#include <set>

#include "topopt/finish.hpp"
#include "topopt/frozen_sets.hpp"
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
  const char* v = std::getenv("TOPOPT_SURFACE");
  if (v == nullptr) return s;
  s.raw = v;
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

TriangleMesh function_surface_mesh(const MinimizePlasticVariant& v, const VoxelGrid& sg,
                                   const TriangleMesh& part, int smooth_factor,
                                   double printed_iso, std::string* why,
                                   FunctionSurfaceReport* rep,
                                   const std::vector<FrozenFaceSet>* frozen,
                                   const StepModel* model,
                                   const std::vector<KeepRegion>* keeps,
                                   const TriangleMesh* keep_solid,
                                   const DesignBox* box,
                                   const TriangleMesh* box_cut) {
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
  auto phi_vox = [&](double x, double y, double z) {  // voxel coordinates
    return plsm_value_grad(L, B, alpha, x, y, z, nullptr);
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
  auto smooth_set = [&](const std::vector<char>& m, double x, double y, double z) {
    // x, y, z in voxel coordinates (centres at integers); outside the grid is 0.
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
          if (m[(static_cast<std::size_t>(kk) * ny + jj) * nx + ii])
            f += wx[a] * wy[b] * wz[c];
        }
      }
    }
    // < 0 inside the set. 0.01 mm fuller than the 0.5 level: two stamped voxels
    // that share only an edge sit exactly at 0.5 along it by symmetry, and would
    // leave two sheets meeting on a line (four triangles on one edge as written);
    // fuller, they fuse, as their hexes share nodes in the solve.
    return (0.5 - f) * h - 0.01;
  };
  auto field = [&](const Vec3& p) {
    const double x = (p.x - o.x) / h - 0.5, y = (p.y - o.y) / h - 0.5, z = (p.z - o.z) / h - 0.5;
    double f = phi_vox(x, y, z);
    if (R.stamped_solid > 0) f = std::min(f, smooth_set(st_solid, x, y, z));
    // Far from zero the exact value never decides the surface: skip the distance
    // queries there.
    if (any_solid_body && f > -cap) f = std::min(f, frozen_solid(p));
    if (R.stamped_void > 0) f = std::max(f, -smooth_set(st_void, x, y, z));
    if (any_void_body && f < cap) f = std::max(f, -frozen_void(p));
    return f;
  };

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

}  // namespace topopt
