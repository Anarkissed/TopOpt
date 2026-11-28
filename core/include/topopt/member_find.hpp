#pragma once

// TO rebuild, stage 4a: FIND a part's thin members, and read the SECTION-FORCE
// stress on one. Header-only; standalone (called by nothing in the run path).
//
// Why: on a voxel grid the per-voxel stress in a member 2 to 4 voxels thick reads
// far too low. The section-force reading (cut the member with a plane, sum the
// nodal internal forces across the cut into a force and a moment, then
// stress = N / A + M c / I with A and I from the model's own fills on the cut) was
// within 0.4 % at 2.5 voxels through on the statically indeterminate case
// (stage-4 file, "Section-force stress on a STATICALLY INDETERMINATE case"). It
// needed hand-placed cut planes; this finds them.
//
// find_members, in four steps:
//  (a) LOCAL THICKNESS per solid voxel: the exact Euclidean distance transform
//      (Felzenszwalb & Huttenlocher's separable one) from each voxel centre to the
//      nearest air voxel centre, d; the largest ball centred there has radius
//      d - 1/2 voxel, and the thickness is its diameter, 2 d - 1. On the medial
//      ridge this is the member's thickness: exact for an odd count of voxels
//      through, one voxel LOW for an even count (the ridge sits half a voxel off
//      the middle). The existing measure (local_member_thickness_mm, voxel.hpp)
//      was not reused: it reads EVEN counts only (3 through reads 4), which would
//      put a 5-voxel member above a threshold of 6. Here (a) only pre-filters;
//      the thickness a member is judged by is (c)'s chord.
//  (b) MEDIAL SKELETON: topology-preserving CURVE thinning, six directional
//      sub-iterations (-z, +z, -y, +y, -x, +x), each removing the border voxels
//      that are SIMPLE (26-connected solid, 6-connected air: removing one changes
//      no component, cavity or tunnel; checked in its 3x3x3 neighbourhood) and are
//      not curve ends (more than one solid 26-neighbour); candidates are gathered
//      first, then re-checked one at a time in index order. Chosen because it is
//      exactly deterministic (serial, index order), keeps the topology (a bar
//      stays one curve, a frame keeps its loops), centres the curve (opposite
//      directions alternate) and thins plates to curves, not sheets (a member
//      12 wide and 3 thick gives ONE curve down its middle). A distance-ridge
//      method was not chosen: its ridges are not connected curves on a staircase.
//  (c) RUNS AND MEMBERS: skeleton voxels with other than two skeleton neighbours
//      are junctions or ends; runs are the chains between them (a closed loop is
//      one run). Along a run, at each point: the tangent (the chord over
//      +/- `tangent_half_window` points), and the THICKNESS = the shortest chord
//      through the point across the plane normal to the tangent (36 directions;
//      the fills summed along each line at 1/8-voxel steps, so a cut face 2.5
//      voxels apart reads 2.5). A point is thin when that chord is under
//      `max_thickness_voxels`; a point where the run turns by more than
//      `kink_degrees` across the window is a corner (not part of a member: it
//      separates two). Members = maximal stretches of thin, non-corner points
//      of at least `min_member_points` points.
//  (d) THE CUT: at the member's thinnest point (ties within `tie_voxels` go to
//      the point nearest the stretch's middle), normal = the smoothed tangent,
//      sign fixed so its largest component is positive.
//
// NOT SOLVED (stated): tapered members (read as prismatic at the cut); junction
// regions (excluded, not read); thickness at a member's very ends (chord across a
// junction reads thick, which only shortens the member). Curved members: member_cut
// reads them as curved beams (2026-11-28).
// SLANTED members (2026-11-28 evening): the staircase skeleton is read through
// least-squares lines, not point by point: the tangent over +/- (2 x the local
// thickness + 2) points; a corner where the lines fitted to the (thickness + 2) points
// behind and ahead turn past `kink_degrees`; the cut normal over +/- max(6, 3 x
// thickness) points of the member; skeleton links that a shorter two-step path
// replaces are dropped and short end spurs pruned (see (c)); the cut is not taken
// within a thickness + 1 points of a member's ends. A bar at 20 / 30 / 45 degrees is
// now ONE member, its normal within 1 degree.
//
//  (e) ROD / PLATE / BULK (2026-11-28 night). Curve thinning turns a thin PLATE (a
//      wall, a floor) into a winding curve; read as members it gave cuts at arbitrary
//      places. Each solid voxel with (a) under the limit + 1 is classed: its ACROSS
//      direction = the least-spread axis of the solid voxel centres within
//      max_thickness / 2 + `shape_radius_extra` (covariance, smallest eigenvector);
//      the fill chord through it along that direction (across_chord: it stops after
//      1.5 voxels under iso; the hook's eye has a quarter-fill film across it) >= the limit -> BULK (a thick
//      part's skin, edges and corners). Otherwise PLATE if a flat disc of diameter
//      `rod_width_factor` x the chord, in the plane across and containing the voxel,
//      fits in the solid (disc_fits; lenient by half the chord across, so a surface
//      layer, a staircase and a gently curved wall pass), else ROD. (The shortest run
//      through the voxel was tried first as the width: near a plate's edge a slightly
//      tilted run is short, and a band of plate read as rod.) A plate's corner tip,
//      about 2.6 voxels each way, reads rod. Members are built only from ROD skeleton points, and a
//      member under `min_member_thickness_voxels` through or shorter than
//      `min_length_factor` x its thickness is dropped. PLATE voxels form plate
//      regions (26-connected), reported apart with their area (fills / median
//      thickness), thinnest and median chord across, and mean across direction;
//      regions under (2 x median thickness)^2 are dropped. A strip 12 wide and 2.5 to
//      3 thick is still a rod (the slanted bars of the test); a 20 x 20 plate 3 thick
//      is a plate.
//
// section_force_stress: the measuring arm's maths of test_to_strength_cut_skin,
// moved here unchanged for a cut on a node plane, and generalised (sampled
// section) for any other cut. See its comment.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/mesh.hpp"
#include "topopt/simp.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

struct MemberFindOptions {
  double max_thickness_voxels = 6.0;  // a member is thinner than this (chord, voxels)
  double iso = 0.5;                   // skeleton/thickness mask: tag != Empty and density >= iso
  double fill_floor = 0.05;           // the chord counts voxels with density >= this, by their fill
  int tangent_half_window = 3;        // the least tangent window, points either side
  double tangent_thickness_factor = 2.0;  // tangent window = this x the local thickness + 2 points, each side
  double corner_thickness_factor = 1.0;   // corner test: lines fitted over this x thickness + 2 points, each side
  int min_member_points = 4;          // shorter thin stretches are not members
  double kink_degrees = 45.0;         // a sharper turn between the two fitted lines is a corner
  double tie_voxels = 0.1;            // thinnest-point ties: nearest the middle wins
  double tie_fraction = 0.1;          // ... within max(tie_voxels, this x the thinnest)
  // ROD / PLATE / BULK (2026-11-28 night), see (e) in the header:
  double shape_radius_extra = 3.0;    // the covariance ball's radius = max_thickness / 2 + this (voxels)
  double rod_width_factor = 6.0;      // a rod is at most this x its thickness wide; wider = plate
  double min_member_thickness_voxels = 1.5;  // a thinner member is dropped (edges, roughness)
  double min_length_factor = 2.0;     // a member shorter than this x its thickness is dropped
  double plate_min_area_factor = 2.0; // a plate region under (this x its median thickness)^2 is dropped
};

// The local shape of each solid voxel (find_members' (e)).
enum class LocalShape : std::uint8_t { Off = 0, Bulk = 1, Rod = 2, Plate = 3 };

// A connected thin PLATE region (a wall or floor): reported apart from the members.
struct PlateRegion {
  std::vector<std::size_t> voxels;          // grid indices, ascending
  std::vector<double> thickness_voxels;     // per voxel: the chord through it across the plate (fills)
  double area_voxels = 0.0;                 // sum of fills / median thickness (voxel faces)
  double area_mm2 = 0.0;
  double thinnest_voxels = 0.0, median_voxels = 0.0;
  double thinnest_mm = 0.0, median_mm = 0.0;
  Vec3 normal;                              // the mean across-direction, unit, largest component positive
};

struct FoundMember {
  std::vector<Vec3> points;              // skeleton points in order (voxel centres, model units)
  std::vector<double> thickness_voxels;  // the chord thickness at each point
  int cut_index = 0;                     // index into points of the thinnest point
  Vec3 cut_point;                        // = points[cut_index]
  Vec3 cut_normal;                       // unit, smoothed tangent there
  double thickness_voxels_at_cut = 0.0;
  double thickness_mm = 0.0;
  double length_mm = 0.0;                // along the skeleton points
};

struct MemberFind {
  std::vector<double> local_thickness_voxels;  // (a), 0 off the mask
  std::vector<std::uint8_t> skeleton;          // (b), 1 on the skeleton
  std::size_t skeleton_voxels = 0;
  int runs = 0;
  std::vector<FoundMember> members;            // (c), (d): ROD members only
  std::vector<std::uint8_t> shape;             // (e), a LocalShape per voxel
  std::vector<float> across_voxels;            // (e), the fill chord across each classed voxel (-1 past the limit; 0 unclassed)
  std::vector<PlateRegion> plates;             // (e)
};

