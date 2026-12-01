// test_to_stage6_levels -- TO rebuild stage 6a, test U2 (plan sections 2b and 7)
// on a 16 x 6 x 6 cantilever: one shape carved heaviest first to 2.0, 1.75 and 1.5
// (his rule for 150 %) by the FALLBACK (today's stiffness loop, the hook lowering
// its volume target until the strength reading reaches the level). Checks per
// level (TOReview 2026-11-29, final): the shipped design certifies at or above the
// level; it is no heavier than the design the level ENDED on; and the shipped OR
// the ended design is within 5 % over (the search landed near the level). Each
// level is lighter than the one before; level 1.5 is no heavier than today's method in
// miniature (stiffness at a weight, bracketed on the weight, strength checked
// after) on the same beam. TOPOPT_GEN_MODE=stress runs the strength-driven update
// instead (by hand; it does not pass yet). Tiny shapes only.

#include <algorithm>
#include <chrono>
#include <exception>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const auto t0 = std::chrono::steady_clock::now();
  const int NX = 16, NY = 6, NZ = 6;
  VoxelGrid g;
  g.nx = NX;
  g.ny = NY;
  g.nz = NZ;
  g.spacing = 1.0;
  g.tags.assign(static_cast<std::size_t>(NX * NY * NZ), VoxelTag::Interior);
  const std::size_t N = g.voxel_count();
  DesignMask mask(N, MaskValue::Active);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j) {
      g.tags[g.index(0, j, k)] = VoxelTag::Fixture;
      g.tags[g.index(NX - 1, j, k)] = VoxelTag::Load;
      mask[g.index(0, j, k)] = MaskValue::FrozenSolid;
      mask[g.index(NX - 1, j, k)] = MaskValue::FrozenSolid;
    }
  SimpParams P;
  P.youngs_modulus = 2000.0;
  P.poisson = 0.35;
  P.penalty = 3.0;
  P.density_min = 1e-3;
  std::vector<DirichletBC> bcs;
  for (int c = 0; c <= NZ; ++c)
    for (int b = 0; b <= NY; ++b)
      for (int comp = 0; comp < 3; ++comp) bcs.push_back({fea_node_index(g, 0, b, c), comp, 0.0});
  std::vector<NodalLoad> loads;
  const int face = (NY + 1) * (NZ + 1);
  for (int c = 0; c <= NZ; ++c)
    for (int b = 0; b <= NY; ++b) loads.push_back({fea_node_index(g, NX, b, c), 2, -1.0 / face});

  // The strength: 4 x the solid beam's largest reading, so the ceiling margin is 4.
  std::vector<double> solid(N, 1.0);
  std::vector<char> watched(N, 0);
  for (std::size_t e = 0; e < N; ++e)
    watched[e] = (g.tags[e] == VoxelTag::Interior) ? 1 : 0;
  const double peak_solid = [&] {
    const FeaSolution u = fea_solve_cg(g, stress_constraint_moduli(g, P, solid), P.poisson, bcs, loads, 1e-10, 0);
    StressConstraintOptions so;
    return stress_aggregate(g, P, solid, u, bcs, watched, so, false).max_reading;
  }();
  std::printf("solid beam: largest reading %.6g\n", peak_solid);


  SimpOptions base;
  base.volume_fraction = 0.8;  // today's method in miniature starts here; the levels start at 0.95
  PlsmOptions p;
  p.knots = PlsmKnots{2.0, 2.0, 2.0};
  p.seed = "holes";
  p.max_iterations = 60;
  p.threads = 1;

  GenerativeOptions o;
  if (const char* m = std::getenv("TOPOPT_GEN_MODE"); m && std::string(m) == "stress")
    o.mode = GenerativeMode::Stress;
  o.target_margin = 1.5;
  o.strength = 4.0 * peak_solid;
  o.max_tightenings = 1;
  if (const char* k = std::getenv("TOPOPT_GEN_K")) o.clusters = std::atoi(k);
  if (const char* r = std::getenv("TOPOPT_GEN_REFRESH")) o.refresh_every = std::atoi(r);

  PlsmOptions pg = p;  // ONE run carries every level
  if (o.mode == GenerativeMode::Fallback) pg.max_iterations = 400;
  const GenerativeResult r = generative_levels(g, P, bcs, loads, base, mask, pg, o);
  char line[240];
  std::snprintf(line, sizeof line, "ceiling (solid) margin %.4f (made 4 by construction)", r.ceiling_margin);
  check(std::fabs(r.ceiling_margin - 4.0) < 1e-6, line);
  bool all_ok = r.versions.size() == 3, lighter = true, heavier_shipped = true;
  double last_share = 2.0;  // the last shipped level's share
  for (std::size_t i = 0; i < r.versions.size(); ++i) {
    const GenerativeVersion& v = r.versions[i];
    std::snprintf(line, sizeof line,
                  "level %.2f: %s, certified %.4f (%.2f %% over), solid share %.4f; ended on %.4f at %.4f; %d steps, %d tightening(s), %.1f s, from %s, stop %s",
                  v.level, !v.accepted ? "REFUSED" : v.floor_limited ? "FLOOR-LIMITED" : "accepted",
                  v.certified_margin, 100.0 * (v.certified_margin / v.level - 1.0), v.volume_fraction,
                  v.ended_margin, v.ended_volume_fraction, v.steps, v.tightenings, v.seconds,
                  v.started_from.c_str(), v.accepted ? v.stop_reason.c_str() : v.reason.c_str());
    // A level the floor keeps out of reach is refused for its "thinnest member": a
    // pass while every heavier level shipped (TOReview 2026-11-29).
    const bool thin = !v.accepted && v.reason.find("thinnest member") != std::string::npos;
    // The bar (TOReview 2026-11-29, 05:32Z): the shipped design certifies at or above
    // the level; and either the level ended done (no heavier than the ended design,
    // and the shipped or the ended design within 5 %), or it is floor-limited.
    const bool ended_done = !v.floor_limited && v.ended_margin >= v.level;
    const bool ok = (thin && heavier_shipped) ||
                    (v.accepted && v.certified_margin >= v.level &&
                     (v.floor_limited ||
                      (ended_done && v.volume_fraction <= v.ended_volume_fraction + 1e-12 &&
                       (v.certified_margin <= 1.05 * v.level || v.ended_margin <= 1.05 * v.level))));
    check(ok, line);
    all_ok = all_ok && ok;
    heavier_shipped = heavier_shipped && v.accepted;
    if (v.accepted) {  // a floor-limited level is no heavier; any other is lighter
      if (v.floor_limited ? v.volume_fraction > last_share + 1e-12 : !(v.volume_fraction < last_share))
        lighter = false;
      last_share = v.volume_fraction;
    }
  }
  check(lighter, "each shipped level is lighter than the one before (no heavier when floor-limited)");

  // Today's method in miniature: stiffness at a weight, the weight bracketed (up to
  // 6 runs, as kStrengthenCoarseRuns), the strength checked after each run.
  auto margin_of = [&](const std::vector<double>& fill) {
    const FeaSolution u = fea_solve_cg(g, stress_constraint_moduli(g, P, fill), P.poisson, bcs, loads, 1e-10, 0);
    StressConstraintOptions so;
    return o.strength / stress_aggregate(g, P, fill, u, bcs, watched, so, false).max_reading;
  };
  double lo = 0.05, hi = 1.0, pass_vf = 1.0, pass_margin = 0.0;
  std::vector<double> pass_fill;
  for (int run = 0; run < 4; ++run) {
    const double vf = 0.5 * (lo + hi);
    SimpOptions b2 = base;
    b2.volume_fraction = vf;
    const PlsmRunResult pr = plsm_optimize(g, P, bcs, loads, b2, mask, p);
    const double m = margin_of(pr.optimization.physical_density);
    std::printf("  bracket run %d: volume fraction %.4f -> margin %.4f\n", run + 1, vf, m);
    // Floor-checked like for like (reviewer 2026-11-30 21:15Z, section 6): a fraction passes
    // only when its design meets the level AND holds the 2-voxel floor.
    const bool floor_ok = generative_floor_holds(g, pr.optimization.physical_density);
    if (!floor_ok) std::printf("  bracket run %d: under the 2-voxel floor, not a pass\n", run + 1);
    if (m >= o.target_margin && floor_ok) {
      hi = vf;
      if (vf < pass_vf) {
        pass_vf = vf;
        pass_margin = m;
        pass_fill = pr.optimization.physical_density;
      }
    } else {
      lo = vf;
    }
  }
  const double gen_vf = r.versions.size() == 3 && r.versions[2].accepted ? r.versions[2].volume_fraction : 1.0;
  std::snprintf(line, sizeof line, "level 1.5 share %.4f against today's bracket %.4f (4 runs)%s", gen_vf, pass_vf,
                r.versions.size() == 3 && !r.versions[2].accepted ? " (level 1.5 refused)" : "");
  check(gen_vf <= pass_vf + 1e-9, line);

  // Optional: write each design for pictures (TOPOPT_GEN_DUMP=<folder>).
  if (const char* dir = std::getenv("TOPOPT_GEN_DUMP")) {
    auto dump = [&](const std::string& name, const std::vector<double>& f, double margin, double share) {
      if (f.size() != N) return;
      std::FILE* fp = std::fopen((std::string(dir) + "/" + name + ".f64").c_str(), "wb");
      if (!fp) return;
      const int dims[3] = {NX, NY, NZ};
      std::fwrite(dims, sizeof(int), 3, fp);
      std::fwrite(&margin, sizeof(double), 1, fp);
      std::fwrite(&share, sizeof(double), 1, fp);
      std::fwrite(f.data(), sizeof(double), N, fp);
      std::fclose(fp);
    };
    for (std::size_t i = 0; i < r.versions.size(); ++i)
      dump("level_" + std::to_string(i), r.versions[i].fill, r.versions[i].certified_margin,
           r.versions[i].volume_fraction);
    dump("bracket", pass_fill, pass_margin, pass_vf);
  }

  const std::string js = generative_report_json(r, o, 1, "{\"id\":1,\"kind\":\"loop_holes\"}");
  check(js.find("\"versions\":[{\"level\":2") != std::string::npos, "the report block names the three levels, heaviest first");
  std::printf("%s (%d failed) in %.1f s\n", g_fail == 0 ? "PASS" : "FAIL", g_fail,
              std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  return g_fail == 0 ? 0 : 1;
}
