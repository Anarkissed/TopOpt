// face_loads.cpp -- see face_loads.hpp.
#include "topopt/face_loads.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace topopt {

namespace {

Vec3 sub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 mul(const Vec3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double norm(const Vec3& a) { return std::sqrt(dot(a, a)); }

// Cut one triangle at the middle of its longest side until every side is short
// enough; each final piece reports its centre and its own area.
void cut(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& unit_normal,
         double max_edge2, std::vector<FacePiece>& out) {
  const double ab = dot(sub(b, a), sub(b, a));
  const double bc = dot(sub(c, b), sub(c, b));
  const double ca = dot(sub(a, c), sub(a, c));
  const double longest = std::max(ab, std::max(bc, ca));
  if (longest <= max_edge2) {
    const double area = 0.5 * norm(cross(sub(b, a), sub(c, a)));
    if (area > 0.0)
      out.push_back({mul(add(add(a, b), c), 1.0 / 3.0), unit_normal, area});
    return;
  }
  if (longest == ab) {
    const Vec3 m = mul(add(a, b), 0.5);
    cut(a, m, c, unit_normal, max_edge2, out);
    cut(m, b, c, unit_normal, max_edge2, out);
  } else if (longest == bc) {
    const Vec3 m = mul(add(b, c), 0.5);
    cut(a, b, m, unit_normal, max_edge2, out);
    cut(a, m, c, unit_normal, max_edge2, out);
  } else {
    const Vec3 m = mul(add(c, a), 0.5);
    cut(a, b, m, unit_normal, max_edge2, out);
    cut(m, b, c, unit_normal, max_edge2, out);
  }
}

void check_model(const StepModel& model, const char* who) {
  if (model.triangle_face.size() != model.mesh.triangles.size())
    throw std::invalid_argument(std::string(who) +
                                ": triangle_face is not parallel to mesh.triangles");
}

void cut_triangle(const StepModel& model, std::size_t t, double max_edge2,
                  std::vector<FacePiece>& out) {
  const auto& tri = model.mesh.triangles[t];
  const Vec3& a = model.mesh.vertices[static_cast<std::size_t>(tri[0])];
  const Vec3& b = model.mesh.vertices[static_cast<std::size_t>(tri[1])];
  const Vec3& c = model.mesh.vertices[static_cast<std::size_t>(tri[2])];
  const Vec3 n = cross(sub(b, a), sub(c, a));
  const double len = norm(n);
  if (!(len > 0.0)) return;  // a sliver carries no area
  cut(a, b, c, mul(n, 1.0 / len), max_edge2, out);
}

// Squared distance from p to triangle (a,b,c) (Ericson, closest point on triangle).
double point_tri_dist2(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
  const Vec3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  Vec3 q;
  if (d1 <= 0.0 && d2 <= 0.0) {
    q = a;
  } else {
    const Vec3 bp = sub(p, b);
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) {
      q = b;
    } else {
      const Vec3 cp = sub(p, c);
      const double d5 = dot(ab, cp), d6 = dot(ac, cp);
      const double vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6,
                   va = d3 * d6 - d5 * d4;
      if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        q = add(a, mul(ab, d1 / (d1 - d3)));
      } else if (d6 >= 0.0 && d5 <= d6) {
        q = c;
      } else if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        q = add(a, mul(ac, d2 / (d2 - d6)));
      } else if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        q = add(b, mul(sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
      } else {
        const double denom = 1.0 / (va + vb + vc);
        q = add(add(a, mul(ab, vb * denom)), mul(ac, vc * denom));
      }
    }
  }
  const Vec3 d = sub(p, q);
  return dot(d, d);
}

