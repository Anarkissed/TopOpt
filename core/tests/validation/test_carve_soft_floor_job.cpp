// THE SOFT FLOOR FROM THE JOB (stage 7 step 10c, his 12-09 "yes"; the app's switch): a carve_path job of Topology
// Optimization with "carve.soft_floor": true runs with the soft floor ON, as the dev door's `--soft-floor on` does
// (carve_mode_job hands it to the engine: to_carve_job.inc), and a redo of one of its steps keeps it (the run's own,
// read from its recipe). Before this, the job path never read the key: job.cpp refused it as "not in this build".
//
// The part is made here: the L bracket of test_carve_random_start (an upright held on its back face, an arm loaded on
// its top face, both plates kept), in a design box wider than the part, at grid 16, one step. Through carve_mode_job,
// the app's own door; checked on the written files:
//   1 the run's record (run.json) says "soft_floor": true and the run is done;
//   2 the start's carve.json says the soft floor is on with the part's own band (a tenth of the box's shortest side,
//     never under 2 cubes; not a band given), and its recipe carries it for a redo;
//   3 the redo of that step (carve.soft_floor not stated) keeps the run's soft floor: on in its record and in its
//     carve.json, the same band;
//   4 the same job with the soft floor off: no soft floor in carve.json, off in the recipe and the record;
//   5 a redo that STATES another soft floor than its run's (off over the run on, on over the run off): the run's value
//     in its record, the run's setup_hash, and the run's soft floor run (in its carve.json, or not).
// The refusals (Generative Design with the soft floor; the soft floor without a design box) and the setup fingerprint
// on and off are test_job_carve's (job_schema_carve). Seconds.

#include "topopt/carve.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/plsm.hpp"
#include "topopt/settings.hpp"
#include "topopt/stl.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <tuple>
#include <utility>

#include <unistd.h>  // getpid

namespace fs = std::filesystem;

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

// ── the part: test_carve_random_start's L bracket, each face one flat patch written in order ────────────────────
// x across (W wide), y out from the wall, z up. 0 back (y = 0, the anchor), 1 upright front, 2 and 3 the sides (the
// L), 4 foot, 5 under the arm, 6 arm end, 7 arm top (z = H, the load).
constexpr double W = 16.0, T = 4.0, H = 32.0, L = 32.0, BOX_W = 24.0;
constexpr double X0 = -W / 2, X1 = W / 2;

struct MeshMaker {
  topopt::TriangleMesh m;
  std::map<std::tuple<double, double, double>, int> index;
  int v(double x, double y, double z) {
    const auto k = std::make_tuple(x, y, z);
    const auto it = index.find(k);
    if (it != index.end()) return it->second;
    const int i = static_cast<int>(m.vertices.size());
    m.vertices.push_back(topopt::Vec3{x, y, z});
    index[k] = i;
    return i;
  }
  void tri(int a, int b, int c, double ox, double oy, double oz) {
    const topopt::Vec3 &pa = m.vertices[a], &pb = m.vertices[b], &pc = m.vertices[c];
    const double ux = pb.x - pa.x, uy = pb.y - pa.y, uz = pb.z - pa.z;
    const double wx = pc.x - pa.x, wy = pc.y - pa.y, wz = pc.z - pa.z;
    const double nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
    if (nx * ox + ny * oy + nz * oz < 0) std::swap(b, c);
    m.triangles.push_back({a, b, c});
  }
  void quad(const std::array<int, 4>& q, double ox, double oy, double oz) {
    tri(q[0], q[1], q[2], ox, oy, oz);
    tri(q[0], q[2], q[3], ox, oy, oz);
  }
};

static topopt::TriangleMesh l_bracket() {
  MeshMaker k;
  k.quad({k.v(X0, 0, 0), k.v(X1, 0, 0), k.v(X1, 0, H), k.v(X0, 0, H)}, 0, -1, 0);                  // 0 back
  k.quad({k.v(X0, T, 0), k.v(X1, T, 0), k.v(X1, T, H - T), k.v(X0, T, H - T)}, 0, 1, 0);          // 1 upright front
  for (const double x : {X0, X1}) {                                                                // 2, 3 the sides
    const double o = x < 0 ? -1.0 : 1.0;
    const int a = k.v(x, 0, 0), b = k.v(x, T, 0), c = k.v(x, T, H - T), d = k.v(x, L, H - T), e = k.v(x, L, H),
              f = k.v(x, 0, H);
    k.tri(a, b, c, o, 0, 0);
    k.tri(a, c, f, o, 0, 0);
    k.tri(f, c, d, o, 0, 0);
    k.tri(f, d, e, o, 0, 0);
  }
  k.quad({k.v(X0, 0, 0), k.v(X1, 0, 0), k.v(X1, T, 0), k.v(X0, T, 0)}, 0, 0, -1);                  // 4 foot
  k.quad({k.v(X0, T, H - T), k.v(X1, T, H - T), k.v(X1, L, H - T), k.v(X0, L, H - T)}, 0, 0, -1);  // 5 under the arm
  k.quad({k.v(X0, L, H - T), k.v(X1, L, H - T), k.v(X1, L, H), k.v(X0, L, H)}, 0, 1, 0);          // 6 arm end
  k.quad({k.v(X0, 0, H), k.v(X1, 0, H), k.v(X1, L, H), k.v(X0, L, H)}, 0, 0, 1);                  // 7 arm top: load
  return k.m;
}

