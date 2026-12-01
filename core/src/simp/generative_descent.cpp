// TO rebuild, stage 6a first release: the fallback's descent (see the header).

#include "topopt/generative_descent.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace topopt {

namespace {

std::string fmt(const char* f, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
  char buf[160];
  std::snprintf(buf, sizeof buf, f, a, b, c, d);
  return buf;
}

void reset_window(DescentState& s) {
  s.window.clear();
  s.hold_readings.clear();
  s.hold_best = -1.0;
  s.hold_best_uncapped = -1.0;
  s.hold_iterations = 0;
  s.recent.clear();
}

// Raise the target by `want` (a fraction), at least the last descent step and the
// floor step, at most the largest step: undo the last move, more for a deeper miss.
void raise_target(DescentState& s, const DescentOptions& o, double want) {
  const double lo = std::max(s.last_step, o.step_min);
  const double step = std::clamp(want, lo, std::max(lo, o.step_max));
  s.target = std::min(o.max_target, s.target / (1.0 - step));
  s.phase = DescentPhase::Hold;
  reset_window(s);
}

bool settled(const DescentState& s, const DescentOptions& o) {
  if (s.hold_iterations >= o.max_hold_iterations) return true;
  if (static_cast<int>(s.window.size()) < o.settle_window) return false;
  const auto first = s.window.end() - o.settle_window;
  const auto [lo, hi] = std::minmax_element(first, s.window.end());
  double mean = 0.0;
  for (auto it = first; it != s.window.end(); ++it) mean += *it;
  mean /= o.settle_window;
  return mean != 0.0 && (*hi - *lo) / std::fabs(mean) < o.settle_tol;
}

// One descent step from the current target; to HOLD at the floor.
void descend(DescentState& s, const DescentOptions& o) {
  const double step = descent_step_size(o, s.headroom);
  const double next = s.target * (1.0 - step);
  if (next <= o.min_target) {
    s.last_step = s.target > o.min_target ? 1.0 - o.min_target / s.target : 0.0;
    s.target = std::min(s.target, o.min_target);
    s.phase = DescentPhase::Hold;
    reset_window(s);
    return;
  }
  s.last_step = step;
  s.target = next;
  s.phase = DescentPhase::Descend;
}

double median(std::vector<double> v) {
  if (v.empty()) return 0.0;
  const std::size_t h = v.size() / 2;
  std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h), v.end());
  const double hi = v[h];
  if (v.size() % 2 == 1) return hi;
  return 0.5 * (hi + *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h)));
}

// Offer an iterate read at or above the level to the met list. Returns its slot,
// or -1 when it is not kept (a stronger one at the same target, or heavier than
// the `max_met` lightest).
int offer_met(DescentState& s, const DescentOptions& o, double volume, double headroom) {
  for (std::size_t i = 0; i < s.met.size(); ++i)
    if (s.met[i].target == s.target) {
      if (headroom <= s.met[i].headroom) return -1;
      s.met.erase(s.met.begin() + static_cast<std::ptrdiff_t>(i));
      break;
    }
  DescentCandidate c;
  c.volume = volume;
  c.headroom = headroom;
  c.target = s.target;
  auto at = std::upper_bound(s.met.begin(), s.met.end(), volume,
                             [](double v, const DescentCandidate& m) { return v < m.volume; });
  const int slot = static_cast<int>(at - s.met.begin());
  s.met.insert(at, std::move(c));
  if (static_cast<int>(s.met.size()) > std::max(1, o.max_met)) s.met.pop_back();
  return slot < static_cast<int>(s.met.size()) ? slot : -1;
}

}  // namespace

std::vector<double> generative_level_values(double target_margin,
                                            const std::vector<double>& offsets) {
  if (!(target_margin > 0.0)) throw std::invalid_argument("target margin must be positive");
  std::vector<double> out;
  out.reserve(offsets.size());
  for (double off : offsets) {
    const double l = target_margin + off;
    if (!(l > 0.0)) throw std::invalid_argument("every level must be positive");
    out.push_back(l);
  }
  return out;
}

double descent_headroom(const DescentState& s, const DescentReading& r) {
  double h = s.level > 0.0 ? r.margin / s.level : 0.0;
  if (s.max_movement_mm > 0.0 && r.movement_mm > 0.0)
    h = std::min(h, s.max_movement_mm / r.movement_mm);
  return h;
}

double descent_step_size(const DescentOptions& o, double headroom) {
  return std::min(o.step_max, std::max(o.step_min, (headroom - 1.0) * o.step_gain));
}

DescentState descent_start(double level, double target, double max_movement_mm) {
  DescentState s;
  s.level = level;
  s.target = target;
  s.max_movement_mm = max_movement_mm;
  return s;
}