namespace member_detail {

inline Vec3 v_add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 v_sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 v_mul(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double v_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 v_cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double v_norm(Vec3 a) { return std::sqrt(v_dot(a, a)); }
inline Vec3 v_unit(Vec3 a) {
  const double n = v_norm(a);
  return n > 0.0 ? v_mul(a, 1.0 / n) : Vec3{0.0, 0.0, 0.0};
}
inline double v_comp(Vec3 a, int axis) { return axis == 0 ? a.x : axis == 1 ? a.y : a.z; }
// Sign fixed so the largest component is positive (deterministic orientation).
inline Vec3 v_canonical(Vec3 a) {
  const double ax = std::fabs(a.x), ay = std::fabs(a.y), az = std::fabs(a.z);
  const double big = ax >= ay && ax >= az ? a.x : ay >= az ? a.y : a.z;
  return big < 0.0 ? v_mul(a, -1.0) : a;
}
// Two unit vectors spanning the plane normal to the unit n (deterministic).
inline void v_plane_basis(Vec3 n, Vec3& e1, Vec3& e2) {
  const double ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
  const Vec3 a = ax <= ay && ax <= az ? Vec3{1, 0, 0} : ay <= az ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
  e1 = v_unit(v_cross(n, a));
  e2 = v_cross(n, e1);
}

// 1-D squared distance transform (Felzenszwalb & Huttenlocher 2012), in place on f[0..n).
inline void dt1(std::vector<double>& f, int n, std::vector<double>& d, std::vector<int>& v,
                std::vector<double>& z) {
  const double inf = std::numeric_limits<double>::infinity();
  int k = 0;
  v[0] = 0;
  z[0] = -inf;
  z[1] = inf;
  for (int q = 1; q < n; ++q) {
    double s;
    for (;;) {
      const int p = v[k];
      s = ((f[q] + double(q) * q) - (f[p] + double(p) * p)) / (2.0 * q - 2.0 * p);
      if (s <= z[k]) {
        --k;
        continue;
      }
      break;
    }
    ++k;
    v[k] = q;
    z[k] = s;
    z[k + 1] = inf;
  }
  k = 0;
  for (int q = 0; q < n; ++q) {
    while (z[k + 1] < q) ++k;
    const double dq = double(q - v[k]);
    d[q] = dq * dq + f[v[k]];
  }
  for (int q = 0; q < n; ++q) f[q] = d[q];
}

// Squared distance (voxel units) from each voxel centre to the nearest AIR voxel
// centre; outside the grid is air (one air layer padded on every line, every pass).
inline std::vector<double> edt_to_air_squared(const VoxelGrid& g, const std::vector<std::uint8_t>& solid) {
  const int nx = g.nx, ny = g.ny, nz = g.nz;
  const double big = 1e12;  // "no air on this line yet": far above any squared distance, q^2 still exact beside it
  std::vector<double> out(g.voxel_count(), 0.0);
  for (std::size_t i = 0; i < out.size(); ++i) out[i] = solid[i] ? big : 0.0;
  const int nmax = std::max(nx, std::max(ny, nz)) + 2;
  std::vector<double> f(nmax), d(nmax), z(nmax + 1);
  std::vector<int> v(nmax);
  auto pass = [&](int n, int count_a, int count_b, auto index) {
    for (int b = 0; b < count_b; ++b)
      for (int a = 0; a < count_a; ++a) {
        f[0] = 0.0;
        f[n + 1] = 0.0;
        for (int q = 0; q < n; ++q) f[q + 1] = out[index(q, a, b)];
        dt1(f, n + 2, d, v, z);
        for (int q = 0; q < n; ++q) out[index(q, a, b)] = f[q + 1];
      }
  };
  pass(nx, ny, nz, [&](int q, int a, int b) { return g.index(q, a, b); });
  pass(ny, nx, nz, [&](int q, int a, int b) { return g.index(a, q, b); });
  pass(nz, nx, ny, [&](int q, int a, int b) { return g.index(a, b, q); });
  return out;
}

// The 3x3x3 neighbourhood's adjacency tables, built once.
struct CubeTables {
  std::array<std::vector<int>, 27> adj26, adj6_n18;
  std::array<bool, 27> in_n18{}, face{};
  CubeTables() {
    auto off = [](int c, int& x, int& y, int& z) {
      x = c % 3 - 1;
      y = (c / 3) % 3 - 1;
      z = c / 9 - 1;
    };
    for (int c = 0; c < 27; ++c) {
      int x, y, z;
      off(c, x, y, z);
      const int nz0 = (x != 0) + (y != 0) + (z != 0);
      in_n18[c] = c != 13 && nz0 <= 2;
      face[c] = nz0 == 1;
    }
    for (int a = 0; a < 27; ++a)
      for (int b = 0; b < 27; ++b) {
        if (a == b || a == 13 || b == 13) continue;
        int ax, ay, az, bx, by, bz;
        off(a, ax, ay, az);
        off(b, bx, by, bz);
        const int dx = std::abs(ax - bx), dy = std::abs(ay - by), dz = std::abs(az - bz);
        if (dx <= 1 && dy <= 1 && dz <= 1) adj26[a].push_back(b);
        if (dx + dy + dz == 1 && in_n18[a] && in_n18[b]) adj6_n18[a].push_back(b);
      }
  }
};

inline const CubeTables& cube_tables() {
  static const CubeTables t;
  return t;
}

// Simple point, (26, 6): one 26-component of solid in N26*, and one 6-component of
// air in N18* that is 6-adjacent to the centre.
inline bool simple_point(const std::array<std::uint8_t, 27>& nb) {
  const CubeTables& t = cube_tables();
  std::array<std::uint8_t, 27> seen{};
  int stack[27];
  int comps = 0;
  for (int s = 0; s < 27; ++s) {
    if (s == 13 || !nb[s] || seen[s]) continue;
    if (++comps > 1) return false;
    int top = 0;
    stack[top++] = s;
    seen[s] = 1;
    while (top) {
      const int c = stack[--top];
      for (int n : t.adj26[c])
        if (nb[n] && !seen[n]) {
          seen[n] = 1;
          stack[top++] = n;
        }
    }
  }
  if (comps != 1) return false;
  seen.fill(0);
  int air = 0;
  for (int s = 0; s < 27; ++s) {
    if (!t.face[s] || nb[s] || seen[s]) continue;
    if (++air > 1) return false;
    int top = 0;
    stack[top++] = s;
    seen[s] = 1;
    while (top) {
      const int c = stack[--top];
      for (int n : t.adj6_n18[c])
        if (!nb[n] && !seen[n]) {
          seen[n] = 1;
          stack[top++] = n;
        }
    }
  }
  return air == 1;
}

inline void gather(const VoxelGrid& g, const std::vector<std::uint8_t>& s, int i, int j, int k,
                   std::array<std::uint8_t, 27>& nb, int& count26) {
  count26 = 0;
  for (int dz = -1; dz <= 1; ++dz)
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx) {
        const int c = (dz + 1) * 9 + (dy + 1) * 3 + (dx + 1);
        const int a = i + dx, b = j + dy, e = k + dz;
        const bool in = a >= 0 && a < g.nx && b >= 0 && b < g.ny && e >= 0 && e < g.nz;
        nb[c] = in && s[g.index(a, b, e)] ? 1 : 0;
        if (c != 13) count26 += nb[c];
      }
}

// (b) curve thinning, in place on `s` (1 = solid).
inline void thin_to_curves(const VoxelGrid& g, std::vector<std::uint8_t>& s) {
  static const int dirs[6][3] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
  const int nx = g.nx, ny = g.ny;
  std::vector<std::size_t> alive, cand;
  for (std::size_t v = 0; v < s.size(); ++v)
    if (s[v]) alive.push_back(v);
  std::array<std::uint8_t, 27> nb;
  for (;;) {
    std::size_t removed = 0;
    for (const auto& d : dirs) {
      cand.clear();
      for (std::size_t v : alive) {
        if (!s[v]) continue;
        const int i = int(v % nx), j = int((v / nx) % ny), k = int(v / (std::size_t(nx) * ny));
        const int a = i + d[0], b = j + d[1], e = k + d[2];
        const bool in = a >= 0 && a < g.nx && b >= 0 && b < g.ny && e >= 0 && e < g.nz;
        if (in && s[g.index(a, b, e)]) continue;  // not a border voxel in this direction
        int c26;
        gather(g, s, i, j, k, nb, c26);
        if (c26 <= 1) continue;  // a curve end (or alone): kept
        if (simple_point(nb)) cand.push_back(v);
      }
      for (std::size_t v : cand) {
        const int i = int(v % nx), j = int((v / nx) % ny), k = int(v / (std::size_t(nx) * ny));
        int c26;
        gather(g, s, i, j, k, nb, c26);
        if (c26 <= 1 || !simple_point(nb)) continue;
        s[v] = 0;
        ++removed;
      }
    }
    if (removed == 0) break;
    std::size_t w = 0;
    for (std::size_t v : alive)
      if (s[v]) alive[w++] = v;
    alive.resize(w);
  }
}

// The fill a chord counts at a point (voxel coordinates: voxel (i,j,k) spans [i, i+1) ...).
inline double fill_at(const VoxelGrid& g, const std::vector<double>& density, double x, double y, double z,
                      double floor) {
  const int i = int(std::floor(x)), j = int(std::floor(y)), k = int(std::floor(z));
  if (i < 0 || j < 0 || k < 0 || i >= g.nx || j >= g.ny || k >= g.nz) return -1.0;
  const std::size_t v = g.index(i, j, k);
  if (g.tags[v] == VoxelTag::Empty) return -1.0;
  const double f = density[v];
  return f >= floor ? std::min(f, 1.0) : -1.0;
}

// The chord through p (voxel coordinates) along +/- dir, fills summed at 1/8-voxel
// steps; +inf if it runs past `cap` voxels either way.
inline double chord(const VoxelGrid& g, const std::vector<double>& density, Vec3 p, Vec3 dir,
                    double floor, double cap) {
  constexpr double step = 0.125;
  double total = 0.0;
  for (int sgn : {1, -1}) {
    for (int m = 0;; ++m) {
      const double t = step * (m + 0.5);
      if (t > cap) return std::numeric_limits<double>::infinity();
      const double f = fill_at(g, density, p.x + sgn * t * dir.x, p.y + sgn * t * dir.y,
                               p.z + sgn * t * dir.z, floor);
      if (f < 0.0) break;
      total += f * step;
    }
  }
  return total;
}

// The measure of { y in [0,1]^d : sum w_i y_i <= k }, every w_i >= 0, d <= 3 (the
// inclusion-exclusion formula of the unit box under a plane; coefficients under 1e-6 of
// the largest are dropped, which moves the answer by at most that share).
inline double box_below(double k, const double* w_in, int d_in) {
  double wmax = 0.0;
  for (int i = 0; i < d_in; ++i) wmax = std::max(wmax, w_in[i]);
  double w[3];
  int d = 0;
  for (int i = 0; i < d_in; ++i)
    if (w_in[i] > 1e-6 * wmax) w[d++] = w_in[i];
  if (d == 0) return k >= 0.0 ? 1.0 : 0.0;
  double sum = 0.0, prod = 1.0;
  for (int i = 0; i < d; ++i) sum += w[i], prod *= w[i];
  if (k <= 0.0) return 0.0;
  if (k >= sum) return 1.0;
  double acc = 0.0;
  for (int s = 0; s < (1 << d); ++s) {
    double shift = 0.0;
    int bits = 0;
    for (int i = 0; i < d; ++i)
      if ((s >> i) & 1) shift += w[i], ++bits;
    const double r = std::max(0.0, k - shift);
    acc += (bits % 2 ? -1.0 : 1.0) * (d == 1 ? r : d == 2 ? r * r : r * r * r);
  }
  const double fact = d == 1 ? 1.0 : d == 2 ? 2.0 : 6.0;
  return std::min(1.0, std::max(0.0, acc / (fact * prod)));
}

// The principal direction (least-squares line) of pts[0..count), signed to agree
// with `guess` (power iteration from the guess; the guess's direction if degenerate).
inline Vec3 principal_direction(const Vec3* pts, int count, Vec3 guess) {
  Vec3 o{0, 0, 0};
  for (int q = 0; q < count; ++q) o = v_add(o, pts[q]);
  o = v_mul(o, 1.0 / std::max(1, count));
  double C[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
  for (int q = 0; q < count; ++q) {
    const Vec3 d = v_sub(pts[q], o);
    const double dv[3] = {d.x, d.y, d.z};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) C[i][j] += dv[i] * dv[j];
  }
  const Vec3 g = v_norm(guess) > 0.0 ? v_unit(guess) : Vec3{1.0, 0.0, 0.0};
  Vec3 e = g;
  for (int it = 0; it < 60; ++it) {
    const Vec3 f = v_unit(Vec3{C[0][0] * e.x + C[0][1] * e.y + C[0][2] * e.z, C[1][0] * e.x + C[1][1] * e.y + C[1][2] * e.z,
                               C[2][0] * e.x + C[2][1] * e.y + C[2][2] * e.z});
    if (!(v_norm(f) > 0.0)) return g;
    e = f;
  }
  return v_dot(e, g) < 0.0 ? v_mul(e, -1.0) : e;
}

// The share of the unit box [0,1]^d where m . y >= mu (any signs in m).
inline double box_above(const double* m, int d, double mu) {
  double w[3], neg = 0.0;
  for (int i = 0; i < d; ++i) {
    w[i] = std::fabs(m[i]);
    if (m[i] < 0.0) neg += w[i];
  }
  return 1.0 - box_below(mu + neg, w, d);
}

// The eigenvector of the SMALLEST eigenvalue of the symmetric 3 x 3 matrix A (cyclic
// Jacobi rotations, fixed order: deterministic).
inline Vec3 sym3_smallest_eigenvector(const double A_in[3][3]) {
  double A[3][3], V[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) A[i][j] = A_in[i][j];
  static const int pq[3][2] = {{0, 1}, {0, 2}, {1, 2}};
  for (int sweep = 0; sweep < 50; ++sweep) {
    const double off = A[0][1] * A[0][1] + A[0][2] * A[0][2] + A[1][2] * A[1][2];
    const double diag = A[0][0] * A[0][0] + A[1][1] * A[1][1] + A[2][2] * A[2][2];
    if (off <= 1e-30 * diag || off == 0.0) break;
    for (const auto& r : pq) {
      const int p = r[0], q = r[1];
      if (A[p][q] == 0.0) continue;
      const double theta = (A[q][q] - A[p][p]) / (2.0 * A[p][q]);
      const double t = (theta >= 0.0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
      const double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
      double J[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
      J[p][p] = c, J[q][q] = c, J[p][q] = s, J[q][p] = -s;
      double T[3][3], B[3][3], W[3][3];
      for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
          T[i][j] = 0.0;
          for (int k = 0; k < 3; ++k) T[i][j] += A[i][k] * J[k][j];
        }
      for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
          B[i][j] = 0.0;
          W[i][j] = 0.0;
          for (int k = 0; k < 3; ++k) B[i][j] += J[k][i] * T[k][j], W[i][j] += V[i][k] * J[k][j];
        }
      for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) A[i][j] = B[i][j], V[i][j] = W[i][j];
    }
  }
  int m = 0;
  for (int i = 1; i < 3; ++i)
    if (A[i][i] < A[m][m]) m = i;
  return v_unit(Vec3{V[0][m], V[1][m], V[2][m]});
}

