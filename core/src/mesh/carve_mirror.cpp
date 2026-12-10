// carve_mirror.cpp -- MIRROR (stage 7 step 13). See carve_mirror.hpp.
#include "topopt/carve_mirror.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <stdexcept>

#include "topopt/fine_finish.hpp"

namespace topopt {
namespace {

double comp(const Vec3& v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; }
void set_comp(Vec3& v, int a, double t) { (a == 0 ? v.x : a == 1 ? v.y : v.z) = t; }
int dim(const VoxelGrid& g, int a) { return a == 0 ? g.nx : a == 1 ? g.ny : g.nz; }
void cube_of(const VoxelGrid& g, std::size_t v, int c[3]) {
  const std::size_t nx = static_cast<std::size_t>(g.nx), ny = static_cast<std::size_t>(g.ny);
  c[0] = static_cast<int>(v % nx);
  c[1] = static_cast<int>((v / nx) % ny);
  c[2] = static_cast<int>(v / (nx * ny));
}
int axis_of(const std::string& plane) {
  if (plane == "x") return 0;
  if (plane == "y") return 1;
  if (plane == "z") return 2;
  throw std::invalid_argument("mirror: the plane is \"x\", \"y\" or \"z\", not \"" + plane + "\"");
}
bool high_of(const std::string& keep) {
  if (keep == "low") return false;
  if (keep == "high") return true;
  throw std::invalid_argument("mirror: the half kept is \"low\" or \"high\", not \"" + keep + "\"");
}
std::string num(double x) {
  char b[48];
  std::snprintf(b, sizeof b, "%.6g", std::isfinite(x) ? x : 0.0);
  return b;
}

}  // namespace

double carve_mirror_plane(const VoxelGrid& g, const std::vector<char>& allowed, const DesignBox* box, int axis) {
  if (axis < 0 || axis > 2) throw std::invalid_argument("mirror: the axis is 0, 1 or 2");
  if (box != nullptr) return 0.5 * (comp(box->min, axis) + comp(box->max, axis));
  const double h = g.spacing, o = comp(g.origin, axis);
  int lo = INT_MAX, hi = -1;
  if (allowed.size() == g.voxel_count())
    for (std::size_t v = 0; v < allowed.size(); ++v)
      if (allowed[v]) {
        int c[3];
        cube_of(g, v, c);
        lo = std::min(lo, c[axis]);
        hi = std::max(hi, c[axis]);
      }
  if (hi < 0) return o + 0.5 * dim(g, axis) * h;
  return o + 0.5 * (lo + hi + 1) * h;
}

std::array<double, 3> carve_mirror_match(const VoxelGrid& g, const std::vector<char>& kept,
                                         const std::vector<char>& allowed, const DesignBox* box) {
  std::array<double, 3> out{1.0, 1.0, 1.0};
  if (kept.size() != g.voxel_count()) return out;
  const double h = g.spacing;
  for (int a = 0; a < 3; ++a) {
    const double c = carve_mirror_plane(g, allowed, box, a), o = comp(g.origin, a);
    long long total = 0, hit = 0;
    for (std::size_t v = 0; v < kept.size(); ++v) {
      if (!kept[v]) continue;
      ++total;
      int q[3];
      cube_of(g, v, q);
      // the reflected centre: a cube centre whenever the plane is on a cube's centre or face, else inside one cube
      const double t = o + (q[a] + 0.5) * h;
      const int u = static_cast<int>(std::floor((2.0 * c - t - o) / h));
      if (u < 0 || u >= dim(g, a)) continue;
      q[a] = u;
      if (kept[g.index(q[0], q[1], q[2])]) ++hit;
    }
    out[static_cast<std::size_t>(a)] = total > 0 ? static_cast<double>(hit) / static_cast<double>(total) : 1.0;
  }
  return out;
}

CarveMirror carve_mirror(const TriangleMesh& file, const std::vector<double>& design, const VoxelGrid& g,
                         const std::vector<char>& allowed, const std::vector<char>& kept, const DesignBox* box,
                         const std::string& plane, const std::string& keep) {
  CarveMirror M;
  M.axis = axis_of(plane);
  M.keep_high = high_of(keep);
  const std::size_t n = g.voxel_count();
  if (allowed.size() != n || kept.size() != n)
    throw std::invalid_argument("mirror: the allowed and kept cubes are not on the job's grid");
  if (!design.empty() && design.size() != n) throw std::invalid_argument("mirror: the design is not on the job's grid");
  if (file.triangles.empty()) throw std::invalid_argument("mirror: the step's file has no surface");
  const int a = M.axis;
  const double c = carve_mirror_plane(g, allowed, box, a);
  M.plane_mm = c;
  M.match = carve_mirror_match(g, kept, allowed, box)[static_cast<std::size_t>(a)];
  // a point on the plane belongs to the kept half
  auto mirrored_side = [&](double t) { return M.keep_high ? t < c : t > c; };

  // The fine grid around the file and its reflection (only their vertices are read), the kept cubes held inside.
  TriangleMesh span;
  span.vertices.reserve(2 * file.vertices.size());
  span.vertices = file.vertices;
  for (Vec3 v : file.vertices) {
    set_comp(v, a, 2.0 * c - comp(v, a));
    span.vertices.push_back(v);
  }
  const fine::Grid G = fine::grid_around(span, g, &kept);
  const fine::Field phi = fine::mesh_sdf(file, G);
  const fine::Field sa = fine::mask_sdf(fine::up(G, allowed, false), G);  // < 0 in the allowed space
  const fine::Field sk = fine::mask_sdf(fine::up(G, kept, false), G);     // < 0 in the kept cubes

  // The kept half as it is; the other half the same distance read at the reflected point, clipped to the allowed
  // space, then joined with the kept cubes.
  fine::Field out(phi.size());
  const double oa = comp(G.o, a);
  bool kept_half_holds = false;
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const std::size_t q = G.at(i, j, k);
        const int idx[3] = {i, j, k};
        const double t = oa + idx[a] * G.s;
        if (!mirrored_side(t)) {
          out[q] = phi[q];
          if (phi[q] < 0.0f) kept_half_holds = true;
          continue;
        }
        double f[3] = {static_cast<double>(i), static_cast<double>(j), static_cast<double>(k)};
        f[a] = (2.0 * c - t - oa) / G.s;
        const double r = fine::sample(phi, G, f[0], f[1], f[2]);
        const double v = std::max(r, static_cast<double>(sa[q]));
        if (r < 0.0 && v >= 0.0) ++M.clipped_cells;
        const double w = std::min(v, static_cast<double>(sk[q]));
        if (v >= 0.0 && w < 0.0) ++M.kept_cells;
        out[q] = static_cast<float>(w);
      }
  if (!kept_half_holds)
    throw std::invalid_argument("mirror: the " + keep + " half (plane " + plane + " through " + num(c) +
                                " mm) holds none of the step's file");
  M.volume_in = fine::volume(phi, G);
  M.volume_out = fine::volume(out, G);
  M.file = fine::mesh_tets(out, G);

