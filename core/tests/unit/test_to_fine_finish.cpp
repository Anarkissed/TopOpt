// Stage 7 step 12: the finish's fine-grid geometry (fine_finish.hpp) on known shapes.
//   1. a ball's mesh: its distance on the fine grid within 0.05 mm of the true one inside and near the skin, within
//      half a cell farther out;
//   2. the mesher: a ball's level set comes back one closed skin of the ball's volume (to 1 %), wound outward;
//   3. the topology: a solid ball is 1 piece, 0 voids, 0 windows; a ring 1 piece and 1 window; a hollow ball 1
//      sealed void;
//   4. hygiene takes a speck off the body and fills a sealed void under 1 mm^3;
//   5. a mask's signed distance is half a cell off its faces;
//   6. the same answer on 1 and 4 threads, bit for bit;
//   7. Rounded edges' radius: a tenth of the box's smallest side, never under the cut's own rim;
//   8. a box's mesh: the distance deep inside is the exact one (the tube re-skin reads the ridge of it), to 1e-4 mm;
//   9. the fine grid holds every kept cube given to it, also one far from the file (a kept part the file lost).
//  10. the hold next to his anchors (stage 7 step 12b): a softening that thinned the part is taken back in full where
//      the softening's weight is 0 (next to an anchor) and left as it is where the weight is 1; one that added to it
//      is left as it is everywhere.
//  11. the hold puts back no nub (stage 7 step 12b fix, 12-12): the box opening keeps a flat face exactly and never
//      adds to the solid; on a flat face next to an anchor, a pin one fine cell wide that the softening took off is
//      not put back (the face is held flat over it), while a block two cells wide is held as before.
// Pure C++/std; a few seconds.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "topopt/fine_finish.hpp"
#include "../../src/mesh/fine_finish_internal.hpp"

using namespace topopt;

static int failures = 0;
static void check(bool ok, const char* what) {
  std::printf("  %s: %s\n", ok ? "pass" : "FAIL", what);
  if (!ok) ++failures;
}

static fine::Grid grid(int n, double s) {
  fine::Grid G;
  G.nx = G.ny = G.nz = n;
  G.s = s;
  G.h = 4 * s;
  G.o = Vec3{-(n - 1) * s / 2, -(n - 1) * s / 2, -(n - 1) * s / 2};
  return G;
}

static fine::Field ball(const fine::Grid& G, double r) {
  fine::Field f(G.size());
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i)
        f[G.at(i, j, k)] = static_cast<float>(std::sqrt(G.x(i) * G.x(i) + G.y(j) * G.y(j) + G.z(k) * G.z(k)) - r);
  return f;
}

static double mesh_volume(const TriangleMesh& m) {
  double v = 0;
  for (const auto& t : m.triangles) {
    const Vec3& a = m.vertices[static_cast<std::size_t>(t[0])];
    const Vec3& b = m.vertices[static_cast<std::size_t>(t[1])];
    const Vec3& c = m.vertices[static_cast<std::size_t>(t[2])];
    v += (a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x)) / 6.0;
  }
  return v;
}

// a box's mesh, outward wound: half sizes a, b, c about the origin
static TriangleMesh box_mesh(double a, double b, double c) {
  TriangleMesh m;
  for (int q = 0; q < 8; ++q) m.vertices.push_back(Vec3{(q & 1) ? a : -a, (q & 2) ? b : -b, (q & 4) ? c : -c});
  const int f[6][4] = {{0, 4, 6, 2}, {1, 3, 7, 5}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 2, 3, 1}, {4, 5, 7, 6}};
  for (const auto& q : f) {
    m.triangles.push_back({q[0], q[1], q[2]});
    m.triangles.push_back({q[0], q[2], q[3]});
  }
  return m;
}

