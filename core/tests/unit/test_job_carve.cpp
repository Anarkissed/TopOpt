// The carve's job keys (stage 7 step 9; docs/design/to-rebuild/stages/stage-7-app-plan.md section B2): the
// modes carve_path, carve_redo and carve_finish and their root blocks carve, input and finish. Every B2 key, its
// default, its range and its refusals; a key that does not apply to the mode, role or process refused with a
// message naming the key and the reason; unknown keys still refused; the keys whose engine step is not on this
// branch parse and are then refused "not in this build"; old jobs parse as before (loads.generative included);
// the setup fingerprint's text and hash (job_setup_hash), and the pairing it guards through carve_mode_job
// (before any solve: an empty material library stops each engine at once), the soft floor's record included
// (stage 7 step 10c from the job: on in the record and the hash; a redo keeps its run's).
//
// parse_job is pure C++/std, so this test builds and runs in every configuration (as test_job.cpp).

#include "topopt/carve.hpp"
#include "topopt/job.hpp"
#include "topopt/pipeline.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <unistd.h>  // getpid: the test's own temporary folder

using topopt::JobCarve;
using topopt::JobDescription;
using topopt::JobError;
using topopt::parse_job;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                            \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(cond)) {                                                 \
      ++g_failures;                                                \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                              \
  } while (0)

// parse_job(text) must throw JobError whose message contains `needle`.
static void rejects(const std::string& text, const std::string& needle, const char* msg, int line) {
  ++g_checks;
  try {
    parse_job(text);
  } catch (const JobError& e) {
    if (std::string(e.what()).find(needle) != std::string::npos) return;
    ++g_failures;
    std::fprintf(stderr, "FAIL (line %d): %s\n  wanted \"%s\" in: %s\n", line, msg, needle.c_str(), e.what());
    return;
  }
  ++g_failures;
  std::fprintf(stderr, "FAIL (line %d): %s (it parsed)\n", line, msg);
}
#define REJECTS(text, needle, msg) rejects((text), (needle), (msg), __LINE__)

static JobDescription parses(const std::string& text, const char* msg, int line) {
  ++g_checks;
  try {
    return parse_job(text);
  } catch (const JobError& e) {
    ++g_failures;
    std::fprintf(stderr, "FAIL (line %d): %s: %s\n", line, msg, e.what());
  }
  return JobDescription{};
}
#define PARSES(text, msg) parses((text), (msg), __LINE__)

// The TO Settings sample bracket's job (tools/to-settings-sample/job.json) as a carve job: `mode`, the carve
// block and the extra root text given.
static std::string job(const std::string& mode, const std::string& carve, const std::string& extra = "",
                       const std::string& loads_extra = "") {
  std::string s = R"({
  "model": "bracket.stl", "material": "PLA", "mode": ")" + mode + R"(", "resolution": 32,
  "output": {"report": "report.json", "mesh_format": "stl", "mesh_prefix": "variant", "smooth_factor": 2,
             "project_cad_faces": true},
  "plsm": {"enabled": true, "push_smooth_mm": 8},
  "bake_build_orientation": "off",
  "design_box": {"min": [-15.0, 0.0, 0.0], "max": [15.0, 70.0, 70.0]},
  "keep_regions": [{"shape": "box", "min": [-15.0, 0.0, 0.0], "max": [15.0, 5.0, 70.0]}],
  "loads": {"minimize_plastic": true, "layer_height_mm": 0.2, "build_dir": [0.0, 0.0, 1.0],
            "anchor_face_ids": [8, 9], "groups": [{"face_ids": [7], "force": [0.0, 0.0, -100.0]}],
            "safety_margin": 1.5)" + loads_extra + R"(})";
  if (!carve.empty()) s += ",\n  \"carve\": " + carve;
  s += extra + "\n}";
  return s;
}
static std::string path(const std::string& carve, const std::string& extra = "") {
  return job("carve_path", carve, extra);
}
static const std::string kRedoInput = R"(, "input": {"run": "p1", "step": 3})";

// ── carve_path: every key's default, as B2 states it ──────────────────────────────────────────────────────────
static void test_path_defaults() {
  const JobDescription j = PARSES(path(R"({"run": "p1"})"), "a carve_path with carve.run alone parses");
  const JobCarve& c = j.carve;
  CHECK(j.mode == "carve_path" && c.present, "carve_path: present");
  CHECK(c.run == "p1", "carve.run");
  CHECK(c.role == "final", "carve.role default final");
  CHECK(c.process == "topology_optimization", "carve.process default topology_optimization");
  CHECK(c.starts == 1 && c.start_seeds == std::vector<int>{0}, "TO runs the main blob once (seed 0)");
  CHECK(c.check_frames == "step_ends", "carve.check_frames default step_ends");
  CHECK(c.exact == "pick", "carve.exact default pick");
  CHECK(c.step_end == "settled10" && !c.step_end_stated, "a TO final's step rule: settled10");
  CHECK(c.rungs == topopt::carve_default_rungs() && c.rungs.size() == 19 && c.rungs.front() == 1.0 &&
            c.rungs.back() == 0.01 && !c.rungs_stated,
        "carve.rungs default: B2's 19 steps, 1 to 0.01");
  CHECK(!c.settle_stated && !c.snap_every_stated, "the hidden settle and frame spacing: the engine's own");
  CHECK(!c.soft_floor && !c.soft_floor_stated, "carve.soft_floor default false");
  CHECK(c.preview_run.empty() && c.resolution_fallback == 0, "no preview_run, no fallback");
  CHECK(c.input_run.empty() && c.input_step == -1, "no input on a path");
  CHECK(!c.setup_text.empty(), "the setup text is made");

  const JobDescription p = PARSES(path(R"({"run": "p1", "role": "preview"})"), "a preview parses");
  CHECK(p.carve.role == "preview" && p.carve.step_end == "preview10", "a TO preview's step rule: preview10 (net10)");

  const JobDescription g =
      PARSES(path(R"({"run": "g1", "process": "generative_design"})"), "Generative Design parses");
  CHECK(g.carve.starts == 3 && g.carve.start_seeds == (std::vector<int>{0, 1, 2}), "GD: 3 starts, seeds 0, 1, 2");
  CHECK(g.carve.step_end == "quiet3", "GD's step rule: quiet3");
  const JobDescription gp =
      PARSES(path(R"({"run": "g1", "process": "generative_design", "role": "preview"})"), "a GD preview parses");
  CHECK(gp.carve.step_end == "quiet3", "a GD preview's step rule: quiet3");
}

