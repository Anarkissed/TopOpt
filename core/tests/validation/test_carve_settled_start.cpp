// THE START, SETTLED AS IT IS MADE (12-12; to_carve.inc; his "Why can't we just add the material before its first
// step?"). A Generative Design random start whose kept part holds both an anchor and a load gets a start that carries
// the load before step 1, and every step from step 1 on removes only.
//
// The part is made here: an L bracket (an upright held on its back face, an arm loaded on its top face), both plates
// kept, so the two kept boxes are ONE kept part holding both the anchor and the load (the TO Settings sample's case,
// smaller). Runs through carve_mode_job, the app's and the worker's path:
//   1 seed 1: the start is settled (carve.json "start_settled", its reason); the drawn start is kept beside it
//     (start_drawn.*); the drawn start reads under the pass mark and the settled one at or over it (it carries the
//     load). REMOVE ONLY from step 1 on, on numbers: the level set's own measure for every step ("solid added where
//     the previous map had none: 0 samples", one such line per step, so step 1 ran remove only and the settle did
//     not), and the frames (frames.bin, the values the app shows): no cube rises within a step, and no more cubes
//     rise in all than on the main blob;
//   2 seed 0 (the main blob) on the same job: never settled; its counts, the reference;
//   3 a cancel while the start is settled stops the run with no step end saved and the drawn start's files as made;
//   4 a run stopped after step 1 (its record left "running", as a run that was killed leaves it) and carried on
//     reads the settled start back (no second settle) and ends with the unbroken run's step files, byte for byte.

#include "topopt/carve.hpp"
#include "topopt/carve_frames_read.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/settings.hpp"
#include "topopt/stl.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <fcntl.h>   // open: the engine's log to a file
#include <unistd.h>  // getpid, dup, dup2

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

// ── the part: an L bracket, each face one flat patch written in order (core's pseudo-face numbers) ──────────────
// x across (W wide), y out from the wall, z up. 0 back (y = 0, the anchor), 1 upright front, 2 and 3 the sides (the
// L), 4 foot, 5 under the arm, 6 arm end, 7 arm top (z = H, the load).
constexpr double W = 16.0, T = 4.0, H = 32.0, L = 32.0;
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
  // a rectangle given by its four corners in order
  void quad(const std::array<int, 4>& q, double ox, double oy, double oz) {
    tri(q[0], q[1], q[2], ox, oy, oz);
    tri(q[0], q[2], q[3], ox, oy, oz);
  }
};

static topopt::TriangleMesh l_bracket() {
  MeshMaker k;
  // 0 back (y = 0)
  k.quad({k.v(X0, 0, 0), k.v(X1, 0, 0), k.v(X1, 0, H), k.v(X0, 0, H)}, 0, -1, 0);
  // 1 upright front (y = T), under the arm
  k.quad({k.v(X0, T, 0), k.v(X1, T, 0), k.v(X1, T, H - T), k.v(X0, T, H - T)}, 0, 1, 0);
  // 2, 3 the sides: the L, four triangles, no point but its six corners
  for (const double x : {X0, X1}) {
    const double o = x < 0 ? -1.0 : 1.0;
    const int a = k.v(x, 0, 0), b = k.v(x, T, 0), c = k.v(x, T, H - T), d = k.v(x, L, H - T), e = k.v(x, L, H),
              f = k.v(x, 0, H);
    k.tri(a, b, c, o, 0, 0);
    k.tri(a, c, f, o, 0, 0);
    k.tri(f, c, d, o, 0, 0);
    k.tri(f, d, e, o, 0, 0);
  }
  // 4 foot (z = 0)
  k.quad({k.v(X0, 0, 0), k.v(X1, 0, 0), k.v(X1, T, 0), k.v(X0, T, 0)}, 0, 0, -1);
  // 5 under the arm (z = H - T)
  k.quad({k.v(X0, T, H - T), k.v(X1, T, H - T), k.v(X1, L, H - T), k.v(X0, L, H - T)}, 0, 0, -1);
  // 6 arm end (y = L)
  k.quad({k.v(X0, L, H - T), k.v(X1, L, H - T), k.v(X1, L, H), k.v(X0, L, H)}, 0, 1, 0);
  // 7 arm top (z = H): the load
  k.quad({k.v(X0, 0, H), k.v(X1, 0, H), k.v(X1, L, H), k.v(X0, L, H)}, 0, 0, 1);
  return k.m;
}

