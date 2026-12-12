// THE FINISH'S THIN MESH: bounded quadric edge collapse in fixed tiles (see topopt/mesh_thin.hpp).

#include "topopt/mesh_thin.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "topopt/mesh_distance.hpp"

namespace topopt {
namespace {

inline Vec3 sub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 mul(const Vec3& a, double f) { return {a.x * f, a.y * f, a.z * f}; }
inline double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double len2(const Vec3& a) { return dot(a, a); }
inline bool same(const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// The squared distance from p to the segment ab (a point when a == b).
double dist2_segment(const Vec3& p, const Vec3& a, const Vec3& b) {
  const Vec3 ab = sub(b, a), ap = sub(p, a);
  const double l = len2(ab);
  if (!(l > 0.0)) return len2(ap);
  const double t = std::min(1.0, std::max(0.0, dot(ap, ab) / l));
  return len2(sub(ap, mul(ab, t)));
}

// The squared distance from p to the triangle abc (Ericson, Real-Time Collision Detection 5.1.5); a triangle with no
// area is measured as its three sides.
double dist2_triangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
  const Vec3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
  const double n2 = len2(cross(ab, ac)), s2 = std::max({len2(ab), len2(ac), len2(sub(c, b))});
  if (!(n2 > 1e-24 * s2 * s2))
    return std::min({dist2_segment(p, a, b), dist2_segment(p, b, c), dist2_segment(p, c, a)});
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0.0 && d2 <= 0.0) return len2(ap);
  const Vec3 bp = sub(p, b);
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0.0 && d4 <= d3) return len2(bp);
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return len2(sub(ap, mul(ab, d1 / (d1 - d3))));
  const Vec3 cp = sub(p, c);
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0.0 && d5 <= d6) return len2(cp);
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return len2(sub(ap, mul(ac, d2 / (d2 - d6))));
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
    return len2(sub(bp, mul(sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6)))));
  const double den = 1.0 / (va + vb + vc);
  return len2(sub(sub(ap, mul(ab, vb * den)), mul(ac, vc * den)));
}

// An area-weighted sum of plane quadrics: Q(p) = p'Ap + 2b'p + c, w the area they stand for.
struct Quadric {
  double a00 = 0, a01 = 0, a02 = 0, a11 = 0, a12 = 0, a22 = 0, b0 = 0, b1 = 0, b2 = 0, c = 0, w = 0;
  void add_plane(const Vec3& n, double d, double area) {
    a00 += area * n.x * n.x, a01 += area * n.x * n.y, a02 += area * n.x * n.z;
    a11 += area * n.y * n.y, a12 += area * n.y * n.z, a22 += area * n.z * n.z;
    b0 += area * d * n.x, b1 += area * d * n.y, b2 += area * d * n.z;
    c += area * d * d, w += area;
  }
  Quadric& operator+=(const Quadric& q) {
    a00 += q.a00, a01 += q.a01, a02 += q.a02, a11 += q.a11, a12 += q.a12, a22 += q.a22;
    b0 += q.b0, b1 += q.b1, b2 += q.b2, c += q.c, w += q.w;
    return *this;
  }
  // The mean squared distance of p to the planes (0 when they stand for no area).
  double mean(const Vec3& p) const {
    if (!(w > 0.0)) return 0.0;
    const double q = p.x * (a00 * p.x + a01 * p.y + a02 * p.z) + p.y * (a01 * p.x + a11 * p.y + a12 * p.z) +
                     p.z * (a02 * p.x + a12 * p.y + a22 * p.z) + 2.0 * (b0 * p.x + b1 * p.y + b2 * p.z) + c;
    return std::max(0.0, q / w);
  }
  // The point o + x of least Q that keeps the volume (g.x + h = 0: Lindstrom & Turk, "Fast and memory efficient
  // polygonal simplification", IEEE Vis '98), when the planes pin one down: A's inverse by its adjugate.
  bool optimum_keeping_volume(const Vec3& o, const Vec3& g, double h, Vec3* p) const {
    const double c00 = a11 * a22 - a12 * a12, c01 = a02 * a12 - a01 * a22, c02 = a01 * a12 - a11 * a02;
    const double c11 = a00 * a22 - a02 * a02, c12 = a01 * a02 - a00 * a12, c22 = a00 * a11 - a01 * a01;
    const double det = a00 * c00 + a01 * c01 + a02 * c02, tr = a00 + a11 + a22;
    if (!(std::fabs(det) > 1e-10 * tr * tr * tr)) return false;
    auto inv = [&](const Vec3& v) {
      return Vec3{(c00 * v.x + c01 * v.y + c02 * v.z) / det, (c01 * v.x + c11 * v.y + c12 * v.z) / det,
                  (c02 * v.x + c12 * v.y + c22 * v.z) / det};
    };
    // Q about o: x'Ax + 2(Ao + b)'x + Q(o)
    const Vec3 bo{a00 * o.x + a01 * o.y + a02 * o.z + b0, a01 * o.x + a11 * o.y + a12 * o.z + b1,
                  a02 * o.x + a12 * o.y + a22 * o.z + b2};
    const Vec3 u = inv(bo), w = inv(g);
    const double s = dot(g, w);
    Vec3 x;
    if (!(s > 1e-12 * dot(g, g) / tr)) x = mul(u, -1.0);  // no volume to keep (the fan has no area)
    else {
      const double lam = (h - dot(g, u)) / s;
      x = mul(add(u, mul(w, lam)), -1.0);
    }
    *p = add(o, x);
    return std::isfinite(p->x) && std::isfinite(p->y) && std::isfinite(p->z);
  }
};

