// topopt-cli — the canonical headless entry point (ARCHITECTURE §9 M6):
//
//   topopt-cli run job.json [--out DIR] [--materials PATH] [--rules PATH]
//
// Runs the full §5 pipeline described by job.json (schema: the maintainer-
// authored demo fixture core/tests/fixtures/demo/job.json) and writes the M5.2
// report plus one exported mesh per accepted variant into --out (default: the
// current directory). --materials / --rules default to the committed
// materials.json / settings rules.json paths injected at build time (this
// binary is the repo's dev/CI driver, not an installed product).
//
// Exit codes: 0 success; 1 any job/pipeline failure (diagnostic on stderr);
// 2 usage error; 4 the solver's safety net stopped the job ("stopped: the
// solver did not converge" — report.json says so and names the job; no result).

#include <algorithm>
#include <atomic>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <new>  // std::bad_alloc (TO stage 5, section 7)
#include <string>
#include <system_error>
#include <vector>

#include "topopt/failure_notice.hpp"  // TO stage 5, section 7: the failure block
#include "topopt/part.hpp"      // PartError (the failure notice)
#include "topopt/step.hpp"      // StepError
#include "topopt/stl.hpp"       // StlError
#include "topopt/threemf.hpp"   // ThreeMfError
#include "topopt/fea.hpp"  // SolverStopped (the solver's safety net)
#include "topopt/job.hpp"
#include "topopt/carve.hpp"  // `carve` subcommand (stage 7 step 1)
#include "topopt/carve_design.hpp"  // `carve-design-check` subcommand (stage 7 step 14)
#include "topopt/lattice_layout_file.hpp"  // `lattice-file` subcommand
#include "topopt/lattice_file_strength.hpp"  // its strength check (Install 3, V4)
#include "topopt/lattice_sample.hpp"  // `lattice-sample` subcommand
#include "topopt/stl.hpp"
#include "topopt/flexible/run.hpp"  // `flexible` subcommand
#include "topopt/materials.hpp"
#include "topopt/part.hpp"
#include "topopt/settings.hpp"
#include "topopt/version.hpp"

// A build fingerprint: the core's TREE hash at BUILD time (HEAD's core/ tree and
// app/scripts/build_core.sh), "<tree12>" when both are clean and
// "<tree12>-dirty-<diff8>" when tracked files under either differ from HEAD
// (item 44; core/cmake/TopoptFingerprint.cmake, restamped on
// every build by the topopt_fingerprint target). A LAN worker exposes it via
// /health so the iPad app can REFUSE a worker whose core differs from its own —
// the version-skew guard (handoff 093 STEP 3d): two cores that differ silently
// produce different parts. Defaults to "dev" for an un-instrumented local build.
#if defined(TOPOPT_HAVE_BUILD_FINGERPRINT_H)
#include "topopt_build_fingerprint.h"
#endif
#ifndef TOPOPT_BUILD_FINGERPRINT
#define TOPOPT_BUILD_FINGERPRINT "dev"
#endif
#ifndef TOPOPT_BUILD_DIRTY
#define TOPOPT_BUILD_DIRTY -1  // unknown (no git at build time)
#endif
#define TOPOPT_BUILD_DIRTY_WORD \
  (TOPOPT_BUILD_DIRTY == 1 ? "true" : TOPOPT_BUILD_DIRTY == 0 ? "false" : "unknown")

namespace {

int usage(const char* argv0) {
  std::fprintf(stderr,
               "usage: %s run <job.json> [--out DIR] [--materials PATH] "
               "[--rules PATH]\n"
               "              [--no-iteration-csv] [--snapshots] "
               "[--snapshot-every N] [--snapshot-cap N]\n"
               "              [--threads N]\n"
               "         a carve job (mode carve_path, carve_redo or carve_finish; stage 7 step 9):\n"
               "         run <job.json> --runs DIR [--threads N] [--materials PATH] [--rules PATH]\n"
               "              [--resume] [--cancel-at STEP:ROUND]:\n"
               "         its files under DIR/<carve.run>/ (run.json, start<seed>/), FRAME lines as made;\n"
               "         --resume carries on the stopped run carve.run (stage 7 step 15); --cancel-at (TEST\n"
               "         ONLY) sets the cancel flag at that step's round, as the app's Cancel does\n"
               "       %s carve-state <runs DIR> <run ID>: STATE none|done|cancelled|failed|stopped\n"
               "       %s carve-memory <job.json> [--resolution N]: MEMORY gb=G cubes=C grid=NXxNYxNZ (no solve)\n"
               "       %s analyze <job.json> [--mesh PATH] [--smooth S] "
               "[--no-min-feature] [--out DIR]\n"
               "              [--materials PATH] [--rules PATH]\n"
               "       %s preflight <job.json> [--materials PATH]\n"
               "       %s lattice-variant <job.json> [--out DIR] "
               "[--materials PATH] [--rules PATH]\n"
               "       %s lattice-sample --topology ID [--shape cube|coupon] [--cell MM] "
               "[--rho R] [--size MM] [--plate MM]\n"
               "              [--bead MM] [--rho-lo R] [--rho-hi R] [--step 0|1] "
               "--out FILE.stl\n"
               "       %s --version\n"
               "\n"
               "preflight\n"
               "         the PRE-FLIGHT LOAD-PATH CHECK alone, no solve: can the\n"
               "         load reach the anchors through material the optimizer is\n"
               "         ALLOWED to place? Exit 0 = yes (or nothing to decide),\n"
               "         3 = `run` would REFUSE this job, with the reason.\n"
               "run      optimize the job's ladder and export accepted variants\n"
               "         (mode \"minimize_plastic\" only — `run` REFUSES an\n"
               "         \"analyze\"-mode job).\n"
               "analyze  ONE FEA analysis solve on a FIXED design, no optimization\n"
               "         (a job.json with \"mode\": \"analyze\" belongs here — the\n"
               "         LAN worker routes it here automatically).\n"
               "         (the re-certification 'receipt'). Without --mesh it certifies\n"
               "         the job's model as a solid part; with --mesh PATH it re-voxelizes\n"
               "         that mesh (e.g. a smoothed variant) onto the run's grid and\n"
               "         re-analyzes it. Writes analysis_report.json + analysis.json\n"
               "         (provenance + both mass figures) + fields.bin to --out.\n"
               "         --smooth S (0<S<=1) constrained-Taubin-smooths the --mesh\n"
               "         input first (bores/pads frozen, min-feature enforced), writes\n"
               "         <mesh>_smoothed.stl, and re-certifies THAT; --no-min-feature\n"
               "         disables the thinning constraint (for the S2 demo).\n"
               "lattice-variant\n"
               "         LATTICE A FINISHED VARIANT of a completed run (mode\n"
               "         \"lattice_variant\"). NO optimization ladder runs: the job's\n"
               "         \"variant\" block names that run's design.bin + which rung,\n"
               "         the design is restored from it, re-certified (its RECORDED\n"
               "         margin must reproduce exactly or the job refuses), graded from\n"
               "         its own recovered stress field, emitted as a latticed mesh and\n"
               "         certified as the composite. Writes the latticed mesh(es),\n"
               "         <prefix>_<vf>_lattice.report.json, lattice_variant_report.json,\n"
               "         lattice_variant.json (provenance), loadcase.json, run_info.json\n"
               "         and fields.bin to --out.\n"
               "\n"
               "Observability (handoff 114), written to --out by `run`:\n"
               "  run_info.json      version + config record (always)\n"
               "  iterations.csv     per-iteration trace (default ON; "
               "--no-iteration-csv disables)\n"
               "  snapshots/*.f16    float16 density snapshots (opt-in "
               "--snapshots; ~10.8 MB each at 5.4M voxels)\n",
               argv0, argv0, argv0, argv0, argv0, argv0, argv0, argv0);
  std::fprintf(stderr,
               "       %s flexible <job.json> [--out DIR] [--flexible-materials PATH]\n"
               "         the FLEXIBLE stage's squish maths (a job with a \"flexible\"\n"
               "         block): per loaded face, SVG heat maps + a CSV of columns, and\n"
               "         run_info.json with the `flexible` receipt. Exit 0 = ran,\n"
               "         3 = the stage REFUSED (reason printed and in the receipt).\n",
               argv0);
  std::fprintf(stderr,
               "       %s organic-strengthen <job.json> [--out DIR] [--threads N]\n"
               "         THE ORGANIC STRENGTHEN ROUNDS (brief E2): a lattice-file job whose\n"
               "         every region is Organic, with its strength job: check, then lay\n"
               "         again stronger where weak, and check again (no file is meshed).\n"
               "         Writes strengthen.json and r<N>/ to --out. Exit 0 = ran.\n",
               argv0);
  std::fprintf(stderr,
               "       %s lattice-file <job.json> [--out DIR] [--threads N]\n"
               "         THE LATTICE FILE from the new layout engine (a job with \"mode\":\n"
               "         \"lattice_file\"; docs/design/lattice-rebuild/04-layout-file-job.md):\n"
               "         opens the part, lays it with the job's settings, writes a binary\n"
               "         STL and lattice_file.json to --out. Exit 0 = made, 3 = REFUSED\n"
               "         (one plain line says why, printed and in lattice_file.json).\n",
               argv0);
  std::fprintf(stderr,
               "       %s carve <job.json> (--out DIR | --runs DIR --run ID)\n"
               "              (--fill FILE --ref FILE | --start-seed K [--ref FILE])\n"
               "              --rungs A,B,... [--step-end settled10|quiet3|net10] [--settle S] [--settle-rounds N]\n"
               "              [--settle-cap N] [--snap N] [--remove-only] [--threads N]\n"
               "              [--probe-estimate [--probe-compare]] [--resume-state FILE]\n"
               "              [--check-frames step_ends|every_frame]\n"
               "              [--role preview|final] [--resolution-fallback N]\n"
               "              [--start-only] [--materials PATH] [--rules PATH]\n"
               "       %s carve <job.json> --runs DIR --run ID --input-run RUN [--input-start K]\n"
               "              --input-step K [--input-round R|end] [--settle S] [--settle-rounds N]\n"
               "              [--settle-cap N] [--snap N] [--threads N] [--materials PATH] [--rules PATH]\n"
               "         THE CARVE (carve.hpp; stage 7, a dev door): the start fill --fill carved down\n"
               "         the steps --rungs (shares of the --ref fill's own weight) by the job's own\n"
               "         optimiser, each step from the one before. --step-end settled10 (the\n"
               "         default): a step ends once the skin moves under S of a cube (0.023717)\n"
               "         per round for N rounds in a row (10), at most --settle-cap rounds (300);\n"
               "         quiet3: under a tenth of S for 3 rounds in a row; net10 (the preview):\n"
               "         within 10 x S of the shape 10 counted rounds earlier.\n"
               "         --probe-estimate: the strength readings estimated from each round's own\n"
               "         solve, each step's first checked against the full probe.\n"
               "         --resume-state rung<r>.state.bin: remove only, carry on from step r (with\n"
               "         --fill rung<r>.fill.f64); remove only also writes rung<r>.state.bin.\n"
               "         The path ends at the first step that fails (its check under the job's\n"
               "         safety margin) or breaks (a kept part loose after the rejoin); the first\n"
               "         split is marked. --remove-only: no round adds material; --snap N: a\n"
               "         frame every N rounds (5), each written to frames.bin as it is made with\n"
               "         a FRAME line on stdout. --check-frames every_frame: every frame also gets\n"
               "         the full strength check on its own surface as it is written (step_ends,\n"
               "         the default: each step's end only). Writes rung<r>.fill.f64, rung<r>.stl, its check,\n"
               "         frames.bin and carve.json to --out, or to DIR/ID/start<K>/ with --runs\n"
               "         (with --start-seed; his drawn parts once per run, DIR/ID/drawn_parts.stl).\n"
               "         --map-reuse off (TEST ONLY): every solve builds its own coarse map (the\n"
               "         default, on: each step keeps it between rounds, stage 7 step 10b).\n"
               "         --soft-floor on: plastic near the design box's faces costs more (up to 4\n"
               "         times; Topology Optimization only; stage 7 step 10c). --soft-floor-band MM\n"
               "         (TEST ONLY): the band (default: a tenth of the box's shortest side, 2 cubes or more).\n"
               "         --role preview|final (carve.role; final by default) is recorded;\n"
               "         --resolution-fallback N (carve.resolution_fallback, a preview only): when a\n"
               "         load or kept region falls under the job's 16-cube floor at its resolution,\n"
               "         the job is set up one step finer at a time up to N and runs at the first\n"
               "         that passes (a GRID line on stdout; carve.json records resolution_used).\n"
               "         --start-seed K makes the start instead of reading\n"
               "         one: 0 the main blob, 1 and up a random liquid start (the same blob on\n"
               "         any grid); without --ref the steps are shares of its own weight;\n"
               "         --start-only writes the start (start.fill.f32, start.stl, start.json)\n"
               "         and stops. THE REDO (--input-run; \"Exact shape: Picked step only\"): step\n"
               "         --input-step of DIR/RUN/start<K>/ made again the careful way (settled10)\n"
               "         from the step before's exact design, with that run's own recipe, into\n"
               "         DIR/ID/start<K>/; a pick at --input-round R (not the end) matches the\n"
               "         redone frame of the nearest checked grams (of the nearest weight when the\n"
               "         pick's grams are \"about\"; ties: the nearest round). A REDO line says\n"
               "         the match and whether it passes. A preview on a coarser grid than the job's\n"
               "         (its root resolution) has the step before's design moved onto this grid by\n"
               "         signed distance with this grid's own kept zone (moved.fill.f32). Exit 0 = ran.\n",
               argv0, argv0);
  return 2;
}

std::string dirname_of(const std::string& path);  // defined below

// THE SOLVER'S SAFETY NET STOPPED THE JOB (ruling 2026-10-25; fea.hpp
// SolverStopped): a Jacobi-CG solve ran past its time limit or iteration cap.
// The job STOPS — never hangs, never ships a result — and says so in the report
// it was asked for and on stderr, naming the job: its folder (the worker's
// per-job folder is the job id) and its file. Returns the exit code (4).
std::string json_escape(const std::string& in) {
  std::string out;
  for (const char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(c));
          out += b;
        } else {
          out += c;
        }
    }
  }
  return out;
}