// ── carve_path: each key's values ──────────────────────────────────────────────────────────────────────────────
static void test_path_values() {
  // carve.run: required, 1-64 of A-Z a-z 0-9 _ -, never a path
  REJECTS(path(R"({"role": "final"})"), "missing required key \"run\" in carve", "carve.run is required");
  REJECTS(path(R"({"run": ""})"), "\"carve.run\" must be 1-64", "an empty run id");
  REJECTS(path(R"({"run": "a/b"})"), "\"carve.run\" must be 1-64", "a run id with a slash");
  REJECTS(path(R"({"run": "../x"})"), "\"carve.run\" must be 1-64", "a run id that is a path");
  REJECTS(path(R"({"run": 7})"), "\"carve.run\" must be a string", "a run id that is a number");
  REJECTS(path("{\"run\": \"" + std::string(65, 'a') + "\"}"), "\"carve.run\" must be 1-64", "65 characters");
  PARSES(path("{\"run\": \"" + std::string(64, 'a') + "\"}"), "64 characters");
  PARSES(path(R"({"run": "Run_2026-12-10_x"})"), "letters, digits, _ and -");
  // carve.role, carve.process
  REJECTS(path(R"({"run": "p1", "role": "draft"})"), "\"carve.role\" must be \"preview\" or \"final\"", "a role");
  REJECTS(path(R"({"run": "p1", "process": "minimize"})"),
          "\"carve.process\" must be \"topology_optimization\" or \"generative_design\"", "a process");
  // carve.preview_run: a final's
  PARSES(path(R"({"run": "f1", "preview_run": "p1"})"), "a final names its preview");
  REJECTS(path(R"({"run": "p1", "role": "preview", "preview_run": "p0"})"),
          "\"carve.preview_run\" applies to a final", "preview_run on a preview");
  REJECTS(path(R"({"run": "p1", "preview_run": "p1"})"), "names this run itself", "preview_run = run");
  REJECTS(path(R"({"run": "f1", "preview_run": "p 1"})"), "\"carve.preview_run\" must be 1-64", "its id");
  // carve.starts and carve.start_seeds: Generative Design only
  REJECTS(path(R"({"run": "p1", "starts": 2})"), "\"carve.starts\" applies to generative_design only",
          "starts with TO");
  REJECTS(path(R"({"run": "p1", "start_seeds": [0]})"), "\"carve.start_seeds\" applies to generative_design only",
          "start_seeds with TO");
  const std::string gd = R"("run": "g1", "process": "generative_design")";
  const JobDescription one = PARSES(path("{" + gd + R"(, "starts": 1, "start_seeds": [7]})"), "Try another start");
  CHECK(one.carve.starts == 1 && one.carve.start_seeds == std::vector<int>{7}, "one start, seed 7");
  const JobDescription five = PARSES(path("{" + gd + R"(, "starts": 5})"), "five starts");
  CHECK(five.carve.start_seeds == (std::vector<int>{0, 1, 2, 3, 4}), "seeds 0-4 by default");
  REJECTS(path("{" + gd + R"(, "starts": 0})"), "\"carve.starts\" must be a whole number from 1 to 5", "0 starts");
  REJECTS(path("{" + gd + R"(, "starts": 6})"), "\"carve.starts\" must be a whole number from 1 to 5", "6 starts");
  REJECTS(path("{" + gd + R"(, "starts": 2.5})"), "\"carve.starts\" must be a whole number", "2.5 starts");
  REJECTS(path("{" + gd + R"(, "starts": 2, "start_seeds": [0]})"), "one seed per start", "too few seeds");
  REJECTS(path("{" + gd + R"(, "start_seeds": [0, 1]})"), "3 when not stated", "seeds for the default 3 starts");
  REJECTS(path("{" + gd + R"(, "starts": 2, "start_seeds": [4, 4]})"), "names seed 4 twice", "a repeated seed");
  REJECTS(path("{" + gd + R"(, "starts": 1, "start_seeds": [-1]})"), "\"carve.start_seeds entry\" must be",
          "a negative seed");
  REJECTS(path("{" + gd + R"(, "starts": 1, "start_seeds": 3})"), "\"carve.start_seeds\" must be an array", "seeds");
  // carve.check_frames
  CHECK(PARSES(path(R"({"run": "p1", "check_frames": "every_frame"})"), "every_frame").carve.check_frames ==
            "every_frame",
        "check_frames every_frame");
  REJECTS(path(R"({"run": "p1", "check_frames": "each"})"),
          "\"carve.check_frames\" must be \"step_ends\" or \"every_frame\"", "check_frames value");
  // carve.exact: Topology Optimization only
  CHECK(PARSES(path(R"({"run": "p1", "role": "preview", "exact": "alongside"})"), "alongside").carve.exact ==
            "alongside",
        "exact alongside");
  REJECTS(path(R"({"run": "p1", "exact": "both"})"), "\"carve.exact\" must be \"pick\" or \"alongside\"", "exact");
  REJECTS(path("{" + gd + R"(, "exact": "pick"})"), "\"carve.exact\" applies to topology_optimization only",
          "exact with GD");
  // carve.step_end (hidden): per process, B2's spellings only
  CHECK(PARSES(path(R"({"run": "p1", "role": "preview", "step_end": "settled10"})"), "a careful preview")
                .carve.step_end == "settled10",
        "a preview may run settled10");
  REJECTS(path(R"({"run": "p1", "step_end": "quiet3"})"), "\"carve.step_end\" \"quiet3\" applies to generative_design",
          "quiet3 with TO");
  REJECTS(path("{" + gd + R"(, "step_end": "preview10"})"),
          "\"carve.step_end\" \"preview10\" applies to topology_optimization", "preview10 with GD");
  REJECTS(path(R"({"run": "p1", "step_end": "net10"})"), "\"carve.step_end\" must be", "the engine's own spelling");
  CHECK(PARSES(path("{" + gd + R"(, "step_end": "settled10"})"), "GD settled10").carve.step_end == "settled10",
        "GD may run settled10");
  // carve.rungs (hidden): strictly falling, each in (0, 1]
  const JobDescription r2 = PARSES(path(R"({"run": "p1", "rungs": [1, 0.9]})"), "a 2-step ladder");
  CHECK(r2.carve.rungs == (std::vector<double>{1.0, 0.9}) && r2.carve.rungs_stated, "rungs as stated");
  REJECTS(path(R"({"run": "p1", "rungs": []})"), "\"carve.rungs\" must be a non-empty array", "no rungs");
  REJECTS(path(R"({"run": "p1", "rungs": [0.5, 0.6]})"), "strictly falling", "rising rungs");
  REJECTS(path(R"({"run": "p1", "rungs": [0.5, 0.5]})"), "strictly falling", "a repeated rung");
  REJECTS(path(R"({"run": "p1", "rungs": [1.2]})"), "must be in (0, 1]", "a rung over 1");
  REJECTS(path(R"({"run": "p1", "rungs": [0]})"), "must be in (0, 1]", "a rung of 0");
  REJECTS(path(R"({"run": "p1", "rungs": ["1"]})"), "\"carve.rungs entry\" must be a number", "a rung string");
  // carve.settle (hidden): {cubes, rounds, cap}
  const JobDescription st =
      PARSES(path(R"({"run": "p1", "settle": {"cubes": 0.05, "rounds": 3, "cap": 20}})"), "a settle limit");
  CHECK(st.carve.settle_stated && st.carve.settle_cubes == 0.05 && st.carve.settle_rounds == 3 &&
            st.carve.settle_cap == 20,
        "settle as stated");
  REJECTS(path(R"({"run": "p1", "settle": {"cubes": 0.05, "rounds": 3}})"), "missing required key \"cap\"",
          "settle needs cap");
  REJECTS(path(R"({"run": "p1", "settle": {"cubes": 0, "rounds": 3, "cap": 9}})"), "above 0 and under 1",
          "cubes 0");
  REJECTS(path(R"({"run": "p1", "settle": {"cubes": 1, "rounds": 3, "cap": 9}})"), "above 0 and under 1",
          "cubes 1 (the engine's limit)");
  REJECTS(path(R"({"run": "p1", "settle": {"cubes": 0.1, "rounds": 0, "cap": 9}})"),
          "\"carve.settle.rounds\" must be a whole number from 1", "rounds 0");
  REJECTS(path(R"({"run": "p1", "settle": {"cubes": 0.1, "rounds": 10, "cap": 9}})"), "must be at least",
          "cap under rounds");
  REJECTS(path(R"({"run": "p1", "settle": {"cubes": 0.1, "rounds": 1, "cap": 9, "span": 2}})"),
          "unknown key \"span\" in carve.settle", "a settle key");
  // carve.snap_every (hidden): 1-50
  CHECK(PARSES(path(R"({"run": "p1", "snap_every": 50})"), "snap 50").carve.snap_every == 50, "snap_every 50");
  PARSES(path(R"({"run": "p1", "snap_every": 1})"), "snap 1");
  REJECTS(path(R"({"run": "p1", "snap_every": 0})"), "\"carve.snap_every\" must be a whole number from 1 to 50",
          "snap 0");
  REJECTS(path(R"({"run": "p1", "snap_every": 51})"), "\"carve.snap_every\" must be a whole number from 1 to 50",
          "snap 51");
  // carve.resolution_fallback: a preview's, above its resolution, up to 512 (then: not in this build)
  REJECTS(path(R"({"run": "f1", "resolution_fallback": 64})"),
          "\"carve.resolution_fallback\" applies to a preview", "a fallback on a final");
  REJECTS(path(R"({"run": "p1", "role": "preview", "resolution_fallback": 32})"), "must be greater than",
          "a fallback not above the resolution");
  REJECTS(path(R"({"run": "p1", "role": "preview", "resolution_fallback": 600})"),
          "\"carve.resolution_fallback\" must be a whole number from 1 to 512", "a fallback over 512");
  // carve.soft_floor: Topology Optimization only, needs a design box
  CHECK(!PARSES(path(R"({"run": "p1", "soft_floor": false})"), "soft floor off").carve.soft_floor,
        "soft_floor false parses");
  {
    const JobDescription on = PARSES(path(R"({"run": "p1", "soft_floor": true})"), "soft floor on");
    CHECK(on.carve.soft_floor && on.carve.soft_floor_stated,
          "soft_floor true parses on a Topology Optimization path (stage 7 step 10c is in this build)");
  }
  REJECTS(path("{" + gd + R"(, "soft_floor": false})"), "\"carve.soft_floor\" applies to topology_optimization only",
          "soft_floor with GD");
  {
    std::string nobox = path(R"({"run": "p1", "soft_floor": true})");
    const std::string box = R"("design_box": {"min": [-15.0, 0.0, 0.0], "max": [15.0, 70.0, 70.0]},)";
    nobox.erase(nobox.find(box), box.size());
    REJECTS(nobox, "\"carve.soft_floor\": true needs a \"design_box\"", "soft_floor without a design box");
  }
  REJECTS(path(R"({"run": "p1", "soft_floor": 1})"), "\"carve.soft_floor\" must be a boolean", "soft_floor type");
}

