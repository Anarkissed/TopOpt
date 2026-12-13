// fine_finish_passes.cpp -- the wall cut (sm_walls2.py WL1) and Rounded edges (round_box4.py, test (a)) on the
// finish's fine grid (fine_finish.hpp; stage 7 step 12). Each step names the Python line it ports; the arithmetic is
// the Python's, cell by cell, in double from float maps.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>

#include "fine_finish_internal.hpp"
#include "topopt/fine_finish.hpp"

namespace topopt {
namespace fine {

namespace {

double clip01(double v) { return v <= 0.0 ? 0.0 : (v >= 1.0 ? 1.0 : v); }

double now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void say(PassReport* r, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void say(PassReport* r, const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  std::fprintf(stderr, "%s\n", buf);
  if (r) r->log += std::string(buf) + "\n";
}

// numpy.gradient of f along one axis (spacing s): central inside, one-sided at the two ends.
double grad_at(const Field& f, const Grid& G, int i, int j, int k, int axis) {
  const int n[3] = {G.nx, G.ny, G.nz};
  int q = axis == 0 ? i : axis == 1 ? j : k;
  auto v = [&](int t) {
    return static_cast<double>(axis == 0 ? f[G.at(t, j, k)] : axis == 1 ? f[G.at(i, t, k)] : f[G.at(i, j, t)]);
  };
  if (n[axis] < 2) return 0.0;
  if (q == 0) return (v(1) - v(0)) / G.s;
  if (q == n[axis] - 1) return (v(q) - v(q - 1)) / G.s;
  return (v(q + 1) - v(q - 1)) / (2.0 * G.s);
}

// The unit normal of `f` at every cell (np.gradient / |grad| + 1e-9).
void unit_normal(const Field& f, const Grid& G, Field& ux, Field& uy, Field& uz) {
  ux.assign(G.size(), 0.0f), uy.assign(G.size(), 0.0f), uz.assign(G.size(), 0.0f);
  par(G.nz, [&](int k) {
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const double gx = grad_at(f, G, i, j, k, 0), gy = grad_at(f, G, i, j, k, 1), gz = grad_at(f, G, i, j, k, 2);
        const double gn = std::sqrt(gx * gx + gy * gy + gz * gz) + 1e-9;
        const std::size_t c = G.at(i, j, k);
        ux[c] = static_cast<float>(gx / gn), uy[c] = static_cast<float>(gy / gn), uz[c] = static_cast<float>(gz / gn);
      }
  });
}

// printed(final) for a map given cell by cell (sm_walls2.printed: V - (1 - infill) vol(phi + shell)), per layer, the
// layers added in order.
template <class F>
double printed_of(const Space& S, F&& val) {
  const Grid& G = S.G;
  std::vector<double> pv(static_cast<std::size_t>(G.nz), 0.0), pw(static_cast<std::size_t>(G.nz), 0.0);
  const double is = 1.0 / G.s, w = S.in.shell_mm;
  par(G.nz, [&](int k) {
    double a = 0.0, b = 0.0;
    const std::size_t s0 = G.at(0, 0, k), e = s0 + static_cast<std::size_t>(G.nx) * G.ny;
    for (std::size_t c = s0; c < e; ++c) {
      const double p = val(c);
      a += clip01(0.5 - p * is);
      b += clip01(0.5 - (p + w) * is);
    }
    pv[static_cast<std::size_t>(k)] = a, pw[static_cast<std::size_t>(k)] = b;
  });
  double V = 0.0, W = 0.0;
  for (int k = 0; k < G.nz; ++k) V += pv[static_cast<std::size_t>(k)], W += pw[static_cast<std::size_t>(k)];
  const double c3 = G.s * G.s * G.s;
  V *= c3, W *= c3;
  return (V - W) + S.in.infill * W;
}

// behind() (sm_walls2): at each cell of `cells`, the design read one cube and more out from the wall along the zone's
// normal (the smallest at h + 0.3 / 0.9 / 1.5 mm), carried to the cell, blended with the design where nothing
// continues within one cube.
Field behind(const Field& design, const Mask& cells, const Space& S, const Field& ux, const Field& uy,
             const Field& uz) {
  const Grid& G = S.G;
  const double h = G.h, s = G.s;
  const double depths[3] = {h + 0.3, h + 0.9, h + 1.5};
  Field f = design;
  par(G.nz, [&](int k) {
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const std::size_t c = G.at(i, j, k);
        if (!cells[c]) continue;
        const double pz = S.phiZ[c];
        double r = 1e3;
        for (double d : depths) {
          const double dd = std::max(d - pz, 0.3) / s;
          r = std::min(r, sample(design, G, i + dd * ux[c], j + dd * uy[c], k + dd * uz[c]));
        }
        const double w = clip01((r - 0.5 * h) / (0.5 * h));
        f[c] = static_cast<float>((1 - w) * r + w * design[c]);
      }
  });
  return f;
}

// scipy maximum_filter, a cube of `win` cells (mode reflect = the window clipped at the grid's edge), separable.
std::vector<float> max_filter(const std::vector<float>& a, const Grid& G, int win) {
  const int r = win / 2;
  std::vector<float> b(a.size()), c(a.size());
  const int n[3] = {G.nx, G.ny, G.nz};
  const std::size_t stride[3] = {1, static_cast<std::size_t>(G.nx), static_cast<std::size_t>(G.nx) * G.ny};
  const std::vector<float>* src = &a;
  std::vector<float>* dst = &b;
  for (int ax = 0; ax < 3; ++ax) {
    const int len = n[ax];
    par(G.nz, [&](int k) {
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t cc = G.at(i, j, k);
          const int q = ax == 0 ? i : ax == 1 ? j : k;
          const int lo = std::max(0, q - r), hi = std::min(len - 1, q + r);
          float m = -1e30f;
          for (int t = lo; t <= hi; ++t) m = std::max(m, (*src)[cc + (static_cast<long long>(t) - q) * static_cast<long long>(stride[ax])]);
          (*dst)[cc] = m;
        }
    });
    src = dst;
    dst = (dst == &b) ? &c : &b;
  }
  return *src;
}

// scipy binary_closing by a ball of radius r of the grid padded by r + 1 empty cells, cropped back (sm_walls2 step 5):
// the dilation = the cells within r of the set, the erosion = the cells farther than r from every cell outside the
// dilation (exact Euclidean distances, so the same ball of integer offsets).
Mask closing(const Mask& m, const Grid& G, int r) {
  const int p = r + 1;
  Grid P = G;
  P.nx = G.nx + 2 * p, P.ny = G.ny + 2 * p, P.nz = G.nz + 2 * p;
  Mask notm(P.size(), 1);
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) notm[P.at(i + p, j + p, k + p)] = m[G.at(i, j, k)] ? 0 : 1;
  const std::vector<float> d = edt(notm, P);  // the distance to the set (cells), 0 inside it
  Mask dil(P.size());
  const double r2 = static_cast<double>(r) * r + 1e-6;
  for (std::size_t c = 0; c < P.size(); ++c) dil[c] = static_cast<double>(d[c]) * d[c] <= r2 ? 1 : 0;
  const std::vector<float> e = edt(dil, P);   // a dilated cell's distance to the nearest cell outside the dilation
  Mask out(G.size(), 0);
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const std::size_t q = P.at(i + p, j + p, k + p);
        out[G.at(i, j, k)] = dil[q] && static_cast<double>(e[q]) * e[q] > r2 ? 1 : 0;
      }
  return out;
}