// A carve job of the bracket: `mode`, the carve block and the extra root text given.
static std::string job_text(const std::string& mode, const std::string& carve, const std::string& extra = "") {
  char b[2048];
  std::snprintf(b, sizeof(b), R"({
  "model": "lbracket.stl", "material": "PLA", "mode": "%s", "resolution": 16,
  "output": {"report": "report.json", "mesh_format": "stl", "mesh_prefix": "variant", "smooth_factor": 2,
             "project_cad_faces": true},
  "plsm": {"enabled": true},
  "bake_build_orientation": "off",
  "design_box": {"min": [%.1f, 0.0, 0.0], "max": [%.1f, 32.0, 32.0]},
  "keep_regions": [{"shape": "box", "min": [-8.0, 0.0, 0.0], "max": [8.0, 4.0, 32.0]},
                   {"shape": "box", "min": [-8.0, 0.0, 28.0], "max": [8.0, 32.0, 32.0]}],
  "loads": {"minimize_plastic": true, "layer_height_mm": 0.2, "build_dir": [0.0, 0.0, 1.0],
            "anchor_face_ids": [0], "groups": [{"face_ids": [7], "force": [0.0, 0.0, -100.0]}]},
  "carve": %s%s
})", mode.c_str(), -BOX_W / 2, BOX_W / 2, carve.c_str(), extra.c_str());
  return b;
}

static std::string read_text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
// the number after "key": in `text` from `from` on; NAN when absent
static double num_after(const std::string& text, const std::string& key, std::size_t from = 0) {
  const std::size_t at = text.find("\"" + key + "\": ", from);
  if (at == std::string::npos) return NAN;
  return std::strtod(text.c_str() + at + key.size() + 4, nullptr);
}
static bool has(const std::string& text, const std::string& s) { return text.find(s) != std::string::npos; }
// a record's setup_hash ("none" when absent)
static std::string setup_hash(const std::string& rec) {
  const std::size_t at = rec.find("\"setup_hash\": \"");
  return at == std::string::npos ? std::string("none") : rec.substr(at + 15, 16);
}

