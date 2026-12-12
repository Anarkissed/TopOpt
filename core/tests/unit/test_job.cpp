// M6.2 job-file schema test (`topopt-cli run job.json`).
//
// The committed demo fixture core/tests/fixtures/demo/job.json DEFINES the CLI
// job schema (its _comment; DECISIONS.md 2026-07-09): the parser must implement
// exactly its keys and reject unknown keys or missing required ones with a
// diagnostic, with the same strictness as the materials loader. Keys beginning
// with '_' are maintainer comments and are ignored at every object level (the
// fixture itself carries _comment / _fixture_note / _gravity_note /
// _output_note).
//
// parse_job / load_job_file are pure C++/std (no OCCT, no Eigen, no lib3mf), so
// this test builds and runs in every configuration. Running the job (run_job)
// is the OCCT+Eigen-gated integration test in tests/validation/test_cli.cpp.
// No third-party test framework (ARCHITECTURE §4): the self-contained CHECK
// harness the other tests use.

#include "topopt/job.hpp"
#include "topopt/lattice.hpp"
#include "topopt/plsm.hpp"  // PlsmOptions: the level-set keys' defaults (stage 7 step 1)

#include <cmath>
#include <cstdio>
#include <string>

using topopt::JobClearance;
using topopt::JobDescription;
using topopt::JobError;
using topopt::job_include_region;
using topopt::JobLatticeRegion;
using topopt::LatticeTopologyChoice;
using topopt::resolve_lattice_topology;
using topopt::load_job_file;
using topopt::parse_job;
using topopt::PlsmOptions;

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

// Expect parse_job(text) to throw JobError.
static void check_rejects(const std::string& text, const char* msg) {
  bool threw = false;
  try {
    parse_job(text);
  } catch (const JobError&) {
    threw = true;
  }
  CHECK(threw, msg);
}

// A minimal valid job document. Each rejection test below is a single
// mutation of this baseline, so the failure is attributable to that mutation.
static std::string valid_job() {
  return R"({
  "model": "part.step",
  "material": "PLA",
  "mode": "minimize_plastic",
  "resolution": 48,
  "fixture_faces": [ { "kind": "cylindrical", "radius_mm": 2.5 } ],
  "gravity": { "direction": [0.0, 0.0, -1.0], "magnitude_mm_s2": 9810.0 },
  "ladder": [0.7, 0.5, 0.3],
  "margin_stop": 1.5,
  "simp": { "max_iterations": 30 },
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" }
})";
}

// Replace the first occurrence of `from` in valid_job() with `to`. The needle
// must exist — a typo in a test mutation should fail loudly, not silently
// test the unmodified baseline.
static std::string mutate(const std::string& from, const std::string& to) {
  std::string s = valid_job();
  const std::string::size_type at = s.find(from);
  if (at == std::string::npos) {
    std::fprintf(stderr, "test bug: mutation needle not found: %s\n",
                 from.c_str());
    ++g_failures;
    return s;
  }
  return s.replace(at, from.size(), to);
}

// --- The baseline parses and every field lands where it should --------------
static void test_valid_baseline() {
  const JobDescription j = parse_job(valid_job());
  CHECK(j.model == "part.step", "baseline: model");
  CHECK(j.material == "PLA", "baseline: material");
  CHECK(j.mode == "minimize_plastic", "baseline: mode");
  CHECK(j.resolution == 48, "baseline: resolution");
  CHECK(j.fixture_faces.size() == 1, "baseline: one fixture-face selector");
  CHECK(j.fixture_faces[0].kind == "cylindrical", "baseline: selector kind");
  CHECK(j.fixture_faces[0].radius_mm == 2.5, "baseline: selector radius");
  CHECK(j.gravity.direction.x == 0.0 && j.gravity.direction.y == 0.0 &&
            j.gravity.direction.z == -1.0,
        "baseline: gravity direction");
  CHECK(j.gravity.magnitude_mm_s2 == 9810.0, "baseline: gravity magnitude");
  CHECK(j.ladder.size() == 3 && j.ladder[0] == 0.7 && j.ladder[1] == 0.5 &&
            j.ladder[2] == 0.3,
        "baseline: ladder");
  CHECK(j.margin_stop == 1.5, "baseline: margin_stop");
  CHECK(j.simp_max_iterations == 30, "baseline: simp.max_iterations");
  CHECK(j.output.report == "report.json", "baseline: output.report");
  CHECK(j.output.mesh_format == "3mf", "baseline: output.mesh_format");
  CHECK(j.output.mesh_prefix == "variant", "baseline: output.mesh_prefix");
}

// --- The committed demo fixture parses and matches its on-disk values -------
// (fixture values per core/tests/fixtures/demo/job.json; the fixture is
// consumed, never modified — DECISIONS.md 2026-07-03.)
static void test_demo_fixture() {
  const JobDescription j =
      load_job_file(std::string(DEMO_FIXTURE_DIR) + "/job.json");
  CHECK(j.model == "l-bracket.step", "demo: model is l-bracket.step");
  CHECK(j.material == "PLA", "demo: material is PLA");
  CHECK(j.mode == "minimize_plastic", "demo: mode");
  CHECK(j.resolution == 48, "demo: resolution 48");
  CHECK(j.fixture_faces.size() == 1, "demo: one selector");
  CHECK(j.fixture_faces.size() == 1 &&
            j.fixture_faces[0].kind == "cylindrical" &&
            j.fixture_faces[0].radius_mm == 2.5,
        "demo: cylindrical r=2.5 selector");
  CHECK(j.gravity.direction.x == 0.0 && j.gravity.direction.y == 0.0 &&
            j.gravity.direction.z == -1.0,
        "demo: gravity pulls -Z");
  CHECK(j.gravity.magnitude_mm_s2 == 9810.0, "demo: gravity 9810 mm/s^2");
  CHECK(j.ladder.size() == 3 && j.ladder[0] == 0.7 && j.ladder[1] == 0.5 &&
            j.ladder[2] == 0.3,
        "demo: ladder [0.7, 0.5, 0.3]");
  CHECK(j.margin_stop == 1.5, "demo: margin_stop 1.5");
  CHECK(j.simp_max_iterations == 30, "demo: simp.max_iterations 30");
  CHECK(j.output.report == "report.json" && j.output.mesh_format == "3mf" &&
            j.output.mesh_prefix == "variant",
        "demo: output block");
}

// --- Underscore-prefixed keys are comments, ignored at every level ----------
static void test_underscore_comments() {
  std::string s = mutate("\"model\"", "\"_note\": \"top-level comment\", \"model\"");
  s.replace(s.find("\"kind\""), 6, "\"_why\": \"selector comment\", \"kind\"");
  const JobDescription j = parse_job(s);
  CHECK(j.model == "part.step", "underscore keys ignored, real keys parsed");
}

// --- Unknown keys rejected (schema strictness, per the fixture _comment) ----
static void test_unknown_keys() {
  check_rejects(mutate("\"model\"", "\"extra\": 1, \"model\""),
                "unknown top-level key rejected");
  check_rejects(mutate("\"kind\"", "\"depth\": 2, \"kind\""),
                "unknown selector key rejected");
  check_rejects(mutate("\"direction\"", "\"units\": \"si\", \"direction\""),
                "unknown gravity key rejected");
  check_rejects(mutate("\"max_iterations\"", "\"penalty\": 3, \"max_iterations\""),
                "unknown simp key rejected");
  check_rejects(mutate("\"report\"", "\"gcode\": \"a.gcode\", \"report\""),
                "unknown output key rejected");
}

// --- Missing required keys rejected ------------------------------------------
static void test_missing_required() {
  check_rejects(mutate("\"model\": \"part.step\",", ""), "missing model rejected");
  check_rejects(mutate("\"material\": \"PLA\",", ""), "missing material rejected");
  check_rejects(mutate("\"mode\": \"minimize_plastic\",", ""),
                "missing mode rejected");
  check_rejects(mutate("\"resolution\": 48,", ""), "missing resolution rejected");
  check_rejects(
      mutate("\"fixture_faces\": [ { \"kind\": \"cylindrical\", \"radius_mm\": 2.5 } ],",
             ""),
      "missing fixture_faces rejected");
  check_rejects(
      mutate("\"gravity\": { \"direction\": [0.0, 0.0, -1.0], \"magnitude_mm_s2\": 9810.0 },",
             ""),
      "missing gravity rejected");
  check_rejects(mutate("\"ladder\": [0.7, 0.5, 0.3],", ""),
                "missing ladder rejected");
  check_rejects(mutate("\"margin_stop\": 1.5,", ""), "missing margin_stop rejected");
  check_rejects(
      mutate("\"output\": { \"report\": \"report.json\", \"mesh_format\": \"3mf\", \"mesh_prefix\": \"variant\" }",
             "\"output\": { \"mesh_format\": \"3mf\", \"mesh_prefix\": \"variant\" }"),
      "missing output.report rejected");
  check_rejects(mutate("\"radius_mm\": 2.5", "\"_x\": 0"),
                "selector missing radius_mm rejected");
  check_rejects(mutate("\"magnitude_mm_s2\": 9810.0", "\"_x\": 0"),
                "gravity missing magnitude rejected");

  // simp is OPTIONAL (defaults apply when absent) — removing it still parses.
  const JobDescription j =
      parse_job(mutate("\"simp\": { \"max_iterations\": 30 },", ""));
  CHECK(j.simp_max_iterations == 0, "absent simp block -> 0 (driver default)");
  // ... and an empty simp block is also fine.
  const JobDescription j2 =
      parse_job(mutate("{ \"max_iterations\": 30 }", "{ }"));
  CHECK(j2.simp_max_iterations == 0, "empty simp block -> 0 (driver default)");
}

// --- Type and value rules -----------------------------------------------------
static void test_types_and_values() {
  check_rejects(mutate("\"part.step\"", "42"), "non-string model rejected");
  check_rejects(mutate("\"part.step\"", "\"\""), "empty model rejected");
  check_rejects(mutate("\"PLA\"", "\"\""), "empty material rejected");
  check_rejects(mutate("\"minimize_plastic\"", "\"maximize_plastic\""),
                "unsupported mode rejected");
  check_rejects(mutate("\"resolution\": 48", "\"resolution\": 48.5"),
                "non-integral resolution rejected");
  check_rejects(mutate("\"resolution\": 48", "\"resolution\": 0"),
                "resolution < 1 rejected");
  check_rejects(mutate("\"resolution\": 48", "\"resolution\": \"48\""),
                "string resolution rejected");

  check_rejects(mutate("[ { \"kind\": \"cylindrical\", \"radius_mm\": 2.5 } ]", "[ ]"),
                "empty fixture_faces rejected");
  check_rejects(mutate("[ { \"kind\": \"cylindrical\", \"radius_mm\": 2.5 } ]",
                       "{ \"kind\": \"cylindrical\", \"radius_mm\": 2.5 }"),
                "non-array fixture_faces rejected");
  check_rejects(mutate("\"cylindrical\"", "\"planar\""),
                "unsupported selector kind rejected");
  check_rejects(mutate("\"radius_mm\": 2.5", "\"radius_mm\": 0.0"),
                "non-positive selector radius rejected");
  check_rejects(mutate("\"radius_mm\": 2.5", "\"radius_mm\": \"2.5\""),
                "string selector radius rejected");

  check_rejects(mutate("[0.0, 0.0, -1.0]", "[0.0, 0.0]"),
                "2-component gravity direction rejected");
  check_rejects(mutate("[0.0, 0.0, -1.0]", "[0.0, 0.0, 0.0]"),
                "zero gravity direction rejected");
  check_rejects(mutate("[0.0, 0.0, -1.0]", "[0.0, 0.0, \"down\"]"),
                "non-numeric gravity direction rejected");
  check_rejects(mutate("\"magnitude_mm_s2\": 9810.0", "\"magnitude_mm_s2\": 0.0"),
                "non-positive gravity magnitude rejected");

  check_rejects(mutate("[0.7, 0.5, 0.3]", "[]"), "empty ladder rejected");
  check_rejects(mutate("[0.7, 0.5, 0.3]", "[0.7, 0.5, 1.3]"),
                "ladder entry > 1 rejected");
  check_rejects(mutate("[0.7, 0.5, 0.3]", "[0.7, 0.5, 0.0]"),
                "ladder entry <= 0 rejected");
  check_rejects(mutate("[0.7, 0.5, 0.3]", "[0.3, 0.5, 0.7]"),
                "ascending ladder rejected");
  check_rejects(mutate("[0.7, 0.5, 0.3]", "[0.7, 0.7, 0.3]"),
                "non-strictly-descending ladder rejected");

  check_rejects(mutate("\"margin_stop\": 1.5", "\"margin_stop\": -1.0"),
                "negative margin_stop rejected");
  check_rejects(mutate("\"margin_stop\": 1.5", "\"margin_stop\": \"1.5\""),
                "string margin_stop rejected");
  // margin_stop 0 disables the stop (pipeline.hpp) and is valid.
  CHECK(parse_job(mutate("\"margin_stop\": 1.5", "\"margin_stop\": 0.0"))
                .margin_stop == 0.0,
        "margin_stop 0 accepted (stop disabled)");

  check_rejects(mutate("\"max_iterations\": 30", "\"max_iterations\": 0"),
                "simp.max_iterations < 1 rejected");
  check_rejects(mutate("\"max_iterations\": 30", "\"max_iterations\": 30.5"),
                "non-integral simp.max_iterations rejected");

  check_rejects(mutate("\"3mf\"", "\"obj\""), "unsupported mesh_format rejected");
  check_rejects(mutate("\"report.json\"", "\"\""), "empty output.report rejected");
  check_rejects(mutate("\"variant\"", "\"\""), "empty mesh_prefix rejected");
  // "stl" is the secondary format (ARCHITECTURE §4) and is valid.
  CHECK(parse_job(mutate("\"3mf\"", "\"stl\"")).output.mesh_format == "stl",
        "mesh_format stl accepted");
}

