// TO rebuild, stage 6a first release: the fallback's descent (see the header).

#include "topopt/generative_descent.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace topopt {

namespace {

std::string fmt(const char* f, double a, double b = 0.0, double c = 0.0) {
  char buf[160];
  std::snprintf(buf, sizeof buf, f, a, b, c);
  return buf;
}

void reset_window(DescentState& s) {
  s.window.clear();
  s.hold_best = -1.0;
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
  if (s.phase == DescentPhase::Done || s.phase == DescentPhase::Refused) return true;
  ++s.iterations;
  s.headroom = descent_headroom(s, r);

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
  // The loop's iterates jitter about a settled shape (margins +-15 % at one
  // target on the 16 x 6 x 6 beam, 2026-11-29); all weigh the same, so the hold
  // keeps and is judged on its strongest.
  if (s.headroom > s.hold_best) {
    s.hold_best = s.headroom;
    s.best_now = true;
  }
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
    raise_target(s, o, 1.0 / s.headroom - 1.0);
    return false;
  }
  s.phase = DescentPhase::Refused;
  s.reason = fmt("still under the level (%.2f x) after %.0f raises, %.1f %% of the space",
                 s.headroom, static_cast<double>(s.raises), 100.0 * s.target);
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
  s.phase = DescentPhase::Refused;
  s.reason = fmt("the file check found %.2f, under the level %.2f, after %.0f raises",
                 certified_margin, s.level, static_cast<double>(s.certify_raises));
}

DescentState descent_next_level(const DescentState& prev, double level) {
  return descent_start(level, prev.target, prev.max_movement_mm);
}

}  // namespace topopt
