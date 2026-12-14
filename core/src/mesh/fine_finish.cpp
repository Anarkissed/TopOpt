// fine_finish.cpp -- the finish's fine grid: distances, the mesher, topology, hygiene, the window guarantee and the
// exact zone (fine_finish.hpp; stage 7 step 12). The passes are in fine_finish_passes.cpp and fine_finish_tubes.cpp.
// Each function names the Python it ports (agent-scratch s7/finish/walls2/sm_lib.py and sm_zone2.py); its arithmetic
// is the Python's, in float maps with double sums.
#include "topopt/fine_finish.hpp"

#include "fine_finish_internal.hpp"
#include "topopt/mesh_distance.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>

namespace topopt {
namespace fine {

namespace {
int g_threads = 0;
}  // namespace

int nthreads() {
  if (g_threads > 0) return g_threads;
  const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
  return static_cast<int>(std::min(8u, hw));
}

void set_threads(int n) { g_threads = n; }

// ── The grid ─────────────────────────────────────────────────────────────────────────────────────────────────────

Grid grid_around(const TriangleMesh& file, const VoxelGrid& sg, const std::vector<char>* cover) {
  Vec3 lo{1e300, 1e300, 1e300}, hi{-1e300, -1e300, -1e300};
  for (const Vec3& v : file.vertices) {
    lo.x = std::min(lo.x, v.x), lo.y = std::min(lo.y, v.y), lo.z = std::min(lo.z, v.z);
    hi.x = std::max(hi.x, v.x), hi.y = std::max(hi.y, v.y), hi.z = std::max(hi.z, v.z);
  }
  if (cover && cover->size() == sg.voxel_count()) {
    const double hh = sg.spacing;
    for (std::size_t v = 0; v < cover->size(); ++v) {
      if (!(*cover)[v]) continue;
      const int i = static_cast<int>(v % static_cast<std::size_t>(sg.nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(sg.nx)) % static_cast<std::size_t>(sg.ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(sg.nx) * static_cast<std::size_t>(sg.ny)));
      const Vec3 a{sg.origin.x + i * hh, sg.origin.y + j * hh, sg.origin.z + k * hh};
      lo.x = std::min(lo.x, a.x), lo.y = std::min(lo.y, a.y), lo.z = std::min(lo.z, a.z);
      hi.x = std::max(hi.x, a.x + hh), hi.y = std::max(hi.y, a.y + hh), hi.z = std::max(hi.z, a.z + hh);
    }
  }
  Grid G;
  G.h = sg.spacing;
  G.s = G.h / kUp;
  G.co = sg.origin;
  G.cn[0] = sg.nx, G.cn[1] = sg.ny, G.cn[2] = sg.nz;
  const double l[3] = {lo.x, lo.y, lo.z}, u[3] = {hi.x, hi.y, hi.z}, c[3] = {sg.origin.x, sg.origin.y, sg.origin.z};
  int n[3];
  double o[3];
  for (int a = 0; a < 3; ++a) {
    const int a0 = static_cast<int>(std::floor((l[a] - c[a]) / G.h)) - 2;
    const int a1 = static_cast<int>(std::ceil((u[a] - c[a]) / G.h)) + 2;
    G.c0[a] = a0;
    n[a] = (a1 - a0) * kUp;
    o[a] = c[a] + (a0 * kUp + 0.5) * G.s;
  }
  G.nx = n[0], G.ny = n[1], G.nz = n[2];
  G.o = Vec3{o[0], o[1], o[2]};
  return G;
}

Mask up(const Grid& G, const std::vector<char>& coarse, bool fill) {
  Mask m(G.size(), 0);
  par(G.nz, [&](int k) {
    const int ck = G.c0[2] + k / kUp;
    for (int j = 0; j < G.ny; ++j) {
      const int cj = G.c0[1] + j / kUp;
      for (int i = 0; i < G.nx; ++i) {
        const int ci = G.c0[0] + i / kUp;
        char v = fill ? 1 : 0;
        if (ci >= 0 && cj >= 0 && ck >= 0 && ci < G.cn[0] && cj < G.cn[1] && ck < G.cn[2])
          v = coarse[(static_cast<std::size_t>(ck) * G.cn[1] + cj) * G.cn[0] + ci] ? 1 : 0;
        m[G.at(i, j, k)] = v;
      }
    }
  });
  return m;
}

// ── The exact Euclidean distance transform (Felzenszwalb & Huttenlocher 2012), with the nearest site ─────────────
namespace {

constexpr double kInf = 1e20;

// One line: d[q] = min_p (q - p)^2 + f[p]; arg[q] = the p. f = kInf: no site.
void dt1d(const double* f, int n, double* d, int* arg, int* v, double* z) {
  int k = -1;
  for (int q = 0; q < n; ++q) {
    if (f[q] >= kInf) continue;
    if (k < 0) {
      k = 0;
      v[0] = q;
      z[0] = -kInf;
      z[1] = kInf;
      continue;
    }
    double s;
    for (;;) {
      const int p = v[k];
      s = ((f[q] + double(q) * q) - (f[p] + double(p) * p)) / (2.0 * q - 2.0 * p);
      if (s <= z[k]) {
        --k;
        if (k < 0) break;
      } else {
        break;
      }
    }
    ++k;
    v[k] = q;
    z[k] = k == 0 ? -kInf : s;
    z[k + 1] = kInf;
  }
  if (k < 0) {
    for (int q = 0; q < n; ++q) d[q] = kInf, arg[q] = -1;
    return;
  }
  int j = 0;
  for (int q = 0; q < n; ++q) {
    while (z[j + 1] < q) ++j;
    const double t = q - v[j];
    d[q] = t * t + f[v[j]];
    arg[q] = v[j];
  }
}

// Squared distance (cells) from every cell to the nearest site; with `site` non-null also the nearest site's index.
void edt_sq(const Mask& is_site, const Grid& G, std::vector<float>& D, std::vector<int>* site) {
  const int nx = G.nx, ny = G.ny, nz = G.nz;
  D.assign(G.size(), static_cast<float>(kInf));
  if (site) site->assign(G.size(), -1);
  const int nmax = std::max(nx, std::max(ny, nz));
  // x
  par(nz, [&](int k) {
    std::vector<double> f(nmax), d(nmax), z(nmax + 1);
    std::vector<int> a(nmax), v(nmax);
    for (int j = 0; j < ny; ++j) {
      const std::size_t b = G.at(0, j, k);
      for (int i = 0; i < nx; ++i) f[i] = is_site[b + i] ? 0.0 : kInf;
      dt1d(f.data(), nx, d.data(), a.data(), v.data(), z.data());
      for (int i = 0; i < nx; ++i) {
        D[b + i] = static_cast<float>(d[i]);
        if (site) (*site)[b + i] = a[i] < 0 ? -1 : static_cast<int>(b + a[i]);
      }
    }
  });
  // y
  par(nz, [&](int k) {
    std::vector<double> f(nmax), d(nmax), z(nmax + 1);
    std::vector<int> a(nmax), v(nmax), s0(nmax);
    for (int i = 0; i < nx; ++i) {
      for (int j = 0; j < ny; ++j) {
        const std::size_t c = G.at(i, j, k);
        f[j] = D[c] >= static_cast<float>(kInf) ? kInf : D[c];
        if (site) s0[j] = (*site)[c];
      }
      dt1d(f.data(), ny, d.data(), a.data(), v.data(), z.data());
      for (int j = 0; j < ny; ++j) {
        const std::size_t c = G.at(i, j, k);
        D[c] = static_cast<float>(std::min(d[j], kInf));
        if (site) (*site)[c] = a[j] < 0 ? -1 : s0[a[j]];
      }
    }
  });
  // z
  par(ny, [&](int j) {
    std::vector<double> f(nmax), d(nmax), z(nmax + 1);
    std::vector<int> a(nmax), v(nmax), s0(nmax);
    for (int i = 0; i < nx; ++i) {
      for (int k = 0; k < nz; ++k) {
        const std::size_t c = G.at(i, j, k);
        f[k] = D[c] >= static_cast<float>(kInf) ? kInf : D[c];
        if (site) s0[k] = (*site)[c];
      }
      dt1d(f.data(), nz, d.data(), a.data(), v.data(), z.data());
      for (int k = 0; k < nz; ++k) {
        const std::size_t c = G.at(i, j, k);
        D[c] = static_cast<float>(std::min(d[k], kInf));
        if (site) (*site)[c] = a[k] < 0 ? -1 : s0[a[k]];
      }
    }
  });
}

}  // namespace

std::vector<float> edt(const Mask& m, const Grid& G) {
  Mask sites(m.size());
  for (std::size_t c = 0; c < m.size(); ++c) sites[c] = m[c] ? 0 : 1;
  std::vector<float> D;
  edt_sq(sites, G, D, nullptr);
  par(G.nz, [&](int k) {
    const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
    for (std::size_t c = b; c < e; ++c) D[c] = D[c] >= 1e19f ? 1e6f : std::sqrt(D[c]);
  });
  return D;
}

Field mask_sdf(const Mask& m, const Grid& G) {
  Mask notm(m.size());
  for (std::size_t c = 0; c < m.size(); ++c) notm[c] = m[c] ? 0 : 1;
  const std::vector<float> out = edt(notm, G), in = edt(m, G);
  Field f(G.size());
  const float s = static_cast<float>(G.s);
  par(G.nz, [&](int k) {
    const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
    for (std::size_t c = b; c < e; ++c) f[c] = (out[c] - in[c]) * s + (m[c] ? 0.5f * s : -0.5f * s);
  });
  return f;
}

// ── The exact signed distance of a mesh ──────────────────────────────────────────────────────────────────────────
namespace {

// The closest point of triangle abc to p (Ericson, Real-Time Collision Detection, 5.1.5).
Vec3 closest_on_triangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
  auto sub = [](const Vec3& u, const Vec3& v) { return Vec3{u.x - v.x, u.y - v.y, u.z - v.z}; };
  auto dot = [](const Vec3& u, const Vec3& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
  auto mad = [](const Vec3& u, const Vec3& v, double t) { return Vec3{u.x + v.x * t, u.y + v.y * t, u.z + v.z * t}; };
  const Vec3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
  const double d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0.0 && d2 <= 0.0) return a;
  const Vec3 bp = sub(p, b);
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0.0 && d4 <= d3) return b;
  const double vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return mad(a, ab, d1 / (d1 - d3));
  const Vec3 cp = sub(p, c);
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0.0 && d5 <= d6) return c;
  const double vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return mad(a, ac, d2 / (d2 - d6));
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
    return mad(b, sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6)));
  const double den = 1.0 / (va + vb + vc);
  const double v = vb * den, w = vc * den;
  return Vec3{a.x + ab.x * v + ac.x * w, a.y + ab.y * v + ac.y * w, a.z + ab.z * v + ac.z * w};
}

}  // namespace