// The chord ACROSS for (e): as chord(), but each side also stops once it has run more
// than 1.5 voxels through voxels under `iso` (one surface layer of partial voxels
// still counts; a sub-voxel film across a hole does not carry the chord on).
inline double across_chord(const VoxelGrid& g, const std::vector<double>& density, Vec3 p, Vec3 dir, double floor,
                           double iso, double cap) {
  constexpr double step = 0.125;
  double total = 0.0;
  for (int sgn : {1, -1}) {
    double low = 0.0;
    for (int m = 0;; ++m) {
      const double t = step * (m + 0.5);
      if (t > cap) return std::numeric_limits<double>::infinity();
      const double f = fill_at(g, density, p.x + sgn * t * dir.x, p.y + sgn * t * dir.y, p.z + sgn * t * dir.z, floor);
      if (f < 0.0) break;
      low = f < iso ? low + step : 0.0;
      if (low > 1.5) break;
      total += f * step;
    }
  }
  return total;
}

// Does a flat disc of radius `rho` (voxels), in the plane through p spanned by e1, e2,
// and containing p, fit in the solid? Disc centres p + s (cos f e1 + sin f e2), s = 0,
// 1, .. <= rho, 16 directions f; a disc fits when its centre and the samples on its
// rim and its half-radius circle (about 0.75 voxels apart) are all solid. A sample is
// solid when any point within +/- `tol` of it along n (half-voxel steps) has a fill
// >= floor: a surface voxel's plane, a staircase, a gently curved wall still pass.
inline bool disc_fits(const VoxelGrid& g, const std::vector<double>& density, Vec3 p, Vec3 n, Vec3 e1, Vec3 e2,
                      double rho, double tol, double floor) {
  auto solid = [&](Vec3 q) {
    if (fill_at(g, density, q.x, q.y, q.z, floor) >= 0.0) return true;
    for (double o = 0.5; o <= tol + 1e-9; o += 0.5)
      for (int sgn : {1, -1}) {
        const Vec3 r = v_add(q, v_mul(n, sgn * o));
        if (fill_at(g, density, r.x, r.y, r.z, floor) >= 0.0) return true;
      }
    return false;
  };
  const int ns = int(std::floor(rho));
  for (int s = 0; s <= ns; ++s)
    for (int f = 0; f < (s == 0 ? 1 : 16); ++f) {
      const double a = M_PI * f / 8.0;
      const Vec3 c = v_add(p, v_mul(v_add(v_mul(e1, std::cos(a)), v_mul(e2, std::sin(a))), double(s)));
      if (!solid(c)) continue;
      bool ok = true;
      for (double r : {rho, 0.5 * rho}) {
        const int m = std::max(8, int(std::ceil(2.0 * M_PI * r / 0.75)));
        for (int q = 0; q < m && ok; ++q) {
          const double b = 2.0 * M_PI * q / m;
          ok = solid(v_add(c, v_add(v_mul(e1, r * std::cos(b)), v_mul(e2, r * std::sin(b)))));
        }
        if (!ok) break;
      }
      if (ok) return true;
    }
  return false;
}

}  // namespace member_detail

// (a) only: the diameter of the largest ball centred at each voxel of the mask
// (tag != Empty and density >= iso), in voxels; 0 off the mask. See the header.
inline std::vector<double> local_thickness_voxels(const VoxelGrid& grid, const std::vector<double>& density,
                                                  double iso = 0.5) {
  if (density.size() != grid.voxel_count())
    throw std::invalid_argument("local_thickness_voxels: density size != grid.voxel_count()");
  std::vector<std::uint8_t> solid(grid.voxel_count(), 0);
  for (std::size_t v = 0; v < solid.size(); ++v)
    solid[v] = grid.tags[v] != VoxelTag::Empty && density[v] >= iso ? 1 : 0;
  std::vector<double> t = member_detail::edt_to_air_squared(grid, solid);
  for (std::size_t v = 0; v < t.size(); ++v) t[v] = solid[v] ? 2.0 * std::sqrt(t[v]) - 1.0 : 0.0;
  return t;
}

