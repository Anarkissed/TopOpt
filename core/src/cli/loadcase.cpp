#include "topopt/loadcase.hpp"
#include "topopt/failure_notice.hpp"  // TO stage 5, section 7
#include "topopt/job.hpp"             // JobError (TO stage 5, section 7)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "topopt/face_loads.hpp"     // TO rebuild stage 1: loads from the drawn face
#include "topopt/observability.hpp"  // steady_clock_ms (the counterfactual cost)
#include "topopt/production.hpp"  // configure_production_options, production_reduction_ladder
#include "topopt/simp.hpp"        // effective_design_mask (the pre-flight allowed set)

namespace topopt {

namespace {

// TO rebuild stage 1: the one temporary switch is in to_stage_switch.hpp.

// The anchor / load pad in mm on the face path (TOPOPT_PAD_MM, default 3.0: an
// open choice stage 1 settles by measurement). The voxel path keeps its 3 voxels.
double face_pad_depth_mm(double job_pad_mm) {
  if (job_pad_mm >= 0.0) return job_pad_mm > 0.0 ? job_pad_mm : 3.0;  // the job's typed pad
  const char* v = std::getenv("TOPOPT_PAD_MM");
  const double d = v ? std::atof(v) : 0.0;
  return d > 0.0 ? d : 3.0;
}

// THE AUTOMATIC PAD (in discussion with the maintainer, 2026-11-26; a MEASURING
// ARM until he settles its one number). "Pad in wall-line widths with a cap sounds
// right"; "Can't the number of lines adjust based on the size of the model?";
// "Can't it be a ratio? So as it grows, the thickness slows down?" The rule put to
// him: the pad grows with the square root of the thickness of material behind
// that face, never less than one wall-line width, no ceiling
// (auto_pad_depth_mm, face_loads.hpp).
// TOPOPT_PAD_MM=auto uses kAutoPadStrengthMm; TOPOPT_PAD_MM=auto:<strength> sets
// it; a number is the fixed depth above. UNSET follows kAutoPadIsDefault.
//
// THE ONE NUMBER (measured 2026-11-26 on the two made sample parts, stage 1 file,
// "A2"): 0.2. A thick face then gets 3 to 5 mm (what the fixed pad gives), a thin
// tab under a millimetre; every version of both parts is made, as light or lighter
// than with a fixed 3 mm. At 1.0 the versions are 7 to 16 g heavier and the
// lightest are lost. The maintainer, 2026-11-26: "Yes". So on the drawn-face path
// an unset TOPOPT_PAD_MM is the automatic pad; a typed number is a fixed depth
// (Manual mode).
constexpr double kAutoPadStrengthMm = 0.2;
constexpr bool kAutoPadIsDefault = true;
bool auto_pad(double* strength_mm, double job_pad_mm) {
  if (job_pad_mm >= 0.0) return false;  // the job's typed pad is a fixed depth
  const char* v = std::getenv("TOPOPT_PAD_MM");
  if (v == nullptr || *v == '\0') {
    *strength_mm = kAutoPadStrengthMm;
    return kAutoPadIsDefault;
  }
  if (std::string(v).rfind("auto", 0) != 0) return false;
  const std::string s(v);
  const double typed = s.size() > 5 && s[4] == ':' ? std::atof(s.c_str() + 5) : 0.0;
  *strength_mm = typed > 0.0 ? typed : kAutoPadStrengthMm;
  return true;
}
double pad_depth_for(const VoxelGrid& grid, const std::vector<FacePiece>& pieces,
                     double line_width_mm, double job_pad_mm,
                     PadReceipt* receipt = nullptr) {
  double strength = 0.0;
  if (!auto_pad(&strength, job_pad_mm)) {
    const double d = face_pad_depth_mm(job_pad_mm);
    std::printf("[loadcase] fixed pad %.2f mm\n", d);
    if (receipt) receipt->pad_mm = d;
    return d;
  }
  const double thickness = face_backing_thickness_mm(grid, pieces);
  const double depth = auto_pad_depth_mm(thickness, strength, line_width_mm);
  std::printf("[loadcase] automatic pad: %.2f mm of material behind the face -> pad %.2f mm\n",
              thickness, depth);
  if (receipt) {
    receipt->thickness_mm = thickness;
    receipt->pad_mm = depth;
    receipt->automatic = true;
  }
  return depth;
}

std::size_t tag_face_m(VoxelGrid& grid, const StepModel& model, int fid, VoxelTag tag) {
  if (face_load_mode() == FaceLoadMode::Voxel) return tag_step_face(grid, model, fid, tag);
  return tag_face_hosts(grid, face_pieces(model, {fid}, 0.5 * grid.spacing), tag);
}

std::size_t tag_region_m(VoxelGrid& grid, const StepModel& model,
                         const ResolvedFaceRegion& region, VoxelTag tag) {
  if (face_load_mode() == FaceLoadMode::Voxel)
    return tag_step_region(grid, model, region, tag);
  return tag_face_hosts(grid, region_pieces(model, region, 0.5 * grid.spacing), tag);
}

// A depth of zero or less means "the thinnest there is": one layer on the voxel
// path (region_depth_layers floors at 1), one voxel of true distance here, so
// neither path refuses what the other accepts.
double floored_depth_mm(const VoxelGrid& grid, double depth_mm) {
  return depth_mm > 0.0 ? depth_mm : grid.spacing;
}

// Depth: `depth_voxels` on the voxel path, `depth_mm` on the face path.
std::size_t mask_face_m(const VoxelGrid& grid, const StepModel& model, int fid,
                        MaskValue value, int depth_voxels, double depth_mm,
                        DesignMask& mask) {
  if (face_load_mode() == FaceLoadMode::Voxel)
    return mask_step_face(grid, model, fid, value, depth_voxels, mask);
  return mask_face_depth_mm(grid, model, {fid}, floored_depth_mm(grid, depth_mm), value, mask);
}

std::size_t mask_region_m(const VoxelGrid& grid, const StepModel& model,
                          const ResolvedFaceRegion& region, MaskValue value,
                          int depth_voxels, double depth_mm, DesignMask& mask) {
  if (face_load_mode() == FaceLoadMode::Voxel)
    return mask_step_region(grid, model, region, value, depth_voxels, mask);
  return mask_region_depth_mm(grid, model, region, floored_depth_mm(grid, depth_mm), value,
                              mask);
}

// The freeze as geometry, for the stages that draw from true distance
// (frozen_sets.hpp). Nothing is recorded on the voxel path.
void note_frozen_face(const StepModel& model, int fid, double depth_mm,
                      std::vector<FrozenFaceSet>& out) {
  if (face_load_mode() == FaceLoadMode::Voxel) return;
  FrozenFaceSet s;
  for (std::size_t t = 0; t < model.triangle_face.size(); ++t)
    if (model.triangle_face[t] == fid) s.triangles.push_back(static_cast<int>(t));
  if (s.triangles.empty()) return;
  s.depth_mm = depth_mm;
  out.push_back(std::move(s));
}
void note_frozen_region(const ResolvedFaceRegion& region, double depth_mm,
                        std::vector<FrozenFaceSet>& out) {
  if (face_load_mode() == FaceLoadMode::Voxel) return;
  if (region.member_triangles.empty()) return;
  FrozenFaceSet s;
  s.triangles = region.member_triangles;
  s.cuts = region.cuts;
  s.depth_mm = depth_mm;
  out.push_back(std::move(s));
}

// The process-global per-load-group log sink (loadcase.hpp). Defaults to one line
// on stderr; a front-end can reroute it (e.g. os_log) and a test can capture it.
LoadcaseLogFn& loadcase_sink() {
  static LoadcaseLogFn sink = [](const std::string& line) {
    std::fprintf(stderr, "%s\n", line.c_str());
  };
  return sink;
}

// Emit one per-group diagnostic line. `status` is "ok", "zero-force", or
// "zero-tagged"; a skipped group is flagged so it stands out in the log.
void log_load_group(std::size_t index, std::size_t face_count, double force_mag,
                    std::size_t voxels_tagged, const char* status) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  const bool skipped =
      std::string(status) == "zero-force" || std::string(status) == "zero-tagged";
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                "[loadcase] load-group %zu: faces=%zu |F|=%.3gN voxels_tagged=%zu %s=%s",
                index, face_count, force_mag, voxels_tagged,
                skipped ? "SKIP" : "status", status);
  sink(std::string(buf));
}

// Emit one clearance diagnostic line (handoff 100) through the same sink: the
// face, its kind, how many voxels it forbade, and — the honest bit — whether the
// region reached the solved grid at all. An out-of-grid region is flagged SKIP so
// a front-end (and the device/CLI log) surfaces the silent no-op instead of
// pretending the clearance took effect.
void log_clearance(int face_id, int region_id, ClearanceKind kind,
                   std::size_t voxels_frozen, bool in_grid) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                "[loadcase] clearance %s=%d kind=%s voxels_frozen=%zu %s",
                region_id >= 0 ? "region" : "face",
                region_id >= 0 ? region_id : face_id,
                kind == ClearanceKind::Bolt ? "bolt" : "face",
                voxels_frozen,
                in_grid ? "status=ok" : "SKIP=region-outside-grid");
  sink(std::string(buf));
}

// Emit one Face-protection diagnostic line (handoff 124) through the same sink:
// the face, how many part voxels it froze FrozenSolid, the depth (voxels) used,
// and — the honest edge — whether the face's own solid was thinner than that
// depth (so it froze what exists, no silent over-claim). A protection that tags no
// solid voxels is flagged SKIP so the log surfaces the no-op rather than hiding it.
// `region_id >= 0` names a REGION protection instead of a face one; the line
// says which, because a region is not a face and reporting one as the other is
// the exact conflation this task exists to end.
void log_face_protection(int face_id, std::size_t voxels_frozen, int depth_voxels,
                         bool thinner_than_depth, double requested_mm,
                         double effective_mm, int region_id = -1) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  char what[32];
  if (region_id >= 0)
    std::snprintf(what, sizeof(what), "region=%d", region_id);
  else
    std::snprintf(what, sizeof(what), "face=%d", face_id);
  char buf[320];
  std::snprintf(buf, sizeof(buf),
                "[loadcase] face-protection %s voxels_frozen=%zu depth=%d "
                "requested=%.4gmm effective=%.4gmm %s%s",
                what, voxels_frozen, depth_voxels, requested_mm, effective_mm,
                voxels_frozen == 0 ? "SKIP=no-solid-tagged" : "status=ok",
                thinner_than_depth ? " thinner-than-depth" : "");
  sink(std::string(buf));
}

// ★ ONE LINE PER DECLARED REGION (task 2026-08-14-face-regions §3c). What it
// resolved to on THIS import, and — the line that matters — whether the filter
// that defines it matches a different number of faces than it did when the user
// authored it. A re-import after a CAD edit renumbers B-rep faces; a union that
// silently absorbed that change would be wrong in a way nothing downstream could
// notice, so the drift is stated here, in the run log, every time.
void log_face_region(const ProductionRunSetup::FaceRegionReport& r) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  char buf[384];
  std::string drift = "drift=unknown(not-recorded)";
  if (r.filter_drift_known) {
    char d[64];
    std::snprintf(d, sizeof(d), "drift=%+d", r.filter_drift);
    drift = d;
  }
  std::snprintf(buf, sizeof(buf),
                "[loadcase] region %d \"%s\" faces=%zu cuts=%zu area=%.4gmm^2 "
                "filter_matched=%d %s%s",
                r.id, r.name.c_str(), r.member_faces, r.cuts, r.area_mm2,
                r.filter_matched, drift.c_str(),
                (r.filter_drift_known && r.filter_drift != 0)
                    ? "  CHANGED SINCE AUTHORING — check this selection"
                    : "");
  sink(std::string(buf));
}

// The anchor/load structural pad, logged as ITS OWN thing (task 2026-08-12 §1f).
// It is not a Face protection and must never again read as one: the maintainer
// protected ONE wall and saw all 21 load faces frozen at depth 3.
void log_anchor_pad(int depth_voxels, std::size_t anchor_faces,
                    std::size_t load_faces, std::size_t voxels_frozen) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                "[loadcase] anchor-pad depth=%d anchor_faces=%zu load_faces=%zu "
                "voxels_frozen=%zu (structural pad, NOT a face protection)",
                depth_voxels, anchor_faces, load_faces, voxels_frozen);
  sink(std::string(buf));
}

// Echo the warm-start decision through the same per-group sink (handoff 114), so
// a device / CLI log confirms which start the shared builder chose and that BOTH
// front-ends inherited it here — no separate wiring. `inherit` is the flip's
// result; `self_weight` (external loads empty) names the mode the gate saw.
void log_warm_start_config(bool inherit, bool self_weight) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  char buf[128];
  std::snprintf(buf, sizeof(buf),
                "[loadcase] warm_start_inherit=%d mode=%s",
                inherit ? 1 : 0, self_weight ? "self-weight" : "load-case");
  sink(std::string(buf));
}

