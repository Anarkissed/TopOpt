#pragma once

// TO rebuild, stage 6a.2 (docs/design/to-rebuild/stages/stage-6-generative.md,
// section 2): ONE shape, carved heaviest first to the three strength levels of
// his rule (M + 0.5, M + 0.25, M), each level starting from the finished design of
// the level above. Drives plsm_optimize through its constraint hook (plsm.hpp,
// PlsmOptions::constraint_hook): the objective is the volume, the constraints are
// the strength check per load case (stress_constraint.hpp) and, when set, the
// movement limit. Called from nothing in the run path yet (the dispatch in
// to_run.inc is TOReview's, behind TOPOPT_GENERATIVE).
//
// PER LEVEL:
//  1. REFUSE EARLY when the whole design space, filled solid (the ceiling),
//     cannot reach the level: certified margin under 0.95 x level.
//  2. RUN the loop with sigma_lim = strength / level. Each iteration the hook
//     reads the strength per load case, normalises it to its peak (Le 2010), and
//     returns g = c G / sigma_lim - 1 with its gradient, marks the iterate
//     feasible when every constraint holds within `feasible_tol` (the loop then
//     ships the LIGHTEST feasible iterate), and stops the loop once the volume has
//     settled while they hold.
//  3. CERTIFY the kept design (the `certify` callback; by default the run's own
//     reading on a tight solve). At or above the level: accepted. Under it:
//     sigma_lim is cut by the miss ratio and the loop carries on from the kept
//     design, at most `max_tightenings` times; then refused with the plain reason.
// The A-06 wall factor (plan section 2, "Thin members in bending", route 2) comes
// in through `wall_factor`, recomputed every `wall_factor_every` iterations and
// held fixed between, as Le holds c.

#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "topopt/generative_descent.hpp"
#include "topopt/plsm.hpp"
#include "topopt/shape_recipe.hpp"
#include "topopt/stress_constraint.hpp"

