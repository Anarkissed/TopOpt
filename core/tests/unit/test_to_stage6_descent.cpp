// test_to_stage6_descent -- TO rebuild stage 6a first release (plan section 2b):
// the fallback's descent, hold, raise and certify rules, and the three levels
// carried on heaviest first, on a STAND-IN for the loop. The stand-in pins the
// volume to the target each iteration, lets the shape catch up half the gap per
// iteration, and reads a monotone margin against volume (margin = a v^1.5).
// No solver; milliseconds.

#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include "topopt/generative_descent.hpp"

using namespace topopt;

static int g_fail = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_fail;
}

struct StandIn {
  std::function<double(double)> margin;            // of the shape's volume
  std::function<double(double)> movement;          // empty: not read
  double drift = 0.0;   // the margin sags by this share while a target is held
  std::function<double(double)> certify;           // empty: the reading
  double v = 0.95;      // the shape's volume, lagging the target
};

// Run one level to DONE or REFUSED (certify included). Returns iterations. `kept`
// is the margin of the design the driver keeps (the hold's strongest), `kept_v`
// its volume.
static double kept = 0.0, kept_v = 0.0;
static int run_level(DescentState& s, const DescentOptions& o, StandIn& m) {
  int age = 0;
  double last_target = s.target;
  for (int it = 0; it < 3000; ++it) {
    if (s.target != last_target) { age = 0; last_target = s.target; } else ++age;
    m.v += 0.5 * (s.target - m.v);
    DescentReading r;
    r.margin = m.margin(m.v) * (1.0 - m.drift * (1.0 - std::exp(-age / 3.0)));
    if (m.movement) r.movement_mm = m.movement(m.v);
    r.compliance = 1.0 / (m.v * m.v);
    const bool stop = descent_step(s, o, r);
    if (s.best_now) {
      kept = r.margin;
      kept_v = m.v;
    }
    if (!stop) continue;
    if (s.phase == DescentPhase::Refused) return it + 1;
    descent_after_certify(s, o, m.certify ? kept * m.certify(kept_v) / m.margin(kept_v) : kept);
    if (s.phase != DescentPhase::Hold) return it + 1;
  }
  return 3000;
}

int main() {
  const DescentOptions o;

  // 1. The step rule: proportional to the headroom, clamped to 0.25 % .. 2 %.
  check(std::fabs(descent_step_size(o, 1.5) - 0.02) < 1e-15, "step at 1.5 x is the 2 % cap");
  check(std::fabs(descent_step_size(o, 1.1) - 0.01) < 1e-12, "step at 1.1 x is 1 %");
  check(std::fabs(descent_step_size(o, 1.01) - 0.0025) < 1e-15, "step at 1.01 x is the 0.25 % floor");

  // 2. His three levels for M = 1.5, heaviest first; each carries on from the last.
  const std::vector<double> levels = generative_level_values(1.5, {0.5, 0.25, 0.0});
  check(levels.size() == 3 && levels[0] == 2.0 && levels[1] == 1.75 && levels[2] == 1.5,
        "levels 2.00, 1.75, 1.50");
  {
    StandIn m;
    m.margin = [](double v) { return 4.0 * std::pow(v, 1.5); };
    DescentState s = descent_start(levels[0], 0.95);
    double prev_v = 1.0;
    bool ok = true, lighter = true;
    for (std::size_t k = 0; k < levels.size(); ++k) {
      if (k > 0) s = descent_next_level(s, levels[k]);
      const int its = run_level(s, o, m);
      const double got = kept / levels[k];
      std::printf("        level %.2f: %s, %.3f x, volume %.1f %%, %d iterations, %d raises\n",
                  levels[k], s.phase == DescentPhase::Done ? "done" : "NOT DONE", got,
                  100.0 * kept_v, its, s.raises + s.certify_raises);
      ok = ok && s.phase == DescentPhase::Done && got >= 1.0 && got <= 1.05 && its < 400;
      lighter = lighter && kept_v < prev_v;
      prev_v = kept_v;
    }
    check(ok, "every level done, certified at or above it and within 5 %, under 400 iterations");
    check(lighter, "each level lighter than the one above");
  }

  // 3. The margin sags 4 % while a target is held: the hold keeps its strongest
  //    design, which holds the level.
  {
    StandIn m;
    m.margin = [](double v) { return 4.0 * std::pow(v, 1.5); };
    m.drift = 0.04;
    DescentState s = descent_start(1.5, 0.95);
    run_level(s, o, m);
    const double got = kept / 1.5;
    std::printf("        sag: kept %.3f x, %d raises\n", got, s.raises);
    check(s.phase == DescentPhase::Done && s.raises <= 2 && got >= 1.0,
          "with a sag, the kept design holds the level");
  }

  // 4. The file check reads 3 % lower than the loop: a certified miss raises the
  //    target and holds again; the accepted design certifies at the level.
  {
    StandIn m;
    m.margin = [](double v) { return 4.0 * std::pow(v, 1.5); };
    m.certify = [&m](double v) { return 0.97 * m.margin(v); };
    DescentState s = descent_start(1.5, 0.95);
    run_level(s, o, m);
    std::printf("        file check: certified %.3f, %d certify raises\n", s.certified,
                s.certify_raises);
    check(s.phase == DescentPhase::Done && s.certified >= 1.5 && s.certify_raises >= 1 &&
              s.certify_raises <= 2,
          "a file-check miss is raised until it certifies");
  }

  // 5. A part that cannot reach the level: refused after two raises, plain reason.
  {
    StandIn m;
    m.margin = [](double) { return 1.35; };
    DescentState s = descent_start(1.5, 0.95);
    run_level(s, o, m);
    std::printf("        refused: %s\n", s.reason.c_str());
    check(s.phase == DescentPhase::Refused && s.raises == 2 && !s.reason.empty(),
          "refused after two raises, with a reason");
  }

  // 6. The movement limit stops first: 0.2 / v mm against a 0.4 mm limit.
  {
    StandIn m;
    m.margin = [](double v) { return 100.0 * std::pow(v, 1.5); };
    m.movement = [](double v) { return 0.2 / v; };
    DescentState s = descent_start(1.5, 0.95, 0.4);
    run_level(s, o, m);
    const double mv = m.movement(kept_v);
    std::printf("        movement: %.3f mm at volume %.1f %%\n", mv, 100.0 * kept_v);
    check(s.phase == DescentPhase::Done && mv <= 0.4 && mv >= 0.4 / 1.05,
          "the movement limit holds, within 5 %");
  }

  // 7. Strength to spare everywhere: held at the floor, done.
  {
    StandIn m;
    m.margin = [](double) { return 1e6; };
    DescentState s = descent_start(1.5, 0.95);
    run_level(s, o, m);
    check(s.phase == DescentPhase::Done && s.target <= o.min_target + 1e-15,
          "held at the smallest volume");
  }

  std::printf("%s (%d failed)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