bool descent_step(DescentState& s, const DescentOptions& o, const DescentReading& r) {
  s.best_now = false;
  s.met_slot = -1;
  if (s.phase == DescentPhase::Done || s.phase == DescentPhase::Refused) return true;
  ++s.iterations;
  s.headroom = descent_headroom(s, r);
  const double uncapped = s.headroom;
  if (r.below_floor) {  // never met: held just under 1, a weak reading
    if (s.headroom >= 1.0) ++s.floor_misses;
    s.headroom = std::min(s.headroom, std::nextafter(1.0, 0.0));
  }
  if (s.headroom >= 1.0) s.met_slot = offer_met(s, o, r.volume, s.headroom);

  if (s.phase == DescentPhase::Descend) {
    s.recent.push_back(s.headroom);
    while (static_cast<int>(s.recent.size()) > std::max(1, o.descend_window))
      s.recent.erase(s.recent.begin());
    const double h = *std::max_element(s.recent.begin(), s.recent.end());
    if (h > o.band) {
      s.headroom = h;
      descend(s, o);  // a hold at the floor starts its window on the next reading
      return false;
    } else {
      s.phase = DescentPhase::Hold;
      reset_window(s);
    }
  }

  // HOLD: the target is fixed; wait for the compliance to settle.
  ++s.hold_iterations;
  s.window.push_back(r.compliance);
  s.hold_readings.push_back(s.headroom);
  // The loop's iterates jitter about a settled shape (margins +-15 % at one
  // target on the 16 x 6 x 6 beam, 2026-11-29); all weigh the same, so the hold
  // keeps and is judged on its strongest.
  if (s.headroom > s.hold_best) {
    s.hold_best = s.headroom;
    s.best_now = true;
  }
  s.hold_best_uncapped = std::max(s.hold_best_uncapped, uncapped);
  if (!settled(s, o)) return false;
  s.headroom = s.hold_best;

  const bool at_floor = s.target <= o.min_target;
  if (s.headroom >= 1.0) {
    if (s.headroom > o.band && s.raises == 0 && s.certify_raises == 0 && !at_floor) {
      descend(s, o);  // settled with room to spare: carry on down
      return false;
    }
    s.phase = DescentPhase::Done;
    s.reason = at_floor && s.headroom > o.band
                   ? fmt("held at the smallest volume, %.1f %% of the space, %.2f x the level",
                         100.0 * s.target, s.headroom)
                   : fmt("settled at %.2f x the level, %.1f %% of the space", s.headroom,
                         100.0 * s.target);
    return true;
  }
  if (s.raises < o.max_raises) {
    ++s.raises;
    if (s.hold_best_uncapped >= 1.0) ++s.floor_raises;  // met the level before the floor capped it
    const double typical = median(s.hold_readings);
    raise_target(s, o, 1.0 / std::max(typical, 1e-12) - 1.0);
    return false;
  }
  s.phase = DescentPhase::Refused;
  s.reason = fmt("still under the level (%.2f x) after %.0f raises, %.1f %% of the space",
                 s.headroom, static_cast<double>(s.raises), 100.0 * s.target);
  if (s.floor_misses > 0)
    s.reason = fmt("thinnest member: %.0f designs read strong enough but had a member under the "
                   "thickness floor; ", static_cast<double>(s.floor_misses)) + s.reason;
  return true;
}

void descent_after_certify(DescentState& s, const DescentOptions& o, double certified_margin) {
  s.certified = certified_margin;
  if (s.phase == DescentPhase::Refused) return;
  if (certified_margin >= s.level) {
    s.phase = DescentPhase::Done;
    return;
  }
  if (s.certify_raises < o.max_certify_raises && s.target < o.max_target) {
    ++s.certify_raises;
    s.reason.clear();
    raise_target(s, o, s.level / std::max(certified_margin, 1e-12) - 1.0);
    return;
  }
  if (s.pass_level > 0.0 && certified_margin >= s.pass_level) {  // met at the level, under the aim
    s.phase = DescentPhase::Done;
    s.reason = fmt("the file check found %.2f: at the level %.2f, under the aim %.2f after %.0f raises",
                   certified_margin, s.pass_level, s.level, static_cast<double>(s.certify_raises));
    return;
  }
  s.phase = DescentPhase::Refused;
  s.reason = fmt("the file check found %.2f, under the level %.2f, after %.0f raises",
                 certified_margin, s.level, static_cast<double>(s.certify_raises));
}

int descent_ship_lightest(DescentState& s,
                          const std::function<double(const DescentCandidate&)>& certify,
                          double ended_volume) {
  const bool refused = s.phase == DescentPhase::Refused;
  if (!refused && s.phase != DescentPhase::Done) return -1;
  int at_pass = -1;  // refused: the lightest met design at or above pass_level (under the aim)
  double at_pass_cm = 0.0;
  for (std::size_t i = 0; i < s.met.size(); ++i) {
    if (!refused && !(s.met[i].volume < ended_volume)) break;  // lightest first
    const double cm = certify(s.met[i]);
    if (refused && at_pass < 0 && s.pass_level > 0.0 && cm >= s.pass_level && cm < s.level) {
      at_pass = static_cast<int>(i);
      at_pass_cm = cm;
    }
    if (cm >= s.level) {
      s.phase = DescentPhase::Done;
      s.certified = cm;
      s.reason = refused ? fmt("kept the lightest design that met the level: %.1f %% of the space, "
                               "certified %.3g (%.0f designs met it)",
                               100.0 * s.met[i].volume, cm, static_cast<double>(s.met.size()))
                         : fmt("shipped the lightest design that met the level: %.1f %% of the space, "
                               "certified %.3g (it ended at %.1f %%)",
                               100.0 * s.met[i].volume, cm, 100.0 * ended_volume);
      return static_cast<int>(i);
    }
  }
  if (at_pass >= 0) {  // none at the aim: the lightest met at the level ships
    const DescentCandidate& c = s.met[static_cast<std::size_t>(at_pass)];
    s.phase = DescentPhase::Done;
    s.certified = at_pass_cm;
    s.reason = fmt("kept the lightest design that met the level %.2f, under the aim %.2f: "
                   "%.1f %% of the space, certified %.3g",
                   s.pass_level, s.level, 100.0 * c.volume, at_pass_cm);
    return at_pass;
  }
  if (refused && !s.met.empty())
    s.reason += fmt("; none of the %.0f designs that met it in the loop passed the file check",
                    static_cast<double>(s.met.size()));
  return -1;
}

DescentState descent_next_level(const DescentState& prev, double level) {
  return descent_start(level, prev.target, prev.max_movement_mm);
}

}  // namespace topopt