struct Entry {
  double cost;
  int a, b;
  std::uint32_t va, vb;
};
// The heap's order (std::push_heap keeps the LARGEST on top): the least cost first, then the lower ids.
inline bool later(const Entry& x, const Entry& y) {
  if (x.cost != y.cost) return x.cost > y.cost;
  if (x.a != y.a) return x.a > y.a;
  return x.b > y.b;
}

// One tile's thinning. Its own triangles are thinned; the "frozen" ones (other tiles' triangles around its locked
// vertices, as they stand now) are read only, so a locked vertex's neighbourhood is whole.
class TileThinner {
 public:
  TileThinner(TriangleMesh& m, std::vector<int>& g2l, const std::vector<char>& vlocked, const ThinOptions& opt,
              ThinStats& st)
      : m_(m), g2l_(g2l), vlocked_(vlocked), opt_(opt), st_(st) {}

  // The tile's own triangles (global ids, in order), then the frozen ones (found with is_local, below).
  void add_own(const std::vector<int>& own) {
    for (int tg : own) add_triangle(tg, false);
    n_own_ = static_cast<int>(T_.size());
    n_own_verts_ = static_cast<int>(gl_.size());
  }
  bool is_local(int gv) const { return g2l_[static_cast<std::size_t>(gv)] >= 0; }
  void add_frozen(const std::vector<int>& frozen) {
    for (int tg : frozen) add_triangle(tg, true);
  }
  void run();
  void write_back();

 private:
  int local(int g) {
    int& l = g2l_[static_cast<std::size_t>(g)];
    if (l < 0) {
      l = static_cast<int>(gl_.size());
      gl_.push_back(g);
      P_.push_back(m_.vertices[static_cast<std::size_t>(g)]);
      lock_.push_back(vlocked_[static_cast<std::size_t>(g)] ? 1 : 0);
    }
    return l;
  }
  void add_triangle(int tg, bool frozen) {
    const auto& t = m_.triangles[static_cast<std::size_t>(tg)];
    T_.push_back({local(t[0]), local(t[1]), local(t[2])});
    tg_.push_back(tg);
    frozen_.push_back(frozen ? 1 : 0);
  }
  void prepare();
  bool fan_is_disk(int v) const;
  void neighbours(int v, std::vector<int>& out) const;
  bool candidate(int a, int b, Vec3* p, int* keep, double* cost) const;
  void push_edge(int u, int v);
  bool attempt(int a, int b, const Vec3& p, int keep);
  Vec3 corner(int t, int k, int a, int b, const Vec3& p) const {
    const int v = T_[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)];
    return v == a || v == b ? p : P_[static_cast<std::size_t>(v)];
  }

  TriangleMesh& m_;
  std::vector<int>& g2l_;
  const std::vector<char>& vlocked_;
  const ThinOptions& opt_;
  ThinStats& st_;

  int n_own_ = 0, n_own_verts_ = 0;
  std::vector<int> gl_;                  // local vertex -> global
  std::vector<Vec3> P_;                  // positions
  std::vector<char> lock_, dead_v_;      // locked; removed
  std::vector<std::uint32_t> ver_;       // bumped when a vertex changes (the heap's stale test)
  std::vector<Quadric> Q_;
  std::vector<std::vector<int>> VT_;     // vertex -> its live triangles (ascending)
  std::vector<std::array<int, 3>> T_;
  std::vector<int> tg_;                  // local triangle -> global
  std::vector<char> frozen_, dead_t_;
  // The original vertices (the free ones; a locked vertex never moves), each attached to a live own triangle.
  std::vector<Vec3> pp_;
  std::vector<int> pnext_, thead_;
  // The tile's original surface and its exact distance.
  TriangleMesh orig_;
  std::unique_ptr<MeshDistance> md_;
  MeshDistance::Stamps stamps_;
  std::vector<Entry> heap_;
  std::size_t heap_cap_ = 0;
  // scratch
  std::vector<int> na_, nb_, nx_, fan_old_, fan_new_;
  std::vector<std::array<Vec3, 3>> fan_geo_;
  std::vector<std::pair<int, int>> moves_;
};

