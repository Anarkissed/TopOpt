// to_strengthen.inc -- strengthen_versions and its helpers: the strengthen ladder.
//
// TO rebuild stage 0 (docs/design/to-rebuild/05-workplan.md): moved out of
// run_job.cpp unchanged, line for line. This is NOT a translation unit: it is
// included by run_job.cpp at the place the code used to stand, inside
// namespace topopt, so every name resolves exactly as before. Do not compile
// it on its own and do not include it anywhere else.

// STAGE 6 (TOReview 2026-11-29): the generative dispatch below needs
// generative.hpp, which run_job.cpp does not include. This file is included
// inside namespace topopt { namespace { ... } }, so both are closed around the
// include and reopened.
}  // namespace
}  // namespace topopt
#include "topopt/design_state.hpp"
#include "topopt/generative.hpp"
namespace topopt {
namespace {

// ── "REDESIGN TO STRENGTHEN" (CORE LIST item 50) ─────────────────────────────
// The reviewer's brief of 2026-10-24 22:59, approved 01:52 (arm B dropped), with
// the search changed after the sample (02:16): the margin can sit on a plateau
// set by frozen features, so the fraction is BRACKETED (halved while the aim
// holds, doubled while it fails, then bisected) instead of moved +-5 % a step.
//
// Every optimize is an ordinary one-rung minimize_plastic call on the run's own
// (domain_box_only, volume_basis_domain) options; no solver file is involved.
// The coarse runs start fresh; a version's fine run starts from the passing
// coarse design with its loose pieces taken out (clean_strengthen_start; ruling
// 2026-10-25), a repair from the design it repairs, cleaned the same way. Each version's fraction is searched on a res/2 grid, the
// version is then run once at the job's resolution and VERIFIED: its exported
// solid (variant_export_model_mesh, the shell the file carries) re-voxelized and
// certified by analyze_job, the same certification `topopt-cli analyze` runs.
// THE LADDER (his decision of 2026-10-26, replacing 25 / 50 / 75 % less worst stress):
// version 1's target is the user's safety margin (the lightest redesign that is just
// safe), versions 2 and 3 each 10 % over the version before, on its VERIFIED margin.
constexpr double kStrengthenLadderStep = 1.10;
constexpr double kStrengthenDelta = 0.10;     // aim above the target (da Silva 2021)
constexpr double kStrengthenGamma = 0.75;     // the repair's exponent
constexpr double kStrengthenCeilingUse = 0.95;
constexpr double kStrengthenStepOver = 1.05;  // each version >= 1.05 x the previous
constexpr int kStrengthenCoarseRuns = 6;
constexpr int kStrengthenRepairs = 2;
// THE BRACKETED REPAIR (the reviewer's order 2026-11-29 23:44Z, TOReview's ruling 23:55Z;
// his new v4 job: the first file read 0.33 to 0.6 of the coarse figure and the one-jump
// repair then overshot the target 1.6 to 2.4 times, on both paths). Once a version's file
// check has FAILED, the repair steps up by the path's usual rule until a file passes, then
// brackets between the heaviest failing and the lightest passing fraction until a passing
// file lands 0 to 10 % over its target. It never ships under the target and takes at most
// 3 file checks after the first, counted in the note. A version whose first file passes is
// untouched. One switch per path, read from the environment until TOReview adds them to
// to_stage_switch.hpp: TOPOPT_STRENGTHEN_BRACKET=on (today's path), TOPOPT_GEN_BRACKET=on
// (Generative). Unset, every path repairs exactly as before.
constexpr int kBracketChecks = 3;      // file checks after the first
constexpr double kBracketBand = 0.10;  // a passing file at most 10 % over its target
constexpr double kBracketAim = 0.05;   // each bracket step aims at the band's middle
inline bool strengthen_bracket_on(bool generative) {
  const char* e = std::getenv(generative ? "TOPOPT_GEN_BRACKET" : "TOPOPT_STRENGTHEN_BRACKET");
  const std::string v = e != nullptr ? e : "";
  return v == "on" || v == "1";
}

// THE REPAIR, both paths: after each file check of a version, whether the version is
// settled (`stop`) and, if not, the next fraction (returned) and whether its run starts
// from the lightest passing design (`from_passing`) instead of the design just checked.
struct StrengthenRepair {
  bool bracket = false;              // this path's bracket switch
  int last_attempt = kStrengthenRepairs;
  double lo_vf = -1.0, lo_m = -1.0;  // the heaviest failing check
  double hi_vf = -1.0, hi_m = -1.0;  // the lightest passing check
  std::vector<double> hi_design;     // its design (empty when it let an anchor go)
  bool stop = false;
  bool from_passing = false;
  bool today = false;                // a refusal that is not a strength miss was seen
  // NOT MONOTONE (reviewer 2026-12-01 08:12Z): a check inside the bracket read against the
  // order of the fractions (a thinner pass stronger than the last pass, or a heavier miss
  // weaker than the last miss). The secant has nothing to aim with, so the bracket spends no
  // more checks: the lightest passing file ships.
  bool not_monotone = false;
};
inline double strengthen_repair(StrengthenRepair& s, int attempt, bool accepted,
                                double verified, double target, double vf, bool generative,
                                const std::vector<double>& design) {
  s.stop = false;
  s.from_passing = false;
  if (s.bracket && !s.today && !accepted && verified >= target) {
    // A refusal that is not a strength miss (Keep clear, a loose anchor): more plastic
    // is not the cure the bracket aims at, so the version keeps today's rule and today's
    // check count from here on (TOReview 2026-11-30).
    s.today = true;
    s.last_attempt = kStrengthenRepairs;
  }
  const bool br = s.bracket && !s.today;
  if (accepted && (!br || attempt == 0 || verified <= target * (1.0 + kBracketBand))) {
    s.stop = true;
    return vf;
  }
  if (br) {
    if (accepted) {
      if (s.hi_vf > 0.0 && vf < s.hi_vf && verified > s.hi_m) s.not_monotone = true;
      if (s.hi_vf < 0.0 || vf < s.hi_vf) {
        s.hi_vf = vf;
        s.hi_m = verified;
        s.hi_design = design;
      }
    } else if (vf >= s.lo_vf) {
      if (s.hi_vf > 0.0 && s.lo_m >= 0.0 && vf > s.lo_vf && verified < s.lo_m)
        s.not_monotone = true;
      s.lo_vf = vf;
      s.lo_m = verified;
    }
    if (attempt >= s.last_attempt || (s.hi_vf > 0.0 && s.lo_vf >= s.hi_vf) || s.not_monotone) {
      s.stop = true;
      return vf;
    }
    if (s.hi_vf > 0.0) {
      // The secant of log margin against log fraction through the two checks, aimed at
      // the band's middle and kept inside the bracket (its geometric middle when the two
      // cannot set a slope).
      const double aim = target * (1.0 + kBracketAim);
      double f = std::sqrt(s.lo_vf * s.hi_vf);
      if (s.lo_m > 0.0 && s.hi_m > s.lo_m) {
        const double g = std::log(s.hi_m / s.lo_m) / std::log(s.hi_vf / s.lo_vf);
        f = s.lo_vf * std::pow(aim / s.lo_m, 1.0 / g);
      }
      const double w = s.hi_vf - s.lo_vf;
      s.from_passing = true;
      return std::clamp(f, s.lo_vf + 0.15 * w, s.hi_vf - 0.15 * w);
    }
  }
  // Repair: raise the fraction by the shortfall (at least x1.25, so two repairs can cover
  // a coarse-to-fine gap).
  const double ratio = verified > 0.0 ? target / verified : 2.0;
  if (generative && verified > 0.0 && verified < target) {
    // GENERATIVE (TOReview 2026-11-29): a margin miss adds the least the miss calls
    // for, aimed like the first try at target x (1 + kStrengthenDelta) with today's
    // exponent, and no x1.25 floor (on the v4 stand the floor took a 1.40 against
    // 1.5 to 1.79). Any other refusal keeps today's rule.
    return std::min(1.0, vf * std::pow(target * (1.0 + kStrengthenDelta) / verified,
                                       1.0 / kStrengthenGamma));
  }
  return std::min(1.0, vf * std::max(1.25, std::pow(ratio, 1.0 / kStrengthenGamma)));
}

// Move a one-rung result's rung onto `into`, keeping every per-rung vector aligned
// with `evaluated` (run_info reads them by rung index).
void append_rung(MinimizePlasticResult& into, MinimizePlasticResult&& from) {
  auto take = [](auto& a, auto& b) {
    for (auto& x : b) a.push_back(std::move(x));
  };
  take(into.evaluated, from.evaluated);
  take(into.rung_grayscale_mnd, from.rung_grayscale_mnd);
  take(into.conditional_projection_fired, from.conditional_projection_fired);
  take(into.rung_infeasible, from.rung_infeasible);
  take(into.rung_non_convergent, from.rung_non_convergent);
  take(into.rung_non_convergent_iteration, from.rung_non_convergent_iteration);
  take(into.rung_non_convergent_residual, from.rung_non_convergent_residual);
  take(into.rung_non_convergent_tolerance, from.rung_non_convergent_tolerance);
  take(into.rung_diverged, from.rung_diverged);
  take(into.rung_diverged_iteration, from.rung_diverged_iteration);
  take(into.rung_diverged_c_ratio, from.rung_diverged_c_ratio);
  take(into.rung_diverged_cg_ratio, from.rung_diverged_cg_ratio);
  take(into.rung_diverged_wall_ratio, from.rung_diverged_wall_ratio);
  take(into.rung_time_budget, from.rung_time_budget);
  take(into.rung_time_budget_iteration, from.rung_time_budget_iteration);
  take(into.rung_time_budget_ms, from.rung_time_budget_ms);
  take(into.rung_time_budget_elapsed_ms, from.rung_time_budget_elapsed_ms);
  take(into.rung_time_budget_baseline_ms, from.rung_time_budget_baseline_ms);
  take(into.rung_time_budget_phase, from.rung_time_budget_phase);
  take(into.rung_time_budget_phase_ms, from.rung_time_budget_phase_ms);
  take(into.draft_rung_tail_k, from.draft_rung_tail_k);
  take(into.draft_rung_c_gap, from.draft_rung_c_gap);
  take(into.draft_rung_escalated, from.draft_rung_escalated);
  take(into.draft_rung_probe_flip, from.draft_rung_probe_flip);
  take(into.draft_rung_probe_cg, from.draft_rung_probe_cg);
  take(into.draft_rung_probe_tightmove, from.draft_rung_probe_tightmove);
  take(into.report.variants, from.report.variants);
  take(into.report.rejected, from.report.rejected);
}

// THE ORDER (reviewer 2026-12-01 08:12Z, with the bracket only): every per-rung vector of a
// result that is aligned with `evaluated` (the ones append_rung moves, report.variants too),
// so two versions' lines can be swapped or one copied onto another and stay aligned.
template <class F>
void for_each_rung_vector(MinimizePlasticResult& r, F&& f) {
  const std::size_t n = r.evaluated.size();
  auto g = [&](auto& v) {
    if (v.size() == n) f(v);
  };
  g(r.evaluated);
  g(r.rung_grayscale_mnd);
  g(r.conditional_projection_fired);
  g(r.rung_infeasible);
  g(r.rung_non_convergent);
  g(r.rung_non_convergent_iteration);
  g(r.rung_non_convergent_residual);
  g(r.rung_non_convergent_tolerance);
  g(r.rung_diverged);
  g(r.rung_diverged_iteration);
  g(r.rung_diverged_c_ratio);
  g(r.rung_diverged_cg_ratio);
  g(r.rung_diverged_wall_ratio);
  g(r.rung_time_budget);
  g(r.rung_time_budget_iteration);
  g(r.rung_time_budget_ms);
  g(r.rung_time_budget_elapsed_ms);
  g(r.rung_time_budget_baseline_ms);
  g(r.rung_time_budget_phase);
  g(r.rung_time_budget_phase_ms);
  g(r.draft_rung_tail_k);
  g(r.draft_rung_c_gap);
  g(r.draft_rung_escalated);
  g(r.draft_rung_probe_flip);
  g(r.draft_rung_probe_cg);
  g(r.draft_rung_probe_tightmove);
  g(r.report.variants);
}

// A version's design, as the report lists it (the fields a line's design sets).
void swap_version_design(StrengthenVersionReport& a, StrengthenVersionReport& b) {
  using std::swap;
  swap(a.status, b.status);
  swap(a.volume_fraction, b.volume_fraction);
  swap(a.in_loop_margin, b.in_loop_margin);
  swap(a.verified_margin, b.verified_margin);
  swap(a.mass_grams, b.mass_grams);
  swap(a.mass_fraction_of_original, b.mass_fraction_of_original);
  swap(a.max_deflection_mm, b.max_deflection_mm);
  swap(a.iou_with_original, b.iou_with_original);
  swap(a.essentially_original, b.essentially_original);
  swap(a.anchors_attached, b.anchors_attached);
  swap(a.specks, b.specks);
  swap(a.keep_clear_voxels, b.keep_clear_voxels);
  swap(a.finish, b.finish);
  swap(a.scenarios, b.scenarios);
  swap(a.note, b.note);
}
void copy_version_design(StrengthenVersionReport& to, const StrengthenVersionReport& from) {
  StrengthenVersionReport t = from;
  swap_version_design(to, t);
}

// With the bracket on, no version ships heavier than a later one that is strong enough for
// it. `line[q]` is version q's index in `out` (-1: no line). A heavier earlier version
// trades designs with the lighter later one when each meets the other's target; else it
// ships the lighter one's design ("the same design as version N"). Today's order is kept
// whenever it already holds, so a run with the versions in order is unchanged.
void order_versions_by_weight(StrengthenReport& sr, MinimizePlasticResult& out,
                              const std::vector<long>& line) {
  for (int pass = 0; pass < 8; ++pass) {
    bool changed = false;
    for (std::size_t j = 1; j < sr.versions.size() && j < line.size(); ++j)
      for (std::size_t i = 0; i < j; ++i) {
        if (line[i] < 0 || line[j] < 0) continue;
        StrengthenVersionReport& a = sr.versions[i];
        StrengthenVersionReport& b = sr.versions[j];
        if (!(a.mass_grams > b.mass_grams * (1.0 + 1e-9)) || b.verified_margin < a.target_margin)
          continue;
        const std::size_t ia = static_cast<std::size_t>(line[i]),
                          ib = static_cast<std::size_t>(line[j]);
        char buf[220];
        if (a.verified_margin >= b.target_margin) {  // each meets the other's target: trade
          std::snprintf(buf, sizeof buf,
                        "traded designs with version %d, so the lighter version aims lower",
                        b.version);
          const std::string na = buf;
          std::snprintf(buf, sizeof buf,
                        "traded designs with version %d, so the lighter version aims lower",
                        a.version);
          const std::string nb = buf;
          swap_version_design(a, b);
          for_each_rung_vector(out, [&](auto& v) {
            using std::swap;
            swap(v[ia], v[ib]);
          });
          a.note = a.note.empty() ? na : a.note + "; " + na;
          b.note = b.note.empty() ? nb : b.note + "; " + nb;
        } else {  // only the later one meets both: the earlier ships its design
          std::snprintf(buf, sizeof buf,
                        "the same design as version %d: lighter (%.1f g against %.1f g) and strong "
                        "enough for this version",
                        b.version, b.mass_grams, a.mass_grams);
          copy_version_design(a, b);
          for_each_rung_vector(out, [&](auto& v) { v[ia] = v[ib]; });
          a.note = buf;
        }
        std::fprintf(stderr, "[order] version %d: %s\n", a.version, a.note.c_str());
        changed = true;
      }
    if (!changed) return;
  }
}

// Squared distance from p to triangle abc (closest point, Ericson's regions).
double point_triangle_d2(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
  auto sub = [](const Vec3& u, const Vec3& v) { return Vec3{u.x - v.x, u.y - v.y, u.z - v.z}; };
  auto dot = [](const Vec3& u, const Vec3& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
  auto d2 = [&](const Vec3& q) { const Vec3 e = sub(p, q); return dot(e, e); };
  const Vec3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
  const double d1 = dot(ab, ap), d2v = dot(ac, ap);
  if (d1 <= 0 && d2v <= 0) return d2(a);
  const Vec3 bp = sub(p, b);
  const double d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return d2(b);
  const double vc = d1 * d4 - d3 * d2v;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) {
    const double t = d1 / (d1 - d3);
    return d2(Vec3{a.x + t * ab.x, a.y + t * ab.y, a.z + t * ab.z});
  }
  const Vec3 cp = sub(p, c);
  const double d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return d2(c);
  const double vb = d5 * d2v - d1 * d6;
  if (vb <= 0 && d2v >= 0 && d6 <= 0) {
    const double t = d2v / (d2v - d6);
    return d2(Vec3{a.x + t * ac.x, a.y + t * ac.y, a.z + t * ac.z});
  }
  const double va = d3 * d6 - d5 * d4;
  if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
    const double t = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return d2(Vec3{b.x + t * (c.x - b.x), b.y + t * (c.y - b.y), b.z + t * (c.z - b.z)});
  }
  const double den = 1.0 / (va + vb + vc);
  const double v = vb * den, w = vc * den;
  return d2(Vec3{a.x + ab.x * v + ac.x * w, a.y + ab.y * v + ac.y * w,
                 a.z + ab.z * v + ac.z * w});
}

// The ceiling's worst-stress site (the reviewer's ruling of 2026-10-25 03:58).
void strengthen_cap_site(StrengthenReport& sr, const VoxelGrid& G,
                         const std::vector<double>& von_mises, const StepModel& model) {
  if (von_mises.size() != G.voxel_count()) return;
  std::size_t at = 0;
  for (std::size_t i = 1; i < von_mises.size(); ++i)
    if (von_mises[i] > von_mises[at]) at = i;
  const int x = static_cast<int>(at % static_cast<std::size_t>(G.nx));
  const int y = static_cast<int>((at / static_cast<std::size_t>(G.nx)) %
                                 static_cast<std::size_t>(G.ny));
  const int z = static_cast<int>(at / (static_cast<std::size_t>(G.nx) *
                                       static_cast<std::size_t>(G.ny)));
  sr.cap_point = G.voxel_center(x, y, z);
  double best = std::numeric_limits<double>::infinity();
  for (std::size_t t = 0; t < model.mesh.triangles.size(); ++t) {
    const auto& tri = model.mesh.triangles[t];
    const double d = point_triangle_d2(sr.cap_point, model.mesh.vertices[tri[0]],
                                       model.mesh.vertices[tri[1]],
                                       model.mesh.vertices[tri[2]]);
    if (d < best) {
      best = d;
      sr.cap_face_id = model.triangle_face[t];
    }
  }
  for (int dk = -1; dk <= 1; ++dk)
    for (int dj = -1; dj <= 1; ++dj)
      for (int di = -1; di <= 1; ++di) {
        const int i = x + di, j = y + dj, k = z + dk;
        if (i < 0 || j < 0 || k < 0 || i >= G.nx || j >= G.ny || k >= G.nz) continue;
        const VoxelTag t = G.tag(i, j, k);
        if (t == VoxelTag::Fixture) sr.cap_at_anchor_face = true;
        if (t == VoxelTag::Load) sr.cap_at_load_face = true;
      }
  char line[400];
  std::snprintf(line, sizeof(line),
                "the box filled solid peaks at (%.1f, %.1f, %.1f) mm, on face %d%s",
                sr.cap_point.x, sr.cap_point.y, sr.cap_point.z, sr.cap_face_id,
                sr.cap_at_anchor_face || sr.cap_at_load_face
                    ? (sr.cap_at_anchor_face
                           ? ", at the edge of an anchor face: a fixed-support "
                             "corner, where voxel stress grows with resolution, so "
                             "this cap may not be real"
                           : ", at the edge of a load face: where voxel stress "
                             "grows with resolution, so this cap may not be real")
                    : "");
  sr.cap_note = line;
}

// ── DON'T CARRY SPECKS ACROSS GRIDS (core-loose-pieces, ruling 2026-10-25) ──
// The fine run of a version starts from a DESIGN, never from a speckled one:
// the coarse search's passing design (resampled onto the fine grid by voxel
// centre) or, for a repair, the fine design it repairs. Before it is handed on,
// its LOOSE pieces — face-connected pieces of material touching no support or
// load, the solves' own rule (fea_loose_pieces) — lose their design material.
// Frozen voxels cannot be removed (the run unions them in), so a frozen piece
// that is loose stays and the solves' connection rule takes it out of each
// system; `loose_left` counts the NON-frozen loose voxels left, which is 0 by
// construction and checked by a second census. (Until this, the fine run
// started from the parametric level set's hole array at the coarse fraction:
// on his Carriage Arms at that fraction it was 2,038 pieces, 2,031 of them
// loose, and the first fine solve never ended.)
struct StrengthenStart {
  std::vector<double> design;          // on the fine grid; empty = none
  std::string from;                    // "coarse design" | "repaired design"
  int loose = 0;                       // loose pieces in the hand-off
  long long loose_voxels_removed = 0;  // design voxels they lost
  long long loose_left = 0;            // non-frozen loose voxels left (0)
  int frozen_loose = 0;                // frozen-only pieces still loose
  double ms = 0.0;                     // the two censuses' wall time
};

StrengthenStart clean_strengthen_start(const VoxelGrid& G, std::vector<double> design,
                                       const DesignMask& mask,
                                       const SolvedDesignDomain& domain, double iso,
                                       const char* from) {
  StrengthenStart out;
  const std::size_t nv = G.voxel_count();
  if (design.size() != nv || mask.size() != nv) return out;
  out.from = from;
  auto frozen = [&](std::size_t i) {
    return mask[i] == MaskValue::FrozenSolid || G.tags[i] == VoxelTag::Load ||
           G.tags[i] == VoxelTag::Fixture;
  };
  for (std::size_t i = 0; i < nv; ++i)
    if (G.tags[i] == VoxelTag::Empty || mask[i] == MaskValue::FrozenVoid)
      design[i] = 0.0;
  // What anchors a piece: the run's supports, its declared loads, and every node
  // of a Load voxel (a superset of the loaded nodes, so the cleaning never
  // removes a piece a solve would keep).
  std::vector<NodalLoad> loads = domain.external_loads;
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        if (G.tag(i, j, k) != VoxelTag::Load) continue;
        for (int c = 0; c < 8; ++c)
          loads.push_back({fea_node_index(G, i + (c & 1), j + ((c >> 1) & 1),
                                          k + ((c >> 2) & 1)),
                           0, 1.0});
      }
  auto census = [&]() {
    std::vector<char> solid(nv, 0);
    for (std::size_t i = 0; i < nv; ++i)
      solid[i] = G.tags[i] != VoxelTag::Empty && (design[i] > iso || frozen(i)) ? 1 : 0;
    return fea_loose_pieces(G, solid, domain.bcs, loads);
  };
  const LoosePieceCensus before = census();
  out.loose = before.loose;
  for (int e : before.loose_voxel) {
    const std::size_t i = static_cast<std::size_t>(e);
    if (frozen(i)) continue;
    design[i] = 0.0;
    ++out.loose_voxels_removed;
  }
  const LoosePieceCensus after = census();
  for (int e : after.loose_voxel)
    if (!frozen(static_cast<std::size_t>(e))) ++out.loose_left;
  out.frozen_loose = after.loose;
  out.ms = before.ms + after.ms;
  out.design = std::move(design);
  return out;
}