// ── refusals by mode, and blocks out of place ─────────────────────────────────────────────────────────────────
static void test_refusals() {
  // Unknown keys are still refused: at the root, in each block.
  REJECTS(path(R"({"run": "p1"})", R"(, "carve_settings": {})"), "unknown key \"carve_settings\" in the job",
          "an unknown root key");
  REJECTS(path(R"({"run": "p1", "starts_to_try": 3})"), "unknown key \"starts_to_try\" in carve", "an unknown carve key");
  REJECTS(path(R"({"run": "p1", "min_member_mm": 2})"), "unknown key \"min_member_mm\" in carve",
          "minimum thickness is not a key (his 12-09 ruling)");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1", "step": 3, "file": "a.f64"})"),
          "unknown key \"file\" in input", "an input is never a file path");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"smooth": true})"),
          "unknown key \"smooth\" in finish", "an unknown finish key");
  {
    std::string s = path(R"({"run": "p1"})");
    s.replace(s.find("\"push_smooth_mm\": 8"), 19, "\"min_member_mm\": 2");
    REJECTS(s, "unknown key \"min_member_mm\" in plsm", "no plsm.min_member_mm (minimum thickness removed)");
  }
  // The blocks only in their modes.
  REJECTS(path(R"({"run": "p1"})", kRedoInput), "\"input\" applies to carve_redo and carve_finish only",
          "input on a path");
  REJECTS(path(R"({"run": "p1"})", R"(, "finish": {"tubes": true})"), "\"finish\" applies to carve_finish only",
          "finish on a path");
  REJECTS(job("carve_redo", R"({"run": "r1"})", kRedoInput + R"(, "finish": {})"),
          "\"finish\" applies to carve_finish only", "finish on a redo");
  REJECTS(job("minimize_plastic", R"({"run": "p1"})"), "\"carve\" applies to the carve modes", "carve on an old job");
  REJECTS(job("minimize_plastic", "", kRedoInput), "\"input\" applies to the carve modes", "input on an old job");
  REJECTS(job("analyze", "", R"(, "finish": {})"), "\"finish\" applies to the carve modes", "finish on analyze");
  REJECTS(job("carve_paths", R"({"run": "p1"})"), "\"mode\" must be", "an unknown mode");
  REJECTS(path(""), "a carve_path job takes a \"carve\" block", "no carve block");
  REJECTS(path("[]"), "\"carve\" must be an object", "a carve block that is not an object");
  // Root keys a carve job does not take, each with its reason.
  for (const char* k : {"simp", "draft", "warm_start", "semdot", "lattice", "grading", "flexible", "variant",
                        "orientation_recheck", "ladder", "margin_stop", "fixture_faces", "gravity"})
    REJECTS(path(R"({"run": "p1"})", std::string(", \"") + k + "\": {}"),
            std::string("\"") + k + "\" does not apply to carve_path", k);
  REJECTS(job("carve_redo", R"({"run": "r1"})", kRedoInput + R"(, "lattice": {})"),
          "\"lattice\" does not apply to carve_redo", "lattice on a redo");
  {
    std::string s = path(R"({"run": "p1"})");
    const std::size_t a = s.find("\"loads\""), b = s.find("},\n  \"carve\"");
    s.erase(a, b + 3 - a);
    REJECTS(s, "a carve_path job takes a \"loads\" block", "a carve job without loads");
  }
  REJECTS(job("carve_path", R"({"run": "p1"})", "", R"(, "redesign": "strengthen")"),
          "\"loads.redesign\" does not apply to carve_path", "Strengthen is not a carve key");
  REJECTS(job("carve_path", R"({"run": "p1"})", "", R"(, "generative": true)"),
          "\"loads.generative\" does not apply to carve_path", "the old Generative is not a carve key");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput, R"(, "generative": false)"),
          "\"loads.generative\" does not apply to carve_finish", "loads.generative on a finish");
}

