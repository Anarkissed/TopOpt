// THE FINISH'S CHECK CODE (release 30; his decision via #362, 12-12: "Its strength check stopped early" goes, the
// engine gives a machine code the app acts on). When the finish's full check gives no reading, carve.json says why in
// "check_code" (carve_words.hpp section 3), decided by the exception's type and the check's own result fields; absent
// when the check read normally. THE CONTRACT (#362 12-12, step 21's review): the app reads carve.json only when
// run.json exists, so a finish with any check_code still writes run.json AND carve.json; when even the records
// cannot be written, the run ends with "Free space, then run again" (the CLI's last MESSAGE line, the worker's failure
// block).
//
// The part is made here: test_carve_random_start's L bracket, grid 16. A Generative Design final (seed 0, one step)
// is the input; each finish of its step runs through carve_mode_job, the app's own door, and is checked on the
// written files:
//   absent        the check itself: no check_code; run.json and carve.json written; the reason has no "stopped early"
//   free_space    (a) for real: the check's folder cannot be written (it is a read-only folder the finish cannot
//                 clear), so analyze_job's own report write fails (JobWriteError); (b) fields.bin cannot be written
//                 (FieldsWriteError). The reason is "Free space, then run again" alone; the big files are given back
//                 (no finished.stl, no finished_check/, no finished.fill.f64, no design.bin)
//   out_of_memory std::bad_alloc inside the check; no design.bin (its own check would need the same room)
//   check_shape_unusable  (a) the check returns with no printed grams (its own result); (b) JobShapeError
//   engine_fault  any other refusal (a JobError: the file not watertight)
//   each code: passes false, no strength sentence, run.json "done" with passes false and carve.json's reason;
//   the records themselves: carve.json cannot be written -> the run ends with "Free space, then run again" and
//   run.json says "failed"; neither carve.json nor run.json can be written -> the same sentence.
// A stand-in for the check (CarveFinishAsk::check_stand_in, TEST ONLY) gives each code its cause; free_space (a) and
// absent run the check itself. Seconds.

#include "topopt/carve.hpp"
#include "topopt/fields.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/settings.hpp"
#include "topopt/stl.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <string>
#include <tuple>
#include <utility>

#include <unistd.h>  // getpid, geteuid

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
static bool has(const std::string& text, const std::string& s) { return text.find(s) != std::string::npos; }
// the string after the LAST "key": " in `text` (the record's own, after every nested one)
static std::string last_str(const std::string& text, const std::string& key) {
  const std::size_t at = text.rfind("\"" + key + "\": \"");
  if (at == std::string::npos) return "(none)";
  const std::size_t from = at + key.size() + 5;
  return text.substr(from, text.find('"', from) - from);
}