// --- Malformed documents ------------------------------------------------------
static void test_malformed() {
  check_rejects("", "empty document rejected");
  check_rejects("[1, 2]", "non-object top level rejected");
  check_rejects(valid_job() + "junk", "trailing characters rejected");
  check_rejects(mutate("\"margin_stop\": 1.5,", "\"margin_stop\": 1.5"),
                "missing comma rejected");

  // A number a double cannot hold is the parser's JobError, not a crash
  // (std::stod's out_of_range used to escape; the reviewer's ruling (3),
  // 2026-12-09). Anything other than JobError is caught here and counted, so a
  // regression fails this check instead of terminating the test.
  for (const char* huge : {"1e999", "-1e999"}) {
    bool job_error = false;
    bool other = false;
    std::string why;
    try {
      (void)parse_job(mutate("\"margin_stop\": 1.5", std::string("\"margin_stop\": ") + huge));
    } catch (const JobError& e) {
      job_error = true;
      why = e.what();
    } catch (...) {
      other = true;
    }
    CHECK(job_error && !other, "an out-of-range number is a JobError, not a crash");
    CHECK(why.find("parse error at offset") != std::string::npos &&
              why.find("out of range") != std::string::npos &&
              why.find(huge) != std::string::npos,
          "the out-of-range JobError names the offset and the number");
  }

  bool threw = false;
  try {
    load_job_file(std::string(DEMO_FIXTURE_DIR) + "/does_not_exist_98765.json");
  } catch (const JobError&) {
    threw = true;
  }
  CHECK(threw, "load_job_file on a missing file throws JobError");
}

// --- Loadcase "clearances" block (handoff 100) ------------------------------
// A loads job may carry "Keep clear" regions; each is a raw face id + kind
// ("bolt"/"face") + optional editable mm distances. The self-weight keys are
// dropped (loadcase mode). Proves the block parses, populates job.loads.clearances,
// and rejects a bad kind / negative distance / non-integer face id.
static void test_clearances() {
  const std::string base = R"({
  "model": "part.step",
  "material": "PLA",
  "mode": "minimize_plastic",
  "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": {
    "anchor_face_ids": [8, 9],
    "groups": [ { "face_ids": [0], "force": [0, 0, -50] } ],
    "clearances": [
      { "face_id": 8, "kind": "bolt", "concentric_margin_mm": 2.5, "axial_clearance_mm": 5.0 },
      { "face_id": 3, "kind": "face", "slab_depth_mm": 4.0 },
      { "face_id": 9, "kind": "bolt" }
    ]
  }
})";
  const JobDescription j = parse_job(base);
  CHECK(j.loads.present, "clearances: loads block present");
  CHECK(j.loads.clearances.size() == 3, "clearances: 3 entries parsed");
  CHECK(j.loads.clearances[0].face_id == 8 && j.loads.clearances[0].kind == "bolt",
        "clearances: bolt face id + kind");
  CHECK(j.loads.clearances[0].concentric_margin_mm == 2.5 &&
            j.loads.clearances[0].axial_clearance_mm == 5.0,
        "clearances: bolt distances");
  CHECK(j.loads.clearances[1].kind == "face" &&
            j.loads.clearances[1].slab_depth_mm == 4.0,
        "clearances: face slab depth");
  CHECK(j.loads.clearances[2].concentric_margin_mm == 0.0,
        "clearances: omitted distance defaults to 0 (run_job fills the suggestion)");

  auto with_clearance = [&](const std::string& entry) {
    std::string s = base;
    const std::string needle = "\"clearances\": [";
    const auto at = s.find(needle);
    return s.replace(at + needle.size(), 0, entry + ",");
  };
  check_rejects(with_clearance(R"({ "face_id": 8, "kind": "slot" })"),
                "clearances: unknown kind rejected");
  check_rejects(with_clearance(R"({ "face_id": -1, "kind": "bolt" })"),
                "clearances: negative face id rejected");
  check_rejects(with_clearance(R"({ "face_id": 8, "kind": "face", "slab_depth_mm": -1 })"),
                "clearances: negative slab depth rejected");
  check_rejects(with_clearance(R"({ "face_id": 8, "kind": "bolt", "bogus": 1 })"),
                "clearances: unknown key rejected");
  check_rejects(with_clearance(R"({ "kind": "bolt" })"),
                "clearances: missing face_id AND geometry rejected");
}

// --- MANUAL (user-placed) clearance geometry (handoff group-editing) --------
// A hand-placed primitive has no B-rep face, so it carries its geometry inline
// under "geometry" instead of a "face_id". Proves the manual geometry parses for
// both kinds, that a clearance must carry EXACTLY ONE of face_id/geometry (the
// XOR rule), and — BAR B1 — that a manual entry and an auto entry of the same
// kind agree on the shared fields (kind + distances), differing ONLY in the
// geometry SOURCE (face_id vs geometry).
static void test_clearances_manual() {
  const std::string base = R"({
  "model": "part.step",
  "material": "PLA",
  "mode": "minimize_plastic",
  "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": {
    "anchor_face_ids": [8],
    "groups": [ { "face_ids": [0], "force": [0, 0, -50] } ],
    "clearances": [
      { "kind": "bolt", "concentric_margin_mm": 2.5, "axial_clearance_mm": 5.0,
        "geometry": { "axis_point": [8, 8, 8], "axis_dir": [0, 0, 1],
                      "radius_mm": 2.0, "half_length_mm": 4.0 } },
      { "kind": "face", "slab_depth_mm": 3.0,
        "geometry": { "origin": [12, 6, 6], "normal": [1, 0, 0],
                      "half_u_mm": 2.0, "half_w_mm": 2.0 } },
      { "face_id": 8, "kind": "bolt", "concentric_margin_mm": 2.5, "axial_clearance_mm": 5.0 }
    ]
  }
})";
  const JobDescription j = parse_job(base);
  CHECK(j.loads.clearances.size() == 3, "manual: 3 entries parsed");

  const JobClearance& mb = j.loads.clearances[0];
  CHECK(mb.manual && mb.face_id == -1, "manual bolt: manual=true, no face id");
  CHECK(mb.kind == "bolt", "manual bolt: kind carried");
  CHECK(mb.axis_point.x == 8.0 && mb.axis_point.z == 8.0 &&
            mb.axis_dir.z == 1.0 && mb.radius_mm == 2.0 &&
            mb.half_length_mm == 4.0,
        "manual bolt: geometry fields round-trip");
  CHECK(mb.concentric_margin_mm == 2.5 && mb.axial_clearance_mm == 5.0,
        "manual bolt: distances carried the same as an auto bolt");

  const JobClearance& mf = j.loads.clearances[1];
  CHECK(mf.manual && mf.kind == "face", "manual face: manual=true, kind carried");
  CHECK(mf.origin.x == 12.0 && mf.normal.x == 1.0 && mf.half_u_mm == 2.0 &&
            mf.half_w_mm == 2.0,
        "manual face: geometry fields round-trip");
  CHECK(mf.slab_depth_mm == 3.0, "manual face: slab depth carried");

  // BAR B1 — field equivalence: the manual bolt (entry 0) and the auto bolt
  // (entry 2) live in the SAME clearances array and agree on EVERY shared field;
  // the only difference is the geometry source.
  const JobClearance& ab = j.loads.clearances[2];
  CHECK(!ab.manual && ab.face_id == 8, "auto bolt: face-id sourced");
  CHECK(ab.kind == mb.kind &&
            ab.concentric_margin_mm == mb.concentric_margin_mm &&
            ab.axial_clearance_mm == mb.axial_clearance_mm,
        "B1: manual and auto bolt share kind + distances (only source differs)");

  auto with_clearance = [&](const std::string& entry) {
    std::string s = base;
    const std::string needle = "\"clearances\": [";
    const auto at = s.find(needle);
    return s.replace(at + needle.size(), 0, entry + ",");
  };
  // XOR rule: both face_id AND geometry → rejected.
  check_rejects(
      with_clearance(
          R"({ "kind": "bolt", "face_id": 8, "geometry": { "axis_point": [0,0,0], "axis_dir": [0,0,1], "radius_mm": 1, "half_length_mm": 1 } })"),
      "manual: both face_id and geometry rejected (XOR)");
  // A bolt geometry missing a required sub-key → rejected.
  check_rejects(
      with_clearance(
          R"({ "kind": "bolt", "geometry": { "axis_point": [0,0,0], "axis_dir": [0,0,1], "radius_mm": 1 } })"),
      "manual: bolt geometry missing half_length_mm rejected");
  // A face geometry with a bolt sub-key → unknown key rejected (kind-scoped).
  check_rejects(
      with_clearance(
          R"({ "kind": "face", "geometry": { "origin": [0,0,0], "normal": [1,0,0], "half_u_mm": 1, "half_w_mm": 1, "radius_mm": 2 } })"),
      "manual: face geometry with a bolt key rejected");
  // Negative manual radius → rejected.
  check_rejects(
      with_clearance(
          R"({ "kind": "bolt", "geometry": { "axis_point": [0,0,0], "axis_dir": [0,0,1], "radius_mm": -1, "half_length_mm": 1 } })"),
      "manual: negative radius_mm rejected");
}

// TO rebuild stage 1 (For #362): loads.pad_mm, the Manual pad in mm. Absent or
// negative = the automatic pad; > 0 = the typed depth. RED controls: zero and a
// non-number are refused, so the reader is really reading the key.
static void test_pad_mm() {
  const std::string head = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": { "anchor_face_ids": [8], "groups": [ { "face_ids": [0], "force": [0,0,-50] } ])";
  const JobDescription absent = parse_job(head + " } }");
  CHECK(absent.loads.pad_mm < 0.0, "pad_mm: absent = automatic (negative)");
  const JobDescription typed = parse_job(head + ", \"pad_mm\": 2.5 } }");
  CHECK(typed.loads.pad_mm == 2.5, "pad_mm: a typed 2.5 mm is read");
  const JobDescription neg = parse_job(head + ", \"pad_mm\": -1 } }");
  CHECK(neg.loads.pad_mm < 0.0, "pad_mm: negative = automatic");
  check_rejects(head + ", \"pad_mm\": 0 } }", "pad_mm: zero refused");
  check_rejects(head + ", \"pad_mm\": 2000 } }", "pad_mm: over 1000 mm refused");
  check_rejects(head + ", \"pad_mm\": \"auto\" } }", "pad_mm: a string refused");
}

// Release 29 (For #362; docs/design/to-rebuild/stages/stage-5-load-point.md, "Spec
// for #362"): loads.groups[i].point_offset_mm, a load at a point, also in a
// scenario's groups. Absent = the group's defaults (today's job); given = exactly
// the three numbers; [0, 0, 0] = given, zero. Not an array of 3, or a non-number in
// it, is refused naming the group: "loads.groups[i].point_offset_mm: give three
// numbers in mm" (a scenario's: "loads.scenarios[k].groups[i]..."). JSON has no
// NaN, so a NaN in the file is refused by the reader before the key is read.
static std::string refusal_of(const std::string& text) {
  try {
    parse_job(text);
  } catch (const JobError& e) {
    return e.what();
  }
  return "";
}

