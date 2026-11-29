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
      const FeaSolution u = fea_solve_cg(grid, stress_constraint_moduli(grid, P, fill), P.poisson,
                                         *c.bcs, *c.loads, 1e-10, 0);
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
    const std::vector<double> levels = generative_level_values(o.target_margin, o.level_offsets);
    std::size_t k = 0;  // the level in progress
    std::string from = carry_name;
    auto t_level = std::chrono::steady_clock::now();
    int it_level = 0;
    auto why_ceiling = [&](double level) {
      char why[200];
      std::snprintf(why, sizeof why,
                    "The whole design space, filled solid, reaches a margin of %.3g; this level needs %.3g.",
                    result.ceiling_margin, level);
      return std::string(why);
    };
    // Levels fall, so only the first ones can be out of the ceiling's reach.
    while (k < levels.size() && result.ceiling_margin < o.ceiling_use * levels[k]) {
      GenerativeVersion v;
      v.level = levels[k++];
      v.started_from = from;
      v.reason = why_ceiling(v.level);
      result.versions.push_back(std::move(v));
    }
    if (k == levels.size()) return result;

    DescentState desc = descent_start(
        levels[k], start.empty() ? o.start_volume_fraction : active_fraction(grid, mask, start),
        o.max_movement_mm);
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
    double n_active = 0.0;  // the loop's count, read back from its first target
    std::vector<char> watched;
    std::vector<double> last_fill;  // the design the loop evaluated last
    std::vector<double> kept_fill;  // the current hold's strongest design
    double last_volume = 0.0, kept_volume = 0.0;  // their volumes, the loop's measure
    int last_iteration = 0;

    // Record the level in progress (DONE or REFUSED) and move to the next.
    // Returns true when no level is left.
    auto close_level = [&](int iteration) {
      // A level ships the lightest design it has seen that certifies at or above it,
      // however it ended (TOReview 2026-11-29): the met designs lighter than the one
      // it ended on go through the file check, lightest first.
      const double ended_volume = !kept_fill.empty() ? kept_volume : last_volume;
      const std::vector<double>& ended_fill = !kept_fill.empty() ? kept_fill : last_fill;
      const double ended_margin = desc.certified;  // before a lighter design replaces it
      const int met = descent_ship_lightest(
          desc, [&](const DescentCandidate& c) { return certify(c.fill); }, ended_volume);
      GenerativeVersion v;
      v.level = levels[k];
      v.started_from = from;
      v.accepted = desc.phase == DescentPhase::Done;
      v.fill = met >= 0 ? desc.met[static_cast<std::size_t>(met)].fill
                        : !kept_fill.empty() ? kept_fill : last_fill;
      v.certified_margin = desc.certified > 0.0 ? desc.certified : certify(v.fill);
      v.volume_fraction = active_fraction(grid, mask, v.fill);
      v.ended_margin = met >= 0 ? ended_margin : v.certified_margin;
      v.ended_volume_fraction = met >= 0 ? active_fraction(grid, mask, ended_fill) : v.volume_fraction;
      v.steps = iteration - it_level;
      v.tightenings = desc.raises + desc.certify_raises;
      v.seconds = seconds_since(t_level);
      v.stop_reason = desc.reason;
      // The loop's coefficients belong to the iterate it ships (its best
      // compliance), not to this one; none are kept until it can ship the hook's.
      v.alpha.clear();
      if (!v.accepted) v.reason = desc.reason;
      if (o.max_movement_mm > 0.0) own_reading(v.fill, &v.movement_mm);
      if (v.accepted) {
        char name[64];
        std::snprintf(name, sizeof name, "level %.4g", levels[k]);
        from = name;
      }
      result.versions.push_back(std::move(v));
      if (++k == levels.size()) return true;
      desc = descent_next_level(desc, levels[k]);
      kept_fill.clear();
      it_level = iteration;
      t_level = std::chrono::steady_clock::now();
      return false;
    };

    p.constraint_hook = [&](const PlsmHookInput& in) {
      if (!have_loop_params) {
        loop_params = *in.params;
        have_loop_params = true;
      }
      if (in.u.size() != cases.size())
        throw std::invalid_argument("generative_levels: the hook's load cases differ from the job's");
      if (!(n_active > 0.0)) n_active = in.volume_target / so_run.volume_fraction;
      if (watched.empty()) watched = watched_set(grid, *in.mask);
      // The forward reading the certificate uses, on the loop's own solves.
      StressConstraintOptions so = o.stress;
      so.scale = nullptr;
      DescentReading rd;
      double worst = 0.0;
      for (std::size_t s = 0; s < cases.size(); ++s) {
        if (in.u[s] == nullptr) throw std::invalid_argument("generative_levels: a load case has no field");
        worst = std::max(worst, stress_aggregate(grid, *in.params, *in.fill, *in.u[s], *in.bcs[s],
                                                 watched, so, false).max_reading);
        if (o.max_movement_mm > 0.0)
          rd.movement_mm = std::max(
              rd.movement_mm, loaded_movement(grid, *in.params, *in.fill, *in.u[s], *in.loads[s]).value);
      }
      rd.margin = worst > 0.0 ? o.strength / worst : std::numeric_limits<double>::infinity();
      rd.compliance = in.compliance;
      rd.volume = in.volume / n_active;
      last_fill = *in.fill;
      last_volume = rd.volume;
      last_iteration = in.iteration;
      bool level_over = descent_step(desc, o.descent, rd);
      if (desc.met_slot >= 0) desc.met[static_cast<std::size_t>(desc.met_slot)].fill = *in.fill;
      if (desc.phase == DescentPhase::Descend) kept_fill.clear();
      if (desc.best_now) {
        kept_fill = *in.fill;
        kept_volume = rd.volume;
      }
      if (level_over && desc.phase == DescentPhase::Done) {
        descent_after_certify(desc, o.descent, certify(!kept_fill.empty() ? kept_fill : last_fill));
        level_over = desc.phase != DescentPhase::Hold;  // a miss raises and carries on
      }
      PlsmHookOutput out;
      const double level_now = levels[k], headroom_now = desc.headroom;
      if (level_over && close_level(in.iteration)) {
        out.stop = true;
        out.stop_reason = "generative-done";
      }
      out.target_volume = desc.target * n_active;
      if (std::getenv("TOPOPT_GEN_TRACE") != nullptr)  // diagnostics only; off by default
        std::fprintf(stderr, "[gen] level %.3g it %d volume %.4f -> target %.4f margin %.4f x %.4f%s\n",
                     level_now, in.iteration, in.volume / n_active, desc.target, rd.margin,
                     headroom_now, level_over ? " level over" : "");
      return out;
    };
    const PlsmRunResult r = plsm_optimize(grid, params, bcs, loads, so_run, mask, p);
    if (k < levels.size()) {
      // The loop stopped on its own (its iteration limit) first: the level in
      // progress is judged by the file check on its kept design; the rest are not
      // reached.
      const double cm = certify(!kept_fill.empty() ? kept_fill : last_fill);
      desc.certified = cm;
      desc.phase = cm >= levels[k] ? DescentPhase::Done : DescentPhase::Refused;
      char why[220];
      std::snprintf(why, sizeof why, "The loop stopped (%s) with this level at a margin of %.3g against %.3g.",
                    r.stop_reason.c_str(), cm, levels[k]);
      desc.reason = why;
      if (!close_level(last_iteration))
        while (k < levels.size()) {
          GenerativeVersion v;
          v.level = levels[k++];
          v.started_from = from;
          v.reason = "Not reached: the loop stopped first.";
          result.versions.push_back(std::move(v));
        }
    }
    return result;
  }

  for (double off : o.level_offsets) {
    const double level = o.target_margin + off;
    GenerativeVersion v;
    v.level = level;
    v.started_from = carry_name;
    const auto t0 = std::chrono::steady_clock::now();
    if (result.ceiling_margin < o.ceiling_use * level) {
      char why[200];
      std::snprintf(why, sizeof why,
                    "The whole design space, filled solid, reaches a margin of %.3g; this level needs %.3g.",
                    result.ceiling_margin, level);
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

std::string generative_report_json(const GenerativeResult& r, const GenerativeOptions& o,
                                   int shape_id, const std::string& recipe_json) {
  auto num = [](double x) {
    if (!std::isfinite(x)) return std::string("null");
    char b[40];
    std::snprintf(b, sizeof b, "%.6g", x);
    return std::string(b);
  };
  auto quote = [](const std::string& s) {
    std::string q = "\"";
    for (char c : s) {
      if (c == '"' || c == '\\') q += '\\';
      q += c;
    }
    return q + "\"";
  };
  std::string j = "{\"schema\":1,\"target_margin\":" + num(o.target_margin) + ",\"levels\":[";
  for (std::size_t i = 0; i < o.level_offsets.size(); ++i)
    j += (i ? "," : "") + num(o.target_margin + o.level_offsets[i]);
  j += "],\"max_movement_mm\":" + (o.max_movement_mm > 0.0 ? num(o.max_movement_mm) : std::string("null"));
  j += ",\"ceiling_margin\":" + num(r.ceiling_margin);
  j += ",\"shapes\":[{\"shape\":" + std::to_string(shape_id) + ",\"recipe\":" +
       (recipe_json.empty() ? std::string("null") : recipe_json) +
       ",\"same_as\":null,\"overlap_max\":null,\"versions\":[";
  for (std::size_t i = 0; i < r.versions.size(); ++i) {
    const GenerativeVersion& v = r.versions[i];
    j += i ? "," : "";
    j += "{\"level\":" + num(v.level) + ",\"status\":" + quote(v.accepted ? "accepted" : "refused") +
         ",\"certified_margin\":" + num(v.certified_margin) +
         ",\"shown_margin\":null,\"printed_grams\":null,\"solid_grams\":null" +
         ",\"volume_fraction\":" + num(v.volume_fraction) + ",\"movement_mm\":[";
    for (std::size_t m = 0; m < v.movement_mm.size(); ++m) j += (m ? "," : "") + num(v.movement_mm[m]);
    j += "],\"steps\":" + std::to_string(v.steps) + ",\"tightenings\":" + std::to_string(v.tightenings) +
         ",\"seconds\":" + num(v.seconds) + ",\"started_from\":" + quote(v.started_from) +
         ",\"state\":null,\"stop_reason\":" + quote(v.stop_reason) +
         ",\"reason\":" + (v.reason.empty() ? std::string("null") : quote(v.reason)) +
         ",\"worst_site_mm\":null}";
  }
  j += "]}]}";
  return j;
}

}  // namespace topopt