int report_solver_stopped(const topopt::SolverStopped& e, const std::string& job_path,
                          const std::string& out_dir, const std::string& report_name,
                          const std::string& model) {
  std::error_code ec;
  const std::filesystem::path abs = std::filesystem::absolute(job_path, ec);
  const std::string job_id =
      ec ? dirname_of(job_path) : abs.parent_path().filename().string();
  std::fprintf(stderr, "topopt-cli: %s — job %s (%s, model %s): %s\n",
               topopt::kSolverStoppedMessage, job_id.c_str(), job_path.c_str(),
               model.c_str(), e.detail.c_str());
  if (out_dir.empty()) return 4;  // a verb with no output directory (preflight)
  std::filesystem::create_directories(out_dir, ec);
  const std::string path =
      out_dir + "/" + (report_name.empty() ? std::string("report.json") : report_name);
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (f) {
    char nums[160];
    std::snprintf(nums, sizeof nums,
                  "\"iterations\": %d, \"relative_residual\": %.6g, "
                  "\"elapsed_ms\": %.0f",
                  e.iterations, e.residual, e.elapsed_ms);
    f << "{\n  \"status\": \"stopped\",\n  \"error\": \""
      << json_escape(topopt::kSolverStoppedMessage) << "\",\n  \"job\": \""
      << json_escape(job_id) << "\",\n  \"job_file\": \"" << json_escape(job_path)
      << "\",\n  \"model\": \"" << json_escape(model) << "\",\n  \"detail\": \""
      << json_escape(e.detail) << "\",\n  \"solver\": {" << nums << "},\n"
      << "  \"failure\": "  // TO stage 5, section 7: the area to thicken
      << topopt::failure_json("solve_stalled", e.place, e.detail) << "\n}\n";
    std::fprintf(stderr, "report: %s\n", path.c_str());
  }
  return 4;
}

// TO stage 5, section 7 (the failure notice): a run that ends on an error writes
// report.json with ONE reason, so the app can say what happened and what to change
// in the model. The cause comes from the exception's own type (the solver's), else
// from the note its throw site left (failure_notice.hpp), else from a fixed phrase
// of the shared library; anything else is "unknown", with the engine's words as the
// detail. stderr is untouched (the worker still forwards it as it did).
int report_failure(const std::exception& e, const std::string& job_path,
                   const std::string& out_dir, const std::string& report_name,
                   const std::string& model) {
  const std::string what = e.what();
  std::string code;
  topopt::FailurePlace place;
  double mm = -1.0;
  if (const auto* u = dynamic_cast<const topopt::FeaLoadUnheld*>(&e)) {
    code = "load_unheld";
    place = u->place;
  } else if (const auto* nc = dynamic_cast<const topopt::SolverNonConvergence*>(&e)) {
    code = "solve_stalled";
    place = nc->place;
  } else if (dynamic_cast<const std::bad_alloc*>(&e) != nullptr) {
    code = "out_of_memory";
  } else {
    const topopt::FailureNote note = topopt::failure_note_for(what);
    if (!note.code.empty()) {
      code = note.code;
      place = note.place;
      mm = note.mm;
    } else {
      code = topopt::failure_code_for_message(what);
    }
  }
  // The model file itself: a reader's own error type, naming the job's model.
  if (code.empty() && !model.empty() &&
      (dynamic_cast<const topopt::StepError*>(&e) != nullptr ||
       dynamic_cast<const topopt::PartError*>(&e) != nullptr ||
       dynamic_cast<const topopt::StlError*>(&e) != nullptr ||
       dynamic_cast<const topopt::ThreeMfError*>(&e) != nullptr) &&
      what.find(std::filesystem::path(model).filename().string()) != std::string::npos)
    code = "model_unreadable";
  if (code.empty()) code = "unknown";
  if (out_dir.empty()) return 1;
  std::error_code ec;
  const std::filesystem::path abs = std::filesystem::absolute(job_path, ec);
  const std::string job_id =
      ec ? dirname_of(job_path) : abs.parent_path().filename().string();
  std::filesystem::create_directories(out_dir, ec);
  const std::string path =
      out_dir + "/" + (report_name.empty() ? std::string("report.json") : report_name);
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (f)
    f << "{\n  \"status\": \"failed\",\n  \"error\": \"" << json_escape(what)
      << "\",\n  \"job\": \"" << json_escape(job_id) << "\",\n  \"job_file\": \""
      << json_escape(job_path) << "\",\n  \"model\": \"" << json_escape(model)
      << "\",\n  \"failure\": " << topopt::failure_json(code, place, what, mm)
      << "\n}\n";
  return 1;
}

// `analyze` subcommand — parse its flags and run analyze_job. Returns the process
// exit code.
int run_analyze(int argc, char** argv, const std::string& materials_default,
                const std::string& rules_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir = ".";
  std::string materials_path = materials_default;
  std::string rules_path = rules_default;
  std::string mesh_path;
  topopt::SmoothRequest smooth;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    // Value-less flags first.
    if (arg == "--no-min-feature") {
      smooth.enforce_min_feature = false;
      continue;
    }
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--out") {
      out_dir = argv[++i];
    } else if (arg == "--materials") {
      materials_path = argv[++i];
    } else if (arg == "--rules") {
      rules_path = argv[++i];
    } else if (arg == "--mesh") {
      mesh_path = argv[++i];
    } else if (arg == "--smooth") {
      smooth.enabled = true;
      smooth.strength = std::atof(argv[++i]);
    } else {
      return usage(argv[0]);
    }
  }

  std::string stop_model;  // for a safety-net stop's report
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    stop_model = job.model;
    const topopt::MaterialLibrary materials =
        topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules =
        topopt::load_settings_rules_file(rules_path);

    const topopt::AnalyzeJobResult r = topopt::analyze_job(
        job, dirname_of(job_path), out_dir, materials, rules, mesh_path, smooth);
    const topopt::FixedDesignAnalysis& a = r.analysis;

    std::printf("analyze: %s (fixed design, ONE analysis solve, no optimization)\n",
                r.analyzed_mesh ? ("mesh " + r.analyzed_mesh_path).c_str()
                                : (job.model + " as solid part").c_str());
    if (r.smoothed) {
      const topopt::SmoothStats& s = r.smooth_stats;
      std::printf("  smoothed \xC2\xB7 re-analyzed: strength %.3g  pairs %d/%d  "
                  "frozen %zu/%zu\n",
                  r.smooth_strength, s.applied_pairs, s.requested_pairs,
                  s.frozen_vertices, s.total_vertices);
      std::printf("  volume drift: %.4g%% (bound %.4g%%)   min-feature %d->%d%s\n",
                  100.0 * s.volume_drift_fraction, 100.0 * s.volume_drift_bound,
                  s.min_feature_baseline, s.min_feature_after,
                  s.min_feature_limited ? "  [constraint STOPPED smoothing]" : "");
      std::printf("  smoothed mesh: %s\n", r.smoothed_mesh_path.c_str());
    }
    // NOT HELD (release 29, F1): refused before the solve, there is no stress to print.
    const bool not_solved = !r.not_held.empty() && r.fields_path.empty();
    if (not_solved)
      std::printf("  peak stress: none (no solve run)   required margin %.4g\n",
                  r.margin_required);
    else
      std::printf("  peak stress: %.4g MPa   worst-case margin: %.4g "
                  "(required %.4g)\n",
                  a.max_von_mises, a.margin.worst_case, r.margin_required);
    std::printf("  load case: %s\n",
                job.loads.present ? "declared external load" : "self-weight");
    if (!r.not_held.empty())
      std::printf("  verdict: REJECTED (%s)\n", r.not_held.c_str());
    else
      std::printf("  verdict: %s\n", a.accepted ? "ACCEPTED" : "REJECTED");
    std::printf("  voxel mass: %.4g g", r.voxel_mass_grams);
    if (r.analyzed_mesh)
      std::printf("   mesh mass: %.4g g", r.mesh_mass_grams);
    std::printf("\n  min-feature violations: %d\n", a.v3.min_feature_violations);
    std::printf("report: %s\n", r.report_path.c_str());
    std::printf("provenance: %s\n", r.provenance_path.c_str());
    std::printf("fields: %s\n", r.fields_path.c_str());
    return 0;
  } catch (const topopt::SolverStopped& e) {
    return report_solver_stopped(e, job_path, out_dir, "analysis_report.json",
                                 stop_model);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: %s\n", e.what());
    return report_failure(e, job_path, out_dir, "analysis_report.json", stop_model);
  }
}

