// Implementation of the TopOptBridge facade (ROADMAP M7.1). All heavy includes
// — the topopt core headers, and through them OCCT/Eigen — live here, never in
// the header the Swift importer sees. Core exceptions are caught and converted
// to BridgeError so nothing throws across the language boundary.
#include "TopOptBridge.hpp"
#include "clipper2/clipper.h"

#include "topopt/lattice_boundary.hpp"
#include "topopt/grading.hpp"

// ★★ THE CORE HEADERS AND THE CORE LIBRARY ARE ONE BUILD, OR THE APP DOES NOT LINK (the reviewer's ruling of
// 2026-11-06, after his iPad crash of 05:31: this file compiled against E2/E3's JobDescription and linked the 11-04
// libtopopt.a, and job_schema_error's destructor freed what the other layout never allocated). build_core.sh vendors a
// pinned copy of core/include beside the libraries and stamps one name into both: topopt_vendored_core.h defines
// TOPOPT_VENDORED_CORE_SYMBOL, and every slice of libtopopt.a defines that symbol. Referencing it here turns a vendor
// mixed from two builds into an undefined symbol at link time — on the Mac, in every build — never a crash on the iPad.
#if !__has_include("topopt_vendored_core.h")
#error "vendor/include has no topopt_vendored_core.h: run app/scripts/build_core.sh, which vendors core's headers and library together"
#endif
#include "topopt_vendored_core.h"
extern "C" const char TOPOPT_VENDORED_CORE_SYMBOL[];
extern "C" __attribute__((used)) const char* const topopt_bridge_vendored_core = TOPOPT_VENDORED_CORE_SYMBOL;

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#include <thread>

#if defined(__APPLE__)
#include <os/log.h>
#endif

#include "topopt/analyze.hpp"
#include "topopt/build_orientation.hpp"
#include "topopt/carve.hpp"  // ★ stage 7 step 15: the carve on the iPad
#include "topopt/cell_plan.hpp"
#include "topopt/clearance.hpp"
#include "topopt/face_overrides.hpp"
#include "topopt/face_region.hpp"
#include "topopt/fea.hpp"
#include "topopt/lattice_algorithm.hpp"
#include "topopt/lattice.hpp"
#include "topopt/lattice_gen.hpp"
#include "topopt/loadcase.hpp"
#include "topopt/gate_diagnosis.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/mesh.hpp"
#include "topopt/organic_lattice.hpp"
#include "topopt/level_surface.hpp"  // ★ stage 3: function_surface_mesh, to_surface_on
#include "topopt/part.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/production.hpp"
#include "topopt/report.hpp"
#include "topopt/settings.hpp"
#include "topopt/smooth.hpp"
#include "topopt/step.hpp"
#include "topopt/stepped_plan.hpp"
#include "topopt/lattice_sample.hpp"
#include "topopt/stl.hpp"
#include "topopt/version.hpp"
#include "topopt/voxel.hpp"

namespace topoptbridge {
namespace {

// M7.diag (on-device optimize silent-failure): a run that stalls in the core
// setup/solve emits NO C++ exception, so the app has nothing to surface and the
// run appears to "hang at 0%". These checkpoints trace each setup step to the
// unified log (os_log on Apple → Console.app + Xcode; stderr elsewhere) so the
// LAST line printed before a stall pinpoints where the run is stuck, and the
// per-step counts (loads/anchors/grid dims/bbox) capture the exact load case the
// solver was handed on device. Cheap: a handful of lines per run, not per
// iteration. Prefix is greppable in a noisy device log.
//
// ★★ notes30 (his crash, 2026-11-26 12:50, 0x8BADF00D): a log line is NOT cheap. Run from Xcode (▶), every os_log
// line goes through the debugger's log redirect, which takes one lock and writes to a pipe; when that pipe stopped
// draining, the thread writing one of thousands of "lattice_strut_diameter_mm: refused" lines (the Settings sample
// asked once per strut, for a type core does not call live) blocked inside the lock, the main thread blocked on the
// same lock asking `lattice_limits` from a SwiftUI getter, and the app was killed for not answering. So this is
// the ONLY place a line is written, every line is counted (`bridge_log_line_count`, the tests' sink), and the
// guard below never writes one for a lookup's refusal: a lookup's "no" is an answer, carried in last_refusal().
std::atomic<long long> g_log_lines{0};
std::atomic<bool> g_control_log_every_refusal{false};
// ★ stage 3, release 27 (tests only): how many displayed meshes came from the function (the print file's
// surface), and the RED CONTROL that keeps the voxel surface as before release 27.
std::atomic<long long> g_display_from_function{0};
std::atomic<bool> g_control_display_voxel_surface{false};
// ★ Calm surface, release 27 (tests only): what the last on-device optimize handed PlsmOptions.
std::atomic<double> g_last_calm_weight{0.0};
std::atomic<double> g_last_calm_length_mm{0.0};

// The Calm surface into core's options, as the CLI's job reader does (to_setup.inc): the
// weight (strength_pct / 100) and the bump size (0 = the knot spacing). 0 / 0 is Off and
// leaves the options as they were.
void bridge_log(const std::string& msg);  // below: the one place a line is written
void arm_plsm_calm(topopt::PlsmOptions& plsm, double weight, double length_mm) {
  plsm.calm_weight = weight > 0.0 ? weight : 0.0;
  plsm.calm_length_mm = weight > 0.0 && length_mm > 0.0 ? length_mm : 0.0;
  g_last_calm_weight.store(plsm.calm_weight, std::memory_order_relaxed);
  g_last_calm_length_mm.store(plsm.calm_length_mm, std::memory_order_relaxed);
  if (plsm.calm_weight > 0.0)
    bridge_log("calm: mode manual: strength " + std::to_string(100.0 * plsm.calm_weight) +
               " %, bump size " +
               (plsm.calm_length_mm > 0.0 ? std::to_string(plsm.calm_length_mm) + " mm"
                                          : std::string("the knot spacing")));
}

void bridge_log(const std::string& msg) {
  g_log_lines.fetch_add(1, std::memory_order_relaxed);
#if defined(__APPLE__)
  os_log(OS_LOG_DEFAULT, "[TopOptBridge] %{public}s", msg.c_str());
#else
  std::fprintf(stderr, "[TopOptBridge] %s\n", msg.c_str());
  std::fflush(stderr);
#endif
}

// ── ★★ THE ONE GUARD: NO CORE EXCEPTION EVER CROSSES THE BRIDGE ──────────────────────
// (maintainer, 2026-10-03.) A C++ exception that reaches Swift traps the process: a
// saved Simple-cubic project did exactly that once #358 (4764ca7e) made core refuse an
// unmeasured type (`lattice_cell_bounds` → `lattice_cell_printability_floor_mm` →
// `lattice_strut_diameter_mm`). So EVERY function this file exports runs its body
// through `guarded`, and nothing else in this file catches at the boundary:
//   - a `std::exception` becomes the function's own invalid/error result, carrying
//     `e.what()` as the reason;
//   - anything else (an OCCT `Standard_Failure` is NOT a std::exception) becomes the
//     same result with a generic reason.
// The reason also lands in `last_refusal()`, thread-local because Swift calls the bridge
// synchronously on the calling thread, so a function whose result has no reason field
// still carries core's words: Swift reads them through `bridge_last_refusal()`. A call
// that returns normally clears it. A catch INSIDE a body that is part of its meaning (a
// schema probe's refusal IS its answer; "the radius fills the cell" is 1.0; organic's
// synthesis failing is not fatal to its trace) stays where it is: it is an answer, not
// a boundary copy.
std::string& last_refusal() {
  thread_local std::string why;
  return why;
}

// ★★ notes30: what a refusal writes to the log.
//   - `lookup` (the default: every per-type number, limit, readiness, outline, schema probe — asked per render, per
//     cell, per strut): NOTHING for core's own refusal (a std::exception: its words are the answer, in
//     last_refusal() and the result); a foreign exception (not a std::exception: never expected) once per process
//     per function.
//   - `job` (an import, a run, a lay, a file: one per press): each DIFFERENT refusal once per process (where + why),
//     at most `kRefusalKeysMost` of them; the same refusal again writes nothing.
enum class RefusalLog { lookup, job };
constexpr std::size_t kRefusalKeysMost = 256;

// True the first time `key` is seen this process (and while fewer than kRefusalKeysMost keys are kept).
bool refusal_first_time(const std::string& key) {
  static std::mutex m;
  static std::set<std::string> seen;
  std::lock_guard<std::mutex> lock(m);
  if (seen.size() >= kRefusalKeysMost) return false;
  return seen.insert(key).second;
}

bool refusal_logs(RefusalLog policy, const char* where, const std::string& why, bool foreign) {
  if (g_control_log_every_refusal.load(std::memory_order_relaxed)) return true;   // RED CONTROL: before notes30
  if (policy == RefusalLog::job) return refusal_first_time(std::string("J|") + where + "|" + why);
  return foreign && refusal_first_time(std::string("L|") + where);
}

template <class Body, class Fail>
auto guarded(const char* where, Body&& body, Fail&& fail,
             RefusalLog policy = RefusalLog::lookup) noexcept -> decltype(body()) {
  using R = decltype(body());
  std::string why;
  bool foreign = false;
  try {
    if constexpr (std::is_void_v<R>) {
      body();
      last_refusal().clear();
      return;
    } else {
      R r = body();
      last_refusal().clear();
      return r;
    }
  } catch (const std::exception& e) {
    why = e.what();
  } catch (...) {
    foreign = true;
    why = std::string(where) +
          ": core stopped with an exception that is not a std::exception";
  }
  if (why.empty()) why = std::string(where) + ": core refused without a reason";
  last_refusal() = why;
  if (refusal_logs(policy, where, why, foreign)) bridge_log(std::string(where) + ": refused: " + why);
  return fail(why);
}

// The common shape: an out-param `BridgeError` carries the reason and the result is its
// type's empty value. Built on `guarded`; not a second guard.
template <class Body>
auto guarded_err(const char* where, BridgeError& err, Body&& body) noexcept
    -> decltype(body()) {
  using R = decltype(body());
  return guarded(where, std::forward<Body>(body), [&err](const std::string& why) -> R {
    err.ok = false;
    err.message = why;
    if constexpr (!std::is_void_v<R>) return R{};
  }, RefusalLog::job);   // ★ notes30: a press's refusal, each different one logged once
}

// The other common shape: the result has no reason field, so it is the type's empty
// value (a sentinel 0, an empty vector) and the reason rides `bridge_last_refusal()`.
template <class Body>
auto guarded_empty(const char* where, Body&& body) noexcept -> decltype(body()) {
  using R = decltype(body());
  return guarded(where, std::forward<Body>(body), [](const std::string&) -> R {
    if constexpr (!std::is_void_v<R>) return R{};
  });
}

// One-line summary of a voxel grid: dims, spacing, min/max corners (bbox) and
// solid-voxel count — the STEP-2 "grid dims + bbox" the diagnosis asks be logged.
std::string grid_summary(const topopt::VoxelGrid& g) {
  const double mx = g.origin.x + g.nx * g.spacing;
  const double my = g.origin.y + g.ny * g.spacing;
  const double mz = g.origin.z + g.nz * g.spacing;
  return "grid " + std::to_string(g.nx) + "x" + std::to_string(g.ny) + "x" +
         std::to_string(g.nz) + " spacing=" + std::to_string(g.spacing) +
         " bbox=[" + std::to_string(g.origin.x) + "," + std::to_string(g.origin.y) +
         "," + std::to_string(g.origin.z) + "]..[" + std::to_string(mx) + "," +
         std::to_string(my) + "," + std::to_string(mz) + "] solid=" +
         std::to_string(g.solid_count());
}

// TriangleMesh -> ImportedMesh (flattened buffers + watertight flag). `faces`
// (optional) is the STEP's per-B-rep-face geometry (StepModel::faces, size
// face_count); when present it is flattened into the additive per-face geometry
// arrays so the app can draw clearance volumes from the exact axis/radius/normal
// the core rasterizer uses. Null (STL) → those arrays stay empty.
ImportedMesh to_imported(const topopt::TriangleMesh& m,
                         const std::vector<int>* face_ids, int face_count,
                         const std::vector<topopt::StepFaceInfo>* faces = nullptr) {
  ImportedMesh out;
  out.vertices.reserve(m.vertices.size() * 3);
  for (const auto& v : m.vertices) {
    out.vertices.push_back(static_cast<float>(v.x));
    out.vertices.push_back(static_cast<float>(v.y));
    out.vertices.push_back(static_cast<float>(v.z));
  }
  out.indices.reserve(m.triangles.size() * 3);
  for (const auto& t : m.triangles) {
    out.indices.push_back(t[0]);
    out.indices.push_back(t[1]);
    out.indices.push_back(t[2]);
  }
  if (face_ids) out.face_ids.assign(face_ids->begin(), face_ids->end());
  out.vertex_count = static_cast<int32_t>(m.vertices.size());
  out.triangle_count = static_cast<int32_t>(m.triangle_count());
  out.face_count = face_count;
  out.watertight = topopt::check_watertight(m).watertight;

  // Additive per-face geometry (keep-clear v2). Kind int matches
  // topopt::StepSurfaceKind (Plane=0, Cylinder=1, Other=2); vec3 fields are xyz
  // triples indexed by face id. No behaviour change: purely extra output.
  if (faces) {
    const std::size_t n = faces->size();
    out.face_kinds.reserve(n);
    out.face_cyl_radius.reserve(n);
    out.face_axis_point.reserve(n * 3);
    out.face_axis_dir.reserve(n * 3);
    out.face_plane_normal.reserve(n * 3);
    out.face_plane_origin.reserve(n * 3);
    auto push3 = [](std::vector<double>& dst, const topopt::Vec3& v) {
      dst.push_back(v.x);
      dst.push_back(v.y);
      dst.push_back(v.z);
    };
    for (const auto& f : *faces) {
      int kind = 2;  // Other
      switch (f.kind) {
        case topopt::StepSurfaceKind::Plane: kind = 0; break;
        case topopt::StepSurfaceKind::Cylinder: kind = 1; break;
        case topopt::StepSurfaceKind::Other: kind = 2; break;
      }
      out.face_kinds.push_back(kind);
      out.face_cyl_radius.push_back(f.cylinder_radius_mm);
      push3(out.face_axis_point, f.axis_point);
      push3(out.face_axis_dir, f.axis_dir);
      push3(out.face_plane_normal, f.plane_normal);
      push3(out.face_plane_origin, f.plane_origin);
    }
  }
  return out;
}

// ImportedMesh -> TriangleMesh (for export).
topopt::TriangleMesh from_imported(const ImportedMesh& mesh) {
  topopt::TriangleMesh tm;
  tm.vertices.reserve(mesh.vertices.size() / 3);
  for (std::size_t i = 0; i + 2 < mesh.vertices.size(); i += 3) {
    tm.vertices.push_back(topopt::Vec3{mesh.vertices[i], mesh.vertices[i + 1],
                                       mesh.vertices[i + 2]});
  }
  tm.triangles.reserve(mesh.indices.size() / 3);
  const auto nverts = static_cast<long long>(tm.vertices.size());
  for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
    // ★ An out-of-range corner would make core's writer index past the vertex array:
    // undefined behaviour, which no guard can catch. Refused here as an exception, so
    // the exporting function's guard returns it as the reason (round 3 sweep).
    for (std::size_t k = 0; k < 3; ++k)
      if (mesh.indices[i + k] < 0 || static_cast<long long>(mesh.indices[i + k]) >= nverts)
        throw std::invalid_argument(
            "export: triangle corner " + std::to_string(mesh.indices[i + k]) +
            " is outside the " + std::to_string(nverts) + " vertices supplied");
    tm.triangles.push_back(
        {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]});
  }
  return tm;
}

// (handoff 134 removed the local extension sniffing here — the core's
// `part_format_for_path` is the single place that classifies a path now.)

// Import any supported geometry by file extension (handoff 134: this is now
// the core's own adapter, so STEP / STL / 3MF all arrive here through ONE
// code path and a mesh gets the same weld + normal-unification repair the
// face-carrying import does). The core reports STEP-without-OCCT and
// 3MF-without-lib3mf itself, with the message the app surfaces.
topopt::TriangleMesh import_any(const std::string& path) {
  return topopt::import_part_file(path).mesh;
}

// The recommendation ladder (recommendation-driven variants): finer + lower than
// the old fixed {0.7, 0.5, 0.3}, so minimize_plastic's margin-SAFE prefix ADAPTS
// to the part + load case (a stronger part keeps lighter rungs, a weaker one shows
// fewer/heavier ones) and the lightest safe rung is the recommendation the app
// surfaces. minimize_plastic stops at the first rung below margin_stop, so this
// never returns an unsafe variant — it just walks further down for strong parts.
// The literal lives in ONE place (production_reduction_ladder) so the bridge and
// the CLI cannot drift; this wrapper keeps the call sites/local name unchanged.
std::vector<double> reduction_ladder() {
  return topopt::production_reduction_ladder();
}

// M7.anchor-integrity (FIX 1) — the FrozenSolid structural pad behind each
// anchor/load face is now built inside build_production_loadcase (core), so the
// depth constant lives there too (kProductionAnchorPadDepthVoxels). See the
// shared builder in core/loadcase.hpp.

// M7.anchor-integrity (FIX 2) — WITHDRAWN (diagnosis 084-ladder-collapse-diagnosis). The
// "ladder floor" halted the walk at the first accepted rung whose worst-case margin
// cleared `margin_floor_multiple * margin_stop` (2 * 1.5 = 3.0). Because the ladder
// walks HEAVIEST -> lightest and margin is highest at rung 0 (the heaviest, most
// material), that test fires at rung 0 for any comfortably-strong part — collapsing
// the savings ladder to a SINGLE rung and hiding exactly the lighter, higher-savings
// variants the product recommends (the lightest safe rung). It stripped material
// removal precisely when the part was safest to continue: backwards for a savings
// ladder. It was domain-independent (set on BOTH the no-box and box loadcase paths),
// so it regressed the no-box ladder too (PR #64), not just the design-box path; the
// no-box collapse was masked only because the historical 4-rung runs predate it.
// Anchor integrity is served by FIX 1 (the frozen structural pad), not by truncating
// the ladder. margin_floor_multiple stays in the core API defaulting to +infinity
// (disabled); the bridge no longer turns it on, restoring walk-to-lightest-safe-rung.
// If a "don't over-recommend an aggressive strip" behavior is ever wanted, it belongs
// at the recommendation-SELECTION layer (which rung to highlight), never as a walk
// terminator that deletes the other rungs. See docs/handoffs/084-ladder-collapse-diagnosis-*.

// The solver, projection, physical min-feature length scale and Galerkin block
// cache that used to be set inline here (M6.3 projection + M7.rmin min-feature +
// the handoff 079/091 matrix-free solver + cache) now live in ONE shared place,
// topopt::configure_production_options (core/production.hpp), which BOTH this
// bridge and topopt-cli call — see the divergence audit in handoff 093. The
// bridge sets the load case (loads, ladder, box, anchor pad, gravity, keyframes)
// and then calls configure_production_options for the shared solver config.

// Smooth-export tessellation factor (handoff 087-wire-smooth-export, building on
// core handoff 086-surface-resample). The optimizer's physical density is a
// GRAYSCALE ramp ~1 min-feature radius wide (~4.7 mm at 64^3 / 3.125 mm); native
// marching cubes tessellates that smooth ramp with ~3.1 mm facets, so the curved
// iso-surface reads as terracing. Re-extracting the SAME 0.5 iso-surface from the
// SAME field resampled `factor`x finer (tricubic Catmull-Rom, ~6x more faithful
// than trilinear per 086) is PURE GEOMETRY — no new design detail, no ML — and
// removes the faceting. 2x is 086's recommendation: it clears the terracing at
// ~100 ms / variant and a triangle count the iPad viewer handles comfortably.
//
// SEAM (STEP 1): the app has ONE mesh per variant — the bridge sends v.mesh()
// (v3.mesh) as mesh_vertices/mesh_indices, and it is the ONLY geometry the app
// has: the viewer renders it and the (M7.9) export will write it. File export is
// still a placeholder today, so the DISPLAYED mesh is the only thing visible on
// device — smoothing it is the only way the fix reaches the maintainer's screen.
// So we smooth the single shared mesh (display + future export) rather than add a
// separate export-only buffer that nothing would render. factor 1 sends v.mesh()
// verbatim (byte-identical to today); factor > 1 re-extracts from solved_grid.
constexpr int kSmoothExportFactor = 2;

// The mesh the bridge hands the app for a variant: v.mesh() (v3.mesh) at factor 1,
// or the SAME iso-surface re-extracted `factor`x finer at factor > 1. Mirrors the
// CLI seam (run_job.cpp): resample variant.optimization.physical_density on the
// SOLVED grid (NOT a re-derived one — handoff 082 grid-mismatch guard) and keep
// the largest component, exactly the call the CLI export uses. Falls back to
// v.mesh() when the variant has no displayed mesh (a cancelled rung, whose per-
// rung analysis — hence physical_density-as-a-surface — was skipped) or when the
// field does not match the grid, so cancelled/edge cases stay byte-identical.
//
// ★ TO rebuild stage 3, release 27 (stage-3-surfaces.md, "For #362" item 2): what the
// run hands the smooth surface. With the stage 3 switch on (TOPOPT_SURFACE) and a
// drawn part, the display IS the print file's surface, the same function_surface_mesh
// call the CLI's export makes (to_export.inc), before the finish's thin-spot cleanup
// and the Keep clear cut, which the CLI applies after. Switch off, or no part, or
// the function declines (a design-box run, no analytic design): the voxel surface
// below, byte-identical to before.
//
// ★ Release 27 phase B (TOReview 11-30 12:46Z): the call is function_surface_mesh_regions,
// the ONE function the CLI's export makes (to_export.inc), with what the run carries:
// its keep regions, its design box and keep-outs (a growth run), its Keep clears
// resolved as the CLI's lattice_keep_outs_from_job resolves them, and the neck floor
// (the outer wall line, else the inner, else 0.45 mm: job.cpp's JobOutput::neck_floor_mm).
struct DisplaySurface {
  const topopt::TriangleMesh* part = nullptr;                  // the drawn part
  const std::vector<topopt::FrozenFaceSet>* frozen = nullptr;  // the run's frozen bodies
  const topopt::StepModel* model = nullptr;                    // the STEP they are faces of
  const std::vector<topopt::KeepRegion>* keeps = nullptr;      // the run's keep regions
  const std::vector<topopt::DesignBox>* keep_outs = nullptr;   // a growth run's keep-outs
  const topopt::DesignBox* box = nullptr;                      // a growth run's design box
  std::vector<topopt::ClearanceGeometry> keep_clears;          // the run's Keep clears
  double neck_line_mm = 0.0;                                   // the neck floor's wall line
};

// The neck floor's wall line as the CLI's job parser sets it (job.cpp, JobOutput::neck_floor_mm).
double display_neck_line_mm(double outer_mm, double inner_mm) {
  return outer_mm > 0.0 ? outer_mm : inner_mm > 0.0 ? inner_mm : 0.45;
}

// The run's Keep clears, resolved as the CLI's export resolves them
// (to_export.inc, lattice_keep_outs_from_job): a cut piece through its region, a
// hand-placed one from its own geometry, a face's from the face; invalid ones dropped.
std::vector<topopt::ClearanceGeometry> display_keep_clears(const topopt::StepModel& model,
                                                           const topopt::ProductionLoadCase& lc) {
  std::vector<topopt::ClearanceGeometry> out;
  std::vector<topopt::ResolvedFaceRegion> regions;
  for (const auto& c : lc.clearances)
    if (c.region_id >= 0) {
      regions = topopt::resolve_face_regions(model, lc.face_regions);
      break;
    }
  for (const auto& c : lc.clearances) {
    if (c.region_id >= 0) {
      for (const topopt::ResolvedFaceRegion& r : regions)
        if (r.id == c.region_id)
          for (const topopt::ClearanceGeometry& g :
               topopt::resolve_clearance_from_region(model, r, c.params))
            out.push_back(g);
      continue;
    }
    topopt::ClearanceGeometry g;
    if (c.manual) {
      g = topopt::resolve_clearance_manual(c.manual_geom, c.params);
    } else {
      if (c.face_id < 0 || c.face_id >= model.face_count) continue;
      g = topopt::resolve_clearance_from_face(model, c.face_id, c.params);
    }
    if (g.valid) out.push_back(g);
  }
  return out;
}

const topopt::TriangleMesh& export_display_mesh(
    const topopt::MinimizePlasticVariant& v, const topopt::VoxelGrid& solved_grid,
    int factor, topopt::TriangleMesh& scratch, const DisplaySurface& surface = {}) {
  const topopt::TriangleMesh& raw_display = v.mesh();
  if (factor <= 1 || raw_display.vertices.empty() ||
      v.optimization.physical_density.size() != solved_grid.voxel_count())
    return raw_display;
  if (topopt::to_surface_on() && surface.part != nullptr &&
      !g_control_display_voxel_surface.load(std::memory_order_relaxed)) {
    std::string why;
    static const std::vector<topopt::KeepRegion> kNoKeeps;
    topopt::TriangleMesh m = topopt::function_surface_mesh_regions(
        v, solved_grid, *surface.part, factor, /*printed_iso=*/0.5, &why, nullptr,
        surface.frozen, surface.model, surface.keeps != nullptr ? *surface.keeps : kNoKeeps,
        surface.keep_outs, &surface.keep_clears, surface.box, surface.neck_line_mm);
    if (!m.triangles.empty()) {
      scratch = std::move(m);
      g_display_from_function.fetch_add(1, std::memory_order_relaxed);
      return scratch;
    }
    bridge_log("surface: vf " + std::to_string(v.requested_volume_fraction) +
               ": kept the voxel surface: " + why);
  }
  scratch = topopt::keep_largest_component(topopt::marching_cubes_resampled(
      solved_grid.nx, solved_grid.ny, solved_grid.nz, solved_grid.spacing,
      solved_grid.origin, v.optimization.physical_density, /*iso=*/0.5, factor,
      topopt::ResampleInterp::Tricubic));
  return scratch;
}

// One core variant -> the flat bridge OptimizeVariant (M7.0b/M7.8 fields). Shared
// by the result builder AND the progressive-results stream, so there is one source
// of truth for the mapping. `solved_grid` is the grid the variant's fields are
// indexed to (mp.solved_grid) and `smooth_factor` the export/display tessellation.
OptimizeVariant to_optimize_variant(const topopt::MinimizePlasticVariant& v,
                                    const topopt::VoxelGrid& solved_grid,
                                    int smooth_factor,
                                    const DisplaySurface& surface = {}) {
  OptimizeVariant ov;
  ov.requested_volume_fraction = v.requested_volume_fraction;
  // Handoff 104: the app's savings basis is the PRINTED/count fraction, so it stays
  // in lock-step with the reported mass (savings = 1 - achieved can never disagree
  // with mass). Read it from v.report.printed_fraction rather than
  // v.optimization.volume_fraction — the latter reverted to the optimizer's
  // CONTINUOUS achieved fraction on the no-box path (102/104), which would silently
  // change the displayed savings. On the box path the two are equal (080), so this
  // is byte-identical there. `printed_fraction` carries the same value by name.
  ov.achieved_volume_fraction = v.report.printed_fraction;
  ov.printed_fraction = v.report.printed_fraction;
  ov.mass_grams = v.mass_grams;
  ov.support_volume_voxels = v.support_volume_voxels;
  // The exported/displayed surface: smoothed at smooth_factor > 1, else v.mesh().
  topopt::TriangleMesh smoothed_scratch;
  const topopt::TriangleMesh& vm =
      export_display_mesh(v, solved_grid, smooth_factor, smoothed_scratch, surface);
  ov.mesh_triangle_count = static_cast<int32_t>(vm.triangle_count());
  ov.worst_case_margin = v.report.margin.worst_case;
  ov.accepted = v.accepted;
  ov.v3_passes = v.v3.passes;
  ov.min_feature_violations =
      static_cast<int32_t>(v.report.min_feature_violations);
  ov.min_feature_warning = v.report.min_feature_warning;
  ov.orientation_x = v.report.orientation.x;
  ov.orientation_y = v.report.orientation.y;
  ov.orientation_z = v.report.orientation.z;
  // WHY the verdict is what it is (handoff 2026-08-02-gate-diagnosis-
  // recommendations). Emitted through the CORE's ONE emitter, so the on-device
  // dialog and a LAN run's report.json carry the identical document. Empty when
  // the run did not arm the diagnosis.
  if (v.report.diagnosis.evaluated)
    topopt::emit_gate_diagnosis(ov.diagnosis_json, v.report.diagnosis, "");
  // WHERE THIS VARIANT'S PLASTIC IS (task 2026-08-03-growth-ladder) — the core's
  // own AddedMaterialReport, carried across verbatim. Unevaluated (all zeros) on
  // every reduction run, so nothing about the existing results screen moves.
  {
    const topopt::AddedMaterialReport& a = v.report.added_material;
    ov.added_material_evaluated = a.evaluated;
    ov.added_printed_voxels = a.printed_voxels;
    ov.added_inside_part = a.inside_part;
    ov.added_outside_part = a.outside_part;
    ov.added_part_solid_voxels = a.part_solid_voxels;
    ov.added_outside_fraction = a.outside_fraction;
    ov.added_outside_volume_mm3 = a.outside_volume_mm3;
    ov.added_net_volume_mm3 = a.net_added_volume_mm3;
    ov.added_outside_mass_grams = a.outside_mass_grams;
    ov.added_net_mass_grams = a.net_added_mass_grams;
    ov.growth_target_saturated = v.report.growth_target_saturated;
  }
  ov.max_stress_mpa = v.report.max_stress_mpa;
  ov.max_interlayer_tension_mpa = v.report.max_interlayer_tension_mpa;
  ov.in_plane_margin = v.report.margin.in_plane;
  ov.interlayer_margin = v.report.margin.interlayer;
  ov.mesh_vertices.reserve(vm.vertices.size() * 3);
  for (const auto& p : vm.vertices) {
    ov.mesh_vertices.push_back(static_cast<float>(p.x));
    ov.mesh_vertices.push_back(static_cast<float>(p.y));
    ov.mesh_vertices.push_back(static_cast<float>(p.z));
  }
  ov.mesh_indices.reserve(vm.triangles.size() * 3);
  for (const auto& t : vm.triangles) {
    ov.mesh_indices.push_back(t[0]);
    ov.mesh_indices.push_back(t[1]);
    ov.mesh_indices.push_back(t[2]);
  }
  ov.von_mises_field.assign(v.von_mises_field.begin(), v.von_mises_field.end());
  // Per-voxel Cauchy stress tensor, same mechanism as von Mises (double -> float
  // narrowing). Flattened Voigt [xx,yy,zz,xy,yz,zx], TRUE shear; size
  // 6*voxel_count, empty for a cancelled rung.
  ov.stress_tensor_field.assign(v.stress_tensor_field.begin(),
                                v.stress_tensor_field.end());
  // M7.disp: the per-node displacement field, same mechanism as von Mises
  // (double -> float narrowing for the Metal vertex animation, M7.viz.3).
  ov.displacement_field.assign(v.displacement_field.begin(),
                               v.displacement_field.end());
  // ★ LOAD SCENARIOS: each scenario's own fields, flattened (see the header). A scenario whose arrays are not the
  // run's sizes is dropped whole, so a slice never straddles two scenarios.
  for (const topopt::ScenarioFields& sf : v.scenario_fields) {
    if (sf.von_mises.size() != v.von_mises_field.size() ||
        sf.displacement.size() != v.displacement_field.size()) continue;
    ov.scenario_names.push_back(sf.name);
    ov.scenario_von_mises.insert(ov.scenario_von_mises.end(), sf.von_mises.begin(), sf.von_mises.end());
    ov.scenario_displacement.insert(ov.scenario_displacement.end(), sf.displacement.begin(), sf.displacement.end());
  }
  // Playback keyframes, flattened (scalar vectors only).
  for (const topopt::TriangleMesh& km : v.keyframe_meshes) {
    ov.keyframe_vertex_counts.push_back(static_cast<int32_t>(km.vertices.size()));
    for (const auto& p : km.vertices) {
      ov.keyframe_vertices.push_back(static_cast<float>(p.x));
      ov.keyframe_vertices.push_back(static_cast<float>(p.y));
      ov.keyframe_vertices.push_back(static_cast<float>(p.z));
    }
    ov.keyframe_index_counts.push_back(
        static_cast<int32_t>(km.triangles.size() * 3));
    for (const auto& t : km.triangles) {
      ov.keyframe_indices.push_back(t[0]);
      ov.keyframe_indices.push_back(t[1]);
      ov.keyframe_indices.push_back(t[2]);
    }
  }
  return ov;
}