// Task analyze-loadcase-resolution (N5) — validate a face id at the point it is
// RESOLVED, with a message that names the id, the count available and the valid
// range. `context` names where the id came from ("load case anchor",
// "load group 2"), so the user knows which selection to fix. Before this, an
// out-of-range id surfaced as tag_step_face's bare "face_id out of range" —
// loud, but naming nothing the user could act on. A model that carries NO face
// ids at all (an exported variant mesh, or a model whose face-overrides sidecar
// was not found next to it) is called out as such: no selection can ever
// resolve against it, which is a different problem than one bad id.
void validate_face_id(int fid, const StepModel& model,
                      const std::string& context) {
  if (fid >= 0 && fid < model.face_count) return;
  if (model.face_count <= 0)
    throw std::invalid_argument(
        context + " face id " + std::to_string(fid) +
        " cannot be resolved — this model carries no face ids at all (an "
        "exported variant mesh, or a model whose face-overrides sidecar was "
        "not found). The load case was authored on a different model or "
        "import than the one being analyzed.");
  throw std::invalid_argument(
      context + " face id " + std::to_string(fid) +
      " is out of range — the model carries " +
      std::to_string(model.face_count) + " faces (valid ids 0.." +
      std::to_string(model.face_count - 1) +
      "). The load case appears to have been authored on a different model "
      "or import than the one being analyzed.");
}

// Task 2026-08-03-growth-ladder — announce the AUTO-DERIVED growth box through the
// same sink. A box the user did not draw must be visible in the run log as well as
// on the setup: this is a domain the optimizer may fill, and "where did that
// material come from" must never need archaeology to answer.
void log_growth_box(const DesignBox& b, double spacing) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                "[loadcase] growth design box AUTO-DERIVED (none drawn): "
                "min=(%.3g,%.3g,%.3g) max=(%.3g,%.3g,%.3g) mm spacing=%.4g",
                b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, spacing);
  sink(std::string(buf));
}

// Task 2026-08-03-growth-ladder — name the mode the run is in, in one line, on
// every load-case run. "minimize plastic" unticked used to change BOTH the ladder
// and the anchor pad with nothing in the log saying either; both facts are stated
// here now, beside the rungs they govern.
void log_ladder_mode(bool growth, const std::vector<double>& ladder, bool pad) {
  const LoadcaseLogFn& sink = loadcase_sink();
  if (!sink) return;
  std::string rungs;
  for (double v : ladder) {
    char r[32];
    std::snprintf(r, sizeof(r), "%.2f", v);
    rungs += (rungs.empty() ? "" : ",") + std::string(r);
  }
  sink(std::string("[loadcase] ladder=") + (growth ? "GROWTH" : "REDUCTION") +
       " rungs=[" + rungs + "] anchor_pad=" + (pad ? "1" : "0") + " — " +
       (growth ? "add as little plastic as possible to reach the required margin"
               : "remove as much plastic as possible while holding the required "
                 "margin"));
}

// Count the voxels currently carrying `tag` in `grid`.
std::size_t count_tagged(const VoxelGrid& grid, VoxelTag tag) {
  std::size_t n = 0;
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i)
        if (grid.tag(i, j, k) == tag) ++n;
  return n;
}

// TO stage 5, section 7 (TOReview's yes, 11-30): anchors the job DECLARED that
// hold no node at this resolution refuse up front, naming their faces. The min-x
// clamp further down is for jobs that declare NO anchors; it must never stand in
// for the user's own anchors (the run went on for minutes and every version read
// as "did not converge", i.e. "Thicken this area"). A drawn region has no face id.
[[noreturn]] void refuse_anchors_hold_nothing(
    const std::vector<MinimizePlasticOptions::AnchorVoxels>& anchors, double spacing) {
  FailurePlace place;
  for (const MinimizePlasticOptions::AnchorVoxels& a : anchors)
    if (a.face_id >= 0) place.faces.push_back(a.face_id);
  char buf[320];
  std::snprintf(buf, sizeof buf,
                "the anchor faces hold no node at this resolution (voxel %.3g mm): "
                "they are finer than the detail level sees. Pick larger anchor "
                "faces, or raise the resolution.",
                spacing);
  failure_note("anchor_too_small", buf, place);
  throw JobError(buf);
}

}  // namespace

LoadcaseLogFn set_loadcase_log_sink(LoadcaseLogFn sink) {
  LoadcaseLogFn prev = loadcase_sink();
  loadcase_sink() = std::move(sink);
  return prev;
}

