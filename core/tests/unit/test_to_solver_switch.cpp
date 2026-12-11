// TO stage 5, section 4: THE PER-SOLVE COARSE-GRID SWITCH (on by default, the
// maintainer's word 2026-11-28; fea_set_mg_coarse_switch). Each multigrid solve
// starts on the halved (geometric) hierarchy; when, from its second 10-cycle
// window on, it is predicted to need 100 or more cycles still, the algebraic
// hierarchy is built beside it and the same solve restarts from its iterate on
// that one. Tests select a fixed attempt cycle K or another window through the
// tests-only mg_set_tuning.
//
// Checks:
//   * the switch is ON by default, and the settings snapshot carries it;
//   * a plain, firmly held block (where the halved grid is the right one) never
//     switches, and gives the same bytes as the switch turned off;
//   * a thin-walled bracket switched at K = 5 converges on multigrid and matches
//     a tight Jacobi-CG reference in the energy norm; a repeat gives identical
//     bytes (no state crosses solves);
//   * a REFUSED algebraic hierarchy leaves the solve exactly as it was (the same
//     PCG carries on: identical bytes and cycles, the attempt reported as -K);
//   * round 3: the dilute design (the halved grid near its finish) does not
//     switch, same bytes; the loose loaded cube (far from its finish) switches
//     and saves cycles.

#include "topopt/fea.hpp"
#include "topopt/voxel.hpp"

#include "fea/fea_matfree.hpp"
#include "fea/algebraic_coarsen.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace topopt;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                           \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(cond)) {                                                 \
      ++g_failures;                                                \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                              \
  } while (0)