// `carve` subcommand -- THE CARVE (carve.hpp; stage 7 step 1, the dev door for the port of the
// trial's `grow --carve --carve-fill` route). Parses its flags and runs carve_job. Exit 0 = ran,
// 1 = the job, a fill or a step failed (said on stderr), 2 = usage.
int run_carve(int argc, char** argv, const std::string& materials_default,
              const std::string& rules_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir, runs_dir, run_id, materials_path = materials_default, rules_path = rules_default;
  topopt::CarveOptions o;
  // THE REDO (stage 7 step 7; carve.hpp carve_redo_job): --input-run names it. The B2 keys input.run, input.start,
  // input.step, input.round; carve.settle and carve.snap_every may be set, every other carve key is refused.
  topopt::CarveRedoAsk redo;
  bool path_only = false;  // a flag a redo refuses (it takes the input run's own recipe)
  bool settle_given = false, snap_given = false, threads_given = false, round_given = false;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--remove-only" || arg == "--start-only" || arg == "--start-joined" || arg == "--fill" ||
        arg == "--ref" || arg == "--rungs" || arg == "--step-end" || arg == "--check-frames" ||
        arg == "--start-seed" || arg == "--dump-layout" || arg == "--out" || arg == "--map-reuse" ||
        arg == "--soft-floor" || arg == "--soft-floor-band" ||
        arg == "--role" || arg == "--resolution-fallback" || arg == "--move-only")
      path_only = true;
    // The switches take no value.
    if (arg == "--frames-stl") { o.frames_stl = true; continue; }  // TEST ONLY (carve.hpp)
    if (arg == "--remove-only") { o.remove_only = true; continue; }
    if (arg == "--start-only") { o.start_only = true; continue; }
    if (arg == "--start-joined") { o.start_force_joined = true; continue; }  // TEST ONLY (carve.hpp)
    if (arg == "--probe-estimate") { o.probe_estimate = true; continue; }
    if (arg == "--probe-compare") { o.probe_compare = true; continue; }
    if (arg == "--move-only") { o.move_only = o.move_across_grids = true; continue; }  // TEST ONLY (carve.hpp)
    if (i + 1 >= argc) return usage(argv[0]);
    const std::string val = argv[++i];
    if (arg == "--out") out_dir = val;
    else if (arg == "--runs") runs_dir = val;
    else if (arg == "--run") run_id = val;
    else if (arg == "--fill") o.fill = val;
    else if (arg == "--ref") o.ref = val;
    else if (arg == "--rungs") {
      o.rungs.clear();
      std::size_t at = 0;
      while (at <= val.size()) {
        const std::size_t comma = val.find(',', at);
        const std::string tok = val.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        if (!tok.empty()) o.rungs.push_back(std::atof(tok.c_str()));
        if (comma == std::string::npos) break;
        at = comma + 1;
      }
    }
    else if (arg == "--step-end") {
      if (!topopt::carve_step_end_from_name(val, &o.step_end)) {
        std::fprintf(stderr, "topopt-cli: carve: --step-end takes settled10, quiet3 or net10, not \"%s\"\n",
                     val.c_str());
        return 2;
      }
    }
    else if (arg == "--check-frames") {  // the job key carve.check_frames (stage 7 step 8)
      if (!topopt::carve_check_frames_from_name(val, &o.check_frames)) {
        std::fprintf(stderr, "topopt-cli: carve: --check-frames takes step_ends or every_frame, not \"%s\"\n",
                     val.c_str());
        return 2;
      }
    }
    else if (arg == "--settle") { o.settle_cubes = std::atof(val.c_str()); settle_given = true; }
    else if (arg == "--settle-rounds") { o.settle_rounds = std::atoi(val.c_str()); settle_given = true; }
    else if (arg == "--settle-cap") { o.settle_cap = std::atoi(val.c_str()); settle_given = true; }
    else if (arg == "--snap") { o.snap_every = std::atoi(val.c_str()); snap_given = true; }
    else if (arg == "--map-reuse") {  // stage 7 step 10b: on (the default), or off (TEST ONLY: today's solves)
      if (val != "on" && val != "off") {
        std::fprintf(stderr, "topopt-cli: carve: --map-reuse takes on or off, not \"%s\"\n", val.c_str());
        return 2;
      }
      o.map_reuse = val == "on";
    }
    else if (arg == "--soft-floor") {  // stage 7 step 10c: on, or off (the default)
      if (val != "on" && val != "off") {
        std::fprintf(stderr, "topopt-cli: carve: --soft-floor takes on or off, not \"%s\"\n", val.c_str());
        return 2;
      }
      o.soft_floor = val == "on";
    }
    else if (arg == "--soft-floor-band") {  // stage 7 step 10c, TEST ONLY: the band in mm (0: the part's own)
      o.soft_floor_band_mm = std::atof(val.c_str());
      if (!(o.soft_floor_band_mm >= 0.0)) {
        std::fprintf(stderr, "topopt-cli: carve: --soft-floor-band takes a length in mm (0: the part's own)\n");
        return 2;
      }
    }
    else if (arg == "--threads") { o.threads = std::atoi(val.c_str()); threads_given = true; }
    else if (arg == "--role") {  // the job key carve.role (stage 7 step 12b): preview or final (the default)
      if (!topopt::carve_role_from_name(val, &o.role)) {
        std::fprintf(stderr, "topopt-cli: carve: --role takes preview or final, not \"%s\"\n", val.c_str());
        return 2;
      }
    }
    else if (arg == "--resolution-fallback") {  // the job key carve.resolution_fallback (stage 7 step 12b)
      char* end = nullptr;
      const long k = std::strtol(val.c_str(), &end, 10);
      if (end == val.c_str() || *end != '\0' || k < 1 || k > 512) {
        std::fprintf(stderr, "topopt-cli: carve: --resolution-fallback takes a resolution 1 to 512, not \"%s\"\n",
                     val.c_str());
        return 2;
      }
      o.resolution_fallback = static_cast<int>(k);
    }
    else if (arg == "--input-run") redo.input.input_run = val;
    else if (arg == "--input-start" || arg == "--input-step") {
      char* end = nullptr;
      const long k = std::strtol(val.c_str(), &end, 10);
      if (end == val.c_str() || *end != '\0' || k < 0 || k > 1000000) {
        std::fprintf(stderr, "topopt-cli: carve: %s takes a whole number 0 and up, not \"%s\"\n", arg.c_str(), val.c_str());
        return 2;
      }
      (arg == "--input-start" ? redo.input.input_start : redo.input.input_step) = static_cast<int>(k);
    }
    else if (arg == "--input-round") {
      round_given = true;
      char* end = nullptr;
      const long k = std::strtol(val.c_str(), &end, 10);
      if (val == "end") redo.input.input_round = -1;
      else if (end != val.c_str() && *end == '\0' && k >= 1 && k <= 1000000) redo.input.input_round = static_cast<int>(k);
      else {
        std::fprintf(stderr, "topopt-cli: carve: --input-round takes a round (1 and up) or end, not \"%s\"\n", val.c_str());
        return 2;
      }
    }
    else if (arg == "--start-seed") {
      char* end = nullptr;
      const long k = std::strtol(val.c_str(), &end, 10);
      if (end == val.c_str() || *end != '\0' || k < 0 || k > 1000000) {
        std::fprintf(stderr, "topopt-cli: carve: --start-seed takes 0 (the main blob) or a seed 1 and up, not \"%s\"\n",
                     val.c_str());
        return 2;
      }
      o.start_seed = static_cast<int>(k);
    }
    else if (arg == "--dump-layout") o.dump_layout = val;  // TEST ONLY (carve.hpp)
    else if (arg == "--resume-state") o.resume_state = val;
    else if (arg == "--materials") materials_path = val;
    else if (arg == "--rules") rules_path = val;
    else return usage(argv[0]);
  }
  if (!redo.input.input_run.empty() || redo.input.input_step >= 0 || round_given) {
    // THE REDO: --runs DIR --run ID --input-run RUN [--input-start K] --input-step K [--input-round R|end]
    bool ok_id = !run_id.empty() && run_id.size() <= 64 && !redo.input.input_run.empty();
    for (const char c : run_id + redo.input.input_run)
      if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) ok_id = false;
    if (runs_dir.empty() || !ok_id || redo.input.input_step < 0 || path_only || run_id == redo.input.input_run) {
      std::fprintf(stderr, "topopt-cli: carve: a redo takes --runs DIR --run ID --input-run RUN [--input-start K] "
                           "--input-step K [--input-round R|end] (ID new, not RUN; 1-64 of A-Z a-z 0-9 _ -), and may "
                           "set --settle, --settle-rounds, --settle-cap, --snap and --threads; nothing else\n");
      return 2;
    }
    if (!(o.settle_cubes > 0.0) || o.settle_cubes >= 1.0 || o.settle_rounds < 1 || o.settle_cap < 1 ||
        o.snap_every < 1 || o.threads < 0) {
      std::fprintf(stderr, "topopt-cli: carve: --settle is a share of a cube above 0 and under 1; --settle-rounds, "
                           "--settle-cap and --snap are 1 or more; --threads is 0 (as set) or more\n");
      return 2;
    }
    redo.runs_dir = runs_dir;
    redo.run_id = run_id;
    redo.settle_set = settle_given;
    redo.settle_cubes = o.settle_cubes;
    redo.settle_rounds = o.settle_rounds;
    redo.settle_cap = o.settle_cap;
    redo.snap_set = snap_given;
    redo.snap_every = o.snap_every;
    redo.threads = threads_given ? o.threads : -1;
    redo.frames_stl = o.frames_stl;
    try {
      const topopt::JobDescription job = topopt::load_job_file(job_path);
      const topopt::MaterialLibrary materials = topopt::load_materials_file(materials_path);
      const topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);
      const topopt::CarveJobResult r = topopt::carve_redo_job(job, dirname_of(job_path), materials, rules, redo);
      std::printf("carve: summary %s\n", r.summary_path.c_str());
      return 0;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "topopt-cli: carve: %s\n", e.what());
      return 1;
    }
  }
  const bool made = o.start_seed >= 0;
  // THE RUNS LAYOUT (B2): a run's files under <runs>/<run>/start<seed>/; the run id is 1-64 of A-Z a-z 0-9 _ -.
  if (!runs_dir.empty() || !run_id.empty()) {
    bool ok_id = !run_id.empty() && run_id.size() <= 64;
    for (const char c : run_id)
      if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) ok_id = false;
    if (runs_dir.empty() || !ok_id || !out_dir.empty() || !made) {
      std::fprintf(stderr, "topopt-cli: carve: --runs DIR takes --run ID (1-64 of A-Z a-z 0-9 _ -) and a made start "
                           "(--start-seed K), and no --out\n");
      return 2;
    }
    o.run_dir = runs_dir + "/" + run_id;
    out_dir = o.run_dir + "/start" + std::to_string(o.start_seed);
  }
  if (o.move_only) {  // TEST ONLY: --fill moved onto the job's grid, into --out (step 12b)
    if (out_dir.empty() || o.fill.empty() || made || !redo.input.input_run.empty()) {
      std::fprintf(stderr, "topopt-cli: carve: --move-only takes --out DIR and --fill FILE, nothing to carve\n");
      return 2;
    }
  } else if (out_dir.empty() || (made ? !o.fill.empty() : (o.fill.empty() || o.ref.empty())) ||
      (o.rungs.empty() && !(made && o.start_only)) || (o.start_only && !made)) {
    std::fprintf(stderr, "topopt-cli: carve: give --out, the start (--fill FILE with --ref FILE, the weight the "
                         "steps are measured against; or --start-seed K) and --rungs (shares of that weight, "
                         "heaviest first; not needed with --start-only)\n");
    return 2;
  }
  for (const double r : o.rungs)
    if (!(r > 0.0)) {
      std::fprintf(stderr, "topopt-cli: carve: each --rungs value is a share of the reference's weight above 0\n");
      return 2;
    }
  if (!(o.settle_cubes > 0.0) || o.settle_cubes >= 1.0 || o.settle_rounds < 1 || o.settle_cap < 1 ||
      o.snap_every < 1 || o.threads < 0) {
    std::fprintf(stderr, "topopt-cli: carve: --settle is a share of a cube above 0 and under 1; --settle-rounds, "
                         "--settle-cap and --snap are 1 or more; --threads is 0 (as set) or more\n");
    return 2;
  }
  if (!o.resume_state.empty() && (!o.remove_only || made)) {
    std::fprintf(stderr, "topopt-cli: carve: --resume-state takes --remove-only and the step it carries on from "
                         "(--fill rung<r>.fill.f64), not --start-seed\n");
    return 2;
  }
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    const topopt::MaterialLibrary materials = topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);
    const topopt::CarveJobResult r = topopt::carve_job(job, dirname_of(job_path), out_dir, materials, rules, o);
    std::printf("carve: summary %s\n", r.summary_path.c_str());
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: carve: %s\n", e.what());
    return 1;
  }
}