// Set the run's grid metadata (dims/origin/spacing/voxel-volume) on `result`.
void set_grid_metadata(OptimizeResult& result, const topopt::VoxelGrid& grid) {
  result.voxel_volume_mm3 = grid.voxel_volume();
  result.grid_nx = grid.nx;
  result.grid_ny = grid.ny;
  result.grid_nz = grid.nz;
  result.grid_origin_x = grid.origin.x;
  result.grid_origin_y = grid.origin.y;
  result.grid_origin_z = grid.origin.z;
  result.spacing = grid.spacing;
}

// MinimizePlasticResult + grid -> the flat OptimizeResult the Swift side reads.
OptimizeResult to_optimize_result(const topopt::MinimizePlasticResult& mp,
                                  const topopt::VoxelGrid& grid,
                                  const DisplaySurface& surface = {}) {
  OptimizeResult result;
  result.stopped_on_margin = mp.stopped_on_margin;
  // WHICH LADDER RAN (task 2026-08-03-growth-ladder) — the core's own flag, not an
  // inference from the rung numbers, so the results screen can NAME the mode.
  result.growth_ladder = mp.growth_ladder;
  result.cancelled = mp.cancelled;
  result.accepted_count = static_cast<int32_t>(mp.report.variants.size());
  set_grid_metadata(result, grid);
  // `grid` here is mp.solved_grid (the caller passes it, loadcase path) or the
  // no-box selfweight grid, which equals solved_grid — the grid every variant's
  // physical_density is indexed to. Smooth the export/display mesh against it.
  for (const auto& v : mp.evaluated)
    result.variants.push_back(
        to_optimize_variant(v, grid, kSmoothExportFactor, surface));
  // The BUILD-ORIENTATION RECEIPT (handoff 2026-08-01-build-direction-separation)
  // for the rung the run itself recommends — the LIGHTEST ACCEPTED variant, i.e.
  // the design the user is actually going to print. Produced by the CORE's ONE
  // emitter, so the iPad shows exactly the document topopt-cli writes to disk.
  // Empty (default) unless the load case armed the ranking, so an un-armed run
  // returns byte-identically what it always did.
  for (const auto& v : mp.evaluated)
    if (v.accepted && v.build_orientation.evaluated)
      result.build_orientation_json = topopt::build_orientation_report_json(
          v.build_orientation, v.report.orientation);
  return result;
}

// Wire the core on_variant callback to a C VariantFn: package each streamed
// variant as a one-variant OptimizeResult (carrying the run's grid metadata, which
// the Swift side needs to build a live results view) and hand it across.
void set_variant_stream(topopt::MinimizePlasticOptions& opts,
                        const topopt::VoxelGrid& grid, VariantFn variant_fn,
                        void* variant_ctx, const DisplaySurface& surface = {}) {
  if (variant_fn == nullptr) return;
  // The second parameter (every rung so far) is unused here: this callback
  // packages the ONE variant that just completed and hands it across immediately.
  opts.on_variant = [variant_fn, variant_ctx, surface,
                     &grid](const topopt::MinimizePlasticVariant& v,
                            const std::vector<topopt::MinimizePlasticVariant>&) {
    OptimizeResult one;
    one.accepted_count = 1;
    // A streamed variant carries the ladder mode too — a live results view must
    // not read a growth rung's numbers as reduction numbers while the run is
    // still going (task 2026-08-03-growth-ladder). Derived from the rung itself,
    // which is all this callback has, and equal to mp.growth_ladder by
    // construction (the ladder is all-growth or all-reduction; minimize_plastic
    // refuses a mixed one).
    one.growth_ladder = v.requested_volume_fraction > 1.0;
    set_grid_metadata(one, grid);
    // `grid` is the solved grid (minimize_plastic_solved_grid, captured by ref):
    // the same grid the streamed variant's physical_density is indexed to.
    one.variants.push_back(to_optimize_variant(v, grid, kSmoothExportFactor, surface));
    variant_fn(variant_ctx, &one);
  };
}

// Unflatten a BridgeLoadCase into the front-end-neutral ProductionLoadCase that
// build_production_loadcase consumes. The ONE mapping shared by the optimize path
// (run_minimize_plastic_loadcase) and the re-certification path (analyze_loadcase),
// so a smoothed part is re-certified under EXACTLY the load case it was optimized
// under — no second, drifting copy ([[knockdown-spec-shared-builder]]). `model`
// supplies the bore radius an auto-bolt clearance reads from the STEP.
topopt::ProductionLoadCase production_loadcase_from_bridge(
    const BridgeLoadCase& load_case, const topopt::StepModel& model) {
  topopt::ProductionLoadCase lc;
  lc.anchor_face_ids.assign(load_case.anchor_face_ids.begin(),
                            load_case.anchor_face_ids.end());
  // ── THE REGION LAYER, UNFLATTENED (task 2026-08-14-face-regions §1) ────────
  // The on-device run reads the SAME ProductionLoadCase::face_regions the LAN
  // job.json produces, so a union or a split behaves identically wherever the
  // user taps Optimize. Empty arrays => no regions => byte-identical.
  {
    const std::size_t n = load_case.region_ids.size();
    std::size_t add_off = 0, rem_off = 0, cut_off = 0;
    auto at_i = [](const std::vector<int32_t>& v, std::size_t i, int fallback) {
      return i < v.size() ? v[i] : fallback;
    };
    auto at_d = [](const std::vector<double>& v, std::size_t i, double fallback) {
      return i < v.size() ? v[i] : fallback;
    };
    for (std::size_t r = 0; r < n; ++r) {
      topopt::FaceRegionSpec spec;
      spec.id = load_case.region_ids[r];
      spec.parent_id = at_i(load_case.region_parent_ids, r, -1);
      spec.filter_matched_at_author =
          at_i(load_case.region_filter_matched_at_author, r, -1);
      spec.filter.max_area_mm2 = at_d(load_case.region_filter_max_area_mm2, r, 0.0);
      spec.filter.min_area_mm2 = at_d(load_case.region_filter_min_area_mm2, r, 0.0);
      spec.filter.min_larger_neighbours =
          at_i(load_case.region_filter_min_larger_neighbours, r, 0);
      spec.filter.larger_ratio = at_d(load_case.region_filter_larger_ratio, r, 2.0);
      switch (at_i(load_case.region_filter_kind, r, -1)) {
        case 0: spec.filter.kind = "plane"; break;
        case 1: spec.filter.kind = "cylinder"; break;
        case 2: spec.filter.kind = "other"; break;
        default: break;  // -1 = unset
      }
      spec.filter.cylinder_radius_mm =
          at_d(load_case.region_filter_cyl_radius_mm, r, 0.0);
      spec.filter.cylinder_radius_tol_mm =
          at_d(load_case.region_filter_cyl_tol_mm, r, 0.05);
      const std::size_t na =
          static_cast<std::size_t>(std::max(0, at_i(load_case.region_add_sizes, r, 0)));
      for (std::size_t k = 0; k < na && add_off + k < load_case.region_add_faces.size(); ++k)
        spec.add.push_back(load_case.region_add_faces[add_off + k]);
      add_off += na;
      const std::size_t nr = static_cast<std::size_t>(
          std::max(0, at_i(load_case.region_remove_sizes, r, 0)));
      for (std::size_t k = 0; k < nr && rem_off + k < load_case.region_remove_faces.size(); ++k)
        spec.remove.push_back(load_case.region_remove_faces[rem_off + k]);
      rem_off += nr;
      const std::size_t nc =
          static_cast<std::size_t>(std::max(0, at_i(load_case.region_cut_sizes, r, 0)));
      for (std::size_t k = 0; k < nc; ++k) {
        const std::size_t b = 3 * (cut_off + k);
        if (b + 2 >= load_case.region_cut_normal_xyz.size()) break;
        topopt::RegionCut cut;
        cut.point = topopt::Vec3{load_case.region_cut_point_xyz[b],
                                 load_case.region_cut_point_xyz[b + 1],
                                 load_case.region_cut_point_xyz[b + 2]};
        cut.normal = topopt::Vec3{load_case.region_cut_normal_xyz[b],
                                  load_case.region_cut_normal_xyz[b + 1],
                                  load_case.region_cut_normal_xyz[b + 2]};
        cut.strict = cut_off + k < load_case.region_cut_strict.size() &&
                     load_case.region_cut_strict[cut_off + k] != 0;
        spec.cuts.push_back(cut);
      }
      cut_off += nc;
      lc.face_regions.push_back(std::move(spec));
    }
  }
  lc.anchor_region_ids.assign(load_case.anchor_region_ids.begin(),
                              load_case.anchor_region_ids.end());
  {
    const std::size_t group_count = load_case.load_group_sizes.size();
    std::size_t face_off = 0;
    std::size_t region_off = 0;
    for (std::size_t g = 0; g < group_count; ++g) {
      topopt::ProductionLoadCase::LoadGroup lg;
      lg.force = topopt::Vec3{
          3 * g + 0 < load_case.load_forces.size() ? load_case.load_forces[3 * g + 0] : 0.0,
          3 * g + 1 < load_case.load_forces.size() ? load_case.load_forces[3 * g + 1] : 0.0,
          3 * g + 2 < load_case.load_forces.size() ? load_case.load_forces[3 * g + 2] : 0.0};
      const std::size_t n = static_cast<std::size_t>(load_case.load_group_sizes[g]);
      for (std::size_t f = 0; f < n && face_off + f < load_case.load_face_ids.size(); ++f)
        lg.face_ids.push_back(load_case.load_face_ids[face_off + f]);
      face_off += n;
      const std::size_t rn =
          g < load_case.load_group_region_sizes.size()
              ? static_cast<std::size_t>(std::max(0, load_case.load_group_region_sizes[g]))
              : 0;
      for (std::size_t k = 0; k < rn && region_off + k < load_case.load_region_ids.size(); ++k)
        lg.region_ids.push_back(load_case.load_region_ids[region_off + k]);
      region_off += rn;
      lc.load_groups.push_back(std::move(lg));
    }
  }
  lc.minimize_plastic = load_case.minimize_plastic;
  lc.build_dir = topopt::Vec3{load_case.build_dir_x, load_case.build_dir_y,
                              load_case.build_dir_z};
  // The build-plate normal as its OWN input (handoff 2026-08-01-build-direction-
  // separation). (0,0,0) => the app declared none => the core's documented
  // gravity fallback => byte-identical to before this field existed.
  lc.plate_dir = topopt::Vec3{load_case.plate_dir_x, load_case.plate_dir_y,
                              load_case.plate_dir_z};
  lc.build_orientation_report = load_case.build_orientation_report;
  lc.infill_percent = static_cast<double>(load_case.infill_percent);
  lc.wall_loops = load_case.wall_loops;
  if (load_case.wall_line_width_mm > 0.0)
    lc.wall_line_width_mm = load_case.wall_line_width_mm;
  if (load_case.wall_line_width_outer_mm > 0.0)
    lc.wall_line_width_outer_mm = load_case.wall_line_width_outer_mm;
  lc.has_design_box = load_case.has_design_box;
  if (load_case.has_design_box) {
    lc.design_box.min = topopt::Vec3{load_case.design_box_min_x,
                                     load_case.design_box_min_y,
                                     load_case.design_box_min_z};
    lc.design_box.max = topopt::Vec3{load_case.design_box_max_x,
                                     load_case.design_box_max_y,
                                     load_case.design_box_max_z};
    const std::size_t kn =
        std::min(load_case.keep_out_min.size(), load_case.keep_out_max.size()) / 3;
    for (std::size_t b = 0; b < kn; ++b) {
      topopt::DesignBox ko;
      ko.min = topopt::Vec3{load_case.keep_out_min[3 * b + 0],
                            load_case.keep_out_min[3 * b + 1],
                            load_case.keep_out_min[3 * b + 2]};
      ko.max = topopt::Vec3{load_case.keep_out_max[3 * b + 0],
                            load_case.keep_out_max[3 * b + 1],
                            load_case.keep_out_max[3 * b + 2]};
      lc.keep_out_boxes.push_back(ko);
    }
  }
  {
    const std::size_t cn = load_case.clearance_face_ids.size();
    // ★ E4 (j), ruling 2026-11-07 19:55: A KEEP CLEAR ON A CUT PIECE names its face region
    // (clearance_region_ids[c] >= 0). Its member faces and cuts are resolved HERE, once, from
    // this load case's own region layer (filled above), as run_job's
    // production_loadcase_from_job does -- so every copy of `lc` (the pre-flight's
    // counterfactual too) carries them. A piece that gives no Keep clear of its kind is
    // refused in his words (std::invalid_argument -> the run's refusal line).
    std::vector<topopt::ResolvedFaceRegion> clear_regions;
    for (const int32_t r : load_case.clearance_region_ids)
      if (r >= 0) {
        clear_regions = topopt::resolve_face_regions(model, lc.face_regions);
        break;
      }
    for (std::size_t c = 0; c < cn; ++c) {
      topopt::ProductionLoadCase::Clearance cl;
      cl.face_id = load_case.clearance_face_ids[c];
      const bool bolt =
          c < load_case.clearance_kinds.size() && load_case.clearance_kinds[c] == 0;
      const bool manual =
          c < load_case.clearance_manual.size() && load_case.clearance_manual[c];
      cl.manual = manual;
      const int region_id = c < load_case.clearance_region_ids.size()
                                ? load_case.clearance_region_ids[c]
                                : -1;
      const topopt::ResolvedFaceRegion* piece = nullptr;
      if (region_id >= 0) {
        for (const topopt::ResolvedFaceRegion& r : clear_regions)
          if (r.id == region_id) piece = &r;
        if (piece == nullptr)
          throw std::invalid_argument(
              "A Keep clear names a cut piece that is not one of this run's pieces. "
              "Redo the cut in Edit faces.");
      }
      double bore_r = 0.0;
      if (bolt) {
        if (manual && c < load_case.clearance_radius_mm.size())
          bore_r = load_case.clearance_radius_mm[c];
        else if (piece != nullptr)
          bore_r = topopt::largest_bore_radius_mm(model, piece->member_faces);
        else if (!manual && cl.face_id >= 0 && cl.face_id < model.face_count)
          bore_r = model.faces[static_cast<std::size_t>(cl.face_id)]
                       .cylinder_radius_mm;
      }
      cl.params = bolt ? topopt::default_bolt_clearance(bore_r)
                       : topopt::default_face_clearance();
      if (c < load_case.clearance_margin_mm.size() &&
          load_case.clearance_margin_mm[c] > 0.0)
        cl.params.concentric_margin_mm = load_case.clearance_margin_mm[c];
      if (c < load_case.clearance_axial_mm.size() &&
          load_case.clearance_axial_mm[c] > 0.0)
        cl.params.axial_clearance_mm = load_case.clearance_axial_mm[c];
      if (c < load_case.clearance_slab_mm.size() &&
          load_case.clearance_slab_mm[c] > 0.0)
        cl.params.slab_depth_mm = load_case.clearance_slab_mm[c];
      if (manual) {
        auto xyz = [&](const std::vector<double>& v) {
          return (3 * c + 2 < v.size())
                     ? topopt::Vec3{v[3 * c + 0], v[3 * c + 1], v[3 * c + 2]}
                     : topopt::Vec3{0.0, 0.0, 0.0};
        };
        auto scalar = [&](const std::vector<double>& v) {
          return c < v.size() ? v[c] : 0.0;
        };
        cl.manual_geom.kind =
            bolt ? topopt::ClearanceKind::Bolt : topopt::ClearanceKind::Face;
        cl.manual_geom.axis_point = xyz(load_case.clearance_axis_point_xyz);
        cl.manual_geom.axis_dir = xyz(load_case.clearance_axis_dir_xyz);
        cl.manual_geom.radius_mm = scalar(load_case.clearance_radius_mm);
        cl.manual_geom.half_length_mm = scalar(load_case.clearance_half_len_mm);
        cl.manual_geom.origin = xyz(load_case.clearance_origin_xyz);
        cl.manual_geom.normal = xyz(load_case.clearance_normal_xyz);
        cl.manual_geom.half_u_mm = scalar(load_case.clearance_half_u_mm);
        cl.manual_geom.half_w_mm = scalar(load_case.clearance_half_w_mm);
      }
      if (piece != nullptr) {
        cl.region_id = region_id;
        topopt::resolve_clearance_region(cl, *piece, model);  // ★ E4 (j): faces + clips; refuses an empty piece
      }
      lc.clearances.push_back(cl);
    }
  }
  lc.face_protection_face_ids.assign(load_case.face_protection_face_ids.begin(),
                                     load_case.face_protection_face_ids.end());
  if (load_case.face_protection_depth_mm > 0.0)
    lc.face_protection_depth_mm = load_case.face_protection_depth_mm;
  lc.face_protection_depths_mm.assign(load_case.face_protection_depths_mm.begin(),
                                      load_case.face_protection_depths_mm.end());
  // Protections declared on a REGION, and their per-region depths (task
  // 2026-08-14-face-regions). Empty => byte-identical.
  lc.face_protection_region_ids.assign(load_case.face_protection_region_ids.begin(),
                                       load_case.face_protection_region_ids.end());
  lc.face_protection_region_depths_mm.assign(
      load_case.face_protection_region_depths_mm.begin(),
      load_case.face_protection_region_depths_mm.end());
  return lc;
}

}  // namespace

std::vector<MaterialInfo> load_materials(const std::string& path,
                                         BridgeError& err) {
  return guarded_err("load_materials", err, [&]() -> std::vector<MaterialInfo> {
    std::vector<MaterialInfo> out;
    topopt::MaterialLibrary lib = topopt::load_materials_file(path);
    for (const auto& kv : lib) {
      const topopt::Material& m = kv.second;
      out.push_back(MaterialInfo{kv.first, m.youngs_modulus_mpa,
                                 m.yield_strength_mpa, m.density_g_cm3,
                                 m.z_knockdown, m.poisson, m.family});
    }
    return out;
  });
}

ImportedMesh import_stl(const std::string& path, BridgeError& err) {
  return guarded_err("import_stl", err, [&]() -> ImportedMesh {
    topopt::StlMesh sm = topopt::read_stl_file(path);
    return to_imported(sm.mesh, nullptr, 0);
  });
}

LatticeSampleResult lattice_sample(const std::string& topology, double cell_mm, double bead_mm, double rho_lo,
                                   double rho_hi, bool cube, BridgeError& err) {
  return guarded_err("lattice_sample", err, [&]() -> LatticeSampleResult {
    topopt::LatticeSampleSpec spec;
    spec.topology = topology;
    if (cube) {
      // the chunk of cells: whole cells only (core refuses a part cell), ~40 mm, 3–6 a side; one density, held to the band
      spec.shape = "cube";
      if (cell_mm > 0.0) spec.cell_mm = cell_mm;
      const int n = std::clamp(static_cast<int>(std::lround(40.0 / spec.cell_mm)), 3, 6);
      spec.size_mm = spec.cell_mm * n;
      bool held = false;
      if (rho_hi > 0.0) {
        const topopt::LatticeTopology t =
            topopt::lattice_gen_certificate_topology(topopt::lattice_gen_topology_from_id(topology));
        const double c = std::clamp(rho_hi, topopt::lattice_rho_min(t), topopt::lattice_rho_max(t));
        held = std::abs(c - rho_hi) > 1e-9;
        spec.rho = c;
      }
      topopt::LatticeSampleReceipt receipt;
      const topopt::TriangleMesh m = topopt::lattice_sample_mesh(spec, &receipt);
      LatticeSampleResult out;
      out.rho_held = held;
      out.mesh = to_imported(m, nullptr, 0);
      out.receipt_json = topopt::lattice_sample_receipt_json(receipt);
      return out;
    }
    spec.shape = "coupon";
    if (cell_mm > 0.0) spec.cell_mm = cell_mm;
    if (bead_mm > 0.0) spec.bead_mm = bead_mm;
    // ★ his iPad notes 11-10 (img 6): the page's Grade ends, held inside the type's printable band (the coupon refuses a
    // range outside it); the band is core's own, read the way the coupon reads it
    bool held = false;
    if (rho_lo > 0.0 || rho_hi > 0.0) {
      const topopt::LatticeTopology t =
          topopt::lattice_gen_certificate_topology(topopt::lattice_gen_topology_from_id(topology));
      const double bmin = topopt::lattice_rho_min(t), bmax = topopt::lattice_rho_max(t);
      double lo = rho_lo > 0.0 ? rho_lo : bmin, hi = rho_hi > 0.0 ? rho_hi : bmax;
      if (lo > hi) std::swap(lo, hi);
      const double clo = std::clamp(lo, bmin, bmax), chi = std::clamp(hi, bmin, bmax);
      held = std::abs(clo - lo) > 1e-9 || std::abs(chi - hi) > 1e-9;
      spec.rho_lo = clo;
      spec.rho_hi = chi;
    }
    topopt::LatticeSampleReceipt receipt;
    const topopt::TriangleMesh m = topopt::lattice_sample_mesh(spec, &receipt);
    LatticeSampleResult out;
    out.rho_held = held;
    out.mesh = to_imported(m, nullptr, 0);
    out.receipt_json = topopt::lattice_sample_receipt_json(receipt);
    return out;
  });
}

ImportedMesh lattice_sample_body(bool cube, BridgeError& err) {
  return guarded_err("lattice_sample_body", err, [&]() -> ImportedMesh {
    topopt::LatticeSampleSpec spec;
    spec.shape = cube ? "cube" : "coupon";
    return to_imported(topopt::lattice_sample_body(spec), nullptr, 0);
  });
}

ImportedMesh import_step(const std::string& path, double linear_deflection,
                         BridgeError& err) {
#ifdef TOPOPT_BRIDGE_HAS_OCCT
  return guarded_err("import_step", err, [&]() -> ImportedMesh {
    topopt::StepTessellation tess;
    if (linear_deflection > 0.0) tess.linear_deflection = linear_deflection;
    topopt::StepModel model = topopt::import_step_file(path, tess);
    return to_imported(model.mesh, &model.triangle_face, model.face_count,
                       &model.faces);
  });
#else
  (void)path;
  (void)linear_deflection;
  err.ok = false;
  err.message =
      "STEP import requires OpenCASCADE, which is not available on this platform";
  return ImportedMesh{};
#endif
}

// --- handoff 134: the one part-import entry point ---------------------------

ImportedMesh import_part(const std::string& path, double linear_deflection,
                         BridgeError& err) {
  return guarded_err("import_part", err, [&]() -> ImportedMesh {
    // Resolve the face-overrides sidecar (handoff 2026-07-24): segment at the
    // user's tuned threshold and append their painted pseudo-faces, so the faces
    // the app draws and picks are EXACTLY the ones a re-import (live tagging, the
    // run) will resolve. With no sidecar this is byte-for-byte the plain import.
    const topopt::FaceOverrides ov =
        topopt::load_face_overrides(topopt::face_overrides_sidecar_path(path));
    topopt::PartOptions opts;
    opts.segmentation = topopt::segment_options_from(ov);
    if (linear_deflection > 0.0) opts.tessellation.linear_deflection = linear_deflection;
    topopt::PartModel p = topopt::import_part(path, opts);
    topopt::apply_face_overrides(p.model, ov);
    ImportedMesh out = to_imported(p.model.mesh, &p.model.triangle_face,
                                   p.model.face_count, &p.model.faces);
    out.pseudo_faces = p.pseudo_faces;
    return out;
  });
}

PartDiagnostics inspect_part(const std::string& path, BridgeError& err) {
  return guarded_err("inspect_part", err, [&]() -> PartDiagnostics {
    PartDiagnostics d;
    const topopt::PartInspection insp = topopt::inspect_part_file(path);
    d.checked = insp.checked;
    d.acceptable = insp.acceptable;
    for (const auto defect : insp.defects) {
      int code = 0;
      switch (defect) {
        case topopt::PartDefect::EmptyMesh: code = 0; break;
        case topopt::PartDefect::NonManifoldEdges: code = 1; break;
        case topopt::PartDefect::OpenBoundary: code = 2; break;
        case topopt::PartDefect::NonOrientable: code = 3; break;
        case topopt::PartDefect::ZeroThickness: code = 4; break;
      }
      d.defects.push_back(static_cast<int32_t>(code));
      d.defect_text.push_back(topopt::describe_defect(defect));
    }
    d.boundary_edges = static_cast<int32_t>(insp.boundary_edges);
    d.non_manifold_edges = static_cast<int32_t>(insp.non_manifold_edges);
    d.degenerate_triangles = static_cast<int32_t>(insp.degenerate_triangles);
    d.welded_vertices = static_cast<int32_t>(insp.welded_vertices);
    d.flipped_triangles = static_cast<int32_t>(insp.flipped_triangles);
    d.removed_duplicate_triangles =
        static_cast<int32_t>(insp.removed_duplicate_triangles);
    d.filled_holes = static_cast<int32_t>(insp.filled_holes);
    d.filled_hole_triangles = static_cast<int32_t>(insp.filled_hole_triangles);
    d.volume = insp.volume;
    d.bbox_min[0] = insp.bbox_min.x;
    d.bbox_min[1] = insp.bbox_min.y;
    d.bbox_min[2] = insp.bbox_min.z;
    d.bbox_max[0] = insp.bbox_max.x;
    d.bbox_max[1] = insp.bbox_max.y;
    d.bbox_max[2] = insp.bbox_max.z;
    return d;
  });
}

void write_face_overrides(const std::string& model_path,
                          const FaceOverridesInput& input, BridgeError& err) {
  guarded_err("write_face_overrides", err, [&]() {
    topopt::FaceOverrides ov;
    ov.dihedral_threshold_deg = input.dihedral_deg;
    ov.planar_region_cone_deg = input.cone_deg;
    // Unflatten paint_indices by paint_sizes into one triangle set per face.
    std::size_t cursor = 0;
    for (const int32_t sz : input.paint_sizes) {
      if (sz <= 0) throw std::invalid_argument("write_face_overrides: bad paint size");
      std::vector<int> set;
      set.reserve(static_cast<std::size_t>(sz));
      for (int32_t k = 0; k < sz; ++k) {
        if (cursor >= input.paint_indices.size())
          throw std::invalid_argument(
              "write_face_overrides: paint_indices shorter than paint_sizes");
        set.push_back(static_cast<int>(input.paint_indices[cursor++]));
      }
      ov.paint_faces.push_back(std::move(set));
    }
    const std::string path = topopt::face_overrides_sidecar_path(model_path);
    if (ov.empty())
      std::remove(path.c_str());  // cleared paint: don't leave a stale sidecar
    else
      topopt::save_face_overrides(path, ov);
  });
}