namespace {

struct Case {
  VoxelGrid g;
  std::vector<double> E;
  std::vector<DirichletBC> bcs;
  std::vector<NodalLoad> loads;
};

void hold_floor_press_top(Case& c, int comp, double total) {
  const VoxelGrid& g = c.g;
  for (int j = 0; j <= g.ny; ++j)
    for (int i = 0; i <= g.nx; ++i)
      for (int k = 0; k < 3; ++k) c.bcs.push_back({fea_node_index(g, i, j, 0), k, 0.0});
  const double per = total / ((g.nx + 1.0) * (g.ny + 1.0));
  for (int j = 0; j <= g.ny; ++j)
    for (int i = 0; i <= g.nx; ++i) c.loads.push_back({fea_node_index(g, i, j, g.nz), comp, per});
}

Case plain_block() {
  Case c;
  c.g.nx = 24; c.g.ny = 16; c.g.nz = 24;
  c.g.spacing = 1.0;
  c.g.origin = Vec3{0.0, 0.0, 0.0};
  c.g.tags.assign(static_cast<std::size_t>(c.g.nx) * c.g.ny * c.g.nz, VoxelTag::Interior);
  c.E.assign(c.g.tags.size(), 1000.0);
  hold_floor_press_top(c, 0, 10.0);
  return c;
}

// A base plate with a hole and a two-voxel upright wall, graded modulus: the
// thin-walled shape the halved grid cannot follow.
Case bracket() {
  Case c;
  c.g.nx = 40; c.g.ny = 24; c.g.nz = 30;
  c.g.spacing = 1.0;
  c.g.origin = Vec3{0.0, 0.0, 0.0};
  c.g.tags.assign(static_cast<std::size_t>(c.g.nx) * c.g.ny * c.g.nz, VoxelTag::Empty);
  c.E.assign(c.g.tags.size(), 0.0);
  for (int k = 0; k < c.g.nz; ++k)
    for (int j = 0; j < c.g.ny; ++j)
      for (int i = 0; i < c.g.nx; ++i) {
        const bool plate = k < 4 && ((i - 30) * (i - 30) + (j - 12) * (j - 12) >= 16);
        const bool wall = i >= 10 && i < 12;
        if (plate || wall) {
          c.g.tags[c.g.index(i, j, k)] = VoxelTag::Interior;
          c.E[c.g.index(i, j, k)] = 1000.0 * (1.0 + 0.5 * std::sin(0.3 * i + 0.2 * j + 0.1 * k));
        }
      }
  for (int j = 0; j <= c.g.ny; ++j)
    for (int i = 0; i <= c.g.nx; ++i)
      for (int k = 0; k < 3; ++k) c.bcs.push_back({fea_node_index(c.g, i, j, 0), k, 0.0});
  for (int j = 0; j <= c.g.ny; ++j) c.loads.push_back({fea_node_index(c.g, 11, j, c.g.nz), 0, 0.05});
  return c;
}

constexpr double kSolid = 1000.0;
constexpr double kVoid = 1e-9 * kSolid;
void box(Case& c, int nx, int ny, int nz, VoxelTag fill, double e) {
  c.g.nx = nx; c.g.ny = ny; c.g.nz = nz;
  c.g.spacing = 1.0;
  c.g.origin = Vec3{0.0, 0.0, 0.0};
  c.g.tags.assign(static_cast<std::size_t>(nx) * ny * nz, fill);
  c.E.assign(c.g.tags.size(), e);
}
void press_top(Case& c, int comp, double total) {
  const double per = total / ((c.g.nx + 1.0) * (c.g.ny + 1.0));
  for (int j = 0; j <= c.g.ny; ++j)
    for (int i = 0; i <= c.g.nx; ++i) c.loads.push_back({fea_node_index(c.g, i, j, c.g.nz), comp, per});
}
// From test_to_solver_shapes: a mid-run density field held at four feet (the
// halved grid finishes it in about 60 cycles), and the same with a loaded cube
// cut loose (the halved grid needs hundreds).
Case dilute() {
  Case c;
  box(c, 32, 16, 32, VoxelTag::Interior, kVoid);
  const int cx[2] = {3, 27}, cy[2] = {2, 12};
  for (int k = 0; k < c.g.nz; ++k)
    for (int j = 0; j < c.g.ny; ++j)
      for (int i = 0; i < c.g.nx; ++i) {
        bool s = k >= c.g.nz - 2;
        for (int a = 0; a < 2; ++a)
          for (int b = 0; b < 2; ++b)
            if (i >= cx[a] && i < cx[a] + 2 && j >= cy[b] && j < cy[b] + 2) s = true;
        for (int b = 0; b < 2; ++b)
          if (j >= cy[b] && j < cy[b] + 2) {
            const int up = 3 + (24 * k) / c.g.nz, down = 28 - (24 * k) / c.g.nz;
            if (std::abs(i - up) <= 1 || std::abs(i - down) <= 1) s = true;
          }
        if (s) c.E[c.g.index(i, j, k)] = kSolid;
      }
  for (int a = 0; a < 2; ++a)
    for (int b = 0; b < 2; ++b)
      for (int j = cy[b]; j <= cy[b] + 2; ++j)
        for (int i = cx[a]; i <= cx[a] + 2; ++i)
          for (int d = 0; d < 3; ++d) c.bcs.push_back({fea_node_index(c.g, i, j, 0), d, 0.0});
  press_top(c, 2, -10.0);
  return c;
}

Case loose() {
  Case c = dilute();
  for (int k = 14; k < 19; ++k)
    for (int j = 6; j < 10; ++j)
      for (int i = 14; i < 18; ++i) c.E[c.g.index(i, j, k)] = kSolid;
  for (int j = 6; j <= 10; ++j)
    for (int i = 14; i <= 18; ++i) c.loads.push_back({fea_node_index(c.g, i, j, 19), 2, -0.01});
  return c;
}

struct Run {
  bool ok = false;
  FeaSolution sol;
  CgInfo info;
};

// A setting: the switch on or off; on, `k` > 0 attempts at cycle k, otherwise
// the default rule, with `win` / `min_left` overriding its window and minimum
// when >= 0.
struct Setting {
  bool on = true;
  int k = 0;
  int win = -1;
  double min_left = -1.0;
  const char* name = "";
};
const Setting kOff{false, 0, -1, -1.0, "off"};
const Setting kAuto{true, 0, -1, -1.0, "auto"};

Run solve(const Case& c, const Setting& s) {
  Run r;
  fea_detail::MgTuning t;  // the shipped defaults (cheb:2)
  t.coarse_switch_cycles = s.k;
  if (s.win >= 0) t.coarse_switch_window = s.win;
  if (s.min_left >= 0.0) t.coarse_switch_min_remaining = s.min_left;
  fea_detail::mg_set_tuning(t);
  const bool prev = fea_set_mg_coarse_switch(s.on);
  fea_matfree_reset_mg_stagnation_latch();
  try {
    FeaLoosePieceRuleOff loose_rule_off;
    r.sol = fea_solve_mgcg_matfree(c.g, c.E, 0.39, c.bcs, c.loads, 1e-6, 20000, &r.info, nullptr, nullptr);
    r.ok = true;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "  %s threw: %s\n", s.name, e.what());
  }
  fea_set_mg_coarse_switch(prev);
  fea_detail::mg_reset_tuning();
  return r;
}