// THE FINISH'S MEMORY DIET (12-11): every per-cell scratch freed once its last reader is done, and ONE MeshDistance
// for every thread (unsigned only; each thread its own visit stamps): the same numbers, cell by cell.
Field mesh_sdf(const TriangleMesh& m, const Grid& G) {
  const std::size_t N = G.size();
  // Inside: the engine's own +Z winding rule at every cell centre (voxelize_onto_grid reads the grid's size, corner
  // and spacing only: no tags of its own).
  VoxelGrid vg;
  vg.nx = G.nx, vg.ny = G.ny, vg.nz = G.nz;
  vg.spacing = G.s;
  vg.origin = Vec3{G.o.x - 0.5 * G.s, G.o.y - 0.5 * G.s, G.o.z - 0.5 * G.s};
  Mask inside(N, 0);
  if (!m.triangles.empty()) {
    const VoxelGrid occ = voxelize_onto_grid(m, vg);
    for (std::size_t c = 0; c < N; ++c) inside[c] = occ.tags[c] != VoxelTag::Empty ? 1 : 0;
  }
  // The band: every cell within 2 cells of a triangle's box gets the exact distance to it; the nearest triangle wins
  // (ties: the lower index). A cell within 2 cells of the surface has its exact distance.
  const double band = 2.0 * G.s;
  std::vector<float> d2(N, std::numeric_limits<float>::infinity());
  std::vector<float> cpx(N), cpy(N), cpz(N);
  std::vector<int> best(N, -1);
  std::vector<std::vector<int>> by_layer(static_cast<std::size_t>(G.nz));
  struct Box { int i0, i1, j0, j1, k0, k1; };
  std::vector<Box> boxes(m.triangles.size());
  for (std::size_t t = 0; t < m.triangles.size(); ++t) {
    const Vec3& a = m.vertices[m.triangles[t][0]];
    const Vec3& b = m.vertices[m.triangles[t][1]];
    const Vec3& c = m.vertices[m.triangles[t][2]];
    const double lo[3] = {std::min({a.x, b.x, c.x}) - band, std::min({a.y, b.y, c.y}) - band,
                          std::min({a.z, b.z, c.z}) - band};
    const double hi[3] = {std::max({a.x, b.x, c.x}) + band, std::max({a.y, b.y, c.y}) + band,
                          std::max({a.z, b.z, c.z}) + band};
    const double o[3] = {G.o.x, G.o.y, G.o.z};
    const int n[3] = {G.nx, G.ny, G.nz};
    int r0[3], r1[3];
    for (int ax = 0; ax < 3; ++ax) {
      r0[ax] = std::max(0, static_cast<int>(std::ceil((lo[ax] - o[ax]) / G.s)));
      r1[ax] = std::min(n[ax] - 1, static_cast<int>(std::floor((hi[ax] - o[ax]) / G.s)));
    }
    boxes[t] = Box{r0[0], r1[0], r0[1], r1[1], r0[2], r1[2]};
    for (int k = r0[2]; k <= r1[2]; ++k) by_layer[static_cast<std::size_t>(k)].push_back(static_cast<int>(t));
  }
  par(G.nz, [&](int k) {
    for (int t : by_layer[static_cast<std::size_t>(k)]) {
      const Box& bx = boxes[static_cast<std::size_t>(t)];
      const Vec3& a = m.vertices[m.triangles[t][0]];
      const Vec3& b = m.vertices[m.triangles[t][1]];
      const Vec3& c = m.vertices[m.triangles[t][2]];
      for (int j = bx.j0; j <= bx.j1; ++j)
        for (int i = bx.i0; i <= bx.i1; ++i) {
          const Vec3 p{G.x(i), G.y(j), G.z(k)};
          const Vec3 q = closest_on_triangle(p, a, b, c);
          const double dd = (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z);
          const std::size_t cc = G.at(i, j, k);
          const float df = static_cast<float>(dd);
          if (df < d2[cc] || (df == d2[cc] && t < best[cc])) {
            d2[cc] = df;
            best[cc] = t;
            cpx[cc] = static_cast<float>(q.x), cpy[cc] = static_cast<float>(q.y), cpz[cc] = static_cast<float>(q.z);
          }
        }
    }
  });
  drop(best), drop(boxes), drop(by_layer);
  Mask site(N, 0);
  const float band2 = static_cast<float>(band * band);
  for (std::size_t c = 0; c < N; ++c) site[c] = d2[c] <= band2 ? 1 : 0;
  std::vector<float> D;
  std::vector<int> near;
  edt_sq(site, G, D, &near);
  drop(D);  // only the nearest site is read
  Field f(N);
  par(G.nz, [&](int k) {
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const std::size_t c = G.at(i, j, k);
        double d;
        if (site[c]) {
          d = std::sqrt(static_cast<double>(d2[c]));
        } else if (near[c] >= 0) {
          const std::size_t q = static_cast<std::size_t>(near[c]);
          const double dx = G.x(i) - cpx[q], dy = G.y(j) - cpy[q], dz = G.z(k) - cpz[q];
          d = std::sqrt(dx * dx + dy * dy + dz * dz);
        } else {
          d = 1e3;
        }
        f[c] = static_cast<float>(inside[c] ? -d : d);
      }
  });
  drop(d2), drop(cpx), drop(cpy), drop(cpz), drop(near);
  // Inside, beyond the band: the EXACT distance (MeshDistance), as the Python's open3d query gives it. The closest
  // point carried from the band is off by up to half a millimetre where two skins are about equally near, and that
  // is the ridge of the inside distance the tube re-skin's member finder reads.
  // STAGE 7 STEP 12 FIX: outside too, as far as the even shift reaches (kShiftSearchCells, and the band for the carried
  // distance's own error). Carried from the band, the outside distance is a patchwork of the nearest cells' closest
  // points, and a skin the shift sets a millimetre or more out (the stand's cut: -1.9 mm) drew that patchwork as fine
  // diagonal ridges, a wood grain.
  if (!m.triangles.empty()) {
    const float reach = static_cast<float>(kShiftSearchCells * G.s + band);
    std::vector<std::size_t> far;
    for (std::size_t c = 0; c < N; ++c)
      if (!site[c] && (inside[c] || f[c] <= reach)) far.push_back(c);
    drop(site);
    const int nt = std::max(1, std::min(nthreads(), static_cast<int>(far.size() / 4096) + 1));
    if (!far.empty()) {
      const MeshDistance md(m, 0.0, true);  // one for every thread, only read; each thread its own visit stamps
      par(nt, [&](int t) {
        MeshDistance::Stamps st = md.stamps();
        for (std::size_t q = static_cast<std::size_t>(t); q < far.size(); q += static_cast<std::size_t>(nt)) {
          const std::size_t c = far[q];
          const int i = static_cast<int>(c % static_cast<std::size_t>(G.nx));
          const int j = static_cast<int>((c / static_cast<std::size_t>(G.nx)) % static_cast<std::size_t>(G.ny));
          const int k = static_cast<int>(c / (static_cast<std::size_t>(G.nx) * static_cast<std::size_t>(G.ny)));
          const float d = static_cast<float>(md.unsigned_distance(Vec3{G.x(i), G.y(j), G.z(k)}, st));
          f[c] = inside[c] ? -d : d;
        }
      });
    }
  }
  return f;
}