void rescale_part(const std::string& in_path, const std::string& out_path,
                  double scale, BridgeError& err) {
  guarded_err("rescale_part", err,
              [&]() { topopt::rescale_part_file(in_path, out_path, scale); });
}

void export_stl(const std::string& path, const ImportedMesh& mesh,
                BridgeError& err) {
  guarded_err("export_stl", err,
              [&]() { topopt::write_stl_file(path, from_imported(mesh)); });
}

VoxelSummary voxelize_mesh(const std::string& path, int resolution,
                           BridgeError& err) {
  return guarded_err("voxelize_mesh", err, [&]() -> VoxelSummary {
    VoxelSummary s;
    topopt::TriangleMesh mesh = import_any(path);
    topopt::VoxelGrid g = topopt::voxelize(mesh, resolution);
    s.nx = g.nx;
    s.ny = g.ny;
    s.nz = g.nz;
    s.spacing = g.spacing;
    s.solid_voxels = static_cast<int64_t>(g.solid_count());
    return s;
  });
}

// Handoff 134: no longer OCCT-gated. `import_part_file` serves STEP, STL and
// 3MF alike, and the core's tag_step_face is OCCT-free (src/io/face_tag.cpp),
// so a mesh part can be tagged on a slice with no OCCT at all. A .step path on
// such a slice still fails — with the core's own "requires OpenCASCADE"
// message, raised from import_part_file and surfaced through `err`.
int64_t tag_step_face(const std::string& step_path, int face_id,
                      bool as_fixture, int resolution, BridgeError& err) {
  return guarded_err("tag_step_face", err, [&]() -> int64_t {
    topopt::StepModel model = topopt::import_part_file_resolved(step_path);
    topopt::VoxelGrid g = topopt::voxelize(model.mesh, resolution);
    const topopt::VoxelTag tag =
        as_fixture ? topopt::VoxelTag::Fixture : topopt::VoxelTag::Load;
    // TO rebuild stage 1: the stage switch picks today's voxel rule or the drawn face.
    return static_cast<int64_t>(topopt::tag_face_by_stage(g, model, face_id, tag));
  });
}

// Handoff 134: no longer OCCT-gated — same reasoning as tag_step_face above.
int64_t mask_step_face(const std::string& step_path, int face_id,
                       int mask_value, int depth_voxels, int resolution,
                       BridgeError& err) {
  return guarded_err("mask_step_face", err, [&]() -> int64_t {
    if (mask_value < 0 || mask_value > 2)
      throw std::invalid_argument(
          "mask_value must be 0 (Active), 1 (FrozenSolid), or 2 (FrozenVoid)");
    topopt::StepModel model = topopt::import_part_file_resolved(step_path);
    topopt::VoxelGrid g = topopt::voxelize(model.mesh, resolution);
    topopt::DesignMask mask = topopt::make_active_mask(g);
    const auto mv = static_cast<topopt::MaskValue>(mask_value);
    // TO rebuild stage 1: the run freezes by true distance (mm) with the switch on.
    return static_cast<int64_t>(topopt::mask_face_by_stage(
        g, model, face_id, mv, depth_voxels, depth_voxels * g.spacing, mask));
  });
}

bool face_slab_preview(const std::string& step_path, FaceSlabPreview& io,
                       int resolution, BridgeError& err) {
  return guarded("face_slab_preview", [&]() -> bool {
    const std::vector<int32_t>& face_ids = io.face_ids;
    const std::vector<double>& depths_mm = io.depths_mm;
    std::vector<int64_t>& voxels_out = io.voxels;
    voxels_out.clear();
    io.spacing_mm = 0.0;
    if (face_ids.size() != depths_mm.size())
      throw std::invalid_argument(
          "face_slab_preview: depths_mm must be parallel to face_ids");
    topopt::StepModel model = topopt::import_part_file_resolved(step_path);
    topopt::VoxelGrid g = topopt::voxelize(model.mesh, resolution);
    io.spacing_mm = g.spacing;
    voxels_out.reserve(face_ids.size());
    for (std::size_t i = 0; i < face_ids.size(); ++i) {
      const int fid = face_ids[i];
      if (fid < 0 || fid >= model.face_count) { voxels_out.push_back(0); continue; }
      // The SAME conversion build_production_loadcase uses — round to layers,
      // floor at 1 — so the previewed number is the number the run will freeze.
      const int depth_vox = std::max(
          1, static_cast<int>(std::lround(depths_mm[i] / g.spacing)));
      topopt::DesignMask one = topopt::make_active_mask(g);
      // TO rebuild stage 1: layers on today's path, the mm asked with the switch on.
      voxels_out.push_back(static_cast<int64_t>(topopt::mask_face_by_stage(
          g, model, fid, topopt::MaskValue::FrozenSolid, depth_vox, depths_mm[i], one)));
    }
    return true;
  }, [&](const std::string& why) -> bool {
    err.ok = false;
    err.message = why;
    io.voxels.clear();
    return false;
  });
}

OptimizeResult run_minimize_plastic(const std::string& stl_path,
                                    const std::string& material_name,
                                    const std::string& materials_path,
                                    const std::string& rules_path,
                                    int resolution, ProgressFn progress,
                                    void* ctx, const bool* cancel_flag,
                                    VariantFn variant_fn, void* variant_ctx,
                                    double calm_weight, double calm_length_mm,
                                    BridgeError& err) {
  return guarded_err("run_minimize_plastic", err, [&]() -> OptimizeResult {
    OptimizeResult result;
    bridge_log("selfweight: ENTER res=" + std::to_string(resolution) +
               " path='" + stl_path + "'");
    // Part -> voxel grid.
    topopt::TriangleMesh mesh = import_any(stl_path);
    topopt::VoxelGrid grid = topopt::voxelize(mesh, resolution);
    bridge_log("selfweight: voxelized " + grid_summary(grid));

    // Mounting face: the minimum-x boundary. Tag its solid voxels Fixture and
    // clamp every node on the i == 0 plane in all three DOFs (the same clamped-
    // root cantilever the M3/M5.3 optimizer tests build in code).
    for (int k = 0; k < grid.nz; ++k)
      for (int j = 0; j < grid.ny; ++j)
        if (grid.solid(0, j, k)) grid.set_tag(0, j, k, topopt::VoxelTag::Fixture);

    std::vector<topopt::DirichletBC> bcs;
    for (int c = 0; c <= grid.nz; ++c)
      for (int b = 0; b <= grid.ny; ++b) {
        const int n = topopt::fea_node_index(grid, 0, b, c);
        bcs.push_back({n, 0, 0.0});
        bcs.push_back({n, 1, 0.0});
        bcs.push_back({n, 2, 0.0});
      }

    // Material + rules.
    topopt::MaterialLibrary lib = topopt::load_materials_file(materials_path);
    auto it = lib.find(material_name);
    if (it == lib.end()) {
      err.ok = false;
      err.message = "material not found: " + material_name;
      return OptimizeResult{};
    }
    topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);

    // Progress + cancellation wiring (M7.0a). The forwarder mirrors the caller's
    // bool flag into an atomic the driver polls, and relays the payload to the
    // Swift function pointer.
    std::atomic<bool> cancelled{cancel_flag != nullptr && *cancel_flag};
    topopt::MinimizePlasticOptions opts;
    opts.cancel = &cancelled;
    // Shared production solver config (matrix-free multigrid + Galerkin cache +
    // physical min-feature + projection): ONE place the bridge and topopt-cli
    // both call, so they cannot drift into producing different parts (handoff
    // 093). The self-weight LOAD CASE (gravity, ladder, keyframes) is set below.
    topopt::configure_production_options(opts);
    // ── ★ THE PARAMETRIC LEVEL SET IS THE APP'S OPTIMISER (task
    // 2026-08-10-plsm-production, maintainer request) ───────────────────────
    //
    // The FRONT-END runs the parametric level set and nothing else: the design
    // variable is a vector of RBF coefficients and the voxel field is a value of
    // the analytic function they define (topopt/plsm.hpp). PR 324 measured it
    // from a plain array of holes, with SIMP nowhere in the pipeline, beating
    // his shipped rung 0.68 on margin and peak stress and certifying.
    //
    // ★ THIS IS AN APP DECISION, NOT A CORE DEFAULT, AND THE DISTINCTION IS
    // LOAD-BEARING. `MinimizePlasticOptions::plsm.mode` defaults to Off and
    // `configure_production_options` does NOT touch it, so `topopt-cli` and
    // every existing job document still run SIMP and are byte-for-byte what they
    // were — which is what that task's R1 checks by stash-rebuild checksum. The
    // front-end opts IN, here.
    //
    // ★ AND IT IS MIRRORED IN RemoteRunner.buildJobJSON, WHICH SENDS
    // "plsm": {"enabled": true} TO THE WORKER. The two MUST move together: the
    // on-device path and the LAN path have to produce the same part, and this
    // codebase has already paid for one drift between them. If you change this
    // line, change that one in the same commit — the same rule
    // `bake_build_orientation` below carries.
    //
    // Everything else is left at PlsmOptions' own defaults ON PURPOSE. The knot
    // spacing in particular is NOT set: leaving it at zero is what asks for
    // `plsm_knots_for_grid`, the production rule that derives the spacing from
    // the grid's own voxel size, PER AXIS. Naming three numbers here would pin
    // the feature scale to one resolution and would be a second opinion about a
    // rule core already owns.
    opts.plsm.mode = topopt::PlsmMode::Parametric;
    arm_plsm_calm(opts.plsm, calm_weight, calm_length_mm);  // ★ release 27: the Calm surface
    // ── BAKING IS OFF ON THE ON-DEVICE PATH, DELIBERATELY (handoff
    // 2026-08-01-bake-build-orientation) ────────────────────────────────────
    // The core's default is "auto": with no declared build direction it CHOOSES
    // one and rotates the EXPORTED geometry onto it. This bridge does not write
    // an exported file — it hands `variant.v3.mesh` back to Swift in MODEL
    // coordinates, to be drawn under the model-frame gravity arrow, design box,
    // clearances and field overlays. Inheriting "auto" here would certify an
    // orientation while returning geometry that does not carry it: the exact
    // "the number describes a different object than the file" failure this
    // project has spent weeks eliminating, reintroduced from the other side.
    // So the on-device path asks for the pre-bake pipeline explicitly and stays
    // byte-identical to PR 271. It matches what RemoteRunner sends, so the iPad
    // and the LAN worker still agree by construction. The fix is the same one:
    // make the viewer frame-aware, then drop this line in both places at once.
    opts.bake_build_orientation = topopt::BakeBuildOrientation::Off;
    // Self-weight body load in mm-MPa-consistent units. The material density from
    // materials.json is g/cm^3 and lengths are mm, so density*gravity must be in
    // N/mm^3: fold the g/cm^3 -> t/mm^3 factor (1e-9) into standard gravity in
    // mm/s^2, exactly as the CLI does (core/src/cli/run_job.cpp:
    // options.gravity = magnitude_mm_s2 * kGramPerCm3ToTonnePerMm3; job.hpp §109).
    // Without this the default opts.gravity (9.81, unconverted) makes the body
    // force ~1e6x too large, so every rung's margin collapses to ~0 and the whole
    // ladder is (wrongly) rejected on strength. Direction: gravity pulls -Z.
    constexpr double kGramPerCm3ToTonnePerMm3 = 1e-9;
    opts.gravity = 9810.0 * kGramPerCm3ToTonnePerMm3;
    opts.gravity_direction = topopt::Vec3{0.0, 0.0, -1.0};
    opts.volume_fraction_ladder = reduction_ladder();  // recommendation-driven variants
    opts.keyframe_count = 12;   // optimization-history playback (viz only)
    // The forwarder relays the payload to the caller's function pointer FIRST,
    // then mirrors the caller's bool flag into the atomic the driver polls at
    // the start of the next OC iteration. Calling progress first means a cancel
    // raised from within the callback is honoured on the very next iteration.
    opts.progress = [&](std::size_t rung_index, std::size_t rung_count,
                        int iteration) {
      if (progress != nullptr)
        progress(ctx, static_cast<uint64_t>(rung_index),
                 static_cast<uint64_t>(rung_count), iteration);
      if (cancel_flag != nullptr && *cancel_flag) cancelled.store(true);
    };

    DisplaySurface surface{&mesh, nullptr, nullptr};  // ★ stage 3: the STL itself
    // release 27 phase B: the neck floor's line, as the CLI reads it (no box, no keeps here)
    surface.neck_line_mm = display_neck_line_mm(opts.wall_line_width_outer_mm, opts.wall_line_width_mm);
    set_variant_stream(opts, grid, variant_fn, variant_ctx, surface);  // progressive results
    // Gate diagnosis material lever (READ ONLY); `lib` outlives the call below.
    opts.material_catalog = &lib;

    bridge_log("selfweight: entering minimize_plastic (solver=MultigridCG_Matfree) " +
               grid_summary(grid) + " dirichlet_bcs=" + std::to_string(bcs.size()));
    topopt::MinimizePlasticResult mp =
        topopt::minimize_plastic(grid, it->second, material_name, bcs, rules, opts);
    result = to_optimize_result(mp, grid, surface);
    bridge_log("selfweight: minimize_plastic returned variants=" +
               std::to_string(result.variants.size()) +
               " accepted=" + std::to_string(result.accepted_count));
    return result;
  });
}

// ── ★ A STANDALONE CERTIFICATION MUST NOT DEPEND ON WHAT SOLVED BEFORE IT ──
// (task 2026-08-10-plsm-production.)
//
// THE BUG THIS FIXES, which CI caught and which is a genuine correctness defect
// rather than a test artefact: `ProjectStoreSidecarTests.testQ3...` runs the SAME
// analysis twice in one process and asserts the results are bit-identical. They
// were not — 1.4e-09 on max stress, 5.7e-10 on margin.
//
// THE CAUSE. The Krylov recycle basis is THREAD-LOCAL AND STICKY ACROSS SOLVES
// (fea.hpp: "the driver resets it at each run/rung boundary with
// fea_reset_krylov_recycle_space()"). `minimize_plastic` does exactly that at run
// start (minimize_plastic.cpp:538), so the OPTIMIZE path is protected. The
// STANDALONE ANALYSIS path had no such reset and no solver isolation, so the
// second analysis in a process starts from the subspace the first one harvested,
// takes a different Krylov route, and lands somewhere else inside the same
// tolerance. In a fresh process the first analysis has no basis to inherit, which
// is why the test passes in isolation and fails in a full suite.
//
// ★ WHY THE RESET IS HERE AND NOT IN `analyze_fixed_design`. That function serves
// BOTH the standalone analysis and the per-rung certification inside
// minimize_plastic, and the per-rung one runs while the trajectory is deliberately
// BUILDING a recycle basis across iterations. Resetting there would throw away
// the basis the optimiser is paying for and change the optimize path's numbers and
// speed — a much larger blast radius than the defect. The app's contract is that
// pressing RUN SIM twice gives the same answer; this is the narrowest place that
// makes it true.
//
// ★ WHY A RESET AND NOT `ScopedLadderSolverIsolation`'s disable-and-restore. In a
// fresh process the first analysis already runs with an EMPTY basis, so a reset
// makes every analysis behave like that first one — no change to the reference
// behaviour, only the removal of cross-call carry-over. Disabling recycling
// outright would change the first call too, and with it every pinned expectation
// in the app suite, for no gain.
void isolate_standalone_certification() {
  topopt::fea_reset_krylov_recycle_space();
}

AnalyzeResult analyze_selfweight(const std::string& model_path,
                                 const std::string& analyze_mesh_path,
                                 const std::string& material_name,
                                 const std::string& materials_path,
                                 const std::string& rules_path, int resolution,
                                 double margin_stop, BridgeError& err) {
  return guarded_err("analyze_selfweight", err, [&]() -> AnalyzeResult {
    isolate_standalone_certification();
    AnalyzeResult result;
    bridge_log("analyze: ENTER res=" + std::to_string(resolution) + " model='" +
               model_path + "' mesh='" + analyze_mesh_path + "'");
    // Model -> grid; the minimum-x boundary slab is the mount (SAME clamp as
    // run_minimize_plastic, so the re-analysis and the run agree on the fixture).
    topopt::TriangleMesh model_mesh = import_any(model_path);
    topopt::VoxelGrid grid = topopt::voxelize(model_mesh, resolution);
    for (int k = 0; k < grid.nz; ++k)
      for (int j = 0; j < grid.ny; ++j)
        if (grid.solid(0, j, k)) grid.set_tag(0, j, k, topopt::VoxelTag::Fixture);
    std::vector<topopt::DirichletBC> bcs;
    for (int c = 0; c <= grid.nz; ++c)
      for (int b = 0; b <= grid.ny; ++b) {
        const int n = topopt::fea_node_index(grid, 0, b, c);
        bcs.push_back({n, 0, 0.0});
        bcs.push_back({n, 1, 0.0});
        bcs.push_back({n, 2, 0.0});
      }
    const double part_solid = static_cast<double>(grid.solid_count());

    topopt::MaterialLibrary lib = topopt::load_materials_file(materials_path);
    auto it = lib.find(material_name);
    if (it == lib.end()) {
      err.ok = false;
      err.message = "material not found: " + material_name;
      return AnalyzeResult{};
    }
    topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);
    const topopt::Material& material = it->second;

    // The FIXED design to analyse: the model solid, or an edited/smoothed mesh
    // re-voxelized onto the model's grid (so the clamp above still applies). The
    // occupancy carries the model's fixture tags forward.
    topopt::VoxelGrid design_grid = grid;
    if (!analyze_mesh_path.empty()) {
      topopt::TriangleMesh edited = import_any(analyze_mesh_path);
      design_grid = topopt::voxelize_onto_grid(edited, grid);
      for (std::size_t i = 0; i < design_grid.tags.size(); ++i)
        if (grid.tags[i] == topopt::VoxelTag::Fixture &&
            design_grid.tags[i] != topopt::VoxelTag::Empty)
          design_grid.tags[i] = topopt::VoxelTag::Fixture;
      result.analyzed_mesh = true;
      double v6 = 0.0;  // enclosed volume via the divergence theorem
      for (const auto& tri : edited.triangles) {
        const topopt::Vec3& a = edited.vertices[static_cast<std::size_t>(tri[0])];
        const topopt::Vec3& b = edited.vertices[static_cast<std::size_t>(tri[1])];
        const topopt::Vec3& c = edited.vertices[static_cast<std::size_t>(tri[2])];
        v6 += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) +
              a.z * (b.x * c.y - b.y * c.x);
      }
      result.mesh_mass_grams =
          material.density_g_cm3 * (std::fabs(v6) / 6.0) / 1000.0;
    }
    std::vector<double> density(design_grid.voxel_count(), 0.0);
    for (std::size_t i = 0; i < density.size(); ++i)
      if (design_grid.tags[i] != topopt::VoxelTag::Empty) density[i] = 1.0;

    // Self-weight load case + params in the same mm-MPa units run_minimize_plastic
    // uses. The production solver config supplies the cert tolerance / solver, so
    // the numbers match the optimizer's own certification path.
    constexpr double kGramPerCm3ToTonnePerMm3 = 1e-9;
    const double gravity = 9810.0 * kGramPerCm3ToTonnePerMm3;
    const topopt::Vec3 gdir{0.0, 0.0, -1.0};
    const topopt::Vec3 build_dir{0.0, 0.0, 1.0};
    const std::vector<topopt::NodalLoad> loads = topopt::self_weight_loads(
        design_grid, material.density_g_cm3, gravity, gdir);
    topopt::SimpParams params;
    params.youngs_modulus = material.youngs_modulus_mpa;
    params.poisson = material.poisson;
    params.penalty = 3.0;
    topopt::MinimizePlasticOptions opts;
    topopt::configure_production_options(opts);
    // ── BAKING IS OFF ON THE ON-DEVICE PATH, DELIBERATELY (handoff
    // 2026-08-01-bake-build-orientation) ────────────────────────────────────
    // The core's default is "auto": with no declared build direction it CHOOSES
    // one and rotates the EXPORTED geometry onto it. This bridge does not write
    // an exported file — it hands `variant.v3.mesh` back to Swift in MODEL
    // coordinates, to be drawn under the model-frame gravity arrow, design box,
    // clearances and field overlays. Inheriting "auto" here would certify an
    // orientation while returning geometry that does not carry it: the exact
    // "the number describes a different object than the file" failure this
    // project has spent weeks eliminating, reintroduced from the other side.
    // So the on-device path asks for the pre-bake pipeline explicitly and stays
    // byte-identical to PR 271. It matches what RemoteRunner sends, so the iPad
    // and the LAN worker still agree by construction. The fix is the same one:
    // make the viewer frame-aware, then drop this line in both places at once.
    opts.bake_build_orientation = topopt::BakeBuildOrientation::Off;
    // The gate knockdown posture (handoff 2026-07-26-post-merge-build-fix), built by
    // THE ONE builder (knockdown_spec_for) the CLI/worker uses (run_job.cpp) off the
    // SAME configure_production_options object, so the iPad and the Mac certify a part
    // under the IDENTICAL rule instead of by hand-copied field assignments that drift
    // (this call site is exactly where the post-merge break was: it kept passing a
    // bare scalar). width_aware defaults false (kProductionWidthAwareKnockdown OFF) →
    // the scalar f^1.5 gate, byte-identical to the pre-width bridge; if arming ever
    // flips, the bridge picks it up here because it reads the shared options object.
    const topopt::KnockdownSpec knockdown = topopt::knockdown_spec_for(opts);
    const bool load_path_ok =
        topopt::load_path_connected(design_grid, density, 0.5);

    const topopt::FixedDesignAnalysis a = topopt::analyze_fixed_design(
        design_grid, params, density, bcs, loads, material, build_dir,
        opts.simp.cg_tolerance, opts.simp.cg_max_iterations, opts.simp.solver,
        margin_stop, knockdown, load_path_ok, part_solid);

    result.accepted = a.accepted;
    result.non_convergent = a.non_convergent;
    result.margin_worst_case = a.margin.worst_case;
    result.margin_in_plane = a.margin.in_plane;
    result.margin_interlayer = a.margin.interlayer;
    result.margin_effective = a.margin_effective;
    result.margin_required = margin_stop;
    result.max_stress_mpa = a.max_von_mises;
    result.max_interlayer_tension_mpa = a.max_interlayer_tension;
    result.voxel_mass_grams = a.mass_grams;
    result.support_volume_voxels = a.support_volume_voxels;
    result.min_feature_violations = a.v3.min_feature_violations;
    result.grid_nx = design_grid.nx;
    result.grid_ny = design_grid.ny;
    result.grid_nz = design_grid.nz;
    result.grid_origin_x = design_grid.origin.x;
    result.grid_origin_y = design_grid.origin.y;
    result.grid_origin_z = design_grid.origin.z;
    result.spacing = design_grid.spacing;
    result.voxel_volume_mm3 = design_grid.voxel_volume();
    result.von_mises_field.assign(a.von_mises_field.begin(),
                                  a.von_mises_field.end());
    // ★★★ AND THE TENSOR — the input the ORGANIC tracer eigen-decomposes. Core has
    // computed it all along (`FixedDesignAnalysis::stress_tensor_field`); the analyze
    // path simply never carried it out, which is the last hop that kept organic off the
    // lattice STAGE. Six per voxel, Voigt [xx,yy,zz,xy,yz,zx], TRUE shear, MPa.
    result.stress_tensor_field.assign(a.stress_tensor_field.begin(),
                                      a.stress_tensor_field.end());
    result.displacement_field.assign(a.displacement_field.begin(),
                                     a.displacement_field.end());
    bridge_log("analyze: verdict=" +
               std::string(a.accepted ? "ACCEPTED" : "REJECTED") + " margin=" +
               std::to_string(a.margin.worst_case) + " minfeat=" +
               std::to_string(a.v3.min_feature_violations));
    return result;
  });
}

AnalyzeResult smooth_and_recertify_selfweight(
    const std::string& model_path, const std::string& input_mesh_path,
    const std::string& smoothed_out_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, double margin_stop, double strength, bool enforce_min_feature,
    const BridgeFreezeRegions& freeze, BridgeError& err) {
  return guarded_err("smooth_and_recertify_selfweight", err, [&]() -> AnalyzeResult {
    isolate_standalone_certification();
    bridge_log("smooth+recertify: ENTER strength=" + std::to_string(strength) +
               " mesh='" + input_mesh_path + "'");
    // The reference grid the smoother's min-feature constraint voxelizes against —
    // the SAME model grid analyze_selfweight re-certifies on (min-x mount slab).
    topopt::TriangleMesh model_mesh = import_any(model_path);
    topopt::VoxelGrid grid = topopt::voxelize(model_mesh, resolution);

    // Freeze regions: the mount slab (the clamped min-x face, always frozen) plus
    // every app-supplied bore / pad primitive, resolved to the exact predicate via
    // PR 190's ManualClearanceGeometry. These survive re-meshing (the smoothed mesh
    // carries no face ids).
    std::vector<topopt::ClearanceGeometry> regions;
    {
      topopt::ManualClearanceGeometry mount;
      mount.kind = topopt::ClearanceKind::Face;
      mount.origin = topopt::Vec3{grid.origin.x,
                                  grid.origin.y + 0.5 * grid.ny * grid.spacing,
                                  grid.origin.z + 0.5 * grid.nz * grid.spacing};
      mount.normal = topopt::Vec3{1.0, 0.0, 0.0};  // into the part
      mount.half_u_mm = grid.ny * grid.spacing;
      mount.half_w_mm = grid.nz * grid.spacing;
      topopt::ClearanceParams mp;
      mp.kind = topopt::ClearanceKind::Face;
      mp.slab_depth_mm = grid.spacing;
      const topopt::ClearanceGeometry mg =
          topopt::resolve_clearance_manual(mount, mp);
      if (mg.valid) regions.push_back(mg);
    }
    for (std::size_t g = 0; g < freeze.kind.size(); ++g) {
      topopt::ManualClearanceGeometry mgeo;
      topopt::ClearanceParams p;  // zero margins: freeze the true bore / pad
      const bool bolt = freeze.kind[g] == 0;
      mgeo.kind = p.kind =
          bolt ? topopt::ClearanceKind::Bolt : topopt::ClearanceKind::Face;
      auto tri = [&](const std::vector<double>& v) {
        return topopt::Vec3{v[3 * g], v[3 * g + 1], v[3 * g + 2]};
      };
      if (bolt) {
        mgeo.axis_point = tri(freeze.axis_point);
        mgeo.axis_dir = tri(freeze.axis_dir);
        mgeo.radius_mm = freeze.radius_mm[g];
        mgeo.half_length_mm = freeze.half_length_mm[g];
      } else {
        mgeo.origin = tri(freeze.origin);
        mgeo.normal = tri(freeze.normal);
        mgeo.half_u_mm = freeze.half_u_mm[g];
        mgeo.half_w_mm = freeze.half_w_mm[g];
        p.slab_depth_mm = grid.spacing;
      }
      const topopt::ClearanceGeometry cg =
          topopt::resolve_clearance_manual(mgeo, p);
      if (cg.valid) regions.push_back(cg);
    }

    topopt::TriangleMesh input = import_any(input_mesh_path);
    topopt::TaubinParams params = topopt::taubin_params_for_strength(strength);
    topopt::SmoothConstraints c;
    c.freeze_regions = std::move(regions);
    c.min_feature_grid = &grid;
    c.enforce_min_feature = enforce_min_feature;
    const topopt::SmoothResult sr =
        topopt::constrained_taubin_smooth(input, params, c);
    topopt::write_stl_file(smoothed_out_path, sr.mesh);

    // Re-certify the SMOOTHED mesh (single source of truth: same path the plain
    // analyze uses, so the numbers are the smoothed geometry's).
    AnalyzeResult result = analyze_selfweight(
        model_path, smoothed_out_path, material_name, materials_path, rules_path,
        resolution, margin_stop, err);
    if (!err.ok) return result;

    const topopt::SmoothStats& s = sr.stats;
    result.smoothed = true;
    result.smooth_strength = strength;
    result.smooth_pairs_requested = s.requested_pairs;
    result.smooth_pairs_applied = s.applied_pairs;
    result.frozen_vertices = static_cast<int64_t>(s.frozen_vertices);
    result.total_vertices = static_cast<int64_t>(s.total_vertices);
    result.volume_before_mm3 = s.volume_before_mm3;
    result.volume_after_mm3 = s.volume_after_mm3;
    result.volume_drift_fraction = s.volume_drift_fraction;
    result.volume_drift_bound = s.volume_drift_bound;
    result.min_feature_baseline = s.min_feature_baseline;
    result.min_feature_limited = s.min_feature_limited;
    result.smoothed_mesh_path = smoothed_out_path;
    bridge_log("smooth+recertify: pairs=" + std::to_string(s.applied_pairs) + "/" +
               std::to_string(s.requested_pairs) + " frozen=" +
               std::to_string(s.frozen_vertices) + " drift=" +
               std::to_string(s.volume_drift_fraction));
    return result;
  });
}