namespace topopt {

// The switch's value (plan section 2b, approved 2026-11-28): "on" runs the
// FALLBACK, today's stiffness loop with the hook lowering its volume target until
// the strength reading reaches the level (generative_descent.hpp); "stress" runs
// the strength-driven update below, kept for the refinement.
enum class GenerativeMode { Fallback, Stress };

struct GenerativeOptions {
  GenerativeMode mode = GenerativeMode::Fallback;
  DescentOptions descent;  // the fallback's rules
  double target_margin = 1.5;                            // M, his number
  std::vector<double> level_offsets = {0.5, 0.25, 0.0};  // heaviest first (his rule)
  double strength = 0.0;  // the stress the margin divides, already cut for infill
  StressConstraintOptions stress;
  double max_movement_mm = 0.0;  // 0 = off
  int max_tightenings = 2;
  // The loop's move for these runs. A volume objective pushes every surface in at
  // the full move; on the 16 x 6 x 6 beam the loop's default (1.0) cut the beam
  // apart within a few steps and 0.1 held the strength limit (2026-11-28).
  double move = 0.1;
  // The first level's starting volume (the loop's hole seed, shifted to it on the
  // first iteration). The start should already hold: with ONE constraint the
  // update has no artificial variables, so from a start that does not hold it
  // takes the full move everywhere.
  double start_volume_fraction = 0.95;
  double adjoint_tolerance = 1e-6;  // the strength check's adjoint solve
  // Stress clusters per load case (Holmberg et al. 2013): the read voxels are
  // ranked by their reading each iteration and split into this many groups of
  // equal count, one constraint (and one adjoint solve) each. With 2 or more the
  // update is the general one, whose artificial variables correct a design that
  // went too weak gently; with ONE constraint it hands over to the one-constraint
  // update, which corrects at the full move (measured 2026-11-28: it see-saws).
  // DEFAULT 1 for now: on the 16 x 6 x 6 beam the general update let the volume
  // fall while the strength constraints were broken (2 groups; also with every
  // constraint scaled by 1000), so 2 or more waits on that update being checked.
  int clusters = 1;
  // How often the groups and the normalisation factor c are re-made. 1 (the
  // default): every iteration, c by Le's damped update. K > 1 (TOReview's step 1,
  // 2026-11-28 22:27Z): both FROZEN for K iterations at a time, so that the update
  // models the function it is measured on next; c is re-set only then, to
  // max / G, and never lowered within a level (the constraint stays conservative).
  int refresh_every = 1;
  double feasible_tol = 0.01;    // a constraint at or under this holds
  double settle_tol = 1e-3;      // relative volume change over the window
  int settle_window = 5;
  double ceiling_use = 0.95;     // today's ceiling rule
  // AIM ABOVE THE LEVEL (TOReview 2026-11-29, step 2 of stage-6-real-generative.md):
  // each level's loop holds its certificate at level x (1 + aim), capped at
  // ceiling_use x the ceiling and never under the level, so that the full-detail
  // file check passes on its first try. The version is still met at the level.
  // 0 here, so generative_levels (the tiny shapes, its own reading) has none: at 0.10 the
  // U2 and plate bars failed and every small part came out heavier. The job path, judged
  // by the bracket's own reading, sets today's kStrengthenDelta (TOReview 2026-11-29 14:08Z).
  double aim = 0.0;
  // The certified margin of a finished fill. Empty: the run's own reading on a
  // tight solve (strength / the largest reading, the worst load case).
  std::function<double(const std::vector<double>& fill)> certify;
  // The A-06 factor per voxel for a fill (1 where not thin). Empty: none.
  std::function<std::vector<double>(const std::vector<double>& fill)> wall_factor;
  int wall_factor_every = 10;
};

struct GenerativeVersion {
  double level = 0.0;
  bool accepted = false;
  double certified_margin = 0.0;
  double volume_fraction = 0.0;  // of the solid voxels the loop may change
  int steps = 0;                 // loop iterations, all runs of this level
  int tightenings = 0;
  double seconds = 0.0;
  std::string started_from;      // "seed", "start design", or "level <value>"
  std::string reason;            // a refusal's plain line
  std::string stop_reason;       // the loop's, last run
  std::vector<double> fill;
  std::vector<double> alpha;     // the loop's shipped coefficients, last run
  std::vector<double> normalisation;  // Le's c per load case, at the end
  std::vector<double> movement_mm;    // per load case, of the kept design
  // Report only: the design the level ENDED on, before the lightest certified
  // design it had seen replaced it (the same as above when none did): its
  // certificate (0 when it had none, a refusal) and its share.
  double ended_margin = 0.0;
  double ended_volume_fraction = 0.0;
  // FLOOR-LIMITED (TOReview 2026-11-29): the level could not reach its target with
  // every member at least 2 voxels thick, so it ships its lightest design that met
  // it with them; `reason` says "thinnest member". Section 6 (release 28): the next
  // level runs from this design; if it cannot go lighter, it ships this design ("the
  // same design as level X"), also floor-limited, never a heavier one.
  bool floor_limited = false;
  // HELD AT THE SMALLEST VOLUME (TOReview 2026-11-29): the level reached the
  // smallest volume the search may hold with strength to spare; every lighter
  // level after it ships the same design, with no further run.
  bool at_smallest_volume = false;
};

struct GenerativeResult {
  double ceiling_margin = 0.0;
  std::vector<GenerativeVersion> versions;  // heaviest first
};

// One shape, every level. `start` is the first level's start design (a recipe's
// start fill), or empty for the loop's own seed. Throws std::invalid_argument on
// a non-positive strength or margin.
GenerativeResult generative_levels(const VoxelGrid& grid, const SimpParams& params,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   const SimpOptions& base, const DesignMask& mask,
                                   const PlsmOptions& plsm, const GenerativeOptions& o,
                                   const std::vector<double>& start = {});

// THE FLOOR (TOReview 2026-11-29): every printed Load voxel reaches a Fixture voxel through
// members at least 2 voxels thick. Exposed for the comparison bracket in the levels test,
// which is floor-checked like for like (reviewer 2026-11-30 21:15Z).
bool generative_floor_holds(const VoxelGrid& g, const std::vector<double>& fill);

// The fallback as the constraint hook of ONE run of the loop that someone else
// sets up: the job path's coarse run through minimize_plastic (which forwards
// options.plsm.constraint_hook), and generative_levels' own run. Every level is
// carried in that run, heaviest first, by the rules of generative_descent.hpp.
// Copies share one state, so the object can be handed to the loop as its hook
// and read after the run.
class GenerativeFallback {
 public:
  // Empty members are built on the first hook call from copies of the loop's own
  // problem (its grid, effective mask, params, supports and loads): the
  // certificate is the run's own reading on a tight solve. With o.strength <= 0
  // the strength is set there too, so that the filled design reads
  // `ceiling_margin`.
  struct Hooks {
    std::function<double(const std::vector<double>& fill)> certify;
    std::function<void(const std::vector<double>& fill, std::vector<double>* movement_mm)> movement;
    std::function<double(const std::vector<double>& fill)> fraction;  // share of the changeable volume
  };
  // `ceiling_margin`: the filled design's certified margin; levels it cannot
  // reach are refused at once. `start_fraction`: the first target. `run_volume_fraction`:
  // the run's own volume fraction, to read the loop's count of changeable voxels
  // from its first target. `started_from` names the first level's start.
  GenerativeFallback(const GenerativeOptions& o, double ceiling_margin, double start_fraction,
                     double run_volume_fraction, const std::string& started_from, Hooks hooks = {});
  PlsmHookOutput operator()(const PlsmHookInput& in);
  bool finished() const;  // every level is closed

