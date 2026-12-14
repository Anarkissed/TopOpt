// fine_finish_internal.hpp -- the finish's own threads (fine_finish.cpp, fine_finish_passes.cpp,
// fine_finish_tubes.cpp only; not a public header).
#pragma once

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#include "topopt/fine_finish.hpp"

namespace topopt {
namespace fine {

int nthreads();  // fine_finish.cpp: set_threads, else the machine's cores (at most 8)

// THE FINISH'S MEMORY DIET (12-11): a map or a scratch given back once its last reader is done (its memory, not
// only its size).
template <class V>
void drop(V& v) {
  V().swap(v);
}

// STAGE 7 STEP 12 FIX: a pass's map softened before it is meshed, at the pass's grams: the proxy it takes is put
// back by one more shift. `cells(shift)` makes the map at a shift, `search(target)` finds the shift for a target
// proxy; *shift comes in at the pass's own and goes out at the new one.
// THE SOFTENING is 2 G(s) - G(s sqrt 2) of a distance map (s = kSoftenCells fine cells; Tukey's "twicing" of the
// Gaussian): a wiggle a cell or two long is taken out (a tooth two cells long keeps 1.4 % of its height), while a flat
// face stays where it is and a curved one moves by s^4 terms only (a plain Gaussian moves a member of radius R in by
// s^2 / 2R: on the stand's thin bar between two screw bosses that was a fifth of its section, and the check read
// 5.7x for 10.7x). A kept cube's own skin moves by under half a fine cell: nothing of his drawn part goes.
// Only the skin is softened: the map is taken as softened within 2 cells of it and as it was past 3 (blended
// between), so the distance deep inside, which the grams proxy reads (its printed shell), stays a distance.
inline Field soften(const Field& hard, const Grid& G) {
  Field g = gaussian(hard, G, kSoftenCells);
  const Field g2 = gaussian(hard, G, kSoftenCells * 1.4142135623730951);
  const double is = 1.0 / G.s;
  for (std::size_t c = 0; c < g.size(); ++c) {
    const double h = hard[c], t = 3.0 - std::fabs(h) * is;
    const double b = t <= 0.0 ? 0.0 : (t >= 1.0 ? 1.0 : t);
    g[c] = static_cast<float>(h + b * (2.0 * g[c] - g2[c] - h));
  }
  return g;
}
// Every anchor and load cube whose centre the pass's input covers stays covered: a cube centre is the middle of a
// fine cell, on the diagonal every one of the mesher's six tetrahedra shares, so its value is the mean of that
// diagonal's two ends; where the softening lifted it, those two take the input's value back (a face drawn through
// the cube centres, as a CAD face on the solve grid can be, moved a hundredth of a mm: the stand held 987 of 998).
inline void hold_anchor_centres(const Space& S, const Field& p0, Field* phi) {
  const VoxelGrid* sg = S.in.sg;
  if (sg == nullptr || S.in.anchor_c.size() != sg->voxel_count() || p0.size() != phi->size()) return;
  const Grid& G = S.G;
  const std::size_t nx = static_cast<std::size_t>(sg->nx), nxy = nx * static_cast<std::size_t>(sg->ny);
  for (std::size_t v = 0; v < S.in.anchor_c.size(); ++v) {
    if (!S.in.anchor_c[v]) continue;
    const double u[3] = {(sg->origin.x + sg->spacing * (static_cast<double>(v % nx) + 0.5) - G.o.x) / G.s,
                         (sg->origin.y + sg->spacing * (static_cast<double>((v % nxy) / nx) + 0.5) - G.o.y) / G.s,
                         (sg->origin.z + sg->spacing * (static_cast<double>(v / nxy) + 0.5) - G.o.z) / G.s};
    const int i = static_cast<int>(std::floor(u[0])), j = static_cast<int>(std::floor(u[1])),
              k = static_cast<int>(std::floor(u[2]));
    if (i < 0 || j < 0 || k < 0 || i + 1 >= G.nx || j + 1 >= G.ny || k + 1 >= G.nz) continue;
    const std::size_t a = G.at(i, j, k), b = G.at(i + 1, j + 1, k + 1);
    // inside, or on the face (within a twentieth of a cell: the input's own value decided it there)
    if (!(p0[a] + p0[b] < 0.05 * G.s) || !((*phi)[a] + (*phi)[b] > p0[a] + p0[b])) continue;
    (*phi)[a] = std::min((*phi)[a], p0[a]);
    (*phi)[b] = std::min((*phi)[b], p0[b]);
  }
}
// STAGE 7 STEP 12B (TOSolver's ruling 12-10: "a finish may change the look, but it must not thin the part next to
// his anchors"; his pick 12-11, one-sided): next to his anchors (Space::hold under 1) the softening's thinning is
// taken back: d = softened - hard is what the softening moved, its Gaussian at kHoldSoftenCells (half the
// softening's) the steady part of it, and where that moved the skin in (positive) it is undone with the weight
// 1 - the weight. What the softening added there stays, so the finish never has less material next to an anchor than with
// no hold (taking the additions back as well lost two anchor cube centres on A2's 0.5 step, one of a cube his model
// fills 0.94). The convex edges that carry the load there keep their material (the motor mount's coarse 0.5 step:
// 10.86x with no hold, 11.90x with it, the Python 11.55x: not weaker than the Python) while the hard map's
// cell-sized steps stay soft (A2's 0.5 step: the ripple within two cubes of its anchors 7.3 deg, 6.7 with no hold,
// 9.1 on the step's own file; the hard map itself kept there read rougher still, and a Gaussian at the softening's
// full s read 11.05x).
// THE FIX (12-12, TOSolver: "the nub must not ship"): d is measured against the hard map OPENED by a box of
// kHoldOpenCells fine cells (open_solid). A tooth of the hard map narrower than two fine cells, which the softening
// rightly took off, is no longer put back: on the motor mount's coarse 0.5 step the hard map held a loose speck of
// three fine cells one cell off a flat wall, 0.7 cubes from an anchor, and the hold made it a pointed nub 0.67 mm proud
// of the no-hold skin. The opening keeps a flat face, a staircase's step and a convex corner where they are, so the
// broad thinning by the anchors is still taken back (that step: 11.78x, the hold before 11.90x, no hold 10.86x, the
// Python 11.57x; no bump on a face stands 0.25 mm proud of the no-hold skin any more, the tallest left 0.36 mm being
// the crisp corners of a ledge by a bolt boss).
// ITS MEMORY (TOSurface 12-13, 362's ruling): worked out tile by tile, in the anchors' tiles only (Space::hold,
// HoldWeight), each on its own box `pad` cells wider: the opening reads kHoldOpenCells - 1 cells each way and the
// Gaussian gaussian_reach(kHoldSoftenCells), so every number a tile's cells take is the whole grid's to the bit (a box's
// own edge is never read for them; where it is the grid's edge, it is read as the whole grid reads it). The new values
// are written after every tile has read the map, as the whole grid did. The opening and the Gaussian were full fine
// maps each, made twice a pass.
inline void hold_near_anchors(const Space& S, const Field& hard, Field* phi) {
  const HoldWeight& W = S.hold;
  const Grid& G = S.G;
  if (!W.any() || phi->size() != G.size() || hard.size() != G.size() ||
      W.slot.size() != static_cast<std::size_t>(W.tn[0]) * W.tn[1] * W.tn[2])
    return;
  const int pad = gaussian_reach(kHoldSoftenCells) + std::max(0, kHoldOpenCells - 1);
  const int N[3] = {G.nx, G.ny, G.nz};
  std::vector<std::size_t> at;
  std::vector<float> to;
  for (int tk = 0; tk < W.tn[2]; ++tk)
    for (int tj = 0; tj < W.tn[1]; ++tj)
      for (int ti = 0; ti < W.tn[0]; ++ti) {
        const int sl = W.slot[(static_cast<std::size_t>(tk) * W.tn[1] + tj) * W.tn[0] + ti];
        if (sl < 0) continue;
        const int t[3] = {ti, tj, tk};
        int lo[3], hi[3], blo[3], bhi[3];
        for (int a = 0; a < 3; ++a) {
          lo[a] = t[a] * kHoldTile, hi[a] = std::min(N[a], lo[a] + kHoldTile);
          blo[a] = std::max(0, lo[a] - pad), bhi[a] = std::min(N[a], hi[a] + pad);
        }
        Grid B = G;
        B.nx = bhi[0] - blo[0], B.ny = bhi[1] - blo[1], B.nz = bhi[2] - blo[2];
        B.o = Vec3{G.x(blo[0]), G.y(blo[1]), G.z(blo[2])};
        Field hb(B.size()), pb(B.size());
        for (int k = 0; k < B.nz; ++k)
          for (int j = 0; j < B.ny; ++j) {
            const std::size_t src = G.at(blo[0], blo[1] + j, blo[2] + k), dst = B.at(0, j, k);
            for (int i = 0; i < B.nx; ++i) hb[dst + i] = hard[src + i], pb[dst + i] = (*phi)[src + i];
          }
        Field d = open_solid(hb, B, kHoldOpenCells);
        drop(hb);
        for (std::size_t c = 0; c < d.size(); ++c) d[c] = pb[c] - d[c];
        drop(pb);
        const Field cd = gaussian(d, B, kHoldSoftenCells);
        std::size_t q = static_cast<std::size_t>(sl);
        for (int k = lo[2]; k < hi[2]; ++k)
          for (int j = lo[1]; j < hi[1]; ++j)
            for (int i = lo[0]; i < hi[0]; ++i, ++q) {
              const float w = W.w[q];
              const float v = cd[B.at(i - blo[0], j - blo[1], k - blo[2])];
              if (w < 1.0f && v > 0.0f) {
                const std::size_t c = G.at(i, j, k);
                float p = (*phi)[c];
                p -= (1.0f - w) * v;
                at.push_back(c), to.push_back(p);
              }
            }
      }
  for (std::size_t n = 0; n < at.size(); ++n) (*phi)[at[n]] = to[n];
}
template <class Cells, class Search>
Field soften_at(const Space& S, const Field& p0, double PT, double* shift, Cells&& cells, Search&& search) {
  Field hard = cells(*shift);
  Field phi = soften(hard, S.G);
  hold_near_anchors(S, hard, &phi);
  const double loss = PT - printed(phi, S);
  *shift = search(PT + loss);
  hard = cells(*shift);
  phi = soften(hard, S.G);
  hold_near_anchors(S, hard, &phi);
  hold_anchor_centres(S, p0, &phi);
  return phi;
}

// fn(t) for every t in [0, n), on the finish's threads. Each t writes only its own cells, so the order they run in
// changes nothing; a sum is taken per t and added in t order by the caller.
template <class Fn>
void par(int n, Fn&& fn) {
  const int nt = std::min(nthreads(), n);
  if (nt <= 1) {
    for (int t = 0; t < n; ++t) fn(t);
    return;
  }
  std::atomic<int> next{0};
  std::exception_ptr failed;
  std::mutex mu;
  auto work = [&] {
    try {
      for (int t = next.fetch_add(1); t < n; t = next.fetch_add(1)) fn(t);
    } catch (...) {
      std::lock_guard<std::mutex> g(mu);
      if (!failed) failed = std::current_exception();
      next.store(n);
    }
  };
  std::vector<std::thread> pool;
  for (int t = 1; t < nt; ++t) pool.emplace_back(work);
  work();
  for (std::thread& th : pool) th.join();
  if (failed) std::rethrow_exception(failed);
}

}  // namespace fine
}  // namespace topopt