namespace {
// Exact freeze predicates for the smoother from a model's B-rep faces (bridge twin
// of run_job's freeze_regions_from_faces): a cylindrical face → a Bolt bore (keep
// the hole circular), a planar face → a Face pad (keep the mounting face flat).
// Used to freeze the loadcase's anchor and load faces so the clamp and the traction
// stay attached to bit-identical solid across the re-voxelization. Non-plane/-cyl
// (or pseudo-)faces that do not resolve are simply skipped — the app's own `freeze`
// primitives plus the Fixture/Load retag below still keep the surfaces attached.
std::vector<topopt::ClearanceGeometry> freeze_regions_from_model_faces(
    const topopt::StepModel& model, const std::vector<int>& face_ids, double spacing) {
  std::vector<topopt::ClearanceGeometry> regions;
  for (const int fid : face_ids) {
    if (fid < 0 || fid >= model.face_count) continue;
    const topopt::StepFaceInfo& face = model.faces[static_cast<std::size_t>(fid)];
    topopt::ClearanceParams p;
    if (face.kind == topopt::StepSurfaceKind::Cylinder) {
      p.kind = topopt::ClearanceKind::Bolt;
    } else if (face.kind == topopt::StepSurfaceKind::Plane) {
      p.kind = topopt::ClearanceKind::Face;
      p.slab_depth_mm = spacing;
    } else {
      continue;
    }
    const topopt::ClearanceGeometry g =
        topopt::resolve_clearance_from_face(model, fid, p);
    if (g.valid) regions.push_back(g);
  }
  return regions;
}

// THE ONE freeze-region set for the loadcase smoothing path (handoff
// 2026-08-02-smoothing-page). Factored out of smooth_and_recertify_loadcase so
// that the mask the page asks for BEFORE painting and the mask the smoother
// applies WHILE smoothing are literally the same list, resolved by the same code
// — not two implementations that agree today. The structural regions (the load
// case's anchors and load faces) come first, then every app-supplied
// bore/pad/protect primitive, all as exact predicates that survive re-meshing.
std::vector<topopt::ClearanceGeometry> loadcase_freeze_regions(
    const topopt::StepModel& model, const topopt::ProductionLoadCase& lc,
    const BridgeFreezeRegions& freeze, double spacing) {
  std::vector<topopt::ClearanceGeometry> regions;
  {
    std::vector<int> structural = lc.anchor_face_ids;
    for (const auto& g : lc.load_groups)
      for (const int fid : g.face_ids) structural.push_back(fid);
    for (auto& r : freeze_regions_from_model_faces(model, structural, spacing))
      regions.push_back(std::move(r));
  }
  for (std::size_t g = 0; g < freeze.kind.size(); ++g) {
    topopt::ManualClearanceGeometry mgeo;
    topopt::ClearanceParams p;  // zero margins: freeze the true bore / pad
    const bool bolt = freeze.kind[g] == 0;
    mgeo.kind = p.kind =
        bolt ? topopt::ClearanceKind::Bolt : topopt::ClearanceKind::Face;
    auto tri = [&](const std::vector<double>& v) {
      return topopt::Vec3{v[3 * g], v[3 * g + 1], v[3 * g + 2]};
    };
    if (bolt) {
      mgeo.axis_point = tri(freeze.axis_point);
      mgeo.axis_dir = tri(freeze.axis_dir);
      mgeo.radius_mm = freeze.radius_mm[g];
      mgeo.half_length_mm = freeze.half_length_mm[g];
    } else {
      mgeo.origin = tri(freeze.origin);
      mgeo.normal = tri(freeze.normal);
      mgeo.half_u_mm = freeze.half_u_mm[g];
      mgeo.half_w_mm = freeze.half_w_mm[g];
      p.slab_depth_mm = spacing;
    }
    const topopt::ClearanceGeometry cg =
        topopt::resolve_clearance_manual(mgeo, p);
    if (cg.valid) regions.push_back(cg);
  }
  return regions;
}

// The freeze tolerance the smoother itself derives (smooth.cpp): 0.75 × the
// reference grid spacing. Named here so the mask the page shows and the mask the
// smoother applies cannot drift apart.
double smoother_freeze_tol(double spacing) { return 0.75 * spacing; }
}  // namespace

AnalyzeResult analyze_loadcase(const std::string& model_path,
                               const std::string& analyze_mesh_path,
                               const std::string& material_name,
                               const std::string& materials_path,
                               const std::string& rules_path, int resolution,
                               const BridgeLoadCase& load_case, BridgeError& err) {
  return guarded_err("analyze_loadcase", err, [&]() -> AnalyzeResult {
    isolate_standalone_certification();
    AnalyzeResult result;
    bridge_log("analyze_loadcase: ENTER res=" + std::to_string(resolution) +
               " model='" + model_path + "' mesh='" + analyze_mesh_path + "'");
    topopt::StepModel model = topopt::import_part_file_resolved(model_path);
    const topopt::ProductionLoadCase lc =
        production_loadcase_from_bridge(load_case, model);
    topopt::ProductionRunSetup setup =
        topopt::build_production_loadcase(model, resolution, lc);
    // Baking OFF on the on-device path, for the reason stated at the optimize
    // site above: this bridge returns MODEL-frame geometry and writes no
    // exported file, so a chosen-and-baked orientation would certify something
    // the returned mesh does not carry (handoff 2026-08-01-bake-build-orientation).
    setup.options.bake_build_orientation = topopt::BakeBuildOrientation::Off;
    if (setup.options.external_loads.empty()) {
      err.ok = false;
      // Composed from the per-group reports (core, PR 261) so the refusal names
      // WHICH group resolved to nothing and WHY (zero force / zero tagged /
      // unresolvable), instead of the old generic one-liner. Same loudness,
      // same condition — only the sim framing is the bridge's own.
      err.message = "analyze: the declared load case produced NO external load — " +
                    topopt::no_external_load_message(setup, resolution) +
                    " — nothing to certify under";
      return AnalyzeResult{};
    }
    topopt::VoxelGrid& model_grid = setup.grid;
    const double part_solid = static_cast<double>(model_grid.solid_count());

    topopt::MaterialLibrary lib = topopt::load_materials_file(materials_path);
    auto it = lib.find(material_name);
    if (it == lib.end()) {
      err.ok = false;
      err.message = "material not found: " + material_name;
      return AnalyzeResult{};
    }
    const topopt::Material& material = it->second;

    // The FIXED design to analyse: the model solid, or an edited/smoothed mesh
    // re-voxelized onto the model grid (so the anchors' clamp and the traction's
    // node set still apply). Carry both Fixture AND Load tags forward.
    topopt::VoxelGrid design_grid = model_grid;
    if (!analyze_mesh_path.empty()) {
      topopt::TriangleMesh edited = import_any(analyze_mesh_path);
      design_grid = topopt::voxelize_onto_grid(edited, model_grid);
      for (std::size_t i = 0; i < design_grid.tags.size(); ++i) {
        if (model_grid.tags[i] == topopt::VoxelTag::Fixture &&
            design_grid.tags[i] != topopt::VoxelTag::Empty)
          design_grid.tags[i] = topopt::VoxelTag::Fixture;
        else if (model_grid.tags[i] == topopt::VoxelTag::Load)
          design_grid.tags[i] = topopt::VoxelTag::Load;
      }
      result.analyzed_mesh = true;
      double v6 = 0.0;
      for (const auto& tri : edited.triangles) {
        const topopt::Vec3& a = edited.vertices[static_cast<std::size_t>(tri[0])];
        const topopt::Vec3& b = edited.vertices[static_cast<std::size_t>(tri[1])];
        const topopt::Vec3& c = edited.vertices[static_cast<std::size_t>(tri[2])];
        v6 += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) +
              a.z * (b.x * c.y - b.y * c.x);
      }
      result.mesh_mass_grams =
          material.density_g_cm3 * (std::fabs(v6) / 6.0) / 1000.0;
    }
    std::vector<double> density(design_grid.voxel_count(), 0.0);
    int64_t solid_voxels = 0;
    for (std::size_t i = 0; i < density.size(); ++i)
      if (design_grid.tags[i] != topopt::VoxelTag::Empty) {
        density[i] = 1.0;
        ++solid_voxels;
      }
    result.solid_voxels = solid_voxels;

    topopt::SimpParams params;
    params.youngs_modulus = material.youngs_modulus_mpa;
    params.poisson = material.poisson;
    params.penalty = 3.0;
    const topopt::Vec3 gdir = setup.options.gravity_direction;
    const double gn =
        std::sqrt(gdir.x * gdir.x + gdir.y * gdir.y + gdir.z * gdir.z);
    const topopt::Vec3 build_dir =
        gn > 0.0 ? topopt::Vec3{-gdir.x / gn, -gdir.y / gn, -gdir.z / gn}
                 : topopt::Vec3{0.0, 0.0, 1.0};
    const topopt::KnockdownSpec knockdown =
        topopt::knockdown_spec_for(setup.options);
    const bool load_path_ok =
        topopt::load_path_connected(design_grid, density, 0.5);

    const topopt::FixedDesignAnalysis a = topopt::analyze_fixed_design(
        design_grid, params, density, setup.bcs, setup.options.external_loads,
        material, build_dir, setup.options.simp.cg_tolerance,
        setup.options.simp.cg_max_iterations, setup.options.simp.solver,
        setup.options.margin_stop, knockdown, load_path_ok, part_solid);

    result.accepted = a.accepted;
    result.non_convergent = a.non_convergent;
    result.margin_worst_case = a.margin.worst_case;
    result.margin_in_plane = a.margin.in_plane;
    result.margin_interlayer = a.margin.interlayer;
    result.margin_effective = a.margin_effective;
    result.margin_required = setup.options.margin_stop;
    result.max_stress_mpa = a.max_von_mises;
    result.max_interlayer_tension_mpa = a.max_interlayer_tension;
    result.voxel_mass_grams = a.mass_grams;
    result.support_volume_voxels = a.support_volume_voxels;
    result.min_feature_violations = a.v3.min_feature_violations;
    result.grid_nx = design_grid.nx;
    result.grid_ny = design_grid.ny;
    result.grid_nz = design_grid.nz;
    result.grid_origin_x = design_grid.origin.x;
    result.grid_origin_y = design_grid.origin.y;
    result.grid_origin_z = design_grid.origin.z;
    result.spacing = design_grid.spacing;
    result.voxel_volume_mm3 = design_grid.voxel_volume();
    result.von_mises_field.assign(a.von_mises_field.begin(),
                                  a.von_mises_field.end());
    // ★★★ AND THE TENSOR — the input the ORGANIC tracer eigen-decomposes. Core has
    // computed it all along (`FixedDesignAnalysis::stress_tensor_field`); the analyze
    // path simply never carried it out, which is the last hop that kept organic off the
    // lattice STAGE. Six per voxel, Voigt [xx,yy,zz,xy,yz,zx], TRUE shear, MPa.
    result.stress_tensor_field.assign(a.stress_tensor_field.begin(),
                                      a.stress_tensor_field.end());
    result.displacement_field.assign(a.displacement_field.begin(),
                                     a.displacement_field.end());
    bridge_log("analyze_loadcase: verdict=" +
               std::string(a.non_convergent ? "NON_CONVERGENT"
                                            : (a.accepted ? "ACCEPTED" : "REJECTED")) +
               " margin=" + std::to_string(a.margin.worst_case) + " required=" +
               std::to_string(setup.options.margin_stop));
    return result;
  });
}

// THE LIVE BRUSH PREVIEW — see the header for what it deliberately leaves out
// and why (task 2026-08-04-variant-volume-fraction-mismatch, failure C).
//
// ONE BODY, TWO DOORS (task 2026-08-08, S1b). The path-taking entry point and
// the in-memory one differ ONLY in where the input mesh comes from; everything
// after that is this function. Written this way on purpose: two copies of the
// smoothing call would be two places for the preview the page draws and the
// preview a test takes to drift apart.
// Throws through to the exported caller's guard (no catch of its own).
static BridgeSmoothPreview smooth_brush_preview_impl(
    const topopt::TriangleMesh& input, double strength,
    const BridgeVertexWeights& brush, double import_seconds, BridgeError& err) {
  BridgeSmoothPreview out;
  const auto t0 = std::chrono::steady_clock::now();
  out.seconds_import = import_seconds;
  if (!brush.weight.empty() && brush.weight.size() != input.vertices.size()) {
    err.ok = false;
    err.message =
        "smooth preview: the brush has " +
        std::to_string(brush.weight.size()) + " weights but the mesh has " +
        std::to_string(input.vertices.size()) +
        " vertices — refusing rather than weighting the wrong vertices";
    return BridgeSmoothPreview{};
  }
  topopt::SmoothConstraints c;
  // No freeze REGIONS and no grid: the caller has already resolved the freeze
  // mask (smooth_freeze_mask) and hands frozen vertices in as weight 0, which
  // the smoother copies verbatim on the identical code path. Re-resolving the
  // predicates here would mean importing the model and voxelizing it on every
  // stroke, which is exactly the cost this seam exists to avoid.
  c.enforce_min_feature = false;
  c.min_feature_grid = nullptr;
  c.vertex_weight = brush.weight;
  const topopt::SmoothResult sr = topopt::constrained_taubin_smooth(
      input, topopt::taubin_params_for_strength(strength), c);

  out.total_vertices = static_cast<int64_t>(sr.mesh.vertices.size());
  out.vertices.reserve(sr.mesh.vertices.size() * 3);
  for (std::size_t v = 0; v < sr.mesh.vertices.size(); ++v) {
    const topopt::Vec3& p = sr.mesh.vertices[v];
    out.vertices.push_back(static_cast<float>(p.x));
    out.vertices.push_back(static_cast<float>(p.y));
    out.vertices.push_back(static_cast<float>(p.z));
    if (v < input.vertices.size()) {
      const topopt::Vec3& q = input.vertices[v];
      const double dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z;
      const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (d > 0.0) ++out.moved_vertices;
      if (d > out.max_displacement_mm) out.max_displacement_mm = d;
    }
  }
  out.indices.reserve(sr.mesh.triangles.size() * 3);
  for (const auto& t : sr.mesh.triangles) {
    out.indices.push_back(static_cast<int32_t>(t[0]));
    out.indices.push_back(static_cast<int32_t>(t[1]));
    out.indices.push_back(static_cast<int32_t>(t[2]));
  }
  out.seconds_smooth = std::chrono::duration<double>(
                           std::chrono::steady_clock::now() - t0).count();
  out.seconds = out.seconds_import + out.seconds_smooth;
  bridge_log("smooth preview: " + std::to_string(out.total_vertices) +
             " vertices, moved " + std::to_string(out.moved_vertices) +
             ", max " + std::to_string(out.max_displacement_mm) + " mm, " +
             std::to_string(out.seconds) + " s (import " +
             std::to_string(out.seconds_import) + " s, smooth " +
             std::to_string(out.seconds_smooth) + " s)");
  return out;
}

BridgeSmoothPreview smooth_brush_preview(const std::string& input_mesh_path,
                                         double strength,
                                         const BridgeVertexWeights& brush,
                                         BridgeError& err) {
  return guarded_err("smooth_brush_preview", err, [&]() -> BridgeSmoothPreview {
    const auto t0 = std::chrono::steady_clock::now();
    const topopt::TriangleMesh input = import_any(input_mesh_path);
    const double import_seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    return smooth_brush_preview_impl(input, strength, brush, import_seconds, err);
  });
}

// ★ THE IN-MEMORY DOOR (task 2026-08-08, S1b). No file is opened.
BridgeSmoothPreview smooth_brush_preview_mesh(const BridgeMeshGeometry& mesh,
                                              double strength,
                                              const BridgeVertexWeights& brush,
                                              BridgeError& err) {
  return guarded_err("smooth_brush_preview_mesh", err, [&]() -> BridgeSmoothPreview {
  const std::vector<float>& vertices = mesh.vertices;
  const std::vector<int32_t>& indices = mesh.indices;
  if (vertices.size() % 3 != 0 || indices.size() % 3 != 0) {
    err.ok = false;
    err.message =
        "smooth preview: geometry is not triangles — " +
        std::to_string(vertices.size()) + " floats and " +
        std::to_string(indices.size()) +
        " indices, both of which must be multiples of 3";
    return BridgeSmoothPreview{};
  }
  topopt::TriangleMesh input;
  input.vertices.reserve(vertices.size() / 3);
  for (std::size_t i = 0; i + 2 < vertices.size(); i += 3)
    input.vertices.push_back(topopt::Vec3{vertices[i], vertices[i + 1],
                                          vertices[i + 2]});
  const auto nverts = static_cast<int32_t>(input.vertices.size());
  input.triangles.reserve(indices.size() / 3);
  for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
    // An out-of-range corner would index past the vertex array inside the
    // operator. Refuse it here, where the message can say which value was wrong.
    for (std::size_t k = 0; k < 3; ++k) {
      if (indices[i + k] < 0 || indices[i + k] >= nverts) {
        err.ok = false;
        err.message = "smooth preview: triangle corner " +
                      std::to_string(indices[i + k]) + " is outside the " +
                      std::to_string(nverts) + " vertices supplied";
        return BridgeSmoothPreview{};
      }
    }
    input.triangles.push_back({static_cast<int>(indices[i]),
                               static_cast<int>(indices[i + 1]),
                               static_cast<int>(indices[i + 2])});
  }
  // import_seconds is 0 BY CONSTRUCTION here — nothing was read.
  return smooth_brush_preview_impl(input, strength, brush, 0.0, err);
  });
}

BridgeFreezeMask smooth_freeze_mask(const std::string& model_path,
                                    const std::string& mesh_path,
                                    int resolution,
                                    const BridgeLoadCase& load_case,
                                    const BridgeFreezeRegions& freeze,
                                    BridgeError& err) {
  return guarded_err("smooth_freeze_mask", err, [&]() -> BridgeFreezeMask {
    BridgeFreezeMask out;
    topopt::StepModel model = topopt::import_part_file_resolved(model_path);
    const topopt::ProductionLoadCase lc =
        production_loadcase_from_bridge(load_case, model);
    topopt::ProductionRunSetup setup =
        topopt::build_production_loadcase(model, resolution, lc);
    setup.options.bake_build_orientation = topopt::BakeBuildOrientation::Off;
    const double spacing = setup.grid.spacing;

    const std::vector<topopt::ClearanceGeometry> regions =
        loadcase_freeze_regions(model, lc, freeze, spacing);
    const topopt::TriangleMesh mesh = import_any(mesh_path);
    out.freeze_tol_mm = smoother_freeze_tol(spacing);
    // THE SAME CALL the smoother makes on the same regions and the same tolerance.
    const std::vector<char> frozen =
        topopt::compute_freeze_mask(mesh, regions, out.freeze_tol_mm);
    out.frozen.reserve(frozen.size());
    for (const char f : frozen) {
      out.frozen.push_back(f ? 1 : 0);
      if (f) ++out.frozen_count;
    }
    out.total_vertices = static_cast<int64_t>(mesh.vertices.size());
    bridge_log("smooth freeze mask: " + std::to_string(out.frozen_count) + "/" +
               std::to_string(out.total_vertices) + " frozen, tol=" +
               std::to_string(out.freeze_tol_mm));
    return out;
  });
}

AnalyzeResult smooth_and_recertify_loadcase(
    const std::string& model_path, const std::string& input_mesh_path,
    const std::string& smoothed_out_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, double strength, bool enforce_min_feature,
    const BridgeLoadCase& load_case, const BridgeFreezeRegions& freeze,
    BridgeError& err) {
  return guarded_err("smooth_and_recertify_loadcase", err, [&]() -> AnalyzeResult {
    isolate_standalone_certification();
    // The uniform seam IS the brush seam with no brush — one implementation, so the
    // two can never diverge (and PR 200's callers stay byte-identical).
    return smooth_brush_and_recertify_loadcase(
        model_path, input_mesh_path, smoothed_out_path, material_name,
        materials_path, rules_path, resolution, strength, enforce_min_feature,
        load_case, freeze, BridgeVertexWeights{}, err);
  });
}

AnalyzeResult smooth_brush_and_recertify_loadcase(
    const std::string& model_path, const std::string& input_mesh_path,
    const std::string& smoothed_out_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, double strength, bool enforce_min_feature,
    const BridgeLoadCase& load_case, const BridgeFreezeRegions& freeze,
    const BridgeVertexWeights& brush, BridgeError& err) {
  return guarded_err("smooth_brush_and_recertify_loadcase", err, [&]() -> AnalyzeResult {
    isolate_standalone_certification();
    bridge_log("smooth+recertify(loadcase): ENTER strength=" +
               std::to_string(strength) + " mesh='" + input_mesh_path +
               "' brush=" + std::to_string(brush.weight.size()));
    // The reference grid the min-feature constraint voxelizes against — the SAME
    // grid analyze_loadcase re-certifies on. Build it through build_production_
    // loadcase so the anchors/load faces are tagged and their B-rep geometry is
    // available for the freeze predicates.
    topopt::StepModel model = topopt::import_part_file_resolved(model_path);
    const topopt::ProductionLoadCase lc =
        production_loadcase_from_bridge(load_case, model);
    topopt::ProductionRunSetup setup =
        topopt::build_production_loadcase(model, resolution, lc);
    // Baking OFF on the on-device path, for the reason stated at the optimize
    // site above: this bridge returns MODEL-frame geometry and writes no
    // exported file, so a chosen-and-baked orientation would certify something
    // the returned mesh does not carry (handoff 2026-08-01-bake-build-orientation).
    setup.options.bake_build_orientation = topopt::BakeBuildOrientation::Off;
    topopt::VoxelGrid& grid = setup.grid;

    // Freeze regions: the anchors and the load faces (structural — keep the clamp
    // and the traction attached), PLUS every app-supplied bore/pad/protect
    // primitive. All resolve to the exact predicate that survives re-meshing —
    // and through the SAME helper `smooth_freeze_mask` answers from, so what the
    // page paints against and what the smoother protects are one list.
    std::vector<topopt::ClearanceGeometry> regions =
        loadcase_freeze_regions(model, lc, freeze, grid.spacing);

    topopt::TriangleMesh input = import_any(input_mesh_path);
    if (!brush.weight.empty() && brush.weight.size() != input.vertices.size()) {
      err.ok = false;
      err.message =
          "smooth: the brush has " + std::to_string(brush.weight.size()) +
          " weights but the mesh has " + std::to_string(input.vertices.size()) +
          " vertices — refusing rather than weighting the wrong vertices";
      return AnalyzeResult{};
    }
    topopt::TaubinParams params = topopt::taubin_params_for_strength(strength);
    topopt::SmoothConstraints c;
    c.freeze_regions = std::move(regions);
    c.min_feature_grid = &grid;
    c.enforce_min_feature = enforce_min_feature;
    c.vertex_weight = brush.weight;
    const topopt::SmoothResult sr =
        topopt::constrained_taubin_smooth(input, params, c);
    topopt::write_stl_file(smoothed_out_path, sr.mesh);

    // Re-certify the SMOOTHED mesh under the SAME load case (single source of
    // truth: analyze_loadcase), so every returned number describes the smoothed
    // geometry — the honesty rule.
    AnalyzeResult result =
        analyze_loadcase(model_path, smoothed_out_path, material_name,
                         materials_path, rules_path, resolution, load_case, err);
    if (!err.ok) return result;

    const topopt::SmoothStats& s = sr.stats;
    result.smoothed = true;
    result.smooth_strength = strength;
    result.smooth_pairs_requested = s.requested_pairs;
    result.smooth_pairs_applied = s.applied_pairs;
    result.frozen_vertices = static_cast<int64_t>(s.frozen_vertices);
    result.total_vertices = static_cast<int64_t>(s.total_vertices);
    result.volume_before_mm3 = s.volume_before_mm3;
    result.volume_after_mm3 = s.volume_after_mm3;
    result.volume_drift_fraction = s.volume_drift_fraction;
    result.volume_drift_bound = s.volume_drift_bound;
    result.min_feature_baseline = s.min_feature_baseline;
    result.min_feature_limited = s.min_feature_limited;
    result.smoothed_mesh_path = smoothed_out_path;
    result.brush_weighted = s.brush_weighted;
    result.brushed_vertices = static_cast<int64_t>(s.brushed_vertices);
    result.unbrushed_vertices = static_cast<int64_t>(s.unbrushed_vertices);
    result.max_vertex_weight = s.max_vertex_weight;
    // H3 — the certified object is the RE-VOXELIZATION, not the mesh. Report both
    // volume fractions against the SAME denominator (the analysis grid's bounding
    // volume) so the gap between what was printed and what was certified is a
    // number on the receipt instead of an assumption.
    {
      const double grid_volume =
          static_cast<double>(result.grid_nx) *
          static_cast<double>(result.grid_ny) *
          static_cast<double>(result.grid_nz) * result.voxel_volume_mm3;
      if (grid_volume > 0.0) {
        result.mesh_volume_fraction = s.volume_after_mm3 / grid_volume;
        result.voxel_volume_fraction =
            static_cast<double>(result.solid_voxels) * result.voxel_volume_mm3 /
            grid_volume;
      }
    }
    bridge_log("smooth+recertify(loadcase): pairs=" +
               std::to_string(s.applied_pairs) + "/" +
               std::to_string(s.requested_pairs) + " frozen=" +
               std::to_string(s.frozen_vertices) + " drift=" +
               std::to_string(s.volume_drift_fraction) + " margin=" +
               std::to_string(result.margin_worst_case) + " accepted=" +
               std::to_string(result.accepted ? 1 : 0));
    return result;
  });
}

LatticeJobResult run_lattice_job(const std::string& job_path,
                                 const std::string& job_dir,
                                 const std::string& out_dir,
                                 const std::string& materials_path,
                                 const std::string& rules_path,
                                 BridgeError& err) {
  return guarded_err("run_lattice_job", err, [&]() -> LatticeJobResult {
    LatticeJobResult out;
    bridge_log("lattice_job: ENTER job='" + job_path + "' out='" + out_dir + "'");
    // ★ CORE'S OWN PARSER, ON THE SAME DOCUMENT THE LAN PATH SENDS. Nothing is
    // re-authored here: the anchors, the loads, the clearances, the protections,
    // the resolution, the material and the lattice block are the bytes the app
    // already knows how to write. That is what makes an on-device lattice and a
    // worker lattice the same run rather than two mappings kept in step.
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    if (job.mode != "lattice_part" && job.mode != "lattice_variant") {
      err.ok = false;
      err.message = "run_lattice_job: mode must be \"lattice_part\" or "
                    "\"lattice_variant\" (got \"" + job.mode + "\")";
      return out;
    }
    const topopt::MaterialLibrary materials =
        topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules =
        topopt::load_settings_rules_file(rules_path);
    const topopt::LatticeVariantJobResult r =
        topopt::lattice_variant_job(job, job_dir, out_dir, materials, rules);
    out.mesh_paths = r.mesh_paths;
    out.report_path = r.report_path;
    out.lattice_receipt_path = r.lattice_receipt_path;
    out.latticed_voxels = r.latticed_voxels;
    out.achieved_volume_fraction = r.achieved_volume_fraction;
    out.reproduced_margin_worst_case = r.reproduced_margin_worst_case;
    out.graded = r.graded;
    out.cell_size_mm = r.cell_size_mm;
    out.rho_min_used = r.rho_min_used;
    out.rho_max_used = r.rho_max_used;
    out.analysis_solves = r.analysis_solves;
    out.wall_seconds = r.wall_seconds;
    bridge_log("lattice_job: DONE latticed_voxels=" +
               std::to_string(out.latticed_voxels) + " meshes=" +
               std::to_string(out.mesh_paths.size()) + " solves=" +
               std::to_string(out.analysis_solves));
    return out;
  });
}

// ── ★ STAGE 7 STEP 15 (the engine half): THE CARVE ON THE IPAD ──────────────────────────────────────────
int32_t carve_performance_threads() {
  int n = 0;
#if defined(__APPLE__)
  size_t len = sizeof(n);
  if (sysctlbyname("hw.perflevel0.physicalcpu", &n, &len, nullptr, 0) != 0 || n < 1) {
    n = 0;
    len = sizeof(n);
    if (sysctlbyname("hw.physicalcpu", &n, &len, nullptr, 0) != 0) n = 0;
  }
#endif
  if (n < 1) n = static_cast<int>(std::thread::hardware_concurrency());
  return n < 1 ? 1 : n;
}