static std::string job_text(const std::string& run, const std::string& seeds) {
  return R"({
  "model": "lbracket.stl", "material": "PLA", "mode": "carve_path", "resolution": 16,
  "output": {"report": "report.json", "mesh_format": "stl", "mesh_prefix": "variant", "smooth_factor": 2,
             "project_cad_faces": true},
  "plsm": {"enabled": true},
  "bake_build_orientation": "off",
  "design_box": {"min": [-8.0, 0.0, 0.0], "max": [8.0, 32.0, 32.0]},
  "keep_regions": [{"shape": "box", "min": [-8.0, 0.0, 0.0], "max": [8.0, 4.0, 32.0]},
                   {"shape": "box", "min": [-8.0, 0.0, 28.0], "max": [8.0, 32.0, 32.0]}],
  "loads": {"minimize_plastic": true, "layer_height_mm": 0.2, "build_dir": [0.0, 0.0, 1.0],
            "anchor_face_ids": [0], "groups": [{"face_ids": [7], "force": [0.0, 0.0, -1200.0]}],
            "safety_margin": 1.5},
  "carve": {"run": ")" + run + R"(", "process": "generative_design", "role": "final", "starts": 1,
            "start_seeds": [)" + seeds + R"(], "rungs": [1.0, 0.8, 0.6]}
})";
}

static std::string read_text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
// the number after "key": in `text`, from `from` on; NAN when absent
static double num_after(const std::string& text, const std::string& key, std::size_t from = 0) {
  const std::size_t at = text.find("\"" + key + "\": ", from);
  if (at == std::string::npos) return NAN;
  return std::strtod(text.c_str() + at + key.size() + 4, nullptr);
}
static std::vector<double> read_raw(const fs::path& p, bool f32) {
  const std::string b = read_text(p);
  std::vector<double> out;
  if (f32) {
    out.resize(b.size() / 4);
    for (std::size_t i = 0; i < out.size(); ++i) {
      float x;
      std::memcpy(&x, b.data() + 4 * i, 4);
      out[i] = x;
    }
  } else {
    out.resize(b.size() / 8);
    std::memcpy(out.data(), b.data(), out.size() * 8);
  }
  return out;
}

struct Rises {
  int frames = 0;
  long long within = 0;  // cubes whose value rose between two frames of one step
  long long across = 0;  // ... between a step's end frame and the next step's first
  long long steps = 0;   // cubes whose saved step design rose against the one before (step 1: against the start)
};
static Rises rises(const fs::path& sd, int steps) {
  Rises r;
  topopt::CarveFramesReader fr((sd / "frames.bin").string());
  r.frames = static_cast<int>(fr.frames().size());
  std::vector<double> prev;
  for (std::size_t k = 0; k < fr.frames().size(); ++k) {
    const std::vector<double> x = fr.values(k, false);
    if (!prev.empty()) {
      long long c = 0;
      for (std::size_t v = 0; v < x.size(); ++v) c += x[v] > prev[v] ? 1 : 0;
      (fr.frames()[k].step == fr.frames()[k - 1].step ? r.within : r.across) += c;
    }
    prev = x;
  }
  std::vector<double> before = read_raw(sd / "start.fill.f32", true);
  for (int s = 0; s < steps; ++s) {
    const std::vector<double> x = read_raw(sd / ("rung" + std::to_string(s) + ".fill.f64"), false);
    if (x.size() != before.size()) {
      r.steps = -1;
      return r;
    }
    for (std::size_t v = 0; v < x.size(); ++v) r.steps += x[v] > before[v] + 1e-9 ? 1 : 0;
    before = x;
  }
  return r;
}

// The level set's own remove-only measure, one line per remove-only step in the engine's log: how many lines, and
// how many say material was added where the previous map had none.
struct EngineRo {
  int steps = 0, added = 0;
};
static EngineRo engine_ro(const std::string& log) {
  EngineRo e;
  const std::string key = "solid added where the previous map had none: ";
  for (std::size_t at = log.find("[remove-only] rung"); at != std::string::npos;
       at = log.find("[remove-only] rung", at + 1)) {
    const std::size_t eol = log.find('\n', at);
    const std::string line = log.substr(at, eol == std::string::npos ? std::string::npos : eol - at);
    const std::size_t k = line.find(key);
    if (line.find("iterations;") == std::string::npos || k == std::string::npos) continue;  // the step's summary only
    ++e.steps;
    if (std::strtol(line.c_str() + k + key.size(), nullptr, 10) != 0) ++e.added;
  }
  return e;
}