ProductionRunSetup build_production_loadcase(const StepModel& model,
                                             int resolution,
                                             const ProductionLoadCase& lc_in) {
  // LOAD SCENARIOS (the reviewer's overnight ruling of 2026-10-26 03:45): every
  // scenario's load faces are tagged, padded and pre-flighted like one load case's
  // (`lc` carries all their groups; its anchors are already their union), and each
  // scenario's own supports and loads are built at the end. No scenarios: `lc` IS
  // `lc_in`, byte for byte.
  const bool scenarios = lc_in.scenarios.size() >= 2;
  ProductionLoadCase lc_all;
  if (scenarios) {
    lc_all = lc_in;
    lc_all.load_groups.clear();
    for (const ProductionLoadCase::Scenario& sc : lc_in.scenarios)
      for (const ProductionLoadCase::LoadGroup& g : sc.groups) lc_all.load_groups.push_back(g);
  }
  const ProductionLoadCase& lc = scenarios ? lc_all : lc_in;
  ProductionRunSetup setup;
  VoxelGrid& grid = setup.grid;
  grid = voxelize(model.mesh, resolution);

  // ★ RESOLVE THE REGION LAYER ONCE (task 2026-08-14-face-regions §1). Every
  // consumer below — anchors, groups, protections — reads THIS map, so a union
  // referenced three times cannot resolve to three different member sets.
  // Resolution reads `model.triangle_face` / `model.faces` and writes neither.
  std::map<int, const ResolvedFaceRegion*> region_by_id;
  const std::vector<ResolvedFaceRegion> regions =
      resolve_face_regions(model, lc.face_regions);
  for (const ResolvedFaceRegion& r : regions) {
    region_by_id[r.id] = &r;
    ProductionRunSetup::FaceRegionReport rep;
    rep.id = r.id;
    rep.name = r.name;
    rep.parent_id = r.parent_id;
    rep.member_faces = r.member_faces.size();
    rep.cuts = r.cuts.size();
    rep.area_mm2 = r.area_mm2;
    rep.filter_matched = r.filter_matched;
    rep.filter_drift = r.filter_drift;
    rep.filter_drift_known = r.filter_drift_known;
    setup.face_region_reports.push_back(rep);
    log_face_region(rep);
  }
  // A reference to a region that was never declared is a job-authoring error,
  // not a silent no-op: it would tag nothing and report success.
  auto region_or_throw = [&](int id, const std::string& context)
      -> const ResolvedFaceRegion& {
    const auto it = region_by_id.find(id);
    if (it == region_by_id.end())
      throw std::invalid_argument(
          context + " names region " + std::to_string(id) +
          ", which is not declared in this load case's regions. A region must "
          "be declared once and referred to by id.");
    return *it->second;
  };
  // A scenario's region anchors are validated first, naming the scenario (they are
  // tagged below as part of the load case's union).
  if (scenarios)
    for (const ProductionLoadCase::Scenario& sc : lc_in.scenarios)
      for (const int rid : sc.anchor_region_ids)
        (void)region_or_throw(rid, "Scenario \u201C" + sc.name + "\u201D's anchor");

  // ★ THE SLIVER GUARD, BEFORE ANYTHING IS TAGGED (task
  // 2026-08-14-face-regions §5a, bar R5).
  //
  // A 10x5 grid split is FIFTY sub-regions from one operation. On a 10,554-voxel
  // wall that is ~211 each and useful; on a 500-voxel face it is ten each and
  // useless. The floor is kRegionSliverFloorVoxels = the size of the SMALLEST
  // face his own CAD handed him (M2_verticalStand's faces 41-47, sixteen voxels
  // each at resolution 128), so the guard refuses to manufacture anything
  // smaller than the smallest thing the part itself produced.
  //
  // Only CUT regions are priced. A region with no cuts is a union or a plain
  // face — whatever size the CAD made it, that size is the user's to select,
  // and refusing it would be this code overruling the part.
  {
    std::map<std::vector<int>, std::vector<int>> member_voxels_by_faces;
    for (const ResolvedFaceRegion& r : regions) {
      if (r.cuts.empty()) continue;
      auto it = member_voxels_by_faces.find(r.member_faces);
      if (it == member_voxels_by_faces.end())
        it = member_voxels_by_faces
                 .emplace(r.member_faces, region_member_voxels(grid, model, r, 1))
                 .first;
      const std::size_t here = cut_voxels(grid, it->second, r.cuts).size();
      if (here < kRegionSliverFloorVoxels)
        throw std::invalid_argument(
            "region " + std::to_string(r.id) +
            (r.name.empty() ? "" : " \"" + r.name + "\"") + " holds " +
            std::to_string(here) + " voxels at resolution " +
            std::to_string(resolution) + " — under the floor of " +
            std::to_string(kRegionSliverFloorVoxels) +
            ". It is a SPLIT of a selection holding " +
            std::to_string(it->second.size()) +
            " voxels, so at most " +
            std::to_string(it->second.size() / kRegionSliverFloorVoxels) +
            " sub-regions can clear the floor here. Split it into fewer pieces, "
            "or run at a finer resolution. (The floor is the size of the "
            "smallest face this part's own CAD produced; a sub-region below it "
            "selects too little to carry a role.)");
    }
  }

  // Anchors -> Fixture (clamped + retained). Snapshot the anchors-only grid as
  // the clean base for per-group traction, so each group's traction covers ONLY
  // its own faces (traction_loads spreads a force over every Load voxel it sees).
  // Ids are validated here, at the point of resolution, so an out-of-range id
  // fails naming the id / the count / which selection it came from (N5) — the
  // same condition tag_step_face would have thrown on, made legible.
  for (int fid : lc.anchor_face_ids)
    validate_face_id(fid, model, "load case anchor");
  // One group's force as nodal loads. Voxel path: spread over the exposed faces of
  // the Load voxels of `gg`. Face path: spread over the drawn faces' own area.
  // A LOAD AT A POINT (release 28): `pg` with a point shares the force AND its
  // moment about the faces' centroid by geometry (face_point_loads); `rep`, when
  // given, receives what each picked face or region gets. With no point the path
  // is exactly the one before.
  auto group_loads = [&](const VoxelGrid& gg, const std::vector<int>& fids,
                         const std::vector<int>& rids, const Vec3& force,
                         const std::string& who,
                         const ProductionLoadCase::LoadGroup* pg = nullptr,
                         LoadGroupReport* rep = nullptr) -> std::vector<NodalLoad> {
    const bool at_point = pg != nullptr && pg->has_point;
    if (face_load_mode() == FaceLoadMode::Voxel) {
      if (at_point)
        throw JobError(who + ": a load at a point is shared over the drawn faces; "
                             "run it with TOPOPT_FACE_LOADS unset.");
      return traction_loads(gg, VoxelTag::Load, force);
    }
    std::vector<FacePiece> pieces = face_pieces(model, fids, 0.5 * gg.spacing);
    for (int rid : rids) {
      const std::vector<FacePiece> more =
          region_pieces(model, region_or_throw(rid, who), 0.5 * gg.spacing);
      pieces.insert(pieces.end(), more.begin(), more.end());
    }
    if (!at_point) return face_traction_loads(face_node_areas(gg, pieces), force);
    PointLoadShare share;
    std::vector<NodalLoad> out;
    try {
      out = face_point_loads(gg, face_node_areas(gg, pieces), force, pg->point, &share,
                             pg->point_from_centre);
    } catch (const PointLoadUncarried&) {
      throw JobError(who + ": the faces of this load lie along one line, and its "
                           "point turns the load about that line. Add a face beside "
                           "that line, or move the point onto it.");
    }
    if (rep != nullptr) {
      rep->has_point = true;
      rep->point = share.point;
      rep->centroid = share.centroid;
      rep->moment = share.moment;
      for (int fid : fids) {
        const PointLoadPart part = point_load_part(
            gg, face_node_areas(gg, face_pieces(model, {fid}, 0.5 * gg.spacing)), share);
        rep->point_faces.push_back({fid, -1, part.force, part.normal_n, part.pull_n});
      }
      for (int rid : rids) {
        const PointLoadPart part = point_load_part(
            gg,
            face_node_areas(gg, region_pieces(model, region_or_throw(rid, who),
                                              0.5 * gg.spacing)),
            share);
        rep->point_faces.push_back({-1, rid, part.force, part.normal_n, part.pull_n});
      }
    }
    return out;
  };
  // CORE LIST item 47 — each anchor's OWN Fixture voxels, tagged on a scratch copy
  // of the untagged grid, so a rung that lets an anchored piece go can name its
  // faces (MinimizePlasticOptions::anchor_voxels; receipt only — the tags below
  // are applied exactly as before).
  std::vector<MinimizePlasticOptions::AnchorVoxels> anchor_voxels;
  {
    const VoxelGrid untagged = grid;
    auto own_voxels = [&](const VoxelGrid& one) {
      std::vector<std::size_t> v;
      for (std::size_t idx = 0; idx < one.tags.size(); ++idx)
        if (one.tags[idx] == VoxelTag::Fixture &&
            untagged.tags[idx] != VoxelTag::Fixture)
          v.push_back(idx);
      return v;
    };
    for (int fid : lc.anchor_face_ids) {
      VoxelGrid one = untagged;
      tag_face_m(one, model, fid, VoxelTag::Fixture);
      anchor_voxels.push_back({fid, -1, own_voxels(one)});
    }
    for (int rid : lc.anchor_region_ids) {
      VoxelGrid one = untagged;
      tag_region_m(one, model, region_or_throw(rid, "load case anchor"),
                      VoxelTag::Fixture);
      anchor_voxels.push_back({-1, rid, own_voxels(one)});
    }
  }
  for (int fid : lc.anchor_face_ids)
    tag_face_m(grid, model, fid, VoxelTag::Fixture);
  for (int rid : lc.anchor_region_ids)
    tag_region_m(grid, model, region_or_throw(rid, "load case anchor"),
                    VoxelTag::Fixture);
  const VoxelGrid base_grid = grid;

  std::vector<NodalLoad> external;
  // The load faces actually retained on the main grid (the non-zero groups),
  // collected so their structural pad is frozen alongside the anchors' below.
  std::vector<int> retained_load_faces;
  std::vector<int> retained_load_regions;
  setup.load_group_reports.reserve(lc.load_groups.size());
  for (std::size_t gi = 0; gi < lc.load_groups.size(); ++gi) {
    const ProductionLoadCase::LoadGroup& group = lc.load_groups[gi];
    const Vec3 force = group.force;
    const double force_mag =
        std::sqrt(force.x * force.x + force.y * force.y + force.z * force.z);
    if (!(std::fabs(force.x) + std::fabs(force.y) + std::fabs(force.z) > 0.0)) {
      // A zero-force group contributes nothing (the user left it unset / the
      // force was lost upstream). Log why, then skip — BEFORE resolving its
      // face ids, exactly as before the resolution task (a dead group's ids
      // are never validated, so pre-task jobs keep their behavior).
      log_load_group(gi, group.face_ids.size() + group.region_ids.size(),
                     force_mag, 0, "zero-force");
      setup.load_group_reports.push_back(
          {gi, group.face_ids, group.region_ids, force_mag, 0,
           LoadGroupReport::Status::ZeroForce});
      continue;
    }
    // Resolution point (N5): validate this live group's ids legibly — the same
    // condition tag_step_face would throw on, now naming the group and the id.
    for (int fid : group.face_ids)
      validate_face_id(fid, model, "load group " + std::to_string(gi));
    VoxelGrid gg = base_grid;  // anchors only, no other group's Load
    for (int fid : group.face_ids)
      tag_face_m(gg, model, fid, VoxelTag::Load);
    for (int rid : group.region_ids)
      tag_region_m(gg, model,
                      region_or_throw(rid, "load group " + std::to_string(gi)),
                      VoxelTag::Load);
    const std::size_t tagged = count_tagged(gg, VoxelTag::Load);
    if (tagged == 0) {
      // The group's faces tagged NO solid voxels — a face smaller than a voxel
      // footprint at this resolution (handoff 099). Its traction can't be built,
      // so it contributes nothing and `external` stays empty for this group. Log
      // the reason (this is what the require_external_loads guard then refuses on).
      log_load_group(gi, group.face_ids.size() + group.region_ids.size(),
                     force_mag, 0, "zero-tagged");
      setup.load_group_reports.push_back(
          {gi, group.face_ids, group.region_ids, force_mag, 0,
           LoadGroupReport::Status::ZeroTagged});
      continue;
    }
    LoadGroupReport point_rep;
    const std::vector<NodalLoad> tl =
        group_loads(gg, group.face_ids, group.region_ids, force,
                    "load group " + std::to_string(gi), &group, &point_rep);
    external.insert(external.end(), tl.begin(), tl.end());
    setup.external_load_group_sizes.push_back(tl.size());
    setup.external_load_group_ids.push_back(gi);
    // Retain the load faces on the MAIN grid (Load voxels are implicitly
    // FrozenSolid, so the surface the traction sits on is never optimized away).
    for (int fid : group.face_ids) {
      tag_face_m(grid, model, fid, VoxelTag::Load);
      retained_load_faces.push_back(fid);
    }
    // Regions are retained on the main grid the same way. Their structural pad
    // is frozen from the retained REGION list below, so a load applied to a
    // union or to one sector of a grid split sits on the same pad a load face
    // has always sat on — the pad is not a face-only privilege.
    for (int rid : group.region_ids) {
      tag_region_m(grid, model,
                      region_or_throw(rid, "load group " + std::to_string(gi)),
                      VoxelTag::Load);
      retained_load_regions.push_back(rid);
    }
    log_load_group(gi, group.face_ids.size() + group.region_ids.size(),
                   force_mag, tagged, "ok");
    setup.load_group_reports.push_back({gi, group.face_ids, group.region_ids,
                                        force_mag, tagged,
                                        LoadGroupReport::Status::Ok});
    if (point_rep.has_point) {  // release 28: a load at a point
      LoadGroupReport& r = setup.load_group_reports.back();
      r.has_point = true;
      r.point = point_rep.point;
      r.centroid = point_rep.centroid;
      r.moment = point_rep.moment;
      r.point_faces = std::move(point_rep.point_faces);
    }
  }

  // Dirichlet BCs from the Fixture voxels (clamp all 8 corner nodes, deduped).
  std::vector<DirichletBC>& bcs = setup.bcs;
  std::set<int> clamped;
  auto clamp_node = [&](int n) {
    if (clamped.insert(n).second) {
      bcs.push_back({n, 0, 0.0});
      bcs.push_back({n, 1, 0.0});
      bcs.push_back({n, 2, 0.0});
    }
  };
  bool any_fixture = false;
  if (lc.anchor_bearing) {
    // REAL BOLTS (job loads.anchor_model "bearing"; the reviewer's brief of 2026-10-25
    // 20:10). Each anchor holds only where the part presses on it: one spring per node
    // of the anchor's voxel surface, along the CAD normal turned out of the part. A
    // Winkler support of steel, E 200 GPa acting through 1 mm: (E / L) per mm^2 of the
    // face's true area (the per-node area is below). Fixed in mm, so it
    // does not stiffen toward a clamp as the grid refines. Across the normal, a pressing
    // node has 1e-4 of that per-area stiffness: near-frictionless (the reviewer's ruling
    // of 2026-10-25 21:45), it holds only the sliding and spinning a frictionless
    // support leaves free, and the certification reports how much of the reaction it
    // carries (FixedDesignAnalysis::contact_tangent_share; over 5 %, the anchors cannot
    // hold the load in some direction and the design is not accepted). A released node
    // has nothing: any stiffness on the half pulling away acts as glue (the steel barely
    // compresses, so that half moves ~50x further than the contact closes; measured on
    // the plate, it put the peak there and grew it with resolution). A STICK spring
    // (friction with no slip limit) makes the stuck / released boundary a new singular
    // edge (the plate, 2026-10-25); Coulomb stick-slip is a later batch.
    // Steel E 200000 MPa through 1 mm and a 1e-4 tangential share, unless the strength check's settings state
    // others (ProductionLoadCase; defaults = these constants).
    const double kBearingSteelMpa = lc.bearing_stiffness_mpa_per_mm;
    constexpr double kBearingLengthMm = 1.0;
    const double kBearingTangentFraction = lc.bearing_tangent_fraction;
    const double h = grid.spacing;
    const auto& V = model.mesh.vertices;
    auto closest = [](const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
      // Ericson, Real-Time Collision Detection 5.1.5.
      auto sub = [](const Vec3& u, const Vec3& v) { return Vec3{u.x - v.x, u.y - v.y, u.z - v.z}; };
      auto dot = [](const Vec3& u, const Vec3& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
      auto at = [&](double v, double w) {
        return Vec3{a.x + v * (b.x - a.x) + w * (c.x - a.x), a.y + v * (b.y - a.y) + w * (c.y - a.y),
                    a.z + v * (b.z - a.z) + w * (c.z - a.z)};
      };
      const Vec3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
      const double d1 = dot(ab, ap), d2 = dot(ac, ap);
      if (d1 <= 0.0 && d2 <= 0.0) return a;
      const Vec3 bp = sub(p, b);
      const double d3 = dot(ab, bp), d4 = dot(ac, bp);
      if (d3 >= 0.0 && d4 <= d3) return b;
      const double vc = d1 * d4 - d3 * d2;
      if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return at(d1 / (d1 - d3), 0.0);
      const Vec3 cp = sub(p, c);
      const double d5 = dot(ab, cp), d6 = dot(ac, cp);
      if (d6 >= 0.0 && d5 <= d6) return c;
      const double vb = d5 * d2 - d1 * d6;
      if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return at(0.0, d2 / (d2 - d6));
      const double va = d3 * d6 - d5 * d4;
      if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return at(1.0 - w, w);
      }
      const double den = 1.0 / (va + vb + vc);
      return at(vb * den, vc * den);
    };
    std::size_t n_springs = 0;
    for (const MinimizePlasticOptions::AnchorVoxels& a : anchor_voxels) {
      const std::vector<int> faces =
          a.face_id >= 0 ? std::vector<int>{a.face_id}
                         : region_or_throw(a.region_id, "load case anchor").member_faces;
      std::vector<std::size_t> tris;
      for (std::size_t t = 0; t < model.mesh.triangles.size(); ++t)
        if (std::find(faces.begin(), faces.end(), model.triangle_face[t]) != faces.end())
          tris.push_back(t);
      if (tris.empty()) continue;
      if (face_load_mode() != FaceLoadMode::Voxel) {
        // TO rebuild stage 1: the bolt's springs take their area from the DRAWN
        // face (each node's own share of it, and its normal), not from the voxel
        // faces of whatever was tagged. No staircase factor is needed: the area is
        // the true one already, so the anchor's total stiffness is the same at
        // any grid alignment and resolution.
        const std::vector<FacePiece> pieces =
            a.face_id >= 0 ? face_pieces(model, {a.face_id}, 0.5 * h)
                           : region_pieces(model, region_or_throw(a.region_id, "load case anchor"),
                                           0.5 * h);
        // Springs only on the bore's SURFACE (2026-11-28, the `bearing` fault):
        // face_node_areas spreads each drawn piece onto all 8 corners of its host
        // voxel, so some of those corners sit up to one voxel inside the material
        // (all 8 voxels round them solid). A compression-only spring there reads its
        // gap from the body's inside, not the contact: it is released on the
        // pressing side and the contact loop creeps one node per solve. So a spring
        // is kept only on a node that touches at least one EMPTY voxel (or the
        // grid's edge). RULE for the dropped area, piece by piece: a dropped node's
        // share of a piece goes to the kept node(s) among that piece's own corners
        // (its host voxel's) nearest the dropped node, split evenly on a tie; when
        // none of that piece's corners is kept, to the nearest kept node of the
        // whole anchor (ties split evenly). The held area therefore still equals
        // the drawn area face_node_areas placed (checked below to rounding).
        const int nnx = grid.nx + 1, nny = grid.ny + 1;
        auto node_ijk = [&](int n, int& ni, int& nj, int& nk) {
          ni = n % nnx;
          nj = (n / nnx) % nny;
          nk = n / (nnx * nny);
        };
        auto on_surface = [&](int n) {
          int ni = 0, nj = 0, nk = 0;
          node_ijk(n, ni, nj, nk);
          for (int dk = -1; dk <= 0; ++dk)
            for (int dj = -1; dj <= 0; ++dj)
              for (int di = -1; di <= 0; ++di) {
                const int vi = ni + di, vj = nj + dj, vk = nk + dk;
                if (vi < 0 || vj < 0 || vk < 0 || vi >= grid.nx || vj >= grid.ny ||
                    vk >= grid.nz || !grid.solid(vi, vj, vk))
                  return true;
              }
          return false;
        };
        auto node_d2 = [&](int p, int q) {
          int pi = 0, pj = 0, pk = 0, qi = 0, qj = 0, qk = 0;
          node_ijk(p, pi, pj, pk);
          node_ijk(q, qi, qj, qk);
          return (pi - qi) * (pi - qi) + (pj - qj) * (pj - qj) + (pk - qk) * (pk - qk);
        };
        const std::vector<NodeArea> all_nodes = face_node_areas(grid, pieces);
        std::vector<int> kept_nodes;
        double placed_area = 0.0;
        for (const NodeArea& na : all_nodes) {
          if (!(na.area > 0.0)) continue;
          placed_area += na.area;
          if (on_surface(na.node)) kept_nodes.push_back(na.node);
        }
        const bool filter = !kept_nodes.empty();  // no surface node at all: keep the old set
        struct Held { double area = 0.0; Vec3 n{0.0, 0.0, 0.0}; };
        std::map<int, Held> held;
        std::map<int, std::vector<int>> nearest_kept;  // dropped node -> nearest kept node(s)
        auto give = [&](int node, double area, const Vec3& nrm) {
          Held& e = held[node];
          e.area += area;
          e.n = Vec3{e.n.x + nrm.x * area, e.n.y + nrm.y * area, e.n.z + nrm.z * area};
        };
        std::size_t dropped_nodes = 0;
        if (filter) {
          const std::set<int> kept_set(kept_nodes.begin(), kept_nodes.end());
          for (const NodeArea& na : all_nodes)
            if (na.area > 0.0 && !kept_set.count(na.node)) ++dropped_nodes;
          for (const FacePiece& piece : pieces) {
            const std::vector<NodeArea> share = face_node_areas(grid, {piece});
            std::vector<int> own_kept;
            for (const NodeArea& s : share)
              if (s.area > 0.0 && kept_set.count(s.node)) own_kept.push_back(s.node);
            for (const NodeArea& s : share) {
              if (!(s.area > 0.0)) continue;
              if (kept_set.count(s.node)) {
                give(s.node, s.area, piece.normal);
                continue;
              }
              std::vector<int> to;
              if (!own_kept.empty()) {
                int best = std::numeric_limits<int>::max();
                for (const int q : own_kept) best = std::min(best, node_d2(s.node, q));
                for (const int q : own_kept)
                  if (node_d2(s.node, q) == best) to.push_back(q);
              } else {
                auto it = nearest_kept.find(s.node);
                if (it == nearest_kept.end()) {
                  int best = std::numeric_limits<int>::max();
                  for (const int q : kept_nodes) best = std::min(best, node_d2(s.node, q));
                  std::vector<int> near;
                  for (const int q : kept_nodes)
                    if (node_d2(s.node, q) == best) near.push_back(q);
                  it = nearest_kept.emplace(s.node, std::move(near)).first;
                }
                to = it->second;
              }
              const double part = s.area / static_cast<double>(to.size());
              for (const int q : to) give(q, part, piece.normal);
            }
          }
        } else {
          for (const NodeArea& na : all_nodes)
            if (na.area > 0.0) held[na.node] = Held{na.area, na.normal};
        }
        double held_area = 0.0;
        for (const auto& kv : held) held_area += kv.second.area;
        if (std::abs(held_area - placed_area) > 1e-9 * std::max(placed_area, 1.0))
          throw std::logic_error("load case: the bearing springs' area " + std::to_string(held_area) +
                                 " mm^2 differs from the drawn area placed, " +
                                 std::to_string(placed_area) + " mm^2");
        std::printf("[loadcase] bearing face springs: %zu kept, %zu inside the material dropped, "
                    "area %.6g mm^2 held of %.6g mm^2 placed\n",
                    held.size(), dropped_nodes, held_area, placed_area);
        std::vector<NodeArea> spring_nodes;
        spring_nodes.reserve(held.size());
        for (const auto& kv : held) {
          if (!filter) {
            spring_nodes.push_back({kv.first, kv.second.area, kv.second.n});
            continue;
          }
          const Vec3& s = kv.second.n;
          const double len = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
          spring_nodes.push_back({kv.first, kv.second.area,
                                  len > 0.0 ? Vec3{s.x / len, s.y / len, s.z / len}
                                            : Vec3{0.0, 0.0, 0.0}});
        }
        for (const NodeArea& na : spring_nodes) {
          if (!(na.area > 0.0)) continue;
          any_fixture = true;
          const double k_node = kBearingSteelMpa / kBearingLengthMm * na.area;
          DirichletBC b;
          b.node = na.node;
          b.spring = k_node;
          b.spring_tangent = kBearingTangentFraction * k_node;
          b.normal = na.normal;
          bcs.push_back(b);
          ++n_springs;
        }
        continue;
      }
      // Each EXPOSED voxel face of the anchor's own Fixture voxels that lies on the
      // anchor (its centre within 0.75 h of the CAD triangles, facing along their
      // normal) gives h^2 / 4 to each of its four corners. A node's spring is that area
      // over the staircase factor |n|_1 (a surface of normal n is voxelised into
      // |n_x| + |n_y| + |n_z| times its true area) times (E / L): the face's true area,
      // spread as the voxel surface actually spreads it (an edge row gets half).
      struct NodeArea { double area = 0.0; Vec3 n{0.0, 0.0, 0.0}; };
      std::map<int, NodeArea> nodes;
      static constexpr int kDir[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0},
                                         {0, 1, 0},  {0, 0, -1}, {0, 0, 1}};
      for (const std::size_t v : a.part_voxels) {
        if (grid.tags[v] != VoxelTag::Fixture) continue;  // a load over it wins
        any_fixture = true;
        const int i = static_cast<int>(v % static_cast<std::size_t>(grid.nx));
        const int j = static_cast<int>((v / static_cast<std::size_t>(grid.nx)) %
                                       static_cast<std::size_t>(grid.ny));
        const int k = static_cast<int>(v / (static_cast<std::size_t>(grid.nx) *
                                            static_cast<std::size_t>(grid.ny)));
        const Vec3 centre = grid.voxel_center(i, j, k);
        for (const auto& e : kDir) {
          const int ni = i + e[0], nj = j + e[1], nk = k + e[2];
          if (ni >= 0 && nj >= 0 && nk >= 0 && ni < grid.nx && nj < grid.ny && nk < grid.nz &&
              grid.solid(ni, nj, nk))
            continue;  // not on the part's surface
          const Vec3 p{centre.x + 0.5 * h * e[0], centre.y + 0.5 * h * e[1],
                       centre.z + 0.5 * h * e[2]};
          double best = std::numeric_limits<double>::infinity();
          Vec3 q{0.0, 0.0, 0.0};
          std::size_t bt = 0;
          for (const std::size_t t : tris) {
            const auto& tri = model.mesh.triangles[t];
            const Vec3 x = closest(p, V[static_cast<std::size_t>(tri[0])],
                                   V[static_cast<std::size_t>(tri[1])],
                                   V[static_cast<std::size_t>(tri[2])]);
            const double d2 = (x.x - p.x) * (x.x - p.x) + (x.y - p.y) * (x.y - p.y) +
                              (x.z - p.z) * (x.z - p.z);
            if (d2 < best) { best = d2; q = x; bt = t; }
          }
          if (std::sqrt(best) > 0.75 * h) continue;  // another face's surface
          const auto& tri = model.mesh.triangles[bt];
          const Vec3& p0 = V[static_cast<std::size_t>(tri[0])];
          const Vec3& p1 = V[static_cast<std::size_t>(tri[1])];
          const Vec3& p2 = V[static_cast<std::size_t>(tri[2])];
          const Vec3 u{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}, w{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
          Vec3 nrm{u.y * w.z - u.z * w.y, u.z * w.x - u.x * w.z, u.x * w.y - u.y * w.x};
          const double len = std::sqrt(nrm.x * nrm.x + nrm.y * nrm.y + nrm.z * nrm.z);
          if (!(len > 0.0)) continue;
          nrm = Vec3{nrm.x / len, nrm.y / len, nrm.z / len};
          // Out of the part: the voxel's centre (part material) is behind it.
          if ((centre.x - q.x) * nrm.x + (centre.y - q.y) * nrm.y + (centre.z - q.z) * nrm.z > 0.0)
            nrm = Vec3{-nrm.x, -nrm.y, -nrm.z};
          if (nrm.x * e[0] + nrm.y * e[1] + nrm.z * e[2] < 0.3) continue;  // e.g. the top face
          // The face's four corners: the two axes across `e`.
          const int ax = e[0] != 0 ? 0 : e[1] != 0 ? 1 : 2;
          const int base[3] = {i + (e[0] > 0), j + (e[1] > 0), k + (e[2] > 0)};
          for (int c = 0; c < 4; ++c) {
            int at[3] = {base[0], base[1], base[2]};
            at[(ax + 1) % 3] += c & 1;
            at[(ax + 2) % 3] += (c >> 1) & 1;
            NodeArea& na = nodes[fea_node_index(grid, at[0], at[1], at[2])];
            na.area += 0.25 * h * h;
            na.n = Vec3{na.n.x + nrm.x, na.n.y + nrm.y, na.n.z + nrm.z};
          }
        }
      }
      for (const auto& [n, na] : nodes) {
        const double len = std::sqrt(na.n.x * na.n.x + na.n.y * na.n.y + na.n.z * na.n.z);
        if (!(len > 0.0)) continue;
        const Vec3 nrm{na.n.x / len, na.n.y / len, na.n.z / len};
        const double l1 = std::fabs(nrm.x) + std::fabs(nrm.y) + std::fabs(nrm.z);
        const double k_node = kBearingSteelMpa / kBearingLengthMm * na.area / l1;
        DirichletBC b;
        b.node = n;
        b.spring = k_node;
        b.spring_tangent = kBearingTangentFraction * k_node;
        b.normal = nrm;
        bcs.push_back(b);
        ++n_springs;
      }
    }
    std::printf("[loadcase] anchors: bearing, %zu springs on %zu anchors (steel 200 GPa "
                "through 1 mm, compression-only, frictionless)\n",
                n_springs, anchor_voxels.size());
  } else if (face_load_mode() == FaceLoadMode::FaceSpring && !scenarios) {
    // TO rebuild stage 1, "face_spring": each anchor node is held by a spring in
    // proportion to the drawn area it stands for (the bearing stiffness per mm^2,
    // the same in every direction, never letting go), so the held area is the
    // face's own whatever the grid alignment. Scenario jobs keep the clamp below.
    std::size_t n_springs = 0;
    for (const MinimizePlasticOptions::AnchorVoxels& a : anchor_voxels) {
      const std::vector<FacePiece> pieces =
          a.face_id >= 0
              ? face_pieces(model, {a.face_id}, 0.5 * grid.spacing)
              : region_pieces(model, region_or_throw(a.region_id, "load case anchor"),
                              0.5 * grid.spacing);
      const std::vector<DirichletBC> springs = face_spring_bcs(
          face_node_areas(grid, pieces), lc.bearing_stiffness_mpa_per_mm);
      n_springs += springs.size();
      bcs.insert(bcs.end(), springs.begin(), springs.end());
    }
    any_fixture = n_springs > 0;
    std::printf("[loadcase] anchors: held by area springs, %zu nodes on %zu anchors\n",
                n_springs, anchor_voxels.size());
    if (!anchor_voxels.empty() && n_springs == 0)  // TO stage 5, section 7
      refuse_anchors_hold_nothing(anchor_voxels, grid.spacing);
  } else if (face_load_mode() == FaceLoadMode::Face && !scenarios) {
    // TO rebuild stage 1, "face": a glued anchor holds the nodes of the DRAWN face
    // (every node that stands for at least a fifth of a cell-face of it), not all
    // eight corners of every voxel the face lies on, which is a clamp one voxel
    // thick (LatticeReview's catch, 2026-11-25: the job path still did that).
    // Scenario jobs build their own anchors further down, by the same rule.
    std::size_t n_held = 0;
    for (const MinimizePlasticOptions::AnchorVoxels& a : anchor_voxels) {
      const std::vector<FacePiece> pieces =
          a.face_id >= 0
              ? face_pieces(model, {a.face_id}, 0.5 * grid.spacing)
              : region_pieces(model, region_or_throw(a.region_id, "load case anchor"),
                              0.5 * grid.spacing);
      for (const DirichletBC& b : face_clamp_bcs(grid, face_node_areas(grid, pieces)))
        if (b.component == 0) {
          clamp_node(b.node);
          ++n_held;
        }
    }
    any_fixture = n_held > 0;
    std::printf("[loadcase] anchors: the drawn faces' own nodes, %zu held on %zu anchors\n",
                n_held, anchor_voxels.size());
    if (!anchor_voxels.empty() && n_held == 0)  // TO stage 5, section 7
      refuse_anchors_hold_nothing(anchor_voxels, grid.spacing);
  } else {
    for (int k = 0; k < grid.nz; ++k)
      for (int j = 0; j < grid.ny; ++j)
        for (int i = 0; i < grid.nx; ++i)
          if (grid.tag(i, j, k) == VoxelTag::Fixture) {
            any_fixture = true;
            for (int dk = 0; dk <= 1; ++dk)
              for (int dj = 0; dj <= 1; ++dj)
                for (int di = 0; di <= 1; ++di)
                  clamp_node(fea_node_index(grid, i + di, j + dj, k + dk));
          }
  }
  if (!any_fixture) {
    // No anchors declared: fall back to clamping the min-x boundary so the
    // system is well-posed (mirrors the self-weight path).
    for (int k = 0; k < grid.nz; ++k)
      for (int j = 0; j < grid.ny; ++j)
        if (grid.solid(0, j, k)) grid.set_tag(0, j, k, VoxelTag::Fixture);
    for (int c = 0; c <= grid.nz; ++c)
      for (int b = 0; b <= grid.ny; ++b)
        clamp_node(fea_node_index(grid, 0, b, c));
  }

  // Build direction (orientation for the interlayer margin); default +Z.
  Vec3 build_dir = lc.build_dir;
  if (!(std::fabs(build_dir.x) + std::fabs(build_dir.y) +
            std::fabs(build_dir.z) >
        0.0))
    build_dir = Vec3{0.0, 0.0, 1.0};

  MinimizePlasticOptions& opts = setup.options;
  // Shared production solver config (matrix-free multigrid + Galerkin cache +
  // physical min-feature + projection): the SAME call the app makes.
  configure_production_options(opts);
  // THE USER'S SAFETY MARGIN (job loads.safety_margin, >= 1.5): the margin every design
  // must reach. Not stated: the production default (1.5), byte for byte.
  if (lc.safety_margin > 0.0) opts.margin_stop = lc.safety_margin;
  opts.anchor_voxels = std::move(anchor_voxels);  // item 47: names, receipt only
  opts.external_loads = external;  // the user's load case; empty => self-weight

  // Warm-start production flip — LOAD-CASE MODE ONLY (handoff 114; evidence:
  // handoff 113's ~64-scale warm-gate table). With inheritance on, each ladder
  // rung seeds from its predecessor's converged design instead of uniform grey.
  // 113 measured this on both modes at production scale:
  //   * LOAD-CASE: ~20% fewer iters, terminal |Δρ|=0.0227, margins comparable
  //     (warmA 15.03 vs cold 15.31) — a small, measured design change the
  //     maintainer signs off on. ADOPTED here.
  //   * SELF-WEIGHT: the SAME ~20% savings but |Δρ|=0.284 — a materially
  //     different optimum (086: a non-convex MMA lands on another valid
  //     plateau). Explicitly NOT flipped; self-weight stays COLD and its output
  //     is byte-identical to today. Revisitable by a future measured decision.
  // The gate is "does this run actually carry external loads?" — i.e. the run IS
  // the load-case mode. `external` empty => self-weight, so a builder-driven
  // self-weight run (no load groups declared) is covered by the same predicate
  // and keeps the cold start. This is the ONE conditional the flip needs; the
  // app (TopOptBridge) and topopt-cli both build load cases through here, so both
  // inherit it with no per-front-end wiring. Their direct self-weight paths call
  // configure_production_options() without the builder and never see it (cold).
  opts.warm_start_inherit = !external.empty();
  log_warm_start_config(opts.warm_start_inherit, external.empty());
  // Diagnosis (3D-block fragmentation): the silent-self-weight-fall-through
  // guard, relocated here from bridge.cpp during the PR-119 reconcile — this is
  // the ONE builder both the app and topopt-cli call, so both front-ends get it.
  // When the user declared load groups but every group was zero-force / tagged
  // no voxels / was lost upstream, `external` is empty and the run would
  // silently optimize under self-weight — stripping the unfrozen tab and
  // fragmenting the design. Surface it as a clear error instead. A load case
  // with NO groups declared keeps self-weight as a legitimate mode.
  opts.require_external_loads = !lc.load_groups.empty();
  // The service gravity a load case implies: opposite the declared build
  // direction. (Historically this was the ONLY plumbing — the build direction
  // round-tripped through gravity and every certification path inferred it back
  // out, which is the conflation handoff 2026-08-01-build-direction-separation
  // measured. Kept exactly as-is so self-weight inside a load case is unchanged.)
  opts.gravity_direction = Vec3{-build_dir.x, -build_dir.y, -build_dir.z};
  // ...and, since a load case DID declare a plate orientation, carry it as the
  // build direction DIRECTLY rather than making resolve_build_direction infer it
  // back from gravity. Numerically identical (the round trip is exact — that is
  // why this stays byte-identical), but honest: this run's orientation is a
  // stated input, not a guess, and the receipt can say so. Only a DECLARED
  // direction is forwarded; lc.build_dir == (0,0,0) means "not declared" (the
  // +Z default above), which is left for the documented gravity fallback.
  if (std::fabs(lc.build_dir.x) + std::fabs(lc.build_dir.y) +
          std::fabs(lc.build_dir.z) >
      0.0)
    opts.build_direction = build_dir;
  // ...and a DECLARED plate normal overrides that: this is the front-end saying
  // the two questions have different answers for this part. Zero declares
  // nothing and leaves the line above (or the gravity fallback) in charge.
  if (std::fabs(lc.plate_dir.x) + std::fabs(lc.plate_dir.y) +
          std::fabs(lc.plate_dir.z) >
      0.0)
    opts.build_direction = lc.plate_dir;
  opts.build_orientation_report = lc.build_orientation_report;
  opts.gravity = 9810.0 * 1e-9;  // self-weight magnitude, used only if external empty
  // ── THE TWO LADDERS (task 2026-08-03-growth-ladder) ───────────────────────
  // ONE line each, and they are the only two things this checkbox now means:
  //
  //   minimize_plastic ON  — REDUCE: walk [0.68, 0.52, 0.38, 0.26] of the part's
  //       volume and recommend the LIGHTEST variant that still clears the margin.
  //   minimize_plastic OFF — GROW: walk [1.55, 1.25, 1.10] of the part's volume
  //       and recommend the SMALLEST ADDITION that clears the margin.
  //
  // OFF used to be `{0.9}` — one conservative variant, no search, and the code's
  // own comment said so. That answered a question nobody asked: a user who unticks
  // "minimize plastic" is not asking for 90% of their part, they are saying "you
  // may grow MORE plastic to reach the strength I want — as little as possible".
  // The growth ladder is that, and it is the SAME walk in the SAME direction, so
  // "recommend the last accepted rung" already means "the smallest addition that
  // passes" (see production.hpp for the rung derivation and minimize_plastic.cpp
  // for the growth rules). The ON path is untouched, to the byte.
  const bool growth = !lc.minimize_plastic;
  opts.volume_fraction_ladder =
      growth ? production_growth_ladder() : production_reduction_ladder();
  setup.growth_ladder = growth;

  // M7.anchor-integrity (FIX 1): freeze an N-voxel structural PAD behind every
  // anchor and (retained) load face, not just the 1-voxel BC skin tag_step_face
  // produces, so the boss is tied into the body and the optimizer routes load
  // through it (diagnosis 064). Built on BOTH the no-box and design-box path
  // (handoff 082: the whole-domain box default makes the import removable, so the
  // pad is needed there too). Only the reduction-ladder path pads; the single
  // conservative variant is left untouched.
  //
  // Handoff 124 — Face protections share this ONE PART-grid FrozenSolid overlay:
  // both the anchor/load pad and a protected face's preserved skin are keep-in
  // (FrozenSolid) regions mask_step_face writes, and minimize_plastic merges the
  // overlay into the effective mask (design-box path) or uses it directly (no-box).
  // A Face protection is the user's explicit request and is honored in BOTH modes.
  //
  // Since this task the PAD is built in both modes too, so `want_pad` is in fact
  // always true and the overlay is always built. It is kept as an expression, not
  // folded to a constant, because it NAMES the decision (kGrowthPathAnchorPad) and
  // is where a future reversal would land. The ON path is unaffected either way —
  // it already padded unconditionally.
  //
  // ── THE PAD ON THE GROWTH PATH — DECIDED, AND MEASURED (task
  // 2026-08-03-growth-ladder). The pad used to be `lc.minimize_plastic` exactly,
  // on the reasoning that "the {0.9} conservative variant keeps material anyway".
  // That reasoning was a hidden side effect of a checkbox that reads as an
  // OBJECTIVE toggle, and it was at its weakest precisely here: a growth run is by
  // definition a run whose structure is UNDER-strength, the anchors most of all,
  // and "0.9 of the part keeps material anyway" says nothing about 1.55 of a part
  // inside a design box several times its volume — where the optimizer is free to
  // spend its budget in the box and carve the boss it grew away from.
  //
  // It is not argued here, it is MEASURED: the same growth ladder was run with the
  // pad and without, and the difference is in
  // evidence/2026-08-03-growth-ladder/pad_on_off.txt (and §"G5" of the handoff).
  // kGrowthPathAnchorPad records the decision that measurement produced, so the
  // pad's coupling to the mode is now an explicit, priced choice with a name —
  // never again an inherited side effect.
  const bool want_pad = lc.minimize_plastic || (growth && kGrowthPathAnchorPad);
  setup.growth_anchor_pad = growth && want_pad;
  log_ladder_mode(growth, opts.volume_fraction_ladder, want_pad);
  const bool want_protect = !lc.face_protection_face_ids.empty() ||
                            !lc.face_protection_region_ids.empty();
  if (want_pad || want_protect || !lc.keep_regions.empty()) {
    DesignMask pad = make_active_mask(grid);
    // CORE LIST item 40 — WHAT FROZE THE PART, each voxel once (pipeline.hpp
    // frozen_mask_sources). A source is credited only with the voxels that neither
    // the Load/Fixture skin (the driver's own first source) nor an earlier source
    // froze, so the sources add up. Receipt only: the mask is unchanged.
    auto bc_skin = [&](std::size_t idx) {
      return grid.tags[idx] == VoxelTag::Load || grid.tags[idx] == VoxelTag::Fixture;
    };
    if (want_pad) {
      // The pad's depth on the face path: a fixed number of mm, or the automatic
      // rule (pad_depth_for). Unused on the voxel path, which pads by layers.
      const bool by_face = face_load_mode() != FaceLoadMode::Voxel;
      if (lc.pad_mm >= 0.0) {
        const char* env = std::getenv("TOPOPT_PAD_MM");
        if (env != nullptr && *env != '\0')
          std::fprintf(stderr,
                       "[loadcase] pad: the job's typed pad %.2f mm is used; TOPOPT_PAD_MM=%s "
                       "is ignored\n", lc.pad_mm, env);
      }
      auto face_pad = [&](int fid) {
        if (!by_face) return face_pad_depth_mm(lc.pad_mm);
        PadReceipt rc;
        rc.face_id = fid;
        const double d = pad_depth_for(grid, face_pieces(model, {fid}, 0.5 * grid.spacing),
                                       lc.wall_line_width_mm, lc.pad_mm, &rc);
        opts.pad_receipts.push_back(rc);
        return d;
      };
      auto region_pad = [&](const ResolvedFaceRegion& r) {
        if (!by_face) return face_pad_depth_mm(lc.pad_mm);
        PadReceipt rc;
        rc.region_id = r.id;
        const double d = pad_depth_for(grid, region_pieces(model, r, 0.5 * grid.spacing),
                                       lc.wall_line_width_mm, lc.pad_mm, &rc);
        opts.pad_receipts.push_back(rc);
        return d;
      };
      for (int fid : lc.anchor_face_ids) {
        const double d = face_pad(fid);
        mask_face_m(grid, model, fid, MaskValue::FrozenSolid,
                    kProductionAnchorPadDepthVoxels, d, pad);
        note_frozen_face(model, fid, d, opts.frozen_sets);
      }
      for (int fid : retained_load_faces) {
        const double d = face_pad(fid);
        mask_face_m(grid, model, fid, MaskValue::FrozenSolid,
                    kProductionAnchorPadDepthVoxels, d, pad);
        note_frozen_face(model, fid, d, opts.frozen_sets);
      }
      // A retained load REGION gets the same structural pad a retained load
      // face gets. The pad is what ties a boundary condition into the body; a
      // load applied to a union or to one sector of a grid split needs it for
      // exactly the same reason (diagnosis 064).
      for (int rid : retained_load_regions) {
        const ResolvedFaceRegion& reg = region_or_throw(rid, "retained load");
        const double d = region_pad(reg);
        mask_region_m(grid, model, reg, MaskValue::FrozenSolid,
                      kProductionAnchorPadDepthVoxels, d, pad);
        note_frozen_region(reg, d, opts.frozen_sets);
      }
      // COUNT THE PAD SEPARATELY (task 2026-08-12 §1f). Everything frozen so far
      // is the pad and only the pad — the protections below run after this.
      std::size_t pad_voxels = 0;
      long long pad_beyond_skin = 0;
      for (std::size_t idx = 0; idx < pad.size(); ++idx)
        if (pad[idx] == MaskValue::FrozenSolid) {
          ++pad_voxels;
          if (!bc_skin(idx)) ++pad_beyond_skin;
        }
      opts.frozen_mask_sources.push_back({"anchor_pad", -1, -1, pad_beyond_skin});
      setup.anchor_pad_report = {
          true, kProductionAnchorPadDepthVoxels,
          lc.anchor_face_ids.size() + lc.anchor_region_ids.size(),
          retained_load_faces.size() + retained_load_regions.size(), pad_voxels};
      log_anchor_pad(kProductionAnchorPadDepthVoxels,
                     lc.anchor_face_ids.size() + lc.anchor_region_ids.size(),
                     retained_load_faces.size() + retained_load_regions.size(),
                     pad_voxels);
    }
    if (want_protect) {
      // ★ THE DEPTH IS PER FACE (task 2026-08-12 §0a). A face the user marked
      // protect AND lattice is ONE slab: the depth he dragged the primitive to
      // governs both, and `face_protection_depths_mm[i]` carries it. Absent (or
      // <= 0) falls back to the global depth — the pre-task behaviour, unchanged.
      // Each depth → voxel layers on THIS run's grid, floored at 1 so a protection
      // always freezes a real skin. mask_step_face walks part-SOLID layers, so
      // this NEVER frees void — it only pins existing part material.
      setup.face_protection_reports.reserve(
          lc.face_protection_face_ids.size() +
          lc.face_protection_region_ids.size());
      for (std::size_t pi = 0; pi < lc.face_protection_face_ids.size(); ++pi) {
        const int fid = lc.face_protection_face_ids[pi];
        if (fid < 0 || fid >= model.face_count) continue;
        const double requested_mm = lc.face_protection_depth_for(pi);
        const int depth_vox =
            region_depth_layers(requested_mm, grid.spacing);
        // What `depth_vox` LAYERS actually reach, by mask_step_face's own rule
        // (a voxel is in iff its centre is within (depth - 0.5) spacings).
        const bool by_mm = face_load_mode() != FaceLoadMode::Voxel;
        const double effective_mm = by_mm ? requested_mm : depth_vox * grid.spacing;
        // Freeze this face's skin into a PER-FACE mask so the report counts THIS
        // face's frozen voxels (not ones an anchor pad or an earlier protection
        // already froze — both are the same FrozenSolid value). Freeze once more a
        // layer deeper: an equal count means the face's own solid was fully
        // consumed at `depth_vox` (thinner than / equal to the requested depth) —
        // the honest "freezes what exists and SAYS so" signal, no silent over-claim.
        DesignMask one = make_active_mask(grid);
        const std::size_t frozen = mask_face_m(
            grid, model, fid, MaskValue::FrozenSolid, depth_vox, requested_mm, one);
        DesignMask deeper = make_active_mask(grid);
        const std::size_t frozen_deeper = mask_face_m(
            grid, model, fid, MaskValue::FrozenSolid, depth_vox + 1,
            requested_mm + grid.spacing, deeper);
        long long first_frozen_here = 0;  // item 40: credited to this face alone
        for (std::size_t idx = 0; idx < pad.size(); ++idx)
          if (one[idx] == MaskValue::FrozenSolid) {
            if (pad[idx] != MaskValue::FrozenSolid && !bc_skin(idx))
              ++first_frozen_here;
            pad[idx] = MaskValue::FrozenSolid;
          }
        opts.frozen_mask_sources.push_back(
            {"face_protection", fid, -1, first_frozen_here});
        note_frozen_face(model, fid, requested_mm, opts.frozen_sets);
        const bool thin = frozen_deeper == frozen;
        setup.face_protection_reports.push_back(
            {fid, -1, frozen, depth_vox, thin, requested_mm, effective_mm});
        log_face_protection(fid, frozen, depth_vox, thin, requested_mm,
                            effective_mm);
      }
      // ★ PROTECTIONS DECLARED ON A REGION (task 2026-08-14-face-regions).
      // Identical arithmetic, identical honesty: the same per-region mask, the
      // same deeper-by-one probe for the thinner-than-depth signal, the same
      // requested/effective pair. What changes is only WHAT is selected — and
      // that fifty sectors of a grid split can each carry their own depth,
      // which is what makes a grid split a hand-authored grading mechanism.
      for (std::size_t pi = 0; pi < lc.face_protection_region_ids.size(); ++pi) {
        const int rid = lc.face_protection_region_ids[pi];
        const ResolvedFaceRegion& reg =
            region_or_throw(rid, "face protection");
        const double requested_mm = lc.face_protection_region_depth_for(pi);
        const int depth_vox =
            region_depth_layers(requested_mm, grid.spacing);
        const bool by_mm = face_load_mode() != FaceLoadMode::Voxel;
        const double effective_mm = by_mm ? requested_mm : depth_vox * grid.spacing;
        DesignMask one = make_active_mask(grid);
        const std::size_t frozen = mask_region_m(
            grid, model, reg, MaskValue::FrozenSolid, depth_vox, requested_mm, one);
        DesignMask deeper = make_active_mask(grid);
        const std::size_t frozen_deeper = mask_region_m(
            grid, model, reg, MaskValue::FrozenSolid, depth_vox + 1,
            requested_mm + grid.spacing, deeper);
        long long first_frozen_here = 0;  // item 40: credited to this region alone
        for (std::size_t idx = 0; idx < pad.size(); ++idx)
          if (one[idx] == MaskValue::FrozenSolid) {
            if (pad[idx] != MaskValue::FrozenSolid && !bc_skin(idx))
              ++first_frozen_here;
            pad[idx] = MaskValue::FrozenSolid;
          }
        opts.frozen_mask_sources.push_back(
            {"face_protection", -1, rid, first_frozen_here});
        note_frozen_region(reg, requested_mm, opts.frozen_sets);
        const bool thin = frozen_deeper == frozen;
        setup.face_protection_reports.push_back(
            {-1, rid, frozen, depth_vox, thin, requested_mm, effective_mm});
        log_face_protection(-1, frozen, depth_vox, thin, requested_mm,
                            effective_mm, rid);
      }
    }
    // CORE LIST item KEEP: the part's own material inside each keep region is frozen
    // solid, so the optimizer can neither cut it up nor dig into it; the export then
    // carries the part's exact geometry there (run_job, Manifold).
    for (std::size_t ki = 0; ki < lc.keep_regions.size(); ++ki) {
      long long first_frozen_here = 0;
      for (int k = 0; k < grid.nz; ++k)
        for (int j = 0; j < grid.ny; ++j)
          for (int i = 0; i < grid.nx; ++i) {
            if (!grid.solid(i, j, k)) continue;
            if (!lc.keep_regions[ki].contains(grid.voxel_center(i, j, k))) continue;
            const std::size_t idx = grid.index(i, j, k);
            if (pad[idx] != MaskValue::FrozenSolid && !bc_skin(idx)) ++first_frozen_here;
            pad[idx] = MaskValue::FrozenSolid;
          }
      opts.frozen_mask_sources.push_back(
          {"keep", -1, static_cast<int>(ki), first_frozen_here});
    }
    opts.design_mask = std::move(pad);
    opts.keep_regions = lc.keep_regions;  // release 29 (C, D, E): read only, see pipeline.hpp
  }

  // Design-domain expansion: grow material into the box beyond the frozen import
  // (dom-core expand_design_domain). Model space matches the voxel/mesh frame.
  // Unset → byte-identical to the no-box path.
  if (lc.has_design_box) {
    opts.design_box = lc.design_box;
    opts.keep_out_boxes = lc.keep_out_boxes;
  } else if (growth) {
    // ── GROWTH NEEDS SOMEWHERE TO GO, AND WE SAY SO (task
    // 2026-08-03-growth-ladder). A growth ladder with no design box can only
    // REDISTRIBUTE the part's own material: the ladder target would degenerate to
    // simp's fraction of the part itself, the run would print at most the part,
    // and the receipt would announce growth that never happened. minimize_plastic
    // refuses that outright.
    //
    // The front-ends must not simply inherit the refusal, though: unticking a
    // checkbox is not a promise to also draw a box, and a user who never opened
    // the design-box tool would meet a hard error where the feature is supposed to
    // help. So a MINIMAL box is derived here — the part's own bounding box
    // inflated by the smallest whole number of voxels that can hold the TOP rung's
    // ask with routing headroom (production.hpp, minimal_growth_design_box) — and
    // the derivation is RECORDED on the setup and logged. Auto-derived is a
    // reportable fact, never a silent one: the receipt says the box was derived
    // and states its extents, so nobody mistakes it for a box they drew.
    setup.growth_box_auto_derived = true;
    setup.growth_box = minimal_growth_design_box(
        grid, opts.volume_fraction_ladder.front(), kGrowthBoxHeadroom);
    opts.design_box = setup.growth_box;
    log_growth_box(setup.growth_box, grid.spacing);
  }

  // Infill override: only forward an actual override (>= 0); a negative value
  // leaves the core default (100 = solid, knockdown 1.0) untouched.
  if (lc.infill_percent >= 0.0) opts.infill_percent = lc.infill_percent;

  // Width-aware knockdown slicer metadata (handoff 2026-07-26-width-aware-knockdown):
  // forward the wall geometry so the accept gate can size the solid wall ring when
  // armed. wall_loops always carries (0 = none); a negative line width leaves the
  // core default. The width-aware gate itself is armed by configure_production_options
  // (kProductionWidthAwareKnockdown), not here — this only supplies its inputs.
  opts.wall_loops = lc.wall_loops;
  if (lc.wall_line_width_mm > 0.0) opts.wall_line_width_mm = lc.wall_line_width_mm;
  // Only forward a real outer-width override (> 0); a negative value leaves the
  // MinimizePlasticOptions default (< 0 → mirror inner), so a caller that supplies one
  // line width still sizes the ring at loops·inner, byte-identical to before.
  if (lc.wall_line_width_outer_mm > 0.0)
    opts.wall_line_width_outer_mm = lc.wall_line_width_outer_mm;

  // The grid the run will actually solve on (the expanded domain when a design
  // box is set), computed WITHOUT running the solve — the SAME expand_design_domain
  // the driver runs, so the two never disagree. Needed up front to index a
  // progressive-variant stream a front-end registers before minimize_plastic
  // returns.
  // CORE LIST item 50 — "Redesign to strengthen" rebuilds inside the box from what
  // is frozen, and its fractions are of that domain (pipeline.hpp).
  // CORE LIST item 42, option B — production keeps a part that was one piece as
  // drawn in one piece (bridged, and said so).
  opts.bridge_pieces = true;
  if (lc.strengthen) {
    opts.domain_box_only = true;
    opts.volume_basis_domain = true;
  }
  setup.solved_grid = minimize_plastic_solved_grid(grid, opts);

  // Handoff 100 — rasterize the declared "Keep clear" clearances onto the SOLVED
  // grid as a FrozenVoid overlay (mask_clearance_region), which minimize_plastic
  // ORs into the effective mask (FrozenSolid/part wins). The part sits inside the
  // solved grid at a whole-voxel offset — 0 on the no-box path (solved == part),
  // (part.origin − solved.origin)/spacing on the design-box path (only the high
  // side of the expanded grid grows, so this offset is exact; see voxel.hpp). The
  // rasterizer's precedence guard needs that offset to protect part material. No
  // clearance → the overlay stays empty and the run is byte-identical.
  // PROTECT keeps its reach clear too (ruling 2026-10-27 03:57): the keep regions' air
  // joins the overlay (build_clearance_overlay). A run that could grow none there (no
  // design box: every reduction run) leaves the overlay empty, as before.
  if (!lc.clearances.empty() || !lc.keep_regions.empty()) {
    long long keep_air = 0;
    // ★ E4 (j): a cut piece's faces and cuts, from THIS load case's region layer
    // when the caller did not fill them (run_job does, for the pre-flight's copy).
    std::vector<ProductionLoadCase::Clearance> clearances = lc.clearances;
    for (ProductionLoadCase::Clearance& c : clearances)
      if (c.region_id >= 0 && c.region_faces.empty())
        resolve_clearance_region(c, region_or_throw(c.region_id, "A Keep clear"), model);
    DesignMask overlay =
        build_clearance_overlay(model, grid, setup.solved_grid, clearances,
                                -1, &setup.clearance_reports, lc.keep_regions, &keep_air);
    if (!lc.clearances.empty() || keep_air > 0) opts.clearance_void = std::move(overlay);
    for (const ProductionRunSetup::ClearanceReport& r : setup.clearance_reports)
      log_clearance(r.face_id, r.region_id, r.kind, r.voxels_frozen, r.in_grid);
    if (keep_air > 0 && loadcase_sink())
      loadcase_sink()("[loadcase] protect: " + std::to_string(keep_air) +
                      " voxels kept clear (inside protected holes and in front of "
                      "protected faces, " + std::to_string(lc.keep_regions.size()) +
                      " keep regions)");
  }

  // LOAD SCENARIOS — each scenario's own supports and loads (part grid). An anchor ON
  // in it is clamped as today (a region anchor is ON in every scenario unless the job
  // names each scenario's region anchors: then exactly where named); an anchor OFF in
  // it is NOT removed but held by weak non-contact springs,
  // isotropic, sized by minimize_plastic (kScenarioWeakSpringRel of the part's own
  // element stiffness: only the driver knows the material), so the solve is never
  // singular and the push on that piece must travel through the part. Every load group
  // gets its own traction, as one load case's do.
  if (scenarios) {
    if (lc_in.anchor_bearing)
      throw std::invalid_argument("Load scenarios can't be combined with bolt bearings yet");
    const double k_weak = 1.0;  // a placeholder: minimize_plastic sizes it
    VoxelGrid no_load = grid;
    for (VoxelTag& t : no_load.tags)
      if (t == VoxelTag::Load) t = VoxelTag::Interior;
    auto corners = [&](std::size_t v, auto&& visit) {
      const int i = static_cast<int>(v % static_cast<std::size_t>(grid.nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(grid.nx)) %
                                     static_cast<std::size_t>(grid.ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(grid.nx) *
                                          static_cast<std::size_t>(grid.ny)));
      for (int c = 0; c < 8; ++c)
        visit(fea_node_index(grid, i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1)));
    };
    // The nodes one anchor holds. Today: all eight corners of each of its Fixture
    // voxels. TO rebuild stage 1 (switch on): the nodes of the drawn face itself,
    // the same rule a single load case's glued anchor follows, so a scenario job
    // and a plain job hold the same nodes for the same face.
    auto anchor_nodes = [&](const MinimizePlasticOptions::AnchorVoxels& a) {
      std::vector<int> out;
      if (face_load_mode() != FaceLoadMode::Voxel) {
        const std::vector<FacePiece> pieces =
            a.face_id >= 0
                ? face_pieces(model, {a.face_id}, 0.5 * grid.spacing)
                : region_pieces(model, region_or_throw(a.region_id, "load scenario anchor"),
                                0.5 * grid.spacing);
        for (const DirichletBC& b : face_clamp_bcs(grid, face_node_areas(grid, pieces)))
          if (b.component == 0) out.push_back(b.node);
        return out;
      }
      for (const std::size_t v : a.part_voxels)
        if (grid.tags[v] == VoxelTag::Fixture) corners(v, [&](int n) { out.push_back(n); });
      return out;
    };
    opts.scenarios.clear();
    {  // the lightest scenario (his decision, 2026-10-28): the same line as the job's
      std::vector<std::pair<std::string, double>> sizes;
      for (const ProductionLoadCase::Scenario& sc : lc_in.scenarios) {
        double n = 0.0;
        for (const ProductionLoadCase::LoadGroup& g : sc.groups)
          n += std::sqrt(g.force.x * g.force.x + g.force.y * g.force.y + g.force.z * g.force.z);
        sizes.push_back({sc.name, n});
      }
      const std::string light = scenario_too_light_reason(sizes);
      if (!light.empty()) throw std::invalid_argument(light);
    }
    for (const ProductionLoadCase::Scenario& sc : lc_in.scenarios) {
      for (const int f : sc.anchor_face_ids)
        validate_face_id(f, model, "load scenario \"" + sc.name + "\" anchor");
      SimpScenario s;
      s.name = sc.name;
      std::set<int> held, weak;
      auto on_here = [&](const MinimizePlasticOptions::AnchorVoxels& a) {
        if (a.face_id >= 0)
          return std::find(sc.anchor_face_ids.begin(), sc.anchor_face_ids.end(), a.face_id) !=
                 sc.anchor_face_ids.end();
        return !sc.region_anchors_named ||
               std::find(sc.anchor_region_ids.begin(), sc.anchor_region_ids.end(),
                         a.region_id) != sc.anchor_region_ids.end();
      };
      for (const MinimizePlasticOptions::AnchorVoxels& a : opts.anchor_voxels) {
        if (!on_here(a)) continue;
        for (const int n : anchor_nodes(a))
          if (held.insert(n).second)
            for (int c = 0; c < 3; ++c) s.bcs.push_back({n, c, 0.0});
      }
      if (held.empty())
        throw std::invalid_argument("Scenario \u201C" + sc.name +
                                    "\u201D has no anchor switched on");
      for (const MinimizePlasticOptions::AnchorVoxels& a : opts.anchor_voxels) {
        if (on_here(a)) continue;
        for (const int n : anchor_nodes(a)) {
          if (held.count(n) || !weak.insert(n).second) continue;
          DirichletBC b;
          b.node = n;
          b.spring = k_weak;
          b.spring_tangent = k_weak;
          b.normal = Vec3{1.0, 0.0, 0.0};
          b.contact = false;
          s.bcs.push_back(b);
        }
      }
      for (const ProductionLoadCase::LoadGroup& g : sc.groups) {
        if (!(std::fabs(g.force.x) + std::fabs(g.force.y) + std::fabs(g.force.z) > 0.0))
          continue;
        VoxelGrid gg = no_load;
        for (const int fid : g.face_ids) {
          validate_face_id(fid, model, "load scenario \"" + sc.name + "\" group");
          tag_face_m(gg, model, fid, VoxelTag::Load);
        }
        for (const int rid : g.region_ids)
          tag_region_m(gg, model, region_or_throw(rid, "load scenario group"),
                          VoxelTag::Load);
        if (count_tagged(gg, VoxelTag::Load) == 0) continue;
        const std::vector<NodalLoad> tl =
            group_loads(gg, g.face_ids, g.region_ids, g.force, "load scenario group", &g);
        s.loads.insert(s.loads.end(), tl.begin(), tl.end());
      }
      if (s.loads.empty())
        throw std::invalid_argument("Scenario \u201C" + sc.name +
                                    "\u201D has no load: its load faces are too small for "
                                    "this resolution");
      std::printf("[loadcase] load scenario \"%s\": %zu clamped nodes, %zu weak-spring "
                  "nodes (anchors OFF), %zu load entries\n",
                  sc.name.c_str(), held.size(), weak.size(), s.loads.size());
      opts.scenarios.push_back(std::move(s));
    }
    // The mirror: older readers (and the coarse warm-start seed) see scenario 1.
    setup.bcs = opts.scenarios.front().bcs;
    opts.external_loads = opts.scenarios.front().loads;
  }

  return setup;
}

