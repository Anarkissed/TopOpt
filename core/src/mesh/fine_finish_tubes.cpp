// fine_finish_tubes.cpp -- ROUND TUBE MEMBERS on the finish's fine grid (fine_finish.hpp; stage 7 step 12): the
// engine's port of tube_lib.py (the member finder) and tube_reskin.py with RETRIM=shift KR=0.25 KJ=0.5 KEEPBAND 2 mm
// (agent-scratch s7/finish/tube, the recipe fin_run.sh ran). Every size is a ratio to the member's own radius or a
// grid size; nothing is placed by hand.
//
// Where the port cannot follow scipy to the bit it says so: the minimum spanning tree breaks equal lengths by the
// lower point numbers (scipy's own order is its sort's), and every "nearest point" query takes the lowest index on a
// tie. Both only choose between equally good paths.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numeric>
#include <unordered_map>

#include "fine_finish_internal.hpp"
#include "topopt/fine_finish.hpp"

namespace topopt {
namespace fine {

namespace {

constexpr double kDmin = 0.8;     // DMIN: thinner than 1.6 mm is not a member (3 fine cells)
constexpr int kNray = 16;         // NRAY
constexpr double kCap = 3.0;      // CAP
constexpr double kRound = 2.0;    // ROUND
constexpr double kLmin = 2.5;     // LMIN
constexpr double kRaMin = 0.20;   // RA_MIN
constexpr double kRbMax = 0.50;   // RB_MAX
constexpr double kStrict = 1.6;   // STRICT (the record only)
constexpr double kFreeShare = 0.75;
constexpr double kClosedShare = 0.5;
constexpr double kKJ = 0.5;       // a join between two tubes, x the thinner one's radius
constexpr double kKR = 0.25;      // a tube's join into the rest of the part, x its radius (the RETRIM=shift recipe)
constexpr double kKeepBand = 2.0; // the carved material this close to a kept part stays (KEEPBAND)
const double kScales[8] = {0.6, 0.85, 1.2, 1.7, 2.4, 3.4, 4.8, 6.8};
const int kDirs[13][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0},  {1, -1, 0}, {1, 0, 1},  {1, 0, -1},
                          {0, 1, 1}, {0, 1, -1}, {1, 1, 1}, {1, 1, -1}, {1, -1, 1}, {-1, 1, 1}};  // (dz, dy, dx)

using V3 = std::array<double, 3>;
V3 operator+(const V3& a, const V3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V3 operator-(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V3 operator*(const V3& a, double t) { return {a[0] * t, a[1] * t, a[2] * t}; }
double dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double norm(const V3& a) { return std::sqrt(dot(a, a)); }
V3 cross(const V3& a, const V3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
double clip(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

// tube_lib.Field.at: the map at a point in mm, trilinear, edges repeated.
double at(const Field& f, const Grid& G, const V3& P) {
  return sample(f, G, (P[0] - G.o.x) / G.s, (P[1] - G.o.y) / G.s, (P[2] - G.o.z) / G.s);
}

// perp_basis
void perp_basis(V3 t, V3& u, V3& v) {
  const double n = norm(t);
  t = n > 1e-9 ? t * (1.0 / n) : V3{0, 0, 1.0};
  const V3 a = std::fabs(t[0]) < 0.9 ? V3{1.0, 0, 0} : V3{0, 1.0, 0};
  u = cross(t, a);
  u = u * (1.0 / norm(u));
  v = cross(t, u);
}

// rays: NRAY rays from P across t to the skin (sphere tracing on the map), capped at cap x dep.
void rays(const Field& F, const Grid& G, const V3& P, const V3& t, double dep, double* len, bool* hitcap, V3* ends) {
  V3 u, v;
  perp_basis(t, u, v);
  const double lim = kCap * dep;
  for (int a = 0; a < kNray; ++a) {
    const double ang = 2 * M_PI * a / kNray;
    const V3 d = u * std::cos(ang) + v * std::sin(ang);
    double L = 0.0;
    bool live = true;
    for (int it = 0; it < 60 && live; ++it) {
      const double f = at(F, G, P + d * L);
      if (f > -0.02) {
        live = false;
      } else {
        L += std::max(-f, 0.02);
      }
      if (L >= lim) live = false;
    }
    hitcap[a] = L >= lim;
    len[a] = std::min(L, lim);
    if (ends) ends[a] = P + d * (std::min(L, lim) + 0.6);
  }
}

// The Jacobi eigen decomposition of a symmetric 3 x 3 (numpy eigh: values ascending, vectors in the columns).
void eigh3(const double Hin[3][3], double w[3], double V[3][3]) {
  double A[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) A[i][j] = Hin[i][j], V[i][j] = i == j ? 1.0 : 0.0;
  for (int sweep = 0; sweep < 50; ++sweep) {
    const double off = A[0][1] * A[0][1] + A[0][2] * A[0][2] + A[1][2] * A[1][2];
    if (off < 1e-30) break;
    for (int p = 0; p < 2; ++p)
      for (int q = p + 1; q < 3; ++q) {
        if (std::fabs(A[p][q]) < 1e-300) continue;
        const double theta = (A[q][q] - A[p][p]) / (2 * A[p][q]);
        const double t = (theta >= 0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1));
        const double c = 1 / std::sqrt(t * t + 1), s = t * c;
        for (int k = 0; k < 3; ++k) {
          const double akp = A[k][p], akq = A[k][q];
          A[k][p] = c * akp - s * akq, A[k][q] = s * akp + c * akq;
        }
        for (int k = 0; k < 3; ++k) {
          const double apk = A[p][k], aqk = A[q][k];
          A[p][k] = c * apk - s * aqk, A[q][k] = s * apk + c * aqk;
        }
        for (int k = 0; k < 3; ++k) {
          const double vkp = V[k][p], vkq = V[k][q];
          V[k][p] = c * vkp - s * vkq, V[k][q] = s * vkp + c * vkq;
        }
      }
  }
  int o[3] = {0, 1, 2};
  std::sort(o, o + 3, [&](int a, int b) { return A[a][a] < A[b][b]; });
  double W[3], VV[3][3];
  for (int a = 0; a < 3; ++a) {
    W[a] = A[o[a]][o[a]];
    for (int k = 0; k < 3; ++k) VV[k][a] = V[k][o[a]];
  }
  for (int a = 0; a < 3; ++a) {
    w[a] = W[a];
    for (int k = 0; k < 3; ++k) V[k][a] = VV[k][a];
  }
}

// scipy's Gaussian kernel (truncate 4), order 0, 1, 2, as a convolution.
std::vector<double> gk(double sigma, int order, int* radius) {
  const int r = static_cast<int>(4.0 * sigma + 0.5);
  *radius = r;
  std::vector<double> k(static_cast<std::size_t>(2 * r + 1));
  const double s2 = sigma * sigma;
  double sum = 0.0;
  for (int x = -r; x <= r; ++x) sum += (k[static_cast<std::size_t>(x + r)] = std::exp(-0.5 / s2 * x * x));
  for (int x = -r; x <= r; ++x) {
    double q = 1.0;
    if (order == 1) q = -x / s2;
    if (order == 2) q = -1.0 / s2 + double(x) * x / (s2 * s2);
    k[static_cast<std::size_t>(x + r)] = q * k[static_cast<std::size_t>(x + r)] / sum;
  }
  return k;
}

// A box of the fine grid: [i0, i0 + bx) x ..., its own data; conv along one axis with "nearest" at the box's edges
// (the box reaches the grid's edge or lies a kernel's reach beyond every cell that is read).
struct Box {
  int i0 = 0, j0 = 0, k0 = 0, bx = 0, by = 0, bz = 0;
  std::size_t at(int i, int j, int k) const { return (static_cast<std::size_t>(k) * by + j) * bx + i; }
  std::size_t size() const { return static_cast<std::size_t>(bx) * by * bz; }
};

std::vector<float> conv_box(const std::vector<float>& in, const Box& B, int axis, const std::vector<double>& kern, int r) {
  std::vector<float> out(in.size());
  const int len = axis == 0 ? B.bx : axis == 1 ? B.by : B.bz;
  const std::size_t stride = axis == 0 ? 1 : axis == 1 ? static_cast<std::size_t>(B.bx)
                                                       : static_cast<std::size_t>(B.bx) * B.by;
  const int outer = axis == 2 ? B.by : B.bz;
  const int inner = axis == 0 ? B.by : B.bx;
  par(outer, [&](int t) {
    std::vector<double> line(static_cast<std::size_t>(len));
    for (int u = 0; u < inner; ++u) {
      const std::size_t base = axis == 0 ? B.at(0, u, t) : axis == 1 ? B.at(u, 0, t) : B.at(u, t, 0);
      for (int q = 0; q < len; ++q) line[static_cast<std::size_t>(q)] = in[base + q * stride];
      for (int q = 0; q < len; ++q) {
        double acc = 0.0;
        for (int x = -r; x <= r; ++x) {
          int qq = q - x;
          qq = qq < 0 ? 0 : (qq >= len ? len - 1 : qq);
          acc += kern[static_cast<std::size_t>(x + r)] * line[static_cast<std::size_t>(qq)];
        }
        out[base + q * stride] = static_cast<float>(acc);
      }
    }
  });
  return out;
}

// The scale-normalised Hessian of I at the cells `cells` (hessian_at): 6 Gaussian derivative filters (scipy order
// per axis, mode nearest), each divided by s^2 and times sig^2. Axes (z, y, x), as the Python.
void hessians(const Field& I, const Grid& G, double sig, const std::vector<std::size_t>& cells,
              std::vector<std::array<double, 6>>& H) {
  H.assign(cells.size(), {});
  if (cells.empty()) return;
  int r0;
  (void)gk(sig / G.s, 0, &r0);
  int lo[3] = {G.nx, G.ny, G.nz}, hi[3] = {-1, -1, -1};
  for (std::size_t c : cells) {
    const int p[3] = {static_cast<int>(c % G.nx), static_cast<int>((c / G.nx) % G.ny),
                      static_cast<int>(c / (static_cast<std::size_t>(G.nx) * G.ny))};
    for (int a = 0; a < 3; ++a) lo[a] = std::min(lo[a], p[a]), hi[a] = std::max(hi[a], p[a]);
  }
  const int n[3] = {G.nx, G.ny, G.nz};
  Box B;
  int b0[3], b1[3];
  for (int a = 0; a < 3; ++a) {
    b0[a] = std::max(0, lo[a] - r0);
    b1[a] = std::min(n[a] - 1, hi[a] + r0);
    // a box edge that is not the grid's edge lies r0 beyond every cell read; one more cell keeps "nearest" honest
  }
  B.i0 = b0[0], B.j0 = b0[1], B.k0 = b0[2];
  B.bx = b1[0] - b0[0] + 1, B.by = b1[1] - b0[1] + 1, B.bz = b1[2] - b0[2] + 1;
  std::vector<float> in(B.size());
  for (int k = 0; k < B.bz; ++k)
    for (int j = 0; j < B.by; ++j)
      for (int i = 0; i < B.bx; ++i) in[B.at(i, j, k)] = I[G.at(B.i0 + i, B.j0 + j, B.k0 + k)];
  int r;
  const double sc = sig / G.s;
  const std::vector<double> k0 = gk(sc, 0, &r), k1 = gk(sc, 1, &r), k2 = gk(sc, 2, &r);
  // scipy filters the axes in array order: z (axis 2 here), then y, then x
  const std::vector<float> z0 = conv_box(in, B, 2, k0, r), z1 = conv_box(in, B, 2, k1, r), z2 = conv_box(in, B, 2, k2, r);
  std::vector<float>().swap(in);
  const std::vector<float> z0y0 = conv_box(z0, B, 1, k0, r), z0y1 = conv_box(z0, B, 1, k1, r),
                           z0y2 = conv_box(z0, B, 1, k2, r), z1y0 = conv_box(z1, B, 1, k0, r),
                           z1y1 = conv_box(z1, B, 1, k1, r), z2y0 = conv_box(z2, B, 1, k0, r);
  // the six: (zz, zy, zx, yy, yx, xx) = orders (2,0,0) (1,1,0) (1,0,1) (0,2,0) (0,1,1) (0,0,2) in (z, y, x)
  const std::vector<float>* srcs[6] = {&z2y0, &z1y1, &z1y0, &z0y2, &z0y1, &z0y0};
  const std::vector<double>* xk[6] = {&k0, &k0, &k1, &k0, &k1, &k2};
  const double norm_ = sig * sig / (G.s * G.s);
  for (int q = 0; q < 6; ++q) {
    const std::vector<float> f = conv_box(*srcs[q], B, 0, *xk[q], r);
    for (std::size_t t = 0; t < cells.size(); ++t) {
      const std::size_t c = cells[t];
      const int i = static_cast<int>(c % G.nx) - B.i0, j = static_cast<int>((c / G.nx) % G.ny) - B.j0,
                k = static_cast<int>(c / (static_cast<std::size_t>(G.nx) * G.ny)) - B.k0;
      H[t][static_cast<std::size_t>(q)] = f[B.at(i, j, k)] * norm_;
    }
  }
}

struct Classified {
  std::vector<V3> P, tdir;
  std::vector<double> dep;
  std::vector<std::array<double, kNray>> R;
  std::vector<std::array<bool, kNray>> HC, LIM;
  std::vector<char> member;
  long long ridge = 0, bar = 0;
};

// against_limit: a ray's end just past the skin lies outside the design box, or in a cube the job does not allow.
bool against_limit(const Space& S, const V3& E) {
  const SpaceIn& I = S.in;
  if (I.has_box && (E[0] < I.box.min.x || E[1] < I.box.min.y || E[2] < I.box.min.z || E[0] > I.box.max.x ||
                    E[1] > I.box.max.y || E[2] > I.box.max.z))
    return true;
  const VoxelGrid& g = *I.sg;
  const int i = static_cast<int>(std::floor((E[0] - g.origin.x) / g.spacing));
  const int j = static_cast<int>(std::floor((E[1] - g.origin.y) / g.spacing));
  const int k = static_cast<int>(std::floor((E[2] - g.origin.z) / g.spacing));
  if (i < 0 || j < 0 || k < 0 || i >= g.nx || j >= g.ny || k >= g.nz) return false;
  const std::size_t v = (static_cast<std::size_t>(k) * g.ny + j) * g.nx + i;
  return !I.allowed_c[v] && !I.kept_c[v];
}

Classified classify(const Space& S, const Field& pf) {
  const Grid& G = S.G;
  const std::size_t N = G.size();
  Classified C;
  // 1 ridge cells: inside distance >= DMIN, a maximum along at least 9 of the 13 directions (np.roll: wraps)
  std::vector<std::size_t> rid;
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const std::size_t c = G.at(i, j, k);
        if (!(pf[c] < 0)) continue;
        const double d = -pf[c];
        if (d < kDmin) continue;
        int cnt = 0;
        for (const auto& o : kDirs) {
          auto dv = [&](int sgn) {
            const int a = ((i + sgn * o[2]) % G.nx + G.nx) % G.nx, b = ((j + sgn * o[1]) % G.ny + G.ny) % G.ny,
                      cc = ((k + sgn * o[0]) % G.nz + G.nz) % G.nz;
            return std::max(-static_cast<double>(pf[G.at(a, b, cc)]), 0.0);
          };
          cnt += (d >= dv(-1) && d >= dv(+1)) ? 1 : 0;
        }
        if (cnt >= 9) rid.push_back(c);
      }
  C.ridge = static_cast<long long>(rid.size());
  const std::size_t n = rid.size();
  C.P.resize(n), C.dep.resize(n), C.tdir.resize(n), C.R.resize(n), C.HC.resize(n), C.LIM.resize(n);
  C.member.assign(n, 0);
  Field I(N);
  for (std::size_t c = 0; c < N; ++c) I[c] = static_cast<float>(clip(0.5 - pf[c] / G.s, 0.0, 1.0));
  std::vector<int> pick(n);
  for (std::size_t t = 0; t < n; ++t) {
    const std::size_t c = rid[t];
    const int i = static_cast<int>(c % G.nx), j = static_cast<int>((c / G.nx) % G.ny),
              k = static_cast<int>(c / (static_cast<std::size_t>(G.nx) * G.ny));
    C.P[t] = {G.x(i), G.y(j), G.z(k)};
    C.dep[t] = -pf[c];
    const double want = clip(C.dep[t] / std::sqrt(2.0), kScales[0], kScales[7]);
    int best = 0;
    for (int q = 1; q < 8; ++q)
      if (std::fabs(std::log(want) - std::log(kScales[q])) < std::fabs(std::log(want) - std::log(kScales[best]))) best = q;
    pick[t] = best;
  }
  std::vector<char> bar(n, 0);
  for (int q = 0; q < 8; ++q) {
    std::vector<std::size_t> cells, which;
    for (std::size_t t = 0; t < n; ++t)
      if (pick[t] == q) cells.push_back(rid[t]), which.push_back(t);
    if (cells.empty()) continue;
    std::vector<std::array<double, 6>> H1, H2;
    hessians(I, G, kScales[q], cells, H1);
    hessians(I, G, 2.0 * kScales[q], cells, H2);
    for (std::size_t u = 0; u < cells.size(); ++u) {
      const std::size_t t = which[u];
      auto mat = [](const std::array<double, 6>& h, double M[3][3]) {
        M[0][0] = h[0], M[0][1] = M[1][0] = h[1], M[0][2] = M[2][0] = h[2];
        M[1][1] = h[3], M[1][2] = M[2][1] = h[4], M[2][2] = h[5];
      };
      double M[3][3], w[3], V[3][3], M2[3][3], w2[3], V2[3][3];
      mat(H1[u], M);
      mat(H2[u], M2);
      eigh3(M, w, V);
      eigh3(M2, w2, V2);
      int o[3] = {0, 1, 2}, o2[3] = {0, 1, 2};
      std::stable_sort(o, o + 3, [&](int a, int b) { return std::fabs(w[a]) < std::fabs(w[b]); });
      std::stable_sort(o2, o2 + 3, [&](int a, int b) { return std::fabs(w2[a]) < std::fabs(w2[b]); });
      const double l1 = w[o[0]], l2 = w[o[1]], l3 = w[o[2]];
      const double RA = std::fabs(l2) / std::max(std::fabs(l3), 1e-12);
      const double RB = std::fabs(l1) / std::sqrt(std::max(std::fabs(l2 * l3), 1e-12));
      const double RA2 = std::fabs(w2[o2[1]]) / std::max(std::fabs(w2[o2[2]]), 1e-12);
      // the bar's direction: the eigenvector of l1, (z, y, x) -> (x, y, z)
      C.tdir[t] = {V[2][o[0]], V[1][o[0]], V[0][o[0]]};
      bar[t] = l3 < 0 && l2 < 0 && RA >= kRaMin && RB <= kRbMax && w2[o2[2]] < 0 && w2[o2[1]] < 0 && RA2 >= kRaMin;
    }
  }
  // the cross-section test on the bar-like cells
  par(static_cast<int>(n), [&](int ti) {
    const std::size_t t = static_cast<std::size_t>(ti);
    C.HC[t].fill(true);
    C.LIM[t].fill(false);
    C.R[t].fill(std::nan(""));
    if (!bar[t]) return;
    double len[kNray];
    bool hc[kNray];
    V3 E[kNray];
    rays(pf, G, C.P[t], C.tdir[t], C.dep[t], len, hc, E);
    for (int a = 0; a < kNray; ++a) C.R[t][a] = len[a], C.HC[t][a] = hc[a], C.LIM[t][a] = against_limit(S, E[a]);
    double Rs[kNray];
    std::copy(len, len + kNray, Rs);
    std::sort(Rs, Rs + kNray);
    const double ratio = Rs[(3 * kNray) / 4 - 1] / Rs[0];
    int ncap = 0;
    for (int a = 0; a < kNray; ++a) ncap += hc[a] ? 1 : 0;
    C.member[t] = ncap <= kNray / 8 + 1 && ratio <= kRound;
  });
  for (std::size_t t = 0; t < n; ++t) C.bar += bar[t];
  return C;
}

struct Rec {
  std::vector<int> path;
  double length = 0, thick = 0, round_share = 0, free_share = 0, closed_share = 0;
};

// longest_path: the minimum spanning tree of the nodes' graph (Kruskal, equal lengths by the lower node numbers),
// then its diameter by two sweeps (from node 0, then from the farthest).
std::pair<std::vector<int>, double> longest_path(const std::vector<int>& nodes,
                                                 const std::vector<std::vector<std::pair<int, double>>>& adj,
                                                 const std::vector<int>& local) {
  const int n = static_cast<int>(nodes.size());
  struct E { double w; int a, b; };
  std::vector<E> es;
  for (int a = 0; a < n; ++a)
    for (const auto& pr : adj[static_cast<std::size_t>(nodes[static_cast<std::size_t>(a)])]) {
      const int b = local[static_cast<std::size_t>(pr.first)];
      if (b > a) es.push_back({pr.second, a, b});
    }
  std::stable_sort(es.begin(), es.end(), [](const E& x, const E& y) {
    if (x.w != y.w) return x.w < y.w;
    if (x.a != y.a) return x.a < y.a;
    return x.b < y.b;
  });
  std::vector<int> par_(static_cast<std::size_t>(n));
  std::iota(par_.begin(), par_.end(), 0);
  std::function<int(int)> find = [&](int x) { return par_[x] == x ? x : par_[x] = find(par_[x]); };
  std::vector<std::vector<std::pair<int, double>>> T(static_cast<std::size_t>(n));
  for (const E& e : es) {
    const int ra = find(e.a), rb = find(e.b);
    if (ra == rb) continue;
    par_[ra] = rb;
    T[static_cast<std::size_t>(e.a)].push_back({e.b, e.w});
    T[static_cast<std::size_t>(e.b)].push_back({e.a, e.w});
  }
  auto sweep = [&](int s0, std::vector<double>& dist, std::vector<int>& pred) {
    dist.assign(static_cast<std::size_t>(n), -1.0);
    pred.assign(static_cast<std::size_t>(n), -1);
    std::vector<int> st{s0};
    dist[static_cast<std::size_t>(s0)] = 0.0;
    while (!st.empty()) {
      const int v = st.back();
      st.pop_back();
      for (const auto& pr : T[static_cast<std::size_t>(v)])
        if (dist[static_cast<std::size_t>(pr.first)] < 0) {
          dist[static_cast<std::size_t>(pr.first)] = dist[static_cast<std::size_t>(v)] + pr.second;
          pred[static_cast<std::size_t>(pr.first)] = v;
          st.push_back(pr.first);
        }
    }
    int best = 0;
    for (int q = 1; q < n; ++q)
      if (dist[static_cast<std::size_t>(q)] > dist[static_cast<std::size_t>(best)]) best = q;
    return best;
  };
  std::vector<double> d0, da;
  std::vector<int> p0, pa;
  const int a = sweep(0, d0, p0);
  const int b = sweep(a, da, pa);
  std::vector<int> path{b};
  while (path.back() != a) path.push_back(pa[static_cast<std::size_t>(path.back())]);
  std::reverse(path.begin(), path.end());
  for (int& v : path) v = nodes[static_cast<std::size_t>(v)];
  return {path, da[static_cast<std::size_t>(b)]};
}

// components of the graph restricted to `nodes` (labels in order of the lowest node, as scipy)
std::vector<std::vector<int>> components(const std::vector<int>& nodes,
                                         const std::vector<std::vector<std::pair<int, double>>>& adj,
                                         std::vector<int>& mark, int stamp) {
  for (int v : nodes) mark[static_cast<std::size_t>(v)] = stamp;
  std::vector<std::vector<int>> out;
  for (int v0 : nodes) {
    if (mark[static_cast<std::size_t>(v0)] != stamp) continue;
    std::vector<int> comp{v0};
    mark[static_cast<std::size_t>(v0)] = stamp + 1;
    for (std::size_t q = 0; q < comp.size(); ++q)
      for (const auto& pr : adj[static_cast<std::size_t>(comp[q])])
        if (mark[static_cast<std::size_t>(pr.first)] == stamp) {
          mark[static_cast<std::size_t>(pr.first)] = stamp + 1;
          comp.push_back(pr.first);
        }
    std::sort(comp.begin(), comp.end());
    out.push_back(std::move(comp));
  }
  return out;
}

// thin + members
void find_members(const Space& S, const Field& pf, const Classified& C, std::vector<V3>& Pm, std::vector<double>& dm,
                  std::vector<Rec>& out, std::vector<Rec>& rejected) {
  const Grid& G = S.G;
  const double s = G.s, link = 1.05 * std::sqrt(3.0) * s;
  // thin: the centre line, one cell wide
  std::vector<std::size_t> sel;
  for (std::size_t t = 0; t < C.P.size(); ++t) {
    if (!C.member[t]) continue;
    V3 u, v;
    perp_basis(C.tdir[t], u, v);
    const double r2 = 1.0 / std::sqrt(2.0);
    const V3 ws[4] = {u, v, (u + v) * r2, (u - v) * r2};
    bool keep = true;
    for (const V3& w : ws)
      for (int sg : {1, -1}) keep = keep && -at(pf, G, C.P[t] + w * (sg * s)) <= C.dep[t] + 1e-6;
    if (keep) sel.push_back(t);
  }
  const int n = static_cast<int>(sel.size());
  Pm.resize(static_cast<std::size_t>(n)), dm.resize(static_cast<std::size_t>(n));
  std::vector<V3> T(static_cast<std::size_t>(n));
  std::vector<char> strict(static_cast<std::size_t>(n)), closed(static_cast<std::size_t>(n));
  std::vector<double> limshare(static_cast<std::size_t>(n));
  for (int q = 0; q < n; ++q) {
    const std::size_t t = sel[static_cast<std::size_t>(q)];
    Pm[static_cast<std::size_t>(q)] = C.P[t], dm[static_cast<std::size_t>(q)] = C.dep[t], T[static_cast<std::size_t>(q)] = C.tdir[t];
    double Rs[kNray];
    int ncap = 0, nlim = 0;
    for (int a = 0; a < kNray; ++a) Rs[a] = C.R[t][a], ncap += C.HC[t][a], nlim += C.LIM[t][a];
    std::sort(Rs, Rs + kNray);
    strict[static_cast<std::size_t>(q)] = ncap == 0 && Rs[static_cast<int>(0.9 * kNray) - 1] / Rs[0] <= kStrict;
    closed[static_cast<std::size_t>(q)] = ncap == 0;
    limshare[static_cast<std::size_t>(q)] = static_cast<double>(nlim) / kNray;
  }
  // pairs within 2 x link (a grid of buckets), kept when the two directions agree within 30 degrees and the link
  // runs along the first one within 60
  std::vector<std::vector<std::pair<int, double>>> adj(static_cast<std::size_t>(n));
  {
    const double rad = 2.0 * link;
    std::unordered_map<long long, std::vector<int>> buck;
    auto key = [&](const V3& p, int dx, int dy, int dz) {
      const long long a = static_cast<long long>(std::floor(p[0] / rad)) + dx, b = static_cast<long long>(std::floor(p[1] / rad)) + dy,
                      c = static_cast<long long>(std::floor(p[2] / rad)) + dz;
      return (a * 73856093LL) ^ (b * 19349663LL) ^ (c * 83492791LL);
    };
    for (int q = 0; q < n; ++q) buck[key(Pm[static_cast<std::size_t>(q)], 0, 0, 0)].push_back(q);
    const double cos30 = std::cos(30.0 * M_PI / 180.0);
    for (int a = 0; a < n; ++a) {
      const V3& pa = Pm[static_cast<std::size_t>(a)];
      for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const auto it = buck.find(key(pa, dx, dy, dz));
            if (it == buck.end()) continue;
            for (int b : it->second) {
              if (b <= a) continue;
              const V3 e = Pm[static_cast<std::size_t>(b)] - pa;
              const double L = norm(e);
              if (L > rad || L <= 0) continue;
              // a hash collision can repeat a bucket: skip a pair already linked
              bool dup = false;
              for (const auto& pr : adj[static_cast<std::size_t>(a)]) dup = dup || pr.first == b;
              if (dup) continue;
              const V3& ta = T[static_cast<std::size_t>(a)];
              const V3& tb = T[static_cast<std::size_t>(b)];
              if (std::fabs(dot(ta, tb)) < cos30 || std::fabs(dot(e * (1.0 / L), ta)) < 0.5) continue;
              adj[static_cast<std::size_t>(a)].push_back({b, L});
              adj[static_cast<std::size_t>(b)].push_back({a, L});
            }
          }
    }
  }
  std::vector<int> all(static_cast<std::size_t>(n));
  std::iota(all.begin(), all.end(), 0);
  std::vector<int> mark(static_cast<std::size_t>(n), 0), local(static_cast<std::size_t>(n), -1);
  int stamp = 10;
  const std::vector<std::vector<int>> comps = components(all, adj, mark, stamp);
  stamp += 2;
  for (const std::vector<int>& comp : comps) {
    std::vector<int> left = comp;
    for (int round = 0; round < 12; ++round) {
      if (left.size() < 4) break;
      const std::vector<std::vector<int>> subs = components(left, adj, mark, stamp);
      stamp += 2;
      bool have = false;
      Rec best;
      for (const std::vector<int>& ii : subs) {
        if (ii.size() < 4) continue;
        for (std::size_t q = 0; q < ii.size(); ++q) local[static_cast<std::size_t>(ii[q])] = static_cast<int>(q);
        // the graph inside ii only: an edge to a node outside ii is dropped
        std::vector<char> inii(static_cast<std::size_t>(n), 0);
        for (int v : ii) inii[static_cast<std::size_t>(v)] = 1;
        std::vector<std::vector<std::pair<int, double>>> adj2(static_cast<std::size_t>(n));
        for (int v : ii)
          for (const auto& pr : adj[static_cast<std::size_t>(v)])
            if (inii[static_cast<std::size_t>(pr.first)]) adj2[static_cast<std::size_t>(v)].push_back(pr);
        auto lp = longest_path(ii, adj2, local);
        double th = 0;
        for (int v : lp.first) th += dm[static_cast<std::size_t>(v)];
        th = 2 * th / lp.first.size();
        if (lp.second >= kLmin * th && (!have || lp.second > best.length)) {
          best.path = lp.first, best.length = lp.second, best.thick = th;
          have = true;
        }
        for (int v : ii) local[static_cast<std::size_t>(v)] = -1;
      }
      if (!have) break;
      double rs = 0, fs = 0, cs = 0;
      for (int v : best.path) rs += strict[static_cast<std::size_t>(v)], fs += limshare[static_cast<std::size_t>(v)], cs += closed[static_cast<std::size_t>(v)];
      const double np_ = static_cast<double>(best.path.size());
      best.round_share = rs / np_, best.free_share = 1.0 - fs / np_, best.closed_share = cs / np_;
      (best.free_share >= kFreeShare && best.closed_share >= kClosedShare ? out : rejected).push_back(best);
      std::vector<int> left2;
      for (int v : left) {
        double dmin = 1e300;
        for (int w : best.path) dmin = std::min(dmin, norm(Pm[static_cast<std::size_t>(v)] - Pm[static_cast<std::size_t>(w)]));
        if (!(dmin <= std::max(dm[static_cast<std::size_t>(v)], 0.0) + link)) left2.push_back(v);
      }
      left.swap(left2);
    }
  }
}

// smooth_along: a Gaussian along the arc length (sig), ends held when asked.
std::vector<V3> smooth_along(const std::vector<V3>& X, const std::vector<double>& arc, double sig, bool hold) {
  const std::size_t n = X.size();
  std::vector<V3> Y(n);
  const double sg = std::max(sig, 1e-6);
  for (std::size_t i = 0; i < n; ++i) {
    double ws = 0;
    V3 acc{0, 0, 0};
    for (std::size_t j = 0; j < n; ++j) {
      const double d = (arc[i] - arc[j]) / sg;
      const double w = std::exp(-0.5 * d * d);
      ws += w;
      acc = acc + X[j] * w;
    }
    Y[i] = acc * (1.0 / ws);
  }
  if (hold && n > 2)
    for (std::size_t i = 0; i < n; ++i) {
      const double f = clip(std::min(arc[i] - arc[0], arc[n - 1] - arc[i]) / sg, 0.0, 1.0);
      Y[i] = Y[i] * f + X[i] * (1 - f);
    }
  return Y;
}

std::vector<double> arc_of(const std::vector<V3>& Q) {
  std::vector<double> a(Q.size(), 0.0);
  for (std::size_t i = 1; i < Q.size(); ++i) a[i] = a[i - 1] + norm(Q[i] - Q[i - 1]);
  return a;
}

double interp(double x, const std::vector<double>& xp, const std::vector<double>& fp) {
  if (x <= xp.front()) return fp.front();
  if (x >= xp.back()) return fp.back();
  const std::size_t j = static_cast<std::size_t>(std::upper_bound(xp.begin(), xp.end(), x) - xp.begin());
  const double t = (x - xp[j - 1]) / (xp[j] - xp[j - 1]);
  return fp[j - 1] + t * (fp[j] - fp[j - 1]);
}

void resample(const std::vector<V3>& Q, double step, std::vector<V3>& out, std::vector<double>& arc2) {
  const std::vector<double> arc = arc_of(Q);
  if (arc.back() < step) {
    out = {Q.front(), Q.back()};
    arc2 = {0.0, arc.back()};
    return;
  }
  arc2.clear();
  for (double a = 0; a <= arc.back() + 1e-9; a += step) arc2.push_back(a);
  // numpy.arange: a + k step, not a running sum
  for (std::size_t k = 0; k < arc2.size(); ++k) arc2[k] = k * step;
  while (!arc2.empty() && arc2.back() > arc.back() + 1e-9) arc2.pop_back();
  if (arc.back() - arc2.back() > 0.25 * step) arc2.push_back(arc.back());
  out.resize(arc2.size());
  for (int c = 0; c < 3; ++c) {
    std::vector<double> fp(Q.size());
    for (std::size_t i = 0; i < Q.size(); ++i) fp[i] = Q[i][static_cast<std::size_t>(c)];
    for (std::size_t k = 0; k < arc2.size(); ++k) out[k][static_cast<std::size_t>(c)] = interp(arc2[k], arc, fp);
  }
}

std::vector<V3> tangents(const std::vector<V3>& Q) {
  const std::size_t n = Q.size();
  std::vector<V3> t(n);
  for (std::size_t i = 0; i < n; ++i) {
    V3 g;
    if (n < 2) g = {0, 0, 0};
    else if (i == 0) g = Q[1] - Q[0];
    else if (i == n - 1) g = Q[n - 1] - Q[n - 2];
    else g = (Q[i + 1] - Q[i - 1]) * 0.5;
    t[i] = g * (1.0 / std::max(norm(g), 1e-12));
  }
  return t;
}

struct Section {
  std::vector<std::array<double, kNray>> R;
  std::vector<std::array<bool, kNray>> HC;
  std::vector<V3> u, v, t;
};

Section sections(const Field& pf, const Grid& G, const std::vector<V3>& Q) {
  Section X;
  const std::size_t n = Q.size();
  X.t = tangents(Q);
  X.R.resize(n), X.HC.resize(n), X.u.resize(n), X.v.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    const double dep = std::max(-at(pf, G, Q[i]), 0.3);
    double len[kNray];
    bool hc[kNray];
    rays(pf, G, Q[i], X.t[i], dep, len, hc, nullptr);
    for (int a = 0; a < kNray; ++a) X.R[i][a] = len[a], X.HC[i][a] = hc[a];
    perp_basis(X.t[i], X.u[i], X.v[i]);
  }
  return X;
}

// A ray that ran into a joint takes its section's median (nanmedian of the uncapped, else the smallest).
std::array<double, kNray> capped_to_median(const std::array<double, kNray>& R, const std::array<bool, kNray>& HC) {
  std::vector<double> ok;
  for (int a = 0; a < kNray; ++a)
    if (!HC[a]) ok.push_back(R[a]);
  double med;
  if (ok.empty()) {
    med = *std::min_element(R.begin(), R.end());
  } else {
    std::sort(ok.begin(), ok.end());
    const std::size_t m = ok.size();
    med = m % 2 ? ok[m / 2] : 0.5 * (ok[m / 2 - 1] + ok[m / 2]);
  }
  std::array<double, kNray> out = R;
  for (int a = 0; a < kNray; ++a)
    if (HC[a]) out[a] = med;
  return out;
}

bool roundish(const std::array<double, kNray>& Rc, const std::array<bool, kNray>& HC) {
  std::array<double, kNray> Rs = Rc;
  std::sort(Rs.begin(), Rs.end());
  int ncap = 0;
  for (int a = 0; a < kNray; ++a) ncap += HC[a];
  return Rs[(3 * kNray) / 4 - 1] / Rs[0] <= kRound && ncap <= kNray / 8 + 1;
}

double median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  const std::size_t m = v.size();
  return m % 2 ? v[m / 2] : 0.5 * (v[m / 2 - 1] + v[m / 2]);
}

struct Member {
  std::vector<V3> Q, A, t, u, v;
  std::vector<double> arc, arcA, rfit;
  std::vector<std::array<double, kNray>> R;
  double length = 0, r_mean = 0, r_med = 0, slope = 0;
};

double smin(double a, double b, double k) {
  k = std::max(k, 1e-6);
  const double hh = clip(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
  return b * (1 - hh) + a * hh - k * hh * (1 - hh);
}

}  // namespace

Field tube_reskin(const Space& S, const Field& p0, PassReport* r) {
  const double t0 = now_s();
  const Grid& G = S.G;
  const std::size_t N = G.size();
  const double s = G.s;
  // 1 the members, on the design's own solid (the kept cubes taken out)
  Field pf(N);
  {
    const Field sk = mask_sdf(S.K, G);
    for (std::size_t c = 0; c < N; ++c) pf[c] = std::max(p0[c], -sk[c]);
  }
  const Classified C = classify(S, pf);
  std::vector<V3> Pm;
  std::vector<double> dm;
  std::vector<Rec> M, REJ;
  find_members(S, pf, C, Pm, dm, M, REJ);
  std::fprintf(stderr, "[finish] tubes: %lld ridge cells, %lld bar-like; members %zu (not members %zu); %.1f s\n", C.ridge,
               C.bar, M.size(), REJ.size(), now_s() - t0);
  if (r) r->name = "tube re-skin", r->not_members = static_cast<int>(REJ.size());
  // 2 along each member: sections, the smooth axis, the even radius
  std::vector<Member> MEM;
  for (const Rec& m : M) {
    std::vector<V3> Q0;
    for (int v : m.path) Q0.push_back(Pm[static_cast<std::size_t>(v)]);
    std::vector<V3> Q;
    std::vector<double> arc;
    resample(smooth_along(Q0, arc_of(Q0), 2 * s, false), 0.5, Q, arc);
    if (Q.size() < 5) continue;
    double r0 = 0;
    for (int v : m.path) r0 += dm[static_cast<std::size_t>(v)];
    r0 /= m.path.size();
    {
      std::vector<V3> Q2;
      std::vector<double> a2;
      resample(smooth_along(Q, arc, std::max(r0, 2.0), true), 0.5, Q2, a2);
      Q.swap(Q2), arc.swap(a2);
    }
    const Section X = sections(pf, G, Q);
    const std::size_t nq = Q.size();
    std::vector<std::array<double, kNray>> Rc(nq);
    std::vector<double> req(nq);
    std::vector<V3> cen(nq);
    std::vector<char> rnd(nq);
    for (std::size_t i = 0; i < nq; ++i) {
      Rc[i] = capped_to_median(X.R[i], X.HC[i]);
      rnd[i] = roundish(Rc[i], X.HC[i]);
      double s2 = 0, s3c = 0, s3s = 0;
      for (int a = 0; a < kNray; ++a) {
        const double th = 2 * M_PI * a / kNray, rr = Rc[i][a];
        s2 += rr * rr, s3c += rr * rr * rr * std::cos(th), s3s += rr * rr * rr * std::sin(th);
      }
      req[i] = std::sqrt(s2 / kNray);
      cen[i] = Q[i] + X.u[i] * ((2.0 / 3.0) * s3c / s2) + X.v[i] * ((2.0 / 3.0) * s3s / s2);
    }
    double rmean = 0;
    int nr = 0;
    for (std::size_t i = 0; i < nq; ++i)
      if (rnd[i]) rmean += req[i], ++nr;
    if (nr) rmean /= nr;
    else {
      for (double v : req) rmean += v;
      rmean /= nq;
    }
    std::vector<V3> A;
    std::vector<double> arcA;
    resample(smooth_along(cen, arc, std::max(rmean, 2 * s), true), 0.5, A, arcA);
    const Section XA = sections(pf, G, A);
    const std::size_t na = A.size();
    std::vector<double> reqA(na);
    std::vector<char> okA(na);
    for (std::size_t i = 0; i < na; ++i) {
      const auto RAc = capped_to_median(XA.R[i], XA.HC[i]);
      double s2 = 0;
      for (int a = 0; a < kNray; ++a) s2 += RAc[a] * RAc[a];
      reqA[i] = std::sqrt(s2 / kNray);
      okA[i] = roundish(RAc, XA.HC[i]) && at(pf, G, A[i]) < 0;
    }
    // the EVEN radius: a straight line along the middle 70 %, on round sections, robust; held within 0.75-1.25 x
    const double L = arcA.back();
    std::vector<char> mid(na), sel(na);
    int nmid = 0, nsel = 0;
    for (std::size_t i = 0; i < na; ++i) {
      mid[i] = arcA[i] >= 0.15 * L && arcA[i] <= 0.85 * L;
      sel[i] = mid[i] && okA[i];
      nmid += mid[i], nsel += sel[i];
    }
    if (nsel < 4) {
      if (nmid >= 4) sel = mid;
      else std::fill(sel.begin(), sel.end(), 1);
    }
    std::vector<double> rs;
    for (std::size_t i = 0; i < na; ++i)
      if (sel[i]) rs.push_back(reqA[i]);
    const double rmed = median(rs);
    double c0 = 0.0, c1 = rmed;  // polyval(cf, x) = c0 x + c1
    if (L > 4 * rmed) {
      for (int it = 0; it < 3; ++it) {
        double sx = 0, sy = 0, sxx = 0, sxy = 0, cnt = 0;
        for (std::size_t i = 0; i < na; ++i)
          if (sel[i]) sx += arcA[i], sy += reqA[i], sxx += arcA[i] * arcA[i], sxy += arcA[i] * reqA[i], cnt += 1;
        const double den = cnt * sxx - sx * sx;
        c0 = std::fabs(den) > 1e-300 ? (cnt * sxy - sx * sy) / den : 0.0;
        c1 = (sy - c0 * sx) / cnt;
        std::vector<double> res(na), rsel;
        for (std::size_t i = 0; i < na; ++i) {
          res[i] = std::fabs(reqA[i] - (c0 * arcA[i] + c1));
          if (sel[i]) rsel.push_back(res[i]);
        }
        const double mad = median(rsel) + 1e-9;
        std::vector<char> sel2(na);
        int n2 = 0, n1 = 0;
        for (std::size_t i = 0; i < na; ++i) sel2[i] = sel[i] && res[i] <= 2 * mad, n2 += sel2[i], n1 += sel[i];
        if (n2 < 4 || n2 == n1) break;
        sel.swap(sel2);
      }
    }
    Member mm;
    mm.Q = Q, mm.arc = arc, mm.R = Rc, mm.t = X.t, mm.u = X.u, mm.v = X.v, mm.A = A, mm.arcA = arcA;
    mm.rfit.resize(na);
    for (std::size_t i = 0; i < na; ++i) mm.rfit[i] = clip(c0 * arcA[i] + c1, 0.75 * rmed, 1.25 * rmed);
    mm.length = L, mm.r_mean = rmean, mm.r_med = rmed, mm.slope = c0;
    MEM.push_back(std::move(mm));
  }
  if (r) r->members = static_cast<int>(MEM.size());
  for (const Member& m : MEM)
    std::fprintf(stderr, "[finish] tubes: member %.1f mm long, r %.2f (middle %.2f), from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f)\n",
                 m.length, m.r_mean, m.r_med, m.A.front()[0], m.A.front()[1], m.A.front()[2], m.A.back()[0], m.A.back()[1],
                 m.A.back()[2]);
  for (const Rec& q : REJ)
    std::fprintf(stderr, "[finish] tubes: not a member: %.1f mm long, %.2f thick, free %.2f, closed %.2f, from (%.1f, %.1f, "
                 "%.1f) to (%.1f, %.1f, %.1f)\n", q.length, q.thick, q.free_share, q.closed_share,
                 Pm[static_cast<std::size_t>(q.path.front())][0], Pm[static_cast<std::size_t>(q.path.front())][1],
                 Pm[static_cast<std::size_t>(q.path.front())][2], Pm[static_cast<std::size_t>(q.path.back())][0],
                 Pm[static_cast<std::size_t>(q.path.back())][1], Pm[static_cast<std::size_t>(q.path.back())][2]);
  if (MEM.empty()) {
    if (r) {
      r->seconds = now_s() - t0;
      r->log += "[finish] tubes: no free-standing member: the re-skin leaves the shape as it is\n";
    }
    std::fprintf(stderr, "[finish] tubes: no free-standing member: the re-skin leaves the shape as it is\n");
    return p0;
  }
  // 3a the old member material (the bite): each section's own outline + 0.5 mm, a ramp at the ends
  Mask bite(N, 0);
  const V3 f0{G.o.x, G.o.y, G.o.z};
  const int nn[3] = {G.nx, G.ny, G.nz};
  for (const Member& m : MEM) {
    double Rmax = 0;
    for (const auto& row : m.R)
      for (double v : row) Rmax = std::max(Rmax, v);
    const double rmax = Rmax + 1.0;
    int lo[3], hi[3];
    for (int a = 0; a < 3; ++a) {
      double mn = 1e300, mx = -1e300;
      for (const V3& q : m.Q) mn = std::min(mn, q[static_cast<std::size_t>(a)]), mx = std::max(mx, q[static_cast<std::size_t>(a)]);
      lo[a] = std::max(0, static_cast<int>(std::floor((mn - rmax - f0[static_cast<std::size_t>(a)]) / s)));
      hi[a] = std::min(nn[a], static_cast<int>(std::ceil((mx + rmax - f0[static_cast<std::size_t>(a)]) / s)) + 1);
    }
    const std::size_t nq = m.Q.size();
    const double dth = 2 * M_PI / kNray;
    par(hi[2] - lo[2], [&](int kk) {
      const int k = lo[2] + kk;
      for (int j = lo[1]; j < hi[1]; ++j)
        for (int i = lo[0]; i < hi[0]; ++i) {
          const std::size_t c = G.at(i, j, k);
          if (!(p0[c] < 0) || S.K[c] || !(S.dk[c] > kKeepBand)) continue;
          const V3 X{G.x(i), G.y(j), G.z(k)};
          std::size_t jq = 0;
          double best = 1e300;
          for (std::size_t q = 0; q < nq; ++q) {
            const V3 d = X - m.Q[q];
            const double dd = dot(d, d);
            if (dd < best) best = dd, jq = q;
          }
          V3 rel = X - m.Q[jq];
          const double tt = dot(rel, m.t[jq]);
          rel = rel - m.t[jq] * tt;
          double ang = std::atan2(dot(rel, m.v[jq]), dot(rel, m.u[jq]));
          ang = std::fmod(ang, 2 * M_PI);
          if (ang < 0) ang += 2 * M_PI;
          const double qa = ang / dth;
          const int a0 = static_cast<int>(std::floor(qa)) % kNray, a1 = (a0 + 1) % kNray;
          const double fr = qa - std::floor(qa);
          const double rho = (1 - fr) * m.R[jq][a0] + fr * m.R[jq][a1];
          const double ramp = clip(std::min(m.arc[jq] - m.arc[0], m.arc[nq - 1] - m.arc[jq]) / std::max(0.5 * m.r_mean, 2 * s), 0.0, 1.0);
          const bool inner = jq > 0 && jq < nq - 1 && std::fabs(tt) <= 0.5;
          if (inner && norm(rel) <= ramp * (rho + 0.5)) bite[c] = 1;
        }
    });
  }
  long long nb = 0;
  for (char b : bite) nb += b;
  Field phi_rest = p0;
  if (nb) {
    const Field sb = mask_sdf(bite, G);
    for (std::size_t c = 0; c < N; ++c) phi_rest[c] = std::max(p0[c], -sb[c]);
  }
  if (r) r->old_member_cm3 = nb * s * s * s / 1000.0;
  // 3b the tubes: round cones along the smooth axes, extended by the end radius; the two nearest per cell
  Field D1(N, 1e3f), D2(N, 1e3f), E1(N, 1e3f), E2(N, 1e3f), R1(N, 0.0f), R2(N, 0.0f);
  Mask EXT(N, 0);
  for (const Member& m : MEM) {
    std::vector<V3> A = m.A;
    std::vector<double> rr = m.rfit;
    V3 ta = A[1] - A[0], tb = A[A.size() - 1] - A[A.size() - 2];
    ta = ta * (1.0 / norm(ta)), tb = tb * (1.0 / norm(tb));
    A.insert(A.begin(), A.front() - ta * rr.front());
    A.push_back(A.back() + tb * rr.back());
    rr.insert(rr.begin(), rr.front());
    rr.push_back(rr.back());
    const double rmx = *std::max_element(rr.begin(), rr.end());
    const double rmax = rmx + 3 * kKJ * rmx + 1.0;
    int lo[3], hi[3];
    for (int a = 0; a < 3; ++a) {
      double mn = 1e300, mx = -1e300;
      for (const V3& q : A) mn = std::min(mn, q[static_cast<std::size_t>(a)]), mx = std::max(mx, q[static_cast<std::size_t>(a)]);
      lo[a] = std::max(0, static_cast<int>(std::floor((mn - rmax - f0[static_cast<std::size_t>(a)]) / s)));
      hi[a] = std::min(nn[a], static_cast<int>(std::ceil((mx + rmax - f0[static_cast<std::size_t>(a)]) / s)) + 1);
    }
    const std::size_t na = A.size();
    par(hi[2] - lo[2], [&](int kk) {
      const int k = lo[2] + kk;
      for (int j = lo[1]; j < hi[1]; ++j)
        for (int i = lo[0]; i < hi[0]; ++i) {
          const V3 X{G.x(i), G.y(j), G.z(k)};
          double dn = 1e300;
          for (const V3& q : A) dn = std::min(dn, norm(X - q));
          if (!(dn < rmax)) continue;
          double bn = 1e3, rbn = 0, ebn = 1e3;
          bool xbn = false;
          for (std::size_t q = 0; q + 1 < na; ++q) {
            const V3 ab = A[q + 1] - A[q];
            const double L2 = std::max(dot(ab, ab), 1e-12);
            const double tq = clip(dot(X - A[q], ab) / L2, 0.0, 1.0);
            const V3 cc = A[q] + ab * tq;
            const double rq = rr[q] + tq * (rr[q + 1] - rr[q]);
            const double dd = norm(X - cc) - rq;
            if (dd < bn) bn = dd, rbn = rq, ebn = dd + rq, xbn = q == 0 || q == na - 2;
          }
          const std::size_t c = G.at(i, j, k);
          const double d1 = D1[c], d2 = D2[c];
          if (bn < d1) {
            D2[c] = static_cast<float>(d1), R2[c] = R1[c], E2[c] = E1[c];
            D1[c] = static_cast<float>(bn), R1[c] = static_cast<float>(rbn), E1[c] = static_cast<float>(ebn), EXT[c] = xbn;
          } else if (bn < d2) {
            D2[c] = static_cast<float>(bn), R2[c] = static_cast<float>(rbn), E2[c] = static_cast<float>(ebn);
          }
        }
    });
  }
  // the joins' sizes: two tubes by the thinner one's radius, a tube into the rest by its own (smoothed over 5 cells)
  Field kj(N);
  {
    Field a(N);
    for (std::size_t c = 0; c < N; ++c) a[c] = R1[c] > 0 ? static_cast<float>(kKR * R1[c]) : 0.0f;
    // uniform_filter size 5, mode reflect, separable
    for (int ax = 0; ax < 3; ++ax) {
      Field b(N);
      par(G.nz, [&](int k) {
        for (int j = 0; j < G.ny; ++j)
          for (int i = 0; i < G.nx; ++i) {
            const int q = ax == 0 ? i : ax == 1 ? j : k, len = nn[ax];
            double acc = 0;
            for (int d = -2; d <= 2; ++d) {
              int t = q + d;
              while (t < 0 || t >= len) t = t < 0 ? -t - 1 : 2 * len - t - 1;
              acc += ax == 0 ? a[G.at(t, j, k)] : ax == 1 ? a[G.at(i, t, k)] : a[G.at(i, j, t)];
            }
            b[G.at(i, j, k)] = static_cast<float>(acc / 5.0);
          }
      });
      a.swap(b);
    }
    for (std::size_t c = 0; c < N; ++c) kj[c] = std::max(a[c], static_cast<float>(2 * s));
  }
  auto tube_cell = [&](std::size_t c) {
    const bool has2 = D2[c] < 1e2f;
    const double a = static_cast<double>(E1[c]) - R1[c];
    double t;
    if (has2) {
      const double b = static_cast<double>(E2[c]) - R2[c];
      const double k12 = kKJ * std::min(R1[c], R2[c]);
      t = smin(a, b, k12);
    } else {
      t = a;
    }
    t = std::max(t, -static_cast<double>(S.phiZ[c]));
    return EXT[c] ? std::max(t, static_cast<double>(p0[c])) : t;
  };
  auto final_cell = [&](std::size_t c, double cs) {
    const double wc = clip((S.dk[c] - kShiftOffMm) / (kShiftFullMm - kShiftOffMm), 0.0, 1.0);
    double g = smin(phi_rest[c] + cs * wc, tube_cell(c) + cs * wc, kj[c]);
    const double wDB = clip(-S.phiDB[c] / kBoxBlendMm, 0.0, 1.0);
    g = wDB * g + (1 - wDB) * p0[c];
    g = std::max(g, static_cast<double>(S.phiDB[c]));
    if (S.K[c]) return static_cast<double>(p0[c]);
    const double wk = clip(S.dk[c] / kKeptBlendMm, 0.0, 1.0);
    return wk * g + (1 - wk) * p0[c];
  };
  // SAME PRINTED GRAMS (RETRIM=shift): the tubes at full size, one even offset of the whole skin
  const double P0 = printed(p0, S);
  double lo = -1.5, hi = 2.5;
  for (int it = 0; it < 30; ++it) {
    const double mid = 0.5 * (lo + hi);
    // printed(final(1, mid)), the layers summed in order
    std::vector<double> pv(static_cast<std::size_t>(G.nz), 0.0), pw(static_cast<std::size_t>(G.nz), 0.0);
    par(G.nz, [&](int k) {
      double a = 0, b = 0;
      const std::size_t s0 = G.at(0, 0, k), e = s0 + static_cast<std::size_t>(G.nx) * G.ny;
      for (std::size_t c = s0; c < e; ++c) {
        const double p = final_cell(c, mid);
        a += clip(0.5 - p / s, 0.0, 1.0);
        b += clip(0.5 - (p + S.in.shell_mm) / s, 0.0, 1.0);
      }
      pv[static_cast<std::size_t>(k)] = a, pw[static_cast<std::size_t>(k)] = b;
    });
    double V = 0, W = 0;
    for (int k = 0; k < G.nz; ++k) V += pv[static_cast<std::size_t>(k)], W += pw[static_cast<std::size_t>(k)];
    V *= s * s * s, W *= s * s * s;
    if ((V - W) + S.in.infill * W > P0) lo = mid;
    else hi = mid;
  }
  const double cst = 0.5 * (lo + hi);
  Field phi(N);
  par(G.nz, [&](int k) {
    const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
    for (std::size_t c = b; c < e; ++c) phi[c] = static_cast<float>(final_cell(c, cst));
  });
  finish_pass(phi, p0, G, r);
  if (r) {
    r->shift_mm = cst;
    r->proxy_in = P0, r->proxy_target = P0, r->proxy_out = printed(phi, S);
    for (const Member& m : MEM) {
      char buf[256];
      std::snprintf(buf, sizeof buf, "member %.1f mm long, radius %.2f mm (middle median %.2f), even taper %+.4f mm/mm, from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f)",
                    m.length, m.r_mean, m.r_med, m.slope, m.A.front()[0], m.A.front()[1], m.A.front()[2], m.A.back()[0],
                    m.A.back()[1], m.A.back()[2]);
      r->member_lines.push_back(buf);
    }
    r->seconds = now_s() - t0;
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "[finish] tubes: %d members redrawn (%d not members), old member material %.2f cm3, skin moved %+.4f mm "
                  "to the printed proxy %.3f cm3; specks %d; pieces %d, sealed voids %d, windows %d (input %d); %.1f s",
                  r->members, r->not_members, r->old_member_cm3, cst, r->proxy_out / 1000, r->specks, r->topo_out.pieces,
                  r->topo_out.sealed_voids, r->topo_out.windows, r->topo_in.windows, r->seconds);
    std::fprintf(stderr, "%s\n", buf);
    r->log += std::string(buf) + "\n";
  }
  return phi;
}

}  // namespace fine
}  // namespace topopt