// ── Gaussian, sampling, volume ───────────────────────────────────────────────────────────────────────────────────
namespace {

// scipy.ndimage._gaussian_kernel1d (truncate 4): k[x + r] for x in [-r, r].
std::vector<double> gauss_kernel(double sigma, int order, int* radius) {
  const int r = gaussian_reach(sigma);
  *radius = r;
  std::vector<double> k(static_cast<std::size_t>(2 * r + 1));
  const double s2 = sigma * sigma;
  double sum = 0.0;
  for (int x = -r; x <= r; ++x) sum += (k[x + r] = std::exp(-0.5 / s2 * x * x));
  for (int x = -r; x <= r; ++x) {
    double q = 1.0;
    if (order == 1) q = -x / s2;
    if (order == 2) q = -1.0 / s2 + double(x) * x / (s2 * s2);
    k[x + r] = q * k[x + r] / sum;
  }
  return k;
}

// One axis: out[i] = sum_x k(x) in[clamp(i - x)] (a convolution, scipy's correlate with the kernel reversed).
void conv_axis(const Field& in, Field& out, const Grid& G, int axis, const std::vector<double>& kern, int r) {
  const int n[3] = {G.nx, G.ny, G.nz};
  const int len = n[axis];
  const std::size_t stride = axis == 0 ? 1 : axis == 1 ? static_cast<std::size_t>(G.nx)
                                                       : static_cast<std::size_t>(G.nx) * G.ny;
  // Parallel over the outer index of the two other axes.
  const int outer = axis == 2 ? G.ny : G.nz;
  par(outer, [&](int t) {
    std::vector<double> line(static_cast<std::size_t>(len));
    const int inner = axis == 0 ? G.ny : G.nx;
    for (int u = 0; u < inner; ++u) {
      std::size_t base;
      if (axis == 0) base = G.at(0, u, t);
      else if (axis == 1) base = G.at(u, 0, t);
      else base = G.at(u, t, 0);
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
}

}  // namespace

int gaussian_reach(double sigma) { return static_cast<int>(4.0 * sigma + 0.5); }

Field gaussian(const Field& f, const Grid& G, double sigma, int ox, int oy, int oz) {
  // scipy applies the axes in array order: z (axis 0), y, x.
  Field a = f, b(f.size());
  int r;
  std::vector<double> kz = gauss_kernel(sigma, oz, &r);
  conv_axis(a, b, G, 2, kz, r);
  std::vector<double> ky = gauss_kernel(sigma, oy, &r);
  conv_axis(b, a, G, 1, ky, r);
  std::vector<double> kx = gauss_kernel(sigma, ox, &r);
  conv_axis(a, b, G, 0, kx, r);
  return b;
}

Field open_solid(const Field& phi, const Grid& G, int cells) {
  if (cells <= 1) return phi;
  const int w = cells - 1;
  // one axis: out = the largest (erode) or smallest (dilate) of `in` over the offsets [lo, hi] along `axis`, the
  // grid's edge repeated past it
  auto pass = [&G](const Field& in, Field& out, int axis, int lo, int hi, bool take_max) {
    const int n[3] = {G.nx, G.ny, G.nz};
    const int len = n[axis];
    const std::size_t stride = axis == 0 ? 1 : axis == 1 ? static_cast<std::size_t>(G.nx)
                                                         : static_cast<std::size_t>(G.nx) * G.ny;
    const int outer = axis == 2 ? G.ny : G.nz;
    par(outer, [&](int t) {
      const int inner = axis == 0 ? G.ny : G.nx;
      for (int u = 0; u < inner; ++u) {
        std::size_t base;
        if (axis == 0) base = G.at(0, u, t);
        else if (axis == 1) base = G.at(u, 0, t);
        else base = G.at(u, t, 0);
        for (int q = 0; q < len; ++q) {
          float v = in[base + static_cast<std::size_t>(q) * stride];
          for (int x = lo; x <= hi; ++x) {
            int qq = q + x;
            qq = qq < 0 ? 0 : (qq >= len ? len - 1 : qq);
            const float o = in[base + static_cast<std::size_t>(qq) * stride];
            v = take_max ? std::max(v, o) : std::min(v, o);
          }
          out[base + static_cast<std::size_t>(q) * stride] = v;
        }
      }
    });
  };
  Field a = phi, b(phi.size());
  for (int axis = 0; axis < 3; ++axis) pass(a, b, axis, 0, w, true), a.swap(b);    // the solid eroded by the box
  for (int axis = 0; axis < 3; ++axis) pass(a, b, axis, -w, 0, false), a.swap(b);  // and dilated by it mirrored
  return a;
}

// ── The hold's weight, in the anchors' tiles (STAGE 7 STEP 12B, its memory) ───────────────────────────────────────
namespace {

// The cells [lo, hi) of tile t along an axis of n cells.
void tile_range(int t, int n, int* lo, int* hi) {
  *lo = t * kHoldTile;
  *hi = std::min(n, *lo + kHoldTile);
}

// One weight, exactly as the whole-grid map had it (d: the distance in cells to the nearest anchor cell).
float hold_w(double d, const Grid& G) {
  const double t = (d * G.s - kHoldFullCubes * G.h) / (kHoldRampCubes * G.h);
  return static_cast<float>(t <= 0.0 ? 0.0 : t >= 1.0 ? 1.0 : t);
}

HoldWeight hold_tiles(const Grid& G) {
  HoldWeight W;
  W.tn[0] = (G.nx + kHoldTile - 1) / kHoldTile;
  W.tn[1] = (G.ny + kHoldTile - 1) / kHoldTile;
  W.tn[2] = (G.nz + kHoldTile - 1) / kHoldTile;
  W.slot.assign(static_cast<std::size_t>(W.tn[0]) * W.tn[1] * W.tn[2], -1);
  return W;
}

}  // namespace

HoldWeight hold_weight(const Grid& G, const std::vector<char>& fixture_c) {
  HoldWeight W = hold_tiles(G);
  const std::size_t n = static_cast<std::size_t>(G.cn[0]) * G.cn[1] * G.cn[2];
  if (fixture_c.size() != n || G.size() == 0) return W;
  // a weight under 1 lies within (kHoldFullCubes + kHoldRampCubes) solve cubes of an anchor cell: `reach` cells, one
  // to spare. A tile's distances come from its box `reach` cells wider (the grid's edge where that is nearer): an
  // anchor cell within reach of one of its cells is in that box, so every weight under 1 reads the whole grid's
  // distance, and a cell with no anchor in reach reads 1 either way.
  const int reach = static_cast<int>(std::ceil((kHoldFullCubes + kHoldRampCubes) * G.h / G.s)) + 1;
  auto anchor = [&](int i, int j, int k) {  // up(G, fixture_c, false) at one cell
    const int ci = G.c0[0] + i / kUp, cj = G.c0[1] + j / kUp, ck = G.c0[2] + k / kUp;
    if (ci < 0 || cj < 0 || ck < 0 || ci >= G.cn[0] || cj >= G.cn[1] || ck >= G.cn[2]) return false;
    return fixture_c[(static_cast<std::size_t>(ck) * G.cn[1] + cj) * G.cn[0] + ci] != 0;
  };
  // the tiles an anchor cell is within reach of: every anchor cube's cells on the grid, `reach` wider
  std::vector<char> near(W.slot.size(), 0);
  const int N[3] = {G.nx, G.ny, G.nz};
  for (int ck = 0; ck < G.cn[2]; ++ck)
    for (int cj = 0; cj < G.cn[1]; ++cj)
      for (int ci = 0; ci < G.cn[0]; ++ci) {
        if (!fixture_c[(static_cast<std::size_t>(ck) * G.cn[1] + cj) * G.cn[0] + ci]) continue;
        const int c[3] = {ci, cj, ck};
        int t0[3], t1[3];
        bool on = true;
        for (int a = 0; a < 3; ++a) {
          const int lo = std::max(0, (c[a] - G.c0[a]) * kUp), hi = std::min(N[a], (c[a] - G.c0[a] + 1) * kUp);
          if (lo >= hi) on = false;
          t0[a] = std::max(0, lo - reach) / kHoldTile;
          t1[a] = std::min(N[a] - 1, hi - 1 + reach) / kHoldTile;
        }
        if (!on) continue;
        for (int tk = t0[2]; tk <= t1[2]; ++tk)
          for (int tj = t0[1]; tj <= t1[1]; ++tj)
            for (int ti = t0[0]; ti <= t1[0]; ++ti)
              near[(static_cast<std::size_t>(tk) * W.tn[1] + tj) * W.tn[0] + ti] = 1;
      }
  for (int tk = 0; tk < W.tn[2]; ++tk)
    for (int tj = 0; tj < W.tn[1]; ++tj)
      for (int ti = 0; ti < W.tn[0]; ++ti) {
        const std::size_t t = (static_cast<std::size_t>(tk) * W.tn[1] + tj) * W.tn[0] + ti;
        if (!near[t]) continue;
        int lo[3], hi[3], blo[3], bhi[3];
        tile_range(ti, G.nx, &lo[0], &hi[0]), tile_range(tj, G.ny, &lo[1], &hi[1]), tile_range(tk, G.nz, &lo[2], &hi[2]);
        for (int a = 0; a < 3; ++a) blo[a] = std::max(0, lo[a] - reach), bhi[a] = std::min(N[a], hi[a] + reach);
        Grid B = G;
        B.nx = bhi[0] - blo[0], B.ny = bhi[1] - blo[1], B.nz = bhi[2] - blo[2];
        B.o = Vec3{G.x(blo[0]), G.y(blo[1]), G.z(blo[2])};
        Mask notAL(B.size());
        bool any = false;
        for (int k = 0; k < B.nz; ++k)
          for (int j = 0; j < B.ny; ++j)
            for (int i = 0; i < B.nx; ++i) {
              const bool al = anchor(blo[0] + i, blo[1] + j, blo[2] + k);
              notAL[B.at(i, j, k)] = al ? 0 : 1;
              any = any || al;
            }
        if (!any) continue;
        const std::vector<float> d = edt(notAL, B);
        std::vector<float> tw;
        tw.reserve(static_cast<std::size_t>(hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]));
        bool under = false;
        for (int k = lo[2]; k < hi[2]; ++k)
          for (int j = lo[1]; j < hi[1]; ++j)
            for (int i = lo[0]; i < hi[0]; ++i) {
              const float w = hold_w(d[B.at(i - blo[0], j - blo[1], k - blo[2])], G);
              tw.push_back(w);
              under = under || w < 1.0f;
            }
        if (!under) continue;
        W.slot[t] = static_cast<int>(W.w.size());
        W.w.insert(W.w.end(), tw.begin(), tw.end());
      }
  return W;
}

HoldWeight hold_weight_from(const Grid& G, const std::vector<float>& w) {
  HoldWeight W = hold_tiles(G);
  if (w.size() != G.size()) return W;
  for (int tk = 0; tk < W.tn[2]; ++tk)
    for (int tj = 0; tj < W.tn[1]; ++tj)
      for (int ti = 0; ti < W.tn[0]; ++ti) {
        int lo[3], hi[3];
        tile_range(ti, G.nx, &lo[0], &hi[0]), tile_range(tj, G.ny, &lo[1], &hi[1]), tile_range(tk, G.nz, &lo[2], &hi[2]);
        bool under = false;
        for (int k = lo[2]; k < hi[2] && !under; ++k)
          for (int j = lo[1]; j < hi[1] && !under; ++j)
            for (int i = lo[0]; i < hi[0] && !under; ++i) under = w[G.at(i, j, k)] < 1.0f;
        if (!under) continue;
        W.slot[(static_cast<std::size_t>(tk) * W.tn[1] + tj) * W.tn[0] + ti] = static_cast<int>(W.w.size());
        for (int k = lo[2]; k < hi[2]; ++k)
          for (int j = lo[1]; j < hi[1]; ++j)
            for (int i = lo[0]; i < hi[0]; ++i) W.w.push_back(w[G.at(i, j, k)]);
      }
  return W;
}

double sample(const Field& f, const Grid& G, double fi, double fj, double fk) {
  fi = std::min(std::max(fi, 0.0), G.nx - 1.0);
  fj = std::min(std::max(fj, 0.0), G.ny - 1.0);
  fk = std::min(std::max(fk, 0.0), G.nz - 1.0);
  const int i = std::min(static_cast<int>(fi), G.nx - 2 < 0 ? 0 : G.nx - 2);
  const int j = std::min(static_cast<int>(fj), G.ny - 2 < 0 ? 0 : G.ny - 2);
  const int k = std::min(static_cast<int>(fk), G.nz - 2 < 0 ? 0 : G.nz - 2);
  const double tx = fi - i, ty = fj - j, tz = fk - k;
  auto v = [&](int a, int b, int c) { return static_cast<double>(f[G.at(i + a, j + b, k + c)]); };
  const double c00 = v(0, 0, 0) * (1 - tx) + v(1, 0, 0) * tx, c10 = v(0, 1, 0) * (1 - tx) + v(1, 1, 0) * tx;
  const double c01 = v(0, 0, 1) * (1 - tx) + v(1, 0, 1) * tx, c11 = v(0, 1, 1) * (1 - tx) + v(1, 1, 1) * tx;
  return ((c00 * (1 - ty) + c10 * ty) * (1 - tz)) + ((c01 * (1 - ty) + c11 * ty) * tz);
}

double volume(const Field& phi, const Grid& G) {
  std::vector<double> part(static_cast<std::size_t>(G.nz), 0.0);
  const double is = 1.0 / G.s;
  par(G.nz, [&](int k) {
    double acc = 0.0;
    const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
    for (std::size_t c = b; c < e; ++c) {
      const double v = 0.5 - phi[c] * is;
      acc += v <= 0.0 ? 0.0 : (v >= 1.0 ? 1.0 : v);
    }
    part[static_cast<std::size_t>(k)] = acc;
  });
  double s = 0.0;
  for (double v : part) s += v;
  return s * G.s * G.s * G.s;
}

// ── The mesher (sm_lib.mesh): marching tetrahedra on the Kuhn split, the grid padded by one outside cell ──────────
TriangleMesh mesh_tets(const Field& phi, const Grid& G) {
  const int px = G.nx + 2, py = G.ny + 2, pz = G.nz + 2;
  const float out_v = static_cast<float>(G.s);
  auto q = [&](int x, int y, int z) -> float {
    if (x <= 0 || y <= 0 || z <= 0 || x > G.nx || y > G.ny || z > G.nz) return out_v;
    return phi[G.at(x - 1, y - 1, z - 1)];
  };
  // The seven edge directions from a point (each 0 or 1 per axis, x y z).
  static const int D[7][3] = {{1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}};
  auto dir_of = [](int dx, int dy, int dz) {
    for (int t = 0; t < 7; ++t)
      if (D[t][0] == dx && D[t][1] == dy && D[t][2] == dz) return t;
    return -1;
  };
  // Pass 1: every edge the surface crosses gets a vertex; keys come out sorted (layer by layer, in index order).
  std::vector<std::vector<std::uint64_t>> keys(static_cast<std::size_t>(pz));
  std::vector<std::vector<Vec3>> pos(static_cast<std::size_t>(pz));
  par(pz, [&](int z) {
    auto& K = keys[static_cast<std::size_t>(z)];
    auto& P = pos[static_cast<std::size_t>(z)];
    for (int y = 0; y < py; ++y)
      for (int x = 0; x < px; ++x) {
        const float va = q(x, y, z);
        for (int t = 0; t < 7; ++t) {
          const int bx = x + D[t][0], by = y + D[t][1], bz = z + D[t][2];
          if (bx >= px || by >= py || bz >= pz) continue;
          const float vb = q(bx, by, bz);
          if ((va < 0) == (vb < 0)) continue;
          double tt = static_cast<double>(va) / (std::fabs(va - vb) > 1e-12 ? static_cast<double>(va - vb) : 1e-12);
          tt = std::min(std::max(tt, 1e-3), 1.0 - 1e-3);
          const double gx = x + tt * D[t][0], gy = y + tt * D[t][1], gz = z + tt * D[t][2];
          K.push_back(((static_cast<std::uint64_t>(z) * py + y) * px + x) * 8 + t);
          P.push_back(Vec3{G.o.x + (gx - 1) * G.s, G.o.y + (gy - 1) * G.s, G.o.z + (gz - 1) * G.s});
        }
      }
  });
  TriangleMesh M;
  std::vector<std::uint64_t> all;
  std::vector<std::size_t> first(static_cast<std::size_t>(pz) + 1, 0);
  for (int z = 0; z < pz; ++z) first[static_cast<std::size_t>(z) + 1] = first[static_cast<std::size_t>(z)] + keys[z].size();
  all.reserve(first.back());
  M.vertices.reserve(first.back());
  for (int z = 0; z < pz; ++z) {
    all.insert(all.end(), keys[z].begin(), keys[z].end());
    M.vertices.insert(M.vertices.end(), pos[z].begin(), pos[z].end());
    std::vector<std::uint64_t>().swap(keys[z]);
    std::vector<Vec3>().swap(pos[z]);
  }
  auto vid = [&](int ax, int ay, int az, int bx, int by, int bz) -> int {
    // the lower point and the direction
    const int lx = std::min(ax, bx), ly = std::min(ay, by), lz = std::min(az, bz);
    const int t = dir_of(std::abs(bx - ax), std::abs(by - ay), std::abs(bz - az));
    const std::uint64_t key = ((static_cast<std::uint64_t>(lz) * py + ly) * px + lx) * 8 + t;
    const auto it = std::lower_bound(all.begin(), all.end(), key);
    return static_cast<int>(it - all.begin());
  };
  static const int CORN[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
  static const int TETS[6][4] = {{0, 1, 2, 6}, {0, 2, 3, 6}, {0, 3, 7, 6}, {0, 7, 4, 6}, {0, 4, 5, 6}, {0, 5, 1, 6}};
  std::vector<std::vector<std::array<int, 3>>> tris(static_cast<std::size_t>(pz));
  par(pz - 1, [&](int z) {
    auto& T = tris[static_cast<std::size_t>(z)];
    for (int y = 0; y < py - 1; ++y)
      for (int x = 0; x < px - 1; ++x) {
        float v8[8];
        bool any_in = false, any_out = false;
        for (int c = 0; c < 8; ++c) {
          v8[c] = q(x + CORN[c][0], y + CORN[c][1], z + CORN[c][2]);
          (v8[c] < 0 ? any_in : any_out) = true;
        }
        if (!any_in || !any_out) continue;
        for (const auto& tet : TETS) {
          bool ins[4];
          int n_in = 0;
          for (int a = 0; a < 4; ++a) n_in += (ins[a] = v8[tet[a]] < 0) ? 1 : 0;
          if (n_in == 0 || n_in == 4) continue;
          auto P = [&](int a) { return std::array<int, 3>{x + CORN[tet[a]][0], y + CORN[tet[a]][1], z + CORN[tet[a]][2]}; };
          auto ev = [&](int a, int b) {
            const auto pa = P(a), pb = P(b);
            return vid(pa[0], pa[1], pa[2], pb[0], pb[1], pb[2]);
          };
          auto gp = [&](int a) {
            const auto pa = P(a);
            return Vec3{G.o.x + (pa[0] - 1) * G.s, G.o.y + (pa[1] - 1) * G.s, G.o.z + (pa[2] - 1) * G.s};
          };
          auto orient = [&](std::array<int, 3> t3, const Vec3& toward_out_from) {
            // normal must point away from `toward_out_from` (an inside point) -- or toward an outside point, below
            const Vec3& A = M.vertices[t3[0]];
            const Vec3& B = M.vertices[t3[1]];
            const Vec3& C = M.vertices[t3[2]];
            const double ux = B.x - A.x, uy = B.y - A.y, uz = B.z - A.z;
            const double wx = C.x - A.x, wy = C.y - A.y, wz = C.z - A.z;
            const double nx_ = uy * wz - uz * wy, ny_ = uz * wx - ux * wz, nz_ = ux * wy - uy * wx;
            const double mx = (A.x + B.x + C.x) / 3.0 - toward_out_from.x, my = (A.y + B.y + C.y) / 3.0 - toward_out_from.y,
                         mz = (A.z + B.z + C.z) / 3.0 - toward_out_from.z;
            if (nx_ * mx + ny_ * my + nz_ * mz < 0) std::swap(t3[1], t3[2]);
            return t3;
          };
          if (n_in == 1 || n_in == 3) {
            const bool lone_in = n_in == 1;
            int lone = 0;
            for (int a = 0; a < 4; ++a)
              if (ins[a] == lone_in) lone = a;
            int o3[3], m = 0;
            for (int a = 0; a < 4; ++a)
              if (a != lone) o3[m++] = a;
            std::array<int, 3> t3{ev(lone, o3[0]), ev(lone, o3[1]), ev(lone, o3[2])};
            const Vec3 lp = gp(lone);
            if (lone_in) {
              T.push_back(orient(t3, lp));
            } else {
              // away = -(centroid - lp): the normal points toward the lone outside point
              const Vec3& A = M.vertices[t3[0]];
              const Vec3& B = M.vertices[t3[1]];
              const Vec3& C = M.vertices[t3[2]];
              const Vec3 cen{(A.x + B.x + C.x) / 3.0, (A.y + B.y + C.y) / 3.0, (A.z + B.z + C.z) / 3.0};
              const Vec3 mirror{2 * cen.x - lp.x, 2 * cen.y - lp.y, 2 * cen.z - lp.z};
              T.push_back(orient(t3, mirror));
            }
          } else {
            int a0 = -1, a1 = -1, b0 = -1, b1 = -1;
            for (int a = 0; a < 4; ++a) {
              if (ins[a]) (a0 < 0 ? a0 : a1) = a;
              else (b0 < 0 ? b0 : b1) = a;
            }
            const int p00 = ev(a0, b0), p01 = ev(a0, b1), p11 = ev(a1, b1), p10 = ev(a1, b0);
            const Vec3 A0 = gp(a0), A1 = gp(a1);
            const Vec3 inc{0.5 * (A0.x + A1.x), 0.5 * (A0.y + A1.y), 0.5 * (A0.z + A1.z)};
            T.push_back(orient({p00, p01, p11}, inc));
            T.push_back(orient({p00, p11, p10}, inc));
          }
        }
      }
  });
  std::size_t nt = 0;
  for (const auto& t : tris) nt += t.size();
  M.triangles.reserve(nt);
  for (auto& t : tris) {
    M.triangles.insert(M.triangles.end(), t.begin(), t.end());
    std::vector<std::array<int, 3>>().swap(t);
  }
  return M;
}

// ── The mesher's neighbours and the topology ────────────────────────────────────────────────────────────────────
namespace {

// The 14 Kuhn neighbours: every offset 0/1 per axis (not all 0), and its negative.
struct Kuhn {
  int d[14][3];
  Kuhn() {
    int m = 0;
    for (int a = 0; a < 2; ++a)
      for (int b = 0; b < 2; ++b)
        for (int c = 0; c < 2; ++c) {
          if (!a && !b && !c) continue;
          d[m][0] = c, d[m][1] = b, d[m][2] = a, ++m;
          d[m][0] = -c, d[m][1] = -b, d[m][2] = -a, ++m;
        }
  }
};
const Kuhn kKuhn;

}  // namespace

std::vector<int> label_kuhn(const Mask& m, int nx, int ny, int nz, int* count) {
  const std::size_t N = static_cast<std::size_t>(nx) * ny * nz;
  std::vector<int> lab(N, 0);
  int n = 0;
  std::vector<std::size_t> st;
  for (std::size_t s0 = 0; s0 < N; ++s0) {
    if (!m[s0] || lab[s0]) continue;
    ++n;
    lab[s0] = n;
    st.assign(1, s0);
    while (!st.empty()) {
      const std::size_t v = st.back();
      st.pop_back();
      const int i = static_cast<int>(v % nx), j = static_cast<int>((v / nx) % ny), k = static_cast<int>(v / (static_cast<std::size_t>(nx) * ny));
      for (const auto& o : kKuhn.d) {
        const int a = i + o[0], b = j + o[1], c = k + o[2];
        if (a < 0 || b < 0 || c < 0 || a >= nx || b >= ny || c >= nz) continue;
        const std::size_t w = (static_cast<std::size_t>(c) * ny + b) * nx + a;
        if (m[w] && !lab[w]) {
          lab[w] = n;
          st.push_back(w);
        }
      }
    }
  }
  if (count) *count = n;
  return lab;
}

Topo topo(const Mask& I, int nx, int ny, int nz) {
  auto at = [&](int i, int j, int k) -> bool {
    if (i >= nx || j >= ny || k >= nz) return false;
    return I[(static_cast<std::size_t>(k) * ny + j) * nx + i] != 0;
  };
  // Subsets of the axes {x, y, z} as bit masks 1..7; off(S) = 1 on each axis in S.
  long long chi = 0;
  static const int pairs[12][2] = {{1, 3}, {1, 5}, {2, 3}, {2, 6}, {4, 5}, {4, 6}, {1, 7}, {2, 7}, {4, 7}, {3, 7}, {5, 7}, {6, 7}};
  static const int chains[6][2] = {{1, 3}, {1, 5}, {2, 3}, {2, 6}, {4, 5}, {4, 6}};  // {a} < {a,b} < full
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        if (!I[(static_cast<std::size_t>(k) * ny + j) * nx + i]) continue;
        bool s[8];
        s[0] = true;
        for (int S = 1; S < 8; ++S) s[S] = at(i + (S & 1), j + ((S >> 1) & 1), k + ((S >> 2) & 1));
        chi += 1;
        for (int S = 1; S < 8; ++S) chi -= s[S] ? 1 : 0;
        for (const auto& p : pairs) chi += (s[p[0]] && s[p[1]]) ? 1 : 0;
        for (const auto& c : chains) chi -= (s[c[0]] && s[c[1]] && s[7]) ? 1 : 0;
      }
  int C = 0;
  label_kuhn(I, nx, ny, nz, &C);
  // The cavities: the complement, padded by one cell all round, less its outside.
  const int ax = nx + 2, ay = ny + 2, az = nz + 2;
  Mask comp(static_cast<std::size_t>(ax) * ay * az, 1);
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i)
        comp[(static_cast<std::size_t>(k + 1) * ay + j + 1) * ax + i + 1] = I[(static_cast<std::size_t>(k) * ny + j) * nx + i] ? 0 : 1;
  int cav = 0;
  label_kuhn(comp, ax, ay, az, &cav);
  Topo t;
  t.pieces = C;
  t.sealed_voids = cav - 1;
  t.windows = static_cast<int>(C + (cav - 1) - chi);
  return t;
}

// ── Hygiene (sm_lib.hygiene) ─────────────────────────────────────────────────────────────────────────────────────
void hygiene(Field& phi, const Grid& G, PassReport* r) {
  const std::size_t N = G.size();
  const float s = static_cast<float>(G.s);
  Mask in(N);
  for (std::size_t c = 0; c < N; ++c) in[c] = phi[c] < 0 ? 1 : 0;
  int n = 0;
  std::vector<int> lab = label_kuhn(in, G.nx, G.ny, G.nz, &n);
  int n_speck = 0;
  double v_speck = 0.0;
  if (n > 1) {
    std::vector<long long> sz(static_cast<std::size_t>(n) + 1, 0);
    for (std::size_t c = 0; c < N; ++c) sz[static_cast<std::size_t>(lab[c])] += 1;
    sz[0] = 0;
    int main = 1;
    for (int q = 2; q <= n; ++q)
      if (sz[q] > sz[main]) main = q;
    long long cnt = 0;
    for (std::size_t c = 0; c < N; ++c)
      if (lab[c] > 0 && lab[c] != main) phi[c] = 0.5f * s, ++cnt;
    n_speck = n - 1;
    v_speck = cnt * G.s * G.s * G.s;
  }
  for (std::size_t c = 0; c < N; ++c) in[c] = phi[c] >= 0 ? 1 : 0;
  lab = label_kuhn(in, G.nx, G.ny, G.nz, &n);
  std::vector<char> border(static_cast<std::size_t>(n) + 1, 0);
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i)
        if (i == 0 || j == 0 || k == 0 || i == G.nx - 1 || j == G.ny - 1 || k == G.nz - 1)
          border[static_cast<std::size_t>(lab[G.at(i, j, k)])] = 1;
  std::vector<long long> sz(static_cast<std::size_t>(n) + 1, 0);
  for (std::size_t c = 0; c < N; ++c) sz[static_cast<std::size_t>(lab[c])] += 1;
  int tiny = 0;
  std::vector<char> fill(static_cast<std::size_t>(n) + 1, 0);
  for (int q = 1; q <= n; ++q)
    if (!border[q] && sz[q] * G.s * G.s * G.s < 1.0) fill[q] = 1, ++tiny;
  if (tiny)
    for (std::size_t c = 0; c < N; ++c)
      if (fill[static_cast<std::size_t>(lab[c])]) phi[c] = -0.5f * s;
  if (r) {
    r->specks += n_speck;
    r->speck_mm3 += v_speck;
    r->sealed_filled += tiny;
  }
}