bool TileThinner::fan_is_disk(int v) const {
  // A closed disk: every neighbour on exactly two of v's triangles, the link one cycle, consistently wound.
  const auto& vt = VT_[static_cast<std::size_t>(v)];
  if (vt.size() < 3) return false;
  std::vector<std::pair<int, int>> link;  // (from, to) around v
  link.reserve(vt.size());
  for (int t : vt) {
    const auto& tr = T_[static_cast<std::size_t>(t)];
    int k = 0;
    while (k < 3 && tr[static_cast<std::size_t>(k)] != v) ++k;
    if (k == 3) return false;
    link.push_back({tr[static_cast<std::size_t>((k + 1) % 3)], tr[static_cast<std::size_t>((k + 2) % 3)]});
  }
  std::sort(link.begin(), link.end());
  for (std::size_t i = 1; i < link.size(); ++i)
    if (link[i].first == link[i - 1].first) return false;  // two triangles leave one neighbour the same way
  std::size_t steps = 0;
  int at = link[0].first;
  do {
    const auto it = std::lower_bound(link.begin(), link.end(), std::make_pair(at, std::numeric_limits<int>::min()));
    if (it == link.end() || it->first != at) return false;  // the link is open
    at = it->second;
    ++steps;
  } while (at != link[0].first && steps <= link.size());
  return steps == link.size();
}

void TileThinner::neighbours(int v, std::vector<int>& out) const {
  out.clear();
  for (int t : VT_[static_cast<std::size_t>(v)])
    for (int k = 0; k < 3; ++k) {
      const int w = T_[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)];
      if (w != v) out.push_back(w);
    }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
}