void resolve_clearance_region(ProductionLoadCase::Clearance& c,
                              const ResolvedFaceRegion& region, const StepModel& model) {
  c.region_faces = region.member_faces;
  c.region_clips = region_clearance_clips(region);
  (void)resolve_clearance_from_region(model, region, c.params);  // refuses an empty piece
}

DesignMask build_clearance_overlay(
    const StepModel& model, const VoxelGrid& part_grid,
    const VoxelGrid& solved_grid,
    const std::vector<ProductionLoadCase::Clearance>& clearances,
    int skip_index,
    std::vector<ProductionRunSetup::ClearanceReport>* reports,
    const std::vector<KeepRegion>& keeps, long long* keep_air_voxels) {
  // The part sits inside the solved grid at a whole-voxel offset — 0 on the
  // no-box path (solved == part), (part.origin − solved.origin)/spacing on the
  // design-box path (only the HIGH side of the expanded grid grows, so this
  // offset is exact; see voxel.hpp). The rasterizer's precedence guard needs
  // that offset to protect part material.
  const double s = solved_grid.spacing;
  const int oi =
      static_cast<int>(std::lround((part_grid.origin.x - solved_grid.origin.x) / s));
  const int oj =
      static_cast<int>(std::lround((part_grid.origin.y - solved_grid.origin.y) / s));
  const int ok =
      static_cast<int>(std::lround((part_grid.origin.z - solved_grid.origin.z) / s));
  DesignMask clearance(solved_grid.voxel_count(), MaskValue::Active);
  if (reports) reports->reserve(clearances.size());
  for (std::size_t ci = 0; ci < clearances.size(); ++ci) {
    if (static_cast<int>(ci) == skip_index) continue;  // the counterfactual
    const ProductionLoadCase::Clearance& c = clearances[ci];
    // ★ E4 (j): a cut piece is its member faces' Keep clears, clipped by its cuts --
    // one predicate each, the same rasterizer, one report row summed over them.
    if (c.region_id >= 0) {
      ClearanceRasterResult sum;
      for (const ClearanceGeometry& g :
           resolve_clearance_from_faces(model, c.region_faces, c.region_clips, c.params)) {
        const ClearanceRasterResult rr =
            rasterize_clearance(solved_grid, part_grid, oi, oj, ok, g, clearance);
        sum.voxels_frozen += rr.voxels_frozen;
        sum.region_in_grid = sum.region_in_grid || rr.region_in_grid;
      }
      if (reports)
        reports->push_back(
            {-1, c.region_id, c.params.kind, sum.voxels_frozen, sum.region_in_grid});
      continue;
    }
    // An AUTO primitive is derived from model.faces[face_id] (skipped, exactly
    // as before, when the id is out of range). A MANUAL primitive carries its
    // own geometry (no B-rep face). Both resolve to the SAME predicate and take
    // the SAME rasterizer, so the mask is identical for identical geometry
    // (handoff group-editing, BAR B2).
    ClearanceGeometry geom;
    if (c.manual) {
      geom = resolve_clearance_manual(c.manual_geom, c.params);
    } else {
      if (c.face_id < 0 || c.face_id >= model.face_count) continue;
      geom = resolve_clearance_from_face(model, c.face_id, c.params);
    }
    const ClearanceRasterResult rr =
        rasterize_clearance(solved_grid, part_grid, oi, oj, ok, geom, clearance);
    if (reports)
      reports->push_back(
          {c.face_id, -1, c.params.kind, rr.voxels_frozen, rr.region_in_grid});
  }
  // PROTECT = the exact CAD AND nothing grows within its reach (ruling 2026-10-27
  // 03:57). Every voxel the optimizer could fill (an element of the solved grid) whose
  // centre is inside a keep region and OUTSIDE the part (its voxelization, at the
  // offset above) is a Keep Clear: a protected hole's own air stays open, the band a
  // region reaches past a protected face stays empty. The export's plain cut then only
  // ever removes the voxel skin, so the file is the design that was certified. The
  // part's own voxels inside are frozen solid (KEEP), never voided.
  long long air = 0;
  for (const KeepRegion& kr : keeps) {
    auto first = [s](double v, double o, int n) {
      return std::clamp(static_cast<int>(std::floor((v - o) / s - 0.5)), 0, n - 1);
    };
    auto last = [s](double v, double o, int n) {
      return std::clamp(static_cast<int>(std::ceil((v - o) / s - 0.5)), 0, n - 1);
    };
    const VoxelGrid& g = solved_grid;
    for (int k = first(kr.min.z, g.origin.z, g.nz); k <= last(kr.max.z, g.origin.z, g.nz); ++k)
      for (int j = first(kr.min.y, g.origin.y, g.ny); j <= last(kr.max.y, g.origin.y, g.ny); ++j)
        for (int i = first(kr.min.x, g.origin.x, g.nx); i <= last(kr.max.x, g.origin.x, g.nx);
             ++i) {
          if (!g.solid(i, j, k)) continue;  // no element: nothing can grow there
          const int pi = i - oi, pj = j - oj, pk = k - ok;
          if (pi >= 0 && pj >= 0 && pk >= 0 && pi < part_grid.nx && pj < part_grid.ny &&
              pk < part_grid.nz && part_grid.solid(pi, pj, pk))
            continue;  // the part's own material
          if (!kr.contains(g.voxel_center(i, j, k))) continue;
          const std::size_t idx = g.index(i, j, k);
          if (clearance[idx] == MaskValue::FrozenVoid) continue;
          clearance[idx] = MaskValue::FrozenVoid;
          ++air;
        }
  }
  if (keep_air_voxels) *keep_air_voxels = air;
  return clearance;
}