// ── No new windows (sm_lib.repair_windows) ───────────────────────────────────────────────────────────────────────
namespace {

struct Block {
  int k0, j0, i0, bz, by, bx;
};

Mask take(const Mask& m, const Grid& G, const Block& b) {
  Mask o(static_cast<std::size_t>(b.bx) * b.by * b.bz);
  for (int k = 0; k < b.bz; ++k)
    for (int j = 0; j < b.by; ++j)
      for (int i = 0; i < b.bx; ++i) o[(static_cast<std::size_t>(k) * b.by + j) * b.bx + i] = m[G.at(b.i0 + i, b.j0 + j, b.k0 + k)];
  return o;
}

// scipy binary_closing on the block padded by p = r + 1 (border 0), cropped back.
Mask closing_ball(const Mask& a, const Block& b, int r) {
  const int p = r + 1, X = b.bx + 2 * p, Y = b.by + 2 * p, Z = b.bz + 2 * p;
  Mask pad(static_cast<std::size_t>(X) * Y * Z, 0), dil(pad.size(), 0);
  for (int k = 0; k < b.bz; ++k)
    for (int j = 0; j < b.by; ++j)
      for (int i = 0; i < b.bx; ++i)
        pad[(static_cast<std::size_t>(k + p) * Y + j + p) * X + i + p] = a[(static_cast<std::size_t>(k) * b.by + j) * b.bx + i];
  std::vector<std::array<int, 3>> ball;
  for (int z = -r; z <= r; ++z)
    for (int y = -r; y <= r; ++y)
      for (int x = -r; x <= r; ++x)
        if (z * z + y * y + x * x <= r * r) ball.push_back({x, y, z});
  for (int k = 0; k < Z; ++k)
    for (int j = 0; j < Y; ++j)
      for (int i = 0; i < X; ++i) {
        bool v = false;
        for (const auto& o : ball) {
          const int a2 = i + o[0], b2 = j + o[1], c2 = k + o[2];
          if (a2 < 0 || b2 < 0 || c2 < 0 || a2 >= X || b2 >= Y || c2 >= Z) continue;
          if (pad[(static_cast<std::size_t>(c2) * Y + b2) * X + a2]) { v = true; break; }
        }
        dil[(static_cast<std::size_t>(k) * Y + j) * X + i] = v;
      }
  Mask out(a.size(), 0);
  for (int k = 0; k < b.bz; ++k)
    for (int j = 0; j < b.by; ++j)
      for (int i = 0; i < b.bx; ++i) {
        bool v = true;
        for (const auto& o : ball) {
          const int a2 = i + p + o[0], b2 = j + p + o[1], c2 = k + p + o[2];
          if (a2 < 0 || b2 < 0 || c2 < 0 || a2 >= X || b2 >= Y || c2 >= Z || !dil[(static_cast<std::size_t>(c2) * Y + b2) * X + a2]) {
            v = false;
            break;
          }
        }
        out[(static_cast<std::size_t>(k) * b.by + j) * b.bx + i] = v;
      }
  return out;
}

}  // namespace