inline MemberFind find_members(const VoxelGrid& grid, const std::vector<double>& density,
                               const MemberFindOptions& opt = {}) {
  using namespace member_detail;
  MemberFind out;
  const std::size_t n = grid.voxel_count();
  if (density.size() != n) throw std::invalid_argument("find_members: density size != grid.voxel_count()");
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  const double h = grid.spacing;
  // (a)
  out.local_thickness_voxels = local_thickness_voxels(grid, density, opt.iso);
  // (e) ROD / PLATE / BULK per solid voxel (see the header), serial, index order.
  out.shape.assign(n, std::uint8_t(LocalShape::Off));
  out.across_voxels.assign(n, 0.0f);
  std::vector<float>& across = out.across_voxels;
  std::vector<std::array<float, 3>> across_dir;  // its direction, per PLATE voxel (indexed by plate_slot)
  std::vector<std::int32_t> plate_slot(n, -1);
  {
    const double mt = opt.max_thickness_voxels;
    const double rc = 0.5 * mt + opt.shape_radius_extra;
    const int ri = int(std::ceil(rc));
    const double rc2 = rc * rc;
    for (std::size_t v = 0; v < n; ++v) {
      if (!(out.local_thickness_voxels[v] > 0.0)) continue;
      out.shape[v] = std::uint8_t(LocalShape::Bulk);
      if (out.local_thickness_voxels[v] >= mt + 1.0) continue;
      const int i = int(v % nx), j = int((v / nx) % ny), k = int(v / (std::size_t(nx) * ny));
      // The across direction: the least-spread axis of the solid voxel centres within rc.
      double S[3] = {0, 0, 0}, C[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
      int cnt = 0;
      for (int dz = -ri; dz <= ri; ++dz)
        for (int dy = -ri; dy <= ri; ++dy)
          for (int dx = -ri; dx <= ri; ++dx) {
            if (double(dx * dx + dy * dy + dz * dz) > rc2) continue;
            const int a = i + dx, b = j + dy, e = k + dz;
            if (a < 0 || b < 0 || e < 0 || a >= nx || b >= ny || e >= nz) continue;
            if (!(out.local_thickness_voxels[grid.index(a, b, e)] > 0.0)) continue;
            const double d3[3] = {double(dx), double(dy), double(dz)};
            ++cnt;
            for (int p = 0; p < 3; ++p) {
              S[p] += d3[p];
              for (int q = 0; q < 3; ++q) C[p][q] += d3[p] * d3[q];
            }
          }
      for (int p = 0; p < 3; ++p)
        for (int q = 0; q < 3; ++q) C[p][q] -= S[p] * S[q] / cnt;
      const Vec3 nrm = sym3_smallest_eigenvector(C);
      const Vec3 P{i + 0.5, j + 0.5, k + 0.5};
      const double cn = across_chord(grid, density, P, nrm, opt.fill_floor, opt.iso, mt);
      across[v] = std::isfinite(cn) ? float(cn) : -1.0f;
      if (!(cn < mt)) continue;  // thick across its thinnest-looking direction: BULK
      // PLATE if a disc of diameter rod_width_factor x the chord, in the plane across
      // nrm, containing P, fits in the solid; else ROD.
      const double t = std::max(1.0, cn);
      Vec3 e1, e2;
      v_plane_basis(nrm, e1, e2);
      const bool rod = !disc_fits(grid, density, P, nrm, e1, e2, 0.5 * opt.rod_width_factor * t, 0.5 * t,
                                  opt.fill_floor);
      out.shape[v] = std::uint8_t(rod ? LocalShape::Rod : LocalShape::Plate);
      if (!rod) {
        plate_slot[v] = std::int32_t(across_dir.size());
        across_dir.push_back({float(nrm.x), float(nrm.y), float(nrm.z)});
      }
    }
  }
  // (e) plate regions: 26-connected PLATE voxels, seeded in index order.
  {
    std::vector<std::uint8_t> seen(n, 0);
    std::vector<std::size_t> stack;
    for (std::size_t s = 0; s < n; ++s) {
      if (seen[s] || out.shape[s] != std::uint8_t(LocalShape::Plate)) continue;
      PlateRegion pr;
      seen[s] = 1;
      stack.assign(1, s);
      while (!stack.empty()) {
        const std::size_t v = stack.back();
        stack.pop_back();
        pr.voxels.push_back(v);
        const int i = int(v % nx), j = int((v / nx) % ny), k = int(v / (std::size_t(nx) * ny));
        for (int dz = -1; dz <= 1; ++dz)
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
              const int a = i + dx, b = j + dy, e = k + dz;
              if (a < 0 || b < 0 || e < 0 || a >= nx || b >= ny || e >= nz) continue;
              const std::size_t w = grid.index(a, b, e);
              if (seen[w] || out.shape[w] != std::uint8_t(LocalShape::Plate)) continue;
              seen[w] = 1;
              stack.push_back(w);
            }
      }
      std::sort(pr.voxels.begin(), pr.voxels.end());
      double fills = 0.0;
      Vec3 nsum{0, 0, 0}, nref{0, 0, 0};
      for (std::size_t v : pr.voxels) {
        pr.thickness_voxels.push_back(across[v]);
        fills += std::min(1.0, density[v]);
        const auto& d = across_dir[std::size_t(plate_slot[v])];
        Vec3 nv{d[0], d[1], d[2]};
        if (v == pr.voxels.front()) nref = nv;
        if (v_dot(nv, nref) < 0.0) nv = v_mul(nv, -1.0);
        nsum = v_add(nsum, nv);
      }
      std::vector<double> sorted = pr.thickness_voxels;
      std::sort(sorted.begin(), sorted.end());
      const std::size_t c = sorted.size();
      pr.thinnest_voxels = sorted.front();
      pr.median_voxels = c % 2 ? sorted[c / 2] : 0.5 * (sorted[c / 2 - 1] + sorted[c / 2]);
      pr.thinnest_mm = pr.thinnest_voxels * h;
      pr.median_mm = pr.median_voxels * h;
      pr.area_voxels = fills / std::max(1.0, pr.median_voxels);
      pr.area_mm2 = pr.area_voxels * h * h;
      pr.normal = v_canonical(v_unit(nsum));
      const double side = opt.plate_min_area_factor * pr.median_voxels;
      if (pr.area_voxels < side * side) continue;
      out.plates.push_back(std::move(pr));
    }
  }
  // (b)
  out.skeleton.assign(n, 0);
  for (std::size_t v = 0; v < n; ++v) out.skeleton[v] = out.local_thickness_voxels[v] > 0.0 ? 1 : 0;
  thin_to_curves(grid, out.skeleton);
  const std::vector<std::uint8_t>& sk = out.skeleton;
  // (c) runs
  // The skeleton's links: 26-neighbours, less every REDUNDANT link, one that has a
  // skeleton voxel next to both its ends and nearer to each than they are to each
  // other (a staircase step's diagonal beside its two short steps: kept, it would make
  // a triangle of three junctions and split a slanted bar at every step). Connectivity
  // is kept: each dropped link has a path of strictly shorter links beside it.
  auto coords = [&](std::size_t v, int& i, int& j, int& k) {
    i = int(v % nx), j = int((v / nx) % ny), k = int(v / (std::size_t(nx) * ny));
  };
  auto linked = [&](int i, int j, int k, int a, int b, int e) {
    const int d2 = (a - i) * (a - i) + (b - j) * (b - j) + (e - k) * (e - k);
    if (d2 == 1) return true;
    for (int z = std::max(k, e) - 1; z <= std::min(k, e) + 1; ++z)
      for (int y = std::max(j, b) - 1; y <= std::min(j, b) + 1; ++y)
        for (int x = std::max(i, a) - 1; x <= std::min(i, a) + 1; ++x) {
          if (x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz) continue;
          if ((x == i && y == j && z == k) || (x == a && y == b && z == e)) continue;
          if (!sk[grid.index(x, y, z)]) continue;
          const int d1 = (x - i) * (x - i) + (y - j) * (y - j) + (z - k) * (z - k);
          const int d3 = (x - a) * (x - a) + (y - b) * (y - b) + (z - e) * (z - e);
          if (d1 < d2 && d3 < d2) return false;
        }
    return true;
  };
  auto neighbours = [&](std::size_t v, std::size_t* nbr) {
    int i, j, k;
    coords(v, i, j, k);
    int c = 0;
    for (int dz = -1; dz <= 1; ++dz)
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          if (!dx && !dy && !dz) continue;
          const int a = i + dx, b = j + dy, e = k + dz;
          if (a < 0 || b < 0 || e < 0 || a >= nx || b >= ny || e >= nz) continue;
          const std::size_t w = grid.index(a, b, e);
          if (sk[w] && linked(i, j, k, a, b, e)) nbr[c++] = w;
        }
    return c;
  };
  std::size_t nb[26], nb2[26];
  // SPURS: thinning a slanted plate leaves short side branches (3 voxels on a bar
  // 3 thick at 20 to 30 degrees), and each makes a junction that splits the member.
  // An end branch (free end to a junction, through link-2 voxels) no longer than the
  // junction's local thickness + 1 voxels lies inside the member's own section: it is
  // removed (repeated, at most 4 passes, while any is found). Members are at least
  // min_member_points long, so no member is lost this way.
  std::vector<std::size_t> pts;
  for (std::size_t v = 0; v < n; ++v)
    if (sk[v]) pts.push_back(v);
  for (int pass = 0; pass < 4; ++pass) {
    std::vector<std::size_t> drop, branch;
    for (std::size_t e0 : pts) {
      if (!sk[e0] || neighbours(e0, nb) != 1) continue;
      branch.assign(1, e0);
      std::size_t prev = e0, cur = nb[0];
      const int lim = int(std::ceil(opt.max_thickness_voxels)) + 2;
      for (;;) {
        const int d = neighbours(cur, nb2);
        if (d >= 3) {
          if (int(branch.size()) <= int(std::ceil(out.local_thickness_voxels[cur])) + 1)
            drop.insert(drop.end(), branch.begin(), branch.end());
          break;
        }
        if (d != 2 || int(branch.size()) > lim) break;
        branch.push_back(cur);
        const std::size_t next = nb2[0] == prev ? nb2[1] : nb2[0];
        prev = cur;
        cur = next;
      }
    }
    if (drop.empty()) break;
    for (std::size_t v : drop) out.skeleton[v] = 0;
    std::size_t w = 0;
    for (std::size_t v : pts)
      if (sk[v]) pts[w++] = v;
    pts.resize(w);
  }
  out.skeleton_voxels = pts.size();
  std::vector<std::uint8_t> visited(n, 0);  // degree-2 voxels already in a run
  std::vector<std::vector<std::size_t>> runs;
  std::vector<bool> closed;
  for (std::size_t b : pts) {  // runs from each junction or end
    const int deg = neighbours(b, nb);
    if (deg == 2) continue;
    for (int q = 0; q < deg; ++q) {
      std::size_t prev = b, cur = nb[q];
      std::vector<std::size_t> run{b};
      if (neighbours(cur, nb2) == 2) {
        if (visited[cur]) continue;
      } else if (cur < b) {
        continue;  // a direct junction-to-junction step: taken once, from the lower index
      }
      for (;;) {
        run.push_back(cur);
        const int d = neighbours(cur, nb2);
        if (d != 2) break;
        visited[cur] = 1;
        const std::size_t next = nb2[0] == prev ? nb2[1] : nb2[0];
        prev = cur;
        cur = next;
      }
      runs.push_back(std::move(run));
      closed.push_back(false);
    }
  }
  for (std::size_t b : pts) {  // closed loops: every voxel of degree 2
    if (visited[b] || neighbours(b, nb) != 2) continue;
    std::vector<std::size_t> run{b};
    visited[b] = 1;
    std::size_t prev = b, cur = nb[0];
    while (cur != b) {
      run.push_back(cur);
      visited[cur] = 1;
      neighbours(cur, nb2);
      const std::size_t next = nb2[0] == prev ? nb2[1] : nb2[0];
      prev = cur;
      cur = next;
    }
    runs.push_back(std::move(run));
    closed.push_back(true);
  }
  out.runs = int(runs.size());
  // (c) members on each run, (d) their cuts
  const double cos_kink = std::cos(opt.kink_degrees * M_PI / 180.0);
  const double cap = 2.0 * opt.max_thickness_voxels + 2.0;
  for (std::size_t r = 0; r < runs.size(); ++r) {
    const std::vector<std::size_t>& run = runs[r];
    const int m = int(run.size());
    if (m < opt.min_member_points) continue;
    std::vector<Vec3> P(m);  // voxel coordinates of the centres
    for (int q = 0; q < m; ++q) {
      const std::size_t v = run[q];
      P[q] = {int(v % nx) + 0.5, int((v / nx) % ny) + 0.5, int(v / (std::size_t(nx) * ny)) + 0.5};
    }
    const int w0 = std::max(1, opt.tangent_half_window);
    // Points q0..q1 (q0 <= q1; a closed run wraps; an open run is cut at its ends).
    std::vector<Vec3> win;
    auto gather_pts = [&](int q0, int q1) {
      win.clear();
      if (!closed[r]) q0 = std::max(q0, 0), q1 = std::min(q1, m - 1);
      for (int s = q0; s <= q1; ++s) win.push_back(P[((s % m) + m) % m]);
      return int(win.size());
    };
    std::vector<Vec3> tangent(m);
    std::vector<double> thick(m, std::numeric_limits<double>::infinity());
    std::vector<bool> thin(m, false);
    for (int q = 0; q < m; ++q) {
      // The local thickness sets the windows (capped: thick points are not read).
      const double lt = std::min(out.local_thickness_voxels[run[q]], opt.max_thickness_voxels + 1.0);
      const int half_lim = closed[r] ? std::max(1, (m - 1) / 2) : m;
      const int wt = std::min(half_lim, std::max(w0, int(std::ceil(opt.tangent_thickness_factor * lt)) + 2));
      const int wc = std::min(half_lim, std::max(3, int(std::ceil(opt.corner_thickness_factor * lt)) + 2));
      // Tangent: the least-squares line through +/- wt points (a staircase skeleton
      // is not read point by point).
      int c = gather_pts(q - wt, q + wt);
      tangent[q] = principal_direction(win.data(), c, v_sub(win.back(), win.front()));
      // Corner: the lines fitted to the wc points behind and the wc points ahead
      // (each with q) turn by more than kink_degrees.
      bool corner = false;
      const int cb = gather_pts(q - wc, q);
      if (cb >= 3) {
        const Vec3 back = principal_direction(win.data(), cb, v_sub(win.back(), win.front()));
        const int cf = gather_pts(q, q + wc);
        if (cf >= 3) {
          const Vec3 fwd = principal_direction(win.data(), cf, v_sub(win.back(), win.front()));
          corner = v_dot(back, fwd) < cos_kink;
        }
      }
      if (corner || out.local_thickness_voxels[run[q]] >= opt.max_thickness_voxels + 1.0) continue;
      Vec3 e1, e2;
      v_plane_basis(tangent[q], e1, e2);
      double best = std::numeric_limits<double>::infinity();
      for (int a = 0; a < 36; ++a) {
        const double ang = M_PI * a / 36.0;
        const Vec3 dir = v_add(v_mul(e1, std::cos(ang)), v_mul(e2, std::sin(ang)));
        best = std::min(best, chord(grid, density, P[q], dir, opt.fill_floor, cap));
      }
      thick[q] = best;
      thin[q] = best < opt.max_thickness_voxels && out.shape[run[q]] == std::uint8_t(LocalShape::Rod);
    }
    // A closed loop starts its scan at a non-thin point, so no member wraps the seam.
    int start = 0;
    if (closed[r])
      for (int q = 0; q < m; ++q)
        if (!thin[q]) {
          start = q;
          break;
        }
    // (a loop thin all round: start stays 0, one member)
    int q = 0;
    while (q < m) {
      if (!thin[(start + q) % m]) {
        ++q;
        continue;
      }
      int e = q;
      while (e < m && thin[(start + e) % m]) ++e;
      if (e - q >= opt.min_member_points) {
        FoundMember fm;
        // The cut is not taken within a thickness + 1 point of the member's ends (a
        // chord there crosses an end face or a junction), when the member is longer.
        double tall = std::numeric_limits<double>::infinity();
        for (int s = q; s < e; ++s) tall = std::min(tall, thick[(start + s) % m]);
        const int margin = int(std::ceil(tall)) + 1;
        const int c0 = e - q > 2 * margin + 1 ? q + margin : q, c1 = e - q > 2 * margin + 1 ? e - margin : e;
        double tmin = std::numeric_limits<double>::infinity();
        for (int s = c0; s < c1; ++s) tmin = std::min(tmin, thick[(start + s) % m]);
        const double mid = 0.5 * (q + e - 1);
        const double tie = std::max(opt.tie_voxels, opt.tie_fraction * tmin);
        int cut = -1;
        for (int s = c0; s < c1; ++s)
          if (thick[(start + s) % m] <= tmin + tie &&
              (cut < 0 || std::fabs(s - mid) < std::fabs(cut - mid)))
            cut = s;
        for (int s = q; s < e; ++s) {
          const int idx = (start + s) % m;
          fm.points.push_back({grid.origin.x + P[idx].x * h, grid.origin.y + P[idx].y * h,
                               grid.origin.z + P[idx].z * h});
          fm.thickness_voxels.push_back(thick[idx]);
          if (s > q) fm.length_mm += v_norm(v_sub(fm.points.back(), fm.points[fm.points.size() - 2]));
        }
        fm.cut_index = cut - q;
        fm.cut_point = fm.points[fm.cut_index];
        {  // the cut normal: the least-squares line through the member's points within
           // +/- max(6, 3 x thickness) of the cut (as member_cut's straight reading)
          const int wn = std::max(6, int(std::ceil(3.0 * thick[(start + cut) % m])));
          win.clear();
          for (int s = std::max(q, cut - wn); s <= std::min(e - 1, cut + wn); ++s) win.push_back(P[(start + s) % m]);
          fm.cut_normal = v_canonical(int(win.size()) >= 3
                                          ? principal_direction(win.data(), int(win.size()), tangent[(start + cut) % m])
                                          : tangent[(start + cut) % m]);
        }
        fm.thickness_voxels_at_cut = thick[(start + cut) % m];
        fm.thickness_mm = fm.thickness_voxels_at_cut * h;
        // Noise (e): under 1.5 voxels through (an edge, surface roughness), or shorter
        // than 2 thicknesses (a spur).
        if (fm.thickness_voxels_at_cut >= opt.min_member_thickness_voxels &&
            fm.length_mm >= opt.min_length_factor * fm.thickness_mm)
          out.members.push_back(std::move(fm));
      }
      q = e;
    }
  }
  return out;
}

