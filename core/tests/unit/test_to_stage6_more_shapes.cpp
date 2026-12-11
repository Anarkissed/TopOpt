// test_to_stage6_more_shapes -- TO rebuild stage 6a (plan section 2b), the
// fallback on two more tiny shapes of a different kind from U2's cantilever, with
// U2's code and settings unchanged (move 0.1, holds of at most 15 iterations, the
// last-3 hold trigger; TOReview 2026-11-29):
//   L      an L bracket 12 x 3 x 12, arms 5 wide, clamped across the top of the
//          upright, pulled down at the tip of the foot; a notch 1 wide and 2 deep
//          cut into the top of the foot one voxel from the inner corner.
//   plate  a plate 16 x 10 x 3 clamped at both short ends, carrying two loads at
//          once on its top face: 1.0 down on one 2 x 2 patch and 0.6 down on
//          another, off-centre on opposite sides.
// The strength is 4 x the solid part's largest reading, so the ceiling margin is 4
// and the levels are 2.0, 1.75 and 1.5, as in U2. Checks per level (TOReview
// 2026-11-29, final): the shipped design certifies at or above the level; it is no
// heavier than the design the level ENDED on; and the shipped OR the ended design
// is within 5 % over (the search landed near the level). Each lighter than the
// one before.
// Usage: test_to_stage6_more_shapes L|plate. Tiny; one thread.
// U4 (plan section 7; TOReview 2026-11-29, shapes first): test_to_stage6_more_shapes
// shapes L|plate runs generative_shapes (3 shapes) twice on the shape: each recipe
// run twice gives the same bytes; shape 1 gives the same bytes as generative_levels
// (today's run); every later shape is reported at the sturdiest level with its
// overlap with the earlier new shapes, or with its refusal.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/generative.hpp"
#include "topopt/stress_constraint.hpp"

using namespace topopt;

static int g_fail = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_fail;
}

struct Shape {
  VoxelGrid g;
  DesignMask mask;
  std::vector<DirichletBC> bcs;
  std::vector<NodalLoad> loads;
};

static void make_grid(Shape& s, int nx, int ny, int nz) {
  s.g.nx = nx;
  s.g.ny = ny;
  s.g.nz = nz;
  s.g.spacing = 1.0;
  s.g.tags.assign(static_cast<std::size_t>(nx * ny * nz), VoxelTag::Interior);
  s.mask.assign(s.g.voxel_count(), MaskValue::Active);
}

static void tag(Shape& s, int i, int j, int k, VoxelTag t) {
  const std::size_t e = s.g.index(i, j, k);
  s.g.tags[e] = t;
  if (t == VoxelTag::Load || t == VoxelTag::Fixture) s.mask[e] = MaskValue::FrozenSolid;
}

static void clamp_node(Shape& s, int a, int b, int c) {
  for (int comp = 0; comp < 3; ++comp) s.bcs.push_back({fea_node_index(s.g, a, b, c), comp, 0.0});
}

static Shape make_l() {
  const int NX = 12, NY = 3, NZ = 12, W = 5;
  Shape s;
  make_grid(s, NX, NY, NZ);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j)
      for (int i = 0; i < NX; ++i) {
        const bool cut = i >= W && k >= W;                          // outside the L
        const bool notch = i == W + 1 && (k == W - 1 || k == W - 2);  // the notch
        if (cut || notch) tag(s, i, j, k, VoxelTag::Empty);
      }
  for (int j = 0; j < NY; ++j)
    for (int i = 0; i < W; ++i) tag(s, i, j, NZ - 1, VoxelTag::Fixture);
  for (int j = 0; j < NY; ++j)
    for (int k = 0; k < W; ++k) tag(s, NX - 1, j, k, VoxelTag::Load);
  for (int b = 0; b <= NY; ++b)
    for (int a = 0; a <= W; ++a) clamp_node(s, a, b, NZ);
  const int n = (NY + 1) * (W + 1);
  for (int b = 0; b <= NY; ++b)
    for (int c = 0; c <= W; ++c) s.loads.push_back({fea_node_index(s.g, NX, b, c), 2, -1.0 / n});
  return s;
}