// Multi-source breadth-first steps over the mesher's neighbours: every cell within `steps` steps of `seed`
// (binary_dilation with the Kuhn structure, `steps` iterations).
Mask dilate_kuhn(const Mask& seed, const Grid& G, int steps) {
  static const int D[14][3] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},  {0, -1, 0}, {1, 1, 0},   {-1, -1, 0}, {0, 0, 1},
                               {0, 0, -1}, {1, 0, 1},  {-1, 0, -1}, {0, 1, 1}, {0, -1, -1}, {1, 1, 1},   {-1, -1, -1}};
  Mask out = seed;
  std::vector<std::size_t> front;
  for (std::size_t c = 0; c < seed.size(); ++c)
    if (seed[c]) front.push_back(c);
  for (int it = 0; it < steps && !front.empty(); ++it) {
    std::vector<std::size_t> next;
    for (std::size_t v : front) {
      const int i = static_cast<int>(v % G.nx), j = static_cast<int>((v / G.nx) % G.ny),
                k = static_cast<int>(v / (static_cast<std::size_t>(G.nx) * G.ny));
      for (const auto& o : D) {
        const int a = i + o[0], b = j + o[1], cc = k + o[2];
        if (a < 0 || b < 0 || cc < 0 || a >= G.nx || b >= G.ny || cc >= G.nz) continue;
        const std::size_t w = G.at(a, b, cc);
        if (!out[w]) out[w] = 1, next.push_back(w);
      }
    }
    front.swap(next);
  }
  return out;
}

}  // namespace

void finish_pass(Field& phi, const Field& p0, const Grid& G, PassReport* r) {
  hygiene(phi, G, r);
  if (!r) return;
  Mask in(G.size()), in0(G.size());
  for (std::size_t c = 0; c < G.size(); ++c) in[c] = phi[c] < 0, in0[c] = p0[c] < 0;
  r->topo_out = topo(in, G.nx, G.ny, G.nz);
  r->topo_in = topo(in0, G.nx, G.ny, G.nz);
}

