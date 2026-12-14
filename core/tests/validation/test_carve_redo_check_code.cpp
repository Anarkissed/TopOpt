// THE REDO'S CHECK CODE (release 30; his decision via #362, 12-12: "Its strength check stopped early" goes, the engine
// gives a machine code the app acts on; the reviewer 12-13: the redo's pick gets the same check_code path as the
// finish). When the full check of the redo's matched frame gives no reading, carve.json's "redo" record says why in
// "check_code", right after "reason", decided by the finish's own function (finish_check_code: the exception's type)
// or the check's own result (no printed grams); absent when the check read normally. The reason on screen is the
// finish's for that code: "Free space, then run again" alone for free_space, no strength sentence for the others; the
// redo does not pass. THE CONTRACT (#362 12-12): the app reads carve.json only when run.json exists, so every code
// still writes run.json ("done", passes false, carve.json's reason) and carve.json (with the code).
//
// The part is made here: test_carve_check_code's L bracket, grid 16. A Topology Optimization preview (one step) is the
// input; each redo of its step runs through carve_mode_job, the app's own door, and is checked on the written files:
//   absent        a pick at the step's end, the check itself: no check_code, no "stopped early"
//   free_space    (a) for real: the step's check folder (rung0_check) is read-only and holds a file, so analyze_job's
//                 own write fails (JobWriteError); (b) fields.bin cannot be written (FieldsWriteError). The reason is
//                 "Free space, then run again" alone
//   out_of_memory std::bad_alloc inside the check
//   check_shape_unusable  the check returns with no printed grams (its own result)
//   engine_fault  any other refusal (a JobError: the file not watertight); and once on a pick BETWEEN step ends (the
//                 frame's own check, check_frames every_frame), so the code kept on a frame is the one written
// A stand-in for the check (CarveModeAsk::redo_check_stand_in, TEST ONLY) gives each code its cause; absent and
// free_space (a) run the check itself. A few minutes.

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
#include <regex>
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
// the string after the LAST "key": " in `text`
static std::string last_str(const std::string& text, const std::string& key) {
  const std::size_t at = text.rfind("\"" + key + "\": \"");
  if (at == std::string::npos) return "(none)";
  const std::size_t from = at + key.size() + 5;
  return text.substr(from, text.find('"', from) - from);
}
// carve.json's redo record (to_carve.inc: it stands between the rungs and "first_split"); "" when there is none
static std::string redo_block(const std::string& cj) {
  const std::size_t a = cj.find("\"redo\": {\"preview_run\"");
  if (a == std::string::npos) return "";
  const std::size_t b = cj.find(",\n  \"first_split\"", a);
  return cj.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

int main() {
  const fs::path dir = fs::temp_directory_path() / ("carve_redo_check_code_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  topopt::write_stl_file((dir / "lbracket.stl").string(), l_bracket());
  const topopt::MaterialLibrary materials = topopt::load_materials_file(MATERIALS_JSON_PATH);
  const topopt::SettingsRules rules = topopt::load_settings_rules_file(SETTINGS_RULES_PATH);
  const std::string runs = (dir / "runs").string();
  int n = 0;
  auto run = [&](const std::string& text, std::function<topopt::AnalyzeJobResult()> stand_in = nullptr) {
    const std::string file = "job" + std::to_string(++n) + ".json";
    std::ofstream(dir / file) << text;
    try {
      topopt::CarveModeAsk ask;
      ask.runs_dir = runs;
      ask.threads = 2;
      ask.redo_check_stand_in = std::move(stand_in);
      (void)topopt::carve_mode_job(topopt::load_job_file((dir / file).string()), dir.string(), materials, rules, ask);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "%s threw (on screen \"%s\"): %s\n", file.c_str(), topopt::carve_screen_sentence(e).c_str(),
                   e.what());
      return false;
    }
    return true;
  };
  // the input: a Topology Optimization preview, one step (a Generative Design run is never redone)
  CHECK(run(job_text("carve_path", R"({"run": "in", "process": "topology_optimization", "role": "preview",
            "rungs": [0.8]})")),
        "the input run (Topology Optimization preview, one step) runs");
  const std::string cj_in = read_text(dir / "runs" / "in" / "start0" / "carve.json");
  CHECK(fs::exists(dir / "runs" / "in" / "start0" / "rung0.fill.f64") || has(cj_in, "\"rung\": 0"),
        "the input step was made");
  // a frame of the input between its step's ends (round 1 is always one: a frame at round 1 and every snap_every)
  int mid_round = -1;
  {
    std::smatch m;
    if (std::regex_search(cj_in, m, std::regex(R"(\{"step": 0, "round": (\d+), "end": false)")))
      mid_round = std::stoi(m[1].str());
  }
  CHECK(mid_round > 0, "the input has a frame between its step's ends");
  auto redo = [&](const std::string& id, const std::string& round,
                  std::function<topopt::AnalyzeJobResult()> stand_in = nullptr) {
    return run(job_text("carve_redo", "{\"run\": \"" + id + "\"}",
                        ", \"input\": {\"run\": \"in\", \"step\": 0" + (round.empty() ? std::string() : ", \"round\": " + round) +
                            "}"),
               std::move(stand_in));
  };
  struct Rec {
    bool run_json = false, carve_json = false;
    std::string rec, cj, rb;
  };
  auto records = [&](const std::string& id) {
    Rec r;
    r.run_json = fs::exists(dir / "runs" / id / "run.json");
    r.carve_json = fs::exists(dir / "runs" / id / "start0" / "carve.json");
    r.rec = read_text(dir / "runs" / id / "run.json");
    r.cj = read_text(dir / "runs" / id / "start0" / "carve.json");
    r.rb = redo_block(r.cj);
    return r;
  };
  const std::string kStopped = topopt::kCarveCheckStoppedEarly;
  // every code: the contract (run.json and carve.json written; the code in the redo's record, right after its
  // reason), passes false, no strength sentence, no "stopped early", run.json done with the redo's passes and reason
  auto coded = [&](const std::string& id, const std::string& code, const char* what) {
    const Rec r = records(id);
    const std::string reason = last_str(r.rb, "reason");
    std::fprintf(stderr, "%s: run.json %d, carve.json %d, redo check_code \"%s\", reason \"%s\"\n", id.c_str(),
                 r.run_json, r.carve_json, last_str(r.rb, "check_code").c_str(), reason.c_str());
    const std::string m = std::string(what) + ": run.json and carve.json written, the redo's check_code \"" + code +
                          "\" right after its reason";
    CHECK(r.run_json && r.carve_json && !r.rb.empty() &&
              has(r.rb, "\"passes\": false, \"reason\": \"" + reason + "\", \"check_code\": \"" + code + "\"}"),
          m.c_str());
    CHECK(!has(r.cj, kStopped) && !has(reason, "Holds "),
          (std::string(what) + ": no \"stopped early\", no strength sentence").c_str());
    CHECK(has(r.rec, "\"state\": \"done\"") && has(r.rec, "\"passes\": false") && last_str(r.rec, "reason") == reason,
          (std::string(what) + ": run.json done, passes false, the redo's reason").c_str());
    return r;
  };
  auto throws = [](auto make) {
    return std::function<topopt::AnalyzeJobResult()>([make]() -> topopt::AnalyzeJobResult { throw make(); });
  };

  // ── absent: a pick at the step's end, the check itself ──
  CHECK(redo("r_ok", ""), "the redo with the check itself runs");
  {
    const Rec r = records("r_ok");
    std::fprintf(stderr, "r_ok: passes %s, reason \"%s\"\n", has(r.rb, "\"passes\": true") ? "true" : "false",
                 last_str(r.rb, "reason").c_str());
    // the key, never the bare word: this test's own folder is named carve_redo_check_code_<pid>
    CHECK(r.run_json && r.carve_json && !r.rb.empty() && !has(r.cj, "\"check_code\":") && !has(r.cj, kStopped),
          "absent: the check read normally: no check_code; run.json and carve.json written");
    CHECK(has(r.rb, "\"checked\": true") && has(r.rec, "\"state\": \"done\""),
          "absent: the matched frame was checked; run.json done");
  }

  // ── free_space (a), for real: the step's check folder is read-only and holds a file ──
  if (::geteuid() != 0) {
    const fs::path chk = dir / "runs" / "r_space" / "start0" / "rung0_check";
    fs::create_directories(chk);
    std::ofstream(chk / "left.txt") << "x";
    fs::permissions(chk, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    CHECK(redo("r_space", ""), "free_space (a): the redo runs to its record");
    fs::permissions(chk, fs::perms::owner_all, fs::perm_options::replace);
    const Rec r = coded("r_space", topopt::kCarveCheckFreeSpace, "free_space (a), the check's folder not writable");
    CHECK(last_str(r.rb, "reason") == topopt::kCarveFreeSpace,
          "free_space (a): the reason is \"Free space, then run again\" alone");
  } else {
    std::fprintf(stderr, "free_space (a) skipped: running as root, every folder is writable\n");
  }
  // ── free_space (b): fields.bin cannot be written ──
  CHECK(redo("r_fields", "", throws([] { return topopt::FieldsWriteError("failed writing fields file: x.part"); })),
        "free_space (b): the redo runs to its record");
  {
    const Rec r = coded("r_fields", topopt::kCarveCheckFreeSpace, "free_space (b), fields.bin not written");
    CHECK(last_str(r.rb, "reason") == topopt::kCarveFreeSpace,
          "free_space (b): the reason is \"Free space, then run again\" alone");
  }

  // ── out_of_memory ──
  CHECK(redo("r_mem", "", throws([] { return std::bad_alloc(); })), "out_of_memory: the redo runs to its record");
  {
    const Rec r = coded("r_mem", topopt::kCarveCheckOutOfMemory, "out_of_memory, std::bad_alloc in the check");
    CHECK(!has(last_str(r.rb, "reason"), topopt::kCarveFreeSpace), "out_of_memory: no free-space sentence");
  }

  // ── check_shape_unusable: by the check's own result (no printed grams) ──
  CHECK(redo("r_shape", "", [] { return topopt::AnalyzeJobResult{}; }), "check_shape_unusable: runs to its record");
  {
    const Rec r = coded("r_shape", topopt::kCarveCheckShapeUnusable, "check_shape_unusable, no printed grams");
    CHECK(!has(last_str(r.rb, "reason"), topopt::kCarveFreeSpace), "check_shape_unusable: no free-space sentence");
  }

  // ── engine_fault: at the step's end, and on a frame between step ends ──
  CHECK(redo("r_fault", "", throws([] { return topopt::JobError("analyze: model tessellation is not watertight: x"); })),
        "engine_fault: the redo runs to its record");
  {
    const Rec r = coded("r_fault", topopt::kCarveCheckEngineFault, "engine_fault, a JobError");
    CHECK(!has(last_str(r.rb, "reason"), topopt::kCarveFreeSpace), "engine_fault: no free-space sentence");
  }
  if (mid_round > 0) {
    CHECK(redo("r_mid", std::to_string(mid_round),
               throws([] { return topopt::JobError("analyze: model tessellation is not watertight: x"); })),
          "engine_fault between step ends: the redo runs to its record");
    const Rec r = coded("r_mid", topopt::kCarveCheckEngineFault, "engine_fault between step ends, the frame's check");
    CHECK(has(r.rb, "\"end\": false") && has(r.rb, "\"checked\": false"),
          "engine_fault between step ends: the matched frame is between the step's ends, with no reading");
  }

  fs::remove_all(dir);
  std::printf("carve_redo_check_code: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
