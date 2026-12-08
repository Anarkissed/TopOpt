// test_not_held — release 29, F1: a piece is held only when it reaches a support.
//
// analyze_fixed_design refuses, BEFORE any solve, a solve whose element pieces reach
// no anchor (i) or that leaves a loaded piece reaching no anchor (ii), and returns
// exactly a non-convergent result with `not_held` naming the rule. F1b (a part that
// moves more than kDisplacementSanityRatio times its own size) is applied by
// analyze_job alone, on the binary re-check; here its decision function is tested
// alone. Made grids only, at h = 1 mm, through the production solver config
// (configure_production_options), as analyze_job runs it.
//
// The pins of the held cases (A, B, A2, D, E1, K) were read on the base build
// (4ce123c2, the same made cases in a scratch program, stage 1b of the F1/F2 work):
// the rule must leave every held solve as it was. K is the guard for the optimiser:
// a DENSITY solve with a printed crumb joined to the held body only through floor
// elements, under self-weight. The floor elements join the domain into one piece,
// so the solve is the same as before, to the bit (K runs first in this process, as
// it ran first in the base program, so the solver's carried Krylov space is empty
// for both). The other held cases follow other solves in this process, so they are
// pinned to 1e-9 relative, not to the bit.
//
// What the refusals cost: before the rule, C, E and F ran the CG to its cap (13 to
// 56 s each, stage 1b) and came out non-convergent. Now no solve runs.