// ── THE WALL CUT (sm_walls2.py, mode WL1) ────────────────────────────────────────────────────────────────────────
WallCut::WallCut(const Space& S, const Field& p0, bool smooth) : S_(S), p0_(p0), smooth_(smooth) {
  const double t0 = now_s();
  const Grid& G = S.G;
  const std::size_t N = G.size();
  const double h = G.h, s = G.s;
  unit_normal(S.phiZ, G, ux_, uy_, uz_);  // the wall's normal, pointing out of the zone
  // 1 let-in: a forbidden cell the exact zone leaves free, filled from the design right behind it
  Mask room(N);
  for (std::size_t c = 0; c < N; ++c)
    room[c] = (S.Nf[c] || p0[c] < 1.5 * s) && S.phiZ[c] >= 0 && S.phiZ[c] < h && S.phiDB[c] <= 0 && S.dk[c] > 1.5;
  {
    const Field b = behind(p0, room, S, ux_, uy_, uz_);
    drop(room);  // THE FINISH'S MEMORY DIET (12-11): each map given back once read
    phiE_.resize(N);
    for (std::size_t c = 0; c < N; ++c) phiE_[c] = std::min(p0[c], b[c]);
  }
  // L1 (WL1): the closing by kL1CloseMm where the job allows material, then the Gaussian, guarded later by phiE + 0.4
  // (not when `smooth` is off: the let-in design itself)
  Field base;
  if (!smooth_) {
    base = phiE_;
  } else {
    Mask closed(N);
    {
      Mask dil(N), sE(N);
      for (std::size_t c = 0; c < N; ++c) dil[c] = phiE_[c] <= kL1CloseMm, sE[c] = phiE_[c] < 0;
      Field sd = mask_sdf(dil, G);
      drop(dil);
      for (std::size_t c = 0; c < N; ++c) {
        const bool cl = sd[c] <= -kL1CloseMm;
        const bool allowed_smooth = S.phiZ[c] >= 0 && S.phiDB[c] <= 0;
        closed[c] = (cl && (allowed_smooth || sE[c])) || sE[c];
      }
    }
    const Field phiC = mask_sdf(closed, G);
    drop(closed);
    const Field gs = gaussian(phiC, G, kL1SigmaMm / s);
    base.resize(N);
    for (std::size_t c = 0; c < N; ++c) {
      const double ws = clip01(S.dk[c] / 1.0);
      base[c] = static_cast<float>(phiC[c] + ws * (static_cast<double>(gs[c]) - phiC[c]));
    }
  }
  // 2 the footprint carried into the zone, then its exact distance (meshed)
  Mask band(N);
  for (std::size_t c = 0; c < N; ++c) {
    const double pz = S.phiZ[c];
    band[c] = ((pz < 0 && pz > -(kRimMm + 0.5)) || (pz >= 0 && pz < h)) && S.phiDB[c] <= 0 && S.dk[c] > 1.5;
  }
  {
    Field v = behind(base, band, S, ux_, uy_, uz_);
    drop(base), drop(band);
    long long fp = 0;
    for (std::size_t c = 0; c < N; ++c) fp += (v[c] < 0 && S.phiZ[c] < 0) ? 1 : 0;
    const TriangleMesh Tm = mesh_tets(v, G);
    drop(v);
    a_ext_ = mesh_sdf(Tm, G);
    char buf[256];
    std::snprintf(buf, sizeof buf, "footprint into the zone %.2f cm3", fp * s * s * s / 1000.0);
    prep_log_ += buf;
  }
  // the rim weights: where the design's skin faces into the wall
  {
    Field ax, ay, az;
    unit_normal(a_ext_, G, ax, ay, az);
    wR_.resize(N);
    for (std::size_t c = 0; c < N; ++c) {
      const double dot = -(static_cast<double>(ax[c]) * ux_[c] + static_cast<double>(ay[c]) * uy_[c] +
                           static_cast<double>(az[c]) * uz_[c]);
      wR_[c] = static_cast<float>(clip01((dot + 0.6) / 0.6));
    }
  }
  P0_ = printed(p0, S);
  std::fprintf(stderr, "[finish] wall cut: let-in, %sfootprint and rim weights made (%s); %.1f s\n",
               smooth_ ? "L1, " : "no L1 (the frame's own surface), ", prep_log_.c_str(), now_s() - t0);
}