// ── SECTION-FORCE STRESS AT A CUT ───────────────────────────────────────────────
// The measuring arm of test_to_strength_cut_skin, as a shared function.
//   The negative side L = solid voxels (tag != Empty) whose centre is on the
//   negative side of the plane (normal . (centre - point) < 0). The CUT NODES =
//   nodes touching both a solid voxel of L and a solid voxel on the positive side,
//   flood-filled (node 26-neighbours) from the cut node nearest `point`, so a plane
//   that also crosses another part reads only this one. The section's force F and
//   moment = the sum over the cut nodes of (K_L u), the unconstrained operator over
//   L's elements alone (E from simp_youngs of the voxel's density, as the solve),
//   i.e. the force the positive side puts on L across the cut (a staircase cut is a
//   valid cut). N = F . normal (+ = tension).
//   The SECTION from the model's own fills, about its own centroid:
//   * a cut on a NODE PLANE (the normal within `snap_degrees` of a grid axis: then
//     exactly that axis, and the point moved to the nearest node plane): the voxel
//     slab on the positive side touching the cut nodes; area = sum fill x h^2;
//     second moments with each voxel's fill smeared over it (+ h^2/12); the extreme
//     fibre = the outermost voxel's inner edge plus fill x h. This is the arm's
//     maths unchanged (test_to_strength_cut_skin, (1) "model section").
//   * any other cut (SlantedSection::Reconstructed, the default since 2026-11-28):
//     the faces are REBUILT inside each partly filled voxel before the plane is
//     sampled. Each such voxel gets a flat face: its normal from the fill gradient
//     (Youngs' 3x3x3 weights), its position so the material on its side is exactly
//     the voxel's fill (PLIC, as in volume-of-fluid codes). The plane is sampled at
//     `sample_voxels` spacing; each sample square counts the exact share of it on
//     the material side of its voxel's face (full voxels count whole). Taking a
//     voxel's fill as a smear instead (the old rule, SlantedSection::FillSampled)
//     blurs the faces by about a voxel and overstates the second moment: -10 to
//     -20 % on a slanted member 3 or 4 voxels thick (stage-4 file, "slanted cut").
//     The section is sampled twice: the second time with the sample rows lined up
//     across the stress gradient, so the extreme fibre is the outermost sample's
//     inner edge plus its material share.
//   * any other cut, SlantedSection::FillSampled (the first version, kept for the
//     comparison rows): a sample counts with its voxel's fill; the extreme fibre =
//     the outermost strip's edge moved in by each strip's empty share.
//   Bending: the in-plane moment m about the centroid (torsion dropped), the stress
//   gradient g with J g = n x m (J the section's 2 x 2 second-moment tensor: biaxial
//   bending, no principal axes needed); stress = |N| / A + |g| c, c the extreme
//   fibre along g (the arm's |N| / A + |M| c / I when the bending is about one axis).
//   CURVED (cut.curved, from member_cut / member_curvature; never snapped onto a node
//   plane): the bending about the curve's axis is read with the curved-beam
//   (Winkler-Bach) formula, sigma = M (r - r_n) / (A e r), r the distance from the
//   axis, r_n = A / integral(dA / r) the neutral radius, e = r_centroid - r_n, at the
//   inner and outer faces (the larger); any bending about the other in-plane axis is
//   added by the straight rule; stress = |N| / A + both.
struct SectionCut {
  Vec3 point;   // model units
  Vec3 normal;  // need not be unit
  bool curved = false;  // read the bending about `axis` as a curved beam
  Vec3 centre;          // a point on the axis of curvature (model units)
  Vec3 axis;            // the axis of curvature's direction (need not be unit)
};

enum class SlantedSection { Reconstructed, FillSampled };

struct SectionStress {
  bool ok = false;
  bool on_node_plane = false;  // the slab (arm's) section was used
  std::size_t cut_nodes = 0;
  Vec3 point, normal;          // as used (snapped onto a node plane when on_node_plane)
  Vec3 force;                  // sum of the cut nodes' forces
  Vec3 moment_at_point;        // sum (r - point) x F
  double axial = 0.0;          // N = force . normal
  double area = 0.0;           // model's own fills
  Vec3 centroid;
  double bending_moment = 0.0; // |in-plane moment about the centroid|
  double extreme_fibre = 0.0;  // c, along the stress gradient
  double stress = 0.0;         // |N| / A + |g| c
  bool curved = false;         // read as a curved beam (Winkler-Bach)
  double curve_radius = 0.0;   // the centroid's distance from the axis of curvature
  double neutral_shift = 0.0;  // e = r_centroid - r_neutral
  Vec3 moment_about(const Vec3& c) const {
    using namespace member_detail;
    return v_sub(moment_at_point, v_cross(v_sub(c, point), force));
  }
};