namespace {
CarveRunResult carve_run(const char* where, bool resume, const std::string& job_path,
                         const std::string& job_dir, const std::string& runs_dir,
                         const std::string& materials_path, const std::string& rules_path,
                         CarveRoundFn round_fn, CarveFrameFn frame_fn, void* ctx,
                         const bool* cancel_flag, BridgeError& err) {
  // ★ RELEASE 30 (his words 12-12, core carve_words.hpp): a failed carve's err.message is ONE plain sentence for the
  // screen ("The carve stopped early", "Free space, then run again", "The setup changed: run again"); the technical
  // text stays in the log (bridge_log; a core refusal also in bridge_last_refusal()).
  auto body = [&]() -> CarveRunResult {
    CarveRunResult out;
    const auto t0 = std::chrono::steady_clock::now();
    // ★ CORE'S OWN PARSER, ON THE SAME DOCUMENT THE WORKER RUNS (as run_lattice_job).
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    if (!job.carve.present) {
      err.ok = false;
      err.message = std::string(where) + ": mode must be \"carve_path\", \"carve_redo\" or \"carve_finish\" (got \"" +
                    job.mode + "\")";
      return out;
    }
    const topopt::MaterialLibrary materials = topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);
    // The caller's flag, mirrored into the atomic the optimiser reads, once a round (M7.0a's pattern).
    std::atomic<bool> cancelled{cancel_flag != nullptr && *cancel_flag};
    topopt::CarveModeAsk ask;
    ask.runs_dir = runs_dir;
    ask.threads = carve_performance_threads();
    ask.resume = resume;
    ask.cancel = &cancelled;
    ask.on_round = [&](int seed, int step, int round) {
      if (round_fn != nullptr) round_fn(ctx, seed, step, round);
      if (cancel_flag != nullptr && *cancel_flag) cancelled.store(true);
    };
    if (frame_fn != nullptr)
      ask.on_frame = [&](const topopt::CarveFrameEvent& e) {
        CarveFrameInfo f;
        f.start_seed = e.start_seed;
        f.step = e.step;
        f.round = e.round;
        f.flags = e.flags;
        f.pieces = e.pieces;
        f.share = e.share;
        f.grams = e.grams;
        f.margin = e.margin;
        f.seconds = e.seconds;
        f.offset = e.offset;
        f.bytes = e.bytes;
        frame_fn(ctx, &f);
      };
    bridge_log(std::string(where) + ": ENTER job='" + job_path + "' runs='" + runs_dir + "' run='" + job.carve.run +
               "' mode=" + job.mode + " threads=" + std::to_string(ask.threads));
    const topopt::CarveModeResult r = topopt::carve_mode_job(job, job_dir, materials, rules, ask);
    out.run_json = r.run_json;
    out.summaries = r.summaries;
    out.state = r.state;
    out.passes = r.passes;
    out.failed_starts = r.failed_starts;
    out.cancelled = r.cancelled;
    out.resumed = r.resumed;
    out.threads_used = ask.threads;
    out.wall_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    bridge_log(std::string(where) + ": DONE state=" + out.state + " starts=" + std::to_string(out.summaries.size()) +
               " failed=" + std::to_string(out.failed_starts) + (out.cancelled ? " CANCELLED" : ""));
    return out;
  };
  std::string sentence;
  CarveRunResult result = guarded_err(where, err, [&]() -> CarveRunResult {
    try {
      return body();
    } catch (const std::exception& e) {
      sentence = topopt::carve_screen_sentence(e);  // guarded_err then logs e.what() and keeps it as the refusal
      throw;
    }
  });
  if (!err.ok) {
    if (sentence.empty()) sentence = topopt::kCarveStoppedEarly;
    bridge_log(std::string(where) + ": on screen: \"" + sentence + "\" (the reason: " + err.message + ")");
    err.message = sentence;
  }
  return result;
}
}  // namespace

CarveRunResult run_carve_job(const std::string& job_path, const std::string& job_dir,
                             const std::string& runs_dir, const std::string& materials_path,
                             const std::string& rules_path, CarveRoundFn round_fn,
                             CarveFrameFn frame_fn, void* ctx, const bool* cancel_flag,
                             BridgeError& err) {
  return carve_run("run_carve_job", false, job_path, job_dir, runs_dir, materials_path, rules_path, round_fn,
                   frame_fn, ctx, cancel_flag, err);
}

CarveRunResult resume_carve_job(const std::string& job_path, const std::string& job_dir,
                                const std::string& runs_dir, const std::string& materials_path,
                                const std::string& rules_path, CarveRoundFn round_fn,
                                CarveFrameFn frame_fn, void* ctx, const bool* cancel_flag,
                                BridgeError& err) {
  return carve_run("resume_carve_job", true, job_path, job_dir, runs_dir, materials_path, rules_path, round_fn,
                   frame_fn, ctx, cancel_flag, err);
}

double carve_memory_estimate_gb(const std::string& job_path, BridgeError& err) {
  return guarded_err("carve_memory_estimate_gb", err, [&]() -> double {
    // The job's own grid (the part beside the job, as the app stages it), by the measured rule (12-12).
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    const std::string dir = std::filesystem::path(job_path).parent_path().string();
    return topopt::carve_memory_estimate_gb(job, dir.empty() ? std::string(".") : dir);
  });
}

double carve_memory_estimate_gb_for_resolution(int32_t resolution) {
  return topopt::carve_memory_estimate_gb(static_cast<int>(resolution));
}

std::string carve_run_state(const std::string& runs_dir, const std::string& run, BridgeError& err) {
  return guarded_err("carve_run_state", err, [&]() -> std::string { return topopt::carve_run_state(runs_dir, run); });
}

OptimizeResult run_minimize_plastic_loadcase(
    const std::string& step_path, const std::string& material_name,
    const std::string& materials_path, const std::string& rules_path,
    int resolution, const BridgeLoadCase& load_case, ProgressFn progress,
    void* ctx, const bool* cancel_flag, VariantFn variant_fn, void* variant_ctx,
    BridgeError& err) {
  return guarded_err("run_minimize_plastic_loadcase", err, [&]() -> OptimizeResult {
    // Handoff 134: no longer OCCT-gated. `build_production_loadcase` never used an
    // OCCT symbol — it needed tag/mask_step_face, which now live in the core's
    // always-built src/io/face_tag.cpp — so the whole load-case pipeline runs for
    // an STL/3MF part on a slice without OCCT. `step_path` keeps its name because
    // it is the wire contract with the Swift side; it is a PART path now.
    OptimizeResult result;
    bridge_log("loadcase: ENTER res=" + std::to_string(resolution) +
               " anchors=" + std::to_string(load_case.anchor_face_ids.size()) +
               " load_groups=" + std::to_string(load_case.load_group_sizes.size()) +
               " load_faces=" + std::to_string(load_case.load_face_ids.size()) +
               " minimize_plastic=" + std::to_string(load_case.minimize_plastic ? 1 : 0) +
               " design_box=" + std::to_string(load_case.has_design_box ? 1 : 0));
    bridge_log("loadcase: importing part '" + step_path + "'");
    topopt::StepModel model = topopt::import_part_file_resolved(step_path);
    bridge_log("loadcase: part imported (faces=" +
               std::to_string(model.face_count) +
               "); building shared production setup");

    // Map the flat BridgeLoadCase to the front-end-neutral ProductionLoadCase and
    // hand it to build_production_loadcase — the SINGLE grid/BC/options builder the
    // CLI also calls, so the app and topopt-cli produce the same design for the
    // same STEP + load case + resolution (handoff 093). The flattened load groups
    // (group g's faces are the load_group_sizes[g] entries of load_face_ids after
    // the earlier groups', its force load_forces[3g..3g+2]) unflatten here.
    const topopt::ProductionLoadCase lc =
        production_loadcase_from_bridge(load_case, model);

    topopt::ProductionRunSetup setup =
        topopt::build_production_loadcase(model, resolution, lc);
    // Baking OFF on the on-device path, for the reason stated at the optimize
    // site above: this bridge returns MODEL-frame geometry and writes no
    // exported file, so a chosen-and-baked orientation would certify something
    // the returned mesh does not carry (handoff 2026-08-01-bake-build-orientation).
    setup.options.bake_build_orientation = topopt::BakeBuildOrientation::Off;
    // ── ★ THE PARAMETRIC LEVEL SET, ON THE LOAD-CASE PATH TOO ───────────────
    // (task 2026-08-10-plsm-production.)
    //
    // ★ THIS IS THE SECOND OF TWO ON-DEVICE OPTIMISE ENTRY POINTS AND IT IS THE
    // ONE HIS REAL JOBS USE. `run_minimize_plastic` above is the SELF-WEIGHT
    // path; this is the DECLARED LOAD CASE path. They are separate functions
    // with separate option objects, and arming only the first would have given
    // the front-end a parametric optimiser for self-weight parts and SIMP for
    // every part with a declared load — silently, with both reporting success.
    // Caught by grepping for the entry points rather than by reading the one I
    // had already edited.
    //
    // Mirrored in `run_minimize_plastic` above and in
    // RemoteRunner.buildJobJSON. ALL THREE MOVE TOGETHER.
    setup.options.plsm.mode = topopt::PlsmMode::Parametric;
    // ★ release 27: the Calm surface, as RemoteRunner's "plsm.calm" gives the CLI.
    arm_plsm_calm(setup.options.plsm, load_case.plsm_calm_weight, load_case.plsm_calm_length_mm);
    for (const auto& pr : setup.face_protection_reports)
      bridge_log("loadcase: face-protection " +
                 (pr.region_id >= 0 ? "region=" + std::to_string(pr.region_id)
                                    : "face=" + std::to_string(pr.face_id)) +
                 " voxels_frozen=" + std::to_string(pr.voxels_frozen) +
                 " depth=" + std::to_string(pr.depth_voxels) +
                 (pr.thinner_than_depth ? " thinner-than-depth" : ""));
    for (const auto& cr : setup.clearance_reports)
      bridge_log("loadcase: clearance " +
                 (cr.region_id >= 0 ? "region=" + std::to_string(cr.region_id)    // ★ E4 (j): a cut piece
                                    : "face=" + std::to_string(cr.face_id)) +
                 " kind=" + (cr.kind == topopt::ClearanceKind::Bolt ? "bolt" : "face") +
                 " voxels_frozen=" + std::to_string(cr.voxels_frozen) +
                 (cr.in_grid ? "" : " OUTSIDE-GRID"));
    bridge_log("loadcase: setup built; part " + grid_summary(setup.grid));

    // Front-end wiring the shared builder deliberately leaves to the caller:
    // cancellation, playback keyframes (viz only), the progress relay and the
    // progressive-variant stream. None of these change the design.
    std::atomic<bool> cancelled{cancel_flag != nullptr && *cancel_flag};
    setup.options.cancel = &cancelled;
    setup.options.keyframe_count = 12;  // optimization-history playback (viz only)
    setup.options.progress = [&](std::size_t r, std::size_t rc, int iter) {
      if (progress != nullptr)
        progress(ctx, static_cast<uint64_t>(r), static_cast<uint64_t>(rc), iter);
      if (cancel_flag != nullptr && *cancel_flag) cancelled.store(true);
    };
    // ★ stage 3: the drawn part (the 0.01 mm copy with the switch on), the frozen bodies;
    // release 27 phase B: the keep regions, and on a growth run its box, keep-outs and
    // Keep clears, as the CLI's export passes them (to_export.inc: box, keep-outs and
    // clears only with a box); the neck floor's line from the load case's wall lines.
    DisplaySurface surface{&model.drawn_mesh(), &setup.options.frozen_sets, &model};
    surface.keeps = &lc.keep_regions;
    if (setup.options.design_box.has_value()) {
      surface.box = &*setup.options.design_box;
      surface.keep_outs = &setup.options.keep_out_boxes;
      surface.keep_clears = display_keep_clears(model, lc);
    }
    surface.neck_line_mm = display_neck_line_mm(lc.wall_line_width_outer_mm, lc.wall_line_width_mm);
    set_variant_stream(setup.options, setup.solved_grid, variant_fn, variant_ctx, surface);

    topopt::MaterialLibrary lib = topopt::load_materials_file(materials_path);
    auto it = lib.find(material_name);
    if (it == lib.end()) {
      err.ok = false;
      err.message = "material not found: " + material_name;
      return OptimizeResult{};
    }
    topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);
    // The material catalog the GATE DIAGNOSIS prices its material lever against
    // (handoff 2026-08-02-gate-diagnosis-recommendations). READ ONLY, and `lib`
    // outlives the minimize_plastic call below. Without it the material lever
    // reports itself NOT EVALUABLE instead of guessing.
    setup.options.material_catalog = &lib;

    // The last checkpoint before the solve: if the device log stops here, the
    // ──▶ PRE-FLIGHT LOAD-PATH CONNECTIVITY (task 2026-08-03-preflight-
    // feasibility-and-divergence, guard 1) — the SAME check topopt-cli runs, at
    // the same point (domain resolved, clearances frozen, before any solve), and
    // reporting through the SAME message builder, so a refusal reads identically
    // on the iPad and on the CLI. Milliseconds; it can only refuse a job whose
    // load path is PROVABLY severed, never a merely marginal one.
    {
      const topopt::SolvedDesignDomain domain = topopt::resolve_design_domain(
          setup.grid, setup.bcs, setup.options);
      const topopt::PreflightLoadPath pf =
          topopt::preflight_load_path(domain, setup.options);
      if (pf.walk.decidable) {
        bridge_log(std::string("loadcase: preflight load path ") +
                   (pf.walk.connected ? "CONNECTED" : "SEVERED") +
                   " load_voxels=" + std::to_string(pf.walk.load_voxels) +
                   " anchor_voxels=" + std::to_string(pf.walk.anchor_voxels) +
                   " unreached=" +
                   std::to_string(pf.walk.unreached_load_voxels) +
                   " narrowest_separator_voxels=" +
                   std::to_string(pf.walk.narrowest_separator_voxels) +
                   " ms=" + std::to_string(pf.wall_ms));
      }
      if (pf.walk.decidable && !pf.walk.connected) {
        err.ok = false;
        err.message = topopt::preflight_refusal_report(
            model, setup.grid, domain, setup.options, lc, pf,
            lc.anchor_face_ids);
        bridge_log("loadcase: PRE-FLIGHT REFUSED — " + err.message);
        return OptimizeResult{};
      }
    }

    // stall is INSIDE minimize_plastic. Report the grid the solver actually runs
    // on (the expanded domain when a design box is set) plus BC/load counts.
    bridge_log(std::string("loadcase: entering minimize_plastic (solver=MultigridCG_Matfree)")
               + " design_box=" + std::to_string(load_case.has_design_box ? 1 : 0)
               + " part " + grid_summary(setup.grid)
               + (load_case.has_design_box ? " | SOLVED-ON expanded " + grid_summary(setup.solved_grid)
                                           : std::string(" | SOLVED-ON part grid"))
               + " nodal_loads=" + std::to_string(setup.options.external_loads.size())
               + " dirichlet_bcs=" + std::to_string(setup.bcs.size()));
    topopt::MinimizePlasticResult mp = topopt::minimize_plastic(
        setup.grid, it->second, material_name, setup.bcs, rules, setup.options);
    // Report the grid the driver ACTUALLY solved on (mp.solved_grid).
    result = to_optimize_result(mp, mp.solved_grid, surface);
    // Handoff 100 — surface what each clearance forbade so the results screen can
    // state it honestly (which faces, how many voxels, whether it reached the grid).
    for (const auto& cr : setup.clearance_reports) {
      result.clearance_face_ids.push_back(cr.face_id);
      result.clearance_kinds.push_back(
          cr.kind == topopt::ClearanceKind::Bolt ? 0 : 1);
      result.clearance_voxels_frozen.push_back(
          static_cast<int32_t>(cr.voxels_frozen));
      result.clearance_in_grid.push_back(cr.in_grid ? 1 : 0);
      result.clearance_region_ids.push_back(cr.region_id);  // ★ E4 (j): >= 0 for a cut piece
    }
    // Handoff 124 — surface what each Face protection preserved so the results
    // screen can state it honestly (which faces, how many voxels, and whether the
    // face's own solid was thinner than the requested depth).
    for (const auto& pr : setup.face_protection_reports) {
      result.protection_face_ids.push_back(pr.face_id);
      result.protection_region_ids.push_back(pr.region_id);
      result.protection_voxels_frozen.push_back(
          static_cast<int32_t>(pr.voxels_frozen));
      result.protection_depth_voxels.push_back(
          static_cast<int32_t>(pr.depth_voxels));
      result.protection_thinner.push_back(pr.thinner_than_depth ? 1 : 0);
    }
    bridge_log("loadcase: minimize_plastic returned variants=" +
               std::to_string(result.variants.size()) +
               " accepted=" + std::to_string(result.accepted_count));
    return result;
  });
}

SmokeResult bridge_smoke(const std::string& materials_path,
                         const std::string& mesh_path) {
  return guarded("bridge_smoke", [&]() -> SmokeResult {
    SmokeResult s;
    topopt::MaterialLibrary lib = topopt::load_materials_file(materials_path);
    topopt::TriangleMesh mesh = import_any(mesh_path);
    s.material_count = static_cast<int32_t>(lib.size());
    s.triangle_count = static_cast<int32_t>(mesh.triangle_count());
    s.watertight = topopt::check_watertight(mesh).watertight;
    s.ok = true;
    return s;
  }, [](const std::string& why) -> SmokeResult {
    SmokeResult s;
    s.ok = false;
    s.message = why;
    return s;
  });
}

std::string core_version() {
  return guarded_empty("core_version",
                       [&]() -> std::string { return std::string(topopt::version()); });
}

std::string bridge_last_refusal() { return last_refusal(); }

// ★ notes30: the counting sink (every line bridge_log wrote this process) and the guard's RED CONTROL (every refusal
// logged, as before notes30). Tests only; nothing in the app reads or sets them.
long long bridge_log_line_count() {
  return guarded_empty("bridge_log_line_count",
                       [&]() -> long long { return g_log_lines.load(std::memory_order_relaxed); });
}
void bridge_set_control_log_every_refusal(bool on) {
  guarded("bridge_set_control_log_every_refusal",
          [&]() { g_control_log_every_refusal.store(on, std::memory_order_relaxed); },
          [](const std::string&) {});
}
long long bridge_display_from_function_count() {
  return guarded_empty("bridge_display_from_function_count", [&]() -> long long {
    return g_display_from_function.load(std::memory_order_relaxed);
  });
}
void bridge_set_control_display_voxel_surface(bool on) {
  guarded("bridge_set_control_display_voxel_surface",
          [&]() { g_control_display_voxel_surface.store(on, std::memory_order_relaxed); },
          [](const std::string&) {});
}
double bridge_last_plsm_calm_weight() {
  return guarded_empty("bridge_last_plsm_calm_weight", [&]() -> double {
    return g_last_calm_weight.load(std::memory_order_relaxed);
  });
}
double bridge_last_plsm_calm_length_mm() {
  return guarded_empty("bridge_last_plsm_calm_length_mm", [&]() -> double {
    return g_last_calm_length_mm.load(std::memory_order_relaxed);
  });
}

std::string bridge_guard_self_test(int kind) {
  // Exercises the one guard's three exits for its own test (BridgeGuardTests): 0 = a
  // normal return, 1 = a std::exception, 2 = an exception that is not one. Returns the
  // body's answer, or "" with the reason in bridge_last_refusal().
  return guarded_empty("bridge_guard_self_test", [&]() -> std::string {
    if (kind == 1) throw std::runtime_error("self-test: a std::exception");
    if (kind == 2) throw 42;
    return "answered";
  });
}

void state_core_build_identity(const std::string& fingerprint,
                               const std::string& build_time, BridgeError& err) {
  guarded_err("state_core_build_identity", err, [&]() {
    topopt::set_build_identity(fingerprint, build_time);
  });
}

std::vector<std::string> core_build_identity() {
  return guarded_empty("core_build_identity", [&]() -> std::vector<std::string> {
    const topopt::RunObservability& id = topopt::build_identity();
    return {id.fingerprint, id.build_time};
  });
}

// --- lattice certification limits (handoff 2026-07-29-lattice-mode-ui) --------
namespace {
// ★★ THE TOPOLOGY A PER-TYPE FUNCTION MAY ANSWER FOR (maintainer, 2026-10-03, with
// the one guard). Core's own resolver and core's own readiness, never a list here:
//   - an id core does not know → core's `lattice_topology_from_id` throws its own
//     "unknown lattice topology" reason;
//   - a type core knows but does not call LIVE (in both its generatable and its
//     certifiable sets) → refused with core's readiness words. Its numbers are not
//     its own yet: #358's R1 refuses the diameter law, the density-from-strut law and
//     the aesthetic ceiling per type, and the cells-per-member floors still answer
//     with octet's placeholder for every type (lattice.cpp `(void)topo`), which is
//     exactly how a borrowed number would reach a Kelvin preview.
// Called INSIDE a guarded body, so the throw becomes the function's invalid result.
topopt::LatticeTopology live_topology(const std::string& id) {
  const topopt::LatticeTopology t = topopt::lattice_topology_from_id(id);
  // Core's two sets are fixed for the life of the process; read them once (some per-type
  // functions are called per voxel).
  static const std::vector<std::string> generatable = topopt::lattice_gen_topology_names();
  static const std::vector<std::string> certifiable =
      topopt::lattice_certifiable_topology_names();
  const topopt::LatticeTypeReadiness r =
      topopt::lattice_type_readiness(id, generatable, certifiable);
  if (r != topopt::LatticeTypeReadiness::Live)
    throw std::invalid_argument(
        "\"" + id + "\": " + topopt::lattice_type_readiness_plain(r) + " (core: " +
        topopt::lattice_type_readiness_name(r) + ")");
  return t;
}
}  // namespace

std::vector<double> lattice_member_thickness_mm(int nx, int ny, int nz, double spacing,
                                                const std::uint8_t* solid,
                                                std::size_t solid_count,
                                                int cap_radius_voxels) {
  return guarded_empty("lattice_member_thickness_mm", [&]() -> std::vector<double> {
  const std::size_t want =
      static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
      static_cast<std::size_t>(nz);
  if (nx <= 0 || ny <= 0 || nz <= 0) return {};
  if (!(spacing > 0.0) || cap_radius_voxels <= 0) return {};
  if (solid == nullptr || solid_count != want) return {};

  topopt::VoxelGrid grid;
  grid.nx = nx; grid.ny = ny; grid.nz = nz;
  grid.spacing = spacing;
  grid.origin = topopt::Vec3{0.0, 0.0, 0.0};   // thickness is translation-invariant
  grid.tags.resize(want, topopt::VoxelTag::Empty);
  // The opening is driven by a DENSITY field thresholded at `iso`, not by the tags —
  // so the occupancy is handed over as 1/0 and cut at 0.5.
  std::vector<double> density(want, 0.0);
  for (std::size_t i = 0; i < want; ++i) {
    const bool s = solid[i] != 0;
    grid.tags[i] = s ? topopt::VoxelTag::Interior : topopt::VoxelTag::Empty;
    density[i] = s ? 1.0 : 0.0;
  }

  // core refusing → the guard's empty vector; the caller says it has no number
  return topopt::local_member_thickness_mm(grid, density, 0.5, cap_radius_voxels);
  });
}

std::vector<std::uint8_t> lattice_solid_fallback_reasons(int nx, int ny, int nz, double spacing,
                                                         const std::uint8_t* solid,
                                                         std::size_t solid_count,
                                                         const std::string& topology,
                                                         double cell_mm, double line_width_mm,
                                                         bool organic) {
  return guarded_empty("lattice_solid_fallback_reasons", [&]() -> std::vector<std::uint8_t> {
  const std::size_t want =
      static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
      static_cast<std::size_t>(nz);
  if (nx <= 0 || ny <= 0 || nz <= 0) return {};
  if (!(spacing > 0.0) || !(cell_mm > 0.0) || !(line_width_mm > 0.0)) return {};
  if (solid == nullptr || solid_count != want) return {};

  topopt::VoxelGrid grid;
  grid.nx = nx; grid.ny = ny; grid.nz = nz;
  grid.spacing = spacing;
  grid.origin = topopt::Vec3{0.0, 0.0, 0.0};   // no surface is passed, so no frame is needed
  grid.tags.resize(want, topopt::VoxelTag::Empty);
  std::vector<double> density(want, 0.0);
  for (std::size_t i = 0; i < want; ++i) {
    const bool s = solid[i] != 0;
    grid.tags[i] = s ? topopt::VoxelTag::Interior : topopt::VoxelTag::Empty;
    density[i] = s ? 1.0 : 0.0;
  }

  topopt::GradingLawParams p;
  p.topology = live_topology(topology);       // core's own resolver; unknown or not live → refused
  p.cell_mode = topopt::CellSizeMode::Fixed;  // the part's one cell, as the caller resolved it
  p.target_cell_size_mm = cell_mm;
  p.min_extrudable_width_mm = line_width_mm;
  p.organic_geometry = organic;
  // member_surface stays null: the preview's mesh is not welded for a signed distance, so
  // members are measured on the voxel staircase (core's rule for an optimized result).
  return topopt::lattice_solid_fallback_reasons(grid, density, p, 0.5);
  });
}



// ★★★ ORGANIC'S OWN (SPACING, DENSITY, STRUT) LAW — FORWARDED, NEVER RE-DERIVED.
//
// ★ ORGANIC IS NOT AN OCTET AND ITS STRUT IS NOT AN OCTET'S. `t = 2 d sqrt(rho/3pi)`
// against the octet's measured table: the two disagree by whatever they disagree by, and
// the preview was reporting the OCTET diameter for an organic lattice — a number
// describing geometry that is not on screen. Same class as the strut law the app
// re-derived once and got 1.4-1.7x wrong.
//
// ★ AND PRINTABILITY IS THE FLOOR ON THE SEPARATION, NOT THE CEILING. `t` grows WITH
// `d` at fixed rho (a wider spacing means more material per curve), so the bead puts a
// LOWER bound on the separation: below `d_print` the curve is thinner than one
// extrusion and the run cannot lay it.
double organic_strut_diameter_mm(double spacing_mm, double rho) {
  return guarded_empty("organic_strut_diameter_mm", [&]() -> double {
    if (!(spacing_mm > 0.0) || !(rho > 0.0)) return 0.0;
    return topopt::organic_strut_diameter_for(spacing_mm, rho);
  });
}

double organic_spacing_for_mm(double rho, double strut_diameter_mm) {
  return guarded_empty("organic_spacing_for_mm", [&]() -> double {
    if (!(rho > 0.0) || !(strut_diameter_mm > 0.0)) return 0.0;
    return topopt::organic_spacing_for(rho, strut_diameter_mm);
  });
}

// The smallest separation whose strut still reaches one extrusion at `rho`. Inverting
// `t = 2 d sqrt(rho/3pi)` at `t = min_extrudable_width_mm`.
double organic_min_printable_spacing_mm(double rho, double min_extrudable_width_mm) {
  return guarded_empty("organic_min_printable_spacing_mm", [&]() -> double {
    if (!(rho > 0.0) || !(min_extrudable_width_mm > 0.0)) return 0.0;
    return topopt::organic_spacing_for(rho, min_extrudable_width_mm);
  });
}

// Core's own DEFAULT bead for a traced lattice — already max(t, the stated extrusion
// width), and NOT the nozzle: it puts the densest lattice in the band exactly on the
// resolution floor, which is the one that actually binds on a real part.
double organic_default_strut_diameter_mm(double grid_spacing_mm,
                                         double resolution_floor_voxels, double rho_max,
                                         double min_extrudable_width_mm) {
  return guarded_empty("organic_default_strut_diameter_mm", [&]() -> double {
    return topopt::organic_default_strut_diameter_mm(
        grid_spacing_mm, resolution_floor_voxels, rho_max, min_extrudable_width_mm);
  });
}

// ★★★ THE CENTRELINE FIELD (2026-09-04, "topology / thickness split"). The preview
// field used to be the SURFACE distance (centreline distance minus the strut radius),
// so every thickness change re-baked — and, because the picks hashed the strut width,
// re-TRACED. Now two channels are baked once per topology: the distance to the nearest
// centreline, and the SURFACE distance (min over spans of centreline − radius). At the
// baked thickness the march reads the surface channel — exact even where radii vary,
// which "nearest centreline minus its radius" is not (measured 2026-09-04: 366 voxels
// off on a three-radius fixture). Under a LIVE override r′ the march reads
// centreline − r′, exact because every strut then has the same radius. The centreline
// channel is clamped at `reach` = band + the largest radius and the surface channel at
// `band`: outside a span's footprint both are lower bounds, never a false hit.
static void stamp_centreline_span(std::vector<double>& field, std::vector<double>& surface,
                                  int fnx, int fny, int fnz, double fspacing,
                                  double fox, double foy, double foz,
                                  const topopt::Vec3& a, const topopt::Vec3& b,
                                  double r, double reach) {
  int i0 = static_cast<int>(std::floor((std::min(a.x, b.x) - reach - fox) / fspacing));
  int i1 = static_cast<int>(std::ceil((std::max(a.x, b.x) + reach - fox) / fspacing));
  int j0 = static_cast<int>(std::floor((std::min(a.y, b.y) - reach - foy) / fspacing));
  int j1 = static_cast<int>(std::ceil((std::max(a.y, b.y) + reach - foy) / fspacing));
  int k0 = static_cast<int>(std::floor((std::min(a.z, b.z) - reach - foz) / fspacing));
  int k1 = static_cast<int>(std::ceil((std::max(a.z, b.z) + reach - foz) / fspacing));
  i0 = std::max(i0, 0); j0 = std::max(j0, 0); k0 = std::max(k0, 0);
  i1 = std::min(i1, fnx - 1); j1 = std::min(j1, fny - 1); k1 = std::min(k1, fnz - 1);
  const double bax = b.x - a.x, bay = b.y - a.y, baz = b.z - a.z;
  const double bb = bax * bax + bay * bay + baz * baz;
  for (int k = k0; k <= k1; ++k) {
    const double pz = foz + k * fspacing;
    for (int j = j0; j <= j1; ++j) {
      const double py = foy + j * fspacing;
      const std::size_t row = (static_cast<std::size_t>(k) * fny + j) * fnx;
      for (int i = i0; i <= i1; ++i) {
        const double px = fox + i * fspacing;
        const double pax = px - a.x, pay = py - a.y, paz = pz - a.z;
        double h = bb > 1e-12 ? (pax * bax + pay * bay + paz * baz) / bb : 0.0;
        h = h < 0.0 ? 0.0 : (h > 1.0 ? 1.0 : h);
        const double dx = pax - bax * h, dy = pay - bay * h, dz = paz - baz * h;
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        double& slot = field[row + i];
        if (d < slot) slot = d;
        double& srf = surface[row + i];
        if (d - r < srf) srf = d - r;
      }
    }
  }
}