// cutround(c) (sm_walls2): the design shifted, guarded by phiE + 0.4 outside the zone, cut by the zone with its rims
// rounded where the skin faces the wall; the step-5 body (add) joined, cut again by the zone.
double WallCut::cut_cell(std::size_t c, double shift, const Field* add) const {
  const Space& S = S_;
  const double wc = clip01((S.dk[c] - kShiftOffMm) / (kShiftFullMm - kShiftOffMm));
  double f = a_ext_[c] + shift * wc;
  const double pz = S.phiZ[c];
  if (!(pz < 0)) f = std::min(f, static_cast<double>(phiE_[c]) + kL1GuardMm);
  // STAGE 7 STEP 12 FIX: the zone's crease rounded at kCreaseCells fine cells where the rim's own round is off
  const double rc = kCreaseCells * S.G.s;
  const double mx = round_max(f, -pz, rc);
  double g = mx + wR_[c] * (round_max(f, -pz, kRimMm) - mx);
  if (add) {
    const double a = (*add)[c];
    if (a < g) g = round_max(a, -pz, rc);
  }
  return g;
}

// final(c) (sm_walls2): the design box planes as shipped, the kept cubes as shipped (1.5 mm blend), the drawn part.
double WallCut::final_cell(std::size_t c, double shift, const Field* add) const {
  const Space& S = S_;
  const double p0 = p0_[c];
  double g = cut_cell(c, shift, add);
  const double wDB = clip01(-S.phiDB[c] / kBoxBlendMm);
  g = wDB * g + (1 - wDB) * p0;
  g = std::max(g, static_cast<double>(S.phiDB[c]));
  if (S.K[c]) return p0;
  const double wk = clip01(S.dk[c] / kKeptBlendMm);
  g = wk * g + (1 - wk) * p0;
  const double dk = S.dk[c];
  if (dk <= S.G.h + 1.5) g = std::min(g, p0 + 2.0 * std::max(dk - S.G.h, 0.0));  // the DRAWN part stays
  return g;
}

double WallCut::shift_for(const Field* add, double PT) const {
  double lo = -kShiftSearchCells * S_.G.s, hi = kShiftSearchCells * S_.G.s;
  for (int it = 0; it < 40; ++it) {
    const double mid = 0.5 * (lo + hi);
    const double P = printed_of(S_, [&](std::size_t c) { return final_cell(c, mid, add); });
    if (P > PT) lo = mid;
    else hi = mid;
  }
  return 0.5 * (lo + hi);
}