  // The design the same way, on the solve grid: the kept half as it is, the other half read at the reflected cube
  // centre (linear along the axis), nothing outside the allowed space, every kept cube solid.
  if (!design.empty()) {
    M.design = design;
    const double h = g.spacing, og = comp(g.origin, a);
    const int na = dim(g, a);
    for (std::size_t v = 0; v < n; ++v) {
      int q[3];
      cube_of(g, v, q);
      const double t = og + (q[a] + 0.5) * h;
      if (!mirrored_side(t)) continue;
      double val = 0.0;
      if (allowed[v]) {
        const double u = (2.0 * c - t - og) / h - 0.5;
        const int u0 = static_cast<int>(std::floor(u));
        const double w = u - u0;
        auto at = [&](int m) {
          int d[3] = {q[0], q[1], q[2]};
          d[a] = std::clamp(m, 0, na - 1);
          return design[g.index(d[0], d[1], d[2])];
        };
        val = (1.0 - w) * at(u0) + w * at(u0 + 1);
      }
      if (kept[v]) val = 1.0;
      M.design[v] = val;
    }
  }
  return M;
}

TriangleMesh carve_mirror_input(const std::string& plane, const std::string& keep, const TriangleMesh& file,
                                std::vector<double>& design, const VoxelGrid& g, const std::vector<char>& allowed,
                                const std::vector<char>& kept, const DesignBox* box, double* target_grams,
                                std::string* record) {
  const std::array<double, 3> m = carve_mirror_match(g, kept, allowed, box);
  std::string rec =
      ", \"mirror_match\": {\"x\": " + num(m[0]) + ", \"y\": " + num(m[1]) + ", \"z\": " + num(m[2]) + "}";
  if (plane.empty() && keep.empty()) {
    if (record != nullptr) *record = rec;
    return file;
  }
  CarveMirror M = carve_mirror(file, design, g, allowed, kept, box, plane, keep);
  const double scale = M.volume_in > 0.0 ? M.volume_out / M.volume_in : 1.0;
  double kept_grams = -1.0;
  if (target_grams != nullptr && *target_grams > 0.0) kept_grams = *target_grams *= scale;
  if (!M.design.empty()) design = std::move(M.design);
  std::fprintf(stderr,
               "[finish] mirror: plane %s through %.3f mm, the %s half kept; the kept parts match their mirror image "
               "%.0f %%; %.1f -> %.1f mm3 (x %.4f), %lld fine cells clipped to the allowed space, %lld kept cells "
               "joined; %zu triangles; the grams kept %s\n",
               plane.c_str(), M.plane_mm, keep.c_str(), 100.0 * M.match, M.volume_in, M.volume_out, scale,
               M.clipped_cells, M.kept_cells, M.file.triangles.size(),
               kept_grams > 0.0 ? (num(kept_grams) + " g (the step's, scaled by the volume)").c_str() : "none");
  rec += ", \"mirror\": {\"plane\": \"" + plane + "\", \"keep\": \"" + keep + "\", \"plane_mm\": " + num(M.plane_mm) +
         ", \"match\": " + num(M.match) + ", \"volume_in_mm3\": " + num(M.volume_in) + ", \"volume_out_mm3\": " +
         num(M.volume_out) + ", \"grams_scale\": " + num(scale) + ", \"clipped_cells\": " +
         std::to_string(M.clipped_cells) + ", \"kept_cells\": " + std::to_string(M.kept_cells) + "}";
  if (record != nullptr) *record = rec;
  return std::move(M.file);
}

}  // namespace topopt