int repair_windows(Field& phi, const Field& p0, const Grid& G, const Mask& may_fill, const Mask* may_cut,
                   const Mask* may_restore, PassReport* r) {
  constexpr int B = 24, S = 12;
  const std::size_t N = G.size();
  Mask I(N), I0(N), add(N, 0), cut(N, 0);
  for (std::size_t c = 0; c < N; ++c) I[c] = phi[c] < 0, I0[c] = p0[c] < 0;
  std::vector<Block> blocks;
  for (int k = 0; k < G.nz - S; k += S)
    for (int j = 0; j < G.ny - S; j += S)
      for (int i = 0; i < G.nx - S; i += S)
        blocks.push_back(Block{k, j, i, std::min(B, G.nz - k), std::min(B, G.ny - j), std::min(B, G.nx - i)});
  // The shipped file's count per block never changes: taken once, on every core.
  std::vector<int> ref(blocks.size(), -1);
  std::vector<char> same(blocks.size(), 0);
  par(static_cast<int>(blocks.size()), [&](int t) {
    const Block& b = blocks[static_cast<std::size_t>(t)];
    const Mask a = take(I, G, b), b0 = take(I0, G, b);
    bool any = false;
    for (char v : a) any = any || v;
    if (a == b0 || !any) {
      same[static_cast<std::size_t>(t)] = 1;
      return;
    }
    ref[static_cast<std::size_t>(t)] = topo(b0, b.bx, b.by, b.bz).windows;
  });
  // The result's count per block, first as it stands; a block an earlier repair touched is counted again.
  std::vector<int> now(blocks.size(), -1);
  par(static_cast<int>(blocks.size()), [&](int t) {
    if (same[static_cast<std::size_t>(t)]) return;
    const Block& b = blocks[static_cast<std::size_t>(t)];
    now[static_cast<std::size_t>(t)] = topo(take(I, G, b), b.bx, b.by, b.bz).windows;
  });
  Mask touched(N, 0);
  int fixed = 0, left = 0, restored = 0;
  for (std::size_t t = 0; t < blocks.size(); ++t) {
    const Block& b = blocks[t];
    bool dirty = false;
    for (int k = 0; k < b.bz && !dirty; ++k)
      for (int j = 0; j < b.by && !dirty; ++j)
        for (int i = 0; i < b.bx; ++i)
          if (touched[G.at(b.i0 + i, b.j0 + j, b.k0 + k)]) { dirty = true; break; }
    Mask a = take(I, G, b);
    if (dirty) {
      const Mask b0 = take(I0, G, b);
      bool any = false;
      for (char v : a) any = any || v;
      if (a == b0 || !any) continue;
      if (ref[t] < 0) ref[t] = topo(b0, b.bx, b.by, b.bz).windows;
      now[t] = topo(a, b.bx, b.by, b.bz).windows;
    } else if (same[t]) {
      continue;
    }
    if (now[t] <= ref[t]) continue;
    const Mask b0 = take(I0, G, b), mf = take(may_fill, G, b);
    auto put = [&](const Mask& a2) {
      for (int k = 0; k < b.bz; ++k)
        for (int j = 0; j < b.by; ++j)
          for (int i = 0; i < b.bx; ++i) {
            const std::size_t c = G.at(b.i0 + i, b.j0 + j, b.k0 + k);
            const char v = a2[(static_cast<std::size_t>(k) * b.by + j) * b.bx + i];
            if (v != I[c]) touched[c] = 1;
            I[c] = v;
          }
    };
    bool done = false;
    for (int rr = 1; rr <= 4 && !done; ++rr) {
      Mask cl = closing_ball(a, b, rr);
      Mask a2 = a;
      for (std::size_t q = 0; q < a.size(); ++q) {
        cl[q] = cl[q] && !a[q] && mf[q];
        a2[q] = a[q] || cl[q];
      }
      if (topo(a2, b.bx, b.by, b.bz).windows <= ref[t]) {
        put(a2);
        for (int k = 0; k < b.bz; ++k)
          for (int j = 0; j < b.by; ++j)
            for (int i = 0; i < b.bx; ++i)
              if (cl[(static_cast<std::size_t>(k) * b.by + j) * b.bx + i]) add[G.at(b.i0 + i, b.j0 + j, b.k0 + k)] = 1;
        ++fixed;
        done = true;
      }
    }
    if (!done && may_cut != nullptr) {
      const Mask mc = take(*may_cut, G, b);
      Mask rm(a.size()), a2(a.size());
      bool anyr = false;
      for (std::size_t q = 0; q < a.size(); ++q) {
        rm[q] = a[q] && !b0[q] && mc[q];
        anyr = anyr || rm[q];
        a2[q] = a[q] && !rm[q];
      }
      if (anyr && topo(a2, b.bx, b.by, b.bz).windows <= ref[t]) {
        put(a2);
        for (int k = 0; k < b.bz; ++k)
          for (int j = 0; j < b.by; ++j)
            for (int i = 0; i < b.bx; ++i)
              if (rm[(static_cast<std::size_t>(k) * b.by + j) * b.bx + i]) cut[G.at(b.i0 + i, b.j0 + j, b.k0 + k)] = 1;
        ++fixed;
        done = true;
      }
    }
    if (!done && may_restore != nullptr) {
      const Mask mr = take(*may_restore, G, b);
      Mask a3(a.size());
      for (std::size_t q = 0; q < a.size(); ++q) a3[q] = a[q] || (b0[q] && mr[q]);
      if (topo(a3, b.bx, b.by, b.bz).windows > ref[t])
        for (std::size_t q = 0; q < a.size(); ++q) a3[q] = (a3[q] && b0[q]) || (a3[q] && !mr[q]);
      if (topo(a3, b.bx, b.by, b.bz).windows <= ref[t]) {
        for (int k = 0; k < b.bz; ++k)
          for (int j = 0; j < b.by; ++j)
            for (int i = 0; i < b.bx; ++i) {
              const std::size_t q = (static_cast<std::size_t>(k) * b.by + j) * b.bx + i, c = G.at(b.i0 + i, b.j0 + j, b.k0 + k);
              if (a3[q] && !a[q]) add[c] = 1;
              if (a[q] && !a3[q]) cut[c] = 1;
            }
        put(a3);
        ++fixed;
        ++restored;
        done = true;
      }
    }
    if (!done) ++left;
  }
  long long na = 0, nc = 0;
  const float s = static_cast<float>(G.s);
  Field hard = phi;
  for (std::size_t c = 0; c < N; ++c) {
    if (add[c]) hard[c] = std::min(hard[c], -0.25f * s), ++na;
    if (cut[c]) hard[c] = std::max(hard[c], 0.25f * s), ++nc;
  }
  phi = hard;
  // STAGE 7 STEP 12 FIX: an edit drawn as cells is a block of steps and notches on the skin. Within three cells of
  // an edited cell the map is blended toward the repaired cell set's own distance, smoothed by a Gaussian of one
  // cell (full on the edited cells and the next, none from three cells). A block where that has more windows, pieces
  // or sealed voids than the cells keeps the cells there; if that does not settle in three rounds, every edit stays
  // as cells.
  if (na + nc > 0) {
    Mask notE(N), Ih(N);
    for (std::size_t c = 0; c < N; ++c) notE[c] = !(add[c] || cut[c]), Ih[c] = hard[c] < 0;
    const std::vector<float> dE = edt(notE, G);
    const Field sm = gaussian(mask_sdf(Ih, G), G, 1.0);
    Field soft = hard;
    std::vector<float> w(N, 0.0f);
    for (std::size_t c = 0; c < N; ++c) {
      w[c] = static_cast<float>(std::min(1.0, std::max(0.0, (3.0 - dE[c]) / 2.0)));
      if (w[c] > 0) soft[c] = (1 - w[c]) * hard[c] + w[c] * sm[c];
    }
    bool settled = false;
    for (int round = 0; round < 3 && !settled; ++round) {
      std::vector<char> bad(blocks.size(), 0);
      par(static_cast<int>(blocks.size()), [&](int t) {
        const Block& b = blocks[static_cast<std::size_t>(t)];
        bool near = false;
        for (int k = 0; k < b.bz && !near; ++k)
          for (int j = 0; j < b.by && !near; ++j)
            for (int i = 0; i < b.bx; ++i)
              if (w[G.at(b.i0 + i, b.j0 + j, b.k0 + k)] > 0) { near = true; break; }
        if (!near) return;
        Mask ms(static_cast<std::size_t>(b.bx) * b.by * b.bz), mh(ms.size());
        for (int k = 0; k < b.bz; ++k)
          for (int j = 0; j < b.by; ++j)
            for (int i = 0; i < b.bx; ++i) {
              const std::size_t q = (static_cast<std::size_t>(k) * b.by + j) * b.bx + i, c = G.at(b.i0 + i, b.j0 + j, b.k0 + k);
              ms[q] = soft[c] < 0, mh[q] = hard[c] < 0;
            }
        if (ms == mh) return;
        const Topo ts = topo(ms, b.bx, b.by, b.bz), th = topo(mh, b.bx, b.by, b.bz);
        if (ts.windows > th.windows || ts.pieces > th.pieces || ts.sealed_voids > th.sealed_voids) bad[static_cast<std::size_t>(t)] = 1;
      });
      settled = true;
      for (std::size_t t = 0; t < blocks.size(); ++t) {
        if (!bad[t]) continue;
        settled = false;
        const Block& b = blocks[t];
        for (int k = 0; k < b.bz; ++k)
          for (int j = 0; j < b.by; ++j)
            for (int i = 0; i < b.bx; ++i) {
              const std::size_t c = G.at(b.i0 + i, b.j0 + j, b.k0 + k);
              soft[c] = hard[c], w[c] = 0.0f;
            }
      }
    }
    if (settled) phi.swap(soft);
    if (r) r->windows_smooth = settled ? 1 : 0;
  }
  if (r) {
    r->windows_blocks += fixed;
    r->windows_blocks_left += left;
    r->windows_put_back += restored;
    r->windows_added_mm3 += na * G.s * G.s * G.s;
    r->windows_taken_mm3 += nc * G.s * G.s * G.s;
  }
  return fixed;
}