// The solid voxel a piece lies on: the voxel just inside the face, or the nearest
// solid voxel (distance from the piece to the voxel's cube) within one voxel.
bool host_voxel(const VoxelGrid& g, const FacePiece& piece, int& hi, int& hj, int& hk) {
  const double h = g.spacing;
  const Vec3 inside = sub(piece.point, mul(piece.normal, 0.01 * h));
  const int ci = static_cast<int>(std::floor((inside.x - g.origin.x) / h));
  const int cj = static_cast<int>(std::floor((inside.y - g.origin.y) / h));
  const int ck = static_cast<int>(std::floor((inside.z - g.origin.z) / h));
  auto in_grid = [&](int i, int j, int k) {
    return i >= 0 && j >= 0 && k >= 0 && i < g.nx && j < g.ny && k < g.nz;
  };
  if (in_grid(ci, cj, ck) && g.solid(ci, cj, ck)) {
    hi = ci;
    hj = cj;
    hk = ck;
    return true;
  }
  double best = h * h * (1.0 + 1e-9);
  bool found = false;
  for (int dk = -1; dk <= 1; ++dk)
    for (int dj = -1; dj <= 1; ++dj)
      for (int di = -1; di <= 1; ++di) {
        const int i = ci + di, j = cj + dj, k = ck + dk;
        if (!in_grid(i, j, k) || !g.solid(i, j, k)) continue;
        const double lo[3] = {g.origin.x + i * h, g.origin.y + j * h, g.origin.z + k * h};
        const double p[3] = {piece.point.x, piece.point.y, piece.point.z};
        double d2 = 0.0;
        for (int a = 0; a < 3; ++a) {
          const double q = std::min(std::max(p[a], lo[a]), lo[a] + h);
          d2 += (p[a] - q) * (p[a] - q);
        }
        // Prefer the voxel behind the face over one beside it at equal distance.
        const Vec3 centre = g.voxel_center(i, j, k);
        const double behind = dot(sub(piece.point, centre), piece.normal);
        d2 -= 1e-9 * h * behind;
        if (d2 < best) {
          best = d2;
          hi = i;
          hj = j;
          hk = k;
          found = true;
        }
      }
  return found;
}

}  // namespace

std::vector<FacePiece> face_pieces(const StepModel& model,
                                   const std::vector<int>& face_ids, double max_edge) {
  check_model(model, "face_pieces");
  if (!(max_edge > 0.0)) throw std::invalid_argument("face_pieces: max_edge must be > 0");
  for (int f : face_ids)
    if (f < 0 || f >= model.face_count)
      throw std::invalid_argument("face_pieces: face_id " + std::to_string(f) +
                                  " out of range (the model carries " +
                                  std::to_string(model.face_count) + " faces)");
  std::vector<char> wanted(static_cast<std::size_t>(std::max(model.face_count, 0)), 0);
  for (int f : face_ids) wanted[static_cast<std::size_t>(f)] = 1;
  std::vector<FacePiece> out;
  for (std::size_t t = 0; t < model.mesh.triangles.size(); ++t) {
    const int f = model.triangle_face[t];
    if (f < 0 || f >= model.face_count || !wanted[static_cast<std::size_t>(f)]) continue;
    cut_triangle(model, t, max_edge * max_edge, out);
  }
  return out;
}

std::vector<FacePiece> triangle_pieces(const StepModel& model,
                                       const std::vector<int>& triangles,
                                       double max_edge) {
  if (!(max_edge > 0.0))
    throw std::invalid_argument("triangle_pieces: max_edge must be > 0");
  std::vector<FacePiece> out;
  for (int t : triangles) {
    if (t < 0 || static_cast<std::size_t>(t) >= model.mesh.triangles.size())
      throw std::invalid_argument("triangle_pieces: triangle index out of range");
    cut_triangle(model, static_cast<std::size_t>(t), max_edge * max_edge, out);
  }
  return out;
}