void TileThinner::prepare() {
  const std::size_t nv = gl_.size(), nt = T_.size();
  for (std::size_t v = static_cast<std::size_t>(n_own_verts_); v < nv; ++v) lock_[v] = 1;  // another tile's own
  dead_v_.assign(nv, 0);
  ver_.assign(nv, 0);
  dead_t_.assign(nt, 0);
  VT_.assign(nv, {});
  for (std::size_t t = 0; t < nt; ++t)
    for (int k = 0; k < 3; ++k) VT_[static_cast<std::size_t>(T_[t][static_cast<std::size_t>(k)])].push_back(static_cast<int>(t));
  // a free vertex whose fan is not a closed disk (an open edge, an edge on three triangles, two cones at a point) is
  // locked: no collapse is defined there
  for (std::size_t v = 0; v < static_cast<std::size_t>(n_own_verts_); ++v)
    if (!lock_[v] && opt_.fixed && opt_.fixed(P_[v])) lock_[v] = 1, ++st_.fixed;
    else if (!lock_[v] && !fan_is_disk(static_cast<int>(v))) lock_[v] = 1, ++st_.locked;
  // the quadrics: each own triangle's plane, weighted by its area, on its three corners
  Q_.assign(nv, Quadric{});
  for (int t = 0; t < n_own_; ++t) {
    const auto& tr = T_[static_cast<std::size_t>(t)];
    const Vec3 &a = P_[static_cast<std::size_t>(tr[0])], &b = P_[static_cast<std::size_t>(tr[1])],
               &c = P_[static_cast<std::size_t>(tr[2])];
    const Vec3 n = cross(sub(b, a), sub(c, a));
    const double l = std::sqrt(len2(n));
    if (!(l > 0.0)) continue;
    const Vec3 u = mul(n, 1.0 / l);
    for (int k = 0; k < 3; ++k) Q_[static_cast<std::size_t>(tr[static_cast<std::size_t>(k)])].add_plane(u, -dot(u, a), 0.5 * l);
  }
  // the tile's original surface, for the new vertices' distance to it
  orig_.vertices = P_;
  orig_.triangles.assign(T_.begin(), T_.begin() + n_own_);
  md_ = std::make_unique<MeshDistance>(orig_, 0.0, true);
  stamps_ = md_->stamps();
  // the original vertices that can move, each on one of its own triangles (distance 0)
  thead_.assign(nt, -1);
  for (std::size_t v = 0; v < nv; ++v) {
    if (lock_[v]) continue;
    const int id = static_cast<int>(pp_.size()), t = VT_[v].front();
    pp_.push_back(P_[v]);
    pnext_.push_back(thead_[static_cast<std::size_t>(t)]);
    thead_[static_cast<std::size_t>(t)] = id;
  }
  // and points along every BENT original edge (its two triangles' normals more than 8 degrees apart) with a free end,
  // every 0.15 mm or less: a ridge drawn by small triangles carries little area, which the area-weighted quadric hardly
  // sees, so a collapse could otherwise chord across it with every vertex in bound (0.053 mm on the motor mount at 64)
  {
    std::vector<std::pair<std::uint64_t, int>> edges;  // (the edge, low id first; a triangle on it)
    edges.reserve(static_cast<std::size_t>(n_own_) * 3);
    for (int t = 0; t < n_own_; ++t)
      for (int k = 0; k < 3; ++k) {
        const int a = T_[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)],
                  b = T_[static_cast<std::size_t>(t)][static_cast<std::size_t>((k + 1) % 3)];
        if (lock_[static_cast<std::size_t>(a)] && lock_[static_cast<std::size_t>(b)]) continue;
        edges.push_back({(static_cast<std::uint64_t>(static_cast<std::uint32_t>(std::min(a, b))) << 32) |
                             static_cast<std::uint32_t>(std::max(a, b)),
                         t});
      }
    std::sort(edges.begin(), edges.end());
    auto normal = [&](int t) {
      const auto& tr = T_[static_cast<std::size_t>(t)];
      const Vec3 &a = P_[static_cast<std::size_t>(tr[0])], &b = P_[static_cast<std::size_t>(tr[1])],
                 &c = P_[static_cast<std::size_t>(tr[2])];
      return cross(sub(b, a), sub(c, a));
    };
    for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
      if (edges[i].first != edges[i + 1].first || (i + 2 < edges.size() && edges[i + 2].first == edges[i].first)) continue;
      const Vec3 n0 = normal(edges[i].second), n1 = normal(edges[i + 1].second);
      const double l0 = std::sqrt(len2(n0)), l1 = std::sqrt(len2(n1));
      if (!(l0 > 0.0 && l1 > 0.0) || dot(n0, n1) >= 0.99 * l0 * l1) continue;
      const Vec3 &a = P_[static_cast<std::size_t>(edges[i].first >> 32)],
                 &b = P_[static_cast<std::size_t>(edges[i].first & 0xffffffffu)];
      const int pieces = std::min(8, std::max(2, static_cast<int>(std::ceil(std::sqrt(len2(sub(b, a))) / 0.15))));
      for (int q = 1; q < pieces; ++q) {  // every 0.15 mm or less along it, the middle at least
        const int id = static_cast<int>(pp_.size()), t = edges[i].second;
        pp_.push_back(add(a, mul(sub(b, a), static_cast<double>(q) / pieces)));
        pnext_.push_back(thead_[static_cast<std::size_t>(t)]);
        thead_[static_cast<std::size_t>(t)] = id;
        ++st_.crease_points;
      }
      ++i;
    }
  }
  // every edge with a free end, once (a closed, consistently wound surface walks each edge once each way)
  for (int t = 0; t < n_own_; ++t)
    for (int k = 0; k < 3; ++k) {
      const int u = T_[static_cast<std::size_t>(t)][static_cast<std::size_t>(k)],
                v = T_[static_cast<std::size_t>(t)][static_cast<std::size_t>((k + 1) % 3)];
      if (u < v) push_edge(u, v);
    }
  heap_cap_ = std::max<std::size_t>(heap_.size(), 1024);
}

// The collapse of edge (a, b): the point, the vertex that stays, the cost (the larger of the two ends' mean squared
// distance to their own planes at the point). False when both ends are locked.
bool TileThinner::candidate(int a, int b, Vec3* p, int* keep, double* cost) const {
  const std::size_t ia = static_cast<std::size_t>(a), ib = static_cast<std::size_t>(b);
  if (lock_[ia] && lock_[ib]) return false;
  const Quadric &qa = Q_[ia], &qb = Q_[ib];
  auto cost_at = [&](const Vec3& x) { return std::max(qa.mean(x), qb.mean(x)); };
  if (lock_[ia] || lock_[ib]) {
    *keep = lock_[ia] ? a : b;
    *p = P_[static_cast<std::size_t>(*keep)];
    *cost = cost_at(*p);
    return true;
  }
  *keep = a;  // a < b: the lower id stays
  const Vec3 &pa = P_[ia], &pb = P_[ib];
  const Vec3 mid = mul(add(pa, pb), 0.5);
  Quadric q = qa;
  q += qb;
  // the fan's volume as a function of the point, about pa: 6 dV = g.x + h (every live triangle on a or b before; the
  // edge's two gone after, each other one with the point for its a or b)
  Vec3 g{0.0, 0.0, 0.0};
  double h = 0.0;
  auto det3 = [&](const Vec3& x, const Vec3& y, const Vec3& z) { return dot(x, cross(y, z)); };
  for (int side = 0; side < 2; ++side)
    for (int t : VT_[side == 0 ? ia : ib]) {
      const auto& tr = T_[static_cast<std::size_t>(t)];
      const bool edge = (tr[0] == a || tr[1] == a || tr[2] == a) && (tr[0] == b || tr[1] == b || tr[2] == b);
      if (edge && side == 1) continue;  // counted once, from a's side
      const Vec3 v0 = sub(P_[static_cast<std::size_t>(tr[0])], pa), v1 = sub(P_[static_cast<std::size_t>(tr[1])], pa),
                 v2 = sub(P_[static_cast<std::size_t>(tr[2])], pa);
      h -= det3(v0, v1, v2);
      if (edge) continue;
      const int k = tr[0] == a || tr[0] == b ? 0 : tr[1] == a || tr[1] == b ? 1 : 2;
      const Vec3 vs[3] = {v0, v1, v2};
      g = add(g, cross(vs[(k + 1) % 3], vs[(k + 2) % 3]));
    }
  Vec3 o;
  if (q.optimum_keeping_volume(pa, g, h, &o) && len2(sub(o, mid)) <= len2(sub(pa, pb))) {
    *p = o;
  } else {
    // the planes pin no point (flat, a crease): the best of the ends and the middle by the merged planes
    *p = pa;
    double best = q.mean(pa);
    if (q.mean(pb) < best) *p = pb, best = q.mean(pb);
    if (q.mean(mid) < best) *p = mid;
  }
  *cost = cost_at(*p);
  return true;
}

