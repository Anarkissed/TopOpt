// test_to_stage6_descent -- TO rebuild stage 6a first release (plan section 2b):
// the fallback's descent, hold, raise and certify rules, and the three levels
// carried on heaviest first, on a STAND-IN for the loop. The stand-in pins the
// volume to the target each iteration, lets the shape catch up half the gap per
// iteration, and reads a monotone margin against volume (margin = a v^1.5).
// No solver; milliseconds.

#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "topopt/generative.hpp"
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
  std::function<bool(double)> thin;                // under the floor at this volume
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
    r.volume = m.v;
    r.below_floor = m.thin && m.thin(m.v);
    const double read = r.margin;
    const bool stop = descent_step(s, o, r);
    if (s.met_slot >= 0) s.met[static_cast<std::size_t>(s.met_slot)].fill = {m.v, read};
    if (s.best_now) {
      kept = r.margin;
      kept_v = m.v;
    }
    if (!stop) continue;
    if (s.phase != DescentPhase::Refused)
      descent_after_certify(s, o, m.certify ? kept * m.certify(kept_v) / m.margin(kept_v) : kept);
    if (s.phase == DescentPhase::Hold) continue;
    // Every ending: the lightest met design that certifies ships.
    const int i = descent_ship_lightest(
        s,
        [&m](const DescentCandidate& c) {
          return m.certify ? c.fill[1] * m.certify(c.fill[0]) / m.margin(c.fill[0]) : c.fill[1];
        },
        s.phase == DescentPhase::Done ? kept_v : std::numeric_limits<double>::infinity());
    if (i >= 0) {
      kept = s.certified;
      kept_v = s.met[static_cast<std::size_t>(i)].fill[0];
    }
    return it + 1;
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
    bool met_ok = !s.met.empty() && static_cast<int>(s.met.size()) <= o.max_met;
    for (std::size_t i = 0; i < s.met.size(); ++i)
      met_ok = met_ok && s.met[i].headroom >= 1.0 && s.met[i].fill.size() == 2 &&
               (i == 0 || s.met[i - 1].volume <= s.met[i].volume);
    check(met_ok, "the met designs: at most 3, each at or above the level, lightest first");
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

  // 8. A raise is sized from the hold's median reading, not its strongest
  //    (TOReview 2026-11-29): strongest 0.99, typical 0.87, so the 2 % cap.
  {
    DescentState s = descent_start(1.0, 0.5);
    DescentReading r;
    r.margin = 0.99;
    r.compliance = 1.0;
    descent_step(s, o, r);  // to HOLD
    for (int i = 0; i < 30 && s.raises == 0; ++i) {
      r.margin = 0.87;
      r.compliance = 1.0 + 0.01 * (i % 2);  // never settles: the 15-iteration cap ends it
      descent_step(s, o, r);
    }
    std::printf("        raise: target %.5f (0.5 / 0.98 = %.5f)\n", s.target, 0.5 / 0.98);
    check(s.raises == 1 && std::fabs(s.target - 0.5 / 0.98) < 1e-12,
          "a raise sized from the hold's median: the 2 % cap, not 1 %");
  }

  // 9. A level ships the lightest design it has seen that certifies, however it
  //    ended: on a refusal all met designs, on DONE those lighter than the one it
  //    ended on, lightest first.
  {
    auto make = [](double v, double h) {
      DescentCandidate c;
      c.volume = v;
      c.headroom = h;
      c.target = v;
      c.fill = {v};
      return c;
    };
    DescentState s = descent_start(1.0, 0.5);
    s.phase = DescentPhase::Refused;
    s.reason = "still under the level";
    s.met = {make(0.40, 1.02), make(0.42, 1.05), make(0.44, 1.10)};
    auto cert = [](const DescentCandidate& c) { return c.volume < 0.41 ? 0.98 : 1.04; };
    const int i = descent_ship_lightest(s, cert);
    std::printf("        fall back: %s\n", s.reason.c_str());
    check(i == 1 && s.phase == DescentPhase::Done && s.certified == 1.04,
          "the lightest met design that certifies ships");
    DescentState t = descent_start(1.0, 0.5);
    t.phase = DescentPhase::Refused;
    t.reason = "still under the level";
    t.met = {make(0.40, 1.02)};
    const int j = descent_ship_lightest(t, [](const DescentCandidate&) { return 0.9; });
    check(j == -1 && t.phase == DescentPhase::Refused && t.reason.find("none of") != std::string::npos,
          "refused only when no met design certifies, and the reason says so");
    DescentState d = descent_start(1.0, 0.5);
    d.phase = DescentPhase::Done;
    d.certified = 1.08;
    d.met = {make(0.40, 1.02), make(0.42, 1.05), make(0.44, 1.10)};
    const int a = descent_ship_lightest(d, cert, 0.45);
    std::printf("        done: %s\n", d.reason.c_str());
    check(a == 1 && d.phase == DescentPhase::Done && d.certified == 1.04,
          "a DONE level ships a lighter met design that certifies");
    DescentState e = descent_start(1.0, 0.5);
    e.phase = DescentPhase::Done;
    e.certified = 1.08;
    e.met = d.met;
    int calls = 0;
    const int b = descent_ship_lightest(e, [&](const DescentCandidate& c) { ++calls; return cert(c); }, 0.41);
    check(b == -1 && e.phase == DescentPhase::Done && e.certified == 1.08 && calls == 1,
          "a DONE level keeps its design when nothing lighter certifies (only lighter ones checked)");
  }

  // 10. THE FLOOR (TOReview 2026-11-29): under volume 0.6 every design has a member
  //     under the floor; the margin would reach the level at 0.52. Nothing under the
  //     floor is met or ships, and the level ships at or above the floor.
  {
    StandIn m;
    m.margin = [](double v) { return 4.0 * std::pow(v, 1.5); };
    m.thin = [](double v) { return v < 0.6; };
    DescentState s = descent_start(1.5, 0.95);
    run_level(s, o, m);
    bool met_above = true;
    for (const DescentCandidate& c : s.met) met_above = met_above && c.volume >= 0.6;
    std::printf("        floor: %s at volume %.3f, %d under-floor readings, %s\n",
                s.phase == DescentPhase::Done ? "done" : "REFUSED", kept_v, s.floor_misses, s.reason.c_str());
    check(s.phase == DescentPhase::Done && kept_v >= 0.6 && met_above && s.floor_misses > 0,
          "the floor: nothing under it is met or ships; the level ships at or above it");
  }

  // 11. THE CEILING (TOReview 2026-11-29, the Base): a level above 0.95 x the box
  //     filled solid is refused before any run. Base: ceiling 1.971, levels 2 (over
  //     1.873: refused), 1.75 and 1.5 (open).
  {
    GenerativeOptions go;
    go.target_margin = 1.5;
    go.strength = 1.0;
    GenerativeFallback fb(go, 1.971, 0.5, 0.5, "seed");
    const GenerativeResult r = fb.finish();
    std::printf("        ceiling: %s\n", r.versions.empty() ? "no versions" : r.versions[0].reason.c_str());
    check(r.versions.size() == 3 && r.versions[0].level == 2.0 && !r.versions[0].accepted &&
              r.versions[0].reason.find("above 0.95 x") != std::string::npos &&
              r.versions[1].reason.find("Not reached") != std::string::npos,
          "a level above 0.95 x the ceiling is refused before any run; the next is open");
  }

  // FLOOR RAISES (section 6, release 28): a raise whose hold met the level only before the
  // floor capped it is a floor raise; a raise for strength is not.
  {
    DescentOptions fo;
    fo.max_hold_iterations = 3;
    auto feed = [&](DescentState& s, double margin, bool thin, int n) {
      for (int i = 0; i < n; ++i) {
        DescentReading rd;
        rd.margin = margin;
        rd.compliance = 1.0 + 0.1 * i;  // never settles: each hold ends at 3 readings
        rd.volume = s.target;
        rd.below_floor = thin;
        descent_step(s, fo, rd);
      }
    };
    DescentState a = descent_start(1.0, 0.5);
    feed(a, 1.02, true, 3);   // strong enough, under the floor: a floor raise
    feed(a, 1.01, false, 3);  // then met with members thick enough: done
    std::printf("        floor only: %s, raises %d, floor raises %d\n",
                a.phase == DescentPhase::Done ? "done" : "not done", a.raises, a.floor_raises);
    check(a.phase == DescentPhase::Done && a.raises == 1 && a.floor_raises == 1,
          "a raise whose hold met the level only under the floor is a floor raise");
    DescentState b2 = descent_start(1.0, 0.5);
    feed(b2, 1.02, true, 3);  // a floor raise
    feed(b2, 0.90, false, 3); // too weak: a raise for strength
    feed(b2, 1.01, false, 3); // done
    std::printf("        floor then strength: %s, raises %d, floor raises %d\n",
                b2.phase == DescentPhase::Done ? "done" : "not done", b2.raises, b2.floor_raises);
    check(b2.phase == DescentPhase::Done && b2.raises == 2 && b2.floor_raises == 1,
          "a raise for strength is not a floor raise");
  }

  std::printf("%s (%d failed)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