inline SectionStress section_force_stress(const VoxelGrid& g, const std::vector<double>& density,
                                          const SimpParams& params, const std::vector<double>& u,
                                          const SectionCut& cut, double snap_degrees = 10.0,
                                          double sample_voxels = 0.125,
                                          SlantedSection slanted = SlantedSection::Reconstructed) {
  using namespace member_detail;
  SectionStress out;
  const std::size_t nvox = g.voxel_count();
  if (density.size() != nvox) throw std::invalid_argument("section_force_stress: density size != grid.voxel_count()");
  if (u.size() != 3 * static_cast<std::size_t>(fea_node_count(g)))
    throw std::invalid_argument("section_force_stress: u size != 3 * fea_node_count");
  const double h = g.spacing;
  const int nx = g.nx, ny = g.ny, nz = g.nz, nxn = nx + 1, nyn = ny + 1, nzn = nz + 1;
  Vec3 n = v_unit(cut.normal);
  Vec3 p = cut.point;
  if (!(v_norm(n) > 0.0)) return out;
  // Snap onto a node plane.
  int axis = 0;
  for (int a = 1; a < 3; ++a)
    if (std::fabs(v_comp(n, a)) > std::fabs(v_comp(n, axis))) axis = a;
  int plane = 0;  // the node-plane index along `axis`
  if (!cut.curved && std::fabs(v_comp(n, axis)) >= std::cos(snap_degrees * M_PI / 180.0)) {
    out.on_node_plane = true;
    const double sgn = v_comp(n, axis) < 0.0 ? -1.0 : 1.0;
    n = {axis == 0 ? sgn : 0.0, axis == 1 ? sgn : 0.0, axis == 2 ? sgn : 0.0};
    const double o = v_comp(g.origin, axis);
    plane = int(std::lround((v_comp(p, axis) - o) / h));
    const double snapped = o + plane * h;
    if (axis == 0) p.x = snapped;
    else if (axis == 1) p.y = snapped;
    else p.z = snapped;
  }
  out.point = p;
  out.normal = n;
  // Sides, and node bits: 1 = touches a solid negative voxel, 2 = a solid positive one.
  const std::size_t nnodes = std::size_t(nxn) * nyn * nzn;
  std::vector<std::uint8_t> bits(nnodes, 0);
  std::vector<std::uint8_t> negative(nvox, 0);
  auto node_id = [&](int a, int b, int c) { return std::size_t(a) + std::size_t(nxn) * (std::size_t(b) + std::size_t(nyn) * c); };
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        const std::size_t v = g.index(i, j, k);
        if (g.tags[v] == VoxelTag::Empty) continue;
        const Vec3 c{g.origin.x + (i + 0.5) * h, g.origin.y + (j + 0.5) * h, g.origin.z + (k + 0.5) * h};
        const bool neg = v_dot(n, v_sub(c, p)) < 0.0;
        negative[v] = neg ? 1 : 0;
        for (int dk = 0; dk < 2; ++dk)
          for (int dj = 0; dj < 2; ++dj)
            for (int di = 0; di < 2; ++di) bits[node_id(i + di, j + dj, k + dk)] |= neg ? 1 : 2;
      }
  // The cut node nearest the point, then the flood (bit 4).
  std::size_t seed = nnodes;
  double best = std::numeric_limits<double>::infinity();
  for (int c = 0; c < nzn; ++c)
    for (int b = 0; b < nyn; ++b)
      for (int a = 0; a < nxn; ++a) {
        const std::size_t id = node_id(a, b, c);
        if ((bits[id] & 3) != 3) continue;
        const Vec3 r{g.origin.x + a * h, g.origin.y + b * h, g.origin.z + c * h};
        const Vec3 d = v_sub(r, p);
        const double d2 = v_dot(d, d);
        if (d2 < best) {
          best = d2;
          seed = id;
        }
      }
  if (seed == nnodes) return out;
  std::vector<std::size_t> stack{seed}, cutnodes;
  bits[seed] |= 4;
  while (!stack.empty()) {
    const std::size_t id = stack.back();
    stack.pop_back();
    cutnodes.push_back(id);
    const int a = int(id % nxn), b = int((id / nxn) % nyn), c = int(id / (std::size_t(nxn) * nyn));
    for (int dc = -1; dc <= 1; ++dc)
      for (int db = -1; db <= 1; ++db)
        for (int da = -1; da <= 1; ++da) {
          const int aa = a + da, bb = b + db, cc = c + dc;
          if (aa < 0 || bb < 0 || cc < 0 || aa >= nxn || bb >= nyn || cc >= nzn) continue;
          const std::size_t w = node_id(aa, bb, cc);
          if ((bits[w] & 3) != 3 || (bits[w] & 4)) continue;
          bits[w] |= 4;
          stack.push_back(w);
        }
  }
  std::sort(cutnodes.begin(), cutnodes.end());
  out.cut_nodes = cutnodes.size();
  // K_L u.
  std::vector<double> youngs(nvox, 0.0);
  for (std::size_t v = 0; v < nvox; ++v)
    if (g.tags[v] != VoxelTag::Empty) youngs[v] = simp_youngs(params, density[v]);
  VoxelGrid left = g;
  for (std::size_t v = 0; v < nvox; ++v)
    if (!negative[v]) left.tags[v] = VoxelTag::Empty;
  const std::vector<double> Ku = fea_matfree_apply(left, youngs, params.poisson, u);
  for (std::size_t id : cutnodes) {
    const int a = int(id % nxn), b = int((id / nxn) % nyn), c = int(id / (std::size_t(nxn) * nyn));
    const std::size_t dof = 3 * static_cast<std::size_t>(fea_node_index(g, a, b, c));
    const Vec3 F{Ku[dof], Ku[dof + 1], Ku[dof + 2]};
    const Vec3 r{g.origin.x + a * h, g.origin.y + b * h, g.origin.z + c * h};
    out.force = v_add(out.force, F);
    out.moment_at_point = v_add(out.moment_at_point, v_cross(v_sub(r, p), F));
  }
  out.axial = v_dot(out.force, n);
  if (!out.on_node_plane && slanted == SlantedSection::Reconstructed) {
    // ── The slanted (or curved) section with the faces rebuilt in each voxel. ──
    const double cs = sample_voxels * h;  // sample square side
    struct Smp { double u, v, area, frac; };
    struct Plic { double m[3]; double mu; bool ok; };
    std::unordered_map<std::size_t, Plic> plic;
    auto fillv = [&](int i, int j, int k) -> double {
      if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) return 0.0;
      const std::size_t v = g.index(i, j, k);
      if (g.tags[v] == VoxelTag::Empty) return 0.0;
      return std::min(1.0, std::max(0.0, density[v]));
    };
    // The face in voxel (i,j,k): material where m . y >= mu, y in [0,1]^3 the voxel's own coordinates.
    auto plic_of = [&](int i, int j, int k) -> const Plic& {
      const std::size_t v = g.index(i, j, k);
      const auto it = plic.find(v);
      if (it != plic.end()) return it->second;
      Plic P{};
      double gr[3] = {0.0, 0.0, 0.0};
      // Youngs' gradient, summed over this voxel and its partly filled 26 neighbours
      // (the face's normal smoothed along the face).
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int I = i + di, J = j + dj, K = k + dk;
            const bool self = !di && !dj && !dk;
            if (!self) {
              const double fn = fillv(I, J, K);
              if (!(fn > 0.0 && fn < 1.0)) continue;
            }
            for (int b = -1; b <= 1; ++b)
              for (int a = -1; a <= 1; ++a) {
                const double wgt = (a == 0 ? 2.0 : 1.0) * (b == 0 ? 2.0 : 1.0);
                gr[0] += wgt * (fillv(I + 1, J + a, K + b) - fillv(I - 1, J + a, K + b));
                gr[1] += wgt * (fillv(I + a, J + 1, K + b) - fillv(I + a, J - 1, K + b));
                gr[2] += wgt * (fillv(I + a, J + b, K + 1) - fillv(I + a, J + b, K - 1));
              }
          }
      const double gl = std::sqrt(gr[0] * gr[0] + gr[1] * gr[1] + gr[2] * gr[2]);
      P.ok = gl > 1e-12;
      if (P.ok) {
        double lo = 0.0, hi = 0.0;
        for (int c = 0; c < 3; ++c) {
          P.m[c] = gr[c] / gl;
          (P.m[c] < 0.0 ? lo : hi) += P.m[c];
        }
        const double f = fillv(i, j, k);
        for (int it2 = 0; it2 < 60; ++it2) {
          const double mid = 0.5 * (lo + hi);
          (box_above(P.m, 3, mid) > f ? lo : hi) = mid;
        }
        P.mu = 0.5 * (lo + hi);
      }
      return plic.emplace(v, P).first->second;
    };
    // A voxel belongs to this cut when a cut node lies on it or on a voxel next to it
    // (a partly filled face voxel the plane crosses need not touch a cut node itself).
    auto touches = [&](int i, int j, int k) {
      for (int dk = -1; dk < 3; ++dk)
        for (int dj = -1; dj < 3; ++dj)
          for (int di = -1; di < 3; ++di) {
            const int a = i + di, b = j + dj, c = k + dk;
            if (a < 0 || b < 0 || c < 0 || a >= nxn || b >= nyn || c >= nzn) continue;
            if (bits[node_id(a, b, c)] & 4) return true;
          }
      return false;
    };
    auto sample = [&](Vec3 b1, Vec3 b2, std::vector<Smp>& smp) {
      smp.clear();
      double umin = std::numeric_limits<double>::infinity(), umax = -umin, vmin = umin, vmax = -umin;
      for (std::size_t id : cutnodes) {
        const int a = int(id % nxn), b = int((id / nxn) % nyn), c = int(id / (std::size_t(nxn) * nyn));
        const Vec3 d = v_sub(Vec3{g.origin.x + a * h, g.origin.y + b * h, g.origin.z + c * h}, p);
        umin = std::min(umin, v_dot(d, b1));
        umax = std::max(umax, v_dot(d, b1));
        vmin = std::min(vmin, v_dot(d, b2));
        vmax = std::max(vmax, v_dot(d, b2));
      }
      umin -= h, umax += h, vmin -= h, vmax += h;
      const int mu = int(std::ceil((umax - umin) / cs)), mv = int(std::ceil((vmax - vmin) / cs));
      for (int b = 0; b < mv; ++b)
        for (int a = 0; a < mu; ++a) {
          const double su = umin + (a + 0.5) * cs, sv = vmin + (b + 0.5) * cs;
          const Vec3 q = v_add(p, v_add(v_mul(b1, su), v_mul(b2, sv)));
          const int i = int(std::floor((q.x - g.origin.x) / h)), j = int(std::floor((q.y - g.origin.y) / h)),
                    k = int(std::floor((q.z - g.origin.z) / h));
          if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) continue;
          const std::size_t v = g.index(i, j, k);
          if (g.tags[v] == VoxelTag::Empty || !(density[v] > 0.0) || !touches(i, j, k)) continue;
          double frac = 1.0;
          if (density[v] < 1.0) {
            const Plic& P = plic_of(i, j, k);
            if (!P.ok) {
              frac = density[v];
            } else {
              const Vec3 y0{(q.x - g.origin.x) / h - i, (q.y - g.origin.y) / h - j, (q.z - g.origin.z) / h - k};
              const Vec3 mv3{P.m[0], P.m[1], P.m[2]};
              const double sq[2] = {cs * v_dot(mv3, b1) / h, cs * v_dot(mv3, b2) / h};
              frac = box_above(sq, 2, P.mu - v_dot(mv3, y0) + 0.5 * (sq[0] + sq[1]));
            }
          }
          if (!(frac > 0.0)) continue;
          smp.push_back({su, sv, frac * cs * cs, frac});
        }
    };
    struct Props { double A = 0, uc = 0, vc = 0, J11 = 0, J22 = 0, J12 = 0; };
    auto props = [&](const std::vector<Smp>& smp) {
      Props P;
      double Au = 0.0, Av = 0.0;
      for (const Smp& s : smp) P.A += s.area, Au += s.area * s.u, Av += s.area * s.v;
      if (!(P.A > 0.0)) return P;
      P.uc = Au / P.A, P.vc = Av / P.A;
      for (const Smp& s : smp) {
        const double du = s.u - P.uc, dv = s.v - P.vc;
        P.J11 += s.area * (du * du + cs * cs / 12.0);
        P.J22 += s.area * (dv * dv + cs * cs / 12.0);
        P.J12 += s.area * du * dv;
      }
      return P;
    };
    // The in-plane moment about the centroid.
    auto moment_in_plane = [&](const Props& P, Vec3 b1, Vec3 b2, Vec3& centroid) {
      centroid = v_add(p, v_add(v_mul(b1, P.uc), v_mul(b2, P.vc)));
      const Vec3 Mc = out.moment_about(centroid);
      return v_sub(Mc, v_mul(n, v_dot(Mc, n)));
    };
    // The stress gradient (g1, g2) in (b1, b2) for in-plane moment m: J g = n x m.
    auto gradient = [&](const Props& P, Vec3 b1, Vec3 b2, Vec3 m, double& g1, double& g2) {
      const Vec3 bv = v_cross(n, m);
      const double c1 = v_dot(bv, b1), c2 = v_dot(bv, b2), det = P.J11 * P.J22 - P.J12 * P.J12;
      g1 = g2 = 0.0;
      if (det > 0.0) {
        g1 = (P.J22 * c1 - P.J12 * c2) / det;
        g2 = (P.J11 * c2 - P.J12 * c1) / det;
      }
    };
    // The far edge along a coordinate t (one value per sample, rows lying across t):
    // NOT the outermost sample (a sliver in a thinly filled voxel, its face tilted by
    // a poor normal, can sit a quarter voxel out), but the outer voxel layer taken as
    // an AREA (the rebuilt faces keep each voxel's material exactly): from the row
    // boundary s_d one voxel inside the outermost material, edge = s_d + (material
    // beyond s_d) / (the section's width just inside s_d, from the 4 rows there).
    auto far_edge = [&](const std::vector<Smp>& smp, const std::vector<double>& t) {
      double tmax = -std::numeric_limits<double>::infinity();
      for (std::size_t q = 0; q < smp.size(); ++q) tmax = std::max(tmax, t[q]);
      // Each sample taken as a strip cs deep in t, counted by its overlap with a zone
      // (the rows need not lie exactly across t).
      const double sd = tmax + 0.5 * cs - h;
      auto share = [&](double tq, double lo, double hi) {
        return std::max(0.0, std::min(hi, tq + 0.5 * cs) - std::max(lo, tq - 0.5 * cs)) / cs;
      };
      double beyond = 0.0, band = 0.0;
      for (std::size_t q = 0; q < smp.size(); ++q) {
        beyond += smp[q].area * share(t[q], sd, std::numeric_limits<double>::infinity());
        band += smp[q].area * share(t[q], sd - 4.0 * cs, sd);
      }
      if (!(band > 0.0)) return tmax + 0.5 * cs;
      return sd + beyond / (band / (4.0 * cs));
    };
    // The extreme fibre along the unit in-plane direction (h1, h2), either side.
    auto fibre = [&](const std::vector<Smp>& smp, const Props& P, double h1, double h2) {
      std::vector<double> tp(smp.size()), tn(smp.size());
      for (std::size_t q = 0; q < smp.size(); ++q) {
        tp[q] = (smp[q].u - P.uc) * h1 + (smp[q].v - P.vc) * h2;
        tn[q] = -tp[q];
      }
      return std::max(0.0, std::max(far_edge(smp, tp), far_edge(smp, tn)));
    };
    std::vector<Smp> smp;
    // CURVED: one pass, rows lined up across the radius.
    if (cut.curved && v_norm(cut.axis) > 0.0) {
      const Vec3 kax = v_unit(cut.axis), O = cut.centre;
      const Vec3 d0 = v_sub(p, O);
      Vec3 rad = v_sub(d0, v_mul(kax, v_dot(d0, kax)));
      rad = v_sub(rad, v_mul(n, v_dot(rad, n)));
      const Vec3 kin = v_unit(v_sub(kax, v_mul(n, v_dot(kax, n))));
      if (v_norm(rad) > 0.0 && v_norm(kin) > 0.0) {
        const Vec3 b1 = v_unit(rad), b2 = v_cross(n, b1);
        sample(b1, b2, smp);
        const Props P = props(smp);
        if (P.A > 0.0) {
          double S = 0.0, R1 = 0.0;
          std::vector<double> rp(smp.size()), rm(smp.size());
          for (std::size_t q = 0; q < smp.size(); ++q) {
            const Smp& s = smp[q];
            const Vec3 d = v_sub(v_add(p, v_add(v_mul(b1, s.u), v_mul(b2, s.v))), O);
            const double r = v_norm(v_sub(d, v_mul(kax, v_dot(d, kax))));
            S += s.area / r;
            R1 += s.area * r;
            rp[q] = r;
            rm[q] = -r;
          }
          const double rout = far_edge(smp, rp), rin = -far_edge(smp, rm);
          const double rn = P.A / S, rc = R1 / P.A, e = rc - rn;
          if (e > 1e-12 * rc && rin > 0.0) {
            Vec3 centroid;
            const Vec3 m = moment_in_plane(P, b1, b2, centroid);
            const double Mk = v_dot(m, kin);
            const Vec3 rest = v_sub(m, v_mul(kin, Mk));
            const double s_in = std::fabs(Mk) * (rn - rin) / (P.A * e * rin);
            const double s_out = std::fabs(Mk) * (rout - rn) / (P.A * e * rout);
            double g1, g2;
            gradient(P, b1, b2, rest, g1, g2);
            const double gn = std::hypot(g1, g2);
            const double c_rest = gn > 0.0 ? fibre(smp, P, g1 / gn, g2 / gn) : 0.0;
            out.area = P.A;
            out.centroid = centroid;
            out.bending_moment = v_norm(m);
            out.extreme_fibre = rc - rin;
            out.curved = true;
            out.curve_radius = rc;
            out.neutral_shift = e;
            out.stress = std::fabs(out.axial) / P.A + std::max(s_in, s_out) + gn * c_rest;
            out.ok = true;
            return out;
          }
        }
      }
    }
    // STRAIGHT: pass 1 in any basis gives the gradient; pass 2 lines the rows up across it.
    Vec3 b1, b2;
    v_plane_basis(n, b1, b2);
    sample(b1, b2, smp);
    Props P = props(smp);
    if (!(P.A > 0.0)) return out;
    Vec3 centroid;
    Vec3 m = moment_in_plane(P, b1, b2, centroid);
    double g1, g2;
    gradient(P, b1, b2, m, g1, g2);
    if (std::hypot(g1, g2) > 0.0) {
      const Vec3 a1 = v_unit(v_add(v_mul(b1, g1), v_mul(b2, g2))), a2 = v_cross(n, a1);
      std::vector<Smp> smp2;
      sample(a1, a2, smp2);
      const Props P2 = props(smp2);
      if (P2.A > 0.0) {
        b1 = a1, b2 = a2, P = P2;
        smp.swap(smp2);
        m = moment_in_plane(P, b1, b2, centroid);
        gradient(P, b1, b2, m, g1, g2);
      }
    }
    const double gn = std::hypot(g1, g2);
    out.area = P.A;
    out.centroid = centroid;
    out.bending_moment = v_norm(m);
    out.extreme_fibre = gn > 0.0 ? fibre(smp, P, g1 / gn, g2 / gn) : 0.0;
    out.stress = std::fabs(out.axial) / P.A + gn * out.extreme_fibre;
    out.ok = true;
    return out;
  }
  // The section from the model's fills: entries (in-plane u, v about p; fill weight;
  // cell size; fill for the fibre).
  struct Cell { double u, v, area, fill; };
  std::vector<Cell> cells;
  Vec3 e1, e2;
  double cell = h;
  auto touches_cut = [&](int i, int j, int k) {
    for (int dk = 0; dk < 2; ++dk)
      for (int dj = 0; dj < 2; ++dj)
        for (int di = 0; di < 2; ++di)
          if (bits[node_id(i + di, j + dj, k + dk)] & 4) return true;
    return false;
  };
  if (out.on_node_plane) {
    const int u_ax = axis == 0 ? 1 : 0, v_ax = axis == 2 ? 1 : 2;
    e1 = {u_ax == 0 ? 1.0 : 0.0, u_ax == 1 ? 1.0 : 0.0, 0.0};
    e2 = {0.0, v_ax == 1 ? 1.0 : 0.0, v_ax == 2 ? 1.0 : 0.0};
    const int slab = v_comp(n, axis) > 0.0 ? plane : plane - 1;
    const int lim[3] = {nx, ny, nz};
    if (slab >= 0 && slab < lim[axis])
      for (int k = 0; k < nz; ++k)
        for (int j = 0; j < ny; ++j)
          for (int i = 0; i < nx; ++i) {
            const int idx3[3] = {i, j, k};
            if (idx3[axis] != slab) continue;
            const std::size_t v = g.index(i, j, k);
            if (g.tags[v] == VoxelTag::Empty || !touches_cut(i, j, k)) continue;
            const Vec3 c{g.origin.x + (i + 0.5) * h, g.origin.y + (j + 0.5) * h, g.origin.z + (k + 0.5) * h};
            const Vec3 d = v_sub(c, p);
            cells.push_back({v_dot(d, e1), v_dot(d, e2), density[v] * h * h, density[v]});
          }
  } else {
    v_plane_basis(n, e1, e2);
    cell = sample_voxels * h;
    double umin = std::numeric_limits<double>::infinity(), umax = -umin, vmin = umin, vmax = -umin;
    for (std::size_t id : cutnodes) {
      const int a = int(id % nxn), b = int((id / nxn) % nyn), c = int(id / (std::size_t(nxn) * nyn));
      const Vec3 d = v_sub(Vec3{g.origin.x + a * h, g.origin.y + b * h, g.origin.z + c * h}, p);
      umin = std::min(umin, v_dot(d, e1));
      umax = std::max(umax, v_dot(d, e1));
      vmin = std::min(vmin, v_dot(d, e2));
      vmax = std::max(vmax, v_dot(d, e2));
    }
    umin -= h, umax += h, vmin -= h, vmax += h;
    const int mu = int(std::ceil((umax - umin) / cell)), mv = int(std::ceil((vmax - vmin) / cell));
    for (int b = 0; b < mv; ++b)
      for (int a = 0; a < mu; ++a) {
        const double su = umin + (a + 0.5) * cell, sv = vmin + (b + 0.5) * cell;
        const Vec3 q = v_add(p, v_add(v_mul(e1, su), v_mul(e2, sv)));
        const int i = int(std::floor((q.x - g.origin.x) / h)), j = int(std::floor((q.y - g.origin.y) / h)),
                  k = int(std::floor((q.z - g.origin.z) / h));
        if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) continue;
        const std::size_t v = g.index(i, j, k);
        if (g.tags[v] == VoxelTag::Empty || !(density[v] > 0.0) || !touches_cut(i, j, k)) continue;
        cells.push_back({su, sv, density[v] * cell * cell, 1.0});
      }
  }
  double A = 0.0, Au = 0.0, Av = 0.0;
  for (const Cell& c : cells) {
    A += c.area;
    Au += c.area * c.u;
    Av += c.area * c.v;
  }
  if (!(A > 0.0)) return out;
  const double uc = Au / A, vc = Av / A;
  double J11 = 0.0, J22 = 0.0, J12 = 0.0;
  for (const Cell& c : cells) {
    const double du = c.u - uc, dv = c.v - vc;
    J11 += c.area * (du * du + cell * cell / 12.0);
    J22 += c.area * (dv * dv + cell * cell / 12.0);
    J12 += c.area * du * dv;
  }
  out.area = A;
  out.centroid = v_add(p, v_add(v_mul(e1, uc), v_mul(e2, vc)));
  const Vec3 Mc = out.moment_about(out.centroid);
  const Vec3 m = v_sub(Mc, v_mul(n, v_dot(Mc, n)));
  out.bending_moment = v_norm(m);
  const Vec3 bvec = v_cross(n, m);
  const double b1 = v_dot(bvec, e1), b2 = v_dot(bvec, e2);
  const double det = J11 * J22 - J12 * J12;
  double g1 = 0.0, g2 = 0.0;
  if (det > 0.0) {
    g1 = (J22 * b1 - J12 * b2) / det;
    g2 = (J11 * b2 - J12 * b1) / det;
  }
  const double gn = std::hypot(g1, g2);
  double cmax = 0.0;
  if (gn > 0.0 && out.on_node_plane) {
    const double h1 = g1 / gn, h2 = g2 / gn, l1 = std::fabs(h1) + std::fabs(h2);
    cmax = -std::numeric_limits<double>::infinity();
    for (const Cell& c : cells) {
      const double s = (c.u - uc) * h1 + (c.v - vc) * h2;
      // the fill taken against the material: (fill - 1/2) of a cell beyond its centre
      const double reach = (c.fill - 0.5) * cell * l1;
      cmax = std::max(cmax, std::max(s, -s) + reach);
    }
  } else if (gn > 0.0) {
    // Sampled cut: strips across g, `cell` wide. The fibre on each side = the outer
    // edge of the outermost strip, moved in by each strip's EMPTY share (1 - its
    // fill-weighted area / its sampled area): the node-plane rule (fill taken against
    // the material), averaged over a strip.
    const double h1 = g1 / gn, h2 = g2 / gn;
    long bmin = 0, bmax = -1;
    std::vector<long> bins(cells.size());
    for (std::size_t q = 0; q < cells.size(); ++q) {
      const double s = (cells[q].u - uc) * h1 + (cells[q].v - vc) * h2;
      bins[q] = long(std::floor(s / cell));
      if (q == 0 || bins[q] < bmin) bmin = bins[q];
      if (q == 0 || bins[q] > bmax) bmax = bins[q];
    }
    std::vector<double> full(std::size_t(bmax - bmin + 1), 0.0), mat(full.size(), 0.0);
    for (std::size_t q = 0; q < cells.size(); ++q) {
      full[std::size_t(bins[q] - bmin)] += cell * cell;
      mat[std::size_t(bins[q] - bmin)] += cells[q].area;
    }
    double cp = (bmax + 1) * cell, cn = -bmin * cell;
    for (long b = bmin; b <= bmax; ++b) {
      const std::size_t i = std::size_t(b - bmin);
      if (!(full[i] > 0.0)) continue;
      const double empty = (1.0 - mat[i] / full[i]) * cell;
      if (b >= 0) cp -= empty;
      else cn -= empty;
    }
    cmax = std::max(cp, cn);
  }
  out.extreme_fibre = cmax;
  out.stress = std::fabs(out.axial) / A + gn * cmax;
  out.ok = true;
  return out;
}