// ── carve_redo ─────────────────────────────────────────────────────────────────────────────────────────────────
static void test_redo() {
  const JobDescription j = PARSES(job("carve_redo", R"({"run": "r1"})", kRedoInput), "a redo parses");
  CHECK(j.carve.present && j.carve.run == "r1" && j.carve.input_run == "p1", "redo: run and input.run");
  CHECK(j.carve.input_start == 0 && j.carve.input_step == 3 && j.carve.input_round == -1,
        "redo: input.start 0 and input.round \"end\" by default");
  const JobDescription k = PARSES(job("carve_redo", R"({"run": "r1", "settle": {"cubes": 0.04, "rounds": 4, "cap": 30},
      "snap_every": 2, "soft_floor": false})",
                                      R"(, "input": {"run": "p1", "start": 0, "step": 2, "round": 12})"),
                                  "a redo with its own settle and spacing");
  CHECK(k.carve.input_round == 12 && k.carve.input_step == 2 && k.carve.settle_stated && k.carve.snap_every == 2,
        "redo: round 12, settle, snap");
  PARSES(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1", "step": 0, "round": "end"})"),
         "round \"end\" spelled");
  REJECTS(job("carve_redo", R"({"run": "r1"})"), "a carve_redo job takes an \"input\" block", "no input");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1"})"), "missing required key \"step\" in input",
          "input.step is required");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"step": 1})"), "missing required key \"run\" in input",
          "input.run is required");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1", "step": -1})"),
          "\"input.step\" must be a whole number", "a negative step");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1", "step": 1, "start": -2})"),
          "\"input.start\" must be a whole number", "a negative start");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1", "step": 1, "round": 0})"),
          "\"input.round\" must be a whole number from 1", "round 0");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "p1", "step": 1, "round": "last"})"),
          "\"input.round\" must be a round (1 and up) or \"end\"", "round \"last\"");
  REJECTS(job("carve_redo", R"({"run": "p1"})", kRedoInput), "\"input.run\" and \"carve.run\" are both",
          "a redo writes a new run");
  REJECTS(job("carve_redo", R"({"run": "r1"})", R"(, "input": {"run": "/tmp/p1", "step": 1})"),
          "\"input.run\" must be 1-64", "input.run is a run id, not a path");
  // Every other carve key is refused on a redo, and says why.
  for (const char* k : {R"("process": "topology_optimization")", R"("role": "final")", R"("starts": 1)",
                        R"("start_seeds": [0])", R"("check_frames": "step_ends")", R"("exact": "pick")",
                        R"("step_end": "settled10")", R"("rungs": [1])", R"("preview_run": "p1")",
                        R"("resolution_fallback": 64)"})
    REJECTS(job("carve_redo", std::string(R"({"run": "r1", )") + k + "}", kRedoInput),
            "does not apply to carve_redo: a redo takes its input run's process", k);
  {
    const JobDescription r = PARSES(job("carve_redo", R"({"run": "r1", "soft_floor": true})", kRedoInput),
                                    "soft_floor true on a redo");
    CHECK(r.carve.soft_floor && r.carve.soft_floor_stated,
          "soft_floor true parses on a redo (the redo takes its run's value: carve_mode_job)");
  }
}

// ── carve_finish ───────────────────────────────────────────────────────────────────────────────────────────────
static void test_finish() {
  const JobDescription j = PARSES(job("carve_finish", R"({"run": "f1"})", kRedoInput), "a finish parses");
  CHECK(!j.carve.keep_as_is && j.carve.grid_resolution == 0 && !j.carve.tubes && j.carve.round_box == "floor" &&
            !j.carve.has_mirror,
        "finish defaults: keep_as_is false, the job's grid, tubes off, round_box floor, no mirror");
  const JobDescription k =
      PARSES(job("carve_finish", R"({"run": "f1"})",
                 kRedoInput + R"(, "finish": {"keep_as_is": false, "grid_resolution": 32, "tubes": true, "round_box": "walls"})"),
             "a finish with its keys");
  CHECK(k.carve.tubes && k.carve.round_box == "walls" && k.carve.grid_resolution == 32, "finish keys as stated");
  PARSES(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"round_box": "off"})"), "round_box off");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"round_box": "edges"})"),
          "\"finish.round_box\" must be \"floor\", \"walls\" or \"off\"", "round_box value");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"tubes": "on"})"),
          "\"finish.tubes\" must be a boolean", "tubes type");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"grid_resolution": 0})"),
          "\"finish.grid_resolution\" must be a whole number from 1 to 512", "grid 0");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"grid_resolution": 513})"),
          "\"finish.grid_resolution\" must be a whole number from 1 to 512", "grid 513");
  for (const char* k : {R"("tubes": false)", R"("round_box": "floor")", R"("grid_resolution": 32)"})
    REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"keep_as_is": true, )" + k + "}"),
            "does not apply with \"finish.keep_as_is\": true", k);
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"mirror": {"plane": "w", "keep": "low"}})"),
          "\"finish.mirror.plane\" must be \"x\", \"y\" or \"z\"", "a mirror plane");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"mirror": {"plane": "x"}})"),
          "missing required key \"keep\" in finish.mirror", "a mirror keeps a half");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"mirror": {"plane": "x", "keep": "left"}})"),
          "\"finish.mirror.keep\" must be \"low\" or \"high\"", "a mirror half");
  REJECTS(job("carve_finish", R"({"run": "f1"})"), "a carve_finish job takes an \"input\" block", "no input");
  for (const char* k : {R"("settle": {"cubes": 0.1, "rounds": 1, "cap": 2})", R"("snap_every": 5)",
                        R"("soft_floor": false)", R"("process": "generative_design")"})
    REJECTS(job("carve_finish", std::string(R"({"run": "f1", )") + k + "}", kRedoInput),
            "does not apply to carve_finish: a finish takes its input run's setup", k);
}