// `carve-finish` subcommand -- THE FINISH ON THE PICK (carve.hpp carve_finish_job; stage 7 step 12, the dev door
// #362's `mode: "carve_finish"` parser will call with the same names). The B2 keys as flags:
//   --runs DIR --run ID                       the runs folder (the worker's --runs) and carve.run, the finish's own id
//   --input-run RUN [--input-start K] --input-step S [--input-round end]   input.run / start / step / round
//   [--finish-tubes on|off] [--finish-round-box floor|walls|off] [--finish-grid-resolution N] [--finish-keep-as-is]
//   [--threads N] [--keep-stages] (TEST ONLY: each stage's own file written too)
//   [--finish-no-thin] (TEST ONLY: the weld's input not thinned first, for comparisons)
//   [--finish-whole-weld] (TEST ONLY: the whole file welded as before, not near the keep regions only)
// Exit 0 = finished (passes or not: carve.json and the FINISH line say), 1 = refused or failed, 2 = usage.
int run_carve_finish(int argc, char** argv, const std::string& materials_default, const std::string& rules_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string materials_path = materials_default, rules_path = rules_default;
  topopt::CarveFinishAsk ask;
  bool bad = false, round_box_given = false;
  auto num = [&](const std::string& v, long lo, long hi, long* out) {
    char* end = nullptr;
    const long k = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || *end != '\0' || k < lo || k > hi) return false;
    *out = k;
    return true;
  };
  for (int i = 3; i < argc && !bad; ++i) {
    const std::string arg = argv[i];
    if (arg == "--finish-keep-as-is") { ask.keep_as_is = true; continue; }
    if (arg == "--keep-stages") { ask.keep_stages = true; continue; }  // TEST ONLY
    if (arg == "--finish-no-thin") { ask.no_thin = true; continue; }  // TEST ONLY
    if (arg == "--finish-whole-weld") { ask.whole_weld = true; continue; }  // TEST ONLY
    if (i + 1 >= argc) { bad = true; break; }
    const std::string val = argv[++i];
    long k = 0;
    if (arg == "--runs") ask.runs_dir = val;
    else if (arg == "--run") ask.run_id = val;
    else if (arg == "--input-run") ask.input.input_run = val;
    else if (arg == "--input-start") bad = !num(val, 0, 1000000, &k), ask.input.input_start = static_cast<int>(k);
    else if (arg == "--input-step") bad = !num(val, 0, 1000000, &k), ask.input.input_step = static_cast<int>(k);
    else if (arg == "--input-round") {
      if (val == "end") ask.input.input_round = -1;
      else bad = !num(val, 0, 100000000, &k), ask.input.input_round = static_cast<int>(k);
    } else if (arg == "--finish-tubes") {
      bad = val != "on" && val != "off";
      ask.tubes = val == "on";
    } else if (arg == "--finish-round-box") ask.round_box = val, round_box_given = true;
    else if (arg == "--finish-grid-resolution") bad = !num(val, 1, 512, &k), ask.grid_resolution = static_cast<int>(k);
    else if (arg == "--threads") bad = !num(val, 0, 256, &k), ask.threads = static_cast<int>(k);
    else if (arg == "--materials") materials_path = val;
    else if (arg == "--rules") rules_path = val;
    else bad = true;
  }
  // "Keep it as it is" takes no Rounded edges (B2: finish.round_box is refused with finish.keep_as_is); the engine
  // refuses tubes and the grid with it
  if (ask.keep_as_is && round_box_given) {
    std::fprintf(stderr, "topopt-cli: carve-finish: --finish-round-box does not apply with --finish-keep-as-is (the "
                         "finish is off)\n");
    return 2;
  }
  bool ok_id = !ask.run_id.empty() && ask.run_id.size() <= 64 && !ask.input.input_run.empty();
  for (const char c : ask.run_id + ask.input.input_run)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) ok_id = false;
  if (bad || ask.runs_dir.empty() || !ok_id || ask.input.input_step < 0 || ask.run_id == ask.input.input_run) {
    std::fprintf(stderr, "topopt-cli: carve-finish: takes --runs DIR --run ID --input-run RUN [--input-start K] "
                         "--input-step S [--input-round end] (ID new, not RUN; 1-64 of A-Z a-z 0-9 _ -), and may set "
                         "--finish-tubes on|off, --finish-round-box floor|walls|off, --finish-grid-resolution N, "
                         "--finish-keep-as-is and --threads N\n");
    return 2;
  }
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    const topopt::MaterialLibrary materials = topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules = topopt::load_settings_rules_file(rules_path);
    const topopt::CarveJobResult r = topopt::carve_finish_job(job, dirname_of(job_path), materials, rules, ask);
    std::printf("carve: summary %s\n", r.summary_path.c_str());
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: carve-finish: %s\n", e.what());
    return 1;
  }
}

// `preflight` subcommand — the PRE-FLIGHT LOAD-PATH CHECK alone (task
// 2026-08-03-preflight-feasibility-and-divergence). Imports the model, builds
// the identical setup `run` builds, and answers in milliseconds whether the load
// can reach the anchors through material the optimizer is allowed to place. NO
// solve, NO output directory, nothing written.
//
// Exit code 0 = a load path exists (or there is none to decide: a self-weight
// job tags no load faces); 3 = `run` WOULD REFUSE this job, and the actionable
// reason is printed. 1 = the job could not be read at all.
int run_preflight(int argc, char** argv, const std::string& materials_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string materials_path = materials_default;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--materials") materials_path = argv[++i];
    else return usage(argv[0]);
  }
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    const topopt::MaterialLibrary materials =
        topopt::load_materials_file(materials_path);
    const topopt::PreflightJobResult r =
        topopt::preflight_job(job, dirname_of(job_path), materials);
    const topopt::LoadPathWalk& w = r.preflight.walk;
    if (!w.decidable) {
      std::printf("preflight: VACUOUS — this job tags %zu load and %zu anchor "
                  "voxels, so there is no load path to decide (a self-weight "
                  "run declares no load faces). check %.2f ms, total %.1f ms\n",
                  w.load_voxels, w.anchor_voxels, r.preflight.wall_ms,
                  r.wall_ms);
      return 0;
    }
    std::printf("preflight: load path %s\n",
                w.connected ? "CONNECTED" : "SEVERED");
    std::printf("  %zu load voxels, %zu anchor voxels; %zu of %zu voxels may "
                "hold material (%zu forbidden)\n",
                w.load_voxels, w.anchor_voxels, w.printed_voxels,
                w.printed_voxels + r.preflight.forbidden_voxels,
                r.preflight.forbidden_voxels);
    if (w.connected)
      std::printf("  narrowest separating cross-section: %d voxels (%.4g mm^2) "
                  "at step %d of %d from the anchor\n"
                  "  (INFORMATION, not a verdict — connectivity is NECESSARY, "
                  "not sufficient)\n",
                  w.narrowest_separator_voxels, w.narrowest_separator_mm2,
                  w.narrowest_separator_level, w.geodesic_levels);
    std::printf("  check %.2f ms; import + setup + check %.1f ms\n",
                r.preflight.wall_ms, r.wall_ms);
    if (r.would_refuse) {
      std::fprintf(stderr, "%s\n", r.refusal.c_str());
      return 3;
    }
    return 0;
  } catch (const topopt::SolverStopped& e) {
    // preflight writes nothing (no --out): the stop is said on stderr, exit 4.
    return report_solver_stopped(e, job_path, "", "", "");
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: %s\n", e.what());
    return 1;
  }
}

// `lattice-variant` subcommand — LATTICE A FINISHED VARIANT (task
// 2026-08-02-lattice-a-variant). Returns the process exit code.
// `carve-design-check` subcommand -- A FRESH CHECK OF A STORED PICK (carve_design.hpp; stage 7 step 14, a dev door):
//   carve-design-check <job.json> --design <design.bin> --out DIR [--materials P]
// The stored design gets the finish's own check again; its fields.bin (+ scenario_fields.bin) go to DIR and one
// DESIGN-CHECK line (recorded and checked margins) to stdout. Exit 0 = checked, 1 = refused or failed, 2 = usage.
int run_carve_design_check(int argc, char** argv, const std::string& materials_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string materials_path = materials_default, design, out_dir;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--design") design = argv[++i];
    else if (arg == "--out") out_dir = argv[++i];
    else if (arg == "--materials") materials_path = argv[++i];
    else return usage(argv[0]);
  }
  if (design.empty() || out_dir.empty()) {
    std::fprintf(stderr, "topopt-cli: carve-design-check: takes <job.json> --design <design.bin> --out DIR\n");
    return 2;
  }
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    const topopt::MaterialLibrary materials = topopt::load_materials_file(materials_path);
    topopt::carve_design_check_job(job, dirname_of(job_path), materials, design, out_dir);
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: carve-design-check: %s\n", e.what());
    return 1;
  }
}