// The coarse design, resampled onto the fine grid: each fine voxel takes the
// density of the coarse voxel holding its centre (0 outside the coarse grid).
std::vector<double> resample_design(const VoxelGrid& coarse,
                                    const std::vector<double>& rho,
                                    const VoxelGrid& fine) {
  std::vector<double> out;
  if (rho.size() != coarse.voxel_count() || !(coarse.spacing > 0.0)) return out;
  out.assign(fine.voxel_count(), 0.0);
  for (int k = 0; k < fine.nz; ++k)
    for (int j = 0; j < fine.ny; ++j)
      for (int i = 0; i < fine.nx; ++i) {
        const Vec3 c = fine.voxel_center(i, j, k);
        const int a = static_cast<int>(std::floor((c.x - coarse.origin.x) / coarse.spacing));
        const int b = static_cast<int>(std::floor((c.y - coarse.origin.y) / coarse.spacing));
        const int d = static_cast<int>(std::floor((c.z - coarse.origin.z) / coarse.spacing));
        if (a < 0 || b < 0 || d < 0 || a >= coarse.nx || b >= coarse.ny || d >= coarse.nz)
          continue;
        out[fine.index(i, j, k)] = rho[coarse.index(a, b, d)];
      }
  return out;
}

void record_start(StrengthenVersionReport& vr, const StrengthenStart& st, int version,
                  double vf) {
  vr.fine_start = st.design.empty() ? "hole array" : st.from;
  vr.fine_start_loose = st.loose;
  vr.fine_start_loose_voxels_removed = st.loose_voxels_removed;
  vr.fine_start_loose_left = st.loose_left;
  vr.fine_start_frozen_loose = st.frozen_loose;
  std::fprintf(stderr,
               "[strengthen] version %d: fine start at vf %.4f from the %s: %d loose "
               "piece(s) taken out (%lld design voxels), %lld non-frozen loose voxels "
               "left, %d frozen piece(s) still loose (the solves take them out) ; "
               "%.1f ms\n",
               version, vf, vr.fine_start.c_str(), st.loose, st.loose_voxels_removed,
               st.loose_left, st.frozen_loose, st.ms);
  std::fflush(stderr);
}