static void test_point_offset_mm() {
  const std::string head = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": { "anchor_face_ids": [8],
    "groups": [ { "face_ids": [0], "force": [0,0,-50] }, { "face_ids": [1], "force": [0,0,-50])";
  // `second` goes inside the second group, after its force.
  auto job_with = [&](const std::string& second) { return head + second + " } ] } }"; };

  // Absent: both groups keep their defaults.
  const JobDescription absent = parse_job(job_with(""));
  CHECK(absent.loads.groups.size() == 2, "point_offset_mm: absent, two groups parsed");
  bool defaults = true;
  for (const auto& g : absent.loads.groups)
    defaults = defaults && !g.has_point_offset && g.point_offset.x == 0.0 &&
               g.point_offset.y == 0.0 && g.point_offset.z == 0.0 &&
               !std::signbit(g.point_offset.x) && !std::signbit(g.point_offset.y) &&
               !std::signbit(g.point_offset.z);
  CHECK(defaults, "point_offset_mm: absent leaves has_point_offset false and [0,0,0]");

  // Given: read exactly, on its own group only.
  const JobDescription given =
      parse_job(job_with(", \"point_offset_mm\": [12.5, -3, 0.25]"));
  CHECK(!given.loads.groups[0].has_point_offset,
        "point_offset_mm: the group without it keeps its default");
  CHECK(given.loads.groups[1].has_point_offset, "point_offset_mm: given is flagged");
  CHECK(given.loads.groups[1].point_offset.x == 12.5 &&
            given.loads.groups[1].point_offset.y == -3.0 &&
            given.loads.groups[1].point_offset.z == 0.25,
        "point_offset_mm: the three numbers are read exactly");
  CHECK(given.loads.groups[1].force.z == -50.0, "point_offset_mm: the force is unchanged");

  // [0, 0, 0]: given, and zero.
  const JobDescription zero = parse_job(job_with(", \"point_offset_mm\": [0, 0, 0]"));
  CHECK(zero.loads.groups[1].has_point_offset &&
            zero.loads.groups[1].point_offset.x == 0.0 &&
            zero.loads.groups[1].point_offset.y == 0.0 &&
            zero.loads.groups[1].point_offset.z == 0.0,
        "point_offset_mm: [0,0,0] is given, and zero");

  // Refused, naming the group (the second: index 1), word for word.
  const std::string says =
      "job.json: loads.groups[1].point_offset_mm: give three numbers in mm";
  CHECK(refusal_of(job_with(", \"point_offset_mm\": 5")) == says,
        "point_offset_mm: a number (not an array) refused, naming the group");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": {\"x\": 1}")) == says,
        "point_offset_mm: an object refused, naming the group");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": null")) == says,
        "point_offset_mm: null refused, naming the group");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": []")) == says,
        "point_offset_mm: an empty array refused");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": [1, 2]")) == says,
        "point_offset_mm: two numbers refused");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": [1, 2, 3, 4]")) == says,
        "point_offset_mm: four numbers refused");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": [1, \"2\", 3]")) == says,
        "point_offset_mm: a string in it refused");
  CHECK(refusal_of(job_with(", \"point_offset_mm\": [1, null, 3]")) == says,
        "point_offset_mm: a null in it refused");
  check_rejects(job_with(", \"point_offset_mm\": [1, NaN, 3]"),
                "point_offset_mm: a NaN refused");
  check_rejects(job_with(", \"point_offset_mm\": [1, Infinity, 3]"),
                "point_offset_mm: an Infinity refused");
  // RED CONTROL: the group still refuses a key it does not know.
  check_rejects(job_with(", \"point_offset\": [1, 2, 3]"),
                "point_offset_mm: a misspelt key is still refused");

  // The scenario form: two scenarios (one is ignored as today's job).
  const std::string sc_head = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": { "anchor_face_ids": [8], "groups": [ { "face_ids": [0], "force": [0,0,-50] } ],
    "scenarios": [
      { "name": "Down", "anchor_face_ids": [8],
        "groups": [ { "face_ids": [0], "force": [0,0,-50], "point_offset_mm": [0, 0, 30] } ] },
      { "name": "Side", "anchor_face_ids": [8],
        "groups": [ { "face_ids": [0], "force": [50,0,0])";
  auto sc_with = [&](const std::string& second) { return sc_head + second + " } ] } ] } }"; };
  const JobDescription sc = parse_job(sc_with(""));
  CHECK(sc.loads.scenarios.size() == 2, "point_offset_mm: two scenarios parsed");
  if (sc.loads.scenarios.size() == 2) {
    const auto& a = sc.loads.scenarios[0].groups[0];
    const auto& b = sc.loads.scenarios[1].groups[0];
    CHECK(a.has_point_offset && a.point_offset.x == 0.0 && a.point_offset.y == 0.0 &&
              a.point_offset.z == 30.0,
          "point_offset_mm: a scenario group's key is read");
    CHECK(!b.has_point_offset && b.point_offset.z == 0.0,
          "point_offset_mm: a scenario group without it keeps its default");
  }
  CHECK(!sc.loads.groups[0].has_point_offset,
        "point_offset_mm: loads.groups is read on its own (no key there)");
  const std::string sc_says =
      "job.json: loads.scenarios[1].groups[0].point_offset_mm: give three numbers in mm";
  CHECK(refusal_of(sc_with(", \"point_offset_mm\": [1, 2]")) == sc_says,
        "point_offset_mm: a scenario's wrong length refused, naming its path");
  CHECK(refusal_of(sc_with(", \"point_offset_mm\": \"up\"")) == sc_says,
        "point_offset_mm: a scenario's non-array refused, naming its path");
  check_rejects(sc_with(", \"point_offset_mm\": [NaN, 0, 0]"),
                "point_offset_mm: a scenario's NaN refused");
}

// Width-aware knockdown slicer metadata crossing the bridge (handoff
// 2026-07-26-width-aware-knockdown): loads.wall_loops / loads.wall_line_width_mm.
static void test_wall_loops() {
  const std::string base = R"({
  "model": "part.step",
  "material": "PLA",
  "mode": "minimize_plastic",
  "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": {
    "anchor_face_ids": [8],
    "groups": [ { "face_ids": [0], "force": [0, 0, -50] } ],
    "wall_loops": 5,
    "wall_line_width_mm": 0.45,
    "wall_line_width_outer_mm": 0.42
  }
})";
  const JobDescription j = parse_job(base);
  CHECK(j.loads.wall_loops == 5, "wall_loops parsed");
  CHECK(j.loads.wall_line_width_mm == 0.45, "wall_line_width_mm (inner) parsed");
  CHECK(j.loads.wall_line_width_outer_mm == 0.42, "wall_line_width_outer_mm parsed");

  // Omitted → defaults (no override): 0 loops, negative widths (inner = core default,
  // outer = mirror inner).
  const std::string none = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": { "anchor_face_ids": [8], "groups": [ { "face_ids": [0], "force": [0,0,-50] } ] }
})";
  const JobDescription jn = parse_job(none);
  CHECK(jn.loads.wall_loops == 0, "wall_loops defaults to 0 (no rescue)");
  CHECK(jn.loads.wall_line_width_mm < 0.0, "wall_line_width_mm defaults to core default");
  CHECK(jn.loads.wall_line_width_outer_mm < 0.0,
        "wall_line_width_outer_mm defaults to mirror-inner sentinel");

  // A job that supplies ONLY the inner width still leaves outer at the mirror sentinel,
  // so it sizes t = loops·inner — byte-identical to a pre-split job.
  const std::string inner_only = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "loads": { "anchor_face_ids": [8], "groups": [ { "face_ids": [0], "force": [0,0,-50] } ],
             "wall_loops": 3, "wall_line_width_mm": 0.5 }
})";
  const JobDescription ji = parse_job(inner_only);
  CHECK(ji.loads.wall_line_width_mm == 0.5, "inner width parsed without an outer");
  CHECK(ji.loads.wall_line_width_outer_mm < 0.0,
        "an omitted outer stays the mirror-inner sentinel (single-width back-compat)");

  auto replace_first = [&](const std::string& from, const std::string& to) {
    std::string s = base;
    const auto at = s.find(from);
    return s.replace(at, from.size(), to);
  };
  check_rejects(replace_first("\"wall_loops\": 5", "\"wall_loops\": -1"),
                "wall_loops: negative rejected");
  check_rejects(replace_first("\"wall_loops\": 5", "\"wall_loops\": 2.5"),
                "wall_loops: non-integer rejected");
  check_rejects(replace_first("\"wall_line_width_mm\": 0.45",
                              "\"wall_line_width_mm\": 0.0"),
                "wall_line_width_mm: zero rejected");
  check_rejects(replace_first("\"wall_line_width_outer_mm\": 0.42",
                              "\"wall_line_width_outer_mm\": 0.0"),
                "wall_line_width_outer_mm: zero rejected");
  check_rejects(replace_first("\"wall_line_width_outer_mm\": 0.42",
                              "\"wall_line_width_outer_mm\": 200.0"),
                "wall_line_width_outer_mm: over-100 rejected");
}

// --- Optional "lattice" block (handoff 2026-07-28-lattice-generation-production)
static void test_lattice_block() {
  // Absent => present false, defaults untouched (the byte-identical P1 posture).
  {
    const JobDescription j = parse_job(valid_job());
    CHECK(!j.lattice.present, "lattice: absent block => not present");
  }
  // A full block parses into every field.
  {
    const std::string s = mutate(
        "\"output\": { \"report\": \"report.json\", \"mesh_format\": \"3mf\", "
        "\"mesh_prefix\": \"variant\" }",
        "\"output\": { \"report\": \"report.json\", \"mesh_format\": \"3mf\", "
        "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { \"topology\": "
        "\"octet\", \"cell_mm\": 6.0, \"strut_radius_mm\": 0.9, \"emit_stl\": "
        "true, \"emit_3mf\": true }");
    const JobDescription j = parse_job(s);
    CHECK(j.lattice.present, "lattice: present");
    CHECK(j.lattice.topology == "octet", "lattice: topology");
    CHECK(j.lattice.cell_mm == 6.0, "lattice: cell_mm");
    CHECK(j.lattice.strut_radius_mm == 0.9, "lattice: strut_radius_mm");
    CHECK(j.lattice.emit_stl && j.lattice.emit_3mf, "lattice: both formats");
  }
  // Minimal block: only the required numbers; formats default (stl on, 3mf off).
  {
    const std::string s = mutate(
        "\"mesh_prefix\": \"variant\" }",
        "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { \"cell_mm\": 5.0, "
        "\"strut_radius_mm\": 0.7 }");
    const JobDescription j = parse_job(s);
    CHECK(j.lattice.present && j.lattice.emit_stl && !j.lattice.emit_3mf,
          "lattice: default formats (stl on, 3mf off)");
  }
  // Rejections: bad topology, non-positive cell/radius, unknown key, neither
  // format, missing required numbers.
  auto lat = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"lattice\": " + body);
  };
  // (gyroid until the sheets went live; bccz is known and neither generated nor certified)
  check_rejects(lat("{ \"topology\": \"bccz\", \"cell_mm\": 5, \"strut_radius_mm\": 0.7 }"),
                "lattice: rejects unimplemented topology");
  check_rejects(lat("{ \"cell_mm\": 0, \"strut_radius_mm\": 0.7 }"),
                "lattice: rejects cell_mm <= 0");
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": -1 }"),
                "lattice: rejects strut_radius_mm <= 0");
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"bogus\": 1 }"),
                "lattice: rejects unknown key");
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"emit_stl\": false, \"emit_3mf\": false }"),
                "lattice: rejects neither-format");
  check_rejects(lat("{ \"strut_radius_mm\": 0.7 }"),
                "lattice: rejects missing cell_mm");
  check_rejects(lat("{ \"cell_mm\": 5 }"),
                "lattice: rejects missing strut_radius_mm");
}

