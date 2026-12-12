// Stage 7 step 12b: the preview's grid (to_carve_grid.inc, carve.hpp).
//   1. the grid keys' refusals: carve.resolution_fallback on a final, not above the resolution, over 512;
//   2. which setup refusals a finer grid can clear (a region under the 16-cube floor, a load's or the anchors' faces
//      that tag no cube), read from the engine's own messages, and the region named for the log; none else;
//   3. the fallback's steps: one finer at a time, the first that passes is used and every refused one is recorded;
//      without the key a refusal is thrown as it is; a refusal that is not the floor's is thrown as it is; all refused
//      up to the fallback is refused naming the range;
//   4. the move across grids keeps THE TARGET GRID'S OWN KEPT ZONE: every kept cube of the target is 1 (one far from
//      the body too), every cube outside its allowed space 0; its centre and far outside read 1 and 0; and the move is
//      resample_fill.py's: a ball (radius 3 cubes) and a slab moved 2x finer have the Python's own volumes (2852.686
//      and 20898.000 mm^3, from resample_fill.py's arithmetic on the same fills, 12-10), to 0.01 mm^3. (The Python's
//      move is not volume-exact: the trilinear read of a distance shrinks a small ball, and its distance outside the
//      skin band is measured to the nearest body cube's centre, which thickens a flat slab; on the motor mount's 0.5
//      step it moved 190.9 -> 185.0 cm^3. The engine keeps the Python's rule, the reference its numbers were made by.)
//   5. a fill moved onto its own grid comes back as it was (its skin band value for value, 0 and 1 elsewhere);
//   6. the finish's refusals for a preview frame (carve_finish_job, before any setup): "Keep it as it is" on a final
//      frame and on a preview that ran on the job's own grid; with tubes or a grid; a grid other than the job's for a
//      final frame; a grid under the preview's. "Keep it as it is" on a coarse preview frame passes them (and is
//      stopped later by its missing file here).
// Pure C++/std and a temporary folder; milliseconds.
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "topopt/carve.hpp"
#include "topopt/job.hpp"
#include "topopt/materials.hpp"
#include "topopt/settings.hpp"

using namespace topopt;

static int failures = 0;
static void check(bool ok, const char* what) {
  std::printf("  %s: %s\n", ok ? "pass" : "FAIL", what);
  if (!ok) ++failures;
}

static VoxelGrid grid(int n, double h, Vec3 o) {
  VoxelGrid g;
  g.nx = g.ny = g.nz = n;
  g.spacing = h;
  g.origin = o;
  g.tags.assign(static_cast<std::size_t>(n) * n * n, VoxelTag::Interior);
  return g;
}

// A ball of radius r about c as a fill: clamp(0.5 - (|p - c| - r) / h, 0, 1) at each cube centre.
static std::vector<double> ball_fill(const VoxelGrid& g, Vec3 c, double r) {
  std::vector<double> f(g.voxel_count());
  for (int k = 0; k < g.nz; ++k)
    for (int j = 0; j < g.ny; ++j)
      for (int i = 0; i < g.nx; ++i) {
        const double x = g.origin.x + (i + 0.5) * g.spacing - c.x, y = g.origin.y + (j + 0.5) * g.spacing - c.y,
                     z = g.origin.z + (k + 0.5) * g.spacing - c.z;
        const double d = std::sqrt(x * x + y * y + z * z) - r;
        f[g.index(i, j, k)] = std::fmin(1.0, std::fmax(0.0, 0.5 - d / g.spacing));
      }
  return f;
}

static bool throws_with(const std::function<void()>& fn, const std::string& text) {
  try {
    fn();
  } catch (const JobError& e) {
    return std::string(e.what()).find(text) != std::string::npos;
  }
  return false;
}