void TileThinner::push_edge(int u, int v) {
  const int a = std::min(u, v), b = std::max(u, v);
  Vec3 p;
  int keep;
  double cost;
  if (!candidate(a, b, &p, &keep, &cost)) return;
  if (cost > opt_.quadric_mm * opt_.quadric_mm) return;
  heap_.push_back({cost, a, b, ver_[static_cast<std::size_t>(a)], ver_[static_cast<std::size_t>(b)]});
  std::push_heap(heap_.begin(), heap_.end(), later);
}

bool TileThinner::attempt(int a, int b, const Vec3& p, int keep) {
  const int gone = keep == a ? b : a;
  const auto& va = VT_[static_cast<std::size_t>(a)];
  const auto& vb = VT_[static_cast<std::size_t>(b)];
  // the edge's two triangles, and the two vertices across it
  int e[2] = {-1, -1}, ne = 0;
  for (int t : va) {
    const auto& tr = T_[static_cast<std::size_t>(t)];
    if (tr[0] == b || tr[1] == b || tr[2] == b) {
      if (ne < 2) e[ne] = t;
      ++ne;
    }
  }
  if (ne != 2) return ++st_.refused_topology, false;
  auto third = [&](int t) {
    const auto& tr = T_[static_cast<std::size_t>(t)];
    for (int k = 0; k < 3; ++k)
      if (tr[static_cast<std::size_t>(k)] != a && tr[static_cast<std::size_t>(k)] != b) return tr[static_cast<std::size_t>(k)];
    return -1;
  };
  const int x = third(e[0]), y = third(e[1]);
  if (x < 0 || y < 0 || x == y) return ++st_.refused_topology, false;
  // the link condition: a and b share exactly x and y
  neighbours(a, na_);
  neighbours(b, nb_);
  int common = 0;
  for (std::size_t i = 0, j = 0; i < na_.size() && j < nb_.size();) {
    if (na_[i] < nb_[j]) ++i;
    else if (nb_[j] < na_[i]) ++j;
    else {
      if (na_[i] != x && na_[i] != y) return ++st_.refused_topology, false;
      ++common, ++i, ++j;
    }
  }
  if (common != 2 || na_.size() + nb_.size() < 7) return ++st_.refused_topology, false;
  neighbours(x, nx_);
  if (nx_.size() < 4) return ++st_.refused_topology, false;
  neighbours(y, nx_);
  if (nx_.size() < 4) return ++st_.refused_topology, false;
  // the fan before (every live triangle on a or b) and after (less the edge's two)
  fan_old_.clear();
  std::merge(va.begin(), va.end(), vb.begin(), vb.end(), std::back_inserter(fan_old_));
  fan_old_.erase(std::unique(fan_old_.begin(), fan_old_.end()), fan_old_.end());
  fan_new_.clear();
  fan_geo_.clear();
  const bool keep_moves = !same(p, P_[static_cast<std::size_t>(keep)]);
  for (int t : fan_old_) {
    if (t == e[0] || t == e[1]) continue;
    const auto& tr = T_[static_cast<std::size_t>(t)];
    const bool has_gone = tr[0] == gone || tr[1] == gone || tr[2] == gone;
    const std::array<Vec3, 3> g = {corner(t, 0, a, b, p), corner(t, 1, a, b, p), corner(t, 2, a, b, p)};
    if (!frozen_[static_cast<std::size_t>(t)]) fan_new_.push_back(t), fan_geo_.push_back(g);
    if (!has_gone && !keep_moves) continue;  // unchanged
    const Vec3 &o0 = P_[static_cast<std::size_t>(tr[0])], &o1 = P_[static_cast<std::size_t>(tr[1])],
               &o2 = P_[static_cast<std::size_t>(tr[2])];
    const Vec3 n0 = cross(sub(o1, o0), sub(o2, o0)), n1 = cross(sub(g[1], g[0]), sub(g[2], g[0]));
    const double l0 = std::sqrt(len2(n0)), l1 = std::sqrt(len2(n1));
    if (l0 > 0.0 && l1 > 0.0 && dot(n0, n1) < opt_.min_normal_dot * l0 * l1) return ++st_.refused_shape, false;
    // the shape: 4 sqrt(3) area over the squared sides (1 equilateral, 0 flat); never made both poor and worse
    const double s0 = len2(sub(o1, o0)) + len2(sub(o2, o1)) + len2(sub(o0, o2)),
                 s1 = len2(sub(g[1], g[0])) + len2(sub(g[2], g[1])) + len2(sub(g[0], g[2]));
    const double q0 = s0 > 0.0 ? 2.0 * std::sqrt(3.0) * l0 / s0 : 0.0, q1 = s1 > 0.0 ? 2.0 * std::sqrt(3.0) * l1 / s1 : 0.0;
    if (q1 < std::min(q0, 0.01)) return ++st_.refused_shape, false;
  }
  if (fan_new_.empty()) return ++st_.refused_topology, false;
  // the hard bound, the new surface to the old: the new vertex to the tile's original surface
  double dv = 0.0;
  if (!same(p, P_[static_cast<std::size_t>(a)]) && !same(p, P_[static_cast<std::size_t>(b)])) {
    dv = md_->unsigned_distance(p, stamps_);
    if (!(dv <= opt_.max_move_mm)) return ++st_.refused_move, false;
  }
  // the hard bound, the old surface to the new: every original vertex attached to the fan, to its nearest new triangle
  const double lim2 = opt_.max_move_mm * opt_.max_move_mm;
  moves_.clear();
  for (int t : fan_old_) {
    if (frozen_[static_cast<std::size_t>(t)]) continue;
    for (int q = thead_[static_cast<std::size_t>(t)]; q >= 0; q = pnext_[static_cast<std::size_t>(q)]) {
      double best = std::numeric_limits<double>::infinity();
      int arg = -1;
      for (std::size_t j = 0; j < fan_new_.size(); ++j) {
        const double d2 = dist2_triangle(pp_[static_cast<std::size_t>(q)], fan_geo_[j][0], fan_geo_[j][1], fan_geo_[j][2]);
        if (d2 < best) best = d2, arg = fan_new_[j];
      }
      if (!(best <= lim2)) return ++st_.refused_move, false;
      moves_.push_back({q, arg});
    }
  }
  // commit: the points re-attached
  for (int t : fan_old_)
    if (!frozen_[static_cast<std::size_t>(t)]) thead_[static_cast<std::size_t>(t)] = -1;
  for (const auto& mv : moves_) {
    pnext_[static_cast<std::size_t>(mv.first)] = thead_[static_cast<std::size_t>(mv.second)];
    thead_[static_cast<std::size_t>(mv.second)] = mv.first;
  }
  // the edge's triangles gone
  for (int k = 0; k < 2; ++k) {
    const int t = e[k];
    dead_t_[static_cast<std::size_t>(t)] = 1;
    for (int c = 0; c < 3; ++c) {
      auto& vt = VT_[static_cast<std::size_t>(T_[static_cast<std::size_t>(t)][static_cast<std::size_t>(c)])];
      vt.erase(std::remove(vt.begin(), vt.end(), t), vt.end());
    }
  }
  // gone's triangles to keep
  auto& vg = VT_[static_cast<std::size_t>(gone)];
  for (int t : vg)
    for (auto& c : T_[static_cast<std::size_t>(t)])
      if (c == gone) c = keep;
  auto& vk = VT_[static_cast<std::size_t>(keep)];
  std::vector<int> merged;
  merged.reserve(vk.size() + vg.size());
  std::merge(vk.begin(), vk.end(), vg.begin(), vg.end(), std::back_inserter(merged));
  vk.swap(merged);
  std::vector<int>().swap(vg);
  P_[static_cast<std::size_t>(keep)] = p;
  Q_[static_cast<std::size_t>(keep)] += Q_[static_cast<std::size_t>(gone)];
  dead_v_[static_cast<std::size_t>(gone)] = 1;
  ++ver_[static_cast<std::size_t>(keep)], ++ver_[static_cast<std::size_t>(gone)];
  ++st_.collapses;
  st_.max_vertex_off_mm = std::max(st_.max_vertex_off_mm, dv);
  // the edges around the vertex that stays, costed again
  neighbours(keep, na_);
  for (int n : na_) push_edge(keep, n);
  return true;
}