// ---------------------------------------------------------------------------
// PRE-FLIGHT DIAGNOSIS (task 2026-08-03-preflight-feasibility-and-divergence,
// bar P2: "a refusal is actionable").
//
// The core check (pipeline.hpp preflight_load_path) answers YES / NO in
// milliseconds. This is everything a person needs to ACT on a NO, and every
// remedy it states has been MEASURED by re-running the same check on the
// modified job — never guessed (PR 276's verified-counterfactual rule).

namespace {

// One clearance's counterfactual: does the load path RECONNECT with this
// clearance removed, or with its axial clearance reduced?
struct ClearanceCounterfactual {
  int index = -1;
  bool removal_reconnects = false;
  // For a BOLT clearance whose removal reconnects: the largest whole millimetre
  // of axial_clearance_mm that still leaves the path connected (bisected on the
  // real rasterizer + the real belt), or -1 when even 0 mm does not reconnect
  // (the concentric margin alone severs it) / the kind has no such knob.
  double max_axial_clearance_mm = -1.0;
};

// Re-run the pre-flight with `clearances` overridden. Rebuilds ONLY the
// clearance overlay + the design-domain mask — no import, no voxelize, no solve
// — so each probe costs one rasterization and one flood fill.
PreflightLoadPath preflight_with_clearances(
    const StepModel& model, const VoxelGrid& part_grid,
    const SolvedDesignDomain& domain, const MinimizePlasticOptions& options,
    const std::vector<ProductionLoadCase::Clearance>& clearances,
    int skip_index, const std::vector<KeepRegion>& keeps) {
  MinimizePlasticOptions probe = options;
  probe.clearance_void = build_clearance_overlay(
      model, part_grid, domain.grid, clearances, skip_index, nullptr, keeps);
  return preflight_load_path(domain, probe);
}

// The largest whole-millimetre axial clearance on `ci` that keeps the path
// connected, by bisection over [0, requested]. Returns -1 when even 0 mm leaves
// it severed. Monotone by construction (a larger swept cylinder only ever
// forbids MORE voxels, so connectivity can only be lost as the value grows),
// which is what makes a bisection a valid search rather than a sample.
double max_connected_axial_clearance_mm(
    const StepModel& model, const VoxelGrid& part_grid,
    const SolvedDesignDomain& domain, const MinimizePlasticOptions& options,
    std::vector<ProductionLoadCase::Clearance> clearances, std::size_t ci,
    const std::vector<KeepRegion>& keeps) {
  const double requested = clearances[ci].params.axial_clearance_mm;
  auto connected_at = [&](double mm) {
    clearances[ci].params.axial_clearance_mm = mm;
    return preflight_with_clearances(model, part_grid, domain, options,
                                     clearances, -1, keeps)
        .walk.connected;
  };
  if (!connected_at(0.0)) return -1.0;
  double lo = 0.0, hi = std::max(1.0, std::ceil(requested));  // lo connects, hi does not
  while (hi - lo > 1.0) {
    const double mid = std::floor((lo + hi) / 2.0);
    if (connected_at(mid)) lo = mid; else hi = mid;
  }
  return lo;
}

// Compose the refusal. Names WHICH load groups lost their path, WHICH anchor
// faces were walked from, WHICH clearance is the verified cause, and — when the
// cause is a bolt clearance — the largest axial clearance that would work.
}  // namespace