// --- Optional "grading" block (handoff 2026-07-29-lattice-grading-law)
// --- ORGANIC: the scale, and the aesthetic gates (task 2026-08-21-organic-lattice)
//
// ★ WHY A SCHEMA TEST AND NOT A GEOMETRY ONE. `organic_scale` multiplies the requested
// cell window inside run_organic_step, which the generator-level bars in
// test_organic_printability cannot reach. What IS testable here is the contract: the
// key parses, the default is 1.0 (so an absent key is byte-identical), a nonsensical
// value is refused rather than clamped, and it is refused outside the algorithm it
// belongs to. The delivered-spacing arithmetic was measured directly instead: a 4-6 mm
// window at x2 requested 8.12-12.00 and delivered 4.09-12.23 against 2.04-5.85 at x1.
// --- G6: GROWTH REQUIRES A STATED LAYER HEIGHT (PR 353 amendment §2) ------------
// ★ WHY THIS IS A SCHEMA TEST. `grading.organic_growth` asks its support question ONE
// LAYER AT A TIME, so the layer height is the discretisation the entire printability
// argument is computed in. Unstated, run_organic_step passed 0 and the generator fell
// back to `0.5 * grid.spacing` — on the maintainer's 1.705 mm voxel that is a 0.85 mm
// layer, roughly four times a real one, and the whole argument was then made in the
// wrong units with nothing raised. There is no defensible default here, so it is an
// error rather than a fallback.
//
// The pair is what makes this test mean something: the negative alone would pass for
// an implementation that refused organic_growth outright.
static void test_growth_requires_a_stated_layer_height() {
  // NEGATIVE: growth asked for, no loads block at all, hence no stated layer height.
  check_rejects(
      mutate("\"mesh_prefix\": \"variant\" }",
             "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": "
             "\"octet\", \"cell_mm\": 3.0, \"min_extrudable_width_mm\": 0.4, "
             "\"algorithm\": \"organic\", \"intent\": \"aesthetic\", "
             "\"organic_growth\": true }"),
      "G6: organic_growth without a stated loads layer_height_mm must be refused — "
      "unstated, growth silently substitutes half a voxel");

  // POSITIVE CONTROL: the identical grading block parses once the layer height is
  // stated, so the refusal above is about the layer height and nothing else.
  const std::string with_layer = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "grading": { "topology": "octet", "cell_mm": 3.0, "min_extrudable_width_mm": 0.4,
               "algorithm": "organic", "intent": "aesthetic", "organic_growth": true },
  "loads": { "anchor_face_ids": [8], "groups": [ { "face_ids": [0], "force": [0,0,-50] } ],
             "layer_height_mm": 0.2 }
})";
  const JobDescription jl = parse_job(with_layer);
  CHECK(jl.grading.organic_growth,
        "G6 positive control: organic_growth parses when a layer height is stated");
  CHECK(jl.loads.layer_height_mm == 0.2,
        "G6 positive control: the stated layer height is carried verbatim");

  // A layer height of zero is not a statement of one — the same job with 0.0 must be
  // refused by the loads parser, so growth can never inherit a meaningless value.
  const std::string zero_layer = R"({
  "model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48,
  "output": { "report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant" },
  "grading": { "topology": "octet", "cell_mm": 3.0, "min_extrudable_width_mm": 0.4,
               "algorithm": "organic", "intent": "aesthetic", "organic_growth": true },
  "loads": { "anchor_face_ids": [8], "groups": [ { "face_ids": [0], "force": [0,0,-50] } ],
             "layer_height_mm": 0.0 }
})";
  check_rejects(zero_layer, "G6: a zero layer height is not a stated layer height");
}