Field WallCut::run(double factor, PassReport* r) const {
  const double t0 = now_s();
  const Space& S = S_;
  const Grid& G = S.G;
  const std::size_t N = G.size();
  const double h = G.h, s = G.s;
  const double PT = P0_ * factor;
  if (r) r->name = "wall cut", r->proxy_in = P0_, r->proxy_target = PT;
  const double c1 = shift_for(nullptr, PT);
  // 5 no new holes: thin skins within one cube of a wall made one cube thick on the side away from the zone
  Field ADD;
  bool has_add = false;
  {
    Mask sol(N), wallband(N);
    for (std::size_t c = 0; c < N; ++c) {
      sol[c] = cut_cell(c, c1, nullptr) < 0;
      wallband[c] = S.phiZ[c] >= -0.25 * s && S.phiZ[c] <= h && S.phiDB[c] <= 0 && S.dk[c] > 1.5;
    }
    const std::vector<float> din = edt(sol, G);
    const int win = 2 * static_cast<int>(std::lround(0.5 * h / s)) + 1;
    const std::vector<float> mf = max_filter(din, G, win);
    Mask thin(N);
    long long nthin = 0;
    for (std::size_t c = 0; c < N; ++c) {
      thin[c] = sol[c] && wallband[c] && mf[c] * s < 0.5 * h;
      nthin += thin[c] ? 1 : 0;
    }
    if (r) r->thin_points = nthin;
    if (nthin) {
      Mask nthin_m(N);
      for (std::size_t c = 0; c < N; ++c) nthin_m[c] = !thin[c];
      const std::vector<float> dthin = edt(nthin_m, G);
      Mask near(N);
      for (std::size_t c = 0; c < N; ++c) near[c] = dthin[c] * s <= h;
      const int rr = static_cast<int>(std::lround(0.5 * h / s));
      const Mask cl = closing(sol, G, rr);
      Mask gapfill(N), src(N), tgt(N);
      long long ngap = 0;
      for (std::size_t c = 0; c < N; ++c) {
        gapfill[c] = cl[c] && !sol[c] && near[c] && wallband[c] && S.phiZ[c] >= 0;
        ngap += gapfill[c] ? 1 : 0;
        src[c] = thin[c] || gapfill[c];
        tgt[c] = S.phiZ[c] >= 0 && S.phiZ[c] <= h && S.phiDB[c] <= 0 && S.dk[c] > 1.5 && near[c] && !sol[c];
      }
      Mask sweep(N, 0);
      par(G.nz, [&](int k) {
        for (int j = 0; j < G.ny; ++j)
          for (int i = 0; i < G.nx; ++i) {
            const std::size_t c = G.at(i, j, k);
            if (!tgt[c]) continue;
            const double pz = S.phiZ[c];
            bool hit = false;
            for (int q = 1; !hit; ++q) {
              const double st = 0.5 * s * q;
              if (st > h + 1e-6) break;
              const double dd = std::min(st, pz + 0.5 * s) / s;
              const long long a = static_cast<long long>(std::floor(i - dd * ux_[c] + 0.5));
              const long long b = static_cast<long long>(std::floor(j - dd * uy_[c] + 0.5));
              const long long cc = static_cast<long long>(std::floor(k - dd * uz_[c] + 0.5));
              if (a < 0 || b < 0 || cc < 0 || a >= G.nx || b >= G.ny || cc >= G.nz) continue;
              hit = src[G.at(static_cast<int>(a), static_cast<int>(b), static_cast<int>(cc))] != 0;
            }
            sweep[c] = hit;
          }
      });
      Mask addset(N), body(N);
      bool any = false;
      long long nsw = 0;
      for (std::size_t c = 0; c < N; ++c) {
        addset[c] = (gapfill[c] || sweep[c]) && !sol[c];
        any = any || addset[c];
        nsw += (sweep[c] && !sol[c]) ? 1 : 0;
        body[c] = addset[c] || thin[c];
      }
      if (any) {
        ADD = gaussian(mask_sdf(body, G), G, 1.0);
        has_add = true;
      }
      if (r) r->thin_gaps_mm3 = ngap * s * s * s, r->thin_swept_mm3 = nsw * s * s * s;
    }
  }
  const Field* add = has_add ? &ADD : nullptr;
  double cst = has_add ? shift_for(add, PT) : c1;
  // STAGE 7 STEP 12 FIX: softened before it is meshed, at the pass's grams
  const double cst_hard = cst;
  auto hard_at = [&](double sh) {
    Field f(N);
    par(G.nz, [&](int k) {
      const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
      for (std::size_t c = b; c < e; ++c) f[c] = static_cast<float>(final_cell(c, sh, add));
    });
    return f;
  };
  // (not when `smooth` is off: the cut alone, at the shift that keeps the grams)
  Field phi = !smooth_ ? hard_at(cst) : soften_at(
      S, p0_, PT, &cst,
      [&](double sh) {
        Field f(N);
        par(G.nz, [&](int k) {
          const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
          for (std::size_t c = b; c < e; ++c) f[c] = static_cast<float>(final_cell(c, sh, add));
        });
        return f;
      },
      [&](double target) { return shift_for(add, target); });
  if (r) r->shift_mm = cst, r->shift_first_mm = c1, r->shift_soft_mm = cst - cst_hard;
  // 7b kept parts stay connected: a piece holding kept cells apart from the body gets the shipped material around it
  // back (6 then 12 of the mesher's steps)
  int nrec = 0;
  for (int rad : {6, 12}) {
    Mask in(N);
    for (std::size_t c = 0; c < N; ++c) in[c] = phi[c] < 0;
    int nl = 0;
    const std::vector<int> lab = label_kuhn(in, G.nx, G.ny, G.nz, &nl);
    if (nl <= 1) break;
    std::vector<long long> sz(static_cast<std::size_t>(nl) + 1, 0);
    for (std::size_t c = 0; c < N; ++c) sz[static_cast<std::size_t>(lab[c])] += 1;
    sz[0] = 0;
    int mainl = 1;
    for (int q = 2; q <= nl; ++q)
      if (sz[q] > sz[mainl]) mainl = q;
    std::vector<char> kl(static_cast<std::size_t>(nl) + 1, 0);
    int nk = 0;
    for (std::size_t c = 0; c < N; ++c)
      if (S.K[c] && lab[c] > 0 && lab[c] != mainl && !kl[static_cast<std::size_t>(lab[c])])
        kl[static_cast<std::size_t>(lab[c])] = 1, ++nk;
    if (!nk) break;
    Mask seed(N);
    for (std::size_t c = 0; c < N; ++c) seed[c] = kl[static_cast<std::size_t>(lab[c])];
    const Mask reg = dilate_kuhn(seed, G, rad);
    for (std::size_t c = 0; c < N; ++c)
      if (reg[c] && p0_[c] < 0) phi[c] = std::min(phi[c], p0_[c]);
    nrec += nk;
  }
  if (r) r->kept_pieces_rejoined = nrec;
  // 8 no new windows, the guarantee: close, else take back, else put back as shipped where the job allows
  {
    Mask may_fill(N), may_cut(N), may_restore(N);
    std::vector<char> ak(S.in.allowed_c.size());
    for (std::size_t v = 0; v < ak.size(); ++v) ak[v] = S.in.allowed_c[v] && !S.in.kept_c[v];
    const Mask Aup = up(G, ak, false);
    for (std::size_t c = 0; c < N; ++c) {
      may_fill[c] = S.phiZ[c] >= -0.25 * s && S.phiDB[c] <= 0;
      may_cut[c] = S.phiZ[c] <= h && S.dk[c] > 1.5;
      const bool soft = S.phiZ[c] < 0.5 * s && S.phiX[c] > 0;
      may_restore[c] = (Aup[c] || soft) && !S.K[c];
    }
    repair_windows(phi, p0_, G, may_fill, &may_cut, &may_restore, r);
  }
  // the voids the pass made (1 to 50 mm3), filled
  {
    Mask out(N);
    for (std::size_t c = 0; c < N; ++c) out[c] = phi[c] >= 0;
    int nv = 0;
    const std::vector<int> lab = label_kuhn(out, G.nx, G.ny, G.nz, &nv);
    std::vector<char> border(static_cast<std::size_t>(nv) + 1, 0);
    std::vector<long long> sz(static_cast<std::size_t>(nv) + 1, 0);
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t c = G.at(i, j, k);
          sz[static_cast<std::size_t>(lab[c])] += 1;
          if (i == 0 || j == 0 || k == 0 || i == G.nx - 1 || j == G.ny - 1 || k == G.nz - 1)
            border[static_cast<std::size_t>(lab[c])] = 1;
        }
    std::vector<char> fill(static_cast<std::size_t>(nv) + 1, 0);
    int nf = 0;
    long long cells = 0;
    const double c3 = s * s * s;
    for (int q = 1; q <= nv; ++q)
      if (!border[q] && sz[q] * c3 >= 1.0 && sz[q] * c3 < 50.0) fill[q] = 1, ++nf, cells += sz[q];
    if (nf)
      for (std::size_t c = 0; c < N; ++c)
        if (fill[static_cast<std::size_t>(lab[c])]) phi[c] = std::min(phi[c], static_cast<float>(-0.5 * s));
    if (r) r->voids_filled = nf, r->voids_mm3 = cells * c3;
  }
  finish_pass(phi, p0_, G, r);
  if (r) {
    r->proxy_out = printed(phi, S);
    r->seconds = now_s() - t0;
    say(r, "[finish] wall cut: shift %+.4f mm (%+.4f before the thin skins), printed proxy %.3f -> %.3f cm3 (aim %.3f); "
           "softened (%+.4f mm of the shift); thin skins %lld points (gaps %.1f mm3, swept %.1f mm3); kept pieces "
           "rejoined %d; windows: %d blocks "
           "repaired (%d put back as shipped; %s), %d not; voids filled %d (%.1f mm3); specks %d (%.2f mm3); pieces %d, "
           "sealed voids %d, windows %d (input %d); %.1f s",
        cst, c1, P0_ / 1000, r->proxy_out / 1000, PT / 1000, r->shift_soft_mm, r->thin_points, r->thin_gaps_mm3, r->thin_swept_mm3,
        r->kept_pieces_rejoined, r->windows_blocks, r->windows_put_back,
        r->windows_smooth > 0 ? "drawn smooth" : r->windows_smooth == 0 ? "kept as cells" : "no edits",
        r->windows_blocks_left, r->voids_filled,
        r->voids_mm3, r->specks, r->speck_mm3, r->topo_out.pieces, r->topo_out.sealed_voids, r->topo_out.windows,
        r->topo_in.windows, r->seconds);
  }
  return phi;
}