#include "topopt/analyze.hpp"
#include "topopt/fea.hpp"
#include "topopt/materials.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/production.hpp"
#include "topopt/simp.hpp"
#include "topopt/voxel.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace topopt;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                          \
  do {                                                            \
    ++g_checks;                                                   \
    if (!(cond)) {                                                \
      ++g_failures;                                               \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                             \
  } while (0)

namespace {

VoxelGrid make_grid(int nx, int ny, int nz) {
  VoxelGrid g;
  g.nx = nx;
  g.ny = ny;
  g.nz = nz;
  g.spacing = 1.0;
  g.origin = Vec3{0.0, 0.0, 0.0};
  g.tags.assign(static_cast<std::size_t>(nx) * ny * nz, VoxelTag::Interior);
  return g;
}
void clamp_node(std::vector<DirichletBC>& b, int n) {
  for (int c = 0; c < 3; ++c) b.push_back({n, c, 0.0});
}
// The x = 0 face's nodes with z index in [c0, c1].
void clamp_x0(const VoxelGrid& g, std::vector<DirichletBC>& b, int c0, int c1) {
  for (int c = c0; c <= c1; ++c)
    for (int bb = 0; bb <= g.ny; ++bb) clamp_node(b, fea_node_index(g, 0, bb, c));
}
std::vector<int> tip_nodes(const VoxelGrid& g, int c0, int c1) {
  std::vector<int> n;
  for (int c = c0; c <= c1; ++c)
    for (int bb = 0; bb <= g.ny; ++bb) n.push_back(fea_node_index(g, g.nx, bb, c));
  return n;
}
void tag_layer_x(VoxelGrid& g, int i, VoxelTag t, int k0, int k1) {
  for (int k = k0; k <= k1; ++k)
    for (int j = 0; j < g.ny; ++j)
      if (g.tags[g.index(i, j, k)] != VoxelTag::Empty) g.tags[g.index(i, j, k)] = t;
}

struct Case {
  VoxelGrid g;
  std::vector<DirichletBC> bcs;
  bool self_weight = false;
  bool tip = false;
  double tip_scale = 1.0;
  std::vector<int> tips;
  bool density_field = false;  // K
};

Case cantilever(int nx, int ny, int nz, bool tip, double scale) {
  Case c;
  c.g = make_grid(nx, ny, nz);
  clamp_x0(c.g, c.bcs, 0, nz);
  tag_layer_x(c.g, 0, VoxelTag::Fixture, 0, nz - 1);
  if (tip) {
    c.tip = true;
    c.tip_scale = scale;
    c.tips = tip_nodes(c.g, 0, nz);
    tag_layer_x(c.g, nx - 1, VoxelTag::Load, 0, nz - 1);
  } else {
    c.self_weight = true;
  }
  return c;
}

struct Run {
  FixedDesignAnalysis a;
  double ms = 0.0;
};

struct Env {
  Material mat;
  MinimizePlasticOptions options;
  KnockdownSpec kd;
};

Run run_case(const Env& env, const Case& cs) {
  const VoxelGrid& g = cs.g;
  SimpParams params;
  params.youngs_modulus = env.mat.youngs_modulus_mpa;
  params.poisson = env.mat.poisson;
  params.penalty = 3.0;
  std::vector<double> density(g.voxel_count(), 0.0);
  double printed = 0.0;
  for (int k = 0; k < g.nz; ++k)
    for (int j = 0; j < g.ny; ++j)
      for (int i = 0; i < g.nx; ++i) {
        const std::size_t idx = g.index(i, j, k);
        if (g.tags[idx] == VoxelTag::Empty) continue;
        double rho = 1.0;
        if (cs.density_field) {
          const bool body = i < 18;
          const bool crumb = i >= 20 && i <= 21 && j >= 5 && j <= 6 && k >= 5 && k <= 6;
          rho = (body || crumb) ? 1.0 : 1e-3;
        }
        density[idx] = rho;
        if (rho > 0.5) printed += 1.0;
      }
  const bool load_path_ok = load_path_connected(g, density, 0.5);
  auto loads_for = [&](double tip_total) {
    std::vector<NodalLoad> l;
    if (cs.self_weight)
      l = self_weight_loads(g, env.mat.density_g_cm3, env.options.gravity,
                            env.options.gravity_direction);
    if (cs.tip)
      for (int n : cs.tips)
        l.push_back({n, 2, -tip_total / static_cast<double>(cs.tips.size())});
    return l;
  };
  auto analyze = [&](const std::vector<NodalLoad>& l) {
    return analyze_fixed_design(g, params, density, cs.bcs, l, env.mat, Vec3{0.0, 0.0, 1.0},
                                env.options.simp.cg_tolerance,
                                env.options.simp.cg_max_iterations, env.options.simp.solver,
                                env.options.margin_stop, env.kd, load_path_ok, printed);
  };
  double tip_total = 0.0;
  if (cs.tip) {  // the near-margin load: margin_effective 1.6 (stage 1b's calibration)
    const FixedDesignAnalysis probe = analyze(loads_for(1.0));
    tip_total = probe.margin_effective / 1.6 * cs.tip_scale;
  }
  const std::vector<NodalLoad> l = loads_for(tip_total);
  Run r;
  const auto t0 = std::chrono::steady_clock::now();
  r.a = analyze(l);
  r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  return r;
}

bool near(double a, double b) { return std::fabs(a - b) <= 1e-9 * std::fabs(b); }

void check_refused(const Run& r, int rule, const char* name) {
  char m[200];
  std::snprintf(m, sizeof m, "%s: refused as not held, rule %d", name, rule);
  CHECK(r.a.not_held == rule, m);
  std::snprintf(m, sizeof m, "%s: refused like a non-convergent solve (accepted false)", name);
  CHECK(r.a.non_convergent && !r.a.accepted, m);
  std::snprintf(m, sizeof m, "%s: no solve ran (0 CG iterations, every field empty)", name);
  CHECK(r.a.solve_iterations == 0 && r.a.non_convergent_iteration == 0 &&
            r.a.displacement_field.empty() && r.a.von_mises_field.empty(),
        m);
  std::snprintf(m, sizeof m, "%s: refused at once (under 2 s; it ran 13-56 s to the CG cap)",
                name);
  CHECK(r.ms < 2000.0, m);
}

void check_held(const Run& r, double margin_pin, const char* name) {
  char m[200];
  std::snprintf(m, sizeof m, "%s: held, accepted, margin as on the base build", name);
  CHECK(r.a.not_held == 0 && !r.a.non_convergent && r.a.accepted &&
            near(r.a.margin_effective, margin_pin),
        m);
}

}  // namespace

int main() {
  Env env;
  try {
    env.mat = load_materials_file(MATERIALS_JSON_PATH).at("PLA");
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL: could not load materials.json: %s\n", e.what());
    return 1;
  }
  configure_production_options(env.options);
  env.options.gravity = 9810.0 * 1e-9;  // the demo job's gravity, as analyze_job sets it
  env.options.gravity_direction = Vec3{0.0, 0.0, -1.0};
  env.kd = knockdown_spec_for(env.options);

  // K FIRST (see the header): the density solve with a crumb joined only through floor
  // elements is the same solve as on the base build, to the bit.
  {
    Case k;
    k.g = make_grid(24, 12, 12);
    k.self_weight = true;
    k.density_field = true;
    clamp_x0(k.g, k.bcs, 0, 12);
    tag_layer_x(k.g, 0, VoxelTag::Fixture, 0, 11);
    const Run r = run_case(env, k);
    CHECK(r.a.not_held == 0 && !r.a.non_convergent && r.a.accepted,
          "K: a crumb joined through floor elements: held, accepted (the floor joins it)");
    CHECK(r.a.margin_effective == 34491.263128381812,
          "K: margin exactly as on the base build (34491.263128381812)");
    CHECK(r.a.solve_iterations == 42, "K: 42 CG iterations, as on the base build");
  }

  // (i) no piece reaches an anchor.
  {
    Case c;  // C: no BCs at all, self-weight
    c.g = make_grid(24, 12, 12);
    c.self_weight = true;
    check_refused(run_case(env, c), kNotHeldNoAnchor, "C (no BCs, self-weight)");
  }
  {
    Case c0;  // C0: no BCs, no load
    c0.g = make_grid(24, 12, 12);
    check_refused(run_case(env, c0), kNotHeldNoAnchor, "C0 (no BCs, no load)");
  }
  {
    Case f;  // F: BCs on the x = 0 face, the printed body only at x >= 6 (no node shared)
    f.g = make_grid(30, 12, 12);
    f.self_weight = true;
    for (int k = 0; k < 12; ++k)
      for (int j = 0; j < 12; ++j)
        for (int i = 0; i < 6; ++i) f.g.tags[f.g.index(i, j, k)] = VoxelTag::Empty;
    clamp_x0(f.g, f.bcs, 0, 12);
    check_refused(run_case(env, f), kNotHeldNoAnchor, "F (BCs away from the body)");
  }
  // (ii) a loaded piece reaches no anchor; an unloaded one stays.
  auto held_plus_floating = [](bool weight) {
    Case e;  // held block z 0..11, a 2-layer gap, a floating block z 14..25
    e.g = make_grid(24, 12, 26);
    for (int k = 12; k <= 13; ++k)
      for (int j = 0; j < 12; ++j)
        for (int i = 0; i < 24; ++i) e.g.tags[e.g.index(i, j, k)] = VoxelTag::Empty;
    clamp_x0(e.g, e.bcs, 0, 12);
    tag_layer_x(e.g, 0, VoxelTag::Fixture, 0, 11);
    if (weight) {
      e.self_weight = true;
    } else {
      e.tip = true;
      e.tips = tip_nodes(e.g, 0, 12);
      tag_layer_x(e.g, 23, VoxelTag::Load, 0, 11);
    }
    return e;
  };
  check_refused(run_case(env, held_plus_floating(true)), kNotHeldLoadedPiece,
                "E (held + floating block, self-weight)");

  // Held: unchanged (pins from the base build).
  const Run a = run_case(env, cantilever(24, 12, 12, true, 1.0));
  check_held(a, 1.5999999999999988, "A (cantilever, tip load near the margin)");
  check_held(run_case(env, cantilever(24, 12, 12, false, 1.0)), 34492.472058552725,
             "B (cantilever, self-weight)");
  check_held(run_case(env, cantilever(48, 4, 4, true, 1.0)), 1.5999999999994483,
             "A2 (slender beam, tip load near the margin)");
  {
    Case d;  // D: clamped on one row of nodes (the x = 0, y = 0 edge), self-weight
    d.g = make_grid(24, 12, 12);
    d.self_weight = true;
    for (int c = 0; c <= 12; ++c) clamp_node(d.bcs, fea_node_index(d.g, 0, 0, c));
    check_held(run_case(env, d), 2527.9336451060326, "D (held on one edge row)");
  }
  {
    const Run e1 = run_case(env, held_plus_floating(false));
    check_held(e1, 1.6000000000000245, "E1 (held + an UNLOADED floating block: stays)");
    CHECK(near(e1.a.margin_effective, a.a.margin_effective),
          "E1: the same margin as A (the floating block carries nothing)");
  }
  {
    // A2 x 10: held, converged, fails on stress, and keeps that reason (moves 1.08 x its
    // size, far under the bound).
    const Run r = run_case(env, cantilever(48, 4, 4, true, 10.0));
    CHECK(r.a.not_held == 0 && !r.a.non_convergent && !r.a.accepted &&
              near(r.a.margin_effective, 0.16000000000180387),
          "A2x10: not accepted on stress, not refused as not held");
  }

  // F1b, the bound's decision alone. No made solve reaches it: held made parts read
  // 0.012 to 1.08 times their size (stage 1b), and an unheld body never converges.
  CHECK(!displacement_beyond_sanity(9.9, 1.0), "F1b: 9.9 times the size is not refused");
  CHECK(displacement_beyond_sanity(10.1, 1.0), "F1b: 10.1 times the size is refused");
  CHECK(kDisplacementSanityRatio == 10.0, "F1b: the bound is ten times the size");

  // The reasons, word for word.
  CHECK(std::string(not_held_reason(kNotHeldNoAnchor)) == "not held: the part reaches no anchor",
        "reason (i)");
  CHECK(std::string(not_held_reason(kNotHeldLoadedPiece)) ==
            "not held: a loaded piece reaches no anchor",
        "reason (ii)");
  CHECK(std::string(not_held_reason(kNotHeldMovesTooFar)) ==
            "not held: the part moves more than ten times its own size under the load",
        "reason (F1b)");

  std::printf("test_not_held: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