  // THE HAND-ON (TOReview 2026-11-29): the next level starts from the previous
  // level's SHIPPED design and its volume. When that is the design the loop holds
  // (the level ended done on its hold's kept design) the run carries on; otherwise
  // the hook stops the run and the caller starts a new one from restart_fill() at
  // restart_fraction() (empty fill: from the run's own seed at the first start).
  // A level that ships nothing hands on the last design that shipped.
  void begin_run(double run_volume_fraction);  // before each run of the loop
  // After each run. A level the loop left open (it stopped on its own) is judged
  // on its kept design. True: start another run for the next level.
  bool close_after_run(const std::string& loop_stop_reason);
  const std::vector<double>& restart_fill() const;
  double restart_fraction() const;
  // The levels not reached are "Not reached". Every level, heaviest first.
  GenerativeResult finish();

 private:
  struct State;
  std::shared_ptr<State> s_;
};

// SHAPES FIRST (plan section 2, his decision of 2026-11-28; TOReview 2026-11-29):
// N shapes at the sturdiest level the ceiling lets run (M + 0.5 unless the box
// filled solid cannot reach it, then the next), each from a numbered, saved
// recipe (shape_recipe.hpp). Shape 1 is today's run, unchanged: the loop's own
// seed, every level heaviest first (it carries on until the pick screen exists).
// Shapes 2 and on start from the HolePattern recipe of their number and run the
// sturdiest level only, for the pick. A shape whose design there overlaps an
// earlier NEW shape's at or above kSameShapeOverlap (0.9) is "the same as shape
// k": it keeps its numbers for the report, but `shown` is false. The fallback
// has no constraint in the loop, so the KeepAway family is not offered here.
struct GenerativeShape {
  int shape = 1;                 // 1-based
  ShapeRecipe recipe;
  std::string recipe_json;
  int same_as = 0;               // the earlier shape it repeats (1-based), 0 = a new shape
  double overlap_max = 0.0;      // with the earlier new shapes (0 for shape 1)
  std::vector<double> overlaps;  // with each earlier new shape, in shape order
  bool shown = true;
  GenerativeResult result;       // shape 1: every level; later shapes: the sturdiest one
  std::vector<std::string> states;  // per version of `result`: its saved design (relative path), or ""
};

struct GenerativeShapesResult {
  double ceiling_margin = 0.0;
  int top_level = -1;      // index into the levels of the sturdiest level the ceiling lets run
  double top_margin = 0.0;  // that level's margin (0 when none)
  std::vector<GenerativeShape> shapes;
};

inline constexpr int kGenerativeShapes = 3;  // the plan's N, until the job's `shapes` key

// How many shapes this run makes: kGenerativeShapes, or TOPOPT_GEN_SHAPES=1..3
// (TOReview 2026-11-29: one shape saves the heavy slot on a strength-only run).
// Anything else, or unset, is kGenerativeShapes.
inline int generative_shape_count() {
  const char* v = std::getenv("TOPOPT_GEN_SHAPES");
  if (v == nullptr || v[1] != '\0' || v[0] < '1' || v[0] > '3') return kGenerativeShapes;
  return v[0] - '0';
}

// The job path's aim above each level (GenerativeOptions::aim): `unset` (the job
// path passes today's kStrengthenDelta, TOReview 2026-11-29 14:08Z, ONE JUDGE);
// TOPOPT_GEN_AIM=<number from 0 to 0.5> sets it for a measuring run (0: no aim).
// Anything else is `unset`.
inline double generative_job_aim(double unset) {
  const char* v = std::getenv("TOPOPT_GEN_AIM");
  if (v == nullptr || *v == '\0') return unset;
  char* end = nullptr;
  const double a = std::strtod(v, &end);
  return *end == '\0' && a >= 0.0 && a <= 0.5 ? a : unset;
}

// The index (into generative_level_values(o.target_margin, o.level_offsets)) of
// the sturdiest level at or under o.ceiling_use x ceiling_margin; -1 when none.
int generative_top_level(const GenerativeOptions& o, double ceiling_margin);

// The share of the Active voxels a fill holds (the loop's volume measure).
double generative_active_fraction(const VoxelGrid& grid, const DesignMask& mask,
                                  const std::vector<double>& fill);

// The accepted design of `shape` at the level `top_margin`, or nullptr when it
// has none (refused, or not run).
const std::vector<double>* generative_top_fill(const GenerativeShape& shape, double top_margin);

// Judge the last shape of `shapes` against the earlier NEW shapes at the level
// `top_margin`: fills in overlaps, overlap_max, same_as and shown.
void generative_judge_shape(std::vector<GenerativeShape>& shapes, double top_margin,
                            const DesignMask& mask);

// Every shape of one part (generative_levels per shape). `box_min` / `box_max`:
// the design box in mm the recipes are laid on. Throws std::invalid_argument on
// shapes < 1.
GenerativeShapesResult generative_shapes(const VoxelGrid& grid, const SimpParams& params,
                                         const std::vector<DirichletBC>& bcs,
                                         const std::vector<NodalLoad>& loads,
                                         const SimpOptions& base, const DesignMask& mask,
                                         const PlsmOptions& plsm, const GenerativeOptions& o,
                                         int shapes, const Vec3& box_min, const Vec3& box_max);

// The report block of plan section 5.1 for one shape. Fields only the caller
// knows (printed and solid grams, the shown margin, the saved state) are null.
std::string generative_report_json(const GenerativeResult& r, const GenerativeOptions& o,
                                   int shape_id, const std::string& recipe_json);

// The report block of plan section 5.1 for every shape (`same_as`, `overlap_max`,
// `shown` and each version's `state` filled in).
std::string generative_shapes_json(const GenerativeShapesResult& r, const GenerativeOptions& o);

}  // namespace topopt