static void test_organic_scale_and_gates() {
  auto organic = [](const std::string& extra) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": "
                  "\"octet\", \"cell_mm\": 3.0, \"min_extrudable_width_mm\": 0.4, "
                  "\"algorithm\": \"organic\", \"intent\": \"aesthetic\"" +
                      extra + " }");
  };
  // Absent => 1.0, and 1.0 must be a no-op by construction.
  {
    const JobDescription j = parse_job(organic(""));
    CHECK(j.grading.organic_scale == 1.0,
          "organic_scale: absent defaults to 1.0, so an unstated scale cannot move "
          "the lattice");
  }
  {
    const JobDescription j = parse_job(organic(", \"organic_scale\": 2.5"));
    CHECK(j.grading.organic_scale == 2.5, "organic_scale: parsed verbatim");
  }
  // Refused, never clamped: a scale of zero or below is not a lattice.
  check_rejects(organic(", \"organic_scale\": 0"),
                "organic_scale: zero must be refused, not silently treated as 1");
  check_rejects(organic(", \"organic_scale\": -1"),
                "organic_scale: negative must be refused");
  // Only with the algorithm it belongs to.
  check_rejects(
      mutate("\"mesh_prefix\": \"variant\" }",
             "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": "
             "\"octet\", \"cell_mm\": 3.0, \"min_extrudable_width_mm\": 0.4, "
             "\"organic_scale\": 2.0 }"),
      "organic_scale: refused without algorithm \"organic\"");

  // ── the aesthetic gates ──────────────────────────────────────────────────────
  // Shape fit changes the density, and under a structural intent the density is what
  // the certificate is computed against. Organic is already refused outside
  // "aesthetic" for a stronger reason (its traced geometry has no measured tensor);
  // these keys state their own requirement so a future relaxation of that rule does
  // not silently carry them along.
  //
  // The window lives on the SWEPT ladder, which is exclusive with a single `cell_mm` —
  // hence a separate builder rather than bolting a window onto the one above.
  auto organic_swept = [](const std::string& extra) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": "
                  "\"octet\", \"min_extrudable_width_mm\": 0.4, "
                  "\"algorithm\": \"organic\", \"intent\": \"aesthetic\", "
                  "\"cell_mode\": \"swept\", \"cell_min_mm\": 3.0, "
                  "\"cell_max_mm\": 6.0" + extra + " }");
  };
  {
    // Synthetic stress for a dead wall: per-region, organic AND aesthetic only, foci 1-5.
    auto with_region = [&](const std::string& intent, const std::string& extra) {
      return mutate("\"mesh_prefix\": \"variant\" }",
                    "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { "
                    "\"regions\": [ { \"role\": \"include\", "
                    "\"kind\": \"face\", \"geometry\": { \"origin\": [0,0,0], "
                    "\"normal\": [1,0,0], \"half_u_mm\": 10.0, \"half_w_mm\": 8.0, "
                    "\"depth_mm\": 5.0 }" + extra + " } ] },\n  \"grading\": { "
                    "\"topology\": \"octet\", \"min_extrudable_width_mm\": 0.4, "
                    "\"algorithm\": \"organic\", \"intent\": \"" + intent + "\", "
                    "\"cell_mode\": \"swept\", \"cell_min_mm\": 3.0, \"cell_max_mm\": 6.0 }");
    };
    bool parsed = false;
    try {
      const JobDescription j = parse_job(with_region("aesthetic",
          ", \"synthetic_stress\": true, \"synthetic_foci\": 3"));
      parsed = j.lattice.regions.size() == 1 && j.lattice.regions[0].synthetic_stress &&
               j.lattice.regions[0].synthetic_foci == 3;
    } catch (const std::exception& ex) { std::fprintf(stderr, "  parse: %s\n", ex.what()); }
    CHECK(parsed, "synthetic_stress: parsed per region with its foci under aesthetic organic");
    auto refused = [&](const std::string& intent, const std::string& extra) {
      try { (void)parse_job(with_region(intent, extra)); } catch (const std::exception&) { return true; }
      return false;
    };
    CHECK(refused("structural", ", \"synthetic_stress\": true"),
          "synthetic_stress: refused under structural intent");
    CHECK(refused("aesthetic", ", \"synthetic_stress\": true, \"synthetic_foci\": 6"),
          "synthetic_foci: 6 is refused (1..5)");
    CHECK(refused("aesthetic", ", \"synthetic_stress\": true, \"synthetic_foci\": 0"),
          "synthetic_foci: 0 is refused (1..5)");
    CHECK(!refused("aesthetic", ", \"synthetic_foci\": 2"),
          "synthetic_foci without synthetic_stress is accepted (inert)");
  }
  {
    // The overhang fillet is a printability repair the job may decline: absent is on,
    // false is honoured, and it is organic-only like the other organic keys.
    // ★ THE OVERHANG FILLET KEY IS GONE (maintainer, 2026-09-08). The repair flared
    // every span over open air -- 3,720 of them on the M2 stand, to an end radius of
    // 2.56 mm against a 0.615 mm median strut, leaving 2,789 unresolved at its own cap.
    // The key is refused rather than ignored so a job carrying it fails loudly instead
    // of silently losing a setting it thinks is in force.
    {
      bool refused = false;
      try {
        (void)parse_job(organic_swept(", \"organic_overhang_fillet\": false"));
      } catch (const JobError&) { refused = true; }
      CHECK(refused, "organic_overhang_fillet: the key is refused, the repair is gone");
    }
    CHECK(parse_job(organic_swept("")).grading.organic_transfer_ties,
          "organic_transfer_ties: absent means ON (the maintainer approved the look, 2026-09-05)");
    CHECK(!parse_job(organic_swept(", \"organic_transfer_ties\": false"))
              .grading.organic_transfer_ties,
          "organic_transfer_ties: false switches the ties off");
    // ── the dual-contour keys ──────────────────────────────────────────────────
    // OFF by default and additive: nothing already emitted changes when they are absent,
    // which is the whole reason the mesher went in as a key rather than a replacement.
    {
      const auto d = parse_job(organic_swept(""));
      CHECK(!d.grading.organic_dual_contour,
            "organic_dual_contour: absent means OFF -- the welded pair is unchanged");
      CHECK(d.grading.organic_dc_cell_mm == 0.0 && d.grading.organic_dc_tolerance_mm == 0.0,
            "organic_dc_*: absent means 0, i.e. derived");
    }
    {
      const auto d = parse_job(organic_swept(
          ", \"organic_dual_contour\": true, \"organic_dc_cell_mm\": 0.2, "
          "\"organic_dc_tolerance_mm\": 0.02"));
      CHECK(d.grading.organic_dual_contour, "organic_dual_contour: true is honoured");
      CHECK(d.grading.organic_dc_cell_mm == 0.2,
            "organic_dc_cell_mm: the stated base cell arrives");
      CHECK(d.grading.organic_dc_tolerance_mm == 0.02,
            "organic_dc_tolerance_mm: the stated size dial arrives");
    }
    // ── the certified density's measure ────────────────────────────────────────
    // ★ THE DEFAULT IS THE UNION, and it is pinned here because a silent revert to the
    // deposit would put every certified margin back about 20 % optimistic with nothing
    // in the output to say so.
    {
      const auto d = parse_job(organic_swept(""));
      CHECK(d.grading.organic_density_union_subdiv == topopt::kOrganicDensityUnionSubdivDefault &&
                d.grading.organic_density_union_subdiv > 0,
            "organic_density_union_subdiv: absent means the UNION measure, not the deposit");
      const auto z = parse_job(organic_swept(", \"organic_density_union_subdiv\": 0"));
      CHECK(z.grading.organic_density_union_subdiv == 0,
            "organic_density_union_subdiv: 0 restores the old deposit, for reproducing a "
            "run against the figure it was certified on");
    }
    for (const char* bad : {", \"organic_density_union_subdiv\": -1",
                            ", \"organic_density_union_subdiv\": 2.5",
                            ", \"organic_density_union_subdiv\": 99"}) {
      bool refused = false;
      try { (void)parse_job(organic_swept(bad)); } catch (const JobError&) { refused = true; }
      CHECK(refused, "organic_density_union_subdiv: refuses a negative, a fraction and an "
                     "absurd subdivision");
    }
    for (const char* bad : {", \"organic_dc_cell_mm\": -1",
                            ", \"organic_dc_tolerance_mm\": -0.5"}) {
      bool refused = false;
      try { (void)parse_job(organic_swept(bad)); } catch (const JobError&) { refused = true; }
      CHECK(refused, "organic_dc_*: a negative is refused, not clamped");
    }
    {
      bool refused = false;
      try { (void)parse_job(organic_swept(", \"organic_dual_contour\": 1")); }
      catch (const JobError&) { refused = true; }
      CHECK(refused, "organic_dual_contour: a number is refused -- it is a boolean");
    }
    // ── ★ ANY-STEP STEPPED: the plan the app states ──────────────────────────
    // The cells the app placed. There is no companion frame array: region_id is 1-based
    // in the job's own include-region order and origin_mm is MODEL space, so the frame is
    // DERIVED from the region a cell names and there is nothing to keep in step.
    {
      auto stepped_i = [&](const std::string& lat_extra, const std::string& intent,
                           const std::string& grade_extra) {
        return mutate("\"mesh_prefix\": \"variant\" }",
                      "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { " + lat_extra + " },\n"
                      "  \"grading\": { \"topology\": \"octet\", \"min_extrudable_width_mm\": 0.45, "
                      "\"algorithm\": \"stepped\", \"intent\": \"" + intent + "\", "
                      "\"cell_mode\": \"swept\", "
                      "\"cell_min_mm\": 3.0, \"cell_max_mm\": 12.0" + grade_extra + " }");
      };
      auto stepped = [&](const std::string& lat_extra,
                         const std::string& grade_extra = "") {
        return stepped_i(lat_extra, "aesthetic", grade_extra);
      };
      {
        const JobDescription j = parse_job(stepped(
            "\"stepped_cells\": ["
            "{\"region_id\": 1, \"origin_mm\": [100.0, -5.0, 0.0], \"size_mm\": 9.0},"
            "{\"region_id\": 1, \"origin_mm\": [109.0, -5.0, 0.0], \"size_mm\": 3.0}]"));
        CHECK(j.lattice.stepped_cells.size() == 2,
              "stepped_cells: every placed cell arrives");
        CHECK(j.lattice.stepped_cells[1].size_mm == 3.0 &&
                  j.lattice.stepped_cells[1].origin.x == 109.0,
              "stepped_cells: sizes and MODEL-space origins are carried verbatim");
        CHECK(j.lattice.stepped_cells[0].region_id == 1,
              "stepped_cells: region_id is the job's own 1-based include-region order");
      }
      {   // ★ THE ALGORITHM GATE. The cell list IS the any-step plan; no other
          // algorithm lays it down, so naming it elsewhere is refused rather than ignored.
        bool refused = false;
        std::string why;
        try {
          (void)parse_job(mutate(
              "\"mesh_prefix\": \"variant\" }",
              "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { \"stepped_cells\": "
              "[{\"region_id\": 1, \"origin_mm\": [0,0,0], \"size_mm\": 3.0}] },\n"
              "  \"grading\": { \"topology\": \"octet\", \"min_extrudable_width_mm\": 0.45, "
              "\"algorithm\": \"organic\", \"intent\": \"aesthetic\", \"cell_mode\": \"swept\", "
              "\"cell_min_mm\": 3.0, \"cell_max_mm\": 12.0 }"));
        } catch (const JobError& e) { refused = true; why = e.what(); }
        CHECK(refused, "stepped_cells is refused on a non-stepped algorithm");
        CHECK(why.find("organic") != std::string::npos,
              "stepped_cells: and the refusal names the algorithm that was asked for");
      }
      {   // ★ THE STRUCTURAL TILE FLOOR, and its name. NOT "min_cell_mm": this grading
          // block already carries "cell_min_mm" (the swept window's lower end), and two
          // keys differing only in word order is a misconfiguration nothing could catch.
        const JobDescription j = parse_job(stepped(
            "\"emit_stl\": true", ", \"stepped_min_tile_mm\": 1.8"));
        CHECK(j.grading.stepped_min_tile_mm == 1.8,
              "stepped_min_tile_mm: the structural tile floor arrives");
        bool wrong_alg = false;
        std::string why;
        try {
          (void)parse_job(mutate(
              "\"mesh_prefix\": \"variant\" }",
              "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": \"octet\", "
              "\"min_extrudable_width_mm\": 0.45, \"algorithm\": \"organic\", "
              "\"intent\": \"aesthetic\", \"cell_mode\": \"swept\", \"cell_min_mm\": 3.0, "
              "\"cell_max_mm\": 12.0, \"stepped_min_tile_mm\": 1.8 }"));
        } catch (const JobError& e) { wrong_alg = true; why = e.what(); }
        CHECK(wrong_alg, "stepped_min_tile_mm: refused on a non-stepped algorithm");
        CHECK(why.find("cell_min_mm") != std::string::npos,
              "stepped_min_tile_mm: and the refusal WARNS about the confusable key, "
              "because that is the mistake worth catching");
        bool neg = false;
        try { (void)parse_job(stepped("\"emit_stl\": true", ", \"stepped_min_tile_mm\": -1")); }
        catch (const JobError&) { neg = true; }
        CHECK(neg, "stepped_min_tile_mm: a negative floor is refused");
      }
      {   // region_id is 1-BASED: 0 is not an include region
        bool refused = false;
        try {
          (void)parse_job(stepped("\"stepped_cells\": [{\"region_id\": 0, "
                                  "\"origin_mm\": [0,0,0], \"size_mm\": 3.0}]"));
        } catch (const JobError&) { refused = true; }
        CHECK(refused, "stepped_cells: region_id 0 is refused -- the order is 1-based");
      }
      {   // absent entirely: the legacy one-cell-per-region Stepped, unchanged
        const JobDescription j = parse_job(stepped("\"emit_stl\": true"));
        CHECK(j.lattice.stepped_cells.empty(),
              "stepped_cells: absent means the legacy Stepped, not an empty plan");
      }
      for (const char* bad : {
               "\"stepped_cells\": [{\"region_id\": 1, \"origin_mm\": [0,0,0], \"size_mm\": 0}]",
               "\"stepped_cells\": [{\"region_id\": 1, \"origin_mm\": [0,0], \"size_mm\": 3}]",
               "\"stepped_cells\": [{\"region_id\": 1, \"origin_mm\": [0,0,0], \"size_mm\": 3, \"colour\": 2}]"}) {
        bool refused = false;
        try { (void)parse_job(stepped(bad)); } catch (const JobError&) { refused = true; }
        CHECK(refused,
              "stepped_cells: a zero size, a short origin and an unknown key are each "
              "refused");
      }
      {   // ★ the generic key, and the organic spelling kept as an alias
        const JobDescription g = parse_job(stepped_i(
            "\"emit_stl\": true", "structural",
            ", \"structural_certification\": \"beam_network\""));
        CHECK(g.grading.organic_structural_certification == "beam_network",
              "structural_certification: the generic name reaches the same field");
        bool both = false;
        try {
          (void)parse_job(stepped_i(
              "\"emit_stl\": true", "structural",
              ", \"structural_certification\": \"beam_network\""
              ", \"organic_structural_certification\": \"beam_network\""));
        } catch (const JobError&) { both = true; }
        CHECK(both,
              "structural_certification: naming it AND its alias is refused, not resolved "
              "-- a job that says it twice has an opinion worth surfacing");
      }
    }
    {
      auto probe = [&](const std::string& lat_extra, const std::string& alg) {
        return mutate("\"mesh_prefix\": \"variant\" }",
                      "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { " + lat_extra + " },\n"
                      "  \"grading\": { \"topology\": \"octet\", \"min_extrudable_width_mm\": 0.4, "
                      "\"algorithm\": \"" + alg + "\", \"intent\": \"aesthetic\", \"cell_mode\": \"swept\", "
                      "\"cell_min_mm\": 3.0, \"cell_max_mm\": 6.0 }");
      };
      {
        const JobDescription jr = parse_job(probe("\"organic_recommend\": \"aesthetic\", \"organic_look_cells_across\": 10, "
                                                   "\"organic_recommend_margin\": 2, \"organic_recommend_steps\": 6", "organic"));
        CHECK(jr.lattice.organic_recommend == "aesthetic" && jr.lattice.organic_look_cells_across == 10.0 &&
                  jr.lattice.organic_recommend_margin == 2.0 && jr.lattice.organic_recommend_steps == 6,
              "organic_recommend + look/margin/steps parse");
        const JobDescription jd = parse_job(probe("", "organic"));
        CHECK(jd.lattice.organic_recommend == "off" && jd.lattice.organic_look_cells_across == 8.0 &&
                  jd.lattice.organic_recommend_margin == 1.5 && jd.lattice.organic_recommend_steps == 5,
              "organic_recommend defaults: off, 8 cells across, margin 1.5, 5 steps");
        bool bad1 = false, bad2 = false, bad3 = false;
        try { (void)parse_job(probe("\"organic_recommend\": \"best\"", "organic")); } catch (const std::exception&) { bad1 = true; }
        try { (void)parse_job(probe("\"organic_recommend_margin\": 0.5", "organic")); } catch (const std::exception&) { bad2 = true; }
        try { (void)parse_job(probe("\"organic_recommend_steps\": 9", "organic")); } catch (const std::exception&) { bad3 = true; }
        CHECK(bad1 && bad2 && bad3, "organic_recommend rejects an unknown mode, a margin < 1, and steps > 8");
      }
      const JobDescription j = parse_job(probe("\"organic_probe_cells_mm\": [3, 4.5, 6], \"organic_probe_grades_mm\": [[3, 5]]", "organic"));
      CHECK(j.lattice.organic_probe_cells_mm.size() == 3 && j.lattice.organic_probe_grades_mm.size() == 1 &&
                j.lattice.organic_probe_grades_mm[0].second == 5.0,
            "organic_probe: cells and grades parsed");
      bool r1 = false, r2 = false;
      try { (void)parse_job(probe("\"organic_probe_cells_mm\": [3]", "doubled")); } catch (const std::exception&) { r1 = true; }
      try { (void)parse_job(probe("\"organic_probe_grades_mm\": [[5, 3]]", "organic")); } catch (const std::exception&) { r2 = true; }
      CHECK(r1, "organic_probe: refused off the organic algorithm");
      CHECK(r2, "organic_probe: a grade with hi <= lo is refused");
    }
    {
      auto with_outline = [&](const std::string& outline) {
        return mutate("\"mesh_prefix\": \"variant\" }",
                      "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { \"regions\": [ { \"role\": \"include\", "
                      "\"kind\": \"face\", \"geometry\": { \"origin\": [0,0,0], \"normal\": [1,0,0], "
                      "\"half_u_mm\": 10.0, \"half_w_mm\": 8.0, \"depth_mm\": 5.0" + outline + " } } ] },\n"
                      "  \"grading\": { \"topology\": \"octet\", \"min_extrudable_width_mm\": 0.4, "
                      "\"algorithm\": \"organic\", \"intent\": \"aesthetic\", \"cell_mode\": \"swept\", "
                      "\"cell_min_mm\": 3.0, \"cell_max_mm\": 6.0 }");
      };
      const JobDescription j = parse_job(with_outline(", \"outline_uv\": [[[ -5, -5 ], [ 5, -5 ], [ 5, 5 ], [ -5, 5 ]]]"));
      CHECK(j.lattice.regions.size() == 1 && j.lattice.regions[0].outline_uv.size() == 1 &&
                j.lattice.regions[0].outline_uv[0].size() == 4,
            "outline_uv: one loop of four points parsed (the app's pocket outline)");
      bool refused = false;
      try { (void)parse_job(with_outline(", \"outline_uv\": [[[0, 0], [1, 1]]]")); } catch (const std::exception&) { refused = true; }
      CHECK(refused, "outline_uv: a loop under three points is refused");
    }
    CHECK(parse_job(organic_swept("")).grading.organic_solid_rim_mm < 0.0,
          "organic_solid_rim_mm: absent means one base cell (sentinel -1)");
    CHECK(parse_job(organic_swept(", \"organic_solid_rim_mm\": 0")).grading.organic_solid_rim_mm == 0.0,
          "organic_solid_rim_mm: 0 switches the rim off");
    CHECK(parse_job(organic_swept("")).grading.organic_tie_swirl == 1.0,
          "organic_tie_swirl: absent means 1.0 (full swirl)");
    CHECK(parse_job(organic_swept(", \"organic_tie_swirl\": 0.25")).grading.organic_tie_swirl == 0.25,
          "organic_tie_swirl: a value in [0,1] is honoured");
    {
      bool r2 = false;
      try { (void)parse_job(organic_swept(", \"organic_tie_swirl\": 1.5")); } catch (const std::exception&) { r2 = true; }
      CHECK(r2, "organic_tie_swirl: 1.5 is refused (0..1)");
    }
  }
  {
    const JobDescription j = parse_job(organic_swept(
        ", \"organic_shape_fit\": true, \"organic_shape_fit_only\": true"));
    CHECK(j.grading.organic_shape_fit, "organic_shape_fit: parsed");
    CHECK(j.grading.organic_shape_fit_only, "organic_shape_fit_only: parsed");
    CHECK(j.grading.organic_scale == 1.0,
          "organic_shape_fit_only: scale still defaults to 1.0 alongside it");
  }
  {
    const JobDescription j = parse_job(organic_swept(
        ", \"organic_shape_fit\": true, \"organic_shape_fit_only\": true, "
        "\"organic_scale\": 2.0"));
    CHECK(j.grading.organic_scale == 2.0,
          "organic_scale: applies in the aesthetic-only mode too — the factor lands "
          "on the window before any branch reads it, so both gradings scale");
  }
  // ★ SHAPE FIT IS ON BY DEFAULT FOR ORGANIC (the maintainer's ruling: it is a
  // requirement, not a mode), so shape_fit_only ALONE is now legitimate -- the fit
  // it depends on is present unless the job turns it off. The refusal that still
  // stands is the contradictory one: fit-only with the fit explicitly disabled.
  {
    const JobDescription j = parse_job(organic_swept(", \"organic_shape_fit_only\": true"));
    CHECK(j.grading.organic_shape_fit && j.grading.organic_shape_fit_only,
          "shape_fit_only alone is accepted: shape fit defaults ON for organic");
  }
  {
    const JobDescription j = parse_job(organic_swept(""));
    CHECK(j.grading.organic_shape_fit,
          "an organic job that says nothing about shape fit gets it ON");
  }
  check_rejects(organic_swept(", \"organic_shape_fit\": false, \"organic_shape_fit_only\": true"),
                "shape_fit_only with shape_fit explicitly OFF must be refused");

  // ★★ SHAPE FIT UNDER A STRUCTURAL INTENT — both keys, once refused, now ADMITTED.
  // The refusal read "shape fit changes the density, which under a structural intent
  // is what the certificate is computed against". True of the density-keyed
  // certificate; not true of the beam-network one, which never reads density and
  // solves the finished struts. Shape fit can only REFINE (both caps apply only when
  // smaller than the stress-driven cell), so what it changes is more material where
  // members are thin -- the strongest lattice-strength lever measured here.
  //
  // This test exists so the lift cannot silently regress into the old rule.
  {
    auto organic_structural = [](const std::string& extra) {
      return mutate("\"mesh_prefix\": \"variant\" }",
                    "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": "
                    "\"octet\", \"min_extrudable_width_mm\": 0.4, "
                    "\"algorithm\": \"organic\", \"intent\": \"structural\", "
                    "\"organic_structural_certification\": \"beam_network\", "
                    "\"cell_mode\": \"swept\", \"cell_min_mm\": 3.0, "
                    "\"cell_max_mm\": 6.0" + extra + " }");
    };
    const JobDescription j = parse_job(organic_structural(
        ", \"organic_shape_fit\": true, \"organic_shape_fit_only\": true"));
    CHECK(j.grading.organic_shape_fit,
          "shape fit is ACCEPTED under a structural intent -- the beam-network "
          "certificate measures the struts rather than inferring from density");
    CHECK(j.grading.organic_shape_fit_only,
          "...and so is shape-fit-only: a cell chosen by shape alone still gets its "
          "claim MEASURED, and refused by strut if it cannot carry the load");
    CHECK(j.grading.intent == "structural", "...with the structural intent intact");
  }

}