MinimizePlasticResult strengthen_versions(
    const JobDescription& job, const std::string& job_dir,
    const std::string& out_dir, const MaterialLibrary& materials,
    const SettingsRules& rules, const StepModel& model, bool model_is_mesh,
    const Material& material, const VoxelGrid& grid,
    const std::vector<DirichletBC>& bcs, const MinimizePlasticOptions& options,
    const SolvedDesignDomain& domain, bool emit_progress) {
  const std::string work = join_path(out_dir, "strengthen");
  std::filesystem::create_directories(work);
  StrengthenReport sr;
  sr.evaluated = true;
  sr.delta = kStrengthenDelta;
  sr.gamma = kStrengthenGamma;
  sr.vf_step = 0.0;  // bracketing search, no per-step cap (see above)
  sr.margin_required = options.margin_stop;
  const double iso = run_printed_iso(options);
  // One Keep-clear cutter for every attempt's verify (test P, 11-28): the same part,
  // Keep clears and Keep regions each time.
  std::shared_ptr<const KeepClearCut> keep_cut_once;

  // PROGRESS lines through the whole pass (the worker only understands
  // `PROGRESS rung=<i> rungs=<n> iter=<k>`; extra keys are ignored). The three
  // versions are the three "rungs" ("Variant k of 3" on the app); within a
  // version `iter` counts every optimizer iteration of its coarse and fine runs,
  // cumulatively, so it never runs backwards; it restarts only when the version
  // (the rung) advances, as a ladder's does. The minimize_plastic runs below
  // forward nothing of their own (quiet() clears their progress).
  int p_rung = 0, p_base = 0, p_last = 0;
  const char* p_step = "reference";
  auto say = [&](int iter) {
    if (!emit_progress) return;
    std::printf("PROGRESS rung=%d rungs=%d iter=%d stage=strengthen step=%s\n", p_rung,
                3, iter, p_step);
    std::fflush(stdout);
  };
  say(0);

  // The reference: the part as drawn, certified.
  const AnalyzeJobResult drawn =
      analyze_job(job, job_dir, join_path(work, "as_drawn"), materials, rules, "", {});
  // The drawing is measured as INFORMATION only ("your drawing: N x, M g"): the targets
  // are the safety margin and the versions before (the ladder above).
  sr.as_drawn_margin = drawn.analysis.margin_effective;
  sr.reference_margin = sr.margin_required;
  // LOAD SCENARIOS (ruling 2026-10-26 12:46): every step on the WORST scenario
  // (analyze_job certifies them all). A part as drawn that cannot carry one of them
  // has no margin worth referencing: the reference is the requirement alone.
  const bool with_scenarios = !job.loads.scenarios.empty();
  sr.as_drawn_unheld = drawn.unheld_scenario;
  sr.original_mass_grams = drawn.voxel_mass_grams;

  // The ceiling: the domain (box, minus keep-outs and Keep Clears, plus everything
  // frozen) filled solid, certified the same way.
  const VoxelGrid& G = domain.grid;
  const DesignMask mask = design_domain_mask(domain, options);
  const std::vector<char> drawn_part = original_part_voxels(grid, domain);
  std::vector<double> filled(G.voxel_count(), 0.0);
  for (std::size_t i = 0; i < filled.size(); ++i)
    if (G.tags[i] != VoxelTag::Empty && mask[i] != MaskValue::FrozenVoid)
      filled[i] = 1.0;
  if (options.design_box.has_value()) {
    const DesignBox& b = *options.design_box;
    for (std::size_t i = 0; i < filled.size(); ++i) {
      if (mask[i] != MaskValue::FrozenSolid && G.tags[i] != VoxelTag::Load &&
          G.tags[i] != VoxelTag::Fixture)
        continue;
      const int x = static_cast<int>(i % static_cast<std::size_t>(G.nx));
      const int y = static_cast<int>((i / static_cast<std::size_t>(G.nx)) %
                                     static_cast<std::size_t>(G.ny));
      const int z = static_cast<int>(i / (static_cast<std::size_t>(G.nx) *
                                          static_cast<std::size_t>(G.ny)));
      const Vec3 c = G.voxel_center(x, y, z);
      if (c.x < b.min.x || c.x > b.max.x || c.y < b.min.y || c.y > b.max.y ||
          c.z < b.min.z || c.z > b.max.z)
        ++sr.frozen_outside_box_voxels;
    }
  }
  const std::string ceiling_stl = join_path(work, "ceiling.stl");
  write_stl_file(ceiling_stl, keep_largest_component(marching_cubes(G, filled, 0.5)));
  p_step = "ceiling";
  say(0);
  // STAGE 6, ONE JUDGE: the build direction the ceiling was certified at, when one
  // was chosen for the run (bake "auto", no direction declared). Read only under
  // the switch (the generative block below).
  Vec3 gen_chosen_dir{0.0, 0.0, 0.0};
  bool gen_dir_chosen = false;
  {
    const AnalyzeJobResult ceil =
        analyze_job(job, job_dir, join_path(work, "ceiling"), materials, rules,
                    ceiling_stl, {});
    sr.ceiling_margin = ceil.analysis.margin_effective;
    sr.ceiling_unheld = ceil.unheld_scenario;
    strengthen_cap_site(sr, G, ceil.analysis.von_mises_field, model);
    if (generative_on() && ceil.analysis.build_direction_auto_applied) {
      gen_chosen_dir = ceil.analysis.applied_build_dir;
      gen_dir_chosen = true;
    }
  }

  // The coarse problem: the same job at half the resolution.
  JobDescription coarse_job = job;
  // Half the resolution, but never below 48 (or the job's own when it is finer
  // than that): at res 32 his Carriage Arms' 3-voxel pads are a third of the part,
  // and the coarse margin read 5.8 where the job's resolution gave 4.85.
  coarse_job.resolution =
      std::min(job.resolution, std::max(job.resolution / 2, 48));
  sr.coarse_resolution = coarse_job.resolution;
  JobSetup coarse = build_job_setup(coarse_job, model, model_is_mesh, materials);
  auto quiet = [](MinimizePlasticOptions o) {
    o.on_variant = nullptr;  // the caller streams the final versions itself
    o.on_density_snapshot = nullptr;
    o.on_iteration = nullptr;
    o.progress = nullptr;    // the pass speaks for itself (say() above)
    return o;
  };
  const MinimizePlasticOptions coarse_opts = quiet(coarse.options);
  // LATER COARSE RUNS START FROM A DESIGN (reviewer's order, 2026-10-26): the
  // first coarse run of the pass starts from the level set's hole array as
  // before; every later one — the rest of the bracket and every later version's
  // — starts from the most recent coarse design, its loose pieces taken out
  // (clean_strengthen_start on the coarse domain). At the low fractions the
  // bracket reaches, the hole array is a field of disconnected blobs, which is
  // what sent his Fine job's coarse runs 5-6 into the Jacobi-CG fallback.
  const SolvedDesignDomain coarse_domain =
      resolve_design_domain(coarse.grid, coarse.bcs, coarse.options);
  const DesignMask coarse_mask = design_domain_mask(coarse_domain, coarse.options);
  std::vector<double> coarse_last;  // the most recent coarse design
  const MinimizePlasticOptions fine_opts = quiet(options);
  auto run_one = [&](const JobSetup* s, double vf,
                     const std::vector<double>& seed) {
    MinimizePlasticOptions o = s ? coarse_opts : fine_opts;
    o.volume_fraction_ladder = {vf};
    o.initial_design = seed;
    p_step = s ? "coarse" : "fine";
    p_last = 0;
    if (emit_progress)
      o.progress = [&](std::size_t, std::size_t, int it) {
        p_last = std::max(p_last, it);
        say(p_base + it);
      };
    MinimizePlasticResult r = minimize_plastic(s ? s->grid : grid, material,
                                               job.material, s ? s->bcs : bcs, rules, o);
    p_base += p_last;
    return r;
  };
  auto margin_of = [](const MinimizePlasticResult& r) {
    const MinimizePlasticVariant& v = r.evaluated.front();
    return v.accepted ? v.report.margin_effective : -1.0;
  };

  // Load nodes of the solve grid, for the deflection read on the verified solve.
  std::vector<int> load_nodes;
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i) {
        if (G.tag(i, j, k) != VoxelTag::Load) continue;
        for (int c = 0; c < 8; ++c)
          load_nodes.push_back(fea_node_index(G, i + (c & 1), j + ((c >> 1) & 1),
                                              k + ((c >> 2) & 1)));
      }

  MinimizePlasticResult out;
  std::vector<long> version_line;  // per sr.versions entry: its line in `out` (-1: none)
  double prev_vf = 0.0, prev_verified = 0.0;
  bool prev_ok = true;  // the version before was built (version 1 builds on nothing)
  // STAGE 6, GENERATIVE (TOPOPT_GENERATIVE=on; TOReview 2026-11-29). The three
  // versions' coarse designs come from ONE coarse run of the loop, the bracket's
  // own (minimize_plastic forwards options.plsm.constraint_hook), carrying the
  // fallback's levels heaviest first: M + 0.5, M + 0.25, M. Version 1 = M,
  // 2 = M + 0.25, 3 = M + 0.5. Step 2 (fine run, finish, verify, repairs) is as
  // today. Unset: nothing here runs.
  GenerativeResult gen;
  VoxelGrid gen_grid;
  if (generative_on() && sr.ceiling_unheld.empty()) {
    GenerativeOptions go;
    go.target_margin = sr.margin_required;
    go.strength = 0.0;  // set on the first call: the filled design reads the ceiling
    go.ceiling_use = kStrengthenCeilingUse;
    // ONE JUDGE (TOReview 2026-11-29 12:04Z, 14:08Z). Every level's certificate is
    // the bracket's own coarse reading: a rung's certification of the design on the
    // coarse domain (certify_design_on_domain, the code minimize_plastic's rungs
    // run), read as the bracket reads a rung (margin_of above): accepted gives
    // margin_effective; a design under the required margin gives its margin (it
    // fails every level); one failing for another reason (a severed load path,
    // contact held by sliding) reads 0. The aim is today's bracket's: x (1 +
    // kStrengthenDelta) above each level, capped by the ceiling rule
    // (TOPOPT_GEN_AIM overrides it for a measuring run).
    // BUILD DIRECTION: the function scores and applies no orientation. The job
    // path certifies at resolve_build_direction(options) unless an orientation is
    // chosen for the run (bake "auto" with no direction declared); the app sends
    // bake "off" (RemoteRunner.swift), so every app job agrees as it stands. When
    // one is chosen, the direction the ceiling was certified at is declared here.
    go.aim = generative_job_aim(kStrengthenDelta);
    MinimizePlasticOptions gen_cert_opts = coarse_opts;
    if (gen_dir_chosen) gen_cert_opts.build_direction = gen_chosen_dir;
    GenerativeFallback::Hooks gen_hooks;
    gen_hooks.certify = [&coarse, &material, gen_cert_opts](const std::vector<double>& fill) {
      const FixedDesignAnalysis a =
          certify_design_on_domain(coarse.grid, material, coarse.bcs, gen_cert_opts, fill);
      return a.accepted || a.margin_effective < gen_cert_opts.margin_stop ? a.margin_effective : 0.0;
    };
    GenerativeFallback fb(go, sr.ceiling_margin, go.start_volume_fraction,
                          go.start_volume_fraction, "seed", gen_hooks);
    p_step = "generative";
    p_last = 0;
    const auto tg = std::chrono::steady_clock::now();
    int runs = 0;
    std::string why_stop;
    // One run carries the levels while the loop holds each shipped design; the
    // next level starts a new run from the shipped design otherwise (the hand-on).
    // Bounded: a level closes in each run, or carries on after a plateau stop at
    // most 40 times (GenerativeFallback::close_after_run). `first`: the first
    // run's start design on the coarse domain (a shape's recipe), or null for the
    // loop's own seed; `grid_out`: the solved coarse grid.
    auto run_fallback = [&](GenerativeFallback& f, const std::vector<double>* first, double first_vf,
                            VoxelGrid& grid_out) {
      for (std::size_t run = 0; run < 41 * 4 && !f.finished(); ++run) {
        MinimizePlasticOptions o = coarse_opts;
        double start_vf = go.start_volume_fraction;
        o.initial_design.clear();
        if (run == 0 && first != nullptr) {
          o.initial_design = *first;
          start_vf = first_vf;
        }
        if (run > 0 && !f.restart_fill().empty()) {
          if (f.restart_fill().size() == coarse_domain.grid.voxel_count()) {
            o.initial_design = f.restart_fill();
            start_vf = std::clamp(f.restart_fraction(), 1e-3, 1.0);
          } else {
            std::fprintf(stderr, "[generative] the shipped design is on a %zu-voxel grid, the coarse "
                                 "domain has %zu: the next level starts from the seed\n",
                         f.restart_fill().size(), coarse_domain.grid.voxel_count());
          }
        }
        o.volume_fraction_ladder = {start_vf};
        o.plsm.move = go.move;
        o.plsm.max_iterations = 400;
        o.plsm.margin_probe_every = 0;
        o.plsm.constraint_hook = f;
        if (emit_progress)
          o.progress = [&](std::size_t, std::size_t, int it) {
            p_last = std::max(p_last, it);
            say(p_base + it);
          };
        f.begin_run(start_vf);
        MinimizePlasticResult cr =
            minimize_plastic(coarse.grid, material, job.material, coarse.bcs, rules, o);
        ++runs;
        p_base += p_last;
        p_last = 0;
        why_stop = cr.evaluated.empty() ? std::string() : cr.evaluated.front().plsm_stop_reason;
        grid_out = std::move(cr.solved_grid);
        if (!f.close_after_run(why_stop)) break;
      }
    };
    run_fallback(fb, nullptr, 0.0, gen_grid);
    gen = fb.finish();
    std::fprintf(stderr, "[generative] %d coarse run(s) (%s), %.1f s, ceiling %.4g, levels from margin %.4g\n",
                 runs, coarse_opts.plsm.mode == PlsmMode::Parametric ? "level set" : "NOT the level set: no hook",
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - tg).count(),
                 sr.ceiling_margin, sr.margin_required);
    for (const GenerativeVersion& gv : gen.versions)
      std::fprintf(stderr,
                   "[generative] level %.4g: %s, coarse certified %.4g, share kept %.4f, %d iterations, "
                   "ended %.4g at %.4f, shipped %.4g at %.4f; %s\n",
                   gv.level, gv.accepted ? "accepted" : "refused", gv.certified_margin,
                   gv.volume_fraction, gv.steps, gv.ended_margin, gv.ended_volume_fraction,
                   gv.certified_margin, gv.volume_fraction,
                   gv.accepted ? gv.stop_reason.c_str() : gv.reason.c_str());
    std::fflush(stderr);
    // SHAPES FIRST (plan section 2, his decision of 2026-11-28; TOReview
    // 2026-11-29): shape 1 is the run above, every level, and carries on to the
    // versions below until the pick screen exists. Shapes 2 to kGenerativeShapes
    // start from their numbered hole-pattern recipe, laid on the design box in mm,
    // and run the sturdiest level the ceiling lets run, for the pick. Each design
    // is saved (design_state.hpp) and the block of plan section 5.1 is written to
    // strengthen/generative/shapes.json.
    GenerativeShapesResult shapes_out;
    shapes_out.ceiling_margin = sr.ceiling_margin;
    shapes_out.top_level = generative_top_level(go, sr.ceiling_margin);
    const VoxelGrid& CG = coarse_domain.grid;
    Vec3 box_min = CG.origin;
    Vec3 box_max{CG.origin.x + CG.nx * CG.spacing, CG.origin.y + CG.ny * CG.spacing,
                 CG.origin.z + CG.nz * CG.spacing};
    if (options.design_box.has_value()) {
      box_min = options.design_box->min;
      box_max = options.design_box->max;
    }
    {
      GenerativeShape s1;
      s1.shape = 1;
      s1.recipe = shape_recipe(1, ShapeRecipeKind::HolePattern, box_min, box_max, CG.spacing);
      s1.recipe_json = shape_recipe_json(s1.recipe);
      s1.result = gen;
      shapes_out.shapes.push_back(std::move(s1));
    }
    if (shapes_out.top_level >= 0) {
      shapes_out.top_margin =
          generative_level_values(go.target_margin, go.level_offsets)[static_cast<std::size_t>(shapes_out.top_level)];
      GenerativeOptions gtop = go;
      gtop.level_offsets = {go.level_offsets[static_cast<std::size_t>(shapes_out.top_level)]};
      for (int k = 2; k <= generative_shape_count(); ++k) {  // TOPOPT_GEN_SHAPES=1 asks for shape 1 only
        GenerativeShape sk;
        sk.shape = k;
        sk.recipe = shape_recipe(k, ShapeRecipeKind::HolePattern, box_min, box_max, CG.spacing);
        sk.recipe_json = shape_recipe_json(sk.recipe);
        const std::vector<double> start = shape_recipe_start(CG, coarse_mask, sk.recipe);
        const double svf = std::clamp(generative_active_fraction(CG, coarse_mask, start), 1e-3, 1.0);
        GenerativeFallback fk(gtop, sr.ceiling_margin, svf, svf, "recipe " + std::to_string(k), gen_hooks);
        const auto tk = std::chrono::steady_clock::now();
        const int runs_before = runs;
        VoxelGrid grid_k;
        run_fallback(fk, &start, svf, grid_k);
        sk.result = fk.finish();
        shapes_out.shapes.push_back(std::move(sk));
        generative_judge_shape(shapes_out.shapes, shapes_out.top_margin, coarse_mask);
        const GenerativeShape& done = shapes_out.shapes.back();
        const GenerativeVersion& gv = done.result.versions.front();
        std::fprintf(stderr,
                     "[generative] shape %d (holes, %d per short side): level %.4g %s, coarse certified "
                     "%.4g, share kept %.4f, %d iterations, %d run(s), %.1f s; %s\n",
                     k, done.recipe.holes_per_short_side, gv.level, gv.accepted ? "accepted" : "refused",
                     gv.certified_margin, gv.volume_fraction, gv.steps, runs - runs_before,
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - tk).count(),
                     done.same_as > 0
                         ? ("the same as shape " + std::to_string(done.same_as) + " (overlap " +
                            std::to_string(done.overlap_max) + ")").c_str()
                         : done.overlaps.empty() ? (gv.accepted ? "nothing to compare" : gv.reason.c_str())
                                                 : ("a new shape (largest overlap " +
                                                    std::to_string(done.overlap_max) + ")").c_str());
        std::fflush(stderr);
      }
    }
    p_base = 0;
    {
      const std::string gdir = join_path(work, "generative");
      std::filesystem::create_directories(gdir);
      const std::vector<double> lv = generative_level_values(go.target_margin, go.level_offsets);
      for (GenerativeShape& sh : shapes_out.shapes) {
        sh.states.assign(sh.result.versions.size(), std::string());
        for (std::size_t i = 0; i < sh.result.versions.size(); ++i) {
          const GenerativeVersion& v = sh.result.versions[i];
          if (!v.accepted || v.fill.size() != gen_grid.voxel_count()) continue;
          int li = 0;
          while (li + 1 < static_cast<int>(lv.size()) &&
                 std::abs(lv[static_cast<std::size_t>(li)] - v.level) > 1e-9)
            ++li;
          DesignState st;
          st.shape_id = sh.shape;
          st.level_index = li;
          st.target_margin = v.level;
          st.recipe_json = sh.recipe_json;
          st.nx = gen_grid.nx;
          st.ny = gen_grid.ny;
          st.nz = gen_grid.nz;
          st.spacing_mm = gen_grid.spacing;
          st.origin = gen_grid.origin;
          st.fill = v.fill;
          const std::string name =
              "shape" + std::to_string(sh.shape) + "_level" + std::to_string(li) + ".togds";
          std::string err;
          if (design_state_save(join_path(gdir, name), st, &err))
            sh.states[i] = "strengthen/generative/" + name;
          else
            std::fprintf(stderr, "[generative] %s not saved: %s\n", name.c_str(), err.c_str());
        }
      }
      if (std::FILE* fp = std::fopen(join_path(gdir, "shapes.json").c_str(), "wb")) {
        const std::string js = generative_shapes_json(shapes_out, go);
        std::fwrite(js.data(), 1, js.size(), fp);
        std::fputc('\n', fp);
        std::fclose(fp);
      }
    }
    // Diagnostics only, off by default (TOPOPT_GEN_DUMP=<folder>): each level's
    // coarse design with the coarse grid's tags, for the load-path and thickness
    // reading (TOReview 2026-11-29); shape k's sturdiest design as coarse_shape_<k>.bin.
    if (const char* dir = std::getenv("TOPOPT_GEN_DUMP")) {
      auto dump = [&](const std::string& name, double level, const std::vector<double>& fill) {
        if (fill.size() != gen_grid.voxel_count()) return;
        std::FILE* fp = std::fopen((std::string(dir) + "/" + name).c_str(), "wb");
        if (fp == nullptr) return;
        const int dims[3] = {gen_grid.nx, gen_grid.ny, gen_grid.nz};
        std::fwrite(dims, sizeof(int), 3, fp);
        std::fwrite(&level, sizeof(double), 1, fp);
        std::fwrite(gen_grid.tags.data(), 1, gen_grid.tags.size(), fp);
        std::fwrite(fill.data(), sizeof(double), fill.size(), fp);
        std::fclose(fp);
      };
      for (std::size_t i = 0; i < gen.versions.size(); ++i)
        dump("coarse_level_" + std::to_string(i) + ".bin", gen.versions[i].level, gen.versions[i].fill);
      for (const GenerativeShape& sh : shapes_out.shapes)
        if (const std::vector<double>* f = generative_top_fill(sh, shapes_out.top_margin))
          dump("coarse_shape_" + std::to_string(sh.shape) + ".bin", shapes_out.top_margin, *f);
    }
  }
  for (int k = 0; k < 3; ++k) {
    const auto t0 = std::chrono::steady_clock::now();
    StrengthenVersionReport vr;
    vr.version = k + 1;
    p_rung = k;
    p_base = 0;
    p_step = "search";
    say(0);
    vr.stress_cut = 0.0;  // the old ladder's field; the target rule says what it is now
    vr.target_rule = generative_on() && k > 0
                         ? std::string(k == 1 ? "your safety margin + 0.25" : "your safety margin + 0.5")
                     : k == 0 ? "your safety margin"
                            : "10% over version " + std::to_string(k) + "'s verified margin";
    const double target =
        generative_on() ? sr.margin_required + 0.25 * k
                        : k == 0 ? sr.margin_required
               : std::max(kStrengthenLadderStep, kStrengthenStepOver) * prev_verified;
    vr.target_margin = target;
    if (!prev_ok && !generative_on()) {  // generative: each level stands on its own
      vr.status = "unreachable";
      vr.note = "version " + std::to_string(k) + " was not built, so there is nothing to " +
                "build 10% over";
      vr.target_margin = 0.0;
      sr.versions.push_back(vr);
      continue;
    }
    prev_ok = false;  // until this version is built (verified, repaired or merged)
    if (!sr.ceiling_unheld.empty()) {
      // LOAD SCENARIOS: even the box filled solid gives that load no path.
      vr.status = "unreachable";
      vr.note = scenario_unheld_reason(sr.ceiling_unheld) + ", even with the box filled solid";
      sr.versions.push_back(vr);
      continue;
    }
    if (target > kStrengthenCeilingUse * sr.ceiling_margin) {
      vr.status = "unreachable";
      char note[200];
      std::snprintf(note, sizeof(note),
                    "above %.2f x the box filled solid (margin %.4g): unreachable "
                    "in this design space",
                    kStrengthenCeilingUse, sr.ceiling_margin);
      vr.note = note;
      sr.versions.push_back(vr);
      continue;
    }
    // 1. Bracket the fraction on the coarse grid.
    const double aim = target * (1.0 + kStrengthenDelta);
    const double floor_vf = std::max(prev_vf, 0.02);
    double vf = std::clamp(std::pow(target / sr.ceiling_margin, 1.0 / 1.5),
                           floor_vf, 1.0);
    double pass_vf = -1.0, fail_vf = -1.0, best_m = -1.0;
    std::vector<double> pass_design;  // the passing coarse design (coarse grid)
    VoxelGrid pass_grid;
    std::string gen_note;  // generative: why its level made no design
    if (generative_on()) {  // the level's design from the generative run, in place of the bracket
      const std::size_t gi = gen.versions.size() == 3 ? static_cast<std::size_t>(2 - k) : gen.versions.size();
      if (gi < gen.versions.size() && gen.versions[gi].accepted && !gen.versions[gi].fill.empty() &&
          gen.versions[gi].fill.size() == gen_grid.voxel_count()) {
        pass_vf = vf = gen.versions[gi].volume_fraction;
        pass_design = gen.versions[gi].fill;
        pass_grid = gen_grid;
        // Diagnostics only, off by default (TOPOPT_GEN_SETTLE=<a .togds>, TOReview's
        // settling run 2026-11-29 23:55Z): version 1's coarse design is the saved one.
        if (const char* sp = std::getenv("TOPOPT_GEN_SETTLE"); sp != nullptr && k == 0) {
          DesignState st;
          std::string err;
          if (design_state_load(sp, &st, &err) && st.fill.size() == gen_grid.voxel_count()) {
            pass_design = st.fill;
            pass_vf = vf = std::clamp(generative_active_fraction(gen_grid, coarse_mask, st.fill),
                                      1e-3, 1.0);
            const FixedDesignAnalysis c = certify_design_on_domain(
                coarse.grid, material, coarse.bcs, coarse_opts, st.fill);
            std::fprintf(stderr, "[settle] %s: coarse certified %.4g (%s) at fraction %.4g\n", sp,
                         c.margin_effective, c.accepted ? "accepted" : "not accepted", vf);
          } else {
            std::fprintf(stderr, "[settle] %s not used: %s\n", sp,
                         err.empty() ? "its grid is not this run's coarse grid" : err.c_str());
          }
        }
        if (gen.versions[gi].floor_limited || gen.versions[gi].at_smallest_volume)
          vr.note = gen.versions[gi].reason;  // "thinnest member" / "held at the smallest volume"
      } else {
        gen_note = gi < gen.versions.size() && !gen.versions[gi].reason.empty()
                       ? gen.versions[gi].reason
                       : "the generative run made no design for it";
      }
    }
    while (!generative_on() && vr.coarse_runs < kStrengthenCoarseRuns) {
      std::vector<double> cseed;
      if (!coarse_last.empty()) {
        StrengthenStart cs = clean_strengthen_start(coarse_domain.grid, coarse_last,
                                                    coarse_mask, coarse_domain, iso,
                                                    "previous coarse design");
        if (!cs.design.empty()) {
          std::fprintf(stderr,
                       "[strengthen] version %d coarse run %d at vf %.4f: starts from "
                       "the previous coarse design: %d loose piece(s) taken out (%lld "
                       "design voxels), %lld non-frozen loose voxels left ; %.1f ms\n",
                       k + 1, vr.coarse_runs + 1, vf, cs.loose, cs.loose_voxels_removed,
                       cs.loose_left, cs.ms);
          cseed = std::move(cs.design);
          ++vr.coarse_seeded;
        }
      }
      MinimizePlasticResult cr = run_one(&coarse, vf, cseed);
      const double m = margin_of(cr);
      ++vr.coarse_runs;
      if (cr.evaluated.front().optimization.physical_density.size() ==
          coarse_domain.grid.voxel_count())
        coarse_last = cr.evaluated.front().optimization.physical_density;
      best_m = std::max(best_m, m);
      if (m >= aim) {
        pass_vf = vf;
        pass_design = std::move(cr.evaluated.front().optimization.physical_density);
        pass_grid = std::move(cr.solved_grid);
        if (vf <= floor_vf + 1e-9) break;
        vf = fail_vf > 0.0 ? 0.5 * (vf + fail_vf) : std::max(floor_vf, 0.5 * vf);
      } else {
        fail_vf = vf;
        if (vf >= 1.0 - 1e-9) break;
        vf = pass_vf > 0.0 ? 0.5 * (vf + pass_vf) : std::min(1.0, 2.0 * vf);
      }
      if (pass_vf > 0.0 && fail_vf > 0.0 && pass_vf / fail_vf < 1.08) break;
    }
    if (pass_vf < 0.0) {
      vr.status = "unreachable";
      char note[200];
      std::snprintf(note, sizeof(note),
                    "no fraction of the box reached it on the coarse grid (best "
                    "margin %.4g)",
                    best_m);
      vr.note = generative_on() ? gen_note : std::string(note);
      vr.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
                       .count();
      sr.versions.push_back(vr);
      continue;
    }
    // 2. Fine run, verify the export, repair at most twice. The fine run starts
    // from the passing coarse design, its loose pieces taken out (see
    // clean_strengthen_start): the fine start holds no loose design material.
    vf = pass_vf;
    StrengthenStart start = clean_strengthen_start(
        G, resample_design(pass_grid, pass_design, G), mask, domain, iso,
        "coarse design");
    record_start(vr, start, k + 1, vf);
    const std::vector<double> coarse_start = std::move(start.design);
    std::vector<double> seed = coarse_start;
    MinimizePlasticResult best;
    double best_verified = -1.0;
    StrengthenAttemptReport best_attempt;
    int shown_bridges = 0;  // 42-B's straight bridges on the shown attempt
    bool ok = false;
    StrengthenRepair rep;
    rep.bracket = strengthen_bracket_on(generative_on());
    rep.last_attempt = rep.bracket ? kBracketChecks : kStrengthenRepairs;
    for (int attempt = 0; attempt <= rep.last_attempt; ++attempt) {
      MinimizePlasticResult r = run_one(nullptr, vf, seed);
      const MinimizePlasticVariant& v = r.evaluated.front();
      p_step = "verify";
      say(p_base);
      const std::string stl =
          join_path(work, "v" + std::to_string(k + 1) + "_" +
                              std::to_string(attempt) + ".stl");
      // E1: the version is verified on its FINISHED file, the one it exports: slim,
      // and when that file fails, the safe finish's (his fallback ruling 2026-11-03).
      const RunFinish fin = make_run_finish(job, options, &model, r.solved_grid, &keep_cut_once);
      const RunFinish safe_fin = safe_finish(fin);
      auto verify_file = [&](const TriangleMesh& m) {
        write_stl_file(stl, m);
        return analyze_job(job, job_dir, join_path(work, "verify"), materials, rules, stl, {});
      };
      FinishBlock fb;
      TriangleMesh raw_mesh;
      const TriangleMesh slim_mesh = variant_export_model_mesh(
          v, job.output, r.solved_grid, iso, &model, job.keep_regions, &fin, &fb, &raw_mesh);
      AnalyzeJobResult a = verify_file(slim_mesh);
      double verified = a.analysis.margin_effective;
      // Diagnostics only (TOPOPT_GEN_SETTLE, above): version 1's start on the job's grid
      // with NO re-optimisation, certified on the job's domain and exported and read as a
      // file, beside the re-optimised file just read.
      if (generative_on() && k == 0 && attempt == 0 && std::getenv("TOPOPT_GEN_SETTLE") != nullptr &&
          coarse_start.size() == r.solved_grid.voxel_count()) {
        const FixedDesignAnalysis c64 =
            certify_design_on_domain(grid, material, bcs, fine_opts, coarse_start);
        MinimizePlasticVariant sv = v;
        sv.optimization.physical_density = coarse_start;
        FinishBlock sfb;
        const TriangleMesh sm = variant_export_model_mesh(sv, job.output, r.solved_grid, iso,
                                                          &model, job.keep_regions, &fin, &sfb);
        const std::string sstl = join_path(work, "settle.stl");
        write_stl_file(sstl, sm);
        const AnalyzeJobResult sa =
            analyze_job(job, job_dir, join_path(work, "verify"), materials, rules, sstl, {});
        std::fprintf(stderr,
                     "[settle] version 1 on the job's grid, no re-optimisation: certified %.4g "
                     "(%s), file %.4g; the re-optimised file %.4g (certified in the run %.4g)\n",
                     c64.margin_effective, c64.accepted ? "accepted" : "not accepted",
                     sa.analysis.margin_effective, verified, v.report.margin_effective);
      }
      // The finished file's own checks (E1): margin against the version's target.
      const DesignMask* clearance_p =
          !options.clearance_void.empty() && options.clearance_void.size() == r.solved_grid.voxel_count()
              ? &options.clearance_void
              : nullptr;
      auto file_reason = [&](const TriangleMesh& m, const AnalyzeJobResult& an, FinishBlock& b) {
        FinishRecheck rc =
            recheck_file(m, raw_mesh, r.solved_grid, clearance_p, &mask, an, target, b, fin.part);
        rc.margin = rc.margin_required;  // the margin is the target test below, not this one
        return finish_verdict_reason(rc);
      };
      // What the version prints, against the part as drawn and the Keep Clears.
      const std::vector<double>& rho = v.optimization.physical_density;
      long long inter = 0, uni = 0, clear = 0;
      for (std::size_t i = 0; i < rho.size(); ++i) {
        const bool printed = rho[i] > iso;
        inter += printed && drawn_part[i];
        uni += printed || drawn_part[i];
        clear += printed && !options.clearance_void.empty() &&
                 options.clearance_void[i] == MaskValue::FrozenVoid &&
                 mask[i] != MaskValue::FrozenSolid;
      }
      // ITEM 50 ACCEPTANCE (reviewer's ruling 2026-10-26; strengthen_accept.hpp):
      // the verified export meets the target (already >= 1.05 x the previous
      // version's), no anchored piece detached / load path severed, no Keep
      // Clear voxel. Dropped specks are a note, never a refusal.
      StrengthenAttemptReport att;
      att.attempt = attempt;
      att.verified_margin = verified;
      att.specks = v.v3.specks_dropped;
      att.speck_volume_mm3 = v.report.speck_volume_mm3;
      att.keep_clear_voxels = clear;
      att.anchors_attached = v.report.rejection_reason != kAnchorDetachedReason;
      att.rejection_reason = v.report.rejection_reason;
      att.unheld_scenario = a.unheld_scenario;  // LOAD SCENARIOS, on the export
      if (!att.unheld_scenario.empty())
        att.unheld_reason = scenario_unheld_reason(att.unheld_scenario);
      att.finish_reason = file_reason(slim_mesh, a, fb);
      att.file_keep_clear_voxels = fb.keep_clear_voxels;
      // The safe finish is tried only where finishing can change the outcome: not for a
      // detached anchor, a design-level Keep clear or the variant's own refusal.
      const bool finish_can_help =
          att.anchors_attached && att.keep_clear_voxels == 0 &&
          !strengthen_structural_rejection(att, kMarginBelowRequiredReason);
      if (finish_can_help && !strengthen_attempt_accepted(att, target, kMarginBelowRequiredReason)) {
        FinishBlock sfb;
        const TriangleMesh safe_mesh = variant_export_model_mesh(
            v, job.output, r.solved_grid, iso, &model, job.keep_regions, &safe_fin, &sfb);
        AnalyzeJobResult sa = verify_file(safe_mesh);
        StrengthenAttemptReport satt = att;
        satt.verified_margin = sa.analysis.margin_effective;
        satt.unheld_scenario = sa.unheld_scenario;
        satt.unheld_reason =
            sa.unheld_scenario.empty() ? "" : scenario_unheld_reason(sa.unheld_scenario);
        satt.finish_reason = file_reason(safe_mesh, sa, sfb);
        satt.file_keep_clear_voxels = sfb.keep_clear_voxels;
        if (strengthen_attempt_accepted(satt, target, kMarginBelowRequiredReason)) {
          FinishRecheck rc;
          rc.ran = true;
          rc.margin = verified;
          rc.margin_required = target;
          std::string why = !att.unheld_reason.empty()   ? att.unheld_reason
                            : !att.finish_reason.empty() ? att.finish_reason
                                                         : finish_verdict_reason(rc);
          const std::string pre = "After finishing, ";
          if (why.rfind(pre, 0) == 0) why = "With the slim finish, " + why.substr(pre.size());
          sfb.finish_fallback = true;
          sfb.finish_fallback_reason = why;
          std::fprintf(stderr, "[finish] strengthen version %d uses the safe finish: %s\n",
                       k + 1, why.c_str());
          fb = sfb;
          a = std::move(sa);
          att = satt;
          verified = att.verified_margin;
        } else {
          write_stl_file(stl, slim_mesh);  // the attempt shown is the slim one, as before
        }
      }
      double defl = 0.0;
      if (a.analysis.displacement_field.size() ==
          static_cast<std::size_t>(3 * fea_node_count(G)))
        for (const int n : load_nodes) {
          const double* u = &a.analysis.displacement_field[3 * static_cast<std::size_t>(n)];
          defl = std::max(defl, std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]));
        }
      vr.attempts.push_back(att);
      const bool accepted_here =
          strengthen_attempt_accepted(att, target, kMarginBelowRequiredReason);
      // A repair warm-starts from this design only if it kept every anchor:
      // warm-starting from a design that let anchored pieces go kept them loose.
      std::vector<double> next_seed =
          v.report.rejection_reason != kAnchorDetachedReason
              ? v.optimization.physical_density
              : std::vector<double>();
      // The version shows the ACCEPTED attempt when there is one, else the best
      // verified one; bracketed, the LIGHTEST accepted one.
      if (!rep.bracket ? (accepted_here || verified > best_verified)
          : accepted_here ? (!ok || vf < vr.volume_fraction)
                          : (!ok && verified > best_verified)) {
        best_verified = verified;
        vr.volume_fraction = vf;
        vr.in_loop_margin = v.report.margin_effective;
        vr.verified_margin = verified;
        vr.mass_grams = v.mass_grams;
        vr.mass_fraction_of_original =
            sr.original_mass_grams > 0.0 ? v.mass_grams / sr.original_mass_grams : 0.0;
        vr.max_deflection_mm = defl;
        vr.iou_with_original =
            uni > 0 ? static_cast<double>(inter) / static_cast<double>(uni) : 0.0;
        vr.essentially_original = vr.iou_with_original > 0.9;
        vr.anchors_attached = v.report.rejection_reason != kAnchorDetachedReason;
        vr.specks = v.v3.specks_dropped;
        vr.keep_clear_voxels = clear;
        // E1: strengthen's verify IS the finished-shape re-check (recheck_file filled
        // the file's Keep clear, pieces, loose pieces and joints).
        fb.recheck_ran = true;
        fb.margin = verified;
        fb.margin_before = v.report.margin_effective;
        // Mass from the files themselves: the finished one, and the unfinished export.
        fb.mass_grams = material.density_g_cm3 * fb.volume_after_mm3 / 1000.0;
        fb.mass_before_grams = material.density_g_cm3 * fb.volume_before_mm3 / 1000.0;
        vr.finish = fb;
        vr.repairs = attempt;
        vr.scenarios = a.scenarios;  // LOAD SCENARIOS: every one, on this export
        shown_bridges = v.report.bridges;
        best_attempt = att;
        best = std::move(r);
      }
      if (accepted_here) ok = true;
      const double next_vf = strengthen_repair(rep, attempt, accepted_here, verified, target,
                                               vf, generative_on(), next_seed);
      if (rep.stop) break;
      // The repair runs from this design — its loose pieces taken out first — or, if it
      // let an anchor go, from the clean coarse start again (never from a speckled hole
      // array); bracketed, from the lightest passing design.
      std::vector<double>& from = rep.from_passing ? rep.hi_design : next_seed;
      seed = from.empty() ? coarse_start
                          : clean_strengthen_start(G,
                                                   rep.from_passing ? std::vector<double>(from)
                                                                    : std::move(from),
                                                   mask, domain, iso, "repaired design")
                                .design;
      if (rep.bracket)
        std::fprintf(stderr,
                     "[repair] version %d: file check %d read %.3g at fraction %.4g (target "
                     "%.3g); next %.4g%s\n",
                     k + 1, attempt + 1, verified, vf, target, next_vf,
                     rep.from_passing ? ", inside the bracket"
                     : rep.today      ? ", not a strength miss: today's rule"
                                      : ", stepping up");
      vf = next_vf;
    }
    vr.seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) {
      // The REAL reason, from the attempt shown (strengthen_refusal_note).
      vr.status = "unreachable";
      vr.note = strengthen_refusal_note(best_attempt, target, kMarginBelowRequiredReason,
                                        static_cast<int>(vr.attempts.size()) - 1,
                                        rep.last_attempt);
      sr.versions.push_back(vr);
      continue;
    }
    // Two versions at the same design are one.
    if (!out.evaluated.empty() && std::fabs(vr.volume_fraction - prev_vf) <= 0.01 * prev_vf) {
      vr.status = "merged";
      vr.note = "the same design as version " + std::to_string(k);
      prev_ok = true;
      prev_verified = vr.verified_margin;
      sr.versions.push_back(vr);
      continue;
    }
    vr.status = vr.repairs > 0 ? "repaired" : "verified";
    if (vr.essentially_original) vr.note = "essentially your original";
    if (with_scenarios && shown_bridges > 0) {
      // LOAD SCENARIOS: the scenarios did not grow the connection on their own; the
      // fallback joined the split (said, never silent).
      const std::string b = "the split was joined by the straight bridge (" +
                            std::to_string(shown_bridges) + "), the fallback";
      vr.note = vr.note.empty() ? b : vr.note + "; " + b;
    }
    {
      const std::string specks = strengthen_speck_note(best_attempt);
      if (!specks.empty()) vr.note = vr.note.empty() ? specks : vr.note + "; " + specks;
    }
    if (rep.bracket && vr.attempts.size() > 1) {
      // THE BRACKETED REPAIR, counted and said: how many file checks, how far over the
      // target the shipped file landed and, past the band, why it stopped there.
      const int checks = static_cast<int>(vr.attempts.size());
      const double over = 100.0 * (vr.verified_margin / target - 1.0);
      const char* why = rep.today ? " (a refusal that is not a strength miss: today's rule)"
                        : over <= 100.0 * kBracketBand + 1e-9 ? ""
                        : rep.not_monotone ? " (the file check read out of order, so the "
                                             "bracket stopped)"
                        : checks - 1 >= kBracketChecks     ? " (all 3 extra checks spent)"
                        : rep.hi_vf >= 1.0                 ? " (the whole space is used)"
                                                           : " (the bracket closed)";
      char buf[200];
      std::snprintf(buf, sizeof buf,
                    "the repair took %d file checks and landed %.0f %% over the target%s",
                    checks, over, why);
      vr.note = vr.note.empty() ? std::string(buf) : vr.note + "; " + buf;
    }
    prev_vf = vr.volume_fraction;
    prev_verified = vr.verified_margin;
    prev_ok = true;
    sr.versions.push_back(vr);
    out.solved_grid = best.solved_grid;
    out.used_multigrid = best.used_multigrid;
    out.mg_levels = best.mg_levels;
    out.mg_hierarchy_ever_built = best.mg_hierarchy_ever_built;
    out.growth_ladder = false;
    // A version accepted on its VERIFIED export margin (strengthen_accept.hpp: the
    // in-loop margin never refuses it) is that version's design even when its in-loop
    // margin sat under the gate: it is written and listed with the accepted variants, at
    // the margin it was accepted on. Without this a version was "verified" with no file
    // (test_keep_strengthen: in loop 1.32, verified 2.43, target 1.5).
    MinimizePlasticVariant& shown = best.evaluated.front();
    shown.report.finish = vr.finish;  // E1: the export finishes it as it was verified
    for (VariantReport& rv : best.report.variants) rv.finish = vr.finish;  // one rung
    if (!shown.accepted) {
      shown.accepted = true;
      shown.report.accepted = true;
      shown.report.margin_effective = vr.verified_margin;
      shown.report.rejection_reason.clear();
      best.report.rejected.clear();  // a version's run is one rung
      best.report.variants = {shown.report};
    }
    const std::size_t line_at = out.evaluated.size();
    append_rung(out, std::move(best));
    version_line.resize(sr.versions.size(), -1);
    if (out.evaluated.size() == line_at + 1) version_line.back() = static_cast<long>(line_at);
    if (strengthen_bracket_on(generative_on())) order_versions_by_weight(sr, out, version_line);
  }
  if (out.evaluated.empty()) out.solved_grid = domain.grid;
  out.report.material = job.material;
  out.report.strengthen = std::move(sr);
  return out;
}