int main() {
  const fs::path dir = fs::temp_directory_path() / ("carve_check_code_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  topopt::write_stl_file((dir / "lbracket.stl").string(), l_bracket());
  const topopt::MaterialLibrary materials = topopt::load_materials_file(MATERIALS_JSON_PATH);
  const topopt::SettingsRules rules = topopt::load_settings_rules_file(SETTINGS_RULES_PATH);
  const std::string runs = (dir / "runs").string();
  int n = 0;
  std::string said;  // the last throw's one sentence on screen (carve_words.hpp carve_screen_sentence); "" = no throw
  auto run = [&](const std::string& text, std::function<topopt::AnalyzeJobResult()> stand_in = nullptr) {
    const std::string file = "job" + std::to_string(++n) + ".json";
    std::ofstream(dir / file) << text;
    said.clear();
    try {
      topopt::CarveModeAsk ask;
      ask.runs_dir = runs;
      ask.threads = 2;
      ask.finish_check_stand_in = std::move(stand_in);
      (void)topopt::carve_mode_job(topopt::load_job_file((dir / file).string()), dir.string(), materials, rules, ask);
    } catch (const std::exception& e) {
      said = topopt::carve_screen_sentence(e);
      std::fprintf(stderr, "%s threw (on screen \"%s\"): %s\n", file.c_str(), said.c_str(), e.what());
      return false;
    }
    return true;
  };
  // the input: a Generative Design final, seed 0, one step
  CHECK(run(job_text("carve_path", R"({"run": "in", "process": "generative_design", "role": "final", "starts": 1,
            "start_seeds": [0], "rungs": [0.9]})")),
        "the input run (Generative Design, one step) runs");
  CHECK(fs::exists(dir / "runs" / "in" / "start0" / "rung0.stl"), "the input step's file is written");
  auto finish = [&](const std::string& id, std::function<topopt::AnalyzeJobResult()> stand_in = nullptr) {
    return run(job_text("carve_finish", "{\"run\": \"" + id + "\"}",
                        R"(, "input": {"run": "in", "start": 0, "step": 0}, "finish": {"round_box": "off"})"),
               std::move(stand_in));
  };
  struct Rec {
    bool run_json = false, carve_json = false;
    std::string rec, cj;
  };
  auto records = [&](const std::string& id) {
    Rec r;
    r.run_json = fs::exists(dir / "runs" / id / "run.json");
    r.carve_json = fs::exists(dir / "runs" / id / "start0" / "carve.json");
    r.rec = read_text(dir / "runs" / id / "run.json");
    r.cj = read_text(dir / "runs" / id / "start0" / "carve.json");
    return r;
  };
  const std::string kStopped = topopt::kCarveCheckStoppedEarly;
  // every code: the contract (run.json and carve.json written, the code in carve.json), passes false, no strength
  // sentence, run.json done with carve.json's passes and reason
  auto coded = [&](const std::string& id, const std::string& code, const char* what) {
    const Rec r = records(id);
    std::fprintf(stderr, "%s: run.json %d, carve.json %d, check_code \"%s\", reason \"%s\"\n", id.c_str(), r.run_json,
                 r.carve_json, last_str(r.cj, "check_code").c_str(), last_str(r.cj, "reason").c_str());
    const std::string m = std::string(what) + ": run.json and carve.json written, check_code \"" + code + "\"";
    CHECK(r.run_json && r.carve_json && has(r.cj, "\"check_code\": \"" + code + "\""), m.c_str());
    CHECK(has(r.cj, "\"passes\": false") && !has(r.cj, kStopped) && !has(r.cj, "\"reason\": \"Holds "),
          (std::string(what) + ": passes false, no strength sentence").c_str());
    CHECK(has(r.rec, "\"state\": \"done\"") && has(r.rec, "\"passes\": false") &&
              last_str(r.rec, "reason") == last_str(r.cj, "reason"),
          (std::string(what) + ": run.json done, passes false, carve.json's reason").c_str());
    return r;
  };
  auto throws = [](auto make) {
    return std::function<topopt::AnalyzeJobResult()>([make]() -> topopt::AnalyzeJobResult { throw make(); });
  };

  // ── absent: the check itself ──
  CHECK(finish("f_ok"), "the finish with the check itself runs");
  {
    const Rec r = records("f_ok");
    std::fprintf(stderr, "f_ok: passes %s, reason \"%s\"\n", has(r.cj, "\"passes\": true") ? "true" : "false",
                 last_str(r.cj, "reason").c_str());
    // the key, never the bare word: the record holds the input step's file by its full path, and this test's own
    // folder is named carve_check_code_<pid>
    CHECK(r.run_json && r.carve_json && !has(r.cj, "\"check_code\":") && !has(r.cj, kStopped),
          "absent: the check read normally: no check_code; run.json and carve.json written");
    CHECK(has(r.rec, "\"state\": \"done\"") && fs::exists(dir / "runs" / "f_ok" / "start0" / "finished.stl"),
          "absent: run.json done, the finished file kept");
  }

  // ── free_space (a), for real: the check's folder is read-only and holds a file, so the finish cannot clear it ──
  if (::geteuid() != 0) {
    const fs::path chk = dir / "runs" / "f_space" / "start0" / "finished_check";
    fs::create_directories(chk);
    std::ofstream(chk / "left.txt") << "x";
    fs::permissions(chk, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    CHECK(finish("f_space"), "free_space (a): the finish runs to its record");
    fs::permissions(chk, fs::perms::owner_all, fs::perm_options::replace);
    const Rec r = coded("f_space", topopt::kCarveCheckFreeSpace, "free_space (a), the check's folder not writable");
    CHECK(last_str(r.cj, "reason") == topopt::kCarveFreeSpace, "free_space: the reason is \"Free space, then run again\"");
    const fs::path s0 = dir / "runs" / "f_space" / "start0";
    CHECK(!fs::exists(s0 / "finished.stl") && !fs::exists(s0 / "finished.fill.f64") && !fs::exists(s0 / "design.bin"),
          "free_space: the big files given back (no finished.stl, no finished.fill.f64, no design.bin)");
  } else {
    std::fprintf(stderr, "free_space (a) skipped: running as root, every folder is writable\n");
  }
  // ── free_space (b): fields.bin cannot be written ──
  CHECK(finish("f_fields", throws([] { return topopt::FieldsWriteError("failed writing fields file: x.part"); })),
        "free_space (b): the finish runs to its record");
  coded("f_fields", topopt::kCarveCheckFreeSpace, "free_space (b), fields.bin not written");

  // ── out_of_memory ──
  CHECK(finish("f_mem", throws([] { return std::bad_alloc(); })), "out_of_memory: the finish runs to its record");
  {
    const Rec r = coded("f_mem", topopt::kCarveCheckOutOfMemory, "out_of_memory, std::bad_alloc in the check");
    CHECK(last_str(r.cj, "reason").find(topopt::kCarveFreeSpace) == std::string::npos &&
              !fs::exists(dir / "runs" / "f_mem" / "start0" / "design.bin"),
          "out_of_memory: no free-space sentence; no design.bin");
  }

  // ── check_shape_unusable: (a) by the check's own result (no printed grams), (b) by its type ──
  CHECK(finish("f_shape", [] { return topopt::AnalyzeJobResult{}; }), "check_shape_unusable (a): runs to its record");
  coded("f_shape", topopt::kCarveCheckShapeUnusable, "check_shape_unusable (a), no printed grams");
  CHECK(finish("f_shape2", throws([] {
          return topopt::JobShapeError("analyze: fixture faces tagged no voxels (resolution too coarse for the "
                                       "selected faces?)");
        })),
        "check_shape_unusable (b): runs to its record");
  coded("f_shape2", topopt::kCarveCheckShapeUnusable, "check_shape_unusable (b), JobShapeError");

  // ── engine_fault ──
  CHECK(finish("f_fault", throws([] { return topopt::JobError("analyze: model tessellation is not watertight: x"); })),
        "engine_fault: the finish runs to its record");
  coded("f_fault", topopt::kCarveCheckEngineFault, "engine_fault, a JobError");

  // ── the records themselves (free_space when even they cannot be written) ──
  if (::geteuid() != 0) {
    // carve.json cannot be written (the start's folder made read-only while the check runs): the run ends with the
    // free-space sentence and run.json says "failed"
    const fs::path s0 = dir / "runs" / "f_nocj" / "start0";
    CHECK(!finish("f_nocj", [s0]() -> topopt::AnalyzeJobResult {
            fs::permissions(s0, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
            throw topopt::FieldsWriteError("failed writing fields file: x.part");
          }) && said == topopt::kCarveFreeSpace,
          "carve.json not writable: the run ends with \"Free space, then run again\"");
    fs::permissions(s0, fs::perms::owner_all, fs::perm_options::replace);
    const Rec r = records("f_nocj");
    CHECK(r.run_json && has(r.rec, "\"state\": \"failed\"") && !r.carve_json,
          "carve.json not writable: run.json written (failed), no part-written carve.json");
    // neither carve.json nor run.json can be written: the same sentence (the CLI's last MESSAGE line)
    const fs::path rd = dir / "runs" / "f_none";
    CHECK(!finish("f_none", [rd]() -> topopt::AnalyzeJobResult {
            fs::permissions(rd / "start0", fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
            fs::permissions(rd, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
            throw topopt::FieldsWriteError("failed writing fields file: x.part");
          }) && said == topopt::kCarveFreeSpace,
          "neither record writable: the run ends with \"Free space, then run again\"");
    fs::permissions(rd, fs::perms::owner_all, fs::perm_options::replace);
    fs::permissions(rd / "start0", fs::perms::owner_all, fs::perm_options::replace);
    CHECK(has(read_text(rd / "run.json"), "\"state\": \"running\"") && !fs::exists(rd / "run.json.part"),
          "neither record writable: run.json stays as last written (running), no part-written record");
  }

  fs::remove_all(dir);
  std::printf("carve_check_code: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