int main() {
  const fs::path dir = fs::temp_directory_path() / ("carve_soft_floor_job_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  topopt::write_stl_file((dir / "lbracket.stl").string(), l_bracket());
  const topopt::MaterialLibrary materials = topopt::load_materials_file(MATERIALS_JSON_PATH);
  const topopt::SettingsRules rules = topopt::load_settings_rules_file(SETTINGS_RULES_PATH);
  const std::string runs = (dir / "runs").string();
  int n = 0;
  // one job through carve_mode_job, the app's door; false (said on stderr) when it threw
  auto run = [&](const std::string& text) {
    const std::string file = "job" + std::to_string(++n) + ".json";
    std::ofstream(dir / file) << text;
    try {
      topopt::CarveModeAsk ask;
      ask.runs_dir = runs;
      ask.threads = 2;
      (void)topopt::carve_mode_job(topopt::load_job_file((dir / file).string()), dir.string(), materials, rules, ask);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "%s threw: %s\n", file.c_str(), e.what());
      return false;
    }
    return true;
  };
  const std::string path_on =
      R"({"run": "on", "process": "topology_optimization", "role": "preview", "rungs": [0.8], "soft_floor": true})";
  const std::string path_off =
      R"({"run": "off", "process": "topology_optimization", "role": "preview", "rungs": [0.8]})";

  // 1, 2 the job with the soft floor on
  CHECK(run(job_text("carve_path", path_on)), "a Topology Optimization job with the soft floor on runs");
  const std::string rec_on = read_text(dir / "runs" / "on" / "run.json");
  const std::string cj_on = read_text(dir / "runs" / "on" / "start0" / "carve.json");
  CHECK(has(rec_on, "\"soft_floor\": true") && has(rec_on, "\"state\": \"done\""),
        "its record: \"soft_floor\": true, the run done");
  const double h = num_after(cj_on, "voxel_mm");
  const double band = num_after(cj_on, "band_mm", cj_on.find("\"soft_floor\": {"));
  const double want = topopt::soft_floor_band_for_box(topopt::Vec3{-BOX_W / 2, 0.0, 0.0}, topopt::Vec3{BOX_W / 2, 32.0, 32.0}, h);
  std::fprintf(stderr, "soft floor on: cube %.4f mm, band %.4f mm (the part's own: %.4f mm)\n", h, band, want);
  CHECK(has(cj_on, "\"soft_floor\": {\"band_mm\": ") && has(cj_on, "\"band_given\": false"),
        "its carve.json: the soft floor on, the part's own band (not a band given)");
  // (the cube is read from carve.json's six decimals, so the part's own band is matched to 1e-5 mm)
  CHECK(h > 0 && std::fabs(band - want) <= 1e-5, "the band is a tenth of the box's shortest side, 2 cubes or more");
  CHECK(has(cj_on, "\"soft_floor\": true, \"soft_floor_band_mm\": ") &&
            std::fabs(num_after(cj_on, "soft_floor_band_mm") - band) <= 1e-12 * band,
        "its recipe carries the soft floor and its band, for a redo");
  CHECK(has(cj_on, "\"rung\": 0"), "the step was made");

  // 3 the redo of that step, the soft floor not stated: the run's own
  CHECK(run(job_text("carve_redo", R"({"run": "redo"})", R"(, "input": {"run": "on", "step": 0})")),
        "the redo of the step runs");
  const std::string rec_redo = read_text(dir / "runs" / "redo" / "run.json");
  const std::string cj_redo = read_text(dir / "runs" / "redo" / "start0" / "carve.json");
  CHECK(has(rec_redo, "\"soft_floor\": true") && has(rec_redo, "\"state\": \"done\""),
        "the redo's record: the run's soft floor (on), the redo done");
  CHECK(has(cj_redo, "\"soft_floor\": {\"band_mm\": ") &&
            std::fabs(num_after(cj_redo, "band_mm", cj_redo.find("\"soft_floor\": {")) - band) <= 1e-12 * band,
        "the redo's carve.json: the soft floor on, with the run's band");

  // 4 the same job with the soft floor off
  CHECK(run(job_text("carve_path", path_off)), "the same job with the soft floor off runs");
  const std::string rec_off = read_text(dir / "runs" / "off" / "run.json");
  const std::string cj_off = read_text(dir / "runs" / "off" / "start0" / "carve.json");
  CHECK(has(rec_off, "\"soft_floor\": false") && !has(cj_off, "\"soft_floor\": {") &&
            has(cj_off, "\"soft_floor\": false, \"soft_floor_band_mm\": 0"),
        "off: off in the record and the recipe, no soft floor in carve.json");

  // 5 a redo that states another soft floor than its run's: the run's value, recorded, hashed and run (B2: a redo
  // takes carve.soft_floor from its run; carve_redo_job runs the run's recipe)
  CHECK(run(job_text("carve_redo", R"({"run": "redo_off", "soft_floor": false})", R"(, "input": {"run": "on", "step": 0})")),
        "a redo stating the soft floor off over a run made with it runs");
  const std::string rec_r2 = read_text(dir / "runs" / "redo_off" / "run.json");
  const std::string cj_r2 = read_text(dir / "runs" / "redo_off" / "start0" / "carve.json");
  CHECK(has(rec_r2, "\"soft_floor\": true") && setup_hash(rec_r2) == setup_hash(rec_on) && setup_hash(rec_on) != "none",
        "  its record: the run's soft floor (on) and the run's setup_hash");
  CHECK(has(cj_r2, "\"soft_floor\": {\"band_mm\": ") &&
            std::fabs(num_after(cj_r2, "band_mm", cj_r2.find("\"soft_floor\": {")) - band) <= 1e-12 * band,
        "  it ran the run's: the soft floor on in its carve.json, with the run's band");
  CHECK(run(job_text("carve_redo", R"({"run": "redo_on", "soft_floor": true})", R"(, "input": {"run": "off", "step": 0})")),
        "a redo stating the soft floor on over a run made without it runs");
  const std::string rec_r3 = read_text(dir / "runs" / "redo_on" / "run.json");
  const std::string cj_r3 = read_text(dir / "runs" / "redo_on" / "start0" / "carve.json");
  CHECK(has(rec_r3, "\"soft_floor\": false") && setup_hash(rec_r3) == setup_hash(rec_off) &&
            setup_hash(rec_off) != setup_hash(rec_on),
        "  its record: the run's soft floor (off) and the run's setup_hash");
  CHECK(has(rec_r3, "\"state\": \"done\"") && !has(cj_r3, "\"soft_floor\": {"),
        "  it ran the run's: no soft floor in its carve.json");

  fs::remove_all(dir);
  std::printf("carve_soft_floor_job: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