int run_lattice_variant(int argc, char** argv,
                        const std::string& materials_default,
                        const std::string& rules_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir = ".";
  std::string materials_path = materials_default;
  std::string rules_path = rules_default;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--out") {
      out_dir = argv[++i];
    } else if (arg == "--materials") {
      materials_path = argv[++i];
    } else if (arg == "--rules") {
      rules_path = argv[++i];
    } else {
      return usage(argv[0]);
    }
  }

  std::string stop_model;  // for a safety-net stop's report
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    stop_model = job.model;
    const topopt::MaterialLibrary materials =
        topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules =
        topopt::load_settings_rules_file(rules_path);

    const topopt::LatticeVariantJobResult r = topopt::lattice_variant_job(
        job, dirname_of(job_path), out_dir, materials, rules);

    // ★ TWO MODES THROUGH ONE ENTRY POINT (task
    // 2026-08-17-lattice-stage-repair). `lattice_part` names no design and no
    // rung, so it must not print `job.variant.design` — which is empty there.
    if (job.mode == "lattice_part")
      std::printf(
          "lattice-part: the imported part, solid vf=%.4g — NO ladder ran, "
          "NO optimization\n",
          r.requested_volume_fraction);
    else
      std::printf(
          "lattice-variant: rung vf=%.4g (index %d of %s) — NO ladder ran\n",
          r.requested_volume_fraction, r.variant_index,
          job.variant.design.c_str());
    std::printf("  design: fingerprint %llu, %d optimizer iterations originally\n",
                static_cast<unsigned long long>(r.design_fingerprint),
                r.optimizer_iterations);
    std::printf("  reproduction: recorded margin %.6g == reproduced %.6g "
                "(enforced)\n",
                r.recorded_margin_worst_case, r.reproduced_margin_worst_case);
    std::printf("  solves: %d certification (design iterations %d, variant "
                "meshes %d)\n",
                r.analysis_solves, r.design_iterations,
                r.variant_meshes_written);
    std::printf("  lattice: %s cell %.4g mm, rho %.4g..%.4g over %lld voxels\n",
                r.graded ? "graded" : "uniform", r.cell_size_mm, r.rho_min_used,
                r.rho_max_used, r.latticed_voxels);
    std::printf("  solid margin %.4g -> latticed margin %.4g (effective %.4g)\n",
                r.solid.margin.worst_case, r.lattice.margin.worst_case,
                r.lattice.margin_effective);
    if (r.lattice.lattice_strut_report) {
      const topopt::StrutStrengthReport& ss = r.lattice.lattice_strut;
      std::printf("  strut strength (REPORT, not gated): in-plane %.4g   "
                  "interlayer %.4g%s\n",
                  ss.margin_in_plane, ss.margin_interlayer,
                  r.lattice.lattice_strut_out_of_regime ? "   [OUT OF REGIME]"
                                                        : "");
    }
    std::printf("  verdict: %s\n",
                r.lattice.accepted ? "ACCEPTED" : "REJECTED");
    for (const std::string& m : r.mesh_paths)
      std::printf("mesh: %s\n", m.c_str());
    std::printf("receipt: %s\n", r.lattice_receipt_path.c_str());
    std::printf("report: %s\n", r.report_path.c_str());
    std::printf("provenance: %s\n", r.provenance_path.c_str());
    std::printf("loadcase: %s\n", r.loadcase_receipt_path.c_str());
    std::printf("fields: %s\n", r.fields_path.c_str());
    std::printf("wall: %.2f s\n", r.wall_seconds);
    return 0;
  } catch (const topopt::SolverStopped& e) {
    return report_solver_stopped(e, job_path, out_dir, "lattice_variant_report.json",
                                 stop_model);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: %s\n", e.what());
    return 1;
  }
}

std::string dirname_of(const std::string& path) {
  const std::string::size_type slash = path.find_last_of('/');
  if (slash == std::string::npos) return ".";
  if (slash == 0) return "/";
  return path.substr(0, slash);
}

}  // namespace

#ifndef TOPOPT_CLI_DEFAULT_FLEXIBLE_MATERIALS
#define TOPOPT_CLI_DEFAULT_FLEXIBLE_MATERIALS "flexible_materials.json"
#endif

// `lattice-sample` (lattice types round 1, R13): a printable sample block of one type,
// built by the production generator, on a solid base plate, with a small receipt
// beside it (<out>.json). Exit 0 = written, 3 = refused (the reason is printed),
// 2 = usage.
static int run_lattice_sample(int argc, char** argv) {
  topopt::LatticeSampleSpec spec;
  std::string out;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    const std::string val = argv[++i];
    char* end = nullptr;
    const double v = std::strtod(val.c_str(), &end);
    const bool numeric = end && *end == '\0';
    if (arg == "--topology") spec.topology = val;
    else if (arg == "--out") out = val;
    else if (arg == "--shape") spec.shape = val;
    else if (!numeric) return usage(argv[0]);
    else if (arg == "--cell") spec.cell_mm = v;
    else if (arg == "--rho") spec.rho = v;
    else if (arg == "--size") spec.size_mm = v;
    else if (arg == "--plate") spec.plate_mm = v;
    else if (arg == "--bead") spec.bead_mm = v;
    else if (arg == "--rho-lo") spec.rho_lo = v;
    else if (arg == "--rho-hi") spec.rho_hi = v;
    else if (arg == "--step") spec.step = v != 0.0;
    else return usage(argv[0]);
  }
  if (spec.topology.empty() || out.empty()) return usage(argv[0]);
  // Written beside the target and renamed in only on success, so a refused sample
  // never replaces an earlier one with an empty STL.
  const std::string part = out + ".part";
  try {
    topopt::LatticeSampleReceipt r;
    {
      topopt::StreamingStlWriter w(part);
      try {
        r = topopt::write_lattice_sample(spec, w);
      } catch (...) {
        w.finish();
        std::remove(part.c_str());
        throw;
      }
      w.finish();
    }
    const std::string receipt = out + ".json";
    {
      std::ofstream rf(receipt);
      rf << topopt::lattice_sample_receipt_json(r);
      if (!rf) {
        std::remove(part.c_str());
        throw std::runtime_error("lattice-sample: cannot write the receipt " + receipt);
      }
    }
    if (std::rename(part.c_str(), out.c_str()) != 0) {
      std::remove(part.c_str());
      throw std::runtime_error("lattice-sample: cannot move the block into " + out);
    }
    // A sheet's "strut diameter" is its true wall thickness (lattice.hpp): say wall.
    const bool sheet =
        topopt::lattice_topology_is_sheet(topopt::lattice_topology_from_id(r.topology));
    if (r.shape == "coupon")
      std::printf("lattice-sample: %s coupon %gx%gx%g mm, rho %.4g-%.4g along x, %g mm cells, "
                  "step %s, tongue %s, %s %.3f mm at its thinnest, %.1f mm plate, %llu "
                  "triangles (%llu loose pieces dropped) -> %s (receipt %s)\n",
                  r.topology.c_str(), r.coupon_dims_mm[0], r.coupon_dims_mm[1],
                  r.coupon_dims_mm[2], r.rho_lo, r.rho_hi, r.cell_mm, r.step.c_str(),
                  r.tongue_latticed ? "latticed" : "solid", sheet ? "wall" : "strut",
                  r.strut_diameter_mm, r.plate_mm, static_cast<unsigned long long>(r.triangles),
                  static_cast<unsigned long long>(r.loose_pieces_dropped), out.c_str(),
                  receipt.c_str());
    else
      std::printf("lattice-sample: %s, rho %.4g%s, %g mm cells (%d per side), %s %.3f mm, "
                  "%.1f mm plate, %llu triangles -> %s (receipt %s)\n",
                  r.topology.c_str(), r.rho, r.rho_was_band_middle ? " (band middle)" : "",
                  r.cell_mm, r.cells_per_side, sheet ? "wall" : "strut", r.strut_diameter_mm,
                  r.plate_mm, static_cast<unsigned long long>(r.triangles), out.c_str(),
                  receipt.c_str());
    return 0;
  } catch (const std::invalid_argument& e) {
    std::printf("lattice-sample: REFUSED: %s\n", e.what());
    return 3;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: %s\n", e.what());
    return 1;
  }
}

// `lattice-file` (lattice rebuild; docs/design/lattice-rebuild/04-layout-file-job.md):
// the printable lattice file made from the new layout engine. Everything is core's
// (lattice_layout_file.hpp); this parses the flags, makes --out, and says what happened.
// --materials / --rules (the worker passes them to every job) are read only by the strength
// check, when the job asks for one ("strength_job", V4). Exit 0 = made, 3 = refused, 1 = error, 2 = usage.
// `organic-strengthen` (brief E2, item 12): the rounds as one job. Ctrl-C (or SIGTERM) stops it between steps.
static std::atomic<bool> g_strengthen_stop{false};
static int run_organic_strengthen_cli(int argc, char** argv, const std::string& materials_default,
                                      const std::string& rules_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir = ".";
  std::string materials_path = materials_default, rules_path = rules_default;
  int threads = 0;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--out") {
      out_dir = argv[++i];
    } else if (arg == "--threads") {
      threads = std::atoi(argv[++i]);
      if (threads < 1) return usage(argv[0]);
    } else if (arg == "--materials") {
      materials_path = argv[++i];
    } else if (arg == "--rules") {
      rules_path = argv[++i];
    } else {
      return usage(argv[0]);
    }
  }
  std::error_code ec;
  std::filesystem::create_directories(out_dir, ec);
  std::signal(SIGINT, [](int) { g_strengthen_stop = true; });
  std::signal(SIGTERM, [](int) { g_strengthen_stop = true; });
  const topopt::OrganicStrengthenResult r = topopt::run_organic_strengthen(
      job_path, out_dir, threads, materials_path, rules_path,
      [](const char* step) {
        std::printf("organic-strengthen: %s\n", step);
        std::fflush(stdout);
      },
      &g_strengthen_stop);
  if (r.ok) {
    std::printf("organic-strengthen: %s after %d round%s of strengthening; %s\n", r.code.c_str(), r.rounds_fixed,
                r.rounds_fixed == 1 ? "" : "s", r.passing ? "PASSING" : "NOT PASSING");
  } else {
    std::printf("organic-strengthen: FAILED (%s): %s\n", r.code.c_str(), r.why.c_str());
    if (!r.detail.empty()) std::fprintf(stderr, "topopt-cli: organic-strengthen: %s\n", r.detail.c_str());
    std::fprintf(stderr, "%s\n", r.why.c_str());
  }
  std::printf("result: %s/strengthen.json\n", out_dir.c_str());
  return r.exit_code;
}