// ── ROUNDED EDGES (round_box4.py) ────────────────────────────────────────────────────────────────────────────────
double round_box_mm(const DesignBox& box) {
  const double side = std::min({box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z});
  return std::max(0.1 * side, kRimMm);
}

RoundBox::RoundBox(const Space& S, const Field& p0, bool all_faces, double R)
    : S_(S), p0_(p0), R_(R), all_(all_faces) {
  const Grid& G = S.G;
  const std::size_t N = G.size();
  const double s = G.s;
  D_ = G.h + 0.5;
  const DesignBox& b = S.in.box;
  const double bl[3] = {b.min.x, b.min.y, b.min.z}, bh[3] = {b.max.x, b.max.y, b.max.z};
  const double f0[3] = {G.o.x, G.o.y, G.o.z};
  const int n[3] = {G.nx, G.ny, G.nz};
  auto chosen = [&](int axis, int side) {
    return all_ || (axis == S.in.plate_axis && side == S.in.plate_side);
  };
  // 1 the file's map read at every cell's point pulled D in from each chosen wall (each axis on its own, linear;
  // z, then y, then x, as round_box4's read_pulled)
  ext_ = p0;
  for (int ax : {2, 1, 0}) {
    const double lo_ = chosen(ax, -1) ? bl[ax] + D_ : -1e6, hi_ = chosen(ax, +1) ? bh[ax] - D_ : 1e6;
    const bool clamp = bh[ax] - bl[ax] > 2 * D_;
    std::vector<int> i0(static_cast<std::size_t>(n[ax])), i1(static_cast<std::size_t>(n[ax]));
    std::vector<double> w(static_cast<std::size_t>(n[ax]));
    for (int q = 0; q < n[ax]; ++q) {
      const double f = f0[ax] + q * s;
      const double c = clamp ? std::min(std::max(f, lo_), hi_) : f;
      const double qq = std::min(std::max((c - f0[ax]) / s, 0.0), n[ax] - 1 - 1e-9);
      const int a = static_cast<int>(std::floor(qq));
      i0[static_cast<std::size_t>(q)] = a;
      i1[static_cast<std::size_t>(q)] = std::min(a + 1, n[ax] - 1);
      w[static_cast<std::size_t>(q)] = qq - a;
    }
    Field out(N);
    par(G.nz, [&](int k) {
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const int q = ax == 0 ? i : ax == 1 ? j : k;
          const std::size_t uq = static_cast<std::size_t>(q);
          auto at = [&](int t) {
            return static_cast<double>(ax == 0 ? ext_[G.at(t, j, k)] : ax == 1 ? ext_[G.at(i, t, k)] : ext_[G.at(i, j, t)]);
          };
          out[G.at(i, j, k)] = static_cast<float>((1 - w[uq]) * at(i0[uq]) + w[uq] * at(i1[uq]));
        }
    });
    ext_.swap(out);
  }
  // the chosen walls' distance (the others stay a plain cut by the box)
  phiR_.resize(N);
  par(G.nz, [&](int k) {
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const double p[3] = {G.x(i), G.y(j), G.z(k)};
        double m = -1e300;
        for (int ax = 0; ax < 3; ++ax) {
          if (chosen(ax, -1)) m = std::max(m, bl[ax] - p[ax]);
          if (chosen(ax, +1)) m = std::max(m, p[ax] - bh[ax]);
        }
        phiR_[G.at(i, j, k)] = static_cast<float>(m);
      }
  });
  // the job's anchor and load cubes and the kept cubes left as they are: no round within 6 mm, full from 12 mm
  {
    const Mask anc = up(G, S.in.anchor_c, false);
    Mask notP(N);
    for (std::size_t c = 0; c < N; ++c) notP[c] = !(S.K[c] || anc[c]);
    const std::vector<float> dP = edt(notP, G);
    wround_.resize(N);
    for (std::size_t c = 0; c < N; ++c) wround_[c] = static_cast<float>(clip01((dP[c] * s - 6.0) / 6.0));
  }
  P0_ = printed(p0, S);
}

