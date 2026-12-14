// THE RANDOM STARTS (Generative Design seeds 1 and up; to_carve_start.inc carve_wb; his choice 12-13, "Go with C",
// then "less of an expansion ... some areas with less mass"): on a part whose anchor and load sit on ONE kept part,
// the random start still runs routes from the load to the anchors through the open space, pulls a taut skin over
// them (the convex hull of the routes' tubes), bites it by a seeded depth (thin in its own places per seed) and joins
// it to his parts, which keep a flat coat; a different shape for each seed.
//
// The part is made here: an L bracket (an upright held on its back face, an arm loaded on its top face), both plates
// kept, so the two kept boxes are ONE kept part holding both the anchor and the load (the TO Settings sample's case,
// smaller). The design box is wider than the part (as the sample's), so there is open space beside the plates.
// Through carve_job with --start-only (start_seed, start_only), the CLI's own door; checked on the written files:
//   1 the start's record: 4 load routes made, none skipped; one body holding every kept cube;
//   2 the blob is in the open space: of the cubes at least 3 cubes away from both plates (under the arm, in front of
//     the upright, inside the part's width), at least a fifth are full (the release-30 start, his plates and a thin
//     swell, filled none of them);
//   3 his part is wrapped: every open cube that shares a face with his part is full (his flat coat, never a bare
//     face or a slot beside it);
//   4 seeds 1 and 2 differ: at least a tenth of the open cubes change between them;
//   5 the same seed twice: the same bytes.

#include "topopt/carve.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/settings.hpp"
#include "topopt/stl.hpp"

#include <array>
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

// ── the part: an L bracket, each face one flat patch written in order (core's pseudo-face numbers) ──────────────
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

static std::string job_text() {
  char b[2048];
  std::snprintf(b, sizeof(b), R"({
  "model": "lbracket.stl", "material": "PLA", "mode": "minimize_plastic", "resolution": 32,
  "output": {"report": "report.json", "mesh_format": "stl", "mesh_prefix": "variant", "smooth_factor": 2,
             "project_cad_faces": true},
  "plsm": {"enabled": true},
  "bake_build_orientation": "off",
  "design_box": {"min": [%.1f, 0.0, 0.0], "max": [%.1f, 32.0, 32.0]},
  "keep_regions": [{"shape": "box", "min": [-8.0, 0.0, 0.0], "max": [8.0, 4.0, 32.0]},
                   {"shape": "box", "min": [-8.0, 0.0, 28.0], "max": [8.0, 32.0, 32.0]}],
  "loads": {"minimize_plastic": true, "layer_height_mm": 0.2, "build_dir": [0.0, 0.0, 1.0],
            "anchor_face_ids": [0], "groups": [{"face_ids": [7], "force": [0.0, 0.0, -100.0]}]}
})", -BOX_W / 2, BOX_W / 2);
  return b;
}

static std::string read_text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
// the number after "key": in `text`; NAN when absent
static double num_after(const std::string& text, const std::string& key) {
  const std::size_t at = text.find("\"" + key + "\": ");
  if (at == std::string::npos) return NAN;
  return std::strtod(text.c_str() + at + key.size() + 4, nullptr);
}
static bool true_after(const std::string& text, const std::string& key) {
  const std::size_t at = text.find("\"" + key + "\": ");
  return at != std::string::npos && text.compare(at + key.size() + 4, 4, "true") == 0;
}

struct Fill {
  std::vector<float> v;
  double ox = 0, oy = 0, oz = 0, h = 0;
  int nx = 0, ny = 0, nz = 0;
  float at(int i, int j, int k) const {
    return v[(static_cast<std::size_t>(k) * ny + static_cast<std::size_t>(j)) * nx + static_cast<std::size_t>(i)];
  }
};
static Fill read_fill(const fs::path& dir) {
  Fill f;
  const std::string side = read_text(dir / "start.fill.f32.json");
  std::sscanf(side.c_str(), "{\"origin\": [%lf, %lf, %lf], \"h\": %lf, \"n\": [%d, %d, %d]", &f.ox, &f.oy, &f.oz, &f.h,
              &f.nx, &f.ny, &f.nz);
  const std::string b = read_text(dir / "start.fill.f32");
  f.v.resize(b.size() / 4);
  std::memcpy(f.v.data(), b.data(), f.v.size() * 4);
  return f;
}

