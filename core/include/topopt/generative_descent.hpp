#pragma once

// TO rebuild, stage 6a first release (docs/design/to-rebuild/stages/
// stage-6-generative.md, section 2b; approved by the maintainer 2026-11-28): the
// FALLBACK's descent. Today's stiffness loop runs unchanged; each iteration its
// hook reads the strength margin and, through this state machine, sets the
// volume target (PlsmHookOutput::target_volume, TOSurface, not landed yet) and
// the stop. Plain functions: no loop, no solver, no grid.
//
// PER LEVEL L (heaviest first: M + 0.5, M + 0.25, M):
//  DESCEND  while the headroom r is above the band (r > 1.03): lower the target
//           by min(2 %, max(0.25 %, (r - 1) x 10 %)) of the current target. r is
//           margin / L, or, with a movement limit, the smaller of that and
//           limit / movement; while descending, the largest of the last
//           `descend_window` readings (one jittery reading does not end it).
//  HOLD     once r is within the band or under it: keep the target until the
//           loop's compliance has settled over the window. Then, judged on the
//           hold's STRONGEST iterate (all of them weigh the same, the loop pins
//           the volume; the driver keeps that one, flagged by `best_now`):
//             r >= 1, within the band (or after a raise, or at the floor): DONE;
//             r above the band and no raise yet: descend again;
//             r < 1: RAISE one step and hold again, at most `max_raises` times,
//             then REFUSED.
//  CERTIFY  descent_after_certify, on the finished design: at or above L stays
//           DONE; a miss raises one step and holds again, at most
//           `max_certify_raises` times, then REFUSED.
// The next level carries on from where this one ended (descent_next_level).

#include <string>
#include <vector>

namespace topopt {

struct DescentOptions {
  double band = 1.03;       // hold once the headroom is at or under this
  double step_min = 0.0025; // of the current target
  double step_max = 0.02;
  double step_gain = 0.10;  // step = (r - 1) x gain, clamped to [min, max]
  int max_raises = 2;
  int max_certify_raises = 2;
  double settle_tol = 1e-3; // relative compliance spread over the window
  int settle_window = 5;
  // A hold that never settles is judged here. Today's loop jitters about a settled
  // shape by more than the settle test allows (16 x 6 x 6 beam, move 0.1,
  // 2026-11-29: no hold settled), so most holds end here.
  int max_hold_iterations = 15;
  int descend_window = 3;
  double min_target = 0.02;      // the floor, as a fraction of the changeable volume
  double max_target = 1.0;
};

enum class DescentPhase { Descend, Hold, Done, Refused };

// What the hook reads each iteration.
struct DescentReading {
  double margin = 0.0;       // strength / largest reading, worst load case
  double movement_mm = 0.0;  // largest loaded-face movement; read only with a limit
  double compliance = 0.0;   // the loop's objective, to judge settling
};

struct DescentState {
  double level = 0.0;
  double max_movement_mm = 0.0;  // 0 = no limit
  double target = 0.0;           // volume fraction the loop is pinned to
  DescentPhase phase = DescentPhase::Descend;
  double last_step = 0.0;        // the last descent step, as a fraction
  double headroom = 0.0;         // r at the last reading
  double certified = 0.0;        // the last certified margin (0 = none yet)
  int raises = 0;
  int certify_raises = 0;
  int iterations = 0;
  int hold_iterations = 0;
  std::vector<double> window;    // the hold's compliance values since the last change
  std::vector<double> recent;    // the descent's last readings
  double hold_best = -1.0;       // the hold's largest r so far
  bool best_now = false;         // this reading is the hold's strongest so far: keep its design
  std::string reason;            // plain line once DONE or REFUSED
};

// The levels of his rule, heaviest first: target_margin + each offset, in order.
// Throws std::invalid_argument on a non-positive margin or level.
std::vector<double> generative_level_values(double target_margin,
                                            const std::vector<double>& offsets);

double descent_headroom(const DescentState& s, const DescentReading& r);
double descent_step_size(const DescentOptions& o, double headroom);

DescentState descent_start(double level, double target, double max_movement_mm = 0.0);

// One loop iteration. Returns true when the loop should stop (DONE or REFUSED).
bool descent_step(DescentState& s, const DescentOptions& o, const DescentReading& r);

// After the certificate on the finished design. Leaves the phase DONE, HOLD (the
// loop carries on from the current design at the raised target) or REFUSED.
void descent_after_certify(DescentState& s, const DescentOptions& o, double certified_margin);

// The next level starts where `prev` ended: same target, counters reset.
DescentState descent_next_level(const DescentState& prev, double level);

}  // namespace topopt