// ★ BAKE A SPAN LIST ALONE — for a cached variant (a beam-lattice 3MF) or a run's
// emitted spans: no trace, no emission, the same two channels. Layout: [0] 1 = ok,
// [1] span count, [4] field cell count, [8] reach (mm), [9] band (mm), [16 ..] the
// centreline distance field, then the SURFACE distance field (both fn doubles).
std::vector<double> organic_spans_field(const double* spans7, std::size_t span_count,
                                        int fnx, int fny, int fnz, double fspacing,
                                        double fox, double foy, double foz, double band_mm) {
  return guarded("organic_spans_field", [&]() -> std::vector<double> {
  std::vector<double> out(16, 0.0);
  if (fnx <= 0 || fny <= 0 || fnz <= 0 || !(fspacing > 0.0) || !(band_mm > 0.0)) return out;
  const std::size_t fn = static_cast<std::size_t>(fnx) * fny * fnz;
  double rmax = 0.0;
  for (std::size_t i = 0; i < span_count; ++i) rmax = std::max(rmax, spans7[7 * i + 6]);
  const double reach = band_mm + rmax;
  std::vector<double> field(fn, reach), surface(fn, band_mm);
  std::size_t stamped = 0;
  for (std::size_t i = 0; i < span_count; ++i) {
    const double* q = spans7 + 7 * i;
    if (!(q[6] > 0.0)) continue;
    stamp_centreline_span(field, surface, fnx, fny, fnz, fspacing, fox, foy, foz,
                          topopt::Vec3{q[0], q[1], q[2]}, topopt::Vec3{q[3], q[4], q[5]},
                          q[6], reach);
    ++stamped;
  }
  out[0] = 1.0; out[1] = static_cast<double>(stamped); out[4] = static_cast<double>(fn); out[8] = reach; out[9] = band_mm;
  out.insert(out.end(), field.begin(), field.end());
  out.insert(out.end(), surface.begin(), surface.end());
  return out;
  }, [](const std::string&) { return std::vector<double>(16, 0.0); });   // [0] = 0: not baked
}

// ★★ THE RUN'S CALL, VERBATIM (maintainer, 2026-09-29: "pass core the same tensor the
// run uses, and take the dead regions from core's report … Preview = run by
// construction"). run_job.cpp `stress_tensor_for_organic`:
//     synthesize_focal_stress(grid, candidate, voxel_region_id, cfg, 0.02, out,
//                             kOrganicSyntheticDeadFloorMPa);
// The fraction is the run's literal and the absolute floor is CORE'S OWN constant,
// passed as `dead_floor`. The bridge used to fold an app-side floor into the fraction
// (`max(fraction, mpa / peak)`), and `(0.005 / peak) · peak` lands one ulp UNDER 0.005
// for about 3 % of peaks — so a wall at exactly the floor was dead in the run and alive
// in the preview. Every synthesis in this file goes through here.
// (OrganicDeadWallParityTests pins this line against run_job.cpp.)
static topopt::SyntheticStressReport synthesize_as_the_run(
    const topopt::VoxelGrid& grid, const std::vector<char>& cand, const std::vector<int>& vr,
    const std::vector<topopt::SyntheticStressRegion>& cfg, std::vector<double>& stress) {
  return topopt::synthesize_focal_stress(grid, cand, vr, cfg, 0.02, stress, topopt::kOrganicSyntheticDeadFloorMPa);
}

// Rows of 4 doubles [region_id, face_id, foci, soft_mm] → core's per-region config.
static std::vector<topopt::SyntheticStressRegion> synthetic_regions_from_rows(
    const double* synth, std::size_t synth_count) {
  std::vector<topopt::SyntheticStressRegion> cfg;
  for (std::size_t k = 0; k + 3 < synth_count; k += 4) {
    topopt::SyntheticStressRegion r;
    r.region_id = static_cast<int>(synth[k]);
    r.face_id = static_cast<int>(synth[k + 1]);
    r.foci = static_cast<int>(synth[k + 2]);
    r.soft_mm = synth[k + 3];
    cfg.push_back(r);
  }
  return cfg;
}

double organic_synthetic_dead_floor_mpa() {
  return guarded_empty("organic_synthetic_dead_floor_mpa",
                       [&]() -> double { return topopt::kOrganicSyntheticDeadFloorMPa; });
}

// ★ CORE'S DEAD-WALL VERDICT, BEFORE THE TRACE (ruling C, 2026-09-29). The preview
// grades a dead wall at the window's middle BEFORE it traces, so it needs core's
// verdict first; this is the same call the trace makes (`synthesize_as_the_run`) on
// the same candidates, ids and tensor, returning only the report. Layout:
//   [0] ran (1/0)  [1] regions  [2] voxels in regions  [3] fully synthetic
//   [4] blended  [5] dead threshold (MPa)  [6] peak von Mises  [7] dead floor bound
//   [8] R = row count, then R rows of 9:
//       region_id, face_id, foci, soft_mm, voxels, fully_synthetic, blended,
//       p99_von_mises, whole_region
std::vector<double> organic_synthetic_report(
    int nx, int ny, int nz, double spacing, double ox, double oy, double oz,
    const std::uint8_t* candidate, std::size_t candidate_count,
    const double* tensor, std::size_t tensor_count,
    const int* region_id, std::size_t region_id_count,
    const double* synth, std::size_t synth_count) {
  return guarded("organic_synthetic_report", [&]() -> std::vector<double> {
  const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
                        static_cast<std::size_t>(nz);
  std::vector<double> out(9, 0.0);
  if (nx <= 0 || ny <= 0 || nz <= 0 || !(spacing > 0.0)) return out;
  if (candidate == nullptr || candidate_count != n) return out;
  if (tensor == nullptr || tensor_count != 6 * n) return out;
  if (region_id == nullptr || region_id_count != n || synth == nullptr || synth_count < 4) return out;
  topopt::VoxelGrid grid;
  grid.nx = nx; grid.ny = ny; grid.nz = nz;
  grid.spacing = spacing;
  grid.origin = topopt::Vec3{ox, oy, oz};
  grid.tags.assign(n, topopt::VoxelTag::Empty);   // voxel_count() is tags.size()
  std::vector<char> cand(n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    cand[i] = candidate[i] != 0 ? 1 : 0;
    if (cand[i]) grid.tags[i] = topopt::VoxelTag::Interior;
  }
  std::vector<int> vr(region_id, region_id + n);
  std::vector<double> stress(tensor, tensor + 6 * n);
  // core refusing → the guard's 9-double header with [0] = 0 ("did not run")
  const topopt::SyntheticStressReport rep =
      synthesize_as_the_run(grid, cand, vr, synthetic_regions_from_rows(synth, synth_count), stress);
  out[0] = 1.0;
  out[1] = static_cast<double>(rep.regions);
  out[2] = static_cast<double>(rep.voxels_in_regions);
  out[3] = static_cast<double>(rep.voxels_fully_synthetic);
  out[4] = static_cast<double>(rep.voxels_blended);
  out[5] = rep.dead_threshold;
  out[6] = rep.peak_von_mises;
  out[7] = rep.dead_floor_bound ? 1.0 : 0.0;
  out[8] = static_cast<double>(rep.per_region.size());
  for (const topopt::SyntheticStressRegionReport& r : rep.per_region)
    out.insert(out.end(),
               {static_cast<double>(r.region_id), static_cast<double>(r.face_id),
                static_cast<double>(r.foci), r.soft_mm, static_cast<double>(r.voxels),
                static_cast<double>(r.fully_synthetic), static_cast<double>(r.blended),
                r.p99_von_mises, r.whole_region ? 1.0 : 0.0});
  return out;
  }, [](const std::string&) { return std::vector<double>(9, 0.0); });
}

// ★★★ THE ORGANIC LATTICE, AS THE PREVIEW NEEDS IT (task 2026-08-22).
//
// ★ WHY THE PREVIEW CAN HAVE THIS AT ALL. The standing note said the strut preview
// could draw only DOUBLED, organic having "no cells at all, only traced curves". The
// gate was never the curves — it was the INPUT: `trace_organic_lattice` wants the full
// per-voxel stress TENSOR (6 components, Voigt, MPa), and the preview only ever held
// the von Mises SCALAR. But the tensor already crosses this bridge for the load-flow
// overlay (`OptimizeVariant::stress_tensor_field`), so nothing new has to be solved or
// exported — it only has to be handed to the tracer.
//
// ★ CURVES OUT, NOT GEOMETRY. `generate_organic_lattice` sweeps solids and welds them;
// that is for the exporter. A preview wants CENTRELINES and radii, which the tracer
// already produced — every polyline segment and every connector, as capsules. The part
// and region clip is applied by the renderer's own field, exactly as it is for the
// octet march, so no clip is duplicated here.
//
// ★ ONE FLAT ARRAY OUT, header then payload — a POD struct does not survive this
// boundary and `std::vector` INPUTS do not either (see `lattice_member_thickness_mm`).
//
//   [0]  1 = traced, 0 = refused (bad sizes / core threw)
//   [1]  span count            [2]  curve count        [3]  connector count
//   [4]  FIELD cell count      [5]  min spacing used   [6]  max spacing used
//   [7]  degenerate fraction   [8]  band (mm)          [9]  design-grid voxel count n
//   [10]  traced segment count (curves' segments + connectors)
//   ★ THE COUNTERS (reviewer, 2026-09-04: "dump these for the cube run" — the grower's
//   own counters, `OrganicGenStats.growth_*`, and the tracer's stop counters,
//   `OrganicReport.stop_*`; a preview that shows a shape must also say WHY it stopped):
//   [11] growth_seeds        [12] growth_curves       [13] growth_steps
//   [14] growth_blocked      [15] growth_clamped      [16] growth_branches
//   [17] growth_branch_refused [18] growth_joins      [19] growth_join_refused_span
//   [20] growth_tip_budget_hit (0/1)   [21..31] on the TRACED report:
//   [21] stop_left_region    [22] stop_hit_d_test     [23] stop_no_direction
//   [24] stop_step_budget    [25] stop_turned_too_far [26] stop_self_revisit
//   [27] seeds_offered       [28] seeds_traced        [29] seeds_too_close
//   [30] curves_too_short    [31] step_budget_hits
//   ★ THE LENGTH CENSUS of the EMISSION the preview bakes (OrganicGenStats.census_*;
//   the same stages the run's receipt names): [32] grown/traced input length,
//   [33..44] census_len_mm[emitted, node_merge, base_cut, support_prune,
//   stranded_drop, ground_tie, branch_support, dangling, stranded_drop_2, fill_mat,
//   finish, written] (−1 = the pass did not run), [45] written components,
//   [46] 1 = emission ran, [47] RETIRED — NaN, never read (it carried the overhang
//   fillet's arched-span count; core #358 removed the fillet stage, so the number is
//   ABSENT, not zero)
//   ★ [59] 1 = the SYNTHESISED von Mises (n doubles) follows the surface field, before
//   the spans — what the tracer actually saw, so the stress map can paint it.
//   ★ THE PHASE CLOCK (2026-09-06: his part sat 12 min 26 s at "Rebuilding the
//   lattice" and only a `sample` of the process could say where; now the header
//   says): [56] trace/grow seconds, [57] emission seconds (node merge, base cut,
//   support raster and arches, ties, finish — the run's own passes), [58] bake
//   seconds (the capsule stamp into the two fields). Wall clock, this thread.
//   [48 ..]                    the CENTRELINE distance field, [4] doubles (mm, ≥ 0,
//                              clamped at [8] = reach = band + largest radius)
//   [48 + field ..]            per-voxel relative density on the DESIGN grid, n doubles
//   [48 + field + n ..]        the SURFACE distance field, [4] doubles (min over spans of
//                              centreline − radius, clamped at the band)
//   then                       the emitted spans, 7 doubles each (a, b, r)
std::vector<double> organic_preview_field(
    int nx, int ny, int nz, double spacing, double ox, double oy, double oz,
    const std::uint8_t* candidate, std::size_t candidate_count,
    const double* tensor, std::size_t tensor_count,
    const double* spacing_mm, std::size_t spacing_count,
    double min_extrudable_width_mm,
    double build_x, double build_y, double build_z,
    double overhang_angle_deg, double rho_min, double rho_max,
    // ★ THE USER'S OTHER ORGANIC PICKS (maintainer, 2026-09-03: the sample re-traces
    // with every setting): an explicit strut diameter (0 ⇒ core derives it from the
    // density band), and GROWN with its layer height (grow == 0 ⇒ traced). Both go to
    // the same production functions the run uses — trace_organic_lattice /
    // grow_organic_lattice — nothing preview-only.
    double strut_diameter_mm, int grow, double layer_height_mm,
    // ★ WHETHER A CURVE END THAT LEFT THE REGION IS AN ANCHOR — run_job's rule
    // (`op.anchor_at_region_boundary = shell_is_written`, `outer_finish != "skin"`):
    // on a BARE lattice there is no shell to land on, the end is not an anchor, and
    // the dangling-end trim cuts it back to its last connector. A preview that
    // assumed anchors drew a crisper face than the bare run builds.
    int anchor_at_boundary,
    // ★★★ THE TIES (his walk, 2026-09-07: "There are no horizontal struts whatsoever …
    // none of these vertical struts are connected … That means half the algorithm isn't
    // running"). He was exactly right. `OrganicParams::transfer_ties` DEFAULTS TO FALSE;
    // run_job sets it from the job (`op.transfer_ties = jg.organic_transfer_ties`, and
    // the app's default is ON) and this preview never set it at all — so every grown
    // picture the app has ever drawn was pillars with nothing across them, while the run
    // built the cross-members. `tie_swirl` rode along for the same reason.
    int transfer_ties, double tie_swirl,
    // ★★★ THE PER-VOXEL BEAD (`op.strut_diameter_field = &bead` in run_job). The run
    // computes a strut diameter for EVERY candidate from the mass coupling at that
    // voxel's (spacing, density), floored at the stated minimum extrudable width; the
    // preview passed only the scalar, so it drew ONE thickness everywhere while the
    // file varies. Null, or the wrong length, ⇒ the scalar, as core documents.
    const double* bead_mm, std::size_t bead_count,
    // ★ 1 = bake what the FILE contains (the emission's post-pass spans: node merge,
    // base cut, support arches, ties); 0 = bake the TRACED/GROWN curves themselves,
    // before any repair — the "show without repairs" preview (maintainer,
    // 2026-09-05). The census still names how many spans the repairs would arch.
    int emit_repairs,
    // ★ SYNTHETIC STRESS ON UNLOADED WALLS — core's own function (2026-09-06). See the
    // header. region_id per voxel (0 = none), synth rows of 4. The dead test takes NO
    // numbers from the caller: `synthesize_as_the_run` passes the run's own (below).
    const int* region_id, std::size_t region_id_count,
    const double* synth, std::size_t synth_count,
    double seed_ratio, double test_ratio, double min_length_ratio,
    // The field to bake the traced capsules into: its own grid, which is the REGION's
    // bbox rather than the part's, so the voxel can be a fraction of the design grid's.
    int fnx, int fny, int fnz, double fspacing,
    double fox, double foy, double foz, double band_mm) {
  return guarded("organic_preview_field", [&]() -> std::vector<double> {
  const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
                        static_cast<std::size_t>(nz);
  // ★ 64-double header (was 48): [48..55] the synthetic-stress report, then
  // out[55] rows of 7 per region BEFORE the field.
  std::vector<double> out(64, 0.0);
  if (nx <= 0 || ny <= 0 || nz <= 0 || !(spacing > 0.0)) return out;
  if (candidate == nullptr || candidate_count != n) return out;
  if (tensor == nullptr || tensor_count != 6 * n) return out;
  if (spacing_mm == nullptr || spacing_count != n) return out;
  if (!(min_extrudable_width_mm > 0.0)) return out;   // §2c: printability is user input

  topopt::VoxelGrid grid;
  grid.nx = nx; grid.ny = ny; grid.nz = nz;
  grid.spacing = spacing;
  grid.origin = topopt::Vec3{ox, oy, oz};
  grid.tags.assign(n, topopt::VoxelTag::Empty);

  std::vector<char> cand(n, 0);
  std::vector<double> sep(n, 0.0);
  bool any = false;
  for (std::size_t i = 0; i < n; ++i) {
    // ★ A CANDIDATE NEEDS A SEPARATION. Core throws on a non-positive spacing anywhere
    // on the candidate set, so a voxel the caller marked but gave no spacing for is
    // dropped here rather than turned into an exception the UI cannot act on.
    const bool c = candidate[i] != 0 && spacing_mm[i] > 0.0;
    cand[i] = c ? 1 : 0;
    sep[i] = c ? spacing_mm[i] : 0.0;
    grid.tags[i] = c ? topopt::VoxelTag::Interior : topopt::VoxelTag::Empty;
    any = any || c;
  }
  if (!any) return out;

  std::vector<double> stress(tensor, tensor + 6 * n);

  // ★ SYNTHETIC STRESS ON UNLOADED WALLS — CORE'S OWN FUNCTION, called exactly as the
  // run calls it (`synthesize_as_the_run`), on the same per-region config the job
  // carries and on the tensor as given. The app injects nothing and zeroes nothing.
  topopt::SyntheticStressReport srep;
  bool synth_ran = false;
  if (region_id != nullptr && region_id_count == n && synth != nullptr && synth_count >= 4) {
    std::vector<int> vr(region_id, region_id + n);
    const std::vector<topopt::SyntheticStressRegion> cfg = synthetic_regions_from_rows(synth, synth_count);
    try {
      srep = synthesize_as_the_run(grid, cand, vr, cfg, stress);
      synth_ran = true;
    } catch (...) {
      synth_ran = false;
    }
  }
  std::vector<double> synth_rows;
  if (synth_ran) {
    for (const topopt::SyntheticStressRegionReport& r : srep.per_region) {
      synth_rows.insert(synth_rows.end(),
                        {static_cast<double>(r.region_id), static_cast<double>(r.face_id),
                         static_cast<double>(r.foci), r.soft_mm, static_cast<double>(r.voxels),
                         static_cast<double>(r.fully_synthetic), static_cast<double>(r.blended)});
    }
  }

  topopt::OrganicParams p;
  p.build_dir = topopt::Vec3{build_x, build_y, build_z};
  p.min_extrudable_width_mm = min_extrudable_width_mm;
  p.overhang_angle_deg = overhang_angle_deg;
  p.rho_min = rho_min;
  p.rho_max = rho_max;
  p.strut_diameter_mm = strut_diameter_mm > 0.0 ? strut_diameter_mm : 0.0;
  // ★ A STATED WIDTH IS NOT CALIBRATED (core #358: `op.bead_is_stated =
  // jg.organic_strut_width_mm > 0`, run_job.cpp). The caller passes the stated width
  // here and 0 when none was stated, so this is the run's own test. Without it the run
  // shipped radius = stated/2 while the preview still scaled every radius by the
  // union calibration's k.
  p.bead_is_stated = strut_diameter_mm > 0.0;
  // ★ The run defers only under `organic_calibrate_on_shipped`, which the app never
  // writes (core's default is false): `op.defer_bead_calibration =
  // jg.organic_calibrate_on_shipped && !bead_is_stated`.
  p.defer_bead_calibration = false;
  p.layer_hint_mm = (grow != 0 && layer_height_mm > 0.0) ? layer_height_mm : 0.0;
  p.anchor_at_region_boundary = anchor_at_boundary != 0;
  p.transfer_ties = transfer_ties != 0;
  // ★ the seeding boost — only what the caller states; core's defaults otherwise
  if (seed_ratio > 0.0) p.seed_ratio = seed_ratio;
  if (test_ratio > 0.0) p.test_ratio = test_ratio;
  if (min_length_ratio > 0.0) p.min_length_ratio = min_length_ratio;
  p.tie_swirl = tie_swirl;
  // ★ AND THE RUN'S OWN DENSITY FLOOR: `op.rho_min = max(band_rho_min,
  // kOrganicVdiDensityFloor)` (run_job.cpp). Passing the band raw let the preview grade
  // below a density the run will not build.
  p.rho_min = std::max(p.rho_min, topopt::kOrganicVdiDensityFloor);
  // ★ the run's per-voxel bead, when the caller computed one (see above). The vector
  // must outlive the trace, so it is declared here and never reallocated.
  std::vector<double> bead;
  if (bead_mm != nullptr && bead_count == n) {
    bead.assign(bead_mm, bead_mm + n);
    p.strut_diameter_field = &bead;
  }

  topopt::OrganicLattice lat;
  topopt::OrganicGenStats gstats;   // the grower's own counters (run_job: `&oo.growth`)
  topopt::OrganicGenStats emit_stats;  // the emission's census (what the file is built from)
  bool emit_ran = false;
  using phase_clock = std::chrono::steady_clock;
  auto phase_seconds = [](phase_clock::time_point t0) {
    return std::chrono::duration<double>(phase_clock::now() - t0).count();
  };
  double trace_seconds = 0.0, emit_seconds = 0.0, bake_seconds = 0.0;
  const phase_clock::time_point trace_t0 = phase_clock::now();
  // ★ THE SAME BRANCH THE RUN TAKES (run_job.cpp: `oo.lat = jg.organic_growth ?
  // grow_organic_lattice(...) : trace_organic_lattice(...)`). Core refusing the trace →
  // the guard's zero header ([0] = 0): the caller says so rather than drawing something.
  lat = (grow != 0 && layer_height_mm > 0.0)
            ? topopt::grow_organic_lattice(grid, cand, stress, sep, nullptr, p, &gstats)
            : topopt::trace_organic_lattice(grid, cand, stress, sep, nullptr, p);
  trace_seconds = phase_seconds(trace_t0);

  // ── ★★★ THE CAPSULES, BAKED TO A DISTANCE FIELD ─────────────────────────────
  //
  // ★ WHY A FIELD AND NOT THE SPANS THEMSELVES. The renderer already sphere-traces
  // volume textures (the part SDF, the region SDF) and clips against them; a strut
  // field drops straight into that machinery as one more `max()` term. The
  // alternative — shipping ~100k centreline segments to the GPU with a uniform-grid
  // index and marching them in world space — is a second renderer for a picture the
  // existing one can already draw.
  //
  // ★ AND WHY THE BAKE IS HERE RATHER THAN IN SWIFT. It is a SCATTER: every span
  // stamps its own bounding box. On his part that is ~10^8 distance evaluations, which
  // is a second of C++ and a minute of Swift. Nothing about it is rendering policy —
  // it is the distance to a union of capsules.
  //
  // ★ THE FIELD IS CLAMPED AT `band_mm`, WHICH IS SAFE IN THE ONE DIRECTION THAT
  // MATTERS. A clamped value is an UNDER-estimate of the true distance, so a sphere
  // trace against it takes a shorter step and can never overshoot a strut. It only
  // costs steps in empty space — and inside a region the curve separation is a few mm,
  // so almost every point is within the band anyway.
  const std::size_t fn = static_cast<std::size_t>(fnx) * static_cast<std::size_t>(fny) *
                         static_cast<std::size_t>(fnz);
  std::vector<double> field, surface_field;
  std::size_t span_count = 0;
  double reach_all = band_mm;
  // Function scope: the FIELD is optional (a caller may want only the spans) but the
  // span list is returned either way.
  std::vector<topopt::OrganicSpan> emitted;
  if (fnx > 0 && fny > 0 && fnz > 0 && fspacing > 0.0 && band_mm > 0.0 && fn > 0) {
    auto stamp = [&](const topopt::Vec3& a, const topopt::Vec3& b, double r) {
      ++span_count;
      stamp_centreline_span(field, surface_field, fnx, fny, fnz, fspacing, fox, foy, foz,
                            a, b, r, reach_all);
    };
    struct NullSink : topopt::TriangleSink {
      void add_triangle(const topopt::Vec3&, const topopt::Vec3&,
                        const topopt::Vec3&) override {}
    } sink;
    // ★ THE LAYER HEIGHT THE MACHINE WILL USE (run_job.cpp: `organic.lat.layer_height_mm
    // = job.loads.layer_height_mm`, set on BOTH paths before emission). Without it the
    // base trim (`trim_below_base && layer_height_mm > 0`) and the mid-air-start raster
    // are SKIPPED, and the preview keeps material the file cuts (measured 2026-09-04).
    lat.layer_height_mm = layer_height_mm > 0.0 ? layer_height_mm : 0.0;
    // ★ THE BOUNDARY THE PASSES READ (run_job.cpp `lattice_boundary_for`: a voxel base
    // at iso 0.5 with a 2·cell window, plus the shell where one is written). Without
    // it the emission's breach checks (`boundary->signed_distance(c) < rmin`) and the
    // span clip never ran in the preview, and the support pass laid legs the file
    // cannot contain — measured 2026-09-04: the sample's support stage ADDED 70 % where
    // core's own run on the cube CUT 42 %. The region's candidate set IS the base here
    // (the sample's box; a part's declared region); a written shell has no preview
    // object yet, so a bare job is what this mirrors.
    topopt::LatticeBoundary boundary;
    std::vector<double> boundary_density(cand.size(), 0.0);
    for (std::size_t i = 0; i < cand.size(); ++i) boundary_density[i] = cand[i] ? 1.0 : 0.0;
    double sep_hi = 0.0;
    for (std::size_t i = 0; i < sep.size(); ++i)
      if (cand[i] && sep[i] > sep_hi) sep_hi = sep[i];
    boundary.set_voxel_base(&grid, &boundary_density, 0.5, 2.0 * (sep_hi > 0.0 ? sep_hi : spacing));
    const phase_clock::time_point emit_t0 = phase_clock::now();
    // ★ THE EMISSION IS THE WAIT (measured 2026-09-06 on his part: trace 0.2 s,
    // emission 186–191 s, stamp 0.3 s). With repairs hidden it is not drawn, so it is
    // not run: the traced picture lands in seconds, and the census says the emission
    // did not run rather than pretending. A caller that wants both draws the traced
    // set first and asks again with repairs on (the two-stage bake).
    if (emit_repairs != 0) {
      try {
        emit_stats = topopt::generate_organic_lattice(lat, sink, &boundary, 8, nullptr, &emitted);   // run_job passes 8
        emit_ran = true;
      } catch (...) {
        emitted.clear();
      }
    }
    emit_seconds = phase_seconds(emit_t0);
    if (emit_repairs == 0) {
      // ★ WITHOUT REPAIRS: the curves and connectors as traced, not the emitted set.
      emitted.clear();
      for (const topopt::OrganicCurve& c : lat.curves) {
        for (std::size_t t = 1; t < c.points.size(); ++t)
          emitted.push_back({c.points[t - 1], c.points[t], c.radius_mm});
      }
      for (const topopt::OrganicConnector& cn : lat.connectors)
        emitted.push_back({cn.a, cn.b, cn.radius_mm > 0.0 ? cn.radius_mm : 0.5 * p.min_extrudable_width_mm});
    }
    double rmax = 0.0;
    for (const topopt::OrganicSpan& sp : emitted) rmax = std::max(rmax, sp.r);
    reach_all = band_mm + rmax;
    const phase_clock::time_point bake_t0 = phase_clock::now();
    field.assign(fn, reach_all);
    surface_field.assign(fn, band_mm);
    for (const topopt::OrganicSpan& sp : emitted) {
      if (!(sp.r > 0.0)) continue;
      stamp(sp.a, sp.b, sp.r);
    }
    bake_seconds = phase_seconds(bake_t0);
  }

  double lo = 0.0, hi = 0.0;
  bool first = true;
  for (std::size_t i = 0; i < lat.spacing_used_mm.size() && i < n; ++i) {
    const double s = lat.spacing_used_mm[i];
    if (!(s > 0.0)) continue;
    if (first) { lo = hi = s; first = false; }
    else { lo = std::min(lo, s); hi = std::max(hi, s); }
  }

  out[0] = 1.0;
  out[1] = static_cast<double>(span_count);   // EMITTED spans, post-clip
  out[2] = static_cast<double>(lat.curves.size());
  out[3] = static_cast<double>(lat.connectors.size());
  out[4] = static_cast<double>(field.size());
  out[5] = lo;
  out[6] = hi;
  out[7] = lat.report.degenerate_fraction;
  out[8] = reach_all;   // the clamp of BOTH channels
  out[9] = static_cast<double>(n);
  // ★ THE TRACED SEGMENT COUNT, so the gap between what was TRACED and what is
  // EMITTED is a number on the receipt rather than a claim. The four post-trace passes
  // (node merge, free-end tie, support prune, stranded drop) live in that gap; a
  // preview that shows the traced set is showing struts the file does not contain.
  {
    std::size_t traced = lat.connectors.size();
    for (const topopt::OrganicCurve& c : lat.curves) {
      if (c.points.size() > 1) traced += c.points.size() - 1;
    }
    out[10] = static_cast<double>(traced);
  }
  out[32] = emit_stats.census_grown_len_mm;
  for (int c = 0; c < topopt::OrganicGenStats::kCensusStages && c < 12; ++c)
    out[33 + c] = emit_stats.census_len_mm[c];
  out[45] = static_cast<double>(emit_stats.census_components[topopt::OrganicGenStats::CensusWritten]);
  out[46] = emit_ran ? 1.0 : 0.0;
  out[47] = std::numeric_limits<double>::quiet_NaN();   // retired: the fillet stage is gone (#358)
  out[11] = static_cast<double>(gstats.growth_seeds);
  out[12] = static_cast<double>(gstats.growth_curves);
  out[13] = static_cast<double>(gstats.growth_steps);
  out[14] = static_cast<double>(gstats.growth_blocked);
  out[15] = static_cast<double>(gstats.growth_clamped);
  out[16] = static_cast<double>(gstats.growth_branches);
  out[17] = static_cast<double>(gstats.growth_branch_refused);
  out[18] = static_cast<double>(gstats.growth_joins);
  out[19] = static_cast<double>(gstats.growth_join_refused_span);
  out[20] = gstats.growth_tip_budget_hit ? 1.0 : 0.0;
  out[21] = static_cast<double>(lat.report.stop_left_region);
  out[22] = static_cast<double>(lat.report.stop_hit_d_test);
  out[23] = static_cast<double>(lat.report.stop_no_direction);
  out[24] = static_cast<double>(lat.report.stop_step_budget);
  out[25] = static_cast<double>(lat.report.stop_turned_too_far);
  out[26] = static_cast<double>(lat.report.stop_self_revisit);
  out[27] = static_cast<double>(lat.report.seeds_offered);
  out[28] = static_cast<double>(lat.report.seeds_traced);
  out[29] = static_cast<double>(lat.report.seeds_too_close);
  out[30] = static_cast<double>(lat.report.curves_too_short);
  out[31] = static_cast<double>(lat.report.step_budget_hits);
  out[48] = synth_ran ? 1.0 : 0.0;
  out[49] = static_cast<double>(srep.regions);
  out[50] = static_cast<double>(srep.voxels_in_regions);
  out[51] = static_cast<double>(srep.voxels_fully_synthetic);
  out[52] = static_cast<double>(srep.voxels_blended);
  out[53] = srep.dead_threshold;
  out[54] = srep.peak_von_mises;
  out[55] = static_cast<double>(synth_rows.size() / 7);
  out[56] = trace_seconds;
  out[57] = emit_seconds;
  out[58] = bake_seconds;
  out.insert(out.end(), synth_rows.begin(), synth_rows.end());
  out.insert(out.end(), field.begin(), field.end());
  if (lat.relative_density.size() == n) {
    out.insert(out.end(), lat.relative_density.begin(), lat.relative_density.end());
  } else {
    out.insert(out.end(), n, 0.0);
  }
  out.insert(out.end(), surface_field.begin(), surface_field.end());
  // ★★★ THE SYNTHESISED VON MISES (his walk, 2026-09-07: "The synthetic stresses do
  // not seem to exist on the back wall — that, or they are not being visualized").
  // They existed: core replaced them in `stress` above and the tracer used them. But
  // the app's stress map is painted from the SOLVE's field, so the synthetic load was
  // invisible in the one view that exists to show where the part is working. Returning
  // the field the tracer actually saw is the only way the picture and the trace can
  // agree about it. Voigt with TRUE shear, core's own convention.
  if (synth_ran) {
    out[59] = 1.0;
    out.reserve(out.size() + n);
    for (std::size_t i = 0; i < n; ++i) {
      const double* m = &stress[6 * i];
      const double a = (m[0] - m[1]) * (m[0] - m[1]) + (m[1] - m[2]) * (m[1] - m[2]) +
                       (m[2] - m[0]) * (m[2] - m[0]);
      const double b = 3.0 * (m[3] * m[3] + m[4] * m[4] + m[5] * m[5]);
      out.push_back(std::sqrt(0.5 * a + b));
    }
  }
  // ★ THE EMITTED SPANS THEMSELVES, LAST — 7 doubles each (a, b, r). The FIELD is what
  // the march samples; these are for a caller that wants the geometry directly, e.g.
  // the settings sample, which builds capsules rather than sphere-tracing a volume.
  // Post-clip, same list the field was stamped from, so the two cannot disagree.
  for (const topopt::OrganicSpan& sp : emitted) {
    if (!(sp.r > 0.0)) continue;
    out.insert(out.end(), {sp.a.x, sp.a.y, sp.a.z, sp.b.x, sp.b.y, sp.b.z, sp.r});
  }
  return out;
  }, [](const std::string&) { return std::vector<double>(64, 0.0); });   // [0] = 0
}