std::vector<NodeArea> face_node_areas(const VoxelGrid& grid,
                                      const std::vector<FacePiece>& pieces,
                                      FaceAreaReport* report) {
  const double h = grid.spacing;
  if (!(h > 0.0)) throw std::invalid_argument("face_node_areas: grid spacing must be > 0");
  struct Acc {
    double area = 0.0;
    Vec3 n;
  };
  std::map<int, Acc> acc;
  FaceAreaReport rep;
  rep.pieces = pieces.size();
  Vec3 drawn_sum, placed_sum;
  for (const FacePiece& piece : pieces) {
    rep.drawn_area += piece.area;
    drawn_sum = add(drawn_sum, mul(piece.point, piece.area));
    int i = 0, j = 0, k = 0;
    if (!host_voxel(grid, piece, i, j, k)) {
      ++rep.unplaced;
      continue;
    }
    rep.placed_area += piece.area;
    // Where the piece sits in its voxel, each coordinate held to [0, 1].
    const double u = std::min(std::max((piece.point.x - grid.origin.x) / h - i, 0.0), 1.0);
    const double v = std::min(std::max((piece.point.y - grid.origin.y) / h - j, 0.0), 1.0);
    const double w = std::min(std::max((piece.point.z - grid.origin.z) / h - k, 0.0), 1.0);
    for (int c = 0; c < 2; ++c)
      for (int b = 0; b < 2; ++b)
        for (int a = 0; a < 2; ++a) {
          const double share = (a ? u : 1.0 - u) * (b ? v : 1.0 - v) * (c ? w : 1.0 - w);
          if (!(share > 0.0)) continue;
          Acc& e = acc[fea_node_index(grid, i + a, j + b, k + c)];
          e.area += share * piece.area;
          e.n = add(e.n, mul(piece.normal, share * piece.area));
          placed_sum = add(placed_sum,
                           mul(Vec3{grid.origin.x + (i + a) * h, grid.origin.y + (j + b) * h,
                                    grid.origin.z + (k + c) * h},
                               share * piece.area));
        }
  }
  if (rep.drawn_area > 0.0) rep.drawn_centre = mul(drawn_sum, 1.0 / rep.drawn_area);
  if (rep.placed_area > 0.0) rep.placed_centre = mul(placed_sum, 1.0 / rep.placed_area);
  if (report) *report = rep;
  std::vector<NodeArea> out;
  out.reserve(acc.size());
  for (const auto& kv : acc) {
    const double len = norm(kv.second.n);
    out.push_back({kv.first, kv.second.area,
                   len > 0.0 ? mul(kv.second.n, 1.0 / len) : Vec3{0.0, 0.0, 0.0}});
  }
  return out;
}

std::vector<NodalLoad> face_traction_loads(const std::vector<NodeArea>& areas,
                                           Vec3 total_force) {
  double total_area = 0.0;
  for (const NodeArea& a : areas) total_area += a.area;
  if (!(total_area > 0.0))
    throw std::invalid_argument(
        "face_traction_loads: the face found no solid voxel to load");
  const double f[3] = {total_force.x, total_force.y, total_force.z};
  std::vector<NodalLoad> loads;
  for (const NodeArea& a : areas)
    for (int c = 0; c < 3; ++c) {
      const double v = f[c] * (a.area / total_area);
      if (v != 0.0) loads.push_back({a.node, c, v});
    }
  return loads;
}