static int run_lattice_file(int argc, char** argv, const std::string& materials_default,
                            const std::string& rules_default) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir = ".";
  std::string materials_path = materials_default, rules_path = rules_default;
  int threads = 0;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--out") {
      out_dir = argv[++i];
    } else if (arg == "--threads") {
      threads = std::atoi(argv[++i]);
      if (threads < 1) return usage(argv[0]);
    } else if (arg == "--materials") {
      materials_path = argv[++i];
    } else if (arg == "--rules") {
      rules_path = argv[++i];
    } else {
      return usage(argv[0]);
    }
  }
  std::error_code ec;
  std::filesystem::create_directories(out_dir, ec);
  const topopt::lattice_layout::StrengthCheck strength =
      topopt::lattice_file_strength_check(materials_path, rules_path);
  const topopt::lattice_layout::FileResult r = topopt::lattice_layout::run_file_job(
      job_path, out_dir, threads,
      [](const char* step) {
        std::printf("lattice-file: %s\n", step);
        std::fflush(stdout);
      },
      &strength);
  if (r.ok) {
    std::printf("lattice-file: made %s (%zu cells, %zu struts, %zu triangles, %.1f s)\n",
                r.file.c_str(), r.cells, r.bars, r.made.mesh.triangles, r.ms_total / 1000.0);
    std::printf("mesh: %s\n", r.file.c_str());
    if (r.strength_ran)
      std::printf("lattice-file: strength checked: %s\n", r.strength_accepted ? "ACCEPTED" : "NOT ACCEPTED");
  } else {
    std::printf("lattice-file: %s (%s): %s\n", r.exit_code == 3 ? "REFUSED" : "FAILED",
                r.code.c_str(), r.why.c_str());
    if (!r.detail.empty()) std::fprintf(stderr, "topopt-cli: lattice-file: %s\n", r.detail.c_str());
    // The plain line, alone, as the last thing on stderr: the worker's error event ends with it.
    std::fprintf(stderr, "%s\n", r.why.c_str());
  }
  std::printf("result: %s/%s\n", out_dir.c_str(), topopt::lattice_layout::kFileResultName);
  return r.exit_code;
}

// `flexible` subcommand (task 2026-09-28-flexible-squish-maths): run a job's
// flexible block. Exit 0 = ran, 3 = the stage refused, 1 = error, 2 = usage.
static int run_flexible(int argc, char** argv) {
  if (argc < 3) return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir = ".";
  std::string flex_path = TOPOPT_CLI_DEFAULT_FLEXIBLE_MATERIALS;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--out")
      out_dir = argv[++i];
    else if (arg == "--flexible-materials")
      flex_path = argv[++i];
    else
      return usage(argv[0]);
  }
  try {
    const topopt::JobDescription job = topopt::load_job_file(job_path);
    const topopt::FlexibleProvenance prov{topopt::version(), TOPOPT_BUILD_FINGERPRINT,
                                          __DATE__ " " __TIME__};
    const topopt::FlexibleRunResult r =
        topopt::run_flexible_job(job, dirname_of(job_path), out_dir, flex_path, prov);
    for (const std::string& f : r.files) std::printf("wrote %s\n", f.c_str());
    if (r.refused) {
      std::printf("flexible: REFUSED (%s): %s\n", r.refusal_code.c_str(),
                  r.refusal_reason.c_str());
      return 3;
    }
    std::printf("flexible: ran; receipt in %s/run_info.json\n", out_dir.c_str());
    return 0;
  } catch (const topopt::SolverStopped& e) {
    return report_solver_stopped(e, job_path, out_dir, "flexible_report.json", "");
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: %s\n", e.what());
    return 1;
  }
}