// ── NOT IN THIS BUILD: the key parses (a wrong value is still told as wrong), then the job is refused ──────────
// (carve.soft_floor left this list with stage 7 step 10c: it runs from the job; test_path_values, test_redo and
// test_setup_fingerprint.)
static void test_not_in_this_build() {
  REJECTS(job("carve_path", R"({"run": "p1", "role": "preview", "resolution_fallback": 64})"),
          "\"carve.resolution_fallback\" is not in this build: the preview's grid fallback (stage 7 step 12b)",
          "the preview's grid fallback");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"keep_as_is": true})"),
          "\"finish.keep_as_is\": true is not in this build", "Keep it as it is");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"grid_resolution": 45})"),
          "\"finish.grid_resolution\" other than the job's \"resolution\" (32) is not in this build", "Finish it");
  REJECTS(job("carve_finish", R"({"run": "f1"})", kRedoInput + R"(, "finish": {"mirror": {"plane": "y", "keep": "high"}})"),
          "\"finish.mirror\" is not in this build: Mirror (stage 7 step 13)", "Mirror");
}

// ── old jobs: nothing new is read, and they parse as before ────────────────────────────────────────────────────
static bool carve_untouched(const JobDescription& j) {
  const JobCarve d;
  const JobCarve& c = j.carve;
  return !c.present && c.run.empty() && c.role == d.role && c.process == d.process && c.starts == d.starts &&
         c.start_seeds.empty() && c.step_end.empty() && c.rungs.empty() && c.setup_text.empty() &&
         c.input_run.empty() && c.input_step == d.input_step && c.round_box == d.round_box;
}

static void test_old_jobs() {
  const JobDescription mp = PARSES(job("minimize_plastic", ""), "the sample bracket's own job (minimize_plastic)");
  CHECK(carve_untouched(mp), "an old job's carve keys stay unread");
  CHECK(mp.mode == "minimize_plastic" && mp.resolution == 32 && mp.loads.safety_margin == 1.5 && mp.has_design_box &&
            mp.plsm_push_smooth_mm == 8.0 && mp.output.smooth_factor == 2,
        "the old job's own keys as before");
  const JobDescription demo = PARSES(
      [] {
        std::ifstream in(std::string(DEMO_FIXTURE_DIR) + "/job.json");
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      }(),
      "the demo fixture");
  CHECK(carve_untouched(demo) && demo.mode == "minimize_plastic", "the demo fixture: no carve keys");
  // loads.generative (stage 7 step 10): an old Strengthen job with it still parses; the key is read (and ignored
  // with one log line by the run: to_strengthen.inc). Off Strengthen it is still refused, as before.
  std::string strengthen = job("minimize_plastic", "", "", R"(, "redesign": "strengthen", "generative": true)");
  strengthen.replace(strengthen.find("\"minimize_plastic\": true"), 24, "\"minimize_plastic\": false");
  const JobDescription g = PARSES(strengthen, "an old Strengthen job with loads.generative: true");
  CHECK(g.loads.generative && g.loads.redesign == "strengthen" && carve_untouched(g),
        "loads.generative read on an old job");
  REJECTS(job("minimize_plastic", "", "", R"(, "generative": true)"),
          "\"loads.generative\": true needs \"loads.redesign\": \"strengthen\"", "loads.generative off Strengthen");
  REJECTS(job("minimize_plastic", "", "", R"(, "generative": 1)"), "\"loads.generative\" must be a boolean",
          "loads.generative type");
}