// ── The exact zone (sm_zone2.zone_exact) ─────────────────────────────────────────────────────────────────────────
namespace {

double tube_sdf(const Tube& t, double x, double y, double z) {
  const double rx = x - t.p.x, ry = y - t.p.y, rz = z - t.p.z;
  const double s = rx * t.a.x + ry * t.a.y + rz * t.a.z;
  const double rad = std::sqrt(std::max(rx * rx + ry * ry + rz * rz - s * s, 0.0));
  const double qx = rad - t.R, qy = std::fabs(s - 0.5 * (t.tlo + t.thi)) - 0.5 * (t.thi - t.tlo);
  return std::min(std::max(qx, qy), 0.0) + std::sqrt(std::max(qx, 0.0) * std::max(qx, 0.0) + std::max(qy, 0.0) * std::max(qy, 0.0));
}

double box3_sdf(double qx, double qy, double qz) {  // q = |p - c| - half, per axis
  const double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0), oz = std::max(qz, 0.0);
  return std::sqrt(ox * ox + oy * oy + oz * oz) + std::min(std::max(qx, std::max(qy, qz)), 0.0);
}

double box_sdf(const DesignBox& b, double x, double y, double z) {
  return box3_sdf(std::fabs(x - 0.5 * (b.min.x + b.max.x)) - 0.5 * (b.max.x - b.min.x),
                  std::fabs(y - 0.5 * (b.min.y + b.max.y)) - 0.5 * (b.max.y - b.min.y),
                  std::fabs(z - 0.5 * (b.min.z + b.max.z)) - 0.5 * (b.max.z - b.min.z));
}