int main(int argc, char** argv) {
  // ── ★★ SAY WHICH BINARY THIS IS, ON EVERY SUBCOMMAND ──────────────────────
  // TOPOPT_BUILD_FINGERPRINT is the core's tree hash at BUILD time (+ a dirty
  // marker; it was the SHA at CONFIGURE time until item 44, then the HEAD commit
  // until its follow-up). It answers "which source"
  // and still NOT "is this binary current", which is the failure that cost
  // time here. `cmake --build --target topopt topopt-cli` reported success without
  // relinking the CLI, so libtopopt.a carried a change topopt-cli did not — for 21
  // minutes and three runs that read as "the code path is never reached", with the
  // SHA correct throughout. __DATE__/__TIME__ are baked when THIS TU is compiled,
  // so a stale binary announces itself before it does any work.
  std::fprintf(stderr, "topopt-cli: core %s (dirty=%s), built %s %s\n",
               TOPOPT_BUILD_FINGERPRINT, TOPOPT_BUILD_DIRTY_WORD, __DATE__, __TIME__);
  // ★ AND STATE IT TO THE LIBRARY, BEFORE ANY DISPATCH. `analyze` (below),
  // `preflight` and `lattice-variant` all return before the RunObservability further
  // down is built, and both `analyze_job` and `lattice_variant_job` used to construct
  // a DEFAULT one for their receipt -- so their run_info.json said
  // fingerprint "unknown" on every run. Stated here, once, so no receipt path has to
  // remember it and there is no second copy of these two macros anywhere.
  topopt::set_build_identity(TOPOPT_BUILD_FINGERPRINT, __DATE__ " " __TIME__);
  // Version / build fingerprint, one parseable line of space-separated key=value
  // tokens, for the worker /health probe (topopt_worker.py `_kv`). `dirty` is
  // true when the binary was built from uncommitted core changes (the
  // fingerprint then carries "-dirty-<diff8>"), unknown without git.
  if (argc >= 2 &&
      (std::string(argv[1]) == "--version" || std::string(argv[1]) == "version")) {
    // `lattice_sample=1`: this binary has the lattice-sample subcommand, so a worker
    // can say so without a trial run (the app's brief, item g). An added key: the
    // worker's _kv parser reads key=value tokens and ignores the ones it does not use.
    std::printf("topopt-cli version=%s fingerprint=%s dirty=%s lattice_sample=1 lattice_file=1\n",
                topopt::version(), TOPOPT_BUILD_FINGERPRINT, TOPOPT_BUILD_DIRTY_WORD);
    return 0;
  }
  // `analyze` — ONE analysis solve on a fixed design, no optimization.
  if (argc >= 2 && std::string(argv[1]) == "analyze")
    return run_analyze(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS,
                       TOPOPT_CLI_DEFAULT_RULES);
  // `preflight` — the load-path connectivity check ALONE, no solve (task
  // 2026-08-03-preflight-feasibility-and-divergence).
  if (argc >= 2 && std::string(argv[1]) == "preflight")
    return run_preflight(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS);
  // `carve` — the carve (carve.hpp; stage 7 step 1, a dev door): nothing in `run` reaches it.
  if (argc >= 2 && std::string(argv[1]) == "carve")
    return run_carve(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS, TOPOPT_CLI_DEFAULT_RULES);
  // `carve-state` — a carve run's state from its files alone (carve.hpp carve_run_state; stage 7 step 15).
  if (argc >= 2 && std::string(argv[1]) == "carve-state") {
    if (argc != 4) return usage(argv[0]);
    std::printf("STATE %s\n", topopt::carve_run_state(argv[2], argv[3]).c_str());
    return 0;
  }
  // `carve-memory` — how much memory a carve of this job takes (carve.hpp carve_memory_estimate_gb; the measured
  // rule, 12-12): the job's own grid at its resolution, or at --resolution N. No solve, nothing written. For the
  // worker's check before a run. Prints `MEMORY gb=G cubes=C grid=NXxNYxNZ`.
  if (argc >= 2 && std::string(argv[1]) == "carve-memory") {
    if (argc != 3 && !(argc == 5 && std::string(argv[3]) == "--resolution")) return usage(argv[0]);
    try {
      topopt::JobDescription job = topopt::load_job_file(argv[2]);
      if (argc == 5) {
        char* end = nullptr;
        const long r = std::strtol(argv[4], &end, 10);
        if (end == argv[4] || *end != '\0' || r < 1 || r > 512) return usage(argv[0]);
        job.resolution = static_cast<int>(r);
      }
      const topopt::CarveGridSize g = topopt::carve_grid_size(job, dirname_of(argv[2]));
      std::printf("MEMORY gb=%.2f cubes=%lld grid=%dx%dx%d\n", topopt::carve_memory_gb_for_cubes(g.cubes), g.cubes,
                  g.nx, g.ny, g.nz);
      return 0;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "topopt-cli: carve-memory: %s\n", e.what());
      return 1;
    }
  }
  // `carve-finish` — the finish on the pick (carve.hpp; stage 7 step 12, a dev door).
  if (argc >= 2 && std::string(argv[1]) == "carve-finish")
    return run_carve_finish(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS, TOPOPT_CLI_DEFAULT_RULES);
  // `carve-design-check` — a fresh check of a stored pick's design.bin (stage 7 step 14, a dev door).
  if (argc >= 2 && std::string(argv[1]) == "carve-design-check")
    return run_carve_design_check(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS);
  // `lattice-variant` — lattice a FINISHED variant, no optimization at all.
  if (argc >= 2 && std::string(argv[1]) == "lattice-variant")
    return run_lattice_variant(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS,
                               TOPOPT_CLI_DEFAULT_RULES);
  // `flexible` — the Flexible stage's squish maths (flexible/run.hpp).
  if (argc >= 2 && std::string(argv[1]) == "flexible") return run_flexible(argc, argv);
  if (argc >= 2 && std::string(argv[1]) == "lattice-sample")
    return run_lattice_sample(argc, argv);
  // `lattice-coupon` (2026-11-24): a strut type's print coupon, made by the lattice layout's file job
  // (lattice_layout_file.hpp, make_type_coupon). Exit 0 made, 3 refused, 1 anything else, 2 usage.
  if (argc >= 2 && std::string(argv[1]) == "lattice-coupon") {
    topopt::lattice_layout::CouponAsk ask;
    std::string out;
    bool ok = argc % 2 == 0;
    for (int i = 2; ok && i + 1 < argc; i += 2) {
      const std::string arg = argv[i], val = argv[i + 1];
      if (arg == "--topology") {
        try { ask.topology = topopt::lattice_topology_from_id(val); } catch (const std::exception&) { ok = false; }
      } else if (arg == "--out") out = val;
      else if (arg == "--cell") ask.cell_mm = std::atof(val.c_str());
      else if (arg == "--bead") ask.bead_mm = std::atof(val.c_str());
      else ok = false;
    }
    if (!ok || out.empty() || !(ask.cell_mm > 0.0) || !(ask.bead_mm > 0.0)) {
      std::fprintf(stderr, "usage: %s lattice-coupon --topology ID [--cell MM] [--bead MM] --out DIR\n", argv[0]);
      return 2;
    }
    const topopt::lattice_layout::FileResult r = topopt::lattice_layout::make_type_coupon(ask, out);
    if (r.ok)
      std::printf("lattice-coupon: %s, %zu cells, %zu struts, print-clean %s, %.0f mm2 flat on the bed -> %s\n",
                  topopt::lattice_topology_name(ask.topology), r.cells, r.bars, r.made.print_clean ? "yes" : "no",
                  r.made.bed_contact_mm2, r.file.c_str());
    else
      std::printf("lattice-coupon: REFUSED (%s): %s %s\n", r.code.c_str(), r.why.c_str(), r.detail.c_str());
    return r.ok ? 0 : r.exit_code;
  }
  if (argc >= 2 && std::string(argv[1]) == "lattice-file") return run_lattice_file(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS, TOPOPT_CLI_DEFAULT_RULES);
  if (argc >= 2 && std::string(argv[1]) == "organic-strengthen")
    return run_organic_strengthen_cli(argc, argv, TOPOPT_CLI_DEFAULT_MATERIALS, TOPOPT_CLI_DEFAULT_RULES);
  if (argc < 3 || std::string(argv[1]) != "run") return usage(argv[0]);
  const std::string job_path = argv[2];
  std::string out_dir = ".";
  std::string materials_path = TOPOPT_CLI_DEFAULT_MATERIALS;
  std::string rules_path = TOPOPT_CLI_DEFAULT_RULES;
  // Handoff 114 — observability config. The build fingerprint (this binary's
  // TOPOPT_BUILD_FINGERPRINT) is stamped into run_info.json so the era is provable.
  // (announce moved to the top of main -- every subcommand, not just `run`)
  // ── ★★ SAY WHICH BINARY THIS IS, EVERY RUN ────────────────────────────────
  // TOPOPT_BUILD_FINGERPRINT is the core's tree hash at BUILD time (+ dirty
  // marker; configure time before item 44). It answers "which source" and it does NOT
  // answer "is this binary current", which is the
  // failure that actually cost time: `cmake --build --target topopt topopt-cli`
  // reported success and did not relink the CLI, so libtopopt.a carried a change
  // that topopt-cli did not, for 21 minutes and three runs that read as "the code
  // path is never reached". The SHA was correct throughout.
  //
  // __DATE__/__TIME__ are baked when THIS translation unit is compiled, so a stale
  // binary announces itself. Printed at startup and stamped into run_info.json, so
  // the question "which core did that run use" is answered by the run itself rather
  // than by `strings` after the fact.
  topopt::RunObservability obs;
  // ★ ONE SOURCE (reviewer, 2026-10-02). These two lines used to restate
  // TOPOPT_BUILD_FINGERPRINT and __DATE__/__TIME__ -- a SECOND route to the same two
  // values, so `run` stamped its receipt from here while `analyze` and
  // `lattice-variant` stamped theirs from `build_identity()`. Two routes to one fact
  // is how they drift. The macros are now named in exactly one place, the
  // set_build_identity() call above, and every receipt reads what that stated.
  obs.fingerprint = topopt::build_identity().fingerprint;
  obs.build_time = topopt::build_identity().build_time;
  // ★ --threads N: HOW MUCH OF THE MACHINE THIS RUN MAY TAKE. 0 (the DEFAULT)
  // leaves the production rule alone — production_matfree_thread_count(), the
  // performance-core pin. It is a PURE PERFORMANCE CONTROL and cannot move a
  // number: the matrix-free apply threads a deterministic 8-colour partition of
  // the voxel grid, so no two threads ever touch the same node and the
  // accumulation order is fixed regardless of the count (fea.hpp on
  // fea_set_matfree_threads: "BIT-IDENTICAL for any thread count"). It exists
  // because a run that pins every performance core makes the machine unusable
  // for the hours it takes, and "wait until tonight" is not a setting.
  int threads = 0;
  // THE CARVE'S JOB MODES (stage 7 step 9; B2): a carve_path / carve_redo / carve_finish job runs with
  // --runs DIR, the project's runs folder (its files under DIR/<carve.run>/), never --out.
  std::string runs_dir;
  bool out_given = false, observability_given = false;
  // Stage 7 step 15: carry on a stopped carve run; TEST ONLY: cancel it at a step's round.
  bool carve_resume = false;
  int cancel_step = -1, cancel_round = -1;
  for (int i = 3; i < argc; ++i) {
    const std::string arg = argv[i];
    // Value-less flags first.
    if (arg == "--resume") {
      carve_resume = true;
      continue;
    }
    if (arg == "--no-iteration-csv") {
      obs.iteration_csv = false;
      observability_given = true;
      continue;
    }
    if (arg == "--snapshots") {
      obs.density_snapshots = true;
      observability_given = true;
      continue;
    }
    // Every remaining flag takes a value.
    if (i + 1 >= argc) return usage(argv[0]);
    if (arg == "--out") {
      out_dir = argv[++i];
      out_given = true;
    } else if (arg == "--runs") {
      runs_dir = argv[++i];
    } else if (arg == "--materials") {
      materials_path = argv[++i];
    } else if (arg == "--rules") {
      rules_path = argv[++i];
    } else if (arg == "--snapshot-every") {
      obs.snapshot_every = std::atoi(argv[++i]);
      observability_given = true;
      if (obs.snapshot_every < 1) return usage(argv[0]);
    } else if (arg == "--snapshot-cap") {
      obs.snapshot_cap = std::atoi(argv[++i]);
      observability_given = true;
    } else if (arg == "--threads") {
      threads = std::atoi(argv[++i]);
      if (threads < 1) return usage(argv[0]);
    } else if (arg == "--cancel-at") {
      if (std::sscanf(argv[++i], "%d:%d", &cancel_step, &cancel_round) != 2 || cancel_step < 0 || cancel_round < 1)
        return usage(argv[0]);
    } else {
      return usage(argv[0]);
    }
  }

  std::string stop_report = "report.json", stop_model;  // for a safety-net stop
  try {
    topopt::JobDescription job = topopt::load_job_file(job_path);
    stop_report = job.output.report;
    stop_model = job.model;
    // ── ★ THIS VERB RUNS THE PARAMETRIC LEVEL SET AND NOTHING ELSE ──────────
    // (task 2026-08-10-plsm-production; maintainer instruction, confirmed.)
    //
    // `topopt-cli run` has NO SIMP ROUTE. The maintainer's reason, in his words:
    // the CLI is the fastest test loop for the new algorithm, and leaving it on
    // the old one leaves that loop unusable for the thing being tested. The
    // front-end already runs the parametric path exclusively — on-device via
    // TopOptBridge and remotely via this binary — so this closes the last gap
    // rather than opening one.
    //
    // ★ IT IS A HARD BLOCK, NOT A DEFAULT. A job asking for `plsm.enabled:
    // false` is REFUSED, loudly, rather than silently overridden. This task has
    // already turned up three settings that were accepted and dropped on the
    // floor (`simp.max_iterations` on a load-case job among them), and adding a
    // fourth — one that silently ran a DIFFERENT ALGORITHM than the job asked
    // for — would be the worst of the set.
    //
    // ★ SCOPE IS THIS VERB. `analyze`, `preflight` and `lattice-variant` do not
    // optimise, so there is nothing in them to select. `run_job` and
    // `minimize_plastic` keep their `PlsmMode::Off` default, because 22 test
    // files call them IN-PROCESS with values pinned from SIMP designs (margins,
    // masses, reproduction bands) and those tests are the evidence that the SIMP
    // code is unmoved. Nothing a user or the app can invoke reaches that default.
    if (job.has_plsm && !job.plsm_enabled) {
      std::fprintf(stderr,
                   "topopt-cli run: \"plsm.enabled\": false was requested, but "
                   "this CLI has no SIMP route to fall back to — it runs the "
                   "parametric level set only. Remove the key (or set it true) "
                   "to run; the \"plsm\" block's other keys still tune it.\n");
      return 2;
    }
    job.has_plsm = true;
    job.plsm_enabled = true;
    const topopt::MaterialLibrary materials =
        topopt::load_materials_file(materials_path);
    const topopt::SettingsRules rules =
        topopt::load_settings_rules_file(rules_path);

    // ── THE CARVE'S JOB MODES (stage 7 step 9; carve.hpp carve_mode_job; B2) ──
    // The same carve the `carve` and `carve-finish` dev doors run, the keys mapped one to one; the FRAME,
    // REDO and FINISH lines are printed as they are made. Its files go to --runs DIR, never --out.
    if (job.carve.present || !runs_dir.empty()) {
      if (!job.carve.present) {
        std::fprintf(stderr, "topopt-cli run: --runs is for a carve job (mode carve_path, carve_redo or "
                             "carve_finish); this job's mode is \"%s\" (give --out)\n", job.mode.c_str());
        return 2;
      }
      if (runs_dir.empty() || out_given || observability_given) {
        std::fprintf(stderr, "topopt-cli run: a %s job takes --runs DIR (the project's runs folder; its files "
                             "go to DIR/<carve.run>/), and may set --threads, --materials and --rules; not --out "
                             "or the run's observability flags\n", job.mode.c_str());
        return 2;
      }
      try {
        topopt::CarveModeAsk ask;
        ask.runs_dir = runs_dir;
        ask.threads = threads;
        ask.resume = carve_resume;
        // TEST ONLY (--cancel-at): the flag set from the round callback, as the app's Cancel sets it.
        static std::atomic<bool> cancel_flag{false};
        if (cancel_step >= 0) {
          ask.cancel = &cancel_flag;
          ask.on_round = [cancel_step, cancel_round](int, int step, int round) {
            if (step == cancel_step && round >= cancel_round) cancel_flag.store(true);
          };
        }
        const topopt::CarveModeResult r =
            topopt::carve_mode_job(job, dirname_of(job_path), materials, rules, ask);
        std::printf("carve: record %s%s%s\n", r.run_json.c_str(), r.cancelled ? " (cancelled)" : "",
                    r.resumed ? " (carried on)" : "");
        return 0;
      } catch (const topopt::SolverStopped& e) {
        std::fprintf(stderr, "topopt-cli: %s: the solver stopped: %s\n", job.mode.c_str(), e.what());
        // The one plain sentence on screen, LAST on stderr (carve_words.hpp; the worker sends only it).
        std::fprintf(stderr, "%s%s\n", topopt::kCarveMessagePrefix, topopt::kCarveStoppedEarly);
        return 4;
      } catch (const std::exception& e) {
        std::fprintf(stderr, "topopt-cli: %s: %s\n", job.mode.c_str(), e.what());
        std::fprintf(stderr, "%s%s\n", topopt::kCarveMessagePrefix, topopt::carve_screen_sentence(e).c_str());
        return 1;
      }
    }

    // emit_progress = true: stream PROGRESS/VARIANT checkpoint lines to stdout and
    // export each accepted variant as it completes, so a wrapper (the LAN worker,
    // handoff 093) can forward live progress + progressive artifacts.
    // Applied AFTER the job is loaded and BEFORE the run, which is where
    // fea.hpp says a caller wanting a non-default count applies it: run_job
    // calls configure_production_options (which sets the production count) at
    // its start, so setting it here would be overwritten. The override therefore
    // rides RunObservability's sibling channel — an explicit field on the run —
    // rather than a global set at the wrong moment.
    topopt::RunObservability obs_run = obs;
    obs_run.matfree_threads = threads;
    const topopt::RunJobResult result =
        topopt::run_job(job, dirname_of(job_path), out_dir, materials, rules,
                        /*emit_progress=*/true, obs_run);

    // "B-rep faces" only for a STEP part; an STL/3MF part carries manufactured
    // PSEUDO-faces (handoff 2026-07-24-mesh-optimize-path), so name them honestly.
    const bool is_mesh =
        topopt::part_format_for_path(job.model) != topopt::PartFormat::Step;
    std::printf("model: %s (%d %s faces, %zu fixture faces matched)\n",
                job.model.c_str(), result.model.face_count,
                is_mesh ? "pseudo" : "B-rep", result.fixture_face_ids.size());
    // Count ACCEPTED VARIANTS, not mesh files: a latticed run writes extra
    // companion meshes per variant (handoff 2026-07-28-lattice-generation), so
    // mesh_paths.size() no longer equals the accepted-variant count.
    std::size_t accepted_variants = 0;
    for (const topopt::MinimizePlasticVariant& v : result.pipeline.evaluated)
      if (v.accepted) ++accepted_variants;
    // Task 2026-08-03-growth-ladder — NAME THE MODE, before any number. The two
    // ladders optimize for opposite things and their variant tables look alike;
    // a reader who does not know which one ran cannot read the table.
    std::printf("ladder: %s\n",
                result.pipeline.growth_ladder
                    ? "GROWTH [1.55, 1.25, 1.10 x the part] — add as little "
                      "plastic as possible to reach the required margin"
                    : "REDUCTION [0.68, 0.52, 0.38, 0.26 x the part] — remove "
                      "as much plastic as possible while holding it");
    // CORE LIST item 40 — rungs not run because an earlier rung already made their
    // design (report.json frozen_share.skipped_rungs). Empty on every other run, so
    // this line is unchanged there.
    const topopt::FrozenShareReport& frozen = result.pipeline.report.frozen_share;
    std::printf("variants: %zu evaluated, %zu accepted%s%s\n",
                result.pipeline.evaluated.size(), accepted_variants,
                result.pipeline.stopped_on_margin
                    ? " (stopped on margin)"
                    : "",
                frozen.skipped_rungs.empty()
                    ? ""
                    : (", " + std::to_string(frozen.skipped_rungs.size()) +
                       " skipped (below the frozen share)")
                          .c_str());
    for (const topopt::MinimizePlasticVariant& v : result.pipeline.evaluated) {
      // Handoff 131 — an infeasible rung has NO measured margin (its analysis was
      // skipped), so printing one would be a fabricated number: print the reason.
      if (v.infeasible) {
        // TO stage 5, section 7: a diverged or over-budget rung is flagged
        // infeasible too; it says its OWN reason (it used to print as "load path
        // lost", with the infeasibility iteration it never had).
        if (!v.optimization.infeasible && !v.report.rejection_reason.empty()) {
          std::printf("  vf %.2f: %s, not analysed\n", v.requested_volume_fraction,
                      v.report.rejection_reason.c_str());
          continue;
        }
        std::printf("  vf %.2f: %s — ended at iteration %d, not analysed\n",
                    v.requested_volume_fraction, topopt::kRungInfeasibleReason,
                    v.optimization.infeasible_iteration);
        continue;
      }
      // Handoff 2026-07-27-nonconvergence-rejection — a non-convergent rung also has
      // NO measured margin (its analysis was skipped): print the reason, not a
      // fabricated number, and distinctly from the infeasible line above.
      if (v.non_convergent) {
        // The connection rule's refusal travels the same path with its own reason.
        std::printf("  vf %.2f: %s — not certified\n", v.requested_volume_fraction,
                    v.report.rejection_reason == topopt::kLoadUnheldReason
                        ? topopt::kLoadUnheldReason
                        : topopt::kRungNonConvergentReason);
        continue;
      }
      std::printf(
          "  vf %.2f: margin %.3g, %s\n", v.requested_volume_fraction,
          v.report.margin.worst_case,
          v.accepted ? "accepted"
          : v.report.rejection_reason == topopt::kAnchorDetachedReason
              ? "rejected (anchored piece detached: see the WARNING above)"
          // Release 29 (F1/F2): a version the finish check refused as not held.
          : v.report.rejection_reason.find("not held: ") != std::string::npos
              ? ("rejected (" + v.report.rejection_reason + ")").c_str()
              : "rejected (below margin_stop)");
      // CORE LIST item 41 — a file carrying more than one body, or dropped specks.
      // Release 29 (C): a bodies block that is there only for the dropped list (a grid
      // with no Fixture or no Load voxel keeps the largest body, and v3 counts no speck)
      // says the pieces dropped, not "0 loose speck(s)"; every other block as before.
      const bool bodies_before = v.report.bodies_exported > 1 || v.report.specks_dropped > 0 ||
                                 v.report.anchored_pieces_lost > 0 || v.report.bridges > 0;
      const long long pieces_dropped =
          static_cast<long long>(v.report.dropped_pieces.size()) + v.report.dropped_more_count;
      if (v.report.bodies_reported && v.accepted && !bodies_before && pieces_dropped > 0)
        std::printf("        %d bodies exported, %lld piece(s) dropped\n",
                    v.report.bodies_exported, pieces_dropped);
      if (v.report.bodies_reported && v.accepted && bodies_before)
        std::printf("        %d bodies exported, %d loose speck(s) dropped "
                    "(%lld voxels)%s\n",
                    v.report.bodies_exported, v.report.specks_dropped,
                    v.report.speck_voxels,
                    v.report.bridges > 0
                        ? ("; BRIDGED back into one piece (" +
                           std::to_string(v.report.bridges) + " bridge(s), " +
                           std::to_string(v.report.bridge_voxels) + " voxels)")
                              .c_str()
                        : "");
      // REAL BOLTS: the bearing anchors' contact loop, and loudly when it did not settle.
      if (v.report.contact_rounds > 0)
        std::printf("        bearing anchors: %d contact solve(s), %d pressing / %d let go, "
                    "the springs carry %.0f %% of the load, %.1f %% of it sliding%s%s%s\n",
                    v.report.contact_rounds, v.report.contact_engaged,
                    v.report.contact_released, 100.0 * v.report.contact_load_share,
                    100.0 * v.report.contact_tangent_share,
                    v.report.contact_settled ? "" : "; the contact set DID NOT SETTLE",
                    v.report.contact_kept_last ? "; every anchor pulled away (last set kept)"
                                               : "",
                    v.report.contact_held_by_sliding
                        ? "; THE ANCHORS CANNOT HOLD THE LOAD IN SOME DIRECTION: not a pass"
                        : "");
      // ...and how each bridge holds itself (item 42 B, 07:05).
      for (const topopt::BridgeHoldReport& h : v.report.bridge_holds)
        std::printf("        bridge %.1f mm: hold margin %.2f, %d thickening(s)%s\n",
                    h.size_mm, h.hold_margin, h.thickenings,
                    h.held ? "" : ", DID NOT HOLD (lifted)");
      // Task 2026-08-03-growth-ladder — on a growth run the accounting IS the
      // result: how much plastic this rung adds, and how much of the object you
      // are about to print was never in your model.
      const topopt::AddedMaterialReport& a = v.report.added_material;
      if (a.evaluated)
        std::printf(
            "        +%.4g g added (%lld of %lld printed voxels outside the "
            "part = %.1f%%, %.4g mm^3)%s\n",
            a.net_added_mass_grams, a.outside_part, a.printed_voxels,
            100.0 * a.outside_fraction, a.outside_volume_mm3,
            v.report.growth_target_saturated
                ? "  [SATURATED: the design box could not hold this rung's ask]"
                : "");
      // CORE LIST item 40 — the reduction mirror: this rung asked for less than
      // the frozen material alone prints, so it printed the frozen share.
      if (v.report.target_saturated)
        std::printf(
            "        [SATURATED: it asked for %.2f of the part, but the frozen "
            "material alone is %.3g of it; it printed %.3g]\n",
            v.requested_volume_fraction, frozen.share, v.report.printed_fraction);
    }
    if (frozen.evaluated) {
      for (const topopt::SkippedRungReport& s : frozen.skipped_rungs)
        std::printf("  vf %.2f: %s\n", s.requested_volume_fraction,
                    s.reason.c_str());
      // What froze it, largest first, so the line names what to release.
      std::vector<topopt::FrozenSourceCount> by_size = frozen.sources;
      std::stable_sort(by_size.begin(), by_size.end(),
                       [](const topopt::FrozenSourceCount& a,
                          const topopt::FrozenSourceCount& b) {
                         return a.voxels > b.voxels;
                       });
      std::printf("frozen: %.3g of the part (%lld of %lld voxels) prints whatever "
                  "the optimizer does:",
                  frozen.share, frozen.frozen_voxels, frozen.part_solid_voxels);
      std::size_t shown = 0;
      for (const topopt::FrozenSourceCount& s : by_size) {
        if (shown == 6) {
          std::printf(" ...");
          break;
        }
        std::printf("%s %s", shown == 0 ? "" : ",", s.source.c_str());
        if (s.face_id >= 0) std::printf(" face %d", s.face_id);
        if (s.region_id >= 0) std::printf(" region %d", s.region_id);
        std::printf(" %lld", s.voxels);
        ++shown;
      }
      std::printf(" (report.json frozen_share)\n");
    }
    // THE RECOMMENDATION, said out loud. The last accepted rung is the design the
    // user prints; on a growth ladder that is the SMALLEST addition that passed,
    // and on a run where nothing passed there is no recommendation to make — say
    // that with the numbers rather than handing back the largest rung.
    if (result.pipeline.growth_ladder) {
      const topopt::MinimizePlasticVariant* rec = nullptr;
      for (const topopt::MinimizePlasticVariant& v : result.pipeline.evaluated)
        if (v.accepted) rec = &v;
      if (rec != nullptr)
        std::printf(
            "recommended: +%.0f%% (vf %.2f) — the SMALLEST addition that "
            "passes: +%.4g g, effective margin %.4g >= %.4g\n",
            100.0 * (rec->requested_volume_fraction - 1.0),
            rec->requested_volume_fraction,
            rec->report.added_material.net_added_mass_grams,
            rec->report.margin_effective, rec->report.margin_required);
      else if (!result.pipeline.evaluated.empty())
        std::printf(
            "recommended: NONE — no rung on the growth ladder passes. The "
            "largest (+%.0f%%) reached effective margin %.4g against a required "
            "%.4g. Growing is not the lever for this part; see report.json's "
            "per-variant diagnosis for the term that binds.\n",
            100.0 * (result.pipeline.evaluated.front().requested_volume_fraction -
                     1.0),
            result.pipeline.evaluated.front().report.margin_effective,
            result.pipeline.evaluated.front().report.margin_required);
    }
    std::printf("report: %s\n", result.report_path.c_str());
    for (const std::string& p : result.mesh_paths)
      std::printf("mesh: %s\n", p.c_str());
    // Handoff 114 — surface the observability artifacts (forwarded to the worker
    // log / SSE as plain log lines; they do not affect the SSE protocol).
    if (!result.run_info_path.empty())
      std::printf("run_info: %s\n", result.run_info_path.c_str());
    if (!result.iteration_csv_path.empty())
      std::printf("iterations: %s\n", result.iteration_csv_path.c_str());
    if (result.snapshot_count > 0)
      std::printf("snapshots: %zu written\n", result.snapshot_count);
    return 0;
  } catch (const topopt::SolverStopped& e) {
    return report_solver_stopped(e, job_path, out_dir, stop_report, stop_model);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "topopt-cli: %s\n", e.what());
    // A carve job (--runs, no --out) that failed before it ran writes no report.json into the working folder.
    const int rc = report_failure(e, job_path, !runs_dir.empty() && !out_given ? std::string() : out_dir, stop_report,
                                  stop_model);
    // ... and its one plain sentence on screen, LAST on stderr (carve_words.hpp; the worker sends only it).
    if (!runs_dir.empty()) std::fprintf(stderr, "%s%s\n", topopt::kCarveMessagePrefix, topopt::kCarveStoppedEarly);
    return rc;
  }
}