// ── the setup fingerprint (B2) ─────────────────────────────────────────────────────────────────────────────────
static void test_setup_fingerprint() {
  const std::string base = PARSES(path(R"({"run": "p1", "role": "preview"})"), "a preview").carve.setup_text;
  // Left out: resolution, carve.role, the run ids, input, the finish block, the mode (and the carve keys a redo or
  // finish may not state), the model's name (its bytes are in the hash).
  const std::string final_ = PARSES(path(R"({"run": "f9", "preview_run": "p1", "exact": "alongside"})"), "a final")
                                 .carve.setup_text;
  const std::string redo = PARSES(job("carve_redo", R"({"run": "r1"})", kRedoInput), "a redo").carve.setup_text;
  const std::string fin =
      PARSES(job("carve_finish", R"({"run": "f2"})", kRedoInput + R"(, "finish": {"tubes": true})"), "a finish")
          .carve.setup_text;
  std::string res64 = path(R"({"run": "p1", "role": "preview"})");
  res64.replace(res64.find("\"resolution\": 32"), 16, "\"resolution\": 45");
  std::string renamed = path(R"({"run": "p1"})");
  renamed.replace(renamed.find("bracket.stl"), 11, "upload.stl");
  CHECK(base == final_ && base == redo && base == fin, "preview, final, redo and finish share one setup");
  CHECK(PARSES(res64, "45").carve.setup_text == base, "the resolution is left out");
  CHECK(PARSES(renamed, "renamed").carve.setup_text == base, "the model's name is left out (its bytes are hashed)");
  // Covered: loads (the safety margin included), the design box, the keep regions, plsm, the output.
  std::string sm = path(R"({"run": "p1"})");
  sm.replace(sm.find("\"safety_margin\": 1.5"), 20, "\"safety_margin\": 2.0");
  CHECK(PARSES(sm, "margin 2").carve.setup_text != base, "the safety margin is in the setup");
  std::string ms = path(R"({"run": "p1"})");
  ms.replace(ms.find("\"push_smooth_mm\": 8"), 19, "\"push_smooth_mm\": 4");
  CHECK(PARSES(ms, "Fine members").carve.setup_text != base, "plsm.push_smooth_mm (Member size) is in the setup");
  std::string bx = path(R"({"run": "p1"})");
  bx.replace(bx.find("70.0, 70.0]}"), 12, "70.0, 60.0]}");
  CHECK(PARSES(bx, "box").carve.setup_text != base, "the design box is in the setup");
  // Order, spacing and comment keys do not change it.
  std::string spaced = path(R"({"run": "p1"})", R"(, "_comment": "a note")");
  spaced.replace(spaced.find("\"material\": \"PLA\","), 18, "\"material\":    \"PLA\" ,");
  std::string moved = spaced;
  const std::string bake = "\"bake_build_orientation\": \"off\",";
  moved.erase(moved.find(bake), bake.size());
  moved.replace(moved.find("\"output\""), 8, bake + " \"output\"");
  CHECK(PARSES(moved, "reordered").carve.setup_text == base, "key order, spacing and comments do not change it");
  // "output": its per-run file names are out (report, mesh_prefix, mesh_format); the export's smoothing and CAD
  // faces are in (they shape the file each step's full check reads).
  std::string names = path(R"({"run": "p1"})");
  names.replace(names.find("\"report\": \"report.json\""), 23, "\"report\": \"run7.json\"");
  names.replace(names.find("\"mesh_format\": \"stl\""), 20, "\"mesh_format\": \"3mf\"");
  names.replace(names.find("\"mesh_prefix\": \"variant\""), 24, "\"mesh_prefix\": \"p7\"");
  CHECK(PARSES(names, "names").carve.setup_text == base, "output's file names and type are left out");
  std::string sf = path(R"({"run": "p1"})");
  sf.replace(sf.find("\"smooth_factor\": 2"), 18, "\"smooth_factor\": 1");
  CHECK(PARSES(sf, "smooth 1").carve.setup_text != base, "output.smooth_factor is in the setup");

  // job_setup_hash: the setup text, the model's bytes, its face sidecar and the soft floor.
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("test_job_carve_" + std::to_string(::getpid()));
  fs::create_directories(dir);
  auto write = [&](const std::string& name, const std::string& bytes) {
    std::ofstream(dir / name, std::ios::binary) << bytes;
  };
  write("bracket.stl", "solid a\nendsolid a\n");
  write("upload.stl", "solid a\nendsolid a\n");
  const JobDescription a = PARSES(path(R"({"run": "p1"})"), "a");
  const JobDescription b = PARSES(renamed, "b");
  const std::string ha = topopt::job_setup_hash(a, dir.string(), false);
  CHECK(ha.size() == 16 && ha.find_first_not_of("0123456789abcdef") == std::string::npos, "16 hex digits");
  CHECK(topopt::job_setup_hash(a, dir.string(), false) == ha, "the same job, the same hash");
  CHECK(topopt::job_setup_hash(b, dir.string(), false) == ha, "the same model bytes under another name: the same hash");
  CHECK(topopt::job_setup_hash(a, dir.string(), true) != ha, "the soft floor is in the hash");
  CHECK(topopt::job_setup_hash(PARSES(sm, "sm"), dir.string(), false) != ha, "the safety margin is in the hash");

  // The carve part (reviewer's ruling on step 9): carve.process and the EFFECTIVE carve.rungs are in; every other
  // carve key is out, step_end above all (it follows the role: preview10 for a preview, settled10 for a final).
  auto hash = [&](const std::string& text, const char* msg) {
    return topopt::job_setup_hash(PARSES(text, msg), dir.string(), false);
  };
  const std::string hp = hash(path(R"({"run": "p1", "role": "preview"})"), "the preview");
  CHECK(hp == ha, "a preview and a final hash the same (role and step_end left out)");
  CHECK(hash(path(R"({"run": "f1", "preview_run": "p1", "step_end": "settled10"})"), "its final") == hp &&
            hash(path(R"({"run": "p2", "role": "preview", "step_end": "settled10"})"), "a careful preview") == hp,
        "step_end is left out");
  CHECK(hash(path(R"({"run": "f1", "preview_run": "p1", "check_frames": "every_frame", "exact": "alongside"})"),
             "check_frames, exact") == hp,
        "a changed check_frames or exact: the same hash");
  CHECK(hash(path(R"({"run": "f1", "settle": {"cubes": 0.1, "rounds": 3, "cap": 25}, "snap_every": 3})"),
             "settle, snap_every") == hp,
        "a changed settle or snap_every: the same hash");
  const std::string gd = R"("run": "g1", "process": "generative_design")";
  const std::string hg = hash(path("{" + gd + "}"), "GD, 3 starts");
  CHECK(hash(path("{" + gd + R"(, "starts": 5})"), "GD, 5 starts") == hg &&
            hash(path("{" + gd + R"(, "starts": 1, "start_seeds": [7]})"), "GD, seed 7") == hg,
        "a changed starts or start_seeds: the same hash (a final's seeds are their own check)");
  CHECK(hg != hp, "carve.process is in the hash");
  CHECK(hash(path(R"({"run": "p1", "rungs": [1, 0.9, 0.8, 0.7, 0.6, 0.5, 0.45, 0.4, 0.35, 0.3, 0.25, 0.2, 0.15, 0.1,
                                             0.05, 0.04, 0.03, 0.02, 0.01]})"),
             "the default rungs, stated") == hp,
        "absent rungs and the default rungs give the same hash");
  CHECK(hash(path(R"({"run": "p1", "rungs": [1, 0.9]})"), "two rungs") != hp, "other rungs, another hash");
  std::string load = path(R"({"run": "f1", "preview_run": "p1"})");
  load.replace(load.find("-100.0]"), 7, "-120.0]");
  CHECK(hash(load, "a changed load") != hp, "a changed load: another hash");

  // The same pairing through carve_mode_job (to_carve_job.inc), before any solve: each record is the code's own
  // (its engine then stops at once: an empty material library). A final and a redo of a preview, and a finish of
  // that redo, pass the setup check; a changed load is refused in the plain words.
  {
    const std::string runs = (dir / "runs").string();
    int n = 0;
    std::string said;  // release 30: the last refusal's one sentence on screen (carve_words.hpp)
    auto run = [&](const std::string& text, const char* msg) {
      const std::string file = "job" + std::to_string(++n) + ".json";
      write(file, text);
      said.clear();
      try {
        topopt::CarveModeAsk ask;
        ask.runs_dir = runs;
        (void)topopt::carve_mode_job(topopt::load_job_file((dir / file).string()), dir.string(),
                                     topopt::MaterialLibrary{}, topopt::SettingsRules{}, ask);
      } catch (const std::exception& e) {
        said = topopt::carve_screen_sentence(e);
        return std::string(e.what());
      }
      std::fprintf(stderr, "FAIL: %s ran with no material\n", msg);
      return std::string();
    };
    auto record_hash = [&](const std::string& r) {
      std::ifstream in(dir / "runs" / r / "run.json");
      const std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      const std::size_t at = t.find("\"setup_hash\": \"");
      return at == std::string::npos ? std::string("none") : t.substr(at + 15, 16);
    };
    const std::string kSetup = "the setup changed since this preview";
    const std::string kMaterial = "is not in the material library";
    const std::string preview = path(R"({"run": "p1", "role": "preview"})");
    CHECK(run(preview, "the preview").find(kMaterial) != std::string::npos && record_hash("p1") == hp,
          "the preview's record is written with its setup_hash");
    CHECK(said == "The carve stopped early",
          "release 30: a run that made no result says \"The carve stopped early\" on screen (what() keeps the reason)");
    CHECK(run(path(R"({"run": "f1", "preview_run": "p1"})"), "its final").find(kMaterial) != std::string::npos &&
              record_hash("f1") == hp,
          "a preview and its final are accepted (the final runs; its record has the preview's setup_hash)");
    CHECK(run(path(R"({"run": "f2", "preview_run": "p1", "check_frames": "every_frame", "exact": "alongside"})"),
              "check_frames, exact")
                  .find(kMaterial) != std::string::npos,
          "a final with another check_frames and exact is accepted");
    std::string changed = path(R"({"run": "f3", "preview_run": "p1"})");
    changed.replace(changed.find("-100.0]"), 7, "-120.0]");
    const std::string why = run(changed, "a changed load");
    CHECK(why.find(kSetup + ": run p1 was made with setup " + hp) != std::string::npos,
          "a final with a changed load is refused: \"the setup changed since this preview\"");
    CHECK(said == "The setup changed: run again",
          "release 30: on screen it says \"The setup changed: run again\" (the hashes stay in what(), for the log)");
    std::error_code fec;
    CHECK(!fs::exists(dir / "runs" / "f3", fec), "the refused final wrote nothing");
    const std::string redo_in = R"(, "input": {"run": "p1", "step": 1})";
    CHECK(run(job("carve_redo", R"({"run": "r1"})", redo_in), "the redo").find(kSetup) == std::string::npos &&
              record_hash("r1") == hp,
          "the redo of the preview is accepted (its record has the preview's setup_hash)");
    std::string redo_changed = job("carve_redo", R"({"run": "r2"})", redo_in);
    redo_changed.replace(redo_changed.find("\"safety_margin\": 1.5"), 20, "\"safety_margin\": 2.0");
    CHECK(run(redo_changed, "a redo, margin 2").find(kSetup) != std::string::npos &&
              said == "The setup changed: run again",
          "a redo with a changed safety margin is refused: \"the setup changed since this preview\" (on screen: "
          "\"The setup changed: run again\")");
    const std::string rungs2 = path(R"({"run": "p5", "role": "preview", "rungs": [1, 0.9]})");
    (void)run(rungs2, "a 2-step preview");
    CHECK(run(job("carve_redo", R"({"run": "r5"})", R"(, "input": {"run": "p5", "step": 1})"), "its redo")
                  .find(kSetup) == std::string::npos &&
              record_hash("r5") == record_hash("p5") && record_hash("p5") != hp,
          "a redo takes its preview's weight steps into the hash (a 2-step preview)");
    CHECK(run(job("carve_finish", R"({"run": "x1"})", R"(, "input": {"run": "r5", "step": 1})"), "its finish")
                  .find(kSetup) == std::string::npos &&
              record_hash("x1") == record_hash("p5"),
          "a finish of that redo is accepted, the same setup_hash");
    // STAGE 7 STEP 10c FROM THE JOB: a preview with the soft floor on records it ("soft_floor": true) and hashes it
    // (another setup_hash than the same preview off); its redo keeps it (no setup change, the same hash, on in its
    // record). A redo takes its run's soft floor whatever it states (B2; carve_redo_job runs the run's recipe): a stated
    // value that differs is recorded and hashed as the run's, never refused and never run.
    {
      auto record_soft = [&](const std::string& r) {
        std::ifstream in(dir / "runs" / r / "run.json");
        const std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return t.find("\"soft_floor\": true") != std::string::npos   ? std::string("on")
               : t.find("\"soft_floor\": false") != std::string::npos ? std::string("off")
                                                                       : std::string("none");
      };
      CHECK(run(path(R"({"run": "s1", "role": "preview", "soft_floor": true})"), "a soft floor preview")
                    .find(kMaterial) != std::string::npos &&
                record_soft("s1") == "on" && record_hash("s1") != hp && record_soft("p1") == "off",
            "a preview with the soft floor on runs from the job: on in its record, another setup_hash than off");
      CHECK(record_hash("s1") == topopt::job_setup_hash(PARSES(path(R"({"run": "s1", "role": "preview"})"), "s1"),
                                                         dir.string(), true),
            "the record's setup_hash is the hash with the soft floor on");
      const std::string s_in = R"(, "input": {"run": "s1", "step": 1})";
      CHECK(run(job("carve_redo", R"({"run": "s2"})", s_in), "its redo").find(kSetup) == std::string::npos &&
                record_soft("s2") == "on" && record_hash("s2") == record_hash("s1"),
            "its redo keeps the run's soft floor (on in its record, the same setup_hash)");
      CHECK(run(job("carve_redo", R"({"run": "s3", "soft_floor": true})", s_in), "its redo, on stated")
                    .find(kSetup) == std::string::npos &&
                record_soft("s3") == "on",
            "a redo that states the run's own soft floor is accepted");
      CHECK(run(job("carve_redo", R"({"run": "s4", "soft_floor": false})", s_in), "its redo, off stated")
                    .find(kSetup) == std::string::npos &&
                record_soft("s4") == "on" && record_hash("s4") == record_hash("s1"),
            "a redo stating the soft floor off over a run made with it: the run's (on in its record, the run's "
            "setup_hash)");
      CHECK(run(job("carve_redo", R"({"run": "s5", "soft_floor": true})", redo_in), "a redo of p1, on stated")
                    .find(kSetup) == std::string::npos &&
                record_soft("s5") == "off" && record_hash("s5") == hp,
            "a redo stating the soft floor on over a run made without it: the run's (off in its record, the run's "
            "setup_hash)");
    }
    // Release 30: carrying on a stopped run whose setup changed is refused in the same words. p1's record is made to
    // read as a stopped run ("running", with a step end kept in start0 to carry on from), and the job changes a load.
    {
      const fs::path rec = dir / "runs" / "p1" / "run.json";
      std::ifstream in(rec);
      std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      in.close();
      const std::size_t at = t.rfind("\"state\": \"failed\"");
      if (at != std::string::npos) t.replace(at, 17, "\"state\": \"running\"");
      std::ofstream(rec) << t;
      std::error_code sec;
      fs::create_directories(dir / "runs" / "p1" / "start0", sec);
      std::ofstream(dir / "runs" / "p1" / "start0" / "resume.json") << "{}\n";
      CHECK(topopt::carve_run_state(runs, "p1") == "stopped", "p1 reads as a stopped run");
      std::string carry = path(R"({"run": "p1", "role": "preview"})");
      carry.replace(carry.find("-100.0]"), 7, "-120.0]");
      write("carry.json", carry);
      std::string carried;
      said.clear();
      try {
        topopt::CarveModeAsk ask;
        ask.runs_dir = runs;
        ask.resume = true;
        (void)topopt::carve_mode_job(topopt::load_job_file((dir / "carry.json").string()), dir.string(),
                                     topopt::MaterialLibrary{}, topopt::SettingsRules{}, ask);
      } catch (const std::exception& e) {
        said = topopt::carve_screen_sentence(e);
        carried = e.what();
      }
      CHECK(carried.find("carry on: run p1 was made with setup " + hp) != std::string::npos,
            "carrying on with a changed load is refused (the hashes stay in what(), for the log)");
      CHECK(said == "The setup changed: run again",
            "release 30: on screen it says \"The setup changed: run again\" (it said the engineer's text before)");
    }
  }
  write("bracket.stl.faces", "{}");
  const std::string hf = topopt::job_setup_hash(a, dir.string(), false);
  CHECK(hf != ha, "the face sidecar is in the hash");
  write("bracket.stl", "solid b\nendsolid b\n");
  CHECK(topopt::job_setup_hash(a, dir.string(), false) != hf, "other model bytes, another hash");
  bool threw = false;
  try {
    (void)topopt::job_setup_hash(a, (dir / "nowhere").string(), false);
  } catch (const JobError&) {
    threw = true;
  }
  CHECK(threw, "no model, no fingerprint (refused)");
  std::error_code ec;
  fs::remove_all(dir, ec);
}