double RoundBox::final_cell(std::size_t c, double shift) const {
  const Space& S = S_;
  const double p0 = p0_[c];
  const double pr = phiR_[c];
  const bool near = pr > -(R_ + D_ + 2 * S.G.s);
  const double wc = clip01((S.dk[c] - kShiftOffMm) / (kShiftFullMm - kShiftOffMm));
  const double a = (near ? p0 + wround_[c] * (ext_[c] - p0) : p0) + shift * wc;
  const double plain = std::max(a, pr);
  double g = std::max(near ? plain + wround_[c] * (round_max(a, pr, R_) - plain) : plain, static_cast<double>(S.phiDB[c]));
  g = std::max(g, std::min(p0, -static_cast<double>(S.phiZ[c])));  // nothing new inside the zone
  if (S.K[c]) return p0;
  const double wk = clip01(S.dk[c] / kKeptBlendMm);
  g = wk * g + (1 - wk) * p0;
  const double dk = S.dk[c];
  if (dk <= S.G.h + 1.5) g = std::min(g, p0 + 2.0 * std::max(dk - S.G.h, 0.0));
  return g;
}

long long floor_cubes(const Field& phi, const Space& S) {
  // the cube layer whose face is the design box's plate-side face, cubes over half full (round_box4 floor_contact)
  const Grid& G = S.G;
  if (!S.in.has_box) return -1;
  const int ax = S.in.plate_axis, side = S.in.plate_side;
  const double co[3] = {G.co.x, G.co.y, G.co.z};
  const double face = side < 0 ? (ax == 0 ? S.in.box.min.x : ax == 1 ? S.in.box.min.y : S.in.box.min.z)
                                : (ax == 0 ? S.in.box.max.x : ax == 1 ? S.in.box.max.y : S.in.box.max.z);
  int kc;
  if (side < 0) {
    kc = static_cast<int>(std::floor((face - co[ax]) / G.h + 1e-6));
    if (co[ax] + kc * G.h < face - 1e-6) kc += 1;
  } else {
    kc = static_cast<int>(std::ceil((face - co[ax]) / G.h - 1e-6)) - 1;
    if (co[ax] + (kc + 1) * G.h > face + 1e-6) kc -= 1;
  }
  const int f0 = (kc - G.c0[ax]) * kUp;
  const int n[3] = {G.nx, G.ny, G.nz};
  if (f0 < 0 || f0 + kUp > n[ax]) return 0;
  const int ua = (ax + 1) % 3, va = (ax + 2) % 3;
  const int nu = n[ua] / kUp, nv = n[va] / kUp;
  long long cnt = 0;
  const double is = 1.0 / G.s;
  for (int cu = 0; cu < nu; ++cu)
    for (int cv = 0; cv < nv; ++cv) {
      double sum = 0.0;
      for (int a = 0; a < kUp; ++a)
        for (int u = 0; u < kUp; ++u)
          for (int v = 0; v < kUp; ++v) {
            int idx[3];
            idx[ax] = f0 + a, idx[ua] = cu * kUp + u, idx[va] = cv * kUp + v;
            sum += clip01(0.5 - phi[G.at(idx[0], idx[1], idx[2])] * is);
          }
      cnt += sum / (kUp * kUp * kUp) > 0.5 ? 1 : 0;
    }
  return cnt;
}