void TileThinner::run() {
  prepare();
  while (!heap_.empty()) {
    std::pop_heap(heap_.begin(), heap_.end(), later);
    const Entry e = heap_.back();
    heap_.pop_back();
    const std::size_t ia = static_cast<std::size_t>(e.a), ib = static_cast<std::size_t>(e.b);
    if (dead_v_[ia] || dead_v_[ib] || ver_[ia] != e.va || ver_[ib] != e.vb) continue;
    Vec3 p;
    int keep;
    double cost;
    if (!candidate(e.a, e.b, &p, &keep, &cost)) continue;
    if (cost > opt_.quadric_mm * opt_.quadric_mm) continue;  // its fan changed since it was costed
    attempt(e.a, e.b, p, keep);
    // the heap holds stale entries (lazy deletion): dropped when it has doubled
    if (heap_.size() > 2 * heap_cap_) {
      heap_.erase(std::remove_if(heap_.begin(), heap_.end(),
                                 [&](const Entry& x) {
                                   const std::size_t xa = static_cast<std::size_t>(x.a), xb = static_cast<std::size_t>(x.b);
                                   return dead_v_[xa] || dead_v_[xb] || ver_[xa] != x.va || ver_[xb] != x.vb;
                                 }),
                  heap_.end());
      std::make_heap(heap_.begin(), heap_.end(), later);
      heap_cap_ = std::max<std::size_t>(heap_.size(), 1024);
    }
  }
  // what the attachments measure: each original vertex to the new triangle it is attached to
  for (int t = 0; t < n_own_; ++t) {
    if (dead_t_[static_cast<std::size_t>(t)]) continue;
    const auto& tr = T_[static_cast<std::size_t>(t)];
    for (int q = thead_[static_cast<std::size_t>(t)]; q >= 0; q = pnext_[static_cast<std::size_t>(q)])
      st_.max_original_off_mm =
          std::max(st_.max_original_off_mm,
                   std::sqrt(dist2_triangle(pp_[static_cast<std::size_t>(q)], P_[static_cast<std::size_t>(tr[0])],
                                            P_[static_cast<std::size_t>(tr[1])], P_[static_cast<std::size_t>(tr[2])])));
  }
}