double exact_shapes(const SpaceIn& in, double x, double y, double z) {
  double f = 1e3;
  for (const Tube& t : in.tubes) f = std::min(f, tube_sdf(t, x, y, z));
  for (const DesignBox& b : in.keep_outs) f = std::min(f, box_sdf(b, x, y, z));
  return f;
}

}  // namespace

Space make_space(const TriangleMesh& file, SpaceIn in) {
  Space S;
  const VoxelGrid& sg = *in.sg;
  S.G = grid_around(file, sg, &in.kept_c);
  const Grid& G = S.G;
  S.in = std::move(in);
  const SpaceIn& I = S.in;
  const std::size_t n = sg.voxel_count(), N = G.size();
  S.K = up(G, I.kept_c, false);
  {
    Mask notK(N);
    for (std::size_t c = 0; c < N; ++c) notK[c] = S.K[c] ? 0 : 1;
    S.dk = edt(notK, G);
    for (float& v : S.dk) v *= static_cast<float>(G.s);
  }
  // STAGE 7 STEP 12B: the softening's weight (Space::hold): 0 within kHoldFullCubes solve cubes of an anchor
  // (Fixture) cube, 1 past kHoldRampCubes more; kept in the anchors' tiles only
  if (I.fixture_c.size() == n) S.hold = hold_weight(G, I.fixture_c);
  std::vector<char> forb(n);
  for (std::size_t v = 0; v < n; ++v) forb[v] = !I.allowed_c[v] && !I.kept_c[v];
  S.Nf = up(G, forb, true);
  // The design box's planes; without a box nothing bounds the cut but the zone.
  S.phiDB.assign(N, -1e3f);
  if (I.has_box) {
    const DesignBox& b = I.box;
    par(G.nz, [&](int k) {
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const double X = G.x(i), Y = G.y(j), Z = G.z(k);
          S.phiDB[G.at(i, j, k)] = static_cast<float>(
              std::max({b.min.x - X, X - b.max.x, b.min.y - Y, Y - b.max.y, b.min.z - Z, Z - b.max.z}));
        }
    });
  }
  // The exact shapes (sm_zone2): the bolt Keep clears as capped cylinders and the keep-outs as boxes.
  S.phiX.assign(N, 1e3f);
  par(G.nz, [&](int k) {
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) S.phiX[G.at(i, j, k)] = static_cast<float>(exact_shapes(I, G.x(i), G.y(j), G.z(k)));
  });
  S.zone.tubes = static_cast<int>(I.tubes.size());
  S.zone.keep_outs = static_cast<int>(I.keep_outs.size());
  // Every forbidden cube in the box the exact shapes do not explain: the smoothed cube region (sm_lib.zone, sz 1).
  const int cx = sg.nx, cy = sg.ny, cz = sg.nz;
  auto cen = [&](int i, int j, int k) {
    return Vec3{sg.origin.x + (i + 0.5) * sg.spacing, sg.origin.y + (j + 0.5) * sg.spacing, sg.origin.z + (k + 0.5) * sg.spacing};
  };
  auto inbox = [&](const Vec3& c) {
    if (!I.has_box) return true;
    return c.x >= I.box.min.x && c.x <= I.box.max.x && c.y >= I.box.min.y && c.y <= I.box.max.y && c.z >= I.box.min.z &&
           c.z <= I.box.max.z;
  };
  std::vector<char> resid(n, 0);
  for (int k = 0; k < cz; ++k)
    for (int j = 0; j < cy; ++j)
      for (int i = 0; i < cx; ++i) {
        const std::size_t v = (static_cast<std::size_t>(k) * cy + j) * cx + i;
        const Vec3 c = cen(i, j, k);
        if (!forb[v] || !inbox(c)) continue;
        ++S.zone.forbidden_cubes_in_box;
        if (exact_shapes(I, c.x, c.y, c.z) <= 0.0) ++S.zone.explained;
        else resid[v] = 1, ++S.zone.smoothed;
      }
  S.phiZ = S.phiX;
  if (S.zone.smoothed > 0) {
    // The forbidden set continued straight out through the design box's walls (each cube outside copies the nearest
    // cube inside), so a box wall never rounds a zone's end off.
    int lo[3] = {0, 0, 0}, hi[3] = {cx - 1, cy - 1, cz - 1};
    if (I.has_box) {
      const double bl[3] = {I.box.min.x, I.box.min.y, I.box.min.z}, bh[3] = {I.box.max.x, I.box.max.y, I.box.max.z};
      const double org[3] = {sg.origin.x, sg.origin.y, sg.origin.z};
      const int nn[3] = {cx, cy, cz};
      for (int a = 0; a < 3; ++a) {
        int f = -1, l = -1;
        for (int q = 0; q < nn[a]; ++q) {
          const double c = org[a] + (q + 0.5) * sg.spacing;
          if (c >= bl[a] && c <= bh[a]) {
            if (f < 0) f = q;
            l = q;
          }
        }
        if (f >= 0) lo[a] = f, hi[a] = l;
      }
    }
    std::vector<char> Nc(n, 0);
    for (int k = 0; k < cz; ++k)
      for (int j = 0; j < cy; ++j)
        for (int i = 0; i < cx; ++i) {
          const int a = std::min(std::max(i, lo[0]), hi[0]), b = std::min(std::max(j, lo[1]), hi[1]),
                    c = std::min(std::max(k, lo[2]), hi[2]);
          Nc[(static_cast<std::size_t>(k) * cy + j) * cx + i] = resid[(static_cast<std::size_t>(c) * cy + b) * cx + a];
        }
    Mask Nr = up(G, Nc, false);
    drop(Nc);
    const double h = G.h, s = G.s;
    Field v(N);
    {  // THE FINISH'S MEMORY DIET (12-11): each map freed once read
      Field chi;
      {
        Field chi0(N);
        for (std::size_t c = 0; c < N; ++c) chi0[c] = Nr[c] ? 1.0f : 0.0f;
        chi = gaussian(chi0, G, G.h / G.s);
      }
      const Field phiN = mask_sdf(Nr, G);
      for (std::size_t c = 0; c < N; ++c)
        v[c] = static_cast<float>(std::max(std::min(0.5 - chi[c], 0.25 / h * (phiN[c] + h / 2)), 0.25 / h * (phiN[c] - h / 2)));
    }
    // Thin zones never retreat (under 3 cubes across): they keep every cube.
    {
      Mask notopened(N);
      {
        Mask notdeep(N);
        {
          const std::vector<float> dN = edt(Nr, G);
          for (std::size_t c = 0; c < N; ++c) notdeep[c] = !(dN[c] * s > 1.5 * h);
        }
        const std::vector<float> e1 = edt(notdeep, G);
        for (std::size_t c = 0; c < N; ++c) notopened[c] = !(e1[c] * s <= 1.5 * h);
      }
      const std::vector<float> e2 = edt(notopened, G);
      for (std::size_t c = 0; c < N; ++c)
        if (Nr[c] && !(e2[c] * s <= h)) v[c] = std::min(v[c], static_cast<float>(-0.25 * s));
    }
    drop(Nr);
    TriangleMesh T = mesh_tets(v, G);
    drop(v);
    Field phiR = mesh_sdf(T, G);
    drop(T.vertices), drop(T.triangles);
    for (std::size_t c = 0; c < N; ++c) S.phiZ[c] = std::min(S.phiZ[c], phiR[c]);
  }
  return S;
}