int main() {
  // 1 the keys
  {
    CarveRole r = CarveRole::Final;
    check(carve_role_from_name("preview", &r) && r == CarveRole::Preview && carve_role_from_name("final", &r) &&
              r == CarveRole::Final && !carve_role_from_name("coarse", &r) &&
              std::string(carve_role_name(CarveRole::Preview)) == "preview",
          "carve.role reads \"preview\" and \"final\", nothing else");
    const std::string on_final = carve_grid_keys_refusal(CarveRole::Final, 64, 96);
    check(on_final.find("applies to a preview only") != std::string::npos,
          "carve.resolution_fallback on a final is refused");
    check(carve_grid_keys_refusal(CarveRole::Preview, 45, 45).find("must be greater") != std::string::npos &&
              carve_grid_keys_refusal(CarveRole::Preview, 45, 30).find("must be greater") != std::string::npos,
          "a fallback not above the preview's resolution is refused");
    check(carve_grid_keys_refusal(CarveRole::Preview, 45, 513).find("over 512") != std::string::npos,
          "a fallback over 512 is refused");
    check(carve_grid_keys_refusal(CarveRole::Preview, 45, 64).empty() &&
              carve_grid_keys_refusal(CarveRole::Final, 64, 0).empty() &&
              carve_grid_keys_refusal(CarveRole::Preview, 45, 0).empty(),
          "a preview with a fallback, and either role without one, may run");
  }
  // 2 the refusals a finer grid can clear (the engine's own texts)
  const std::string floor43 =
      "run: cannot build the declared load case against model \"model.step\": region 200 \"face 122 (plate "
      "underside), motor 1 half (x <= 0)\" holds 14 voxels at resolution 43 \xE2\x80\x94 under the floor of 16. It is "
      "a SPLIT of a selection holding 28 voxels, so at most 1 sub-regions can clear the floor here. Split it into "
      "fewer pieces, or run at a finer resolution.";
  const std::string floor44 =
      "run: cannot build the declared load case against model \"model.step\": region 200 \"face 122 (plate "
      "underside), motor 1 half (x <= 0)\" holds 13 voxels at resolution 44 \xE2\x80\x94 under the floor of 16. It is "
      "a SPLIT of a selection holding 26 voxels.";
  const std::string tagged_none =
      "run: the declared load case produced NO external load \xE2\x80\x94 every declared load group contributed "
      "nothing at resolution 30: group 0 (face 12, |F|=10 N): its faces tagged no voxels at resolution 30 \xE2\x80\x94 "
      "each face is smaller than one voxel at this grid spacing; raise the resolution or select a larger face. Refusing";
  const std::string zero_force =
      "run: the declared load case produced NO external load \xE2\x80\x94 every declared load group contributed "
      "nothing at resolution 30: group 0 (face 12, |F|=0 N): zero force \xE2\x80\x94 set a non-zero force on this load.";
  {
    std::string region;
    const bool f = carve_grid_refusal(floor43, &region);
    std::printf("  floor region: %s\n", region.c_str());
    check(f && region == "region 200 \"face 122 (plate underside), motor 1 half (x <= 0)\" holds 14 cubes at "
                         "resolution 43, under the floor of 16",
          "a split region under the 16-cube floor is a grid refusal, named for the log");
    region.clear();
    const bool t = carve_grid_refusal(tagged_none, &region);
    std::printf("  no-cube load: %s\n", region.c_str());
    check(t && region == "group 0 (face 12, |F|=10 N): its faces tagged no cubes at resolution 30",
          "a load whose faces tag no cube is a grid refusal");
    check(carve_grid_refusal("fixture faces tagged no voxels (resolution too coarse for the selected faces?)", nullptr),
          "the anchors' faces tagging no cube (a job without a load block) is a grid refusal");
    check(!carve_grid_refusal(zero_force, nullptr) &&
              !carve_grid_refusal("material \"PLA9\" is not in the material library", nullptr) &&
              !carve_grid_refusal("run: the start is not on the solve grid", nullptr),
          "a zero force, an unknown material and other refusals are not");
  }
  // 3 the fallback's steps
  {
    std::vector<int> tried;
    auto setup = [&](int r) -> std::string {
      tried.push_back(r);
      return r == 43 ? floor43 : r == 44 ? floor44 : std::string();
    };
    const CarveGridWalk w = carve_walk_resolution(43, 64, setup);
    check(w.asked == 43 && w.used == 45 && w.refused.size() == 2 && w.refused[0].resolution == 43 &&
              w.refused[1].resolution == 44 && w.refused[1].region.find("holds 13 cubes") != std::string::npos &&
              tried == std::vector<int>({43, 44, 45}),
          "43 and 44 refused (the floor), 45 passes: tried one step finer at a time, ran at 45, both recorded");
    tried.clear();
    const CarveGridWalk w45 = carve_walk_resolution(45, 64, setup);
    check(w45.used == 45 && w45.refused.empty() && tried == std::vector<int>({45}), "45 passes at once: no step");
    tried.clear();
    check(throws_with([&]() { carve_walk_resolution(43, 0, setup); }, floor43) && tried == std::vector<int>({43}),
          "without the key the refusal is thrown as it is, nothing finer tried");
    check(throws_with([&]() {
            carve_walk_resolution(43, 64, [&](int r) { return r == 43 ? floor43 : std::string("material \"X\" is gone"); });
          }, "material \"X\" is gone"),
          "a refusal that is not the floor's is thrown as it is");
    check(throws_with([&]() { carve_walk_resolution(43, 44, setup); }, "refused at every resolution from 43 to 44"),
          "refused up to the fallback: refused, naming the range");
  }
  // 4 the move keeps the target grid's own kept zone
  {
    const VoxelGrid from = grid(12, 3.0, Vec3{0, 0, 0});  // 36 mm
    const VoxelGrid to = grid(24, 1.5, Vec3{0, 0, 0});    // the same box, cubes half the size
    const Vec3 c{17.0, 18.0, 16.5};
    const double r = 9.0;
    const std::vector<double> fa = ball_fill(from, c, r);
    std::vector<char> allowed(to.voxel_count(), 1), kept(to.voxel_count(), 0);
    for (int k = 0; k < 24; ++k)
      for (int j = 0; j < 24; ++j) {
        allowed[to.index(0, j, k)] = 0;  // a wall outside the allowed space
        allowed[to.index(1, j, k)] = 0;
      }
    std::size_t n_kept = 0;
    for (int k = 20; k < 23; ++k)  // a kept part far from the ball
      for (int j = 20; j < 23; ++j)
        for (int i = 20; i < 23; ++i) kept[to.index(i, j, k)] = 1, ++n_kept;
    kept[to.index(11, 12, 11)] = 1, ++n_kept;  // and one inside it
    CarveMoveInfo mi;
    const std::vector<double> fb = carve_fill_to_grid(from, fa, to, allowed, kept, &mi);
    bool kept_ok = true, wall_ok = true;
    double vol_in = 0.0;
    for (std::size_t v = 0; v < fb.size(); ++v) {
      if (kept[v] && fb[v] != 1.0) kept_ok = false;
      if (!allowed[v] && fb[v] != 0.0) wall_ok = false;
      if (allowed[v] && !kept[v]) vol_in += fb[v];
    }
    vol_in += 1.0;  // the kept cube inside the ball counts once
    vol_in *= 1.5 * 1.5 * 1.5;
    const double exact = 4.0 / 3.0 * M_PI * r * r * r;
    std::printf("  moved ball: %.3f mm^3 on the target (the Python: 2852.686; the exact ball %.1f); before %.1f, after "
                "%.1f (all cubes); %zu body cubes, %zu kept\n",
                vol_in, exact, mi.volume_from_mm3, mi.volume_to_mm3, mi.body_cubes, mi.kept_cubes);
    check(kept_ok && mi.kept_cubes == n_kept, "every kept cube of the target is 1, also one far from the body");
    check(wall_ok, "every cube outside the target's allowed space is 0");
    check(std::fabs(vol_in - 2852.686) < 0.01, "the ball's moved volume is resample_fill.py's (2852.686 mm^3)");
    check(fb[to.index(11, 12, 10)] == 1.0 && fb[to.index(2, 2, 2)] == 0.0 && fb[to.index(23, 2, 23)] == 0.0,
          "the ball's centre reads 1, far outside 0");
  }
  // 4b a slab (faces off the cube faces) moved 2x finer: resample_fill.py's volume
  {
    const VoxelGrid from = grid(12, 3.0, Vec3{0, 0, 0}), to = grid(24, 1.5, Vec3{0, 0, 0});
    std::vector<double> fa(from.voxel_count());
    for (int k = 0; k < 12; ++k)
      for (int j = 0; j < 12; ++j)
        for (int i = 0; i < 12; ++i) {
          const double x = (i + 0.5) * 3.0, d = std::fmax(10.2 - x, x - 25.7);
          fa[from.index(i, j, k)] = std::fmin(1.0, std::fmax(0.0, 0.5 - d / 3.0));
        }
    const std::vector<char> allowed(to.voxel_count(), 1), kept(to.voxel_count(), 0);
    CarveMoveInfo mi;
    carve_fill_to_grid(from, fa, to, allowed, kept, &mi);
    std::printf("  moved slab: %.3f -> %.3f mm^3 (the Python: 20088.000 -> 20898.000)\n", mi.volume_from_mm3,
                mi.volume_to_mm3);
    check(std::fabs(mi.volume_from_mm3 - 20088.0) < 0.01 && std::fabs(mi.volume_to_mm3 - 20898.0) < 0.01,
          "the slab's moved volume is resample_fill.py's (20898.000 mm^3)");
  }
  // 5 onto its own grid: as it was
  {
    const VoxelGrid g = grid(16, 2.0, Vec3{-3, 4, 1});
    const std::vector<double> fa = ball_fill(g, Vec3{14, 20, 17}, 7.0);
    const std::vector<char> allowed(g.voxel_count(), 1), kept(g.voxel_count(), 0);
    const std::vector<double> fb = carve_fill_to_grid(g, fa, g, allowed, kept);
    double worst = 0.0;
    for (std::size_t v = 0; v < fa.size(); ++v) worst = std::fmax(worst, std::fabs(fb[v] - fa[v]));
    std::printf("  own grid: worst change %.3g\n", worst);
    check(worst < 1e-12, "a fill moved onto its own grid comes back as it was");
  }
  // 6 the finish's refusals for a preview frame
  {
    namespace fs = std::filesystem;
    const fs::path runs = fs::temp_directory_path() / ("to_carve_grid_finish_" + std::to_string(::getpid()));
    fs::remove_all(runs);
    auto run = [&](const std::string& id, const std::string& role, int res) {
      fs::create_directories(runs / id / "start0");
      // a step's record as a run writes it, with the keys the finish reads (its target and rounds: step 14's design.bin)
      std::ofstream(runs / id / "start0" / "carve.json")
          << "{\"role\": \"" << role << "\", \"resolution_used\": " << res
          << ", \"rungs\": [{\"rung\": 5, \"target\": 0.5, \"iterations\": 40, \"printed_grams\": 139.3, "
             "\"check_margin\": 17.5, \"stl\": \"rung5.stl\"}]}\n";
    };
    run("F", "final", 64);
    run("Q", "preview", 64);
    run("P", "preview", 45);
    JobDescription job;
    job.mode = "minimize_plastic";
    job.material = "PLA";
    job.resolution = 64;
    MaterialLibrary mats;
    mats["PLA"] = Material{};
    const SettingsRules rules{};
    auto refusal = [&](const std::string& input, bool keep, bool tubes, int grid) -> std::string {
      CarveFinishAsk a;
      a.runs_dir = runs.string();
      a.run_id = "fin";
      a.input.input_run = input;
      a.input.input_start = 0;
      a.input.input_step = 5;
      a.keep_as_is = keep;
      a.tubes = tubes;
      a.grid_resolution = grid;
      try {
        carve_finish_job(job, runs.string(), mats, rules, a);
      } catch (const std::exception& e) {
        return e.what();
      }
      return "";
    };
    auto has = [](const std::string& s, const char* w) { return s.find(w) != std::string::npos; };
    std::string r = refusal("F", true, false, 0);
    std::printf("  keep_as_is on a final: %s\n", r.c_str());
    check(has(r, "applies to a frame of a preview on a coarser grid") && has(r, "a final"),
          "\"Keep it as it is\" on a final frame is refused");
    r = refusal("Q", true, false, 0);
    check(has(r, "applies to a frame of a preview on a coarser grid") && has(r, "own grid"),
          "\"Keep it as it is\" on a preview that ran on the job's own grid is refused");
    r = refusal("P", true, true, 0);
    check(has(r, "\"finish.tubes\" does not apply"), "\"Keep it as it is\" with tubes is refused");
    r = refusal("P", true, false, 64);
    check(has(r, "\"finish.grid_resolution\" does not apply"), "\"Keep it as it is\" with a grid is refused");
    r = refusal("F", false, false, 96);
    check(has(r, "moves a frame to another grid"), "a grid other than the job's for a final frame is refused");
    r = refusal("P", false, false, 40);
    check(has(r, "under the preview's grid"), "a grid under the preview's is refused");
    r = refusal("P", true, false, 0);
    std::printf("  keep_as_is on a coarse preview: %s\n", r.c_str());
    check(has(r, "is gone"), "\"Keep it as it is\" on a coarse preview frame passes the refusals");
    r = refusal("P", false, false, 0);
    std::printf("  finish it on a coarse preview: %s\n", r.c_str());
    check(!has(r, "does not apply") && !has(r, "applies to a frame") && !has(r, "moves a frame") &&
              !has(r, "under the preview's grid") && !has(r, "is gone"),
          "\"Finish it\" on a coarse preview frame passes the refusals (its step's end is read from its design)");
    fs::remove_all(runs);
  }
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