// ── ★ THE CAREFUL STEP'S RULE (to_carve.inc carve_step_end; the careful-settle study of 12-12/13) ──
// settled10 on plastic moves with the calm surface off: the per-round rule as written, the skin's slope held by
// rescaling (a re-fit only as the backstop, 10c's rule on its two moves), the gentle asymptotes (4) when the job
// sends 0, a job's own asymptotes kept. The calm surface on, remove only, the preview (net10): as before.
static void test_careful_step_rule() {
  if (std::getenv("TOPOPT_CALM") != nullptr) {
    std::printf("SKIP test_careful_step_rule: TOPOPT_CALM is set in this environment\n");
    return;
  }
  topopt::CarveOptions c;
  c.step_end = topopt::CarveStepEnd::Settled10;
  c.settle_cubes = 0.023717;
  c.settle_rounds = 10;
  c.settle_cap = 300;
  auto rule = [&](const topopt::CarveOptions& opt, topopt::MinimizePlasticOptions o) {
    std::string json;
    topopt::carve_step_end(opt, 2.2, o, json);
    return o;
  };
  topopt::MinimizePlasticOptions base;
  base.plsm.refit_every = 5;
  base.plsm.mma_asymptote_boxes = 0.0;
  const topopt::MinimizePlasticOptions off = rule(c, base);
  CHECK(off.plsm.settle_span == 1 && off.plsm.settle_rounds == 10 && off.plsm.settle_cubes == 0.023717 &&
            off.plsm.max_iterations == 300,
        "calm off: the per-round rule as written (10 rounds under the line, at most 300)");
  CHECK(off.plsm.careful_rescale && off.plsm.careful_spread == 1.5 && off.plsm.settle_skip_refit &&
            off.plsm.refit_every == 5,
        "calm off: the slope held by rescaling, a re-fit only as the backstop (1.5 x the fit's spread), 10c's rule");
  CHECK(off.plsm.mma_asymptote_boxes == 4.0, "calm off: the job's far asymptotes (0) become 4 move boxes");
  CHECK(off.plsm.mma_asymptote_floor == 0.02 && base.plsm.mma_asymptote_floor == 0.5,
        "calm off: MMA may pull a flipping knot's asymptotes as near as 0.02 move boxes (0.5 as merged)");
  topopt::MinimizePlasticOptions b2 = base;
  b2.plsm.mma_asymptote_boxes = 2.0;
  CHECK(rule(c, b2).plsm.mma_asymptote_boxes == 2.0, "calm off: a job's own asymptotes are kept");
  topopt::MinimizePlasticOptions on = base;
  on.plsm.calm_weight = 1.0;
  const topopt::MinimizePlasticOptions oon = rule(c, on);
  CHECK(oon.plsm.settle_span == 1 && oon.plsm.settle_rounds == 10 && oon.plsm.mma_asymptote_boxes == 0.0 &&
            !oon.plsm.careful_rescale && !oon.plsm.settle_skip_refit && oon.plsm.mma_asymptote_floor == 0.5,
        "calm on: the per-round rule, the job's asymptotes, no rescale (as merged)");
  topopt::CarveOptions ro = c;
  ro.remove_only = true;
  const topopt::MinimizePlasticOptions oro = rule(ro, base);
  CHECK(oro.plsm.settle_span == 1 && oro.plsm.settle_rounds == 10 && oro.plsm.mma_asymptote_boxes == 0.0 &&
            !oro.plsm.careful_rescale && !oro.plsm.settle_skip_refit && oro.plsm.mma_asymptote_floor == 0.5,
        "remove only (Generative Design) with settled10: the per-round rule, as before");
  topopt::CarveOptions pv = c;
  pv.step_end = topopt::CarveStepEnd::Net10;
  const topopt::MinimizePlasticOptions opv = rule(pv, base);
  CHECK(opv.plsm.settle_span == 10 && opv.plsm.settle_rounds == 1 && opv.plsm.settle_cubes == 0.023717 * 10.0 &&
            opv.plsm.mma_asymptote_boxes == 0.0 && !opv.plsm.careful_rescale && !opv.plsm.settle_skip_refit &&
            opv.plsm.mma_asymptote_floor == 0.5,
        "the preview (net10): 10 x the line over 10 rounds, once, the job's asymptotes, the re-fit, as before");
}

int main() {
  test_path_defaults();
  test_path_values();
  test_refusals();
  test_redo();
  test_finish();
  test_not_in_this_build();
  test_old_jobs();
  test_setup_fingerprint();
  test_careful_step_rule();
  if (g_failures == 0) {
    std::printf("job schema, the carve's keys (stage 7 step 9): all %d checks passed\n", g_checks);
    return 0;
  }
  std::fprintf(stderr, "job schema, the carve's keys (stage 7 step 9): %d of %d checks FAILED\n", g_failures, g_checks);
  return 1;
}