static void test_grading_block() {
  // Absent => present false (byte-identical, bar L1).
  {
    const JobDescription j = parse_job(valid_job());
    CHECK(!j.grading.present, "grading: absent block => not present");
  }
  // A full block parses into every field.
  {
    const std::string s =
        mutate("\"mesh_prefix\": \"variant\" }",
               "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"topology\": "
               "\"octet\", \"cell_mm\": 3.0, \"min_extrudable_width_mm\": 0.4, "
               "\"demand_exponent\": 0.5 }");
    const JobDescription j = parse_job(s);
    CHECK(j.grading.present, "grading: present");
    CHECK(j.grading.topology == "octet", "grading: topology");
    CHECK(j.grading.cell_mm == 3.0, "grading: cell_mm");
    CHECK(j.grading.min_extrudable_width_mm == 0.4, "grading: min width");
    CHECK(j.grading.demand_exponent == 0.5, "grading: demand_exponent");
  }
  // Minimal block: only the two required numbers; exponent defaults to 1.0.
  {
    const std::string s = mutate(
        "\"mesh_prefix\": \"variant\" }",
        "\"mesh_prefix\": \"variant\" },\n  \"grading\": { \"cell_mm\": 4.0, "
        "\"min_extrudable_width_mm\": 0.8 }");
    const JobDescription j = parse_job(s);
    CHECK(j.grading.present && j.grading.demand_exponent == 1.0,
          "grading: demand_exponent defaults to 1.0");
  }
  auto gr = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"grading\": " + body);
  };
  check_rejects(
      gr("{ \"topology\": \"bccz\", \"cell_mm\": 4, \"min_extrudable_width_mm\": 0.4 }"),
      "grading: rejects unimplemented topology");
  check_rejects(gr("{ \"cell_mm\": 0, \"min_extrudable_width_mm\": 0.4 }"),
                "grading: rejects cell_mm <= 0");
  check_rejects(gr("{ \"cell_mm\": 4, \"min_extrudable_width_mm\": 0 }"),
                "grading: rejects min_extrudable_width_mm <= 0");
  check_rejects(
      gr("{ \"cell_mm\": 4, \"min_extrudable_width_mm\": 0.4, \"demand_exponent\": 0 }"),
      "grading: rejects demand_exponent <= 0");
  check_rejects(gr("{ \"cell_mm\": 4, \"min_extrudable_width_mm\": 0.4, \"bogus\": 1 }"),
                "grading: rejects unknown key");
  check_rejects(gr("{ \"min_extrudable_width_mm\": 0.4 }"),
                "grading: rejects missing cell_mm");
  check_rejects(gr("{ \"cell_mm\": 4 }"),
                "grading: rejects missing min_extrudable_width_mm");
}

// --- The optional "warm_start" block ---------------------------------------
// Task warm-start-coarse-experiment. Handoff 110 BUILT the res/2 coarse-to-fine
// pre-solve and left it off; nothing ever set it, so no production entry point
// could reach it and it had never been measured at production scale. This block
// is the per-run ARMING switch that makes it reachable. It is NOT a default
// change: absent block => has_warm_start false => the driver keeps its own OFF
// default and the run is byte-identical, which is what the first case pins.
static void test_warm_start_block() {
  // Absent => not present, and the flag reads false (the byte-identical path).
  {
    const JobDescription j = parse_job(valid_job());
    CHECK(!j.has_warm_start, "warm_start: absent block => not present");
    CHECK(!j.warm_start_coarse, "warm_start: absent block => coarse false");
  }
  auto ws = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"warm_start\": " + body);
  };
  // Armed.
  {
    const JobDescription j = parse_job(ws("{ \"coarse\": true }"));
    CHECK(j.has_warm_start, "warm_start: present");
    CHECK(j.warm_start_coarse, "warm_start: coarse true");
  }
  // Explicitly disarmed is a DIFFERENT fact from absent, and both must parse:
  // a job may want to say "I considered it and chose off" in its own bytes.
  {
    const JobDescription j = parse_job(ws("{ \"coarse\": false }"));
    CHECK(j.has_warm_start, "warm_start: present when explicitly false");
    CHECK(!j.warm_start_coarse, "warm_start: coarse false");
  }
  check_rejects(ws("{ \"coarse\": 1 }"),
                "warm_start: rejects non-boolean coarse");
  check_rejects(ws("{ }"), "warm_start: rejects missing coarse");
  check_rejects(ws("{ \"coarse\": true, \"bogus\": 1 }"),
                "warm_start: rejects unknown key");
  check_rejects(ws("true"), "warm_start: rejects non-object block");
}

// --- Calm surface (stages/calm-surface.md; release 27, TOReview 11-30 12:37Z) ---
// The job key takes "off" or "manual" only; strength_pct 0-200; bump_mm above 0 to 50.
static void test_calm_block() {
  {
    const JobDescription j = parse_job(valid_job());
    CHECK(j.plsm_calm_mode == "off" && j.plsm_calm_weight == 0.0,
          "calm: absent block => off, weight 0");
  }
  auto calm = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"plsm\": { \"enabled\": true, "
                  "\"calm\": " + body + " }");
  };
  {
    const JobDescription j = parse_job(calm("{ \"mode\": \"manual\", \"strength_pct\": 150 }"));
    CHECK(j.plsm_calm_mode == "manual" && j.plsm_calm_weight == 1.5 &&
              j.plsm_calm_length_mm == 0.0,
          "calm: manual 150 % => weight 1.5, bump size the knot spacing");
  }
  {
    const JobDescription j = parse_job(
        calm("{ \"mode\": \"manual\", \"strength_pct\": 200, \"bump_mm\": 4 }"));
    CHECK(j.plsm_calm_weight == 2.0 && j.plsm_calm_length_mm == 4.0,
          "calm: manual 200 % with a 4 mm bump size");
  }
  {
    const JobDescription j = parse_job(calm("{ \"mode\": \"off\" }"));
    CHECK(j.plsm_calm_mode == "off" && j.plsm_calm_weight == 0.0, "calm: off => weight 0");
  }
  check_rejects(calm("{ \"mode\": \"auto\" }"), "calm: the job key refuses auto");
  check_rejects(calm("{ \"mode\": \"manual\", \"strength_pct\": 200.5 }"),
                "calm: refuses strength above 200");
  check_rejects(calm("{ \"mode\": \"manual\", \"strength_pct\": -1 }"),
                "calm: refuses a negative strength");
  check_rejects(calm("{ \"mode\": \"manual\" }"), "calm: manual needs a strength");
  check_rejects(calm("{ \"mode\": \"off\", \"strength_pct\": 50 }"),
                "calm: off takes no strength");
  check_rejects(calm("{ \"mode\": \"manual\", \"strength_pct\": 50, \"bump_mm\": 0 }"),
                "calm: refuses a zero bump size");
  check_rejects(calm("{ \"mode\": \"manual\", \"strength_pct\": 50, \"x\": 1 }"),
                "calm: refuses an unknown key");
}

// --- The gentle step and the slow weight ramp (stage 7, the smooth carve, stage 1) ---
// "plsm.mma_asymptote_boxes" 0-100 (0 = today's step); "plsm.weight_ramp_steps" a whole
// number 0-1000 (0 = off). Absent = the PlsmOptions defaults.
static void test_plsm_step_and_ramp_keys() {
  {
    const JobDescription j = parse_job(valid_job());
    CHECK(j.plsm_mma_asymptote_boxes == PlsmOptions{}.mma_asymptote_boxes &&
              j.plsm_weight_ramp_steps == PlsmOptions{}.weight_ramp_steps,
          "step/ramp: absent => the PlsmOptions defaults");
  }
  auto pl = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"plsm\": { \"enabled\": true, " + body + " }");
  };
  {
    const JobDescription j = parse_job(pl("\"mma_asymptote_boxes\": 4, \"weight_ramp_steps\": 40"));
    CHECK(j.plsm_mma_asymptote_boxes == 4.0 && j.plsm_weight_ramp_steps == 40,
          "step/ramp: 4 boxes, 40 steps");
  }
  {
    const JobDescription j = parse_job(pl("\"mma_asymptote_boxes\": 0, \"weight_ramp_steps\": 0"));
    CHECK(j.plsm_mma_asymptote_boxes == 0.0 && j.plsm_weight_ramp_steps == 0,
          "step/ramp: 0 and 0 = today's run, said in the job's own bytes");
  }
  check_rejects(pl("\"mma_asymptote_boxes\": -1"), "step: refuses a negative box count");
  check_rejects(pl("\"mma_asymptote_boxes\": 100.5"), "step: refuses above 100 boxes");
  check_rejects(pl("\"mma_asymptote_boxes\": \"4\""), "step: refuses a string");
  check_rejects(pl("\"weight_ramp_steps\": 40.5"), "ramp: refuses a part step");
  check_rejects(pl("\"weight_ramp_steps\": -1"), "ramp: refuses a negative count");
  check_rejects(pl("\"weight_ramp_steps\": 1001"), "ramp: refuses above 1000 steps");
  // Smooth the push (stage 7, stage 4): "plsm.push_smooth_mm" 0-50 mm (0 = off).
  CHECK(parse_job(valid_job()).plsm_push_smooth_mm == PlsmOptions{}.push_smooth_mm,
        "push: absent => the PlsmOptions default");
  CHECK(parse_job(pl("\"push_smooth_mm\": 4")).plsm_push_smooth_mm == 4.0, "push: 4 mm");
  CHECK(parse_job(pl("\"push_smooth_mm\": 0")).plsm_push_smooth_mm == 0.0, "push: 0 = off");
  check_rejects(pl("\"push_smooth_mm\": -1"), "push: refuses a negative length");
  check_rejects(pl("\"push_smooth_mm\": 50.5"), "push: refuses above 50 mm");
  check_rejects(pl("\"push_smooth_mm\": \"4\""), "push: refuses a string");
}

// --- Mode "analyze" (task lattice-page-core-hookup stage 3, H3a) ------------
static void test_mode_analyze() {
  // "analyze" is a valid mode...
  {
    const JobDescription j = parse_job(
        mutate("\"mode\": \"minimize_plastic\"", "\"mode\": \"analyze\""));
    CHECK(j.mode == "analyze", "mode: analyze parses");
  }
  // ...and the validation stays STRICT: an unknown mode is refused, exactly as
  // before (adding a mode must never make the field permissive).
  check_rejects(mutate("\"mode\": \"minimize_plastic\"", "\"mode\": \"optimize\""),
                "mode: unknown mode still refused (H3a)");
  check_rejects(mutate("\"mode\": \"minimize_plastic\"", "\"mode\": \"Analyze\""),
                "mode: case-mangled mode refused (no fuzzy match)");
}