double printed(const Field& phi, const Space& S) {
  // V = vol(phi), Vs = V - vol(phi + shell) (sm_walls2.printed), both sums in one sweep.
  const Grid& G = S.G;
  std::vector<double> pv(static_cast<std::size_t>(G.nz), 0.0), pw(static_cast<std::size_t>(G.nz), 0.0);
  const double is = 1.0 / G.s;
  const float w = static_cast<float>(S.in.shell_mm);
  par(G.nz, [&](int k) {
    double a = 0.0, b = 0.0;
    const std::size_t s0 = G.at(0, 0, k), e = s0 + static_cast<std::size_t>(G.nx) * G.ny;
    for (std::size_t c = s0; c < e; ++c) {
      const double v = 0.5 - phi[c] * is;
      a += v <= 0.0 ? 0.0 : (v >= 1.0 ? 1.0 : v);
      const double u = 0.5 - static_cast<double>(phi[c] + w) * is;
      b += u <= 0.0 ? 0.0 : (u >= 1.0 ? 1.0 : u);
    }
    pv[static_cast<std::size_t>(k)] = a;
    pw[static_cast<std::size_t>(k)] = b;
  });
  double V = 0.0, W = 0.0;
  for (int k = 0; k < G.nz; ++k) V += pv[static_cast<std::size_t>(k)], W += pw[static_cast<std::size_t>(k)];
  const double c3 = G.s * G.s * G.s;
  V *= c3;
  W *= c3;
  const double Vs = V - W;
  return Vs + S.in.infill * (V - Vs);
}

std::vector<double> coarse_fill(const Field& phi, const Grid& G) {
  const std::size_t n = static_cast<std::size_t>(G.cn[0]) * G.cn[1] * G.cn[2];
  std::vector<double> out(n, 0.0);
  const double is = 1.0 / G.s, each = 1.0 / (kUp * kUp * kUp);
  for (int k = 0; k < G.nz; ++k) {
    const int ck = G.c0[2] + k / kUp;
    if (ck < 0 || ck >= G.cn[2]) continue;
    for (int j = 0; j < G.ny; ++j) {
      const int cj = G.c0[1] + j / kUp;
      if (cj < 0 || cj >= G.cn[1]) continue;
      for (int i = 0; i < G.nx; ++i) {
        const int ci = G.c0[0] + i / kUp;
        if (ci < 0 || ci >= G.cn[0]) continue;
        const double v = 0.5 - phi[G.at(i, j, k)] * is;
        out[(static_cast<std::size_t>(ck) * G.cn[1] + cj) * G.cn[0] + ci] += (v <= 0 ? 0 : v >= 1 ? 1 : v) * each;
      }
    }
  }
  return out;
}

}  // namespace fine
}  // namespace topopt