// ── A MEMBER'S CURVATURE AT ITS CUT ──────────────────────────────────────────────
// The skeleton points smoothed (moving average over +/- smooth_half points), then a
// circle fitted (Kasa's algebraic least squares) to the smoothed points within
// +/- fit_half of the cut (0: max(6, 3 x the thickness in voxels) points), in the
// plane through the window's first, middle and last points. ok = false when the
// window is too short; radius = +inf when the points are in a line.
struct MemberCurvature {
  bool ok = false;
  double radius = std::numeric_limits<double>::infinity();  // model units
  Vec3 centre;
  Vec3 axis;  // unit
};

inline MemberCurvature member_curvature(const FoundMember& m, int smooth_half = 2, int fit_half = 0) {
  using namespace member_detail;
  MemberCurvature out;
  const int np = int(m.points.size());
  if (np < 5) return out;
  std::vector<Vec3> S(np);
  for (int q = 0; q < np; ++q) {
    Vec3 acc{0, 0, 0};
    int c = 0;
    for (int r = std::max(0, q - smooth_half); r <= std::min(np - 1, q + smooth_half); ++r, ++c) acc = v_add(acc, m.points[r]);
    S[q] = v_mul(acc, 1.0 / c);
  }
  const int w = fit_half > 0 ? fit_half : std::max(6, int(std::ceil(3.0 * m.thickness_voxels_at_cut)));
  const int lo = std::max(0, m.cut_index - w), hi = std::min(np - 1, m.cut_index + w);
  if (hi - lo < 4) return out;
  out.ok = true;
  const Vec3 a = S[lo], mid = S[(lo + hi) / 2], b = S[hi];
  const Vec3 k = v_cross(v_sub(mid, a), v_sub(b, mid));
  const double kn = v_norm(k), chord = v_norm(v_sub(b, a));
  if (!(kn > 1e-9 * chord * chord)) return out;
  out.axis = v_mul(k, 1.0 / kn);
  const Vec3 ea = v_unit(v_sub(b, a)), eb = v_cross(out.axis, ea);
  Vec3 o{0, 0, 0};
  for (int q = lo; q <= hi; ++q) o = v_add(o, S[q]);
  o = v_mul(o, 1.0 / (hi - lo + 1));
  // Kasa: x^2 + y^2 + D x + E y + F = 0, least squares.
  double sxx = 0, sxy = 0, syy = 0, sx = 0, sy = 0, sxz = 0, syz = 0, sz = 0, cnt = 0;
  for (int q = lo; q <= hi; ++q) {
    const Vec3 d = v_sub(S[q], o);
    const double x = v_dot(d, ea), y = v_dot(d, eb), z = x * x + y * y;
    sxx += x * x, sxy += x * y, syy += y * y, sx += x, sy += y, sxz += x * z, syz += y * z, sz += z, cnt += 1;
  }
  const double M[3][3] = {{sxx, sxy, sx}, {sxy, syy, sy}, {sx, sy, cnt}};
  const double r[3] = {-sxz, -syz, -sz};
  auto det3 = [](const double A[3][3]) {
    return A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
           A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
  };
  const double D0 = det3(M);
  if (!(std::fabs(D0) > 0.0)) return out;
  double sol[3];
  for (int c = 0; c < 3; ++c) {
    double Mc[3][3];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) Mc[i][j] = j == c ? r[i] : M[i][j];
    sol[c] = det3(Mc) / D0;
  }
  const double cx = -0.5 * sol[0], cy = -0.5 * sol[1], R2 = cx * cx + cy * cy - sol[2];
  if (!(R2 > 0.0)) return out;
  out.radius = std::sqrt(R2);
  out.centre = v_add(o, v_add(v_mul(ea, cx), v_mul(eb, cy)));
  return out;
}