int main() {
  const fs::path dir = fs::temp_directory_path() / ("carve_random_start_" + std::to_string(getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  topopt::write_stl_file((dir / "lbracket.stl").string(), l_bracket());
  std::ofstream(dir / "job.json") << job_text();
  const topopt::MaterialLibrary materials = topopt::load_materials_file(MATERIALS_JSON_PATH);
  const topopt::SettingsRules rules = topopt::load_settings_rules_file(SETTINGS_RULES_PATH);
  const topopt::JobDescription job = topopt::load_job_file((dir / "job.json").string());
  auto make = [&](int seed, const std::string& name) {
    topopt::CarveOptions o;
    o.start_seed = seed;
    o.start_only = true;
    o.threads = 2;
    const fs::path out = dir / name;
    try {
      topopt::carve_job(job, dir.string(), out.string(), materials, rules, o);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "seed %d threw: %s\n", seed, e.what());
    }
    return out;
  };
  const fs::path s1 = make(1, "s1"), s2 = make(2, "s2"), s1b = make(1, "s1b");
  const std::string rec = read_text(s1 / "start.json");
  std::fprintf(stderr, "seed 1 record: %s\n", rec.c_str());

  // 1 the record
  CHECK(num_after(rec, "kept_parts") == 1, "one kept part holds both the anchor and the load");
  CHECK(num_after(rec, "load_routes") == 4, "4 routes from the load to the anchors");
  CHECK(num_after(rec, "load_routes_skipped") == 0, "no load route skipped");
  CHECK(num_after(rec, "route_cubes") > 0, "the routes run through open cubes");
  CHECK(true_after(rec, "one_body"), "one body holding every kept cube");

  // 2 the blob is in the open space, 3 his part is wrapped
  const Fill f1 = read_fill(s1), f2 = read_fill(s2);
  CHECK(!f1.v.empty() && f1.v.size() == f2.v.size(), "the start fills are written, on one grid");
  auto centre = [&](int i, int j, int k) {
    return std::array<double, 3>{f1.ox + (i + 0.5) * f1.h, f1.oy + (j + 0.5) * f1.h, f1.oz + (k + 0.5) * f1.h};
  };
  auto in_box = [&](const std::array<double, 3>& c) {
    return std::fabs(c[0]) < BOX_W / 2 && c[1] > 0 && c[1] < L && c[2] > 0 && c[2] < H;
  };
  auto in_part = [&](const std::array<double, 3>& c) {
    return std::fabs(c[0]) < W / 2 && c[1] > 0 && c[2] > 0 && c[2] < H && (c[1] < T || (c[2] > H - T && c[1] < L));
  };
  long deep = 0, deep_full = 0, touching = 0, touching_full = 0, open = 0, differ = 0;
  for (int k = 0; k < f1.nz; ++k)
    for (int j = 0; j < f1.ny; ++j)
      for (int i = 0; i < f1.nx; ++i) {
        const std::array<double, 3> c = centre(i, j, k);
        if (!in_box(c) || in_part(c)) continue;
        ++open;
        const double x = c[0], y = c[1], z = c[2];
        if (std::fabs(f1.at(i, j, k) - f2.at(i, j, k)) > 0.5f) ++differ;
        if (std::fabs(x) < W / 2 && y > T + 3 * f1.h && z < H - T - 3 * f1.h) {
          ++deep;
          deep_full += f1.at(i, j, k) >= 0.5f ? 1 : 0;
        }
        const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
        bool next_to_part = false;
        for (const auto& d : nb) {
          const int a = i + d[0], b = j + d[1], e = k + d[2];
          if (a < 0 || b < 0 || e < 0 || a >= f1.nx || b >= f1.ny || e >= f1.nz) continue;
          next_to_part = next_to_part || in_part(centre(a, b, e));
        }
        if (next_to_part) {
          ++touching;
          touching_full += f1.at(i, j, k) >= 0.5f ? 1 : 0;
        }
      }
  std::fprintf(stderr, "deep open cubes %ld, full %ld; open cubes touching his part %ld, full %ld; open %ld, seeds 1/2 "
               "differ %ld\n", deep, deep_full, touching, touching_full, open, differ);
  CHECK(deep > 0 && deep_full * 5 >= deep, "a fifth or more of the open space away from his plates is full");
  CHECK(touching > 0 && touching_full == touching, "every open cube touching his part is full: his part is wrapped");
  // 4 seeds differ
  CHECK(open > 0 && differ * 10 >= open, "seeds 1 and 2 differ in a tenth or more of the open cubes");
  // 5 the same seed twice
  CHECK(read_text(s1 / "start.fill.f32") == read_text(s1b / "start.fill.f32"), "seed 1 twice: the same bytes");

  fs::remove_all(dir);
  std::printf("carve_random_start: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