std::string preflight_refusal_report(
    const StepModel& model, const VoxelGrid& part_grid,
    const SolvedDesignDomain& domain, const MinimizePlasticOptions& options,
    const ProductionLoadCase& lc, const PreflightLoadPath& pf,
    const std::vector<int>& anchor_face_ids) {
  std::vector<ClearanceCounterfactual> cfs_out;
  double probe_ms_out = 0.0;
  const LoadPathWalk& w = pf.walk;
  std::string m =
      "run: PRE-FLIGHT REFUSED this job before any solve — THE LOAD PATH IS "
      "SEVERED.\n";
  {
    char buf[640];
    std::snprintf(
        buf, sizeof(buf),
        "  %zu of %zu load-tagged voxels cannot be reached from any of the %zu "
        "anchor-tagged voxels, EVEN IF the optimizer filled every one of the "
        "%zu voxels it is allowed to fill (%zu voxels are forbidden: outside "
        "the design domain, or frozen void by a keep-clear / keep-out). No "
        "design this job can produce carries force from the load to the anchor, "
        "so no amount of solving will find one.\n",
        w.unreached_load_voxels, w.load_voxels, w.anchor_voxels,
        w.printed_voxels, pf.forbidden_voxels);
    m += buf;
  }
  // WHICH anchors, WHICH load groups. The grid tags do not carry the group, so
  // re-tag each group on a scratch grid (the identical tag_step_face call
  // build_production_loadcase makes) and intersect with the unreached set. This
  // runs ONLY on the refusal path.
  {
    m += "  anchor faces: [";
    for (std::size_t i = 0; i < anchor_face_ids.size(); ++i)
      m += (i ? ", " : "") + std::to_string(anchor_face_ids[i]);
    m += "]\n";
    // Recompute the reachable set once so each group can be tested against it.
    const DesignMask eff =
        effective_design_mask(domain.grid, design_domain_mask(domain, options));
    std::vector<double> allowed(domain.grid.voxel_count(), 0.0);
    for (std::size_t i = 0; i < eff.size(); ++i)
      if (eff[i] != MaskValue::FrozenVoid) allowed[i] = 1.0;
    for (std::size_t gi = 0; gi < lc.load_groups.size(); ++gi) {
      const ProductionLoadCase::LoadGroup& g = lc.load_groups[gi];
      // Tag ONLY this group on a copy of the part grid, then carry the tags onto
      // the solved grid at the domain offset, and walk. A group that keeps its
      // path while another loses it is exactly the fact a user needs.
      VoxelGrid probe_part = part_grid;
      for (std::size_t i = 0; i < probe_part.tags.size(); ++i)
        if (probe_part.tags[i] == VoxelTag::Load)
          probe_part.tags[i] = VoxelTag::Interior;
      bool ok_ids = true;
      for (const int fid : g.face_ids) {
        if (fid < 0 || fid >= model.face_count) { ok_ids = false; break; }
        tag_face_m(probe_part, model, fid, VoxelTag::Load);
      }
      if (!ok_ids) continue;
      VoxelGrid probe = domain.grid;
      for (std::size_t i = 0; i < probe.tags.size(); ++i)
        if (probe.tags[i] == VoxelTag::Load) probe.tags[i] = VoxelTag::Interior;
      for (int pk = 0; pk < part_grid.nz; ++pk)
        for (int pj = 0; pj < part_grid.ny; ++pj)
          for (int pi = 0; pi < part_grid.nx; ++pi)
            if (probe_part.tag(pi, pj, pk) == VoxelTag::Load)
              probe.set_tag(pi + domain.offset_i, pj + domain.offset_j,
                            pk + domain.offset_k, VoxelTag::Load);
      const LoadPathWalk gw = walk_load_path(probe, allowed, 0.5);
      char buf[320];
      std::snprintf(buf, sizeof(buf),
                    "  load group %zu (faces [", gi);
      std::string line = buf;
      for (std::size_t i = 0; i < g.face_ids.size(); ++i)
        line += (i ? ", " : "") + std::to_string(g.face_ids[i]);
      std::snprintf(buf, sizeof(buf),
                    "]): %zu of %zu of its load voxels unreachable — %s\n",
                    gw.unreached_load_voxels, gw.load_voxels,
                    gw.connected ? "this group STILL has a path"
                                 : "THIS GROUP HAS NO PATH");
      m += line + buf;
    }
  }

  // THE VERIFIED CAUSE. One re-check per declared clearance, with that
  // clearance omitted. A clearance whose removal RECONNECTS the path caused the
  // severance; anything else did not.
  const double t0 = steady_clock_ms();
  bool any_single = false;
  for (std::size_t ci = 0; ci < lc.clearances.size(); ++ci) {
    ClearanceCounterfactual cf;
    cf.index = static_cast<int>(ci);
    cf.removal_reconnects =
        preflight_with_clearances(model, part_grid, domain, options,
                                  lc.clearances, static_cast<int>(ci), lc.keep_regions)
            .walk.connected;
    if (cf.removal_reconnects &&
        lc.clearances[ci].params.kind == ClearanceKind::Bolt)
      cf.max_axial_clearance_mm = max_connected_axial_clearance_mm(
          model, part_grid, domain, options, lc.clearances, ci, lc.keep_regions);
    any_single = any_single || cf.removal_reconnects;
    cfs_out.push_back(cf);
  }
  for (const ClearanceCounterfactual& cf : cfs_out) {
    if (!cf.removal_reconnects) continue;
    const ProductionLoadCase::Clearance& c =
        lc.clearances[static_cast<std::size_t>(cf.index)];
    char buf[640];
    std::snprintf(
        buf, sizeof(buf),
        "  VERIFIED CAUSE: clearance #%d (%s, %s %d, concentric_margin %.4g "
        "mm, axial_clearance %.4g mm) — with THAT ONE clearance removed the "
        "load path RECONNECTS (re-checked on the real rasterizer, not "
        "inferred).\n",
        cf.index, c.params.kind == ClearanceKind::Bolt ? "bolt" : "face",
        c.region_id >= 0 ? "cut piece" : "face",  // ★ E4 (j)
        c.region_id >= 0 ? c.region_id : c.face_id, c.params.concentric_margin_mm,
        c.params.axial_clearance_mm);
    m += buf;
    if (c.params.kind == ClearanceKind::Bolt) {
      if (cf.max_axial_clearance_mm >= 0.0) {
        std::snprintf(
            buf, sizeof(buf),
            "  WHAT WOULD FIX IT: at this resolution the largest "
            "axial_clearance_mm on clearance #%d that still leaves a load path "
            "is %.0f mm (measured by bisecting the real check); you asked for "
            "%.4g mm. Reduce it to <= %.0f mm, or give the optimizer somewhere "
            "else to route through — widen the design_box on the axis the bore "
            "runs along, or move/enlarge the anchor faces so the path does not "
            "have to pass the bore.\n",
            cf.index, cf.max_axial_clearance_mm, c.params.axial_clearance_mm,
            cf.max_axial_clearance_mm);
      } else {
        std::snprintf(
            buf, sizeof(buf),
            "  WHAT WOULD FIX IT: NOT the axial clearance — clearance #%d "
            "severs the path even at axial_clearance_mm = 0 (measured), so the "
            "concentric margin %.4g mm on a bore of this radius is already wide "
            "enough to cut the part. Reduce concentric_margin_mm, or widen the "
            "design_box so material can route around the bore.\n",
            cf.index, c.params.concentric_margin_mm);
      }
      m += buf;
    }
  }
  bool jointly = false;  // TO stage 5, section 7: the clearances sever it together
  if (!any_single && !lc.clearances.empty()) {
    // No single removal reconnects. Ask the only other question that separates
    // "the clearances did it, jointly" from "the clearances are innocent":
    // remove ALL of them (an empty clearance list => an all-Active overlay).
    const bool none_at_all =
        preflight_with_clearances(model, part_grid, domain, options, {}, -1,
                                  lc.keep_regions)
            .walk.connected;
    jointly = none_at_all;
    m += none_at_all
             ? "  VERIFIED CAUSE: no SINGLE clearance is responsible — removing "
               "any one of them leaves the path severed, but removing ALL of "
               "them reconnects it (measured). They sever it together; reduce "
               "them jointly, or widen the design_box so material can route "
               "around all of them.\n"
             : "  VERIFIED: the clearances are NOT the cause — removing every "
               "one of them still leaves the path severed (measured). The load "
               "and anchor faces are not connectable inside this design domain: "
               "check the design_box covers the region between them, that the "
               "keep_out boxes do not cut across it, and that the anchor and "
               "load faces are on the same body.\n";
  }
  if (lc.clearances.empty())
    m += "  This job declares NO clearances, so the severance is the design "
         "domain itself: check that the design_box covers the region between "
         "the load and anchor faces, that no keep_out box cuts across it, and "
         "that the two faces are on the same body.\n";
  probe_ms_out = steady_clock_ms() - t0;
  {
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "  (pre-flight %.2f ms; counterfactuals %.2f ms — against the "
                  "10 hours the solve would have spent proving the same thing.)",
                  pf.wall_ms, probe_ms_out);
    m += buf;
  }
  {  // TO stage 5, section 7 (the failure notice): a keep-clear zone that cuts the
     // only path names itself; its face is what "Show me" lights up, with the job's
     // loads and anchors, and a bolt's measured largest clearance is the "X mm".
    FailurePlace place;
    double mm = -1.0;
    bool keep_clear = jointly;
    for (const ClearanceCounterfactual& cf : cfs_out) {
      if (!cf.removal_reconnects) continue;
      const ProductionLoadCase::Clearance& c =
          lc.clearances[static_cast<std::size_t>(cf.index)];
      keep_clear = true;
      if (c.region_id < 0 && c.face_id >= 0) place.faces.push_back(c.face_id);  // a drawn zone has no face
      if (c.params.kind == ClearanceKind::Bolt && cf.max_axial_clearance_mm >= 0.0)
        mm = cf.max_axial_clearance_mm;
      break;  // the first zone that alone severs it
    }
    if (keep_clear) {
      place.load_and_anchors = true;
      failure_note("path_severed", m, place, mm);
    }
  }
  return m;
}