int main() {
  const double s = 0.5, r = 6.0;
  const fine::Grid G = grid(40, s);
  const fine::Field b = ball(G, r);
  // 2 the mesher
  const TriangleMesh m = fine::mesh_tets(b, G);
  const double V = mesh_volume(m), Vt = 4.0 / 3.0 * M_PI * r * r * r;
  std::printf("ball: %zu triangles, volume %.2f mm3 (true %.2f)\n", m.triangles.size(), V, Vt);
  check(std::fabs(V / Vt - 1) < 0.01, "the mesher: a ball's volume to 1 %, wound outward");
  // 1 its distance: exact inside and outside as far as the even shift reaches (kShiftSearchCells fine cells and two cells: the
  //   mesh's own chords off the true ball). STAGE 7 STEP 12 FIX: past two cells out it was the closest point carried
  //   from the band (within half a cell), and a skin set there drew that patchwork as a wood grain.
  const fine::Field d = fine::mesh_sdf(m, G);
  double w_in = 0, w_band = 0, w_far = 0;
  for (std::size_t c = 0; c < G.size(); ++c) {
    const double e = std::fabs(static_cast<double>(d[c]) - b[c]);
    if (b[c] < 0) w_in = std::max(w_in, e);
    else if (b[c] < 2 * s) w_band = std::max(w_band, e);
    else if (b[c] < fine::kShiftSearchCells * s) w_far = std::max(w_far, e);
  }
  std::printf("distance of the ball's mesh against the true distance: inside worst %.4f mm, outside within two cells "
              "%.4f mm, two cells to the shift's reach (%.1f mm) out %.4f mm\n", w_in, w_band, fine::kShiftSearchCells * s, w_far);
  check(w_in < 0.05 && w_band < 0.05, "the mesh's distance inside and near the skin within 0.05 mm of the true ball's (its chords)");
  check(w_far < 0.05, "the distance out to the shift's reach within 0.05 mm of the true ball's (exact, its chords)");
  // 3 the topology
  fine::Mask in(G.size()), hollow(G.size()), ring(G.size());
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        const std::size_t c = G.at(i, j, k);
        in[c] = b[c] < 0;
        hollow[c] = b[c] < 0 && b[c] > -3.0;
        const double rr = std::sqrt(G.x(i) * G.x(i) + G.y(j) * G.y(j)) - 5.0;
        ring[c] = rr * rr + G.z(k) * G.z(k) < 1.6 * 1.6;
      }
  const fine::Topo tb = fine::topo(in, G.nx, G.ny, G.nz), th = fine::topo(hollow, G.nx, G.ny, G.nz),
                   tr = fine::topo(ring, G.nx, G.ny, G.nz);
  std::printf("ball %d/%d/%d, hollow ball %d/%d/%d, ring %d/%d/%d (pieces / sealed voids / windows)\n", tb.pieces,
              tb.sealed_voids, tb.windows, th.pieces, th.sealed_voids, th.windows, tr.pieces, tr.sealed_voids, tr.windows);
  check(tb.pieces == 1 && tb.sealed_voids == 0 && tb.windows == 0, "a ball: 1 piece, no void, no window");
  check(th.pieces == 1 && th.sealed_voids == 1 && th.windows == 0, "a hollow ball: 1 sealed void");
  check(tr.pieces == 1 && tr.sealed_voids == 0 && tr.windows == 1, "a ring: 1 window");
  // 4 hygiene
  {
    fine::Field f = b;
    // a speck 1 mm across, away from the ball; a void 0.5 mm across inside it
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t c = G.at(i, j, k);
          const double sx = G.x(i) - 8.0, sy = G.y(j) - 8.0, sz = G.z(k) - 8.0;
          if (std::fabs(sx) <= 0.5 && std::fabs(sy) <= 0.5 && std::fabs(sz) <= 0.5) f[c] = -0.25f;
          if (std::fabs(G.x(i) - 0.25) <= 0.3 && std::fabs(G.y(j) - 0.25) <= 0.3 && std::fabs(G.z(k) - 0.25) <= 0.3) f[c] = 0.25f;
        }
    fine::PassReport rep;
    fine::hygiene(f, G, &rep);
    check(rep.specks == 1 && rep.sealed_filled == 1, "hygiene: the speck off, the sealed void under 1 mm3 filled");
  }
  // 5 a mask's signed distance
  {
    const fine::Field sd = fine::mask_sdf(in, G);
    bool ok = true;
    for (std::size_t c = 0; c < G.size(); ++c) ok = ok && ((sd[c] < 0) == (in[c] != 0)) && std::fabs(sd[c]) >= 0.5 * s - 1e-6;
    check(ok, "a mask's signed distance: negative inside, at least half a cell off the faces");
  }
  // 6 threads
  {
    fine::set_threads(1);
    const fine::Field d1 = fine::mesh_sdf(m, G);
    const fine::Field g1 = fine::gaussian(b, G, 2.0);
    fine::set_threads(4);
    const fine::Field d4 = fine::mesh_sdf(m, G);
    const fine::Field g4 = fine::gaussian(b, G, 2.0);
    fine::set_threads(0);
    check(d1 == d4 && g1 == g4, "the same bytes on 1 and 4 threads");
  }
  // 7 the Rounded edges radius
  {
    DesignBox mount{Vec3{-87.89, -13.5, 297.9}, Vec3{94.55, 99.68, 396.0}}, stand{Vec3{-63.5, -34.2, 0}, Vec3{63.5, 16.8, 70}},
        tiny{Vec3{0, 0, 0}, Vec3{10, 10, 10}};
    std::printf("Rounded edges radius: motor mount %.2f mm, stand %.2f mm, a 10 mm box %.2f mm\n", fine::round_box_mm(mount),
                fine::round_box_mm(stand), fine::round_box_mm(tiny));
    check(std::fabs(fine::round_box_mm(mount) - 9.81) < 0.01 && std::fabs(fine::round_box_mm(stand) - 5.10) < 0.01 &&
              fine::round_box_mm(tiny) == fine::kRimMm,
          "the radius: a tenth of the box's smallest side, never under the rim (2.5 mm)");
  }
  // 8 a box's exact inside distance
  {
    const double a = 8.0, bb = 4.0, c = 4.0;
    const TriangleMesh bm = box_mesh(a, bb, c);
    const double vb = mesh_volume(bm);
    const fine::Field d = fine::mesh_sdf(bm, G);
    double worst = 0;
    long long inside = 0, wrong_sign = 0;
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const double x = G.x(i), y = G.y(j), z = G.z(k);
          const double t = std::min({a - std::fabs(x), bb - std::fabs(y), c - std::fabs(z)});
          const std::size_t q = G.at(i, j, k);
          if (t > 0) {
            ++inside;
            wrong_sign += d[q] < 0 ? 0 : 1;
            worst = std::max(worst, std::fabs(-static_cast<double>(d[q]) - t));
          }
        }
    std::printf("box mesh (volume %.1f mm3): %lld cells inside, %lld with the wrong sign, worst inside distance off by %.2e mm\n",
                vb, inside, wrong_sign, worst);
    check(vb > 0 && wrong_sign == 0 && worst < 1e-4, "a box's distance deep inside is the exact one (to 1e-4 mm)");
  }
  // 9 the fine grid holds every kept cube given to it
  {
    VoxelGrid sg;
    sg.nx = sg.ny = sg.nz = 20;
    sg.spacing = 2.0;
    sg.origin = Vec3{-20, -20, -20};
    sg.tags.assign(static_cast<std::size_t>(20 * 20 * 20), VoxelTag::Empty);
    std::vector<char> kept(sg.voxel_count(), 0);
    kept[sg.index(18, 17, 16)] = 1;
    const TriangleMesh small = box_mesh(1.0, 1.0, 1.0);
    const fine::Grid g0 = fine::grid_around(small, sg), g1 = fine::grid_around(small, sg, &kept);
    auto holds = [](const fine::Grid& g, int i, int j, int k) {
      return i >= g.c0[0] && i < g.c0[0] + g.nx / fine::kUp && j >= g.c0[1] && j < g.c0[1] + g.ny / fine::kUp &&
             k >= g.c0[2] && k < g.c0[2] + g.nz / fine::kUp;
    };
    std::printf("fine grid around a small file: %d x %d x %d; with a kept cube far off: %d x %d x %d\n", g0.nx, g0.ny, g0.nz,
                g1.nx, g1.ny, g1.nz);
    check(!holds(g0, 18, 17, 16) && holds(g1, 18, 17, 16) && g1.o.x == g0.o.x && g1.o.y == g0.o.y && g1.o.z == g0.o.z,
          "the fine grid holds a kept cube far from the file (the same cells where the file is)");
  }
  // 9 the window repair's edits drawn smooth (STAGE 7 STEP 12 FIX): the ball with a hole 1.2 mm across drilled through
  //   it along z (a window the shipped ball has not); the repair closes it, and no cell is left at the cells' own value
  {
    fine::Field f = b;
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t c = G.at(i, j, k);
          f[c] = std::max(f[c], static_cast<float>(0.6 - std::sqrt(G.x(i) * G.x(i) + G.y(j) * G.y(j))));
        }
    fine::Mask in0(G.size()), all(G.size(), 1);
    for (std::size_t c = 0; c < G.size(); ++c) in0[c] = f[c] < 0;
    const int w0 = fine::topo(in0, G.nx, G.ny, G.nz).windows;
    fine::PassReport rep;
    fine::repair_windows(f, b, G, all, nullptr, nullptr, &rep);
    fine::Mask in1(G.size());
    long long cells_value = 0;
    for (std::size_t c = 0; c < G.size(); ++c) {
      in1[c] = f[c] < 0;
      cells_value += f[c] == -0.25f * static_cast<float>(s) ? 1 : 0;
    }
    const int w1 = fine::topo(in1, G.nx, G.ny, G.nz).windows;
    std::printf("window repair: windows %d -> %d, %d block(s) repaired, edits %s, %lld cell(s) at the cells' value\n", w0, w1,
                rep.windows_blocks, rep.windows_smooth > 0 ? "drawn smooth" : "as cells", cells_value);
    check(w0 == 1 && w1 == 0 && rep.windows_blocks >= 1 && rep.windows_smooth == 1 && cells_value == 0,
          "the window repair closes the new window, its edit drawn smooth");
  }
  // 10 the hold next to his anchors (STAGE 7 STEP 12B): the ball's map moved out by 0.1 mm everywhere (a softening that
  //    thinned it), the weight 0 on the x < 0 half (next to an anchor) and 1 on the rest
  {
    fine::Space S;
    S.G = G;
    std::vector<float> wl(G.size(), 1.0f);
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i)
          if (G.x(i) < 0) wl[G.at(i, j, k)] = 0.0f;
    S.hold = fine::hold_weight_from(G, wl);
    fine::Field phi = b;
    for (float& v : phi) v += 0.1f;
    fine::hold_near_anchors(S, b, &phi);
    double held = 0.0, left = 1.0;
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t c = G.at(i, j, k);
          if (G.x(i) < 0) held = std::max(held, std::fabs(static_cast<double>(phi[c] - b[c])));
          else left = std::min(left, static_cast<double>(phi[c] - b[c]));
        }
    fine::Field add = b;
    for (float& v : add) v -= 0.1f;
    const fine::Field add0 = add;
    fine::hold_near_anchors(S, b, &add);
    const bool kept = add == add0;
    std::printf("hold next to anchors: the thinning left %.2e mm where held, at least %.4f mm where not; an addition %s\n",
                held, left, kept ? "kept everywhere" : "TAKEN BACK");
    check(held < 1e-4 && left > 0.1 - 1e-5 && kept,
          "the softening's thinning taken back next to an anchor (left alone past it); its additions kept");
  }
  // 11 the hold puts back no nub (STAGE 7 STEP 12B FIX): a slab, solid below z = 0, on a 24-cell grid of 0.5 mm cells;
  //    a pin one cell wide and two tall at (6, 6) and a block two cells wide and two tall at (15..16, 15..16) stand on
  //    it; the softening (as the finish's) took both off and thinned the face by 0.1 mm; the weight is 0 everywhere
  {
    const fine::Grid H = grid(24, 0.5);
    fine::Field flat(H.size()), hard(H.size()), soft(H.size());
    for (int k = 0; k < H.nz; ++k)
      for (int j = 0; j < H.ny; ++j)
        for (int i = 0; i < H.nx; ++i) {
          const std::size_t c = H.at(i, j, k);
          flat[c] = static_cast<float>(H.z(k));
          const bool pin = i == 6 && j == 6 && (k == 12 || k == 13);
          const bool block = i >= 15 && i <= 16 && j >= 15 && j <= 16 && (k == 12 || k == 13);
          hard[c] = (pin || block) ? static_cast<float>(-0.25 * H.s) : flat[c];
          soft[c] = flat[c] + 0.1f;
        }
    // (a) the opening: never under the map; a flat face exactly (past the grid's first plane along z)
    const fine::Field fo = fine::open_solid(flat, H, fine::kHoldOpenCells), ho = fine::open_solid(hard, H, fine::kHoldOpenCells);
    bool never_adds = true;
    double flat_off = 0.0;
    for (std::size_t c = 0; c < H.size(); ++c) never_adds = never_adds && ho[c] >= hard[c] && fo[c] >= flat[c];
    for (int k = 1; k < H.nz; ++k)
      for (int j = 0; j < H.ny; ++j)
        for (int i = 0; i < H.nx; ++i) flat_off = std::max(flat_off, std::fabs(static_cast<double>(fo[H.at(i, j, k)] - flat[H.at(i, j, k)])));
    // (b) the hold, and the rule before the fix (the hard map as it is) beside it
    fine::Space S;
    S.G = H;
    S.hold = fine::hold_weight_from(H, std::vector<float>(H.size(), 0.0f));
    fine::Field held = soft;
    fine::hold_near_anchors(S, hard, &held);
    fine::Field d(H.size());
    for (std::size_t c = 0; c < H.size(); ++c) d[c] = soft[c] - hard[c];
    const fine::Field cd = fine::gaussian(d, H, fine::kHoldSoftenCells);
    fine::Field before = soft;
    for (std::size_t c = 0; c < H.size(); ++c)
      if (cd[c] > 0.0f) before[c] -= cd[c];
    double face_off = 0.0;  // the face held flat away from the two (more than 4 cells off both), and over the pin
    for (int k = 4; k < H.nz; ++k)
      for (int j = 0; j < H.ny; ++j)
        for (int i = 0; i < H.nx; ++i) {
          const bool near_block = i >= 11 && i <= 20 && j >= 11 && j <= 20;
          if (near_block) continue;
          face_off = std::max(face_off, std::fabs(static_cast<double>(held[H.at(i, j, k)] - flat[H.at(i, j, k)])));
        }
    const std::size_t pin0 = H.at(6, 6, 12), blk0 = H.at(15, 15, 12);
    double block_same = 0.0;
    for (int k = 12; k <= 13; ++k)
      for (int j = 15; j <= 16; ++j)
        for (int i = 15; i <= 16; ++i)
          block_same = std::max(block_same, std::fabs(static_cast<double>(held[H.at(i, j, k)] - before[H.at(i, j, k)])));
    std::printf("no nub: the opening %s the solid, a flat face off by %.2e mm; held face off flat by %.2e mm; the pin's foot "
                "%.3f mm (the rule before: %.3f mm); the block's foot %.3f mm, %.2e mm off the rule before\n",
                never_adds ? "never adds to" : "ADDS TO", flat_off, face_off, held[pin0], before[pin0], held[blk0], block_same);
    check(never_adds && flat_off < 1e-6, "the box opening keeps a flat face exactly and never adds to the solid");
    check(face_off < 1e-4 && held[pin0] > 0.2 && before[pin0] < held[pin0] - 0.1,
          "a pin one fine cell wide is not put back (the face held flat over it; the rule before put it back in part)");
    check(block_same < 1e-5 && held[blk0] < 0.0f, "a block two fine cells wide is held as before (its foot inside)");
  }
  // 12 the hold in the anchors' tiles (STAGE 7 STEP 12B, its memory; TOSurface 12-13): the same numbers TO THE BIT as
  //    the whole-grid weight map and the whole-grid hold it replaced (both written out here as they were), on a grid
  //    of 70 x 45 x 38 cells (no side a whole number of tiles) with anchor cubes at a corner of the grid, across a
  //    tile's edge, in the middle, and one cube hanging off the grid; a hard map and a softened one of uneven values
  {
    fine::Grid A;
    A.nx = 70, A.ny = 45, A.nz = 38;
    A.s = 0.5, A.h = 2.0;
    A.o = Vec3{0.25, 0.25, 0.25};
    A.c0[0] = -1, A.c0[1] = 0, A.c0[2] = 0;
    A.cn[0] = 19, A.cn[1] = 12, A.cn[2] = 10;
    std::vector<char> fx(static_cast<std::size_t>(A.cn[0]) * A.cn[1] * A.cn[2], 0);
    auto cube = [&](int ci, int cj, int ck) { fx[(static_cast<std::size_t>(ck) * A.cn[1] + cj) * A.cn[0] + ci] = 1; };
    cube(0, 0, 0);    // its cells are off the grid (c0 = -1 along x): no anchor
    cube(1, 0, 0);    // the grid's corner
    cube(9, 7, 4);    // fine cells 32..35 along x: across the first tile's edge
    cube(9, 8, 4);
    cube(15, 3, 9);   // the far z side of the grid
    cube(18, 11, 2);  // the far x and y sides
    // the whole-grid weight, as make_space made it before
    const fine::Mask AL = fine::up(A, fx, false);
    fine::Mask notAL(A.size());
    for (std::size_t c = 0; c < A.size(); ++c) notAL[c] = AL[c] ? 0 : 1;
    const std::vector<float> dd = fine::edt(notAL, A);
    std::vector<float> wref(A.size());
    for (std::size_t c = 0; c < A.size(); ++c) {
      const double t = (dd[c] * A.s - fine::kHoldFullCubes * A.h) / (fine::kHoldRampCubes * A.h);
      wref[c] = static_cast<float>(t <= 0.0 ? 0.0 : t >= 1.0 ? 1.0 : t);
    }
    const fine::HoldWeight W = fine::hold_weight(A, fx);
    std::vector<float> wt(A.size(), 1.0f);
    long long kept_tiles = 0, under = 0;
    for (int tk = 0; tk < W.tn[2]; ++tk)
      for (int tj = 0; tj < W.tn[1]; ++tj)
        for (int ti = 0; ti < W.tn[0]; ++ti) {
          const int sl = W.slot[(static_cast<std::size_t>(tk) * W.tn[1] + tj) * W.tn[0] + ti];
          if (sl < 0) continue;
          ++kept_tiles;
          std::size_t q = static_cast<std::size_t>(sl);
          for (int k = tk * fine::kHoldTile; k < std::min(A.nz, (tk + 1) * fine::kHoldTile); ++k)
            for (int j = tj * fine::kHoldTile; j < std::min(A.ny, (tj + 1) * fine::kHoldTile); ++j)
              for (int i = ti * fine::kHoldTile; i < std::min(A.nx, (ti + 1) * fine::kHoldTile); ++i) wt[A.at(i, j, k)] = W.w[q++];
        }
    for (const float v : wref) under += v < 1.0f ? 1 : 0;
    const bool w_same = std::memcmp(wt.data(), wref.data(), wt.size() * sizeof(float)) == 0;
    // the maps: a distance-like field with a ripple and a softened copy moved by an uneven amount
    fine::Field hard(A.size()), soft(A.size());
    for (int k = 0; k < A.nz; ++k)
      for (int j = 0; j < A.ny; ++j)
        for (int i = 0; i < A.nx; ++i) {
          const double x = A.x(i), y = A.y(j), z = A.z(k);
          const double v = 0.6 * std::sin(0.9 * x) * std::cos(0.7 * y) + 0.4 * std::sin(1.3 * z + 0.2 * x) + 0.05 * (k % 3) - 0.1;
          hard[A.at(i, j, k)] = static_cast<float>(v);
          soft[A.at(i, j, k)] = static_cast<float>(v + 0.08 * std::cos(2.1 * x + 1.7 * y - 0.9 * z) + 0.03);
        }
    // the whole-grid hold, as it was
    fine::Field ref = soft;
    {
      fine::Field d = fine::open_solid(hard, A, fine::kHoldOpenCells);
      for (std::size_t c = 0; c < d.size(); ++c) d[c] = ref[c] - d[c];
      const fine::Field cd = fine::gaussian(d, A, fine::kHoldSoftenCells);
      for (std::size_t c = 0; c < ref.size(); ++c) {
        const float w = wref[c];
        if (w < 1.0f && cd[c] > 0.0f) ref[c] -= (1.0f - w) * cd[c];
      }
    }
    fine::Space S;
    S.G = A;
    S.hold = W;
    fine::Field tiled = soft;
    fine::hold_near_anchors(S, hard, &tiled);
    long long moved = 0;
    for (std::size_t c = 0; c < A.size(); ++c) moved += tiled[c] != soft[c] ? 1 : 0;
    const bool h_same = std::memcmp(tiled.data(), ref.data(), ref.size() * sizeof(float)) == 0;
    std::printf("hold in the anchors' tiles: %lld of %d tiles kept (%zu weights, the whole grid %zu); weights under 1 %lld, "
                "%s the whole-grid map's; the hold moved %lld cells, %s the whole-grid hold's\n",
                kept_tiles, W.tn[0] * W.tn[1] * W.tn[2], W.w.size(), A.size(), under, w_same ? "the SAME BITS as" : "NOT",
                moved, h_same ? "the SAME BITS as" : "NOT");
    check(under > 0 && moved > 0 && w_same && h_same && W.w.size() < A.size(),
          "the hold in the anchors' tiles: the whole grid's weights and hold to the bit, in less memory");
  }
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