bool same_bytes(const FeaSolution& a, const FeaSolution& b) {
  return a.u.size() == b.u.size() && std::memcmp(a.u.data(), b.u.data(), a.u.size() * sizeof(double)) == 0;
}

double dot(const std::vector<double>& a, const std::vector<double>& b) {
  double s = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
  return s;
}

}  // namespace

int main() {
  const int prev_threads = fea_set_matfree_threads(1);
  CHECK(fea_mg_coarse_switch_enabled(), "the switch is ON by default");
  CHECK(SolverSettings{}.mg_coarse_switch, "SolverSettings defaults to the switch on");
  {
    const bool prev = fea_set_mg_coarse_switch(false);
    CHECK(!fea_current_solver_settings().mg_coarse_switch, "the settings snapshot carries the switch off");
    fea_set_mg_coarse_switch(prev);
    CHECK(fea_current_solver_settings().mg_coarse_switch, "and on again");
  }
  {
    // The reviewer's condition after release 25: the 2x bottom is for a STALLED chain only.
    using fea_detail::alg_bottom_fits;
    const int cap = fea_detail::kAlgCoarseDofCapMirror;
    CHECK(fea_detail::kAlgBottomCap == 2 * cap, "the stalled bottom cap is 2x the plain cap");
    CHECK(alg_bottom_fits(cap, false), "a chain that is not stalled may end on the plain cap");
    CHECK(!alg_bottom_fits(cap + 1, false), "a chain that is not stalled may NOT end one DOF above the plain cap");
    CHECK(!alg_bottom_fits(2 * cap, false), "a chain that is not stalled may NOT end on 2x the cap");
    CHECK(alg_bottom_fits(6239, true), "a stalled chain may end on Stand v4 solve 2's 6,239-DOF bottom");
    CHECK(alg_bottom_fits(2 * cap, true), "a stalled chain may end on 2x the cap");
    CHECK(!alg_bottom_fits(2 * cap + 1, true), "a stalled chain may NOT end above 2x the cap");
  }
  {
    const Case c = plain_block();
    const Run plain = solve(c, kOff);
    const Run sw = solve(c, Setting{true, 30, -1, -1.0, "K=30"});
    CHECK(plain.ok && sw.ok, "the plain block solves");
    CHECK(!sw.info.coarse_switched, "the plain block never switches (it finishes on the halved grid)");
    CHECK(same_bytes(plain.sol, sw.sol), "on the plain block the switch changes no byte");
    std::printf("plain block: %d cycles without the switch, %d with (switched %s)\n", plain.info.iterations,
                sw.info.iterations, sw.info.coarse_switched ? "yes" : "no");
    const Run au = solve(c, kAuto);
    CHECK(au.ok && !au.info.coarse_switched, "default rule: the plain block never switches");
    CHECK(same_bytes(plain.sol, au.sol), "default rule: on the plain block no byte changes");
  }
  {
    const Case c = bracket();
    FeaSolution ref;
    CgInfo rinfo;
    {
      FeaLoosePieceRuleOff loose_rule_off;
      ref = fea_solve_cg_matfree(c.g, c.E, 0.39, c.bcs, c.loads, 1e-11, 400000, &rinfo, nullptr, nullptr);
    }
    const Setting k5{true, 5, -1, -1.0, "K=5"};
    const Run geo = solve(c, kOff);
    const Run sw = solve(c, k5);
    const Run sw2 = solve(c, k5);
    const Run off = solve(c, kOff);
    CHECK(sw.ok && sw.info.used_multigrid, "the bracket converges on multigrid with the switch");
    CHECK(sw.info.coarse_switched, "the bracket switches to the algebraic level 1 after 5 cycles");
    CHECK(sw.info.coarse_switch_cycles == 5, "the switch decision comes after exactly K cycles");
    CHECK(same_bytes(sw.sol, sw2.sol), "a repeat gives identical bytes");
    CHECK(!off.info.coarse_switched && same_bytes(geo.sol, off.sol), "with the switch off nothing switches");
    std::vector<double> d(ref.u.size());
    for (std::size_t i = 0; i < d.size(); ++i) d[i] = sw.sol.u[i] - ref.u[i];
    const std::vector<double> Kd = fea_matfree_apply(c.g, c.E, 0.39, d);
    const std::vector<double> Kr = fea_matfree_apply(c.g, c.E, 0.39, ref.u);
    const double en = std::sqrt(std::max(0.0, dot(d, Kd)) / std::max(1e-300, dot(ref.u, Kr)));
    CHECK(en < 1e-4, "the switched answer matches the tight reference (energy norm)");
    std::printf("bracket: halved grid alone %d cycles; switched at K = 5: %d (5 halved + %d algebraic), energy diff %.1e\n",
                geo.info.iterations, sw.info.iterations, sw.info.iterations - sw.info.coarse_switch_cycles, en);
    // The default rule: this small bracket converges fast on the halved grid, so
    // no checkpoint predicts 100 cycles left and the bytes are those of the switch off.
    const Run au = solve(c, kAuto);
    CHECK(au.ok && !au.info.coarse_switched && same_bytes(geo.sol, au.sol),
          "default rule: a part the halved grid suits never switches, same bytes");
    // Round 3: the first window is never judged, so a 5-cycle window with no minimum
    // forces the first JUDGED checkpoint (cycle 10) to switch
    const Setting forced{true, 0, 5, 0.0, "window 5, minimum 0"};
    const Run af = solve(c, forced);
    CHECK(af.ok && af.info.used_multigrid && af.info.coarse_switched && af.info.coarse_switch_cycles == 10,
          "default rule: the first judged checkpoint switches at exactly that cycle");
    std::vector<double> d2(ref.u.size());
    for (std::size_t i = 0; i < d2.size(); ++i) d2[i] = af.sol.u[i] - ref.u[i];
    const std::vector<double> Kd2 = fea_matfree_apply(c.g, c.E, 0.39, d2);
    const double en2 = std::sqrt(std::max(0.0, dot(d2, Kd2)) / std::max(1e-300, dot(ref.u, Kr)));
    CHECK(en2 < 1e-4, "default rule: the switched answer matches the tight reference");
    // The algebraic hierarchy refused at the attempt -> the same solve carries on.
    fea_detail::g_test_refuse_algebraic = true;
    const Run rf = solve(c, k5);
    const Run rfa = solve(c, forced);
    fea_detail::g_test_refuse_algebraic = false;
    CHECK(rf.ok && !rf.info.coarse_switched && rf.info.coarse_switch_cycles == -5,
          "refused at K = 5: no switch, the attempt reported as -5");
    CHECK(same_bytes(geo.sol, rf.sol) && rf.info.iterations == geo.info.iterations,
          "refused: identical bytes and cycles to the solve without the switch");
    CHECK(rfa.ok && !rfa.info.coarse_switched && same_bytes(geo.sol, rfa.sol),
          "refused under the default rule: identical bytes to the solve without the switch");
    std::printf("bracket, refused at K = 5: %d cycles (no switch: %d), same bytes %s\n", rf.info.iterations,
                geo.info.iterations, same_bytes(geo.sol, rf.sol) ? "yes" : "no");
    std::printf("bracket, default rule: %d cycles (switched %s); forced at the first checkpoint: %d (10 halved + %d algebraic), energy diff %.1e\n",
                au.info.iterations, au.info.coarse_switched ? "yes" : "no", af.info.iterations,
                af.info.iterations - af.info.coarse_switch_cycles, en2);
  }
  {
    // ROUND 3: the default rule skips the first window (the residual rises there on
    // most solves) and switches only when, at the best recent pace, >= 100 more
    // cycles are needed.
    const Case d = dilute();
    const Run d0 = solve(d, kOff);
    const Run da = solve(d, kAuto);
    CHECK(d0.ok && da.ok && !da.info.coarse_switched && same_bytes(d0.sol, da.sol),
          "round 3: the dilute design (halved grid near its finish) does not switch, same bytes");
    const Case l = loose();
    const Run l0 = solve(l, kOff);
    const Run la = solve(l, kAuto);
    CHECK(l0.ok && la.ok && la.info.coarse_switched && la.info.iterations < l0.info.iterations,
          "round 3: the loose loaded cube (halved grid far from its finish) switches and saves cycles");
    std::printf("round 3: dilute %d cycles, default rule %d (switched %s); loose %d cycles, default rule %d (switched %s at %d)\n",
                d0.info.iterations, da.info.iterations, da.info.coarse_switched ? "yes" : "no",
                l0.info.iterations, la.info.iterations, la.info.coarse_switched ? "yes" : "no",
                la.info.coarse_switch_cycles);
  }
  fea_set_matfree_threads(prev_threads);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