int main() {
  const fs::path dir = fs::temp_directory_path() / ("carve_settled_start_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  topopt::write_stl_file((dir / "lbracket.stl").string(), l_bracket());
  const topopt::MaterialLibrary materials = topopt::load_materials_file(MATERIALS_JSON_PATH);
  const topopt::SettingsRules rules = topopt::load_settings_rules_file(SETTINGS_RULES_PATH);
  auto job_for = [&](const std::string& run, const std::string& seeds) {
    const fs::path jp = dir / (run + ".json");
    std::ofstream(jp) << job_text(run, seeds);
    return topopt::load_job_file(jp.string());
  };
  // One run through carve_mode_job; `log`: the engine's own log (stderr) written to this file for the run.
  auto run = [&](const std::string& id, const std::string& seeds, bool resume, int cancel_step, int cancel_round,
                 const fs::path& log = fs::path()) {
    std::atomic<bool> cancel{false};
    topopt::CarveModeAsk ask;
    ask.runs_dir = (dir / "runs").string();
    ask.threads = 2;
    ask.resume = resume;
    ask.cancel = &cancel;
    ask.on_round = [&](int, int step, int round) {
      if (step == cancel_step && round == cancel_round) cancel.store(true);
    };
    int saved = -1;
    if (!log.empty()) {
      std::fflush(stderr);
      saved = dup(2);
      const int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
      dup2(fd, 2);
      close(fd);
    }
    topopt::CarveModeResult r;
    try {
      r = topopt::carve_mode_job(job_for(id, seeds), dir.string(), materials, rules, ask);
    } catch (const std::exception& e) {
      r.state = std::string("threw: ") + e.what();
    }
    if (saved >= 0) {
      std::fflush(stderr);
      dup2(saved, 2);
      close(saved);
    }
    if (r.state.rfind("threw", 0) == 0) std::fprintf(stderr, "run %s %s\n", id.c_str(), r.state.c_str());
    return r;
  };
  auto steps_of = [](const std::string& carve_json) {
    return static_cast<int>(num_after(carve_json, "rung", carve_json.rfind("\"rung\": ")) + 1);
  };

  // ── 1 seed 1: settled as it is made; step 1 on removes only ──
  const topopt::CarveModeResult a = run("a", "1", false, -1, -1, dir / "a.log");
  const fs::path sa = dir / "runs" / "a" / "start1";
  CHECK(a.state == "done" && fs::exists(sa / "carve.json"), "seed 1 runs to its end");
  const std::string ca = read_text(sa / "carve.json");
  CHECK(ca.find("\"start_settled\": true") != std::string::npos, "seed 1's start is settled as it is made");
  CHECK(ca.find("\"settle_why\": \"one kept part holds an anchor and a load\"") != std::string::npos,
        "the reason: one kept part holds an anchor and a load");
  CHECK(fs::exists(sa / "start_drawn.fill.f32") && fs::exists(sa / "start_drawn.stl") &&
            fs::exists(sa / "start_drawn.json") && fs::exists(sa / "start.fill.f32") && fs::exists(sa / "start.stl"),
        "the drawn start is kept beside the settled one");
  CHECK(read_text(sa / "start.json").find("\"kind\": \"settled\"") != std::string::npos,
        "start.json is the settled start's record");
  CHECK(read_text(sa / "start.fill.f32") != read_text(sa / "start_drawn.fill.f32"), "the settle moved material");
  const double m_start = num_after(ca, "start_margin");
  const double m_drawn = num_after(ca, "margin", ca.find("\"drawn_start\""));
  const double pass = num_after(ca, "pass_mark");
  std::fprintf(stderr, "seed 1: drawn start %.3fx, settled start %.3fx (pass mark %.2fx)\n", m_drawn, m_start, pass);
  CHECK(m_drawn < pass, "the drawn start does not carry the load (under the pass mark)");
  CHECK(m_start >= pass, "the settled start carries the load (its check at least the pass mark)");
  const int steps_a = steps_of(ca);
  const Rises ra = rises(sa, steps_a);
  const EngineRo ea = engine_ro(read_text(dir / "a.log"));
  std::fprintf(stderr,
               "seed 1: %d steps; the level set's remove-only lines %d, steps that added material %d; %d frames, "
               "cubes that rose: %lld within steps, %lld across step ends; %lld in the saved step designs\n",
               steps_a, ea.steps, ea.added, ra.frames, ra.within, ra.across, ra.steps);
  CHECK(steps_a >= 2 && ra.frames >= 3, "seed 1 made its steps and frames");
  CHECK(ea.steps == steps_a, "seed 1: every step from step 1 on ran remove only (and the settle did not)");
  CHECK(ea.added == 0, "seed 1: no step added material where the step's previous map had none");
  CHECK(ra.within == 0, "seed 1: within every step no cube's value rises against the frame before it");

  // ── 2 seed 0, the main blob: never settled; the reference counts ──
  const topopt::CarveModeResult b = run("b", "0", false, -1, -1, dir / "b.log");
  const fs::path sb = dir / "runs" / "b" / "start0";
  CHECK(b.state == "done" && fs::exists(sb / "carve.json"), "the main blob runs to its end");
  const std::string cb = read_text(sb / "carve.json");
  CHECK(cb.find("start_settled") == std::string::npos && !fs::exists(sb / "start_drawn.json"),
        "the main blob is never settled");
  {
    const int steps_b = steps_of(cb);
    const Rises rb = rises(sb, steps_b);
    const EngineRo eb = engine_ro(read_text(dir / "b.log"));
    std::fprintf(stderr,
                 "main blob: %d steps; remove-only lines %d, steps that added %d; %d frames, cubes that rose: %lld "
                 "within steps, %lld across step ends; %lld in the saved step designs\n",
                 steps_b, eb.steps, eb.added, rb.frames, rb.within, rb.across, rb.steps);
    CHECK(eb.steps == steps_b && eb.added == 0 && rb.within == 0, "the main blob: remove only, as ever");
    CHECK(ra.within + ra.across <= rb.within + rb.across,
          "seed 1: no more cubes rise between frames than on the main blob");
  }

  // ── 3 a cancel while the start is settled ──
  const topopt::CarveModeResult c = run("c", "1", false, 0, 2);
  const fs::path sc = dir / "runs" / "c" / "start1";
  CHECK(c.cancelled && c.state == "cancelled", "a cancel while the start is settled stops the run");
  CHECK(!fs::exists(sc / "resume.json") && !fs::exists(sc / "start_drawn.json") && fs::exists(sc / "start.fill.f32"),
        "no step end saved; the drawn start's files as made");

  // ── 4 stopped after step 1, carried on: the unbroken run's step files, byte for byte ──
  const topopt::CarveModeResult d1 = run("a2", "1", false, 1, 2);
  const fs::path sd = dir / "runs" / "a2" / "start1";
  CHECK(d1.cancelled && fs::exists(sd / "resume.json"), "stopped in step 2, after step 1's end");
  CHECK(read_text(sd / "start.fill.f32") == read_text(sa / "start.fill.f32"), "the same settled start, made again");
  const std::string start_rec = read_text(sd / "start.json");
  {  // the record a killed run leaves: still "running"
    const fs::path rj = dir / "runs" / "a2" / "run.json";
    std::string t = read_text(rj);
    for (std::size_t at = t.find("\"state\": \"cancelled\""); at != std::string::npos;
         at = t.find("\"state\": \"cancelled\"", at))
      t.replace(at, std::strlen("\"state\": \"cancelled\""), "\"state\": \"running\"");
    std::ofstream(rj, std::ios::binary | std::ios::trunc) << t;
  }
  CHECK(topopt::carve_run_state((dir / "runs").string(), "a2") == "stopped", "the run reads as stopped");
  const topopt::CarveModeResult d2 = run("a2", "1", true, -1, -1, dir / "a2.log");
  CHECK(d2.resumed && d2.state == "done", "carried on to its end");
  CHECK(read_text(dir / "a2.log").find("read back from start.fill.f32") != std::string::npos &&
            read_text(dir / "a2.log").find("settled as it is made: one Topology") == std::string::npos,
        "carried on: the settled start read back, not settled again");
  CHECK(read_text(sd / "start.fill.f32") == read_text(sa / "start.fill.f32") && read_text(sd / "start.json") == start_rec,
        "carried on: the settled start and its record as the stopped run left them");
  for (const char* f : {"rung1.fill.f64", "rung2.fill.f64", "rung2.stl"})
    CHECK(fs::exists(sa / f) && read_text(sd / f) == read_text(sa / f),
          (std::string("carried on: ") + f + " is the unbroken run's, byte for byte").c_str());

  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  if (g_failures == 0) fs::remove_all(dir);
  return g_failures == 0 ? 0 : 1;
}