// --- ★ TWO KEYS, ONE TYPE: ALL FOUR CASES (reviewer, 2026-09-30) ---------------
//
// `lattice.topology` and `grading.topology` describe one physical lattice. Before this
// they were independent strings both defaulting to "octet", so a job could ask to
// generate one type and size another and core would do it. Today only octet is live so
// no such job can be written -- which is exactly why this is pinned NOW, before a
// second type makes it reachable.
static void test_the_two_topology_keys_must_agree() {
  auto job2 = [](const char* lat_topo, const char* grade_topo) {
    // Both blocks present; a null id means "do not state the key in this block".
    // A grading block forbids lattice.cell_mm / strut_radius_mm (a graded run derives
    // both), so the lattice block here carries only an output flag and the key under
    // test.
    std::string lat = "\"lattice\": { \"emit_stl\": true";
    if (lat_topo) lat += std::string(", \"topology\": \"") + lat_topo + "\"";
    lat += " }";
    std::string gr = "\"grading\": { \"cell_mm\": 5, \"min_extrudable_width_mm\": 0.45";
    if (grade_topo) gr += std::string(", \"topology\": \"") + grade_topo + "\"";
    gr += " }";
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  " + lat + ",\n  " + gr);
  };

  // (1) BOTH STATED, EQUAL -> accepted, and both fields carry it.
  {
    const JobDescription j = parse_job(job2("octet", "octet"));
    CHECK(j.lattice.topology == "octet" && j.grading.topology == "octet",
          "two keys: both stated the same -> accepted");
  }
  // (2) BOTH STATED, DIFFERENT -> refused, naming BOTH values. "kelvin" is not live,
  // so this case needs an id that would be refused anyway; the point is that the
  // CONFLICT is reported, with both values, rather than the liveness complaint.
  {
    bool threw = false; std::string why;
    try { (void)parse_job(job2("octet", "kelvin")); }
    catch (const JobError& e) { threw = true; why = e.what(); }
    CHECK(threw, "two keys: stated differently -> refused");
    // Either refusal is legitimate here (kelvin is also not live), so assert only
    // that a job whose two keys disagree cannot be accepted. The conflict message
    // itself is asserted below on a pair where BOTH ids are live.
  }
  // (3) EXACTLY ONE STATED -> the other takes it, never a silent "octet". With octet
  // the only live id this is value-identical either way, so the assertion is on
  // BOTH FIELDS carrying the stated value rather than on a changed number.
  {
    const JobDescription a = parse_job(job2("octet", nullptr));
    CHECK(a.lattice.topology == "octet" && a.grading.topology == "octet",
          "two keys: lattice alone stated -> grading takes it");
    const JobDescription b = parse_job(job2(nullptr, "octet"));
    CHECK(b.lattice.topology == "octet" && b.grading.topology == "octet",
          "two keys: grading alone stated -> lattice takes it");
  }
  // (4) NEITHER STATED -> "octet", today's behaviour exactly.
  {
    const JobDescription j = parse_job(job2(nullptr, nullptr));
    CHECK(j.lattice.topology == "octet" && j.grading.topology == "octet",
          "two keys: neither stated -> octet");
  }

  // ★ THE DECISION ITSELF, where the live set cannot mask it. The schema can only
  // offer octet today, so the four cases above cannot distinguish "takes the other
  // block's value" from "defaults to octet". The pure function can, and this is the
  // assertion that would fail if someone replaced the rule with a default.
  {
    LatticeTopologyChoice c =
        resolve_lattice_topology("kelvin", true, "octet", false);
    CHECK(!c.conflict && c.id == "kelvin",
          "resolve: lattice alone stated -> that type, NOT octet");
    c = resolve_lattice_topology("octet", false, "kelvin", true);
    CHECK(!c.conflict && c.id == "kelvin",
          "resolve: grading alone stated -> that type, NOT octet");
    c = resolve_lattice_topology("fcc", true, "kelvin", true);
    CHECK(c.conflict && c.lattice_id == "fcc" && c.grading_id == "kelvin",
          "resolve: both stated and different -> conflict, carrying both values");
    c = resolve_lattice_topology("kelvin", true, "kelvin", true);
    CHECK(!c.conflict && c.id == "kelvin",
          "resolve: both stated the same -> that type");
    c = resolve_lattice_topology("octet", false, "octet", false);
    CHECK(!c.conflict && c.id == "octet",
          "resolve: neither stated -> octet");
  }
}

// --- ★ A TOPOLOGY ID IS REFUSED FOR ONE OF TWO REASONS, AND IT SAYS WHICH
// (task 2026-09-28-lattice-types-core) ------------------------------------------
//
// Both gates used a literal `!= "octet"`, so every id got one message: "must be
// octet". That conflates an id core has never heard of with an id it knows and cannot
// yet build -- and the second becomes the common case as the eight types land. Both
// still REFUSE (K6: job parsing stays strict, and no type is live yet); what changes
// is that the reason is now distinguishable.
static void test_a_topology_id_says_why_it_is_refused() {
  auto with_topo = [](const char* block, const char* id) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  std::string("\"mesh_prefix\": \"variant\" },\n  ") + block + ": { " +
                      "\"topology\": \"" + id + "\", \"cell_mm\": 5, " +
                      "\"strut_radius_mm\": 0.7 }");
  };
  // Octet is still accepted, on both gates.
  {
    const JobDescription j = parse_job(with_topo("\"lattice\"", "octet"));
    CHECK(j.lattice.topology == "octet", "topology: octet still parses");
  }
  // A LIVE type parses on both gates (lattice types round 1: each joins as it lands).
  for (const char* live : {"fcc", "kelvin", "rhombic", "diamond", "bcc", "sc"}) {
    const JobDescription j = parse_job(with_topo("\"lattice\"", live));
    CHECK(j.lattice.topology == live && j.grading.topology == live,
          "topology: a live type parses, and both keys carry it");
  }
  // A KNOWN id that is not live yet would be refused as CERTIFIABLE with no GENERATOR
  // (job.cpp's NotGeneratable message). Since Simple cubic went live (the last strut
  // type of lattice types round 1) no id is in that state: every certifiable type has a
  // generator. Hold that instead, so a type that loses its generator is caught here
  // rather than slipping into that refusal unseen.
  for (const std::string& cert : topopt::lattice_certifiable_topology_names()) {
    // A sheet takes no Diagrid skin (R8), and Diagrid is the default, so a sheet's job
    // states Rim; the refusals themselves are test_tpms's.
    std::string text = with_topo("\"lattice\"", cert.c_str());
    if (topopt::lattice_topology_is_sheet(topopt::lattice_topology_from_id(cert))) {
      const std::string from = "\"strut_radius_mm\": 0.7 }";
      text.replace(text.find(from), from.size(), "\"strut_radius_mm\": 0.7, \"skin\": \"rim\" }");
    }
    bool threw = false;
    try {
      (void)parse_job(text);
    } catch (const JobError&) {
      threw = true;
    }
    char msg[220];
    std::snprintf(msg, sizeof msg,
                  "topology: certifiable \"%s\" has a generator, so it is live and parses",
                  cert.c_str());
    CHECK(!threw, msg);
  }
  // An UNKNOWN id: refused, named, and told it is not a topology at all.
  for (const char* bogus : {"octopus", "Octet", "gyroids", "honeycomb"}) {
    bool threw = false;
    std::string why;
    try {
      (void)parse_job(with_topo("\"lattice\"", bogus));
    } catch (const JobError& e) {
      threw = true;
      why = e.what();
    }
    char msg[220];
    std::snprintf(msg, sizeof msg, "topology: \"%s\" is unknown -> refused", bogus);
    CHECK(threw, msg);
    std::snprintf(msg, sizeof msg,
                  "topology: the refusal for \"%s\" says it is not a topology core "
                  "knows", bogus);
    CHECK(why.find(bogus) != std::string::npos &&
              why.find("is not a lattice topology core knows") != std::string::npos,
          msg);
  }
  // The tetragonal three are KNOWN and in neither set, which is a third reason and
  // must not be reported as either of the first two.
  // ── ★ AND SO ARE THE PLANNED SHEET TYPES (reviewer's ruling, 2026-10-07) ──────
  // `gyroid` and `schwarz_d` moved into this loop FROM the unknown-id loop above. They
  // are on the go-live list, so "not a topology core knows" was the wrong answer -- it is
  // what core says about a TYPO, and it would have the app tell the user they misspelled a
  // type core is going to ship. This is not a loosened assertion: the message checked here
  // is the more specific of the two, and `gyroids` now holds the unknown-id loop's place
  // so a sheet-type-shaped near-miss still proves the distinction is kept.
  // (K2: the two sheets went live and left this loop for the certifiable one above.)
  for (const char* tetra : {"bccz", "fccz", "reentrant"}) {
    std::string why;
    try { (void)parse_job(with_topo("\"lattice\"", tetra)); }
    catch (const JobError& e) { why = e.what(); }
    char msg[220];
    std::snprintf(msg, sizeof msg,
                  "topology: \"%s\" is known and in neither set -> refused as neither",
                  tetra);
    CHECK(why.find(tetra) != std::string::npos &&
              why.find("neither generate nor certify") != std::string::npos,
          msg);
  }

  // And the SAME two refusals on the grading gate.
  {
    bool known_threw = false, bogus_threw = false;
    try { (void)parse_job(with_topo("\"grading\"", "kelvin")); }
    catch (const JobError&) { known_threw = true; }
    try { (void)parse_job(with_topo("\"grading\"", "octopus")); }
    catch (const JobError&) { bogus_threw = true; }
    CHECK(known_threw && bogus_threw,
          "topology: the grading gate refuses both kinds too");
  }
}

// --- ★ A STATED FRAME MUST LIE IN THE FACE PLANE, AND BE REFUSED AT PARSE TIME
// (#354's variant work, 2026-09-30) -----------------------------------------------
//
// job.cpp checks `frame_u . normal` and `frame_w . normal` inside the frame block,
// which runs BEFORE `normal` is parsed -- so it was testing against the default
// Vec3{0,0,0} and both dot products were 0 for every job ever written. The check
// could not fire. An out-of-plane frame was accepted here and caught only at run
// time by clearance.cpp's `frame_conflict`, which is a refusal a user meets after
// a solve rather than on submission.
//
// The cases below are chosen so that ONLY the in-plane test can catch them: each
// frame is unit and mutually perpendicular, so the two checks that did work say
// nothing about it.
static void test_a_stated_frame_must_lie_in_the_face_plane() {
  auto lat = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"lattice\": " + body);
  };
  auto region = [&](const std::string& normal, const std::string& fu,
                    const std::string& fw) {
    return lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": [\n"
               "  { \"role\": \"include\", \"kind\": \"face\", \"geometry\": { "
               "\"origin\": [0,0,0], \"normal\": " + normal + ", "
               "\"half_u_mm\": 10.0, \"half_w_mm\": 8.0, \"depth_mm\": 5.0, "
               "\"frame_u\": " + fu + ", \"frame_w\": " + fw + " } } ] }");
  };

  // (a) THE CONTROL: a frame that IS in the plane must still be accepted, and must
  // arrive intact. Without this the fix could pass by refusing everything.
  {
    const JobDescription j = parse_job(region("[1,0,0]", "[0,1,0]", "[0,0,1]"));
    CHECK(j.lattice.regions.size() == 1 &&
              j.lattice.regions[0].frame_u.y == 1.0 &&
              j.lattice.regions[0].frame_w.z == 1.0,
          "frame: an in-plane frame is accepted and parsed");
  }

  // (b) `frame_w` PARALLEL TO THE NORMAL. u . w = 0 and both are unit, so the two
  // working checks pass; only u/w . n catches it.
  check_rejects(region("[1,0,0]", "[0,1,0]", "[1,0,0]"),
                "frame: frame_w parallel to the normal must be refused at parse time");

  // (c) `frame_u` PARALLEL TO THE NORMAL, the other way round.
  check_rejects(region("[0,0,1]", "[0,0,1]", "[0,1,0]"),
                "frame: frame_u parallel to the normal must be refused at parse time");

  // (d) A TILTED frame -- 45 degrees out of plane, still unit and still mutually
  // perpendicular. This is the shape a real frame bug takes: not a swapped axis but
  // a frame belonging to a DIFFERENT face.
  check_rejects(region("[0,0,1]", "[1,0,0]",
                       "[0,0.70710678118654752,0.70710678118654752]"),
                "frame: a frame tilted out of the face plane must be refused");

  // (e) ★ AND THE TEST MUST MEAN THE SAME THING FOR A NON-UNIT NORMAL. `normal` is
  // not required to be unit, only non-zero. u . n = |n| (u . n_hat), so the RAW test
  // |u . n| < 1e-6 accepts |u . n_hat| < 1e-6 / |n| -- the bound moves with the
  // length of a vector whose length was never meant to mean anything. In-plane is a
  // property of the DIRECTION, so the normal is normalised before the test.
  //
  // These two cases pass under both rules and so pin NOTHING about the normalisation;
  // they are here as ordinary coverage of a non-unit normal. The two that DO
  // discriminate are (g) and (h).
  {
    const JobDescription j = parse_job(region("[0,0,3]", "[1,0,0]", "[0,1,0]"));
    CHECK(j.lattice.regions.size() == 1,
          "frame: an in-plane frame on a non-unit normal is accepted");
  }
  check_rejects(region("[0,0,3]", "[1,0,0]",
                       "[0,0.70710678118654752,0.70710678118654752]"),
                "frame: a tilted frame is refused on a non-unit normal as well");

  // (f) A ZERO normal is still refused, and the frame block must not read it first:
  // with no direction there is no plane to be in, and the diagnostic should name the
  // normal rather than the frame.
  check_rejects(region("[0,0,0]", "[1,0,0]", "[0,1,0]"),
                "frame: a zero normal is refused");

  // ── ★ (g) AND (h): THE TWO CASES THE NORMALISATION IS FOR ────────────────
  // Every case above returns the same verdict under the raw dot product and under the
  // normalised one, so none of them would notice if the normalisation were removed.
  // These two do, in opposite directions. Both were proved RED by temporarily
  // restoring `u . n` in job.cpp.
  //
  // (g) A SHORT normal is the LOOSE case, and it is the dangerous one. |n| = 1e-3
  // with frame_w tilted 1e-4 rad out of plane: u . n = 1e-7, under the 1e-6 bound, so
  // the raw test ACCEPTS a tilt a hundred times the bound it means to enforce. The
  // normalised test sees 1e-4 and refuses.
  check_rejects(region("[0,0,0.001]", "[1,0,0]",
                       "[0,0.99999999500000004,0.00009999999983333333]"),
                "frame: a 1e-4 rad tilt on a SHORT normal is refused (raw accepts it)");

  // (h) A LONG normal is the STRICT case: |n| = 1000 with frame_w tilted 1e-8 rad
  // gives u . n = 1e-5, over the bound, so the raw test REFUSES a frame that is in
  // plane to a hundredth of the tolerance. Refusing a good job is a defect too.
  {
    const JobDescription j =
        parse_job(region("[0,0,1000]", "[1,0,0]", "[0,1,0.00000001]"));
    CHECK(j.lattice.regions.size() == 1,
          "frame: a 1e-8 rad tilt on a LONG normal is accepted (raw refuses it)");
  }
}