static Shape make_plate() {
  const int NX = 16, NY = 10, NZ = 3;
  Shape s;
  make_grid(s, NX, NY, NZ);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j) {
      tag(s, 0, j, k, VoxelTag::Fixture);
      tag(s, NX - 1, j, k, VoxelTag::Fixture);
    }
  for (int c = 0; c <= NZ; ++c)
    for (int b = 0; b <= NY; ++b) {
      clamp_node(s, 0, b, c);
      clamp_node(s, NX, b, c);
    }
  // Two loads on the top face: (x0, y0) is a 2 x 2 patch's corner voxel.
  auto patch = [&](int x0, int y0, double total) {
    for (int k = 0; k < NZ; ++k)
      for (int j = y0; j < y0 + 2; ++j)
        for (int i = x0; i < x0 + 2; ++i) tag(s, i, j, k, VoxelTag::Load);
    for (int b = y0; b <= y0 + 2; ++b)
      for (int a = x0; a <= x0 + 2; ++a) s.loads.push_back({fea_node_index(s.g, a, b, NZ), 2, -total / 9.0});
  };
  patch(4, 2, 1.0);
  patch(10, 6, 0.6);
  return s;
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const auto t0 = std::chrono::steady_clock::now();
  const bool u4 = argc > 2 && std::string(argv[1]) == "shapes";
  const std::string which = argc > 1 ? argv[u4 ? 2 : 1] : "";
  if (which != "L" && which != "plate") {
    std::printf("usage: test_to_stage6_more_shapes [shapes] L|plate\n");
    return 2;
  }
  const Shape s = which == "L" ? make_l() : make_plate();
  const VoxelGrid& g = s.g;
  const std::size_t N = g.voxel_count();

  SimpParams P;
  P.youngs_modulus = 2000.0;
  P.poisson = 0.35;
  P.penalty = 3.0;
  P.density_min = 1e-3;

  // The strength: 4 x the solid part's largest reading (the design's own voxels).
  std::vector<double> solid(N, 0.0);
  std::vector<char> watched(N, 0);
  for (std::size_t e = 0; e < N; ++e) {
    const VoxelTag t = g.tags[e];
    if (t != VoxelTag::Empty) solid[e] = 1.0;
    watched[e] = (t != VoxelTag::Empty && t != VoxelTag::Load && t != VoxelTag::Fixture) ? 1 : 0;
  }
  const FeaSolution u = fea_solve_cg(g, stress_constraint_moduli(g, P, solid), P.poisson, s.bcs, s.loads, 1e-10, 0);
  StressConstraintOptions so;
  const double peak_solid = stress_aggregate(g, P, solid, u, s.bcs, watched, so, false).max_reading;
  std::printf("%s: %zu voxels, solid part's largest reading %.6g\n", which.c_str(), N, peak_solid);

  // U2's settings, unchanged.
  SimpOptions base;
  base.volume_fraction = 0.8;
  PlsmOptions p;
  p.knots = PlsmKnots{2.0, 2.0, 2.0};
  p.seed = "holes";
  p.max_iterations = 400;
  p.threads = 1;
  GenerativeOptions o;
  o.target_margin = 1.5;
  o.strength = 4.0 * peak_solid;
  o.max_tightenings = 1;

  const GenerativeResult r = generative_levels(g, P, s.bcs, s.loads, base, s.mask, p, o);
  char line[260];
  if (u4) {
    auto same_fill = [](const std::vector<double>& x, const std::vector<double>& y) {
      return x.size() == y.size() && (x.empty() || std::memcmp(x.data(), y.data(), x.size() * sizeof(double)) == 0);
    };
    auto same_result = [&](const GenerativeResult& x, const GenerativeResult& y) {
      if (x.versions.size() != y.versions.size()) return false;
      for (std::size_t i = 0; i < x.versions.size(); ++i) {
        const GenerativeVersion &a = x.versions[i], &b = y.versions[i];
        if (!same_fill(a.fill, b.fill) || a.accepted != b.accepted || a.steps != b.steps ||
            std::memcmp(&a.certified_margin, &b.certified_margin, sizeof(double)) != 0 || a.reason != b.reason)
          return false;
      }
      return true;
    };
    const Vec3 bmin{0.0, 0.0, 0.0}, bmax{double(g.nx), double(g.ny), double(g.nz)};
    const GenerativeShapesResult a = generative_shapes(g, P, s.bcs, s.loads, base, s.mask, p, o, 3, bmin, bmax);
    const GenerativeShapesResult b = generative_shapes(g, P, s.bcs, s.loads, base, s.mask, p, o, 3, bmin, bmax);
    check(a.shapes.size() == 3 && a.top_level >= 0, "three shapes, at the sturdiest level the ceiling lets run");
    check(!a.shapes.empty() && same_result(a.shapes[0].result, r), "shape 1 is today's run: the same bytes as generative_levels");
    bool twice = a.shapes.size() == b.shapes.size();
    bool reported = true;
    for (std::size_t i = 0; twice && i < a.shapes.size(); ++i) {
      const GenerativeShape &x = a.shapes[i], &y = b.shapes[i];
      twice = twice && x.recipe_json == y.recipe_json && x.same_as == y.same_as && x.overlaps == y.overlaps &&
              same_result(x.result, y.result);
      const GenerativeVersion* v = nullptr;
      for (const GenerativeVersion& c : x.result.versions)
        if (std::fabs(c.level - a.top_margin) < 1e-9) v = &c;
      if (v == nullptr) { reported = false; continue; }
      std::string overlaps;
      for (double ov : x.overlaps) overlaps += (overlaps.empty() ? "" : ", ") + std::to_string(ov).substr(0, 5);
      std::printf("        shape %d (%s, %d per short side%s): level %.2f %s, certified %.4f, share %.4f, %d iterations; %s%s%s\n",
                  x.shape, x.recipe.kind == ShapeRecipeKind::Solid ? "the loop's seed" : "holes",
                  x.recipe.holes_per_short_side, x.recipe.staggered ? ", staggered" : "", v->level,
                  v->accepted ? "accepted" : "REFUSED", v->certified_margin, v->volume_fraction, v->steps,
                  x.same_as > 0 ? ("the same as shape " + std::to_string(x.same_as) + ", not shown").c_str()
                                : (i == 0 ? "first shape" : "a new shape"),
                  overlaps.empty() ? "" : "; overlaps ", overlaps.c_str());
      if (i > 0) reported = reported && ((v->accepted && !x.overlaps.empty()) || (!v->accepted && !v->reason.empty()));
    }
    check(twice, "each recipe run twice gives the same bytes (the designs, margins, overlaps and verdicts)");
    check(reported, "every later shape is reported at the sturdiest level: its overlaps, or its refusal");
    std::printf("%s (%d failed), %.1f s\n", g_fail == 0 ? "PASS" : "FAIL", g_fail,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return g_fail == 0 ? 0 : 1;
  }
  std::snprintf(line, sizeof line, "ceiling (solid) margin %.4f (made 4 by construction)", r.ceiling_margin);
  check(std::fabs(r.ceiling_margin - 4.0) < 1e-6, line);
  bool lighter = r.versions.size() == 3, heavier_shipped = true;
  double last_share = 2.0;  // the last shipped level's share
  int total = 0;
  for (std::size_t i = 0; i < r.versions.size(); ++i) {
    const GenerativeVersion& v = r.versions[i];
    total += v.steps;
    std::snprintf(line, sizeof line,
                  "level %.2f: %s, certified %.4f (%.2f %% over), share kept %.4f; ended on %.4f at %.4f; %d iterations, %d raise(s), %.1f s, stop %s",
                  v.level, !v.accepted ? "REFUSED" : v.floor_limited ? "FLOOR-LIMITED" : "accepted",
                  v.certified_margin, 100.0 * (v.certified_margin / v.level - 1.0), v.volume_fraction,
                  v.ended_margin, v.ended_volume_fraction, v.steps, v.tightenings, v.seconds,
                  v.accepted ? v.stop_reason.c_str() : v.reason.c_str());
    // A level the floor keeps out of reach is refused for its "thinnest member": a
    // pass while every heavier level shipped (TOReview 2026-11-29).
    const bool thin = !v.accepted && v.reason.find("thinnest member") != std::string::npos;
    // The bar (TOReview 2026-11-29, 05:32Z): the shipped design certifies at or above
    // the level; and either the level ended done (no heavier than the ended design,
    // and the shipped or the ended design within 5 %), or it is floor-limited.
    const bool ended_done = !v.floor_limited && v.ended_margin >= v.level;
    check((thin && heavier_shipped) ||
              (v.accepted && v.certified_margin >= v.level &&
               (v.floor_limited ||
                (ended_done && v.volume_fraction <= v.ended_volume_fraction + 1e-12 &&
                 (v.certified_margin <= 1.05 * v.level || v.ended_margin <= 1.05 * v.level)))),
          line);
    heavier_shipped = heavier_shipped && v.accepted;
    if (v.accepted) {  // a floor-limited level is no heavier; any other is lighter
      if (v.floor_limited ? v.volume_fraction > last_share + 1e-12 : !(v.volume_fraction < last_share))
        lighter = false;
      last_share = v.volume_fraction;
    }
  }
  check(lighter, "three levels, each shipped one lighter than the one before (no heavier when floor-limited)");

  if (const char* dir = std::getenv("TOPOPT_GEN_DUMP")) {
    for (std::size_t i = 0; i < r.versions.size(); ++i) {
      const GenerativeVersion& v = r.versions[i];
      if (v.fill.size() != N) continue;
      std::FILE* fp = std::fopen((std::string(dir) + "/" + which + "_level_" + std::to_string(i) + ".f64").c_str(), "wb");
      if (!fp) continue;
      const int dims[3] = {g.nx, g.ny, g.nz};
      std::fwrite(dims, sizeof(int), 3, fp);
      std::fwrite(&v.certified_margin, sizeof(double), 1, fp);
      std::fwrite(&v.volume_fraction, sizeof(double), 1, fp);
      std::fwrite(v.fill.data(), sizeof(double), N, fp);
      std::fclose(fp);
    }
  }

  std::printf("%s (%d failed), %d iterations in all, %.1f s\n", g_fail == 0 ? "PASS" : "FAIL", g_fail, total,
              std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  return g_fail == 0 ? 0 : 1;
}