void TileThinner::write_back() {
  for (int t = 0; t < n_own_; ++t) {
    auto& out = m_.triangles[static_cast<std::size_t>(tg_[static_cast<std::size_t>(t)])];
    if (dead_t_[static_cast<std::size_t>(t)]) {
      out = {-1, -1, -1};
      continue;
    }
    const auto& tr = T_[static_cast<std::size_t>(t)];
    for (int k = 0; k < 3; ++k) out[static_cast<std::size_t>(k)] = gl_[static_cast<std::size_t>(tr[static_cast<std::size_t>(k)])];
  }
  for (std::size_t v = 0; v < gl_.size(); ++v) {
    if (!lock_[v] && !dead_v_[v]) m_.vertices[static_cast<std::size_t>(gl_[v])] = P_[v];
    g2l_[static_cast<std::size_t>(gl_[v])] = -1;
  }
}

}  // namespace

TriangleMesh thin_mesh(TriangleMesh m, const ThinOptions& opt, ThinStats* stats) {
  const auto t0 = std::chrono::steady_clock::now();
  ThinStats st;
  st.triangles_in = static_cast<long long>(m.triangles.size());
  st.vertices_in = static_cast<long long>(m.vertices.size());
  if (m.triangles.empty() || m.vertices.empty()) {
    st.triangles_out = st.triangles_in, st.vertices_out = st.vertices_in;
    if (stats) *stats = st;
    return m;
  }
  const std::size_t nt = m.triangles.size(), nv = m.vertices.size();
  // the tiles: a triangle to the cube holding its centroid, the cubes counted from the mesh's lowest corner
  Vec3 lo = m.vertices[0], hi = m.vertices[0];
  for (const Vec3& v : m.vertices) {
    lo.x = std::min(lo.x, v.x), lo.y = std::min(lo.y, v.y), lo.z = std::min(lo.z, v.z);
    hi.x = std::max(hi.x, v.x), hi.y = std::max(hi.y, v.y), hi.z = std::max(hi.z, v.z);
  }
  const double span = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
  const double tile = opt.tile_mm > 0.0 && opt.tile_mm < 2.0 * span ? opt.tile_mm : 2.0 * span + 1.0;
  auto cells = [&](double e) { return static_cast<std::int64_t>(std::floor(e / tile)) + 1; };
  const std::int64_t cx = cells(hi.x - lo.x), cy = cells(hi.y - lo.y), cz = cells(hi.z - lo.z);
  std::vector<std::int64_t> key(nt);
  for (std::size_t t = 0; t < nt; ++t) {
    const auto& tr = m.triangles[t];
    const Vec3 &a = m.vertices[static_cast<std::size_t>(tr[0])], &b = m.vertices[static_cast<std::size_t>(tr[1])],
               &c = m.vertices[static_cast<std::size_t>(tr[2])];
    auto cell = [&](double s, double l, std::int64_t n) {
      return std::min<std::int64_t>(n - 1, std::max<std::int64_t>(0, static_cast<std::int64_t>(std::floor((s / 3.0 - l) / tile))));
    };
    key[t] = cell(a.x + b.x + c.x, lo.x, cx) + cx * (cell(a.y + b.y + c.y, lo.y, cy) + cy * cell(a.z + b.z + c.z, lo.z, cz));
  }
  std::vector<int> order(nt);
  for (std::size_t t = 0; t < nt; ++t) order[t] = static_cast<int>(t);
  std::stable_sort(order.begin(), order.end(), [&](int p, int q) { return key[static_cast<std::size_t>(p)] < key[static_cast<std::size_t>(q)]; });
  // the tile of each triangle as its rank; a vertex on triangles of two tiles is locked
  std::vector<int> rank(nt);
  int ntiles = 0;
  for (std::size_t i = 0; i < nt; ++i) {
    if (i > 0 && key[static_cast<std::size_t>(order[i])] != key[static_cast<std::size_t>(order[i - 1])]) ++ntiles;
    rank[static_cast<std::size_t>(order[i])] = ntiles;
  }
  ++ntiles;
  std::vector<std::int64_t>().swap(key);
  std::vector<char> vlocked(nv, 0);
  {
    std::vector<int> vtile(nv, -1);
    for (std::size_t t = 0; t < nt; ++t)
      for (int k = 0; k < 3; ++k) {
        const std::size_t v = static_cast<std::size_t>(m.triangles[t][static_cast<std::size_t>(k)]);
        if (vtile[v] < 0) vtile[v] = rank[t];
        else if (vtile[v] != rank[t]) vlocked[v] = 1;
      }
  }
  st.tiles = ntiles;
  for (char l : vlocked) st.locked += l;
  std::vector<int> g2l(nv, -1), own, frozen;
  for (std::size_t i = 0; i < nt;) {
    const int r = rank[static_cast<std::size_t>(order[i])];
    own.clear();
    for (; i < nt && rank[static_cast<std::size_t>(order[i])] == r; ++i) own.push_back(order[i]);
    TileThinner tt(m, g2l, vlocked, opt, st);
    tt.add_own(own);
    // the other tiles' live triangles on this tile's (locked) vertices, as they stand now
    frozen.clear();
    for (std::size_t t = 0; t < nt; ++t) {
      if (rank[t] == r) continue;
      const auto& tr = m.triangles[t];
      if (tr[0] < 0) continue;
      if (tt.is_local(tr[0]) || tt.is_local(tr[1]) || tt.is_local(tr[2])) frozen.push_back(static_cast<int>(t));
    }
    tt.add_frozen(frozen);
    st.peak_tile_triangles = std::max<long long>(st.peak_tile_triangles, static_cast<long long>(own.size() + frozen.size()));
    tt.run();
    tt.write_back();
  }
  // compact: the live triangles in their order, the used vertices in theirs
  std::vector<int> nid(nv, -1);
  for (const auto& tr : m.triangles)
    if (tr[0] >= 0)
      for (int k = 0; k < 3; ++k) nid[static_cast<std::size_t>(tr[static_cast<std::size_t>(k)])] = 0;
  int n = 0;
  for (std::size_t v = 0; v < nv; ++v)
    if (nid[v] == 0) {
      nid[v] = n;
      m.vertices[static_cast<std::size_t>(n)] = m.vertices[v];
      ++n;
    }
  m.vertices.resize(static_cast<std::size_t>(n));
  m.vertices.shrink_to_fit();
  std::size_t w = 0;
  for (std::size_t t = 0; t < nt; ++t) {
    const auto tr = m.triangles[t];
    if (tr[0] < 0) continue;
    m.triangles[w++] = {nid[static_cast<std::size_t>(tr[0])], nid[static_cast<std::size_t>(tr[1])], nid[static_cast<std::size_t>(tr[2])]};
  }
  m.triangles.resize(w);
  m.triangles.shrink_to_fit();
  st.triangles_out = static_cast<long long>(m.triangles.size());
  st.vertices_out = static_cast<long long>(m.vertices.size());
  st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  if (stats) *stats = st;
  return m;
}

}  // namespace topopt