// ★★ CORE'S OWN CELL-SIZE BAND FOR ORGANIC, READ BY THE PREVIEW (maintainer,
// 2026-09-06: "auto cell grade looked incredibly sparse — is it using the octet
// preview settings?" It was: with nothing picked the trace read the octet window).
// This forwards `organic_recommend_band` — the pure function run_job calls with the
// same arguments (run_job.cpp `[recommend]`): the tracer's print floor
// 0.5·bead·√(3π), the solve voxel, `OrganicParams::resolution_floor_voxels`,
// `kOrganicRecommendCellsAcrossMember`, the look and the steps. Nothing is derived here.
//
//   regions: rows of 5 — face_id, depth_mm, extent_short_mm, stress_p50, stress_p99
//   out: [0] lo_mm [1] hi_mm [2] printability_floor [3] resolution_floor
//        [4] member_ceiling [5] extent_ceiling [6] collapsed [7] look_cell_mm
//        [8] grade_ratio [9] candidate count N, then N rows of 3: lo, hi, source
//        (0 grid, 1 pair, 2 look, 3 look_pair, 4 look_step, 5 other)
std::vector<double> organic_recommend_band(const double* regions, std::size_t region_count,
                                           double min_extrudable_width_mm, double voxel_mm,
                                           double look_cells_across, int steps) {
  return guarded("organic_recommend_band", [&]() -> std::vector<double> {
  std::vector<double> out(10, 0.0);
  if (regions == nullptr || region_count == 0 || !(min_extrudable_width_mm > 0.0) ||
      !(voxel_mm > 0.0)) return out;
  std::vector<topopt::OrganicRecommendRegion> rr;
  for (std::size_t i = 0; i < region_count; ++i) {
    topopt::OrganicRecommendRegion q;
    q.face_id = static_cast<int>(regions[5 * i]);
    q.depth_mm = regions[5 * i + 1];
    q.extent_short_mm = regions[5 * i + 2];
    q.stress_p50 = regions[5 * i + 3];
    q.stress_p99 = regions[5 * i + 4];
    rr.push_back(q);
  }
  // core refusing → the guard's ten zeros, the same answer as the early return above
  const topopt::OrganicRecommendBand B = topopt::organic_recommend_band(
      rr, 0.5 * min_extrudable_width_mm * std::sqrt(3.0 * 3.14159265358979323846),
      voxel_mm, topopt::OrganicParams{}.resolution_floor_voxels,
      topopt::kOrganicRecommendCellsAcrossMember, look_cells_across, steps);
  out[0] = B.lo_mm; out[1] = B.hi_mm;
  out[2] = B.printability_floor_mm; out[3] = B.resolution_floor_mm;
  out[4] = B.member_ceiling_mm; out[5] = B.extent_ceiling_mm;
  out[6] = B.collapsed ? 1.0 : 0.0;
  out[7] = B.look_cell_mm; out[8] = B.grade_ratio;
  out[9] = static_cast<double>(B.candidates.size());
  for (const topopt::OrganicRecommendCandidate& c : B.candidates) {
    double src = 5.0;
    if (c.source == "grid") src = 0.0;
    else if (c.source == "pair") src = 1.0;
    else if (c.source == "look") src = 2.0;
    else if (c.source == "look_pair") src = 3.0;
    else if (c.source == "look_step") src = 4.0;
    out.insert(out.end(), {c.lo, c.hi, src});
  }
  return out;
  }, [](const std::string&) { return std::vector<double>(10, 0.0); });
}

// ★★ CORE'S OWN DYADIC CELL PLAN, READ BY THE PREVIEW (task item 3: "Is there *NO*
// way to make the *PREVIEW* lattice grade cell size?").
//
// The preview drew ONE cell size for the whole part while a swept run gives every
// region the coarsest dyadic cell its own member can hold. This forwards
// `plan_cell_sizes` verbatim — the app decides nothing about which cell goes where,
// exactly as `lattice_member_thickness_mm` above forwards the width law.
//
// ★ THE RETURN IS ONE FLAT ARRAY, header then payload, because the alternative is a
// POD struct across the Swift/C++ boundary and this file already learned what that
// costs (`std::vector` INPUTS do not survive it). Layout:
//
//     [0] ok            1, or the array is empty
//     [1..3] nx ny nz   BASE-CELL grid dims (NOT the voxel grid)
//     [4..6] ox oy oz   base-cell grid origin, model mm
//     [7] base_cell_mm  S0
//     [8] max_level     levels run 0..max_level; cell(L) = S0 * 2^L
//     [9 ..]            one level per base cell, x fastest, -1 = not latticed
//     [9+N ..]          one reject reason per base cell: 0 latticed / not a
//                       candidate, 1 MEMBER TOO THIN, 2 STRUT UNPRINTABLE
//
// The caller MUST take the origin, dims and S0 from here rather than deriving its
// own: the whole reason coarse and fine cells meet at shared nodes is that every
// level-L cell sits on an ALIGNED 2^L block of THIS grid. A base grid half a cell
// off would put a strut end in the middle of a neighbour's face — a floating end,
// which is the one thing the dyadic ladder exists to prevent.
std::vector<double> lattice_cell_size_plan(
    int nx, int ny, int nz, double spacing, double ox, double oy, double oz,
    const std::uint8_t* candidate, std::size_t candidate_count,
    const double* rho, std::size_t rho_count,
    const double* width, std::size_t width_count,
    double min_cell_mm, double max_cell_mm, double min_extrudable_width_mm,
    int cap_radius_voxels, const std::string& topology,
    const double* desired_cell_mm, std::size_t desired_count,
    double cells_per_member_floor) {
  return guarded_empty("lattice_cell_size_plan", [&]() -> std::vector<double> {
  const std::size_t want =
      static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
      static_cast<std::size_t>(nz);
  if (nx <= 0 || ny <= 0 || nz <= 0) return {};
  if (!(spacing > 0.0)) return {};
  if (candidate == nullptr || rho == nullptr || width == nullptr) return {};
  if (candidate_count != want || rho_count != want || width_count != want) return {};
  if (!(min_cell_mm > 0.0) || !(max_cell_mm >= min_cell_mm)) return {};
  if (!(min_extrudable_width_mm > 0.0) || cap_radius_voxels <= 0) return {};

  const topopt::LatticeTopology topo = live_topology(topology);

  topopt::VoxelGrid grid;
  grid.nx = nx; grid.ny = ny; grid.nz = nz;
  grid.spacing = spacing;
  grid.origin = topopt::Vec3{ox, oy, oz};
  grid.tags.assign(want, topopt::VoxelTag::Empty);

  std::vector<char> cand(want, 0);
  std::vector<double> rho_v(want, 0.0), width_v(want, 0.0);
  for (std::size_t i = 0; i < want; ++i) {
    const bool c = candidate[i] != 0;
    cand[i] = c ? 1 : 0;
    grid.tags[i] = c ? topopt::VoxelTag::Interior : topopt::VoxelTag::Empty;
    rho_v[i] = rho[i];
    width_v[i] = width[i];
  }

  topopt::CellPlanParams pp;
  pp.topology = topo;
  pp.mode = topopt::CellSizeMode::Swept;
  pp.min_cell_size_mm = min_cell_mm;
  pp.max_cell_size_mm = max_cell_mm;
  pp.min_extrudable_width_mm = min_extrudable_width_mm;
  pp.thickness_cap_voxels = cap_radius_voxels;
  // ★★★ THE FLOOR THE PLANNER CULLS BY, AND IT IS THE LAST CONSUMER OF IT
  // (maintainer, 2026-08-22: "Why is there only lattice in the back of these walls??").
  //
  // ★ CORE CULLS A CELL WHOSE MEMBER CANNOT HOLD `N*` OF IT, and with this left at 0
  // that N* is `lattice_cells_per_member_min(topology)` — the ACCURACY floor of 5 —
  // however far the stage mode had relaxed. So the app asked for a 4.4 mm cell in his
  // 11 mm wall, core required 5 x 4.4 = 22.0 mm of member to keep it, and culled the
  // whole wall to SOLID. The only material that survived was the thick spine behind
  // it, which is precisely "only lattice in the back".
  //
  // ★ THE FLOOR HAD FOUR CONSUMERS AND THIS WAS THE FOURTH: the per-region derivation,
  // the Auto window's ceiling, the scene's own `minCellsPerMember`, and this. Fixing
  // the first three moved the numbers the app computes and left the one that decides
  // what is actually KEPT still dividing by 5.
  //
  // 0 keeps the accuracy floor, so every pre-existing caller is unchanged.
  pp.cells_per_member_floor_override = cells_per_member_floor;

  // ★★ FIT IS THE OTHER PLANNER, AND FOR A THIN WALL IT IS THE RIGHT ONE
  // (maintainer, 2026-08-20: "I set the cell size to Fit and it still looks like
  // shit"). Fit picks S = W / N* per declared region — the cell is CHOSEN so exactly
  // N* fit across the member, so the cells-per-member floor is satisfied BY
  // CONSTRUCTION and nothing is culled. That is why core is content to refuse Fit
  // alongside sub-floor retention: Fit does not need it.
  //
  // `desired_cell_mm` is grid-indexed — the S_want of the region owning each
  // candidate voxel, which the caller gets from `lattice_derive_cell_for_member`.
  // Absent ⇒ the swept planner, exactly as before.
  // Core refusing the inputs → the guard's empty plan; the caller says it has none.
  topopt::CellSizePlan plan;
  const bool fit = desired_cell_mm != nullptr && desired_count == want;
  if (fit) {
    pp.mode = topopt::CellSizeMode::Fit;
    std::vector<double> want_v(desired_cell_mm, desired_cell_mm + want);
    plan = topopt::plan_cell_sizes_fit(grid, rho_v, cand, width_v, want_v, pp);
  } else {
    plan = topopt::plan_cell_sizes(grid, rho_v, cand, width_v, pp);
  }

  const std::size_t cells =
      static_cast<std::size_t>(plan.nx) * static_cast<std::size_t>(plan.ny) *
      static_cast<std::size_t>(plan.nz);
  if (cells == 0 || plan.level.size() != cells) return {};

  std::vector<double> out;
  out.reserve(9 + 2 * cells);
  out.push_back(1.0);
  out.push_back(static_cast<double>(plan.nx));
  out.push_back(static_cast<double>(plan.ny));
  out.push_back(static_cast<double>(plan.nz));
  out.push_back(plan.origin.x);
  out.push_back(plan.origin.y);
  out.push_back(plan.origin.z);
  out.push_back(plan.base_cell_mm);
  out.push_back(static_cast<double>(plan.max_level));
  for (std::size_t i = 0; i < cells; ++i) {
    out.push_back(static_cast<double>(plan.level[i]));
  }
  // …then WHY each rejected cell was rejected, which sub-floor retention needs:
  // reason 1 (member too thin) is the only one retention may overrule; reason 2
  // (strut unprintable) is a fact about the printer and is never rescued.
  for (std::size_t i = 0; i < cells; ++i) {
    out.push_back(i < plan.reject_reason.size()
                      ? static_cast<double>(plan.reject_reason[i]) : 0.0);
  }
  return out;
  });
}

// Core's own sub-floor retention ceiling — the fraction of the part's peak stress a
// region must stay under before lattice may be kept below the cells-per-member floor.
// Read, never hardcoded: it is a measured constant and it is core's to move.
double lattice_subfloor_retention_fraction() {
  return guarded_empty("lattice_subfloor_retention_fraction", [&]() -> double {
    return topopt::lattice_subfloor_retention_stress_fraction();
  });
}

// Every function below takes a topology id and answers ONLY for a type core calls live
// (`live_topology`): anything else is the function's invalid result with core's reason —
// in the struct's `reason` where it has one, and in bridge_last_refusal() always.
double lattice_aesthetic_density_ceiling(const std::string& topology) {
  // ★ Core's per-type ceiling (#358). Octet returns EXACTLY octet_aesthetic_density_ceiling()
  // (core asserts it with ==), so the swap moved no bytes. Any other type: 0 = "none".
  return guarded_empty("lattice_aesthetic_density_ceiling", [&]() -> double {
    return topopt::lattice_aesthetic_density_ceiling(live_topology(topology));
  });
}

double lattice_strut_diameter_mm(const std::string& topology, double rho,
                                 double cell_size_mm) {
  // Core's PER-TYPE law (#358 R1): octet's branch is exactly octet_strut_diameter_mm, and
  // a type without a measured table refuses — 0 here, "no core number" to the caller.
  // Inventing one is how the app once ended up with a second law.
  return guarded_empty("lattice_strut_diameter_mm", [&]() -> double {
    const topopt::LatticeTopology topo = live_topology(topology);
    if (!(cell_size_mm > 0.0)) return 0.0;
    if (!std::isfinite(rho) || rho < 0.0) return 0.0;
    return topopt::lattice_strut_diameter_mm(topo, rho, cell_size_mm);
  });
}

double lattice_min_printable_cell_mm(const std::string& topology,
                                     double min_extrudable_width_mm,
                                     double max_relative_density) {
  // ★★ E1 (#358 26a37f64; the reviewer's ruling, 2026-10-08: "merge it, delete the bridge's own
  // composition, call core's function, and pin the literals 2.25 / 1.173"). Core's ONE function for
  // the smallest cell whose strut prints a bead at the densest density the job allows — the same
  // name and signature the bridge used, now core's: a cap of 0 or non-finite means NOT SENT, and a
  // cap below the band floor is refused by name (the guard hands Swift core's reason, 0 here).
  return guarded_empty("lattice_min_printable_cell_mm", [&]() -> double {
    return topopt::lattice_min_printable_cell_mm(live_topology(topology), min_extrudable_width_mm,
                                                 max_relative_density);
  });
}

double lattice_min_density_for_strut(const std::string& topology, double cell_mm,
                                     double min_extrudable_width_mm,
                                     double max_relative_density) {
  // ★★ THE AESTHETIC CEILING, ONE SOURCE (the reviewer, 2026-10-09 20:51: "Call core's ceiling
  // through the guarded bridge instead, and pin that a sent rho never exceeds the cap the job
  // carries"). Core's lightest density whose strut prints a bead at this cell, bisected against
  // min(rho_max, cap) — so it cannot exceed the cap. The app's own 24-step bisection of the same
  // table landed 24 ppb over it near 2.25 mm. A negative answer is core's "no density this job
  // allows prints here"; 0 is a refusal (the guard keeps core's reason).
  return guarded_empty("lattice_min_density_for_strut", [&]() -> double {
    return topopt::lattice_min_density_for_strut(live_topology(topology), cell_mm,
                                                 min_extrudable_width_mm, max_relative_density);
  });
}

double lattice_prints_open(const std::string& topology, double cell_size_mm, double bead_mm) {
  // ★★ ONE RULE, ONE PLACE (#358 588672f5): core's own predicate, the one its halving ladder and
  // any-step menu ask. The app's three copies (the dyadic ladder, Stepped's menu, the quilt step)
  // compared its own law to 0.20 with a 1e-9 slack; they ask this instead. 0 is a refusal.
  return guarded_empty("lattice_prints_open", [&]() -> double {
    return topopt::lattice_prints_open(live_topology(topology), cell_size_mm, bead_mm) ? 1.0 : -1.0;
  });
}

// ★★ THE FORWARD LAW (core reply 5, 2026-09-20: "the aesthetic ceiling is 0.211733,
// not 0.219 … you invert it, core samples it forward"). `octet_relative_density`
// depends only on radius/cell, so every cell gives the same number for the same
// ratio; bisecting the DIAMETER table for it landed 3.5 % high because core's two
// tables are not exact inverses of each other (core's own round trip at 4 mm:
// 0.80 → 0.7846). Returns 0 for a topology core has no law for or a bad argument,
// and 1 when the radius fills the cell solid (core throws for that case).
double lattice_relative_density(const std::string& topology, double strut_radius_mm,
                                double cell_size_mm) {
  return guarded_empty("lattice_relative_density", [&]() -> double {
    const topopt::LatticeTopology topo = live_topology(topology);
    if (!(cell_size_mm > 0.0) || !std::isfinite(cell_size_mm) ||
        !std::isfinite(strut_radius_mm) || !(strut_radius_mm > 0.0))
      return 0.0;
    try {
      return topopt::lattice_density_from_strut(topo, cell_size_mm, strut_radius_mm);
    } catch (const std::invalid_argument&) {
      // With the arguments checked above, core's only invalid_argument here is "the
      // radius fills the cell": an ANSWER (solid), not a refusal.
      return 1.0;
    }
  });
}

LatticeLimits lattice_limits(const std::string& topology) {
  return guarded("lattice_limits", [&]() -> LatticeLimits {
    const topopt::LatticeTopology topo = live_topology(topology);
    LatticeLimits lim;
    lim.certifiable = true;
    lim.rho_min = topopt::lattice_rho_min(topo);
    lim.rho_max = topopt::lattice_rho_max(topo);
    // Forwarded from core's own scale-separation floor, never invented here.
    lim.min_cells_per_member = topopt::lattice_cells_per_member_min(topo);
    return lim;
  }, [](const std::string& why) -> LatticeLimits {
    // certifiable stays false and the band zero — the UI greys the type and says why.
    LatticeLimits lim;
    lim.reason = why;
    return lim;
  });
}

LatticeCellBounds lattice_cell_bounds(const std::string& topology,
                                      double min_extrudable_width_mm) {
  // ★ #358 (one strut law PER TYPE): the printability floor goes through
  // `lattice_strut_diameter_mm(topo)`, which REFUSES every type without a measured
  // table. Uncaught, that throw crossed into Swift and trapped the process on a saved
  // Simple-cubic project (#362 on #361 421fde3d). Now: valid = false with core's reason.
  return guarded("lattice_cell_bounds", [&]() -> LatticeCellBounds {
    LatticeCellBounds b;
    const topopt::LatticeTopology topo = live_topology(topology);
    if (!(min_extrudable_width_mm > 0.0)) {
      b.reason = "lattice_cell_bounds: min_extrudable_width_mm must be > 0";
      return b;
    }
    // BOTH numbers are core's, never invented here (bar R6): the printability floor is
    // core's own one law (topopt::lattice_cell_printability_floor_mm — the same
    // function the grading law and the dyadic cell plan call), and the cells-per-member
    // floor is core's scale-separation number. The app's cell-size control reads its
    // lower bound and its per-member ceiling from these, so a re-measurement in core
    // moves the UI with no app change.
    b.printability_floor_mm =
        topopt::lattice_cell_printability_floor_mm(topo, min_extrudable_width_mm);
    b.cells_per_member_floor = topopt::lattice_cells_per_member_min(topo);
    // THE DENSEST-END FLOOR, from core's own strut-diameter law rather than an
    // app-side mirror of it (task 2026-08-05-lattice-retention-app-control, S3).
    // The first cut of this derived it in Swift from `LatticeType.strutRadiusMM` and
    // got 1.64 mm at a 0.45 mm bead where core's own arithmetic gives 1.17 — the app
    // copy of the octet law is 1.4x off. Reading it here means the control's bound
    // and core's refusal quote the SAME number by construction.
    const double phi_hi =
        topopt::lattice_strut_diameter_mm(topo, topopt::lattice_rho_max(topo), 1.0);
    if (phi_hi > 0.0) b.printability_floor_densest_mm = min_extrudable_width_mm / phi_hi;
    b.percolation_cells_per_member_floor =
        topopt::lattice_percolation_cells_per_member_min(topo);
    b.valid = true;
    return b;
  }, [](const std::string& why) -> LatticeCellBounds {
    LatticeCellBounds b;
    b.reason = why;
    return b;
  });
}

LatticeRegionDerivation lattice_region_derivation(
    const std::string& topology, double member_width_mm,
    double min_extrudable_width_mm, double stated_relative_density,
    double cells_per_member_floor, double cell_mm, double max_relative_density) {
  // ★ #358: `lattice_derive_cell_for_member` and `lattice_min_density_for_strut` take the
  // per-type strut law, which refuses a type without a measured table: valid = false
  // with core's reason, never a C++ throw into Swift.
  return guarded("lattice_region_derivation", [&]() -> LatticeRegionDerivation {
    LatticeRegionDerivation d;
    const topopt::LatticeTopology topo = live_topology(topology);
    if (!(member_width_mm > 0.0) || !(min_extrudable_width_mm > 0.0)) {
      d.reason = "lattice_region_derivation: member_width_mm and "
                 "min_extrudable_width_mm must be > 0";
      return d;
    }
    d.valid = true;
    d.rho_max = topopt::lattice_rho_max(topo);
    // ★ E1/D1 (#358 26a37f64): the job's cap reaches core's derivation, so the floor is the
    // run's — w / phi(min(rho_max, cap)) — not the uncapped band top's.
    const topopt::LatticeCellDerivation w = topopt::lattice_derive_cell_for_member(
        topo, member_width_mm, min_extrudable_width_mm, cells_per_member_floor,
        max_relative_density);
    // FEASIBLE is percolation, not accuracy — the same boundary run_job draws, and
    // for the same reason: buildable-and-uncertifiable is a verdict, not a refusal.
    d.feasible = w.feasible_percolation;
    if (!d.feasible) return d;
    // ★★★ THE FLOOR THE CALLER ASKED FOR — NOT ALWAYS THE ACCURACY ONE (maintainer,
    // 2026-08-22: "the cell size is stuck at 2.2mm which doesn't make sense unless that
    // wall is only 4.4mm thick?").
    //
    // ★ IT WAS 11.0 / 5. This line read `lattice_cells_per_member_min(topo)` — a hard 5,
    // the ACCURACY floor — no matter what the caller had chosen. On his 11 mm wall that
    // is exactly the 2.20 mm he measured. Core's own `lattice_derive_cell_for_member`
    // has taken a floor as a parameter all along; this bridge simply never passed one,
    // so the aesthetic relaxation reached the per-voxel planner and never reached the
    // PER-REGION cell that Fit and Stepped are both built from.
    //
    // 0 keeps the accuracy floor, so every existing caller is unchanged.
    const double n_star = cells_per_member_floor > 0.0
                              ? cells_per_member_floor
                              : topopt::lattice_cells_per_member_min(topo);
    // ★ ONE NUMBER, ONE SOURCE (maintainer, 2026-10-03, item 5): a caller that already holds
    // the cell the preview lays (the bake's, at the measured width) states it, and the density,
    // strut and cells-across below are core's at THAT cell. 0 = derive it, as before.
    d.cell_mm = cell_mm > 0.0 ? cell_mm
                              : std::max(member_width_mm / n_star, w.min_printable_cell_mm);
    const double rho = topopt::lattice_min_density_for_strut(topo, d.cell_mm,
                                                             min_extrudable_width_mm,
                                                             max_relative_density);
    // ★ nothing in the band prints at this cell: the densest the JOB allows (E1's "one the brief
    // did not list", run_job:1239), never the uncapped band top
    const double capped_top = (max_relative_density > 0.0 && std::isfinite(max_relative_density))
                                  ? std::min(d.rho_max, max_relative_density) : d.rho_max;
    d.derived_relative_density = rho >= 0.0 ? rho : capped_top;
    d.relative_density = stated_relative_density > 0.0 ? stated_relative_density
                                                       : d.derived_relative_density;
    d.strut_mm = topopt::lattice_strut_diameter_mm(topo, d.relative_density, d.cell_mm);
    d.cells_per_member = member_width_mm / d.cell_mm;
    d.out_of_regime = d.cells_per_member < n_star;
    d.prints = d.strut_mm + 1e-12 >= min_extrudable_width_mm;
    return d;
  }, [](const std::string& why) -> LatticeRegionDerivation {
    LatticeRegionDerivation d;
    d.reason = why;
    return d;
  });
}

std::vector<std::string> lattice_certifiable_topologies() {
  // The core certification library's covered set, in core order — mirrored directly
  // from core so it can never drift from the enum (handoff
  // 2026-07-29-tensor-library-nine widened this from octet-only to the seven cubic
  // topologies; the three tetragonal ones are deliberately absent — not certifiable).
  return guarded_empty("lattice_certifiable_topologies", [&]() -> std::vector<std::string> {
    return topopt::lattice_certifiable_topology_names();
  });
}