std::string no_external_load_message(const ProductionRunSetup& setup,
                                     int resolution) {
  std::string msg =
      "every declared load group contributed nothing at resolution " +
      std::to_string(resolution) + ": ";
  bool first = true;
  for (const LoadGroupReport& r : setup.load_group_reports) {
    if (!first) msg += "; ";
    first = false;
    msg += "group " + std::to_string(r.index) + " (";
    for (std::size_t i = 0; i < r.face_ids.size(); ++i)
      msg += (i ? ", face " : "face ") + std::to_string(r.face_ids[i]);
    {
      char amt[32];
      std::snprintf(amt, sizeof(amt), "%.3g", r.force_mag);
      msg += std::string(", |F|=") + amt + " N): ";
    }
    switch (r.status) {
      case LoadGroupReport::Status::ZeroForce:
        msg += "zero force — set a non-zero force on this load";
        break;
      case LoadGroupReport::Status::ZeroTagged:
        msg += "its faces tagged no voxels at resolution " +
               std::to_string(resolution) +
               " — each face is smaller than one voxel at this grid spacing; "
               "raise the resolution or select a larger face";
        break;
      case LoadGroupReport::Status::Ok:
        // Never expected when the external set is empty; state it honestly
        // rather than hiding a contradiction.
        msg += "ok (" + std::to_string(r.voxels_tagged) + " voxels tagged)";
        break;
    }
  }
  if (setup.load_group_reports.empty())
    msg += "no load groups were declared";
  return msg;
}

std::size_t tag_face_by_stage(VoxelGrid& grid, const StepModel& model, int face_id,
                              VoxelTag tag) {
  return tag_face_m(grid, model, face_id, tag);
}

std::size_t mask_face_by_stage(const VoxelGrid& grid, const StepModel& model, int face_id,
                               MaskValue value, int depth_voxels, double depth_mm,
                               DesignMask& mask) {
  return mask_face_m(grid, model, face_id, value, depth_voxels, depth_mm, mask);
}

std::size_t mask_region_by_stage(const VoxelGrid& grid, const StepModel& model,
                                 const ResolvedFaceRegion& region, MaskValue value,
                                 int depth_voxels, double depth_mm, DesignMask& mask) {
  return mask_region_m(grid, model, region, value, depth_voxels, depth_mm, mask);
}

}  // namespace topopt