// The cut to read a found member at, at its own cut point. CURVED when the fitted
// radius is under `curved_below` x the member's thickness AND the fitted arc bows by
// at least `min_bow_voxels` over the fit window (a staircase skeleton of a straight
// member can fake a tight circle over a short, flat stretch): then the curve's axis
// (read as a curved beam, Winkler-Bach) and the normal from the circle (the plane
// through the axis). Otherwise straight, the normal = the principal direction of the
// smoothed skeleton points over the same window (the skeleton's own +/- 3-point
// tangent is 10 to 20 degrees off on a slanted staircase).
inline SectionCut member_cut(const FoundMember& m, double curved_below = 10.0, double min_bow_voxels = 1.0) {
  using namespace member_detail;
  SectionCut c{m.cut_point, m.cut_normal};
  const int np = int(m.points.size());
  if (np < 5) return c;
  const MemberCurvature mc = member_curvature(m);
  const double h = m.thickness_voxels_at_cut > 0.0 ? m.thickness_mm / m.thickness_voxels_at_cut : 0.0;
  const int w = std::max(6, int(std::ceil(3.0 * m.thickness_voxels_at_cut)));
  const int lo = std::max(0, m.cut_index - w), hi = std::min(np - 1, m.cut_index + w);
  double bow = 0.0;
  if (mc.ok && std::isfinite(mc.radius)) {
    const double half = 0.5 * v_norm(v_sub(m.points[hi], m.points[lo]));
    bow = half < mc.radius ? mc.radius - std::sqrt(mc.radius * mc.radius - half * half) : mc.radius;
  }
  if (!mc.ok || !(mc.radius < curved_below * m.thickness_mm) || !(bow >= min_bow_voxels * h)) {
    // Straight: principal direction of the points in the window (power iteration).
    Vec3 o{0, 0, 0};
    for (int q = lo; q <= hi; ++q) o = v_add(o, m.points[q]);
    o = v_mul(o, 1.0 / (hi - lo + 1));
    double C[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    for (int q = lo; q <= hi; ++q) {
      const Vec3 d = v_sub(m.points[q], o);
      const double dv[3] = {d.x, d.y, d.z};
      for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) C[i][j] += dv[i] * dv[j];
    }
    Vec3 e = v_unit(v_sub(m.points[hi], m.points[lo]));
    for (int it = 0; it < 100 && v_norm(e) > 0.0; ++it)
      e = v_unit(Vec3{C[0][0] * e.x + C[0][1] * e.y + C[0][2] * e.z, C[1][0] * e.x + C[1][1] * e.y + C[1][2] * e.z,
                      C[2][0] * e.x + C[2][1] * e.y + C[2][2] * e.z});
    if (v_norm(e) > 0.0) c.normal = v_canonical(e);
    return c;
  }
  Vec3 t = v_unit(v_cross(mc.axis, v_sub(m.cut_point, mc.centre)));
  if (!(v_norm(t) > 0.0)) return c;
  if (v_dot(t, m.cut_normal) < 0.0) t = v_mul(t, -1.0);
  c.normal = t;
  c.curved = true;
  c.centre = mc.centre;
  c.axis = mc.axis;
  return c;
}

}  // namespace topopt