// ---------------------------------------------------------------------------
// SUB-FLOOR RETENTION — asking core's own parser what it accepts (task
// 2026-08-05-lattice-retention-app-control).
namespace {

// A job document valid all the way down to the `grading` block, so the probe key
// reaches `reject_unknown_keys` — the FIRST statement inside that block. Nothing
// here runs: `parse_job` is pure schema validation over a string (core/CMakeLists
// puts src/cli/job.cpp in the always-built library for exactly this reason), so
// the probe costs a parse and touches no file, no solver and no geometry.
// A lattice include region, for the probes whose mode REQUIRES one. Core refuses
// `cell_mode: "fit"` on a job that declares no include region ("a job that declares
// none states no requirement to fit", job.cpp) — so a probe without one measures that
// rule instead of whether the core knows the mode at all. Found by the probe's own
// two-sided control failing against a core that does carry fit.
const char* kProbeIncludeRegion =
    ", \"regions\": [{\"role\": \"include\", \"kind\": \"bolt\", \"geometry\": "
    "{\"axis_point\": [0.0, 0.0, 0.0], \"axis_dir\": [1.0, 0.0, 0.0], "
    "\"radius_mm\": 4.0, \"half_length_mm\": 4.0}}]";

std::string probe_job_json(const std::string& grading_body,
                           const std::string& lattice_extra = std::string()) {
  return std::string(
             "{\n"
             "  \"model\": \"probe.step\",\n"
             "  \"material\": \"PLA\",\n"
             "  \"mode\": \"minimize_plastic\",\n"
             "  \"resolution\": 16,\n"
             "  \"fixture_faces\": [{\"kind\": \"cylindrical\", \"radius_mm\": 1.0}],\n"
             "  \"gravity\": {\"direction\": [0.0, 0.0, -1.0], "
             "\"magnitude_mm_s2\": 9810.0},\n"
             "  \"ladder\": [0.5],\n"
             "  \"margin_stop\": 1.5,\n"
             "  \"output\": {\"report\": \"report.json\", \"mesh_format\": "
             "\"stl\", \"mesh_prefix\": \"variant\"},\n"
             "  \"lattice\": {\"topology\": \"octet\", \"emit_stl\": true") +
         lattice_extra + "},\n  \"grading\": {" + grading_body + "}\n}\n";
}

// The grading block a probe submits: the keys every core since the grading law
// has required, retention ARMED (the two PR-298 keys are schema-gated on it), and
// the key under test last.
std::string probe_grading_body(const std::string& key) {
  return "\n"
         "    \"topology\": \"octet\",\n"
         "    \"cell_mm\": 4.0,\n"
         "    \"min_extrudable_width_mm\": 0.45,\n"
         "    \"retain_subfloor_in_unloaded_regions\": true,\n"
         "    \"" +
         key + "\": true\n  ";
}

// Did core refuse THIS key by name? `reject_unknown_keys` throws
// `unknown key "<key>" in grading`, so the answer is unambiguous and does not
// depend on any other diagnostic staying stable.
bool schema_refused_key_by_name(const std::string& key) {
  try {
    topopt::parse_job(probe_job_json(probe_grading_body(key)));
    return false;  // parsed clean: the key is accepted
  } catch (const std::exception& e) {
    const std::string msg = e.what();
    return msg.find("unknown key \"" + key + "\"") != std::string::npos;
  }
}

// THE TWO-SIDED CONTROL. A probe that silently stopped reaching the grading block
// would report every key as "accepted" — the direction that emits a key core
// refuses and kills the job. So the probe proves itself both ways before it is
// believed: a key core has carried since the grading law landed must come back
// ACCEPTED, and a key no core will ever carry must come back REFUSED.
//
// ★ THE NEGATIVE CONTROL MUST NOT START WITH AN UNDERSCORE. Core's parser treats
// a leading-underscore key as a maintainer COMMENT and ignores it at every level
// (`is_comment_key`, core/src/cli/job.cpp) — so the first version of this control
// used "__topopt_bridge_probe_key_no_core_accepts", core cheerfully accepted it,
// the control failed, and the probe reported itself unreliable on a core it could
// read perfectly well. The control caught it, which is the point of having one.
bool probe_reliable() {
  static const bool ok =
      !schema_refused_key_by_name("demand_exponent") &&
      schema_refused_key_by_name("topopt-bridge-probe-key-no-core-accepts");
  return ok;
}

}  // namespace

bool grading_schema_probe_is_reliable() {
  return guarded("grading_schema_probe_is_reliable", [&]() -> bool { return probe_reliable(); },
                 [](const std::string&) { return false; });
}

std::string job_schema_error(const std::string& job_json) {
  // The inner catch IS this function's answer (core's refusal, verbatim; "" =
  // accepted). The guard only covers what is not a std::exception — and its failure
  // value is a reason, never "", so an unexplained throw can never read as accepted.
  return guarded("job_schema_error", [&]() -> std::string {
    try {
      topopt::parse_job(job_json);
      return std::string();
    } catch (const std::exception& e) {
      return std::string(e.what());
    }
  }, [](const std::string& why) { return why; });
}

std::vector<double> core_face_plane_basis(double nx, double ny, double nz,
                                          double fux, double fuy, double fuz,
                                          double fwx, double fwy, double fwz) {
  return guarded_empty("core_face_plane_basis", [&]() -> std::vector<double> {
    topopt::ManualClearanceGeometry m;
    m.kind = topopt::ClearanceKind::Face;
    m.origin = topopt::Vec3{0.0, 0.0, 0.0};
    m.normal = topopt::Vec3{nx, ny, nz};
    m.half_u_mm = 1.0;
    m.half_w_mm = 1.0;
    m.frame_u = topopt::Vec3{fux, fuy, fuz};
    m.frame_w = topopt::Vec3{fwx, fwy, fwz};
    topopt::ClearanceParams p;
    p.kind = topopt::ClearanceKind::Face;
    p.slab_depth_mm = 1.0;
    const topopt::ClearanceGeometry g = topopt::resolve_clearance_manual(m, p);
    return {g.valid ? 1.0 : 0.0, g.frame_conflict ? 1.0 : 0.0,
            g.u.x, g.u.y, g.u.z, g.w.x, g.w.y, g.w.z};
  });
}

std::vector<int32_t> stepped_region_owners(const std::string& job_json, const double* xyz,
                                           std::size_t point_count) {
  return guarded_empty("stepped_region_owners", [&]() -> std::vector<int32_t> {
    if (point_count > 0 && xyz == nullptr)
      throw std::invalid_argument("stepped_region_owners: no points were passed");
    const topopt::JobDescription job = topopt::parse_job(job_json);
    // ── THE RUN'S INCLUDE LIST, built as the run builds it ─────────────────────────────
    // A mirror of lattice_role_regions_from_job (run_job.cpp:939-1023, at 36f5fdde), which
    // is file-local (core ask V4/K7: export it). Every region is walked, in job order, as
    // the run walks them, so a frame core refuses is refused here for an exclude too, and
    // an INVALID geometry is skipped exactly where the run skips it — the include ids are
    // the run's, not the job's.
    std::vector<topopt::ClearanceGeometry> includes;
    for (std::size_t k = 0; k < job.lattice.regions.size(); ++k) {
      const topopt::JobLatticeRegion& r = job.lattice.regions[k];
      if (r.kind == "region")
        throw std::runtime_error(
            "stepped_region_owners: lattice region " + std::to_string(k + 1) +
            " is a \"region\" lattice region, which needs the imported model and the run's "
            "grid to resolve its voxels (run_job.cpp:946-952); the bake's regions are faces");
      topopt::ManualClearanceGeometry mg;
      topopt::ClearanceParams p;  // all margins zero: the primitive is the region
      if (r.kind == "bolt") {
        mg.kind = topopt::ClearanceKind::Bolt;
        p.kind = topopt::ClearanceKind::Bolt;
        mg.axis_point = r.axis_point;
        mg.axis_dir = r.axis_dir;
        mg.radius_mm = r.radius_mm;
        mg.half_length_mm = r.half_length_mm;
      } else {  // "face" — a bounded slab; the region's own depth is the extent
        mg.kind = topopt::ClearanceKind::Face;
        p.kind = topopt::ClearanceKind::Face;
        p.slab_depth_mm = r.depth_mm;
        mg.origin = r.origin;
        mg.normal = r.normal;
        mg.half_u_mm = r.half_u_mm;
        mg.half_w_mm = r.half_w_mm;
        mg.outline_uv = r.outline_uv;
        mg.frame_u = r.frame_u;
        mg.frame_w = r.frame_w;
      }
      const topopt::ClearanceGeometry g = topopt::resolve_clearance_manual(mg, p);
      if (g.frame_conflict)
        throw std::runtime_error(
            "stepped_region_owners: lattice region " + std::to_string(k + 1) + " (face " +
            std::to_string(r.face_id) + ") states \"frame_u\"/\"frame_w\" that do not match "
            "the in-plane basis core derives from its normal (run_job.cpp:1008-1018)");
      if (!g.valid) continue;  // the run's own skip (run_job.cpp:1019)
      if (r.role == "include") includes.push_back(g);
    }
    // [the run's include count, then one owner per point]
    std::vector<int32_t> out(point_count + 1, 0);
    out[0] = static_cast<int32_t>(includes.size());
    for (std::size_t i = 0; i < point_count; ++i)
      out[i + 1] = static_cast<int32_t>(topopt::stepped_region_owner(
          topopt::Vec3{xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]}, includes));
    return out;
  });
}

std::vector<double> outline_union(const double* uv, std::size_t point_count, const int32_t* loop_sizes,
                                  const int32_t* loop_is_hole, std::size_t loop_count, double scale) {
  return guarded_empty("outline_union", [&]() -> std::vector<double> {
    if (!(std::isfinite(scale) && scale > 0.0))
      throw std::invalid_argument("outline_union: scale must be finite and > 0");
    if (loop_count > 0 && (loop_sizes == nullptr || loop_is_hole == nullptr))
      throw std::invalid_argument("outline_union: no loop arrays were passed");
    if (point_count > 0 && uv == nullptr)
      throw std::invalid_argument("outline_union: no points were passed");
    Clipper2Lib::Paths64 outers, holes;
    std::size_t k = 0;
    for (std::size_t l = 0; l < loop_count; ++l) {
      const int32_t n = loop_sizes[l];
      if (n < 0 || k + static_cast<std::size_t>(n) > point_count)
        throw std::invalid_argument("outline_union: the loop sizes run past the points");
      Clipper2Lib::Path64 p;
      p.reserve(static_cast<std::size_t>(n));
      for (int32_t i = 0; i < n; ++i, ++k) {
        const double u = uv[2 * k], w = uv[2 * k + 1];
        if (!(std::isfinite(u) && std::isfinite(w)))
          throw std::invalid_argument("outline_union: a point is not finite");
        p.emplace_back(static_cast<int64_t>(std::llround(u * scale)),
                       static_cast<int64_t>(std::llround(w * scale)));
      }
      if (p.size() < 3) continue;
      if (Clipper2Lib::Area(p) < 0.0) std::reverse(p.begin(), p.end());   // each ring positive
      (loop_is_hole[l] != 0 ? holes : outers).push_back(std::move(p));
    }
    Clipper2Lib::Paths64 solid = Clipper2Lib::Union(outers, Clipper2Lib::FillRule::Positive);
    if (!holes.empty() && !solid.empty())
      solid = Clipper2Lib::Difference(solid, Clipper2Lib::Union(holes, Clipper2Lib::FillRule::Positive),
                                      Clipper2Lib::FillRule::Positive);
    std::vector<double> out;
    out.push_back(static_cast<double>(solid.size()));
    for (const Clipper2Lib::Path64& path : solid) {
      out.push_back(static_cast<double>(path.size()));
      for (const Clipper2Lib::Point64& pt : path) {
        out.push_back(static_cast<double>(pt.x) / scale);
        out.push_back(static_cast<double>(pt.y) / scale);
      }
    }
    return out;
  });
}

std::vector<double> outline_polygon(const double* uv, std::size_t point_count, const int32_t* loop_sizes,
                                    std::size_t loop_count, const double* seg, std::size_t seg_count,
                                    const double* strip, std::size_t strip_count, double expand_mm,
                                    double arc_tolerance_mm, double scale) {
  return guarded_empty("outline_polygon", [&]() -> std::vector<double> {
    using namespace Clipper2Lib;
    if (!(std::isfinite(scale) && scale > 0.0))
      throw std::invalid_argument("outline_polygon: scale must be finite and > 0");
    if (!(std::isfinite(expand_mm) && std::isfinite(arc_tolerance_mm) && arc_tolerance_mm > 0.0))
      throw std::invalid_argument("outline_polygon: expand and arc tolerance must be finite, the tolerance > 0");
    if ((loop_count > 0 && loop_sizes == nullptr) || (point_count > 0 && uv == nullptr) ||
        (seg_count > 0 && seg == nullptr) || (strip_count > 0 && strip == nullptr))
      throw std::invalid_argument("outline_polygon: an array was not passed");
    auto pt = [&](double u, double w) {
      if (!(std::isfinite(u) && std::isfinite(w)))
        throw std::invalid_argument("outline_polygon: a point is not finite");
      return Point64(static_cast<int64_t>(std::llround(u * scale)), static_cast<int64_t>(std::llround(w * scale)));
    };
    Paths64 raw;
    std::size_t k = 0;
    for (std::size_t l = 0; l < loop_count; ++l) {
      const int32_t n = loop_sizes[l];
      if (n < 0 || k + static_cast<std::size_t>(n) > point_count)
        throw std::invalid_argument("outline_polygon: the loop sizes run past the points");
      Path64 p;
      for (int32_t i = 0; i < n; ++i, ++k) p.push_back(pt(uv[2 * k], uv[2 * k + 1]));
      if (p.size() >= 3) raw.push_back(std::move(p));
    }
    // the raw outline, EVEN-ODD — holes, and the preview's own sign
    Paths64 solid = Union(raw, FillRule::EvenOdd);
    // the seam strips, each ring positive, joined to it
    if (strip_count > 0) {
      Paths64 strips;
      for (std::size_t s = 0; s < strip_count; ++s) {
        Path64 q;
        for (int c = 0; c < 4; ++c) q.push_back(pt(strip[8 * s + 2 * c], strip[8 * s + 2 * c + 1]));
        if (Area(q) < 0.0) std::reverse(q.begin(), q.end());
        if (Area(q) != 0.0) strips.push_back(std::move(q));
      }
      solid = Union(solid, strips, FillRule::NonZero);
    }
    // the expand: the round capsule about every true edge, added (grow) or taken away (shrink)
    if (seg_count > 0 && std::abs(expand_mm) > 0.0) {
      Paths64 segs;
      for (std::size_t s = 0; s < seg_count; ++s) {
        Path64 q{pt(seg[4 * s], seg[4 * s + 1]), pt(seg[4 * s + 2], seg[4 * s + 3])};
        if (q[0] != q[1]) segs.push_back(std::move(q));
      }
      Paths64 caps = Union(InflatePaths(segs, std::abs(expand_mm) * scale, JoinType::Round, EndType::Round, 2.0,
                                        arc_tolerance_mm * scale),
                           FillRule::NonZero);
      solid = expand_mm > 0.0 ? Union(solid, caps, FillRule::NonZero) : Difference(solid, caps, FillRule::NonZero);
    }
    std::vector<double> out;
    out.push_back(static_cast<double>(solid.size()));
    for (const Path64& path : solid) {
      out.push_back(static_cast<double>(path.size()));
      for (const Point64& q : path) {
        out.push_back(static_cast<double>(q.x) / scale);
        out.push_back(static_cast<double>(q.y) / scale);
      }
    }
    return out;
  });
}

bool grading_schema_accepts(const std::string& key) {
  return guarded("grading_schema_accepts", [&]() -> bool {
    if (key.empty()) return false;
    if (!probe_reliable()) return false;  // cannot tell => do not emit
    return !schema_refused_key_by_name(key);
  }, [](const std::string&) { return false; });   // cannot tell => do not emit
}

bool grading_schema_accepts_cell_mode(const std::string& mode) {
  return guarded("grading_schema_accepts_cell_mode", [&]() -> bool {
  if (mode.empty()) return false;
  if (!probe_reliable()) return false;  // cannot tell => do not offer
  // "auto" and "fit" REFUSE a target cell alongside them and "swept" needs its two
  // ladder ends instead, so the probe body cannot be one shape for every mode. It
  // states the mode and exactly the companion keys that mode requires; anything
  // else and the probe would measure the companion rule rather than the mode.
  std::string body =
      "\n"
      "    \"topology\": \"octet\",\n"
      "    \"min_extrudable_width_mm\": 0.45,\n"
      "    \"cell_mode\": \"" + mode + "\"";
  if (mode == "fixed")
    body += ",\n    \"cell_mm\": 4.0";
  else if (mode == "swept")
    body += ",\n    \"cell_min_mm\": 4.0,\n    \"cell_max_mm\": 8.0";
  body += "\n  ";
  try {
    // The include region is present for EVERY mode, not only fit: it is legal on all
    // four (a region-scoped lattice), so one document shape keeps the probe answering
    // the same question each time.
    topopt::parse_job(probe_job_json(body, kProbeIncludeRegion));
    return true;
  } catch (const std::exception&) {
    return false;   // the probe's answer: core refuses this mode
  }
  }, [](const std::string&) { return false; });   // cannot tell => do not offer
}

double lattice_subfloor_stress_fraction_default() {
  return guarded_empty("lattice_subfloor_stress_fraction_default", [&]() -> double {
    return topopt::lattice_subfloor_retention_stress_fraction();
  });
}

namespace {
std::vector<std::string> split_lines(const std::string& joined) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : joined) {
    if (c == '\n') { if (!cur.empty()) out.push_back(cur); cur.clear(); }
    else cur += c;
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}
}  // namespace

int lattice_type_readiness(const std::string& id, const std::string& generatable_lines,
                           const std::string& certifiable_lines) {
  return guarded("lattice_type_readiness", [&]() -> int {
    return static_cast<int>(topopt::lattice_type_readiness(
        id, split_lines(generatable_lines), split_lines(certifiable_lines)));
  }, [](const std::string&) {
    return static_cast<int>(topopt::LatticeTypeReadiness::UnknownId);   // never "live"
  });
}

std::string lattice_type_readiness_plain(int readiness) {
  return guarded_empty("lattice_type_readiness_plain", [&]() -> std::string {
    using R = topopt::LatticeTypeReadiness;
    for (R r : {R::Live, R::NotGeneratable, R::NotCertifiable, R::NotEither, R::UnknownId})
      if (static_cast<int>(r) == readiness)
        return std::string(topopt::lattice_type_readiness_plain(r));
    return std::string();
  });
}

std::vector<std::string> lattice_generatable_topologies() {
  // The geometry generator's covered set, READ from core's own enumerator
  // (topopt::lattice_gen_topology_names — added by task lattice-page-core-hookup,
  // closing the gap handoff 2026-07-30-lattice-page reported). No mirrored case
  // list remains here: when core grows the enum, this picks it up with zero app
  // changes, and core's enum-probe test (test_lattice_gen) fails if the core list
  // itself ever drifts from the enum.
  return guarded_empty("lattice_generatable_topologies", [&]() -> std::vector<std::string> {
    return topopt::lattice_gen_topology_names();
  });
}

}  // namespace topoptbridge

namespace topoptbridge {

namespace {

// The denominator the intent selects. AESTHETIC uses a FULL SORT — deterministic by
// construction (amendment §1b / bar R16), never a sampled estimate — of the same
// samples core sorts.
double demand_reference_impl(const float* vm, std::size_t n, int intent,
                             double allowable_mpa, double percentile) {
  if (intent == 0) return allowable_mpa;          // structural
  if (vm == nullptr || n == 0) return 0.0;
  std::vector<double> d;
  d.reserve(n);
  for (std::size_t i = 0; i < n; ++i)
    if (std::isfinite(vm[i]) && vm[i] > 0.0f) d.push_back(static_cast<double>(vm[i]));
  if (d.empty()) return 0.0;
  std::sort(d.begin(), d.end());
  const double q = percentile > 0.0 ? percentile : topopt::kAestheticPercentile;
  std::size_t k = static_cast<std::size_t>(q * (d.size() - 1));
  if (k >= d.size()) k = d.size() - 1;
  return d[k];
}

}  // namespace

double grading_demand_reference(const float* von_mises, std::size_t n, int intent,
                                double allowable_mpa, double percentile) {
  return guarded_empty("grading_demand_reference", [&]() -> double {
    return demand_reference_impl(von_mises, n, intent, allowable_mpa, percentile);
  });
}

void grading_demand_fraction_into(const float* von_mises, std::size_t n, int intent,
                                  double allowable_mpa, double percentile,
                                  double utilisation_target, float* out) {
  guarded_empty("grading_demand_fraction_into", [&]() {
    if (von_mises == nullptr || out == nullptr) return;
    const double ref =
        demand_reference_impl(von_mises, n, intent, allowable_mpa, percentile);
    const topopt::GradingIntent gi = intent == 0 ? topopt::GradingIntent::Structural
                                                 : topopt::GradingIntent::Aesthetic;
    for (std::size_t i = 0; i < n; ++i) {
      const double v = std::isfinite(von_mises[i]) ? von_mises[i] : 0.0;
      // ★ CORE'S OWN FUNCTION. Not a Swift or bridge restatement of it.
      out[i] = static_cast<float>(
          topopt::grading_demand_fraction(gi, v, ref, utilisation_target));
    }
  });
}

// ── ★ THE AESTHETIC CELLS-PER-MEMBER FLOOR — CORE'S, FORWARDED ────────────────
// See the header. The app must never derive this: the strut-diameter law was
// re-derived in Swift once and came out 1.4-1.7x adrift, and this floor decides
// whether material is latticed at all.
double lattice_aesthetic_cells_per_member_floor(const std::string& topology,
                                                double utilisation,
                                                double error_budget) {
  // Core answers with octet's measured curve for every type today (`(void)topo`), so a
  // non-live type is refused here (`live_topology`) rather than handed octet's number.
  return guarded_empty("lattice_aesthetic_cells_per_member_floor", [&]() -> double {
    const topopt::LatticeTopology topo = live_topology(topology);
    const double budget = error_budget > 0.0
                              ? error_budget
                              : topopt::kAestheticHomogenisationErrorBudget;
    return topopt::aesthetic_cells_per_member_floor(topo, utilisation, budget);
  });
}

double lattice_aesthetic_cells_per_member_hard_floor(const std::string& topology,
                                                     bool boundary_finish_written) {
  return guarded_empty("lattice_aesthetic_cells_per_member_hard_floor", [&]() -> double {
    return topopt::aesthetic_cells_per_member_hard_floor(live_topology(topology),
                                                         boundary_finish_written);
  });
}

double lattice_aesthetic_error_budget_default() {
  return guarded_empty("lattice_aesthetic_error_budget_default", [&]() -> double {
    return topopt::kAestheticHomogenisationErrorBudget;
  });
}

std::string lattice_aesthetic_density_meaning() {
  return guarded_empty("lattice_aesthetic_density_meaning", [&]() -> std::string {
    return std::string(topopt::kAestheticDensityMeaning);
  });
}

std::vector<std::string> lattice_algorithm_names() {
  return guarded_empty("lattice_algorithm_names", [&]() -> std::vector<std::string> {
    return topopt::lattice_algorithm_names();
  });
}

bool lattice_algorithm_is_known(const std::string& name) {
  return guarded("lattice_algorithm_is_known", [&]() -> bool {
    topopt::LatticeAlgorithm a{};
    return topopt::lattice_algorithm_from_name(name.c_str(), a);
  }, [](const std::string&) { return false; });
}

bool lattice_algorithm_allows_structural(const std::string& name) {
  return guarded("lattice_algorithm_allows_structural", [&]() -> bool {
    topopt::LatticeAlgorithm a{};
    // An unknown name gets no permission — the caller must resolve it first.
    if (!topopt::lattice_algorithm_from_name(name.c_str(), a)) return false;
    // ★ ORGANIC IS THE ONE core refuses under a structural claim, and the reason is
    // the certification library's cubic tensor rather than anything about tracing.
    return a != topopt::LatticeAlgorithm::Organic;
  }, [](const std::string&) { return false; });
}

}  // namespace topoptbridge

// ★ Flexible (PR #362) hook, angled presses AP2: THE ONE GUARD, lent to flexible_bridge.cpp's pass-throughs
// (bridge_guard.hpp). The body runs under `guarded` itself; this adds no catch of its own.
#include "bridge_guard.hpp"

namespace topoptbridge {

std::string bridge_guard_run(const char* where, const std::function<void()>& body) noexcept {
  return guarded(where, [&]() -> std::string { body(); return std::string(); },
                 [](const std::string& why) { return why; }, RefusalLog::job);   // ★ notes30: one per lay
}

}  // namespace topoptbridge

// ── ★ STAGE 7 STEP 20: A RUN'S FRAMES, LISTED AND MESHED (TOGenerative; the header's own note) ─────────────────
#include <list>
#include <memory>
#include <mutex>
#include "topopt/carve_frames_read.hpp"

namespace topoptbridge {

namespace {

// One reader per frames file (the header and the frame list read once, then refreshed), and the last meshes made.
struct CarveFramesCache {
  std::mutex mu;
  std::list<std::pair<std::string, std::shared_ptr<topopt::CarveFramesReader>>> readers;   // most recent first
  struct Mesh {
    std::string path;
    std::size_t index;
    bool shown;
    std::shared_ptr<const ImportedMesh> mesh;
  };
  std::list<Mesh> meshes;   // most recent first
  static constexpr std::size_t kReaders = 4, kMeshes = 8;

  std::shared_ptr<topopt::CarveFramesReader> reader(const std::string& path) {
    for (auto it = readers.begin(); it != readers.end(); ++it)
      if (it->first == path) {
        readers.splice(readers.begin(), readers, it);
        return it->second;
      }
    auto r = std::make_shared<topopt::CarveFramesReader>(path);
    readers.emplace_front(path, r);
    if (readers.size() > kReaders) readers.pop_back();
    return r;
  }
  // A frames file made anew under the same path (a re-run): drop what was read of the old one.
  void forget(const std::string& path) {
    readers.remove_if([&](const auto& e) { return e.first == path; });
    meshes.remove_if([&](const Mesh& m) { return m.path == path; });
  }
};

CarveFramesCache& carve_frames_cache() {
  static CarveFramesCache c;
  return c;
}

ImportedMesh carve_flatten(const topopt::TriangleMesh& m) {
  ImportedMesh out;
  out.vertices.reserve(m.vertices.size() * 3);
  for (const auto& v : m.vertices) {
    out.vertices.push_back(static_cast<float>(v.x));
    out.vertices.push_back(static_cast<float>(v.y));
    out.vertices.push_back(static_cast<float>(v.z));
  }
  out.indices.reserve(m.triangles.size() * 3);
  for (const auto& t : m.triangles) {
    out.indices.push_back(t[0]);
    out.indices.push_back(t[1]);
    out.indices.push_back(t[2]);
  }
  out.vertex_count = static_cast<int32_t>(m.vertices.size());
  out.triangle_count = static_cast<int32_t>(m.triangle_count());
  return out;
}

}  // namespace

CarveFramesListing carve_frames_list(const std::string& frames_path, BridgeError& err) {
  return guarded_err("carve_frames_list", err, [&]() -> CarveFramesListing {
    CarveFramesCache& c = carve_frames_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    std::shared_ptr<topopt::CarveFramesReader> r = c.reader(frames_path);
    try {
      r->refresh();
    } catch (const std::exception&) {
      // The file was made anew (a re-run): read it from the start.
      c.forget(frames_path);
      r = c.reader(frames_path);
    }
    CarveFramesListing out;
    out.nx = r->nx(), out.ny = r->ny(), out.nz = r->nz();
    out.spacing = r->spacing();
    out.frames.reserve(r->frames().size());
    for (const topopt::CarveFrameInfo& f : r->frames()) {
      CarveFrameSummary s;
      s.step = static_cast<int32_t>(f.step);
      s.round = static_cast<int32_t>(f.round);
      s.flags = f.flags;
      s.pieces = f.pieces;
      s.share = f.share;
      s.grams = f.grams;
      s.margin = f.margin;
      s.seconds = f.seconds;
      out.frames.push_back(s);
    }
    return out;
  });
}

ImportedMesh carve_frame_mesh(const std::string& frames_path, int32_t index, bool shown, BridgeError& err) {
  return guarded_err("carve_frame_mesh", err, [&]() -> ImportedMesh {
    if (index < 0) throw std::out_of_range("carve_frame_mesh: no frame " + std::to_string(index));
    const std::size_t k = static_cast<std::size_t>(index);
    // One lock over the whole call: refresh() appends to the reader's frame list, which mesh() reads.
    CarveFramesCache& c = carve_frames_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    for (auto it = c.meshes.begin(); it != c.meshes.end(); ++it)
      if (it->path == frames_path && it->index == k && it->shown == shown) {
        c.meshes.splice(c.meshes.begin(), c.meshes, it);
        return *it->mesh;
      }
    std::shared_ptr<topopt::CarveFramesReader> r = c.reader(frames_path);
    if (k >= r->frames().size()) r->refresh();
    auto m = std::make_shared<const ImportedMesh>(carve_flatten(r->mesh(k, shown)));
    c.meshes.push_front({frames_path, k, shown, m});
    if (c.meshes.size() > CarveFramesCache::kMeshes) c.meshes.pop_back();
    return *m;
  });
}

// ★ RELEASE 30, THE LIVE TO SETUP SAMPLE (the screen side; the header's own note): a frame's values, and values meshed
// at 0.5 by the engine's own marching cubes (the same call CarveFramesReader::mesh makes), so a blend between two real
// frames is drawn by the engine and a real frame comes out exactly as carve_frame_mesh draws it.
CarveFrameField carve_frame_field(const std::string& frames_path, int32_t index, bool shown, BridgeError& err) {
  return guarded_err("carve_frame_field", err, [&]() -> CarveFrameField {
    if (index < 0) throw std::out_of_range("carve_frame_field: no frame " + std::to_string(index));
    const std::size_t k = static_cast<std::size_t>(index);
    CarveFramesCache& c = carve_frames_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    std::shared_ptr<topopt::CarveFramesReader> r = c.reader(frames_path);
    if (k >= r->frames().size()) r->refresh();
    CarveFrameField out;
    out.nx = r->nx(), out.ny = r->ny(), out.nz = r->nz();
    out.spacing = r->spacing();
    out.ox = r->origin().x, out.oy = r->origin().y, out.oz = r->origin().z;
    out.values = r->values(k, shown);
    return out;
  });
}

ImportedMesh carve_field_mesh(int32_t nx, int32_t ny, int32_t nz, double spacing, double ox, double oy, double oz,
                              const double* values, int64_t count, BridgeError& err) {
  return guarded_err("carve_field_mesh", err, [&]() -> ImportedMesh {
    if (nx < 1 || ny < 1 || nz < 1 || values == nullptr ||
        count != static_cast<int64_t>(nx) * static_cast<int64_t>(ny) * static_cast<int64_t>(nz))
      throw std::invalid_argument("carve_field_mesh: " + std::to_string(count) + " values for a " + std::to_string(nx) +
                                  " x " + std::to_string(ny) + " x " + std::to_string(nz) + " grid");
    const std::vector<double> field(values, values + count);
    topopt::Vec3 origin;
    origin.x = ox, origin.y = oy, origin.z = oz;
    return carve_flatten(topopt::marching_cubes(nx, ny, nz, spacing, origin, field, 0.5));
  });
}

}  // namespace topoptbridge
