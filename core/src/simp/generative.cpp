// generative.cpp -- TO rebuild stage 6a.2: one shape, heaviest first, through the
// loop's constraint hook. See topopt/generative.hpp.

#include "topopt/generative.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <stdexcept>

namespace topopt {
namespace {

struct LoadCase {
  const std::vector<DirichletBC>* bcs;
  const std::vector<NodalLoad>* loads;
};

// The voxels the strength check reads: solid, not FrozenVoid, and not a load's or
// an anchor's voxels (ledger P-15: the design's own stress).
std::vector<char> watched_set(const VoxelGrid& g, const DesignMask& m) {
  std::vector<char> w(g.voxel_count(), 0);
  for (std::size_t e = 0; e < w.size(); ++e) {
    const VoxelTag t = g.tags[e];
    w[e] = (t != VoxelTag::Empty && t != VoxelTag::Load && t != VoxelTag::Fixture &&
            m[e] != MaskValue::FrozenVoid)
               ? 1
               : 0;
  }
  return w;
}

double active_fraction(const VoxelGrid& g, const DesignMask& m, const std::vector<double>& fill) {
  double s = 0.0, n = 0.0;
  for (std::size_t e = 0; e < fill.size(); ++e)
    if (g.tags[e] != VoxelTag::Empty && m[e] == MaskValue::Active) {
      s += fill[e];
      n += 1.0;
    }
  return n > 0.0 ? s / n : 0.0;
}

double seconds_since(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

// ── GenerativeFallback: the fallback's hook (plan section 2b) ────────────────
// THE FLOOR (TOReview 2026-11-29, ruling (C)): "no member under 2 voxels" taken
// literally. An iterate counts as met only if every printed Load voxel reaches a
// Fixture voxel, across faces, through the voxels that lie in at least one fully
// printed block of this many voxels a side (plus the printed Load and Fixture
// voxels). Printed: not Empty and fill > 0.5. Vacuous without a printed Load or
// Fixture voxel. load_path.hpp is not used: its thinnest link erodes the grid's
// outer layer and passes only members of 3 voxels or more.
constexpr int kGenerativeMinMemberVoxels = 2;

bool generative_floor_holds(const VoxelGrid& g, const std::vector<double>& fill) {
  const int b = kGenerativeMinMemberVoxels;
  const std::size_t n = g.voxel_count();
  std::vector<char> printed(n, 0), keep(n, 0), reached(n, 0);
  bool any_load = false, any_fix = false;
  for (std::size_t e = 0; e < n; ++e) {
    printed[e] = g.tags[e] != VoxelTag::Empty && fill[e] > 0.5;
    if (!printed[e]) continue;
    if (g.tags[e] == VoxelTag::Load) { any_load = true; keep[e] = 1; }
    if (g.tags[e] == VoxelTag::Fixture) { any_fix = true; keep[e] = 1; }
  }
  if (!any_load || !any_fix) return true;
  for (int k = 0; k + b <= g.nz; ++k)
    for (int j = 0; j + b <= g.ny; ++j)
      for (int i = 0; i + b <= g.nx; ++i) {
        bool full = true;
        for (int c = 0; c < b && full; ++c)
          for (int bj = 0; bj < b && full; ++bj)
            for (int a = 0; a < b && full; ++a) full = printed[g.index(i + a, j + bj, k + c)] != 0;
        if (!full) continue;
        for (int c = 0; c < b; ++c)
          for (int bj = 0; bj < b; ++bj)
            for (int a = 0; a < b; ++a) keep[g.index(i + a, j + bj, k + c)] = 1;
      }
  std::vector<std::size_t> stack;
  for (std::size_t e = 0; e < n; ++e)
    if (keep[e] && g.tags[e] == VoxelTag::Fixture) {
      reached[e] = 1;
      stack.push_back(e);
    }
  const std::size_t sx = 1, sy = static_cast<std::size_t>(g.nx),
                    sz = static_cast<std::size_t>(g.nx) * static_cast<std::size_t>(g.ny);
  while (!stack.empty()) {
    const std::size_t e = stack.back();
    stack.pop_back();
    const int i = static_cast<int>(e % sy), j = static_cast<int>((e / sy) % static_cast<std::size_t>(g.ny)),
              k = static_cast<int>(e / sz);
    const std::size_t nb[6] = {i > 0 ? e - sx : n, i + 1 < g.nx ? e + sx : n,
                               j > 0 ? e - sy : n, j + 1 < g.ny ? e + sy : n,
                               k > 0 ? e - sz : n, k + 1 < g.nz ? e + sz : n};
    for (std::size_t f : nb)
      if (f < n && keep[f] && !reached[f]) {
        reached[f] = 1;
        stack.push_back(f);
      }
  }
  for (std::size_t e = 0; e < n; ++e)
    if (printed[e] && g.tags[e] == VoxelTag::Load && !reached[e]) return false;
  return true;
}

struct GenerativeFallback::State {
  GenerativeOptions o;
  Hooks hooks;
  std::vector<double> levels;
  std::vector<double> aims;  // what each level's loop holds its certificate at (GenerativeOptions::aim)
  std::size_t k = 0;  // the level in progress
  std::string from;
  std::chrono::steady_clock::time_point t_level = std::chrono::steady_clock::now();
  int it_level = 0;
  int level_iterations = 0;  // hook calls of the level in progress, across runs
  bool last_below_floor = false;  // the last reading was under the floor
  DescentState desc;
  double run_volume_fraction = 0.0;
  double strength = 0.0;
  double n_active = 0.0;  // the loop's count, read back from its first target
  std::vector<char> watched;
  std::vector<double> last_fill;  // the design the loop evaluated last
  std::vector<double> kept_fill;  // the current hold's strongest design
  double last_volume = 0.0, kept_volume = 0.0;  // their volumes, the loop's measure
  int last_iteration = 0;
  GenerativeResult result;
  // The hand-on: the last design that shipped, in the loop's volume measure.
  std::vector<double> shipped_fill;
  double shipped_fraction = 0.0;
  double seed_fraction = 0.0;     // the first run's start
  bool restart = false;           // the hook stopped the run to start the next level anew
  std::vector<double> restart_fill;
  double restart_fraction = 0.0;
  bool run_closed_level = false;  // this run closed at least one level
  int plateau_restarts = 0;       // of the level in progress
  bool continue_level = false;    // the next run carries the open level on
  // The loop's own problem, copied on the first call when a hook is not given.
  bool own_problem = false;
  VoxelGrid grid;
  DesignMask mask;
  SimpParams params;
  std::vector<std::vector<DirichletBC>> bcs;
  std::vector<std::vector<NodalLoad>> loads;
  std::vector<char> watched_cert;

  double own_reading(const std::vector<double>& fill, std::vector<double>* movement) const {
    StressConstraintOptions so = o.stress;
    so.scale = nullptr;
    double worst = 0.0;
    if (movement) movement->clear();
    for (std::size_t c = 0; c < bcs.size(); ++c) {
      // Matrix-free (TOReview 2026-11-29, the Base's 3.4 GB peak): the assembled
      // solve built the coarse grid's whole stiffness (about 2 GB at 95k voxels).
      const FeaSolution u = fea_solve_cg_matfree(grid, stress_constraint_moduli(grid, params, fill),
                                                 params.poisson, bcs[c], loads[c], 1e-10, 0);
      worst = std::max(worst, stress_aggregate(grid, params, fill, u, bcs[c], watched_cert, so, false).max_reading);
      if (movement) movement->push_back(loaded_movement(grid, params, fill, u, loads[c]).value);
    }
    return worst;
  }

  // On the first call: copies of the loop's problem for every hook not given.
  void take_problem(const PlsmHookInput& in) {
    if (hooks.certify && hooks.fraction && (hooks.movement || !(o.max_movement_mm > 0.0))) return;
    if (in.params->lattice_material != nullptr || in.params->lattice_region != nullptr ||
        in.params->lattice_relative_density != nullptr)
      throw std::invalid_argument("generative: the multiscale lattice material is not supported");
    own_problem = true;
    grid = *in.grid;
    mask = *in.mask;
    params = *in.params;
    for (std::size_t c = 0; c < in.bcs.size(); ++c) {
      bcs.push_back(*in.bcs[c]);
      loads.push_back(*in.loads[c]);
    }
    watched_cert = watched_set(grid, mask);
    if (!(strength > 0.0)) {
      std::vector<double> solid(grid.voxel_count(), 0.0);
      for (std::size_t e = 0; e < solid.size(); ++e)
        if (grid.tags[e] != VoxelTag::Empty && mask[e] != MaskValue::FrozenVoid) solid[e] = 1.0;
      strength = result.ceiling_margin * own_reading(solid, nullptr);
    }
    if (!hooks.certify)
      hooks.certify = [this](const std::vector<double>& f) {
        const double worst = own_reading(f, nullptr);
        return worst > 0.0 ? strength / worst : std::numeric_limits<double>::infinity();
      };
    if (!hooks.movement)
      hooks.movement = [this](const std::vector<double>& f, std::vector<double>* m) { own_reading(f, m); };
    if (!hooks.fraction)
      hooks.fraction = [this](const std::vector<double>& f) { return active_fraction(grid, mask, f); };
  }

  // Record the level in progress (DONE or REFUSED) and move to the next.
  // Returns true when no level is left. `loop_alive`: the loop is still running.
  bool close_level(int iteration, bool loop_alive) {
    // A level ships the lightest design it has seen that certifies at or above it,
    // however it ended (TOReview 2026-11-29): the met designs lighter than the one
    // it ended on go through the file check, lightest first.
    const double ended_volume = !kept_fill.empty() ? kept_volume : last_volume;
    const std::vector<double>& ended_fill = !kept_fill.empty() ? kept_fill : last_fill;
    const double ended_margin = desc.certified;  // before a lighter design replaces it
    // FLOOR-LIMITED (section 6, release 28): strong-enough iterates fell under the floor and
    // either (a) the descent was refused, or (b) it ended done and every raise it made was a
    // floor raise, with the shipped margin over the band (checked below, once it is known).
    // A done descent that raised for strength (any other raise, or a file-check raise) stays
    // accepted.
    const bool floor_refused = desc.phase == DescentPhase::Refused && desc.floor_misses > 0;
    const bool floor_raised = desc.phase == DescentPhase::Done && desc.floor_misses > 0 &&
                              desc.raises > 0 && desc.raises == desc.floor_raises &&
                              desc.certify_raises == 0;
    const int met = descent_ship_lightest(
        desc, [&](const DescentCandidate& c) { return hooks.certify(c.fill); }, ended_volume);
    GenerativeVersion v;
    v.level = levels[k];
    v.started_from = from;
    v.accepted = desc.phase == DescentPhase::Done;
    v.fill = met >= 0 ? desc.met[static_cast<std::size_t>(met)].fill
                      : !kept_fill.empty() ? kept_fill : last_fill;
    v.certified_margin = desc.certified > 0.0 ? desc.certified : hooks.certify(v.fill);
    v.volume_fraction = hooks.fraction(v.fill);
    v.ended_margin = met >= 0 ? ended_margin : v.certified_margin;
    v.ended_volume_fraction = met >= 0 ? hooks.fraction(ended_fill) : v.volume_fraction;
    v.steps = level_iterations;
    (void)iteration;
    v.tightenings = desc.raises + desc.certify_raises;
    v.seconds = seconds_since(t_level);
    v.stop_reason = desc.reason;
    if (aims[k] > levels[k] * (1.0 + 1e-12)) {  // the descent's "x the level" reads against the aim
      char aimed[80];
      std::snprintf(aimed, sizeof aimed, " (the loop aimed at %.4g, %.2f x the level)", aims[k],
                    aims[k] / levels[k]);
      v.stop_reason += aimed;
    }
    // The loop's coefficients belong to the iterate it ships (its best
    // compliance), not to this one; none are kept until it can ship the hook's.
    v.alpha.clear();
    if (!v.accepted) v.reason = desc.reason;
    const bool floor_bound =
        floor_refused || (floor_raised && v.certified_margin > o.descent.band * desc.level);
    if (floor_bound && v.accepted) {
      v.floor_limited = true;
      char why[260];
      std::snprintf(why, sizeof why,
                    "thinnest member: the level needs members under %d voxels thick; this is the "
                    "lightest design that met it with every member at least %d thick (%.1f %% of "
                    "the space, certified %.3g)",
                    kGenerativeMinMemberVoxels, kGenerativeMinMemberVoxels, 100.0 * v.volume_fraction,
                    v.certified_margin);
      v.reason = why;
      v.stop_reason = why;
    }
    // NO HEAVIER after a floor-limited level (section 6, part 2): a lighter level that
    // cannot go below it, refused or heavier, ships that level's design, never a heavier one.
    bool same_as_before = false;
    if (!result.versions.empty() && result.versions.back().floor_limited &&
        (!v.accepted || v.volume_fraction > result.versions.back().volume_fraction + 1e-12)) {
      const GenerativeVersion& top = result.versions.back();
      v.fill = top.fill;
      v.certified_margin = top.certified_margin;
      v.volume_fraction = top.volume_fraction;
      v.accepted = true;
      v.floor_limited = true;
      char why[260];
      std::snprintf(why, sizeof why,
                    "thinnest member: the same design as level %.4g (%.1f %% of the space, "
                    "certified %.3g); this level could not go lighter with every member at least "
                    "%d voxels thick",
                    top.level, 100.0 * v.volume_fraction, v.certified_margin,
                    kGenerativeMinMemberVoxels);
      v.reason = why;
      v.stop_reason = why;
      same_as_before = true;
    }
    if (o.max_movement_mm > 0.0) hooks.movement(v.fill, &v.movement_mm);
    // The hand-on: the loop holds the shipped design only when the level ended
    // done on its hold's kept design. After a floor-limited level the next one starts as
    // after an accepted one (section 6): handed on when the loop holds the shipped design,
    // else restarted from it; never from a lighter iterate that broke the floor. A level
    // that ships the level before's design restarts from it (the loop holds its own).
    const bool loop_holds_it =
        loop_alive && v.accepted && !same_as_before && met < 0 && !kept_fill.empty();
    if (v.accepted) {
      char name[64];
      std::snprintf(name, sizeof name, "level %.4g", levels[k]);
      from = name;
      shipped_fill = v.fill;
      if (!same_as_before)
        shipped_fraction = met >= 0 ? desc.met[static_cast<std::size_t>(met)].volume
                                    : !kept_fill.empty() ? kept_volume : last_volume;
    }
    if (v.accepted && !v.floor_limited && desc.target <= o.descent.min_target + 1e-12) {
      v.at_smallest_volume = true;
      char why[200];
      std::snprintf(why, sizeof why,
                    "held at the smallest volume: %.1f %% of the space, certified %.3g, %.2f x the level",
                    100.0 * v.volume_fraction, v.certified_margin, v.certified_margin / levels[k]);
      v.stop_reason = why;
      v.reason = why;
    }
    // Only the smallest volume ends the search (section 6, part 2): the floor is a property
    // of the path, so a lighter level may still get under it with every member thick enough.
    const bool limited = v.at_smallest_volume;
    result.versions.push_back(std::move(v));
    run_closed_level = true;
    level_iterations = 0;
    plateau_restarts = 0;
    if (++k == levels.size()) return true;
    if (limited) {  // every lighter level ships the same design, with no further run
      const GenerativeVersion top = result.versions.back();  // a copy: the vector grows below
      while (k < levels.size()) {
        GenerativeVersion c = top;
        c.level = levels[k++];
        c.steps = 0;
        c.tightenings = 0;
        c.seconds = 0.0;
        if (c.at_smallest_volume) {
          char why[200];
          std::snprintf(why, sizeof why,
                        "held at the smallest volume: the same design as level %.4g, certified %.3g, "
                        "%.2f x this level",
                        top.level, top.certified_margin, top.certified_margin / c.level);
          c.reason = why;
          c.stop_reason = why;
        }
        result.versions.push_back(std::move(c));
      }
      return true;
    }
    t_level = std::chrono::steady_clock::now();
    if (loop_holds_it) {
      desc = descent_next_level(desc, aims[k]);
      if (aims[k] > levels[k]) desc.pass_level = levels[k];
      kept_fill.clear();
      it_level = iteration;
      return false;
    }
    restart = true;
    restart_fill = shipped_fill;
    restart_fraction = shipped_fill.empty() ? seed_fraction : shipped_fraction;
    desc = descent_start(aims[k], restart_fraction, o.max_movement_mm);
    if (aims[k] > levels[k]) desc.pass_level = levels[k];
    kept_fill.clear();
    return false;
  }
};

GenerativeFallback::GenerativeFallback(const GenerativeOptions& o, double ceiling_margin,
                                       double start_fraction, double run_volume_fraction,
                                       const std::string& started_from, Hooks hooks)
    : s_(std::make_shared<State>()) {
  State& s = *s_;
  s.o = o;
  s.hooks = std::move(hooks);
  s.levels = generative_level_values(o.target_margin, o.level_offsets);
  // Each level's loop aims above it (TOReview 2026-11-29): level x (1 + aim), capped at
  // today's ceiling rule and never under the level.
  for (const double level : s.levels)
    s.aims.push_back(std::max(level, std::min(level * (1.0 + std::max(o.aim, 0.0)),
                                              o.ceiling_use * ceiling_margin)));
  s.from = started_from;
  s.run_volume_fraction = run_volume_fraction;
  s.seed_fraction = start_fraction;
  s.strength = o.strength;
  s.result.ceiling_margin = ceiling_margin;
  // Levels fall, so only the first ones can be out of the ceiling's reach. Today's
  // rule (TOReview 2026-11-29): a level above 0.95 x the ceiling is refused before
  // any run (on the Base, level 2.0 spent a whole coarse run to learn it).
  while (s.k < s.levels.size() && s.levels[s.k] > o.ceiling_use * ceiling_margin) {
    GenerativeVersion v;
    v.level = s.levels[s.k++];
    v.started_from = s.from;
    char why[200];
    std::snprintf(why, sizeof why,
                  "The whole design space, filled solid, reaches a margin of %.3g; this level needs %.3g, "
                  "above %.2f x that.",
                  ceiling_margin, v.level, o.ceiling_use);
    v.reason = why;
    s.result.versions.push_back(std::move(v));
  }
  if (s.k < s.levels.size()) {
    s.desc = descent_start(s.aims[s.k], start_fraction, o.max_movement_mm);
    if (s.aims[s.k] > s.levels[s.k]) s.desc.pass_level = s.levels[s.k];
  }
}

bool GenerativeFallback::finished() const { return s_->k >= s_->levels.size(); }

PlsmHookOutput GenerativeFallback::operator()(const PlsmHookInput& in) {
  State& s = *s_;
  PlsmHookOutput out;
  if (s.k >= s.levels.size() || s.restart) {  // closed, or waiting for a new run
    out.stop = true;
    out.stop_reason = s.restart ? "generative-restart" : "generative-done";
    return out;
  }
  if (!(s.n_active > 0.0)) {
    s.n_active = in.volume_target / s.run_volume_fraction;
    s.take_problem(in);
  }
  if (s.watched.empty()) s.watched = watched_set(*in.grid, *in.mask);
  // The forward reading the certificate uses, on the loop's own solves.
  StressConstraintOptions so = s.o.stress;
  so.scale = nullptr;
  DescentReading rd;
  double worst = 0.0;
  for (std::size_t c = 0; c < in.u.size(); ++c) {
    if (in.u[c] == nullptr) throw std::invalid_argument("generative_levels: a load case has no field");
    worst = std::max(worst, stress_aggregate(*in.grid, *in.params, *in.fill, *in.u[c], *in.bcs[c],
                                             s.watched, so, false).max_reading);
    if (s.o.max_movement_mm > 0.0)
      rd.movement_mm = std::max(
          rd.movement_mm, loaded_movement(*in.grid, *in.params, *in.fill, *in.u[c], *in.loads[c]).value);
  }
  rd.margin = worst > 0.0 ? s.strength / worst : std::numeric_limits<double>::infinity();
  rd.compliance = in.compliance;
  rd.volume = in.volume / s.n_active;
  rd.below_floor = !generative_floor_holds(*in.grid, *in.fill);  // THE FLOOR
  s.last_fill = *in.fill;
  s.last_volume = rd.volume;
  s.last_iteration = in.iteration;
  s.last_below_floor = rd.below_floor;
  ++s.level_iterations;
  bool level_over = descent_step(s.desc, s.o.descent, rd);
  if (s.desc.met_slot >= 0) s.desc.met[static_cast<std::size_t>(s.desc.met_slot)].fill = *in.fill;
  if (s.desc.phase == DescentPhase::Descend) s.kept_fill.clear();
  if (s.desc.best_now) {
    s.kept_fill = *in.fill;
    s.kept_volume = rd.volume;
  }
  if (level_over && s.desc.phase == DescentPhase::Done) {
    descent_after_certify(s.desc, s.o.descent,
                          s.hooks.certify(!s.kept_fill.empty() ? s.kept_fill : s.last_fill));
    level_over = s.desc.phase != DescentPhase::Hold;  // a miss raises and carries on
  }
  const double level_now = s.levels[s.k], headroom_now = s.desc.headroom;
  if (level_over && s.close_level(in.iteration, true)) {
    out.stop = true;
    out.stop_reason = "generative-done";
  } else if (s.restart) {
    out.stop = true;
    out.stop_reason = "generative-restart";
  }
  out.target_volume = s.desc.target * s.n_active;
  if (std::getenv("TOPOPT_GEN_TRACE") != nullptr)  // diagnostics only; off by default
    std::fprintf(stderr, "[gen] level %.3g it %d volume %.4f -> target %.4f margin %.4f x %.4f%s%s\n",
                 level_now, in.iteration, in.volume / s.n_active, s.desc.target, rd.margin,
                 headroom_now, rd.below_floor ? " under floor" : "",
                 level_over ? (s.restart ? " level over, restart" : " level over") : "");
  return out;
}

void GenerativeFallback::begin_run(double run_volume_fraction) {
  State& s = *s_;
  s.run_volume_fraction = run_volume_fraction;
  s.n_active = 0.0;  // read again from the new run's first target
  s.restart = false;
  s.run_closed_level = false;
  s.last_fill.clear();
  if (!s.continue_level) s.kept_fill.clear();
  s.continue_level = false;
  s.it_level = 0;
}

bool GenerativeFallback::close_after_run(const std::string& loop_stop_reason) {
  State& s = *s_;
  if (s.k >= s.levels.size()) return false;
  if (s.restart) return true;  // the hook stopped the run for the next level
  if (s.last_fill.empty()) return false;  // the hook never ran
  // A PLATEAU STOP MAY NOT END A LEVEL that is still over its band, above the
  // floor and above the smallest volume (TOReview 2026-11-29: on the stand the
  // loop's compliance went flat after 12 iterations, the frozen part carrying
  // the stiffness, and level 2.0 shipped at 76 %). The level carries on in a new
  // run from the design the loop stopped on, at its volume; its descent state
  // goes on unchanged. At most kPlateauRestarts such restarts per level.
  constexpr int kPlateauRestarts = 40;
  if (loop_stop_reason.find("plateau") != std::string::npos &&
      s.desc.headroom > s.o.descent.band && !s.last_below_floor &&
      s.desc.target > s.o.descent.min_target + 1e-12 && s.plateau_restarts < kPlateauRestarts) {
    ++s.plateau_restarts;
    s.restart = true;
    s.restart_fill = s.last_fill;
    s.restart_fraction = s.last_volume;
    s.continue_level = true;
    return true;
  }
  // The loop stopped on its own first (its iteration limit, or a plateau with the
  // level within its band, under the floor or at the smallest volume): the level
  // in progress is judged by the file check on its kept design.
  const double cm = s.hooks.certify(!s.kept_fill.empty() ? s.kept_fill : s.last_fill);
  s.desc.certified = cm;
  s.desc.phase = cm >= s.levels[s.k] ? DescentPhase::Done : DescentPhase::Refused;
  char why[220];
  std::snprintf(why, sizeof why, "The loop stopped (%s) with this level at a margin of %.3g against %.3g.",
                loop_stop_reason.c_str(), cm, s.levels[s.k]);
  s.desc.reason = why;
  if (s.close_level(s.last_iteration, false)) return false;
  return s.restart;
}

const std::vector<double>& GenerativeFallback::restart_fill() const { return s_->restart_fill; }
double GenerativeFallback::restart_fraction() const { return s_->restart_fraction; }

GenerativeResult GenerativeFallback::finish() {
  State& s = *s_;
  while (s.k < s.levels.size()) {
    GenerativeVersion v;
    v.level = s.levels[s.k++];
    v.started_from = s.from;
    v.reason = "Not reached: the loop stopped first.";
    s.result.versions.push_back(std::move(v));
  }
  return s.result;
}

GenerativeResult generative_levels(const VoxelGrid& grid, const SimpParams& params,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   const SimpOptions& base, const DesignMask& mask,
                                   const PlsmOptions& plsm, const GenerativeOptions& o,
                                   const std::vector<double>& start) {
  if (!(o.strength > 0.0)) throw std::invalid_argument("generative_levels: strength must be > 0");
  if (!(o.target_margin > 0.0)) throw std::invalid_argument("generative_levels: margin must be > 0");
  const std::size_t N = grid.voxel_count();
  std::vector<LoadCase> cases;
  if (!base.scenarios.empty())
    for (const SimpScenario& s : base.scenarios) cases.push_back({&s.bcs, &s.loads});
  else
    cases.push_back({&bcs, &loads});

  // The stiffness law the loop solves with, seen on its first hook call; the
  // default certificate uses the same law.
  SimpParams loop_params = params;
  bool have_loop_params = false;

  const std::vector<char> watched_in = watched_set(grid, mask);
  auto own_reading = [&](const std::vector<double>& fill, std::vector<double>* movement) {
    const SimpParams& P = have_loop_params ? loop_params : params;
    StressConstraintOptions so = o.stress;
    so.scale = nullptr;  // the certificate keeps stage 2's reading; the factor is the loop's
    double worst = 0.0;
    if (movement) movement->clear();
    for (const LoadCase& c : cases) {
      const FeaSolution u = fea_solve_cg_matfree(grid, stress_constraint_moduli(grid, P, fill),
                                                 P.poisson, *c.bcs, *c.loads, 1e-10, 0);
      worst = std::max(worst, stress_aggregate(grid, P, fill, u, *c.bcs, watched_in, so, false).max_reading);
      if (movement) movement->push_back(loaded_movement(grid, P, fill, u, *c.loads).value);
    }
    return worst;
  };
  auto certify = [&](const std::vector<double>& fill) {
    if (o.certify) return o.certify(fill);
    const double worst = own_reading(fill, nullptr);
    return worst > 0.0 ? o.strength / worst : std::numeric_limits<double>::infinity();
  };

  GenerativeResult result;
  std::vector<double> solid(N, 0.0);
  for (std::size_t e = 0; e < N; ++e)
    if (grid.tags[e] != VoxelTag::Empty && mask[e] != MaskValue::FrozenVoid) solid[e] = 1.0;
  result.ceiling_margin = certify(solid);

  std::vector<double> carry = start;  // the next level's start design
  std::string carry_name = start.empty() ? "seed" : "start design";
  if (o.mode == GenerativeMode::Fallback) {
    // ── the fallback (plan section 2b): ONE run of today's stiffness loop carries
    // every level, heaviest first. The hook lowers the loop's volume target by the
    // descent rules (generative_descent.hpp); when a level is done it certifies the
    // hold's strongest design, records it as that level's version and hands the
    // target on to the next level, so no level restarts from a re-fitted design.
    SimpOptions so_run = base;
    so_run.volume_fraction = o.start_volume_fraction;
    PlsmOptions p = plsm;
    // The loop's own code, with its step held to `move`: at today's full step the
    // iterates jump about a settled shape (the 16 x 6 x 6 beam read margins from
    // 0.02 to 4 at one fixed target, 2026-11-29), so no reading could steer it.
    p.move = o.move;
    if (!start.empty()) {
      so_run.initial_design = start;
      so_run.volume_fraction = std::max(1e-3, std::min(1.0, active_fraction(grid, mask, start)));
      p.seed = "inherit";
    }
    GenerativeFallback::Hooks hooks;
    hooks.certify = certify;
    hooks.movement = [&](const std::vector<double>& f, std::vector<double>* m) { own_reading(f, m); };
    hooks.fraction = [&](const std::vector<double>& f) { return active_fraction(grid, mask, f); };
    GenerativeFallback fb(o, result.ceiling_margin,
                          start.empty() ? o.start_volume_fraction : active_fraction(grid, mask, start),
                          so_run.volume_fraction, carry_name, hooks);
    if (fb.finished()) return fb.finish();
    p.constraint_hook = [&](const PlsmHookInput& in) {
      if (!have_loop_params) {
        loop_params = *in.params;
        have_loop_params = true;
      }
      if (in.u.size() != cases.size())
        throw std::invalid_argument("generative_levels: the hook's load cases differ from the job's");
      return fb(in);
    };
    // One run carries the levels while the loop holds each shipped design; a new
    // run starts the next level from the shipped design otherwise (the hand-on).
    // Bounded: a level closes in each run, or carries on after a plateau stop at
    // most 40 times (close_after_run).
    for (std::size_t run = 0; run < 41 * (o.level_offsets.size() + 1); ++run) {
      SimpOptions so_r = so_run;
      PlsmOptions p_r = p;
      if (run > 0 && !fb.restart_fill().empty()) {
        so_r.initial_design = fb.restart_fill();
        so_r.volume_fraction = std::max(1e-3, std::min(1.0, fb.restart_fraction()));
        p_r.seed = "inherit";
      }
      fb.begin_run(so_r.volume_fraction);
      const PlsmRunResult r = plsm_optimize(grid, params, bcs, loads, so_r, mask, p_r);
      if (!fb.close_after_run(r.stop_reason)) break;
    }
    return fb.finish();
  }

  for (double off : o.level_offsets) {
    const double level = o.target_margin + off;
    GenerativeVersion v;
    v.level = level;
    v.started_from = carry_name;
    const auto t0 = std::chrono::steady_clock::now();
    if (level > o.ceiling_use * result.ceiling_margin) {
      char why[200];
      std::snprintf(why, sizeof why,
                    "The whole design space, filled solid, reaches a margin of %.3g; this level needs %.3g, "
                    "above %.2f x that.",
                    result.ceiling_margin, level, o.ceiling_use);
      v.reason = why;
      result.versions.push_back(v);
      continue;
    }

    double sigma_lim = o.strength / level;
    std::vector<double> run_start = carry;
    // With refresh_every > 1: the normalisation factor per (load case, group),
    // kept for the whole level and never lowered within it.
    std::vector<double> level_c;
    for (int attempt = 0; attempt <= o.max_tightenings; ++attempt) {
      // ── one loop run with the hook ─────────────────────────────────────────
      std::vector<StressNormalisation> norm(cases.size());
      std::vector<std::vector<char>> groups;  // per (load case, group), frozen between refreshes
      std::vector<double> volumes, scale;
      std::vector<char> watched;
      StressConstraintOptions so = o.stress;
      so.cg_tolerance = o.adjoint_tolerance;
      PlsmOptions p = plsm;
      p.move = o.move;
      p.constraint_hook = [&](const PlsmHookInput& in) {
        if (!have_loop_params) {
          loop_params = *in.params;
          have_loop_params = true;
        }
        const std::vector<double>& fill = *in.fill;
        if (watched.empty()) watched = watched_set(grid, *in.mask);
        if (o.wall_factor && (in.iteration - 1) % std::max(1, o.wall_factor_every) == 0) {
          scale = o.wall_factor(fill);
          so.scale = scale.size() == N ? &scale : nullptr;
        }
        if (in.u.size() != cases.size())
          throw std::invalid_argument("generative_levels: the hook's load cases differ from the job's");
        PlsmHookOutput out;
        out.minimise_volume = true;
        bool any_adjoint_failed = false;
        for (std::size_t s = 0; s < cases.size(); ++s) {
          if (in.u[s] == nullptr) throw std::invalid_argument("generative_levels: a load case has no field");
          // The groups: the read voxels ranked by their reading and split into K of
          // equal count. Re-made only on a refresh iteration (every iteration by
          // default; every refresh_every otherwise), so that between refreshes the
          // update models the very function it is measured on next.
          const int K = std::max(1, o.clusters);
          const bool refresh = (in.iteration - 1) % std::max(1, o.refresh_every) == 0 ||
                               groups.size() < (s + 1) * static_cast<std::size_t>(K);
          if (refresh) {
            const StrengthAggregate all =
                stress_aggregate(grid, *in.params, fill, *in.u[s], *in.bcs[s], watched, so, false);
            std::vector<std::size_t> order;
            for (std::size_t e = 0; e < N; ++e)
              if (all.reading[e] > 0.0) order.push_back(e);
            std::sort(order.begin(), order.end(), [&](std::size_t a2, std::size_t b2) {
              return all.reading[a2] != all.reading[b2] ? all.reading[a2] > all.reading[b2] : a2 < b2;
            });
            if (groups.size() < (s + 1) * static_cast<std::size_t>(K))
              groups.resize((s + 1) * static_cast<std::size_t>(K));
            for (int k = 0; k < K; ++k) {
              std::vector<char>& wk = groups[s * static_cast<std::size_t>(K) + static_cast<std::size_t>(k)];
              wk.assign(N, 0);
              const std::size_t lo = order.size() * static_cast<std::size_t>(k) / static_cast<std::size_t>(K);
              const std::size_t hi = order.size() * static_cast<std::size_t>(k + 1) / static_cast<std::size_t>(K);
              for (std::size_t t = lo; t < hi; ++t) wk[order[t]] = 1;
            }
          }
          for (int k = 0; k < K; ++k) {
            const std::vector<char>& wk = groups[s * static_cast<std::size_t>(K) + static_cast<std::size_t>(k)];
            // A design the step has nearly cut apart can stall the adjoint solve:
            // then the constraint keeps its value, gets no gradient this
            // iteration, and the iterate is not marked feasible.
            StrengthAggregate A;
            try {
              A = stress_aggregate(grid, *in.params, fill, *in.u[s], *in.bcs[s], wk, so, true);
            } catch (const std::exception&) {
              A = stress_aggregate(grid, *in.params, fill, *in.u[s], *in.bcs[s], wk, so, false);
              A.d_value.assign(N, 0.0);
              any_adjoint_failed = true;
            }
            const std::size_t slot = s * static_cast<std::size_t>(K) + static_cast<std::size_t>(k);
            if (norm.size() <= slot) norm.resize(slot + 1);
            double c;
            if (o.refresh_every <= 1) {
              c = stress_normalisation_update(norm[slot], A.max_reading, A.value);  // Le, every iteration
            } else {
              // Frozen between refreshes; on a refresh set to max / G, never lower
              // than before within this level (the constraint stays conservative).
              if (level_c.size() <= slot) level_c.resize(slot + 1, 0.0);
              if (refresh && A.value > 0.0) level_c[slot] = std::max(level_c[slot], A.max_reading / A.value);
              if (!(level_c[slot] > 0.0)) level_c[slot] = 1.0;
              c = level_c[slot];
              norm[slot].c = c;
            }
            out.g.push_back(stress_constraint_value(c, A.value, sigma_lim));
            std::vector<double> d(A.d_value);
            for (double& x : d) x *= c / sigma_lim;
            out.dg_dfill.push_back(std::move(d));
          }
          if (o.max_movement_mm > 0.0) {
            const LoadedMovement M = loaded_movement(grid, *in.params, fill, *in.u[s], *in.loads[s]);
            out.g.push_back(M.value / o.max_movement_mm - 1.0);
            std::vector<double> dm(M.d_value);
            for (double& x : dm) x /= o.max_movement_mm;
            out.dg_dfill.push_back(std::move(dm));
          }
        }
        const double gmax = *std::max_element(out.g.begin(), out.g.end());
        const bool holds = gmax <= o.feasible_tol && !any_adjoint_failed;
        out.feasible = holds;  // the loop ships the lightest iterate that held
        if (std::getenv("TOPOPT_GEN_TRACE") != nullptr) {  // diagnostics only; off by default
          double dmax = 0.0;
          for (const auto& d : out.dg_dfill)
            for (double x : d) dmax = std::max(dmax, std::fabs(x));
          std::fprintf(stderr, "[gen] level %.3g it %d volume %.1f / target %.1f gmax %.4g |dg|max %.3g c %.4g%s\n",
                       level, in.iteration, in.volume, in.volume_target, gmax, dmax, norm[0].c,
                       holds ? " holds" : "");
        }
        volumes.push_back(in.volume);
        const int w = std::max(1, o.settle_window);
        if (holds && static_cast<int>(volumes.size()) > w) {
          const double before = volumes[volumes.size() - 1 - static_cast<std::size_t>(w)];
          if (std::fabs(in.volume - before) <= o.settle_tol * std::max(in.volume, 1e-30)) {
            out.stop = true;
            out.stop_reason = "generative-settled";
          }
        }
        return out;
      };
      SimpOptions so_run = base;
      so_run.volume_fraction = o.start_volume_fraction;
      if (!run_start.empty()) {
        so_run.initial_design = run_start;
        so_run.volume_fraction = std::max(1e-3, std::min(1.0, active_fraction(grid, mask, run_start)));
        p.seed = "inherit";
      }
      const PlsmRunResult r = plsm_optimize(grid, params, bcs, loads, so_run, mask, p);
      v.steps += r.optimization.iterations;
      v.stop_reason = r.stop_reason;
      v.alpha = r.alpha;
      v.normalisation.clear();
      for (const StressNormalisation& nn : norm) v.normalisation.push_back(nn.c);
      // The loop ships the lightest iterate that held (or, when none did, the last
      // one, with "+no-feasible-iterate" in its stop reason).
      v.fill = r.optimization.physical_density;
      v.certified_margin = certify(v.fill);
      v.volume_fraction = active_fraction(grid, mask, v.fill);
      if (v.certified_margin >= level) {
        v.accepted = true;
        break;
      }
      if (attempt == o.max_tightenings) break;
      sigma_lim *= std::max(0.5, v.certified_margin / level);  // the miss ratio, at most halved
      run_start = v.fill;
      ++v.tightenings;
    }
    if (o.max_movement_mm > 0.0) own_reading(v.fill, &v.movement_mm);
    v.seconds = seconds_since(t0);
    if (!v.accepted) {
      char why[220];
      std::snprintf(why, sizeof why,
                    "Reached a margin of %.3g against the %.3g this level needs, after %d tightening%s.",
                    v.certified_margin, level, v.tightenings, v.tightenings == 1 ? "" : "s");
      v.reason = why;
    } else {
      carry = v.fill;
      char name[64];
      std::snprintf(name, sizeof name, "level %.4g", level);
      carry_name = name;
    }
    result.versions.push_back(std::move(v));
  }
  return result;
}

namespace {

std::string gj_num(double x) {
  if (!std::isfinite(x)) return std::string("null");
  char b[40];
  std::snprintf(b, sizeof b, "%.6g", x);
  return std::string(b);
}

std::string gj_quote(const std::string& s) {
  std::string q = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') q += '\\';
    q += c;
  }
  return q + "\"";
}

std::string gj_head(const GenerativeOptions& o, double ceiling_margin) {
  std::string j = "{\"schema\":1,\"target_margin\":" + gj_num(o.target_margin) + ",\"levels\":[";
  for (std::size_t i = 0; i < o.level_offsets.size(); ++i)
    j += (i ? "," : "") + gj_num(o.target_margin + o.level_offsets[i]);
  j += "],\"max_movement_mm\":" + (o.max_movement_mm > 0.0 ? gj_num(o.max_movement_mm) : std::string("null"));
  j += ",\"ceiling_margin\":" + gj_num(ceiling_margin);
  return j;
}

// The versions array of one shape; `states` (one per version, "" = none) or null.
std::string gj_versions(const GenerativeResult& r, const std::vector<std::string>* states) {
  std::string j = "[";
  for (std::size_t i = 0; i < r.versions.size(); ++i) {
    const GenerativeVersion& v = r.versions[i];
    const std::string state = states && i < states->size() ? (*states)[i] : std::string();
    j += i ? "," : "";
    j += "{\"level\":" + gj_num(v.level) + ",\"status\":" + gj_quote(v.accepted ? "accepted" : "refused") +
         ",\"certified_margin\":" + gj_num(v.certified_margin) +
         ",\"shown_margin\":null,\"printed_grams\":null,\"solid_grams\":null" +
         ",\"volume_fraction\":" + gj_num(v.volume_fraction) + ",\"movement_mm\":[";
    for (std::size_t m = 0; m < v.movement_mm.size(); ++m) j += (m ? "," : "") + gj_num(v.movement_mm[m]);
    j += "],\"steps\":" + std::to_string(v.steps) + ",\"tightenings\":" + std::to_string(v.tightenings) +
         ",\"seconds\":" + gj_num(v.seconds) + ",\"started_from\":" + gj_quote(v.started_from) +
         ",\"state\":" + (state.empty() ? std::string("null") : gj_quote(state)) +
         ",\"stop_reason\":" + gj_quote(v.stop_reason) +
         ",\"reason\":" + (v.reason.empty() ? std::string("null") : gj_quote(v.reason)) +
         ",\"worst_site_mm\":null}";
  }
  return j + "]";
}

}  // namespace

std::string generative_report_json(const GenerativeResult& r, const GenerativeOptions& o,
                                   int shape_id, const std::string& recipe_json) {
  std::string j = gj_head(o, r.ceiling_margin);
  j += ",\"shapes\":[{\"shape\":" + std::to_string(shape_id) + ",\"recipe\":" +
       (recipe_json.empty() ? std::string("null") : recipe_json) +
       ",\"same_as\":null,\"overlap_max\":null,\"versions\":";
  j += gj_versions(r, nullptr);
  j += "}]}";
  return j;
}

std::string generative_shapes_json(const GenerativeShapesResult& r, const GenerativeOptions& o) {
  std::string j = gj_head(o, r.ceiling_margin);
  j += ",\"sturdiest_level\":" + (r.top_level >= 0 ? gj_num(r.top_margin) : std::string("null"));
  j += ",\"shapes\":[";
  for (std::size_t i = 0; i < r.shapes.size(); ++i) {
    const GenerativeShape& sh = r.shapes[i];
    j += i ? "," : "";
    j += "{\"shape\":" + std::to_string(sh.shape) + ",\"recipe\":" +
         (sh.recipe_json.empty() ? std::string("null") : sh.recipe_json) +
         ",\"same_as\":" + (sh.same_as > 0 ? std::to_string(sh.same_as) : std::string("null")) +
         ",\"overlap_max\":" + (sh.overlaps.empty() ? std::string("null") : gj_num(sh.overlap_max)) +
         ",\"shown\":" + (sh.shown ? "true" : "false") + ",\"versions\":" + gj_versions(sh.result, &sh.states) +
         "}";
  }
  return j + "]}";
}

// ── SHAPES FIRST (plan section 2; TOReview 2026-11-29) ─────────────────────────

int generative_top_level(const GenerativeOptions& o, double ceiling_margin) {
  const std::vector<double> levels = generative_level_values(o.target_margin, o.level_offsets);
  for (std::size_t i = 0; i < levels.size(); ++i)
    if (!(levels[i] > o.ceiling_use * ceiling_margin)) return static_cast<int>(i);
  return -1;
}

double generative_active_fraction(const VoxelGrid& grid, const DesignMask& mask,
                                  const std::vector<double>& fill) {
  return active_fraction(grid, mask, fill);
}

const std::vector<double>* generative_top_fill(const GenerativeShape& shape, double top_margin) {
  for (const GenerativeVersion& v : shape.result.versions)
    if (std::abs(v.level - top_margin) <= 1e-9 * std::max(1.0, top_margin))
      return v.accepted && !v.fill.empty() ? &v.fill : nullptr;
  return nullptr;
}

void generative_judge_shape(std::vector<GenerativeShape>& shapes, double top_margin,
                            const DesignMask& mask) {
  if (shapes.empty()) return;
  GenerativeShape& c = shapes.back();
  c.overlaps.clear();
  c.overlap_max = 0.0;
  c.same_as = 0;
  c.shown = true;
  const std::vector<double>* cf = generative_top_fill(c, top_margin);
  if (cf == nullptr) return;  // nothing to compare: shown with its refusal
  std::vector<std::vector<double>> earlier;
  std::vector<int> ids;
  for (std::size_t i = 0; i + 1 < shapes.size(); ++i) {
    if (shapes[i].same_as != 0) continue;  // a repeat is compared through the shape it repeats
    const std::vector<double>* f = generative_top_fill(shapes[i], top_margin);
    if (f == nullptr || f->size() != cf->size()) continue;
    earlier.push_back(*f);
    ids.push_back(shapes[i].shape);
  }
  if (earlier.empty()) return;
  const SameShape ss = same_shape_as(earlier, *cf, mask);
  c.overlaps = ss.overlaps;
  c.overlap_max = ss.overlap_max;
  if (ss.same_as >= 0) {
    c.same_as = ids[static_cast<std::size_t>(ss.same_as)];
    c.shown = false;
  }
}

GenerativeShapesResult generative_shapes(const VoxelGrid& grid, const SimpParams& params,
                                         const std::vector<DirichletBC>& bcs,
                                         const std::vector<NodalLoad>& loads,
                                         const SimpOptions& base, const DesignMask& mask,
                                         const PlsmOptions& plsm, const GenerativeOptions& o,
                                         int shapes, const Vec3& box_min, const Vec3& box_max) {
  if (shapes < 1) throw std::invalid_argument("generative_shapes: at least one shape");
  GenerativeShapesResult out;
  // Shape 1: today's run, every level, from the loop's own seed.
  GenerativeShape first;
  first.shape = 1;
  first.recipe = shape_recipe(1, ShapeRecipeKind::HolePattern, box_min, box_max, grid.spacing);
  first.recipe_json = shape_recipe_json(first.recipe);
  first.result = generative_levels(grid, params, bcs, loads, base, mask, plsm, o);
  out.ceiling_margin = first.result.ceiling_margin;
  out.top_level = generative_top_level(o, out.ceiling_margin);
  out.shapes.push_back(std::move(first));
  if (out.top_level < 0) return out;  // the ceiling refuses every level: one shape says so
  out.top_margin = generative_level_values(o.target_margin, o.level_offsets)[static_cast<std::size_t>(out.top_level)];
  // Shapes 2 and on: the sturdiest level only, from their recipe's start.
  GenerativeOptions top = o;
  top.level_offsets = {o.level_offsets[static_cast<std::size_t>(out.top_level)]};
  for (int k = 2; k <= shapes; ++k) {
    GenerativeShape sk;
    sk.shape = k;
    sk.recipe = shape_recipe(k, ShapeRecipeKind::HolePattern, box_min, box_max, grid.spacing);
    sk.recipe_json = shape_recipe_json(sk.recipe);
    const std::vector<double> start = shape_recipe_start(grid, mask, sk.recipe);
    sk.result = generative_levels(grid, params, bcs, loads, base, mask, plsm, top, start);
    for (GenerativeVersion& v : sk.result.versions)
      if (v.started_from == "start design") v.started_from = "recipe " + std::to_string(k);
    out.shapes.push_back(std::move(sk));
    generative_judge_shape(out.shapes, out.top_margin, mask);
  }
  return out;
}

}  // namespace topopt