Field RoundBox::run(double factor, PassReport* r) const {
  const double t0 = now_s();
  const Space& S = S_;
  const Grid& G = S.G;
  const double PT = P0_ * factor;
  auto search = [&](double target) {
    double lo = -kShiftSearchCells * G.s, hi = kShiftSearchCells * G.s;
    for (int it = 0; it < 40; ++it) {
      const double mid = 0.5 * (lo + hi);
      if (printed_of(S, [&](std::size_t c) { return final_cell(c, mid); }) > target) lo = mid;
      else hi = mid;
    }
    return 0.5 * (lo + hi);
  };
  double cst = search(PT);
  // STAGE 7 STEP 12 FIX: softened before it is meshed, at the pass's grams
  const double cst_hard = cst;
  Field phi = soften_at(
      S, p0_, PT, &cst,
      [&](double sh) {
        Field f(G.size());
        par(G.nz, [&](int k) {
          const std::size_t b = G.at(0, 0, k), e = b + static_cast<std::size_t>(G.nx) * G.ny;
          for (std::size_t c = b; c < e; ++c) f[c] = static_cast<float>(final_cell(c, sh));
        });
        return f;
      },
      search);
  if (r) {
    r->name = "rounded edges";
    r->round_mm = R_;
    r->faces = all_ ? "walls" : "floor";
    r->shift_mm = cst, r->shift_soft_mm = cst - cst_hard;
    r->proxy_in = P0_, r->proxy_target = PT;
    r->floor_cubes_before = floor_cubes(p0_, S);
    r->floor_cubes_after = floor_cubes(phi, S);
    r->floor_cm2_before = r->floor_cubes_before * G.h * G.h / 100.0;
    r->floor_cm2_after = r->floor_cubes_after * G.h * G.h / 100.0;
  }
  finish_pass(phi, p0_, G, r);
  if (r) {
    r->proxy_out = printed(phi, S);
    r->seconds = now_s() - t0;
    say(r, "[finish] rounded edges (%s, radius %.2f mm, pull %.2f mm): shift %+.4f mm (softened: %+.4f mm of it), "
           "printed proxy %.3f -> %.3f cm3; "
           "floor %lld -> %lld cubes (%.1f -> %.1f cm2); specks %d; pieces %d, sealed voids %d, windows %d (input %d); "
           "%.1f s",
        r->faces.c_str(), R_, D_, cst, r->shift_soft_mm, P0_ / 1000, r->proxy_out / 1000, r->floor_cubes_before, r->floor_cubes_after,
        r->floor_cm2_before, r->floor_cm2_after, r->specks, r->topo_out.pieces, r->topo_out.sealed_voids,
        r->topo_out.windows, r->topo_in.windows, r->seconds);
  }
  return phi;
}

}  // namespace fine
}  // namespace topopt