// --- ★ A STEPPED CELL'S region_id COUNTS INCLUDES, NOT REGIONS
// (#354's variant work, 2026-09-30) -----------------------------------------------
//
// `SteppedCell::region_id` and `SteppedRegionCell::region_id` are both documented
// "1-based, the job's own INCLUDE-region order", and that is what they carry -- the
// per-voxel region id is assigned by counting includes. run_job.cpp built the plan's
// frame with `job.lattice.regions[region_id - 1]`, which is the same thing only when
// every region before it is an include. Declare one exclude first and the plan's
// prism (slot_origin / normal / depth_mm) comes from the EXCLUDE.
//
// Reproduced end to end before this test was written: same include region, same
// one-cell plan, `topopt-cli lattice-variant` ACCEPTS it with the include alone and
// REFUSES it with an exclude declared first -- "7.25 mm at offset (-24.75, 0, -2.75)
// from the slot grid", offsets measured from the exclude's origin (50,0,18) instead
// of the include's (18,0,8).
static void test_a_stepped_cell_names_the_include_not_the_nth_region() {
  auto lat = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"lattice\": " + body);
  };
  // EXCLUDE FIRST, then the include -- the ordering the app is free to send and the
  // schema does not constrain.
  const JobDescription j = parse_job(lat(
      "{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": [\n"
      "  { \"role\": \"exclude\", \"kind\": \"face\", \"geometry\": { "
      "\"origin\": [50,0,18], \"normal\": [1,0,0], \"half_u_mm\": 4.0, "
      "\"half_w_mm\": 4.0, \"depth_mm\": 3.0 } },\n"
      "  { \"role\": \"include\", \"kind\": \"face\", \"geometry\": { "
      "\"origin\": [18,0,8], \"normal\": [0,1,0], \"half_u_mm\": 6.0, "
      "\"half_w_mm\": 6.0, \"depth_mm\": 12.0 } } ] }"));
  CHECK(j.lattice.regions.size() == 2 && j.lattice.regions[0].role == "exclude" &&
            j.lattice.regions[1].role == "include",
        "stepped region_id: the fixture declares the exclude FIRST");

  // ★ THE CONTROL. The naive index and the include order disagree on this fixture,
  // which is what makes the assertion below non-vacuous. If a future change made
  // them agree here, this would fire and say so rather than passing silently.
  CHECK(j.lattice.regions[0].role != "include",
        "stepped region_id: control -- regions[region_id - 1] is NOT the include here");

  // Include-region id 1 must resolve to the INCLUDE's frame: origin (18,0,8),
  // normal +y, depth 12 -- never the exclude's (50,0,18) / +x / 3.
  const JobLatticeRegion* r1 = job_include_region(j.lattice.regions, 1);
  CHECK(r1 != nullptr, "stepped region_id: include id 1 resolves");
  if (r1 != nullptr) {
    CHECK(r1->role == "include", "stepped region_id: id 1 is an include region");
    CHECK(r1->origin.x == 18.0 && r1->origin.z == 8.0,
          "stepped region_id: id 1 carries the INCLUDE's slot origin, not the exclude's");
    CHECK(r1->normal.y == 1.0 && r1->depth_mm == 12.0,
          "stepped region_id: id 1 carries the INCLUDE's normal and prism depth");
  }
  // Out of range in both directions is a null, not a silently wrong region: there is
  // no include 2 here, and 0 is not a 1-based id.
  CHECK(job_include_region(j.lattice.regions, 2) == nullptr,
        "stepped region_id: an id past the last include resolves to nothing");
  CHECK(job_include_region(j.lattice.regions, 0) == nullptr,
        "stepped region_id: 0 is not a 1-based include id");

  // And with no excludes the two agree, which is why this went unnoticed.
  {
    const JobDescription k = parse_job(lat(
        "{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": [\n"
        "  { \"role\": \"include\", \"kind\": \"face\", \"geometry\": { "
        "\"origin\": [18,0,8], \"normal\": [0,1,0], \"half_u_mm\": 6.0, "
        "\"half_w_mm\": 6.0, \"depth_mm\": 12.0 } } ] }"));
    CHECK(job_include_region(k.lattice.regions, 1) == &k.lattice.regions[0],
          "stepped region_id: with no excludes, id 1 IS regions[0]");
  }
}

// --- lattice.regions roles (task lattice-page-core-hookup stage 1, H1e) ------
static void test_lattice_regions() {
  auto lat = [](const std::string& body) {
    return mutate("\"mesh_prefix\": \"variant\" }",
                  "\"mesh_prefix\": \"variant\" },\n  \"lattice\": " + body);
  };
  const std::string bolt_geom =
      "\"geometry\": { \"axis_point\": [1,2,3], \"axis_dir\": [0,0,1], "
      "\"radius_mm\": 4.0, \"half_length_mm\": 6.0 }";
  const std::string face_geom =
      "\"geometry\": { \"origin\": [0,0,0], \"normal\": [1,0,0], "
      "\"half_u_mm\": 10.0, \"half_w_mm\": 8.0, \"depth_mm\": 5.0 }";
  // Valid: one include bolt + one exclude face.
  {
    const JobDescription j = parse_job(lat(
        "{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": [\n"
        "  { \"role\": \"include\", \"kind\": \"bolt\", " + bolt_geom + " },\n"
        "  { \"role\": \"exclude\", \"kind\": \"face\", " + face_geom + " } ] }"));
    CHECK(j.lattice.regions.size() == 2, "regions: two entries parsed");
    CHECK(j.lattice.regions[0].role == "include" &&
              j.lattice.regions[0].kind == "bolt" &&
              j.lattice.regions[0].radius_mm == 4.0 &&
              j.lattice.regions[0].half_length_mm == 6.0,
          "regions: include bolt fields");
    CHECK(j.lattice.regions[1].role == "exclude" &&
              j.lattice.regions[1].kind == "face" &&
              j.lattice.regions[1].depth_mm == 5.0,
          "regions: exclude face fields");
  }
  // No regions key => empty (byte-identical whole-part lattice).
  {
    const JobDescription j =
        parse_job(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7 }"));
    CHECK(j.lattice.regions.empty(), "regions: absent => empty");
  }
  // H1e — a malformed ROLE is refused, never defaulted.
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
                    "{ \"role\": \"solid\", \"kind\": \"bolt\", " + bolt_geom +
                    " } ] }"),
                "regions: unknown role refused");
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
                    "{ \"role\": \"include\", \"kind\": \"sphere\", " + bolt_geom +
                    " } ] }"),
                "regions: unknown kind refused");
  // H1e — reject_unknown_keys still rejects at every level.
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
                    "{ \"role\": \"include\", \"kind\": \"bolt\", \"extra\": 1, " +
                    bolt_geom + " } ] }"),
                "regions: unknown region key refused");
  check_rejects(
      lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
          "{ \"role\": \"include\", \"kind\": \"bolt\", \"geometry\": { "
          "\"axis_point\": [1,2,3], \"axis_dir\": [0,0,1], \"radius_mm\": 4.0, "
          "\"half_length_mm\": 6.0, \"taper\": 1 } } ] }"),
      "regions: unknown geometry key refused");
  // Degenerate extents refused (a zero-extent region marks nothing — a config
  // mistake, not a silent no-op).
  check_rejects(
      lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
          "{ \"role\": \"exclude\", \"kind\": \"bolt\", \"geometry\": { "
          "\"axis_point\": [1,2,3], \"axis_dir\": [0,0,1], \"radius_mm\": 0, "
          "\"half_length_mm\": 6.0 } } ] }"),
      "regions: zero radius refused");
  check_rejects(
      lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
          "{ \"role\": \"exclude\", \"kind\": \"bolt\", \"geometry\": { "
          "\"axis_point\": [1,2,3], \"axis_dir\": [0,0,0], \"radius_mm\": 4, "
          "\"half_length_mm\": 6.0 } } ] }"),
      "regions: zero axis_dir refused");
  // Missing geometry / role refused.
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
                    "{ \"role\": \"include\", \"kind\": \"bolt\" } ] }"),
                "regions: missing geometry refused");
  check_rejects(lat("{ \"cell_mm\": 5, \"strut_radius_mm\": 0.7, \"regions\": ["
                    "{ \"kind\": \"bolt\", " + bolt_geom + " } ] }"),
                "regions: missing role refused");
}

// --- lattice x grading coupling (task lattice-page-core-hookup stage 4) ------
static void test_lattice_grading_coupling() {
  auto both = [](const std::string& lat_body) {
    return mutate(
        "\"mesh_prefix\": \"variant\" }",
        "\"mesh_prefix\": \"variant\" },\n  \"lattice\": " + lat_body +
            ",\n  \"grading\": { \"cell_mm\": 4.0, "
            "\"min_extrudable_width_mm\": 0.4 }");
  };
  // With a grading block the lattice block carries NO uniform geometry: the
  // graded run derives cell + radii from the run's own field.
  {
    const JobDescription j = parse_job(both("{ \"topology\": \"octet\" }"));
    CHECK(j.lattice.present && j.grading.present,
          "grading+lattice: both blocks parse");
    CHECK(j.lattice.cell_mm == 0.0 && j.lattice.strut_radius_mm == 0.0,
          "grading+lattice: no uniform geometry carried");
  }
  // A uniform cell/radius alongside grading is REFUSED (conflict), never
  // silently ignored.
  check_rejects(both("{ \"cell_mm\": 5.0 }"),
                "grading+lattice: cell_mm refused with grading");
  check_rejects(both("{ \"strut_radius_mm\": 0.7 }"),
                "grading+lattice: strut_radius_mm refused with grading");
  // Without grading the uniform geometry stays REQUIRED (unchanged).
  check_rejects(
      mutate("\"mesh_prefix\": \"variant\" }",
             "\"mesh_prefix\": \"variant\" },\n  \"lattice\": { \"topology\": "
             "\"octet\" }"),
      "lattice alone: cell_mm still required");
}

int main() {
  test_valid_baseline();
  test_demo_fixture();
  test_underscore_comments();
  test_unknown_keys();
  test_missing_required();
  test_types_and_values();
  test_malformed();
  test_clearances();
  test_clearances_manual();
  test_wall_loops();
  test_pad_mm();
  test_point_offset_mm();
  test_lattice_block();
  test_grading_block();
  test_growth_requires_a_stated_layer_height();
  test_organic_scale_and_gates();
  test_warm_start_block();
  test_calm_block();
  test_plsm_step_and_ramp_keys();
  test_mode_analyze();
  test_lattice_regions();
  test_a_stated_frame_must_lie_in_the_face_plane();
  test_a_topology_id_says_why_it_is_refused();
  test_the_two_topology_keys_must_agree();
  test_a_stepped_cell_names_the_include_not_the_nth_region();
  test_lattice_grading_coupling();

  if (g_failures == 0) {
    std::printf("job schema (M6.2): all %d checks passed\n", g_checks);
    return 0;
  }
  std::fprintf(stderr, "job schema (M6.2): %d of %d checks FAILED\n",
               g_failures, g_checks);
  return 1;
}