// ---------------------------------------------------------------------------
// A LOAD AT A POINT (release 28; face_loads.hpp).
// ---------------------------------------------------------------------------
namespace {

// A global node id's position in mm (the grid's frame = the model's).
Vec3 point_load_node_mm(const VoxelGrid& g, int node) {
  const int nxp = g.nx + 1, nyp = g.ny + 1;
  const int a = node % nxp, b = (node / nxp) % nyp, c = node / (nxp * nyp);
  return Vec3{g.origin.x + g.spacing * a, g.origin.y + g.spacing * b,
              g.origin.z + g.spacing * c};
}

Vec3 point_load_cross(const Vec3& u, const Vec3& v) {
  return Vec3{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
}

// Cyclic Jacobi on a symmetric 3x3 (Golub & Van Loan 8.5): eigenvalues lam[k],
// eigenvectors the columns of V.
void point_load_sym3_eigen(const double Ain[3][3], double lam[3], double V[3][3]) {
  double A[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      A[i][j] = Ain[i][j];
      V[i][j] = (i == j) ? 1.0 : 0.0;
    }
  for (int sweep = 0; sweep < 60; ++sweep) {
    const double off = std::fabs(A[0][1]) + std::fabs(A[0][2]) + std::fabs(A[1][2]);
    const double diag = std::fabs(A[0][0]) + std::fabs(A[1][1]) + std::fabs(A[2][2]);
    if (off == 0.0 || off <= 1e-18 * diag) break;
    for (int p = 0; p < 2; ++p)
      for (int q = p + 1; q < 3; ++q) {
        if (A[p][q] == 0.0) continue;
        const double theta = (A[q][q] - A[p][p]) / (2.0 * A[p][q]);
        const double t = (theta >= 0.0 ? 1.0 : -1.0) /
                         (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
        const double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
        for (int k = 0; k < 3; ++k) {  // columns p, q of A
          const double akp = A[k][p], akq = A[k][q];
          A[k][p] = c * akp - s * akq;
          A[k][q] = s * akp + c * akq;
        }
        for (int k = 0; k < 3; ++k) {  // rows p, q of A
          const double apk = A[p][k], aqk = A[q][k];
          A[p][k] = c * apk - s * aqk;
          A[q][k] = s * apk + c * aqk;
        }
        for (int k = 0; k < 3; ++k) {  // columns p, q of V
          const double vkp = V[k][p], vkq = V[k][q];
          V[k][p] = c * vkp - s * vkq;
          V[k][q] = s * vkp + c * vkq;
        }
      }
  }
  for (int k = 0; k < 3; ++k) lam[k] = A[k][k];
}

}  // namespace

std::vector<NodalLoad> face_point_loads(const VoxelGrid& grid,
                                        const std::vector<NodeArea>& areas,
                                        Vec3 total_force, Vec3 point,
                                        PointLoadShare* share, bool point_is_move) {
  // The total area, summed exactly as face_traction_loads sums it.
  double total_area = 0.0;
  for (const NodeArea& a : areas) total_area += a.area;
  if (!(total_area > 0.0))
    throw std::invalid_argument("face_point_loads: the face found no solid voxel to load");
  // The area-weighted centroid of the nodes. (Each piece's area is shared between
  // its voxel's corners by where it sits, so this is also the drawn area's own
  // centre as the nodes carry it.)
  double sx = 0.0, sy = 0.0, sz = 0.0;
  for (const NodeArea& a : areas) {
    const Vec3 x = point_load_node_mm(grid, a.node);
    sx += a.area * x.x;
    sy += a.area * x.y;
    sz += a.area * x.z;
  }
  const Vec3 centroid{sx / total_area, sy / total_area, sz / total_area};
  const Vec3 arm = point_is_move
                       ? point
                       : Vec3{point.x - centroid.x, point.y - centroid.y, point.z - centroid.z};
  const Vec3 acts_at = point_is_move
                           ? Vec3{centroid.x + point.x, centroid.y + point.y, centroid.z + point.z}
                           : point;
  const Vec3 moment = point_load_cross(arm, total_force);
  Vec3 spin{0.0, 0.0, 0.0};
  const bool turns = moment.x != 0.0 || moment.y != 0.0 || moment.z != 0.0;
  if (turns) {
    // J = sum w (|r|^2 I - r r^T), r = node - centroid.
    double J[3][3] = {{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    for (const NodeArea& a : areas) {
      const Vec3 x = point_load_node_mm(grid, a.node);
      const double r[3] = {x.x - centroid.x, x.y - centroid.y, x.z - centroid.z};
      const double rr = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
      for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
          J[i][j] += a.area * ((i == j ? rr : 0.0) - r[i] * r[j]);
    }
    double lam[3], V[3][3];
    point_load_sym3_eigen(J, lam, V);
    const double lam_max = std::max(lam[0], std::max(lam[1], lam[2]));
    const double m[3] = {moment.x, moment.y, moment.z};
    const double m_norm = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    double s[3] = {0.0, 0.0, 0.0};
    for (int k = 0; k < 3; ++k) {
      const double e[3] = {V[0][k], V[1][k], V[2][k]};
      const double mk = e[0] * m[0] + e[1] * m[1] + e[2] * m[2];
      if (!(lam[k] > kPointLoadRankTol * lam_max)) {
        if (std::fabs(mk) > kPointLoadMomentTol * m_norm)
          throw PointLoadUncarried(
              "face_point_loads: the loaded nodes lie along one line (or at one "
              "point), and the load turns about that line");
        continue;
      }
      for (int i = 0; i < 3; ++i) s[i] += (mk / lam[k]) * e[i];
    }
    spin = Vec3{s[0], s[1], s[2]};
  }
  if (share != nullptr) {
    share->point = acts_at;
    share->centroid = centroid;
    share->moment = moment;
    share->spin = spin;
    share->force = total_force;
    share->total_area = total_area;
  }
  const double f[3] = {total_force.x, total_force.y, total_force.z};
  std::vector<NodalLoad> loads;
  for (const NodeArea& a : areas) {
    double mf[3] = {0.0, 0.0, 0.0};
    if (turns) {
      const Vec3 x = point_load_node_mm(grid, a.node);
      const Vec3 t = point_load_cross(
          spin, Vec3{x.x - centroid.x, x.y - centroid.y, x.z - centroid.z});
      mf[0] = a.area * t.x;
      mf[1] = a.area * t.y;
      mf[2] = a.area * t.z;
    }
    for (int c = 0; c < 3; ++c) {
      // The force share is face_traction_loads' own expression; the moment share
      // is added only when the load turns, so a point at the centroid is that
      // function's output, bit for bit.
      const double v = turns ? f[c] * (a.area / total_area) + mf[c]
                             : f[c] * (a.area / total_area);
      if (v != 0.0) loads.push_back({a.node, c, v});
    }
  }
  return loads;
}

PointLoadPart point_load_part(const VoxelGrid& grid, const std::vector<NodeArea>& part,
                              const PointLoadShare& s) {
  PointLoadPart out;
  if (!(s.total_area > 0.0)) return out;
  for (const NodeArea& a : part) {
    const Vec3 x = point_load_node_mm(grid, a.node);
    const Vec3 t = point_load_cross(
        s.spin, Vec3{x.x - s.centroid.x, x.y - s.centroid.y, x.z - s.centroid.z});
    const double share = a.area / s.total_area;
    const Vec3 fv{s.force.x * share + a.area * t.x, s.force.y * share + a.area * t.y,
                  s.force.z * share + a.area * t.z};
    out.force.x += fv.x;
    out.force.y += fv.y;
    out.force.z += fv.z;
    const double fn = fv.x * a.normal.x + fv.y * a.normal.y + fv.z * a.normal.z;
    out.normal_n += fn;
    if (fn > 0.0) out.pull_n += fn;
  }
  return out;
}

std::vector<DirichletBC> face_clamp_bcs(const VoxelGrid& grid,
                                        const std::vector<NodeArea>& areas,
                                        double min_area_fraction) {
  const double floor_area = min_area_fraction * grid.spacing * grid.spacing;
  std::vector<DirichletBC> bcs;
  for (const NodeArea& a : areas) {
    if (a.area < floor_area) continue;
    for (int c = 0; c < 3; ++c) {
      DirichletBC bc;
      bc.node = a.node;
      bc.component = c;
      bc.value = 0.0;
      bcs.push_back(bc);
    }
  }
  return bcs;
}

std::vector<DirichletBC> face_spring_bcs(const std::vector<NodeArea>& areas,
                                         double stiffness_per_area) {
  if (!(stiffness_per_area > 0.0))
    throw std::invalid_argument("face_spring_bcs: stiffness_per_area must be > 0");
  std::vector<DirichletBC> bcs;
  for (const NodeArea& a : areas) {
    if (!(a.area > 0.0)) continue;
    DirichletBC bc;
    bc.node = a.node;
    bc.component = 0;
    bc.spring = stiffness_per_area * a.area;
    bc.spring_tangent = bc.spring;  // the same in every direction
    bc.normal = a.normal;
    bc.contact = false;             // a plain spring: it never lets go
    bcs.push_back(bc);
  }
  return bcs;
}

namespace {

bool inside_cuts(const Vec3& p, const std::vector<RegionCut>& cuts) {
  for (const RegionCut& c : cuts) {
    const double s = dot(sub(p, c.point), c.normal);
    if (c.strict ? !(s > 0.0) : !(s >= 0.0)) return false;
  }
  return true;
}

std::size_t mask_depth_impl(const VoxelGrid& grid, const StepModel& model,
                            const std::vector<int>& face_ids,
                            const std::vector<RegionCut>& cuts, double depth_mm,
                            MaskValue mask_value, DesignMask& mask,
                            std::vector<float>* fraction) {
  check_model(model, "mask_face_depth_mm");
  if (!(depth_mm > 0.0))
    throw std::invalid_argument("mask_face_depth_mm: depth_mm must be > 0");
  if (mask.size() != grid.voxel_count())
    throw std::invalid_argument("mask_face_depth_mm: mask size != voxel_count");
  const double h = grid.spacing;
  std::vector<char> wanted(static_cast<std::size_t>(std::max(model.face_count, 0)), 0);
  for (int f : face_ids) {
    if (f < 0 || f >= model.face_count)
      throw std::invalid_argument("mask_face_depth_mm: face_id " + std::to_string(f) +
                                  " out of range");
    wanted[static_cast<std::size_t>(f)] = 1;
  }
  // The faces' triangles and the box of voxels that can be within reach of them.
  std::vector<std::array<Vec3, 3>> tris;
  double lo[3] = {1e300, 1e300, 1e300}, hi[3] = {-1e300, -1e300, -1e300};
  for (std::size_t t = 0; t < model.mesh.triangles.size(); ++t) {
    const int f = model.triangle_face[t];
    if (f < 0 || f >= model.face_count || !wanted[static_cast<std::size_t>(f)]) continue;
    const auto& tri = model.mesh.triangles[t];
    std::array<Vec3, 3> T{model.mesh.vertices[static_cast<std::size_t>(tri[0])],
                          model.mesh.vertices[static_cast<std::size_t>(tri[1])],
                          model.mesh.vertices[static_cast<std::size_t>(tri[2])]};
    for (const Vec3& p : T) {
      lo[0] = std::min(lo[0], p.x); hi[0] = std::max(hi[0], p.x);
      lo[1] = std::min(lo[1], p.y); hi[1] = std::max(hi[1], p.y);
      lo[2] = std::min(lo[2], p.z); hi[2] = std::max(hi[2], p.z);
    }
    tris.push_back(T);
  }
  if (fraction) fraction->assign(grid.voxel_count(), 0.0f);
  if (tris.empty()) return 0;
  const double reach = depth_mm + h;  // a voxel partly inside has its centre this near
  const double org[3] = {grid.origin.x, grid.origin.y, grid.origin.z};
  const int n[3] = {grid.nx, grid.ny, grid.nz};
  int a0[3], a1[3];
  for (int a = 0; a < 3; ++a) {
    a0[a] = std::max(0, static_cast<int>(std::floor((lo[a] - reach - org[a]) / h)));
    a1[a] = std::min(n[a] - 1, static_cast<int>(std::floor((hi[a] + reach - org[a]) / h)));
  }
  auto dist2 = [&](const Vec3& p) {
    double best = 1e300;
    for (const auto& T : tris) best = std::min(best, point_tri_dist2(p, T[0], T[1], T[2]));
    return best;
  };
  const double depth2 = depth_mm * depth_mm;
  const double half_diag = 0.5 * std::sqrt(3.0) * h;
  std::size_t set = 0;
  auto freeze = [&](int i, int j, int k) {
    MaskValue& m = mask[grid.index(i, j, k)];
    if (m != mask_value) {
      m = mask_value;
      ++set;
    }
  };
  constexpr int kSub = 8;  // the share is then good to a sixteenth of a voxel on a flat face
  for (int k = a0[2]; k <= a1[2]; ++k)
    for (int j = a0[1]; j <= a1[1]; ++j)
      for (int i = a0[0]; i <= a1[0]; ++i) {
        if (!grid.solid(i, j, k)) continue;
        const Vec3 centre = grid.voxel_center(i, j, k);
        if (!inside_cuts(centre, cuts)) continue;
        const double d2 = dist2(centre);
        if (d2 <= depth2) freeze(i, j, k);
        if (!fraction) continue;
        const double d = std::sqrt(d2);
        float fr;
        if (d + half_diag <= depth_mm) {
          fr = 1.0f;
        } else if (d - half_diag > depth_mm) {
          fr = 0.0f;
        } else {
          int in = 0;
          for (int c = 0; c < kSub; ++c)
            for (int b = 0; b < kSub; ++b)
              for (int a = 0; a < kSub; ++a) {
                const Vec3 p{org[0] + (i + (a + 0.5) / kSub) * h,
                             org[1] + (j + (b + 0.5) / kSub) * h,
                             org[2] + (k + (c + 0.5) / kSub) * h};
                if (dist2(p) <= depth2) ++in;
              }
          fr = static_cast<float>(in) / (kSub * kSub * kSub);
        }
        (*fraction)[grid.index(i, j, k)] = fr;
      }
  // A protection never freezes nothing: the voxels the face lies on are always in.
  for (const FacePiece& piece : face_pieces(model, face_ids, 0.5 * h)) {
    if (!inside_cuts(piece.point, cuts)) continue;
    int i = 0, j = 0, k = 0;
    if (host_voxel(grid, piece, i, j, k)) freeze(i, j, k);
  }
  return set;
}

}  // namespace

std::size_t mask_face_depth_mm(const VoxelGrid& grid, const StepModel& model,
                               const std::vector<int>& face_ids, double depth_mm,
                               MaskValue mask_value, DesignMask& mask,
                               std::vector<float>* fraction) {
  return mask_depth_impl(grid, model, face_ids, {}, depth_mm, mask_value, mask, fraction);
}

std::size_t mask_region_depth_mm(const VoxelGrid& grid, const StepModel& model,
                                 const ResolvedFaceRegion& region, double depth_mm,
                                 MaskValue mask_value, DesignMask& mask,
                                 std::vector<float>* fraction) {
  return mask_depth_impl(grid, model, region.member_faces, region.cuts, depth_mm,
                         mask_value, mask, fraction);
}

std::vector<FacePiece> region_pieces(const StepModel& model,
                                     const ResolvedFaceRegion& region, double max_edge) {
  std::vector<FacePiece> all = face_pieces(model, region.member_faces, max_edge);
  if (region.cuts.empty()) return all;
  std::vector<FacePiece> out;
  out.reserve(all.size());
  for (const FacePiece& p : all)
    if (inside_cuts(p.point, region.cuts)) out.push_back(p);
  return out;
}

std::size_t tag_face_hosts(VoxelGrid& grid, const std::vector<FacePiece>& pieces,
                           VoxelTag tag) {
  if (tag != VoxelTag::Load && tag != VoxelTag::Fixture)
    throw std::invalid_argument("tag_face_hosts: tag must be Load or Fixture");
  std::size_t tagged = 0;
  for (const FacePiece& piece : pieces) {
    int i = 0, j = 0, k = 0;
    if (!host_voxel(grid, piece, i, j, k)) continue;
    if (grid.tag(i, j, k) == tag) continue;
    grid.set_tag(i, j, k, tag);
    ++tagged;
  }
  return tagged;
}

double face_backing_thickness_mm(const VoxelGrid& grid, const std::vector<FacePiece>& pieces) {
  const double h = grid.spacing;
  if (!(h > 0.0)) return 0.0;
  const double step = 0.25 * h;
  const double reach = h * static_cast<double>(std::max({grid.nx, grid.ny, grid.nz})) * 1.8;
  auto solid_at = [&](const Vec3& p) {
    const int i = static_cast<int>(std::floor((p.x - grid.origin.x) / h));
    const int j = static_cast<int>(std::floor((p.y - grid.origin.y) / h));
    const int k = static_cast<int>(std::floor((p.z - grid.origin.z) / h));
    return i >= 0 && j >= 0 && k >= 0 && i < grid.nx && j < grid.ny && k < grid.nz &&
           grid.solid(i, j, k);
  };
  std::vector<double> depths;
  depths.reserve(pieces.size());
  for (const FacePiece& piece : pieces) {
    int hi = 0, hj = 0, hk = 0;
    if (!host_voxel(grid, piece, hi, hj, hk)) continue;
    // Walk in from the face. The first half voxel is allowed to be empty (a face
    // that falls just outside the voxelised solid); after material has been met,
    // the first empty sample ends the walk.
    bool met = false;
    double depth = 0.0;
    for (double d = 0.5 * step; d < reach; d += step) {
      const bool in = solid_at(sub(piece.point, mul(piece.normal, d)));
      if (in) {
        met = true;
        depth = d + 0.5 * step;
      } else if (met || d > h) {
        break;
      }
    }
    if (met) depths.push_back(depth);
  }
  if (depths.empty()) return 0.0;
  std::nth_element(depths.begin(), depths.begin() + depths.size() / 2, depths.end());
  return depths[depths.size() / 2];
}

}  // namespace topopt
