// to_carve.inc -- THE CARVE (carve.hpp; stage 7, step 1 "Port"). Included at the end of run_job.cpp,
// inside `namespace topopt`, after to_run.inc: it uses the same job setup the run uses
// (build_job_setup, resolve_design_domain, design_domain_mask), so the kept parts, keep-outs and
// keep-clears are the run's own, and the same finish and check `run` and `analyze` use. Nothing in
// `run` calls it.
//
// Ported from the trial's `grow --carve --carve-fill` route: grow_job's --carve-fill branch and
// grow_carve in to_grow.inc (local/s7-pathb 23397990; the route's commits dd4348f7, 39308b99,
// 4edf085b, 4e29a719, d5a29a18, bd509973, 253cfeed). Left out, because the fill route never reaches
// them: the grower (with a fill start nothing is grown, drawn, melted or knifed), the hole-array
// start (--carve-baseline), the start-only check (--carve-dry) and the ladder made from the start's
// own weight (a run without a reference).
//
// ★ BYTE FOR BYTE. The replays of the trial's paths must give its step designs (rung<r>.fill.f64)
// bit for bit. So every expression on the carve's path is the trial's, AS WRITTEN, and every call
// with an effect on the process runs in the trial's order: the solver's threads are pinned where the
// trial pinned them (the checks re-run the job's setup, which re-pins them), the start's check runs
// before the optimiser's options are taken (it registers the job's analysis switches), and each
// step's check runs before the next step. Do not reorder or precompute an expression here: arm64
// clang fuses `a - b * c` into one rounding, and a changed expression changes the last bit.

bool carve_step_end_from_name(const std::string& name, CarveStepEnd* out) {
  if (name == "settled10") {
    if (out != nullptr) *out = CarveStepEnd::Settled10;
    return true;
  }
  if (name == "quiet3") {
    if (out != nullptr) *out = CarveStepEnd::Quiet3;
    return true;
  }
  if (name == "net10") {
    if (out != nullptr) *out = CarveStepEnd::Net10;
    return true;
  }
  return false;
}

const char* carve_step_end_name(CarveStepEnd rule) {
  switch (rule) {
    case CarveStepEnd::Settled10:
      return "settled10";
    case CarveStepEnd::Quiet3:
      return "quiet3";
    case CarveStepEnd::Net10:
      return "net10";
  }
  return "settled10";
}

bool carve_check_frames_from_name(const std::string& name, CarveCheckFrames* out) {
  CarveCheckFrames r;
  if (name == "step_ends") r = CarveCheckFrames::StepEnds;
  else if (name == "every_frame") r = CarveCheckFrames::EveryFrame;
  else return false;
  if (out != nullptr) *out = r;
  return true;
}

const char* carve_check_frames_name(CarveCheckFrames rule) {
  switch (rule) {
    case CarveCheckFrames::StepEnds:
      return "step_ends";
    case CarveCheckFrames::EveryFrame:
      return "every_frame";
  }
  return "step_ends";
}

namespace {

// ── THE CHECK'S CODE (his decision via #362, 12-12; release 30; carve_words.hpp section 3) ─────────────────────────
// Why a refused check gave no reading, from the exception's TYPE (never its words): std::bad_alloc out_of_memory; a
// file or folder the check could not write (JobWriteError: write_text_file, analyze's output folder; FieldsWriteError:
// fields.bin; a file system error; a full disk as a system error) free_space; the part giving the check nothing to
// hold (JobShapeError: fixture faces tagged no voxels) check_shape_unusable; anything else engine_fault. A check that
// returns with no printed grams is check_shape_unusable by its own result (the finish's passes, the carve's checks).
// ONE FUNCTION for both: the finish's check (to_carve_finish.inc) and the carve's own checks, which the redo's pick
// reads (the reviewer 12-13: the redo gives the same check_code path, decided by the same function).
const char* finish_check_code(const std::exception& e) {
  if (dynamic_cast<const std::bad_alloc*>(&e) != nullptr) return kCarveCheckOutOfMemory;
  if (dynamic_cast<const JobWriteError*>(&e) != nullptr || dynamic_cast<const FieldsWriteError*>(&e) != nullptr ||
      dynamic_cast<const std::filesystem::filesystem_error*>(&e) != nullptr)
    return kCarveCheckFreeSpace;
  if (const auto* s = dynamic_cast<const std::system_error*>(&e))
    if (s->code() == std::errc::no_space_on_device) return kCarveCheckFreeSpace;
  if (dynamic_cast<const JobShapeError*>(&e) != nullptr) return kCarveCheckShapeUnusable;
  return kCarveCheckEngineFault;
}

// ONE SHAPE'S FULL CHECK ON ITS OWN SURFACE (stage 7 step 8, "Full strength check: Every frame"): the design `d`'s
// own surface (its 0.5 crossing on the solve grid, the surface a frame is drawn with; the start's own check reads its
// fill the same way) written as `<dir>/<name>.stl`, and the check `analyze` runs on it, into `<dir>/<name>_check/`.
// Both are deleted once the numbers are read: only the numbers stay (in the frame and carve.json). The check re-runs
// the job's setup, which re-pins the solver's threads: the caller pins them again after. `stand_in` (TEST ONLY,
// CarveOptions::check_stand_in): called in place of analyze_job; empty: the check itself.
struct CarveCheck {
  double margin = -1.0;  // the check's margin (x the load); -1 = no reading
  double grams = 0.0;    // printed grams (walls and infill), as the check reads them
  double solid = 0.0;    // solid grams (the file's enclosed volume)
  double peak = 0.0;     // MPa
  double seconds = 0.0;  // the surface, the check and the clean-up
  std::string refused;   // why there is no reading (empty: read)
  std::string code;      // ... as the finish's machine code (finish_check_code; empty: read)
  bool read() const { return refused.empty() && grams > 0.0 && margin >= 0.0; }
};

CarveCheck carve_check_surface(const JobDescription& job, const std::string& job_dir, const MaterialLibrary& materials,
                               const SettingsRules& rules, const VoxelGrid& G, const std::vector<double>& d,
                               const std::string& dir, const std::string& name,
                               const std::function<AnalyzeJobResult()>& stand_in) {
  const auto t0 = std::chrono::steady_clock::now();
  CarveCheck c;
  const std::string stl = join_path(dir, name + ".stl"), cdir = join_path(dir, name + "_check");
  const TriangleMesh m = marching_cubes(G, d, 0.5);
  if (m.empty()) {
    c.refused = "the shape has no surface";
    c.code = kCarveCheckShapeUnusable;  // no material to check
  } else {
    write_stl_file(stl, m);
    try {
      // ITS OWN SOLVER STATE (fea.hpp SolverRunState): the optimiser is mid-step, and its solves carry state from
      // one to the next (the multigrid latches, the recycle and GenEO bases); the check's solves run on a fresh
      // state of their own, so the step goes on exactly as it would without the check.
      SolverRunState own;
      const fea_detail::RunStateScope own_scope(&own);
      const AnalyzeJobResult ar =
          stand_in ? stand_in() : analyze_job(job, job_dir, cdir, materials, rules, stl, SmoothRequest{});
      c.margin = ar.analysis.margin_effective;
      c.peak = ar.analysis.max_von_mises;
      c.grams = ar.voxel_mass_grams;
      c.solid = ar.mesh_mass_grams;
      if (!(c.grams > 0.0)) {
        c.refused = "the check read no material (the file was refused: the lines above say why)";
        c.code = kCarveCheckShapeUnusable;
      }
    } catch (const std::exception& e) {
      c.refused = std::string("the check refused: ") + e.what();
      c.code = finish_check_code(e);
    }
  }
  std::error_code ec;
  std::filesystem::remove(stl, ec);
  std::filesystem::remove_all(cdir, ec);
  c.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return c;
}

}  // namespace

// HOW A STEP ENDS: the one switch point (carve.hpp, CarveStepEnd). Each rule becomes the level
// set's own settings here; nothing else in the carve reads the rule. settled10 is the trial's
// `--carve-settle s --carve-settle-rounds n --carve-settle-cap c` (PlsmOptions::settle_cubes);
// quiet3 is the same stop with a tenth of the limit and 3 rounds; net10 measures the net move over
// 10 counted rounds (PlsmOptions::settle_span) against 10 x the limit.
void carve_step_end(const CarveOptions& opt, double h, MinimizePlasticOptions& o, std::string& json) {
  switch (opt.step_end) {
    case CarveStepEnd::Settled10: {
      // ★ THE CAREFUL STEP WITH THE CALM SURFACE OFF (stage 7, the careful-settle study of 12-12/13; TOSurface,
      // the coordinator and the reviewer's rule): plastic moves, the calm surface off (the job's plsm.calm and
      // TOPOPT_CALM both unset). Measured with the re-fit every 5 rounds as written: the motor mount at 32 (4.2 mm
      // cubes, 168 design cubes) ran both steps to the 300-round cap, and so did the bracket at the job's far
      // asymptotes (its second step 2.44x against 2.85x when it settles). Two causes: (1) MMA's far asymptotes
      // (mma_asymptote_boxes 0, what a job sends unless it says otherwise) send every coefficient to the edge of
      // its move box each round (the mount's skin moved 0.16-0.32 of a cube every round); (2) the re-fit's fit
      // error moves the skin every 5th round, differently each time (the mount: up to 1.8 mm rms), and the step
      // spends the next rounds moving back (0.09, 0.07, 0.04, 0.02, 0.02 of a cube) and lands somewhere a little
      // different. 10c's rule (the two moves across a re-fit not counted) cannot settle it: the third to fifth
      // rounds after each re-fit still move over the line. So this step:
      //  - takes the gentle asymptotes, 4 move boxes, when the job sends 0 (far); a job's own value is kept;
      //  - lets MMA pull a flipping knot's asymptotes as near as 0.02 move boxes (Svanberg's own ratio) instead of
      //    0.5: measured on the motor mount at 64 (2.1 mm cubes), half to three quarters of the skin's knots change
      //    direction every round, their asymptotes sit at the 0.5 floor from round 19 on, and at the floor each
      //    still moves about a quarter box a round, so the skin moved 0.02-0.04 of a cube a round (two thirds of
      //    it a two-round back-and-forth) to the cap (PlsmOptions::mma_asymptote_floor);
      //  - holds the skin's slope at one by rescaling every coefficient each round (the skin does not move)
      //    instead of the re-fit every 5 rounds; a re-fit only once the slope's spread leaves 1.5 x (the slope
      //    mark's own bar) the spread the last fit left, and 10c's rule on its two moves (plsm.cpp careful_step);
      //  - ends by the per-round rule as written (settle_rounds under settle_cubes, at most settle_cap).
      // The calm surface on (no re-fit, as merged), remove only (Generative Design) and every other rule: as
      // written (the same bytes).
      const bool calm = o.plsm.calm_auto || o.plsm.calm_weight > 0.0 || std::getenv("TOPOPT_CALM") != nullptr;
      if (!calm && !opt.remove_only) {
        const bool far = !(o.plsm.mma_asymptote_boxes > 0.0);
        if (far) o.plsm.mma_asymptote_boxes = 4.0;
        o.plsm.careful_rescale = true;
        o.plsm.careful_spread = 1.5;
        o.plsm.mma_asymptote_floor = 0.02;
        o.plsm.settle_skip_refit = true;
        o.plsm.settle_cubes = opt.settle_cubes;
        o.plsm.settle_rounds = opt.settle_rounds;
        o.plsm.max_iterations = opt.settle_cap;
        std::fprintf(stderr,
                     "[carve] step end settled10, the calm surface off: a step ends once the skin moves under %.4f "
                     "of a cube (%.4f mm) per iteration for %d iterations in a row, and that last shape is the "
                     "step's design; at most %d iterations a step; MMA's asymptotes %.3g move boxes%s, as near as "
                     "%.3g; the skin's slope held by rescaling, a re-fit only as the backstop\n",
                     opt.settle_cubes, opt.settle_cubes * h, opt.settle_rounds, opt.settle_cap,
                     o.plsm.mma_asymptote_boxes, far ? " (the job's 0, far, made gentle for this step)" : "",
                     o.plsm.mma_asymptote_floor);
        json += ", \"settle_cubes\": " + std::to_string(opt.settle_cubes) + ", \"settle_mm\": " +
                std::to_string(opt.settle_cubes * h) + ", \"settle_rounds\": " + std::to_string(opt.settle_rounds) +
                ", \"settle_cap\": " + std::to_string(opt.settle_cap) + ", \"asymptote_boxes\": " +
                std::to_string(o.plsm.mma_asymptote_boxes) + ", \"asymptote_floor\": " +
                std::to_string(o.plsm.mma_asymptote_floor) + ", \"slope\": \"rescale\"";
        return;
      }
      o.plsm.settle_cubes = opt.settle_cubes;
      o.plsm.settle_rounds = opt.settle_rounds;
      o.plsm.max_iterations = opt.settle_cap;
      std::fprintf(stderr,
                   "[carve] step end settled10: a step ends once the skin moves under %.4f of a cube (%.4f mm) "
                   "per iteration for %d iterations in a row, and that last shape is the step's design; at most "
                   "%d iterations a step\n",
                   opt.settle_cubes, opt.settle_cubes * h, opt.settle_rounds, opt.settle_cap);
      json += ", \"settle_cubes\": " + std::to_string(opt.settle_cubes) + ", \"settle_mm\": " +
              std::to_string(opt.settle_cubes * h) + ", \"settle_rounds\": " + std::to_string(opt.settle_rounds) +
              ", \"settle_cap\": " + std::to_string(opt.settle_cap);
      return;
    }
    case CarveStepEnd::Quiet3: {
      // The same measure as settled10 (PlsmOptions::settle_cubes), a tenth of its limit, 3 rounds.
      const double quiet = opt.settle_cubes / 10.0;
      o.plsm.settle_cubes = quiet;
      o.plsm.settle_rounds = 3;
      o.plsm.max_iterations = opt.settle_cap;
      std::fprintf(stderr,
                   "[carve] step end quiet3: a step ends once the skin moves under %.5f of a cube (%.5f mm, a "
                   "tenth of %.4f) per iteration for 3 iterations in a row, and that last shape is the step's "
                   "design; at most %d iterations a step\n",
                   quiet, quiet * h, opt.settle_cubes, opt.settle_cap);
      json += ", \"settle_cubes\": " + std::to_string(quiet) + ", \"settle_mm\": " + std::to_string(quiet * h) +
              ", \"settle_rounds\": 3, \"settle_cap\": " + std::to_string(opt.settle_cap);
      return;
    }
    case CarveStepEnd::Net10: {
      // The net move over 10 counted rounds (PlsmOptions::settle_span), under 10 x the limit, once.
      const double net = opt.settle_cubes * 10.0;
      o.plsm.settle_cubes = net;
      o.plsm.settle_rounds = 1;
      o.plsm.settle_span = 10;
      o.plsm.max_iterations = opt.settle_cap;
      std::fprintf(stderr,
                   "[carve] step end net10 (the preview): a step ends once the shape is within %.4f of a cube "
                   "(%.4f mm, 10 x %.4f) of the shape 10 counted iterations earlier, and that last shape is the "
                   "step's design; at most %d iterations a step\n",
                   net, net * h, opt.settle_cubes, opt.settle_cap);
      json += ", \"settle_cubes\": " + std::to_string(net) + ", \"settle_mm\": " + std::to_string(net * h) +
              ", \"settle_rounds\": 1, \"settle_span\": 10, \"settle_cap\": " + std::to_string(opt.settle_cap);
      return;
    }
  }
}

namespace {

// One fill file (--fill, --ref; carve.hpp, CarveOptions::fill): raw float32 per solve voxel, or
// float64 when the name ends ".f64" (a carve's saved step); its sidecar must name `g`, the job's
// solve grid, voxel for voxel. The trial's reader (grow_job's read_fill), unchanged.
std::vector<double> carve_read_fill(const std::string& path, const std::string& flag, const VoxelGrid& g) {
  const std::size_t n = g.voxel_count();
  const double h = g.spacing;
  // The sidecar: <file>.json, else the name less ".f32", else less ".fill.f32" (x.fill.f32 -> x.json).
  std::string side = path + ".json";
  for (const char* ext : {".f32", ".fill.f32"}) {
    const std::string e(ext);
    if (!std::filesystem::exists(side) && path.size() > e.size() &&
        path.compare(path.size() - e.size(), e.size(), e) == 0)
      side = path.substr(0, path.size() - e.size()) + ".json";
  }
  std::ifstream sj(side);
  if (!sj) throw JobError("carve " + flag + ": no sidecar for " + path + " (origin, h, n)");
  const std::string text((std::istreambuf_iterator<char>(sj)), std::istreambuf_iterator<char>());
  try {
    const flexible::json::Value doc = flexible::json::parse(text, side);
    const flexible::json::Value& jo = flexible::json::as_array(flexible::json::require(doc, "origin", side), "origin");
    const flexible::json::Value& jn = flexible::json::as_array(flexible::json::require(doc, "n", side), "n");
    const double jh = flexible::json::as_number(flexible::json::require(doc, "h", side), "h");
    if (jo.arr.size() != 3 || jn.arr.size() != 3) throw JobError("origin and n take three numbers");
    const double ox = flexible::json::as_number(jo.arr[0], "origin"), oy = flexible::json::as_number(jo.arr[1], "origin"),
                 oz = flexible::json::as_number(jo.arr[2], "origin");
    const int nx = flexible::json::as_int(jn.arr[0], "n"), ny = flexible::json::as_int(jn.arr[1], "n"),
              nz = flexible::json::as_int(jn.arr[2], "n");
    if (nx != g.nx || ny != g.ny || nz != g.nz || std::fabs(jh - h) > 1e-4 || std::fabs(ox - g.origin.x) > 1e-4 ||
        std::fabs(oy - g.origin.y) > 1e-4 || std::fabs(oz - g.origin.z) > 1e-4) {
      char why[512];
      std::snprintf(why, sizeof(why),
                    "the fill's grid (%d x %d x %d at %.6f mm from %.6f %.6f %.6f) is not this job's solve grid "
                    "(%d x %d x %d at %.6f mm from %.6f %.6f %.6f)",
                    nx, ny, nz, jh, ox, oy, oz, g.nx, g.ny, g.nz, h, g.origin.x, g.origin.y, g.origin.z);
      throw JobError(why);
    }
  } catch (const JobError& e) {
    throw JobError("carve " + flag + ": " + e.what());
  } catch (const std::exception& e) {
    throw JobError("carve " + flag + ": " + side + ": " + e.what());
  }
  std::ifstream ff(path, std::ios::binary);
  if (!ff) throw JobError("carve " + flag + ": cannot read " + path);
  const bool f64 = path.size() > 4 && path.compare(path.size() - 4, 4, ".f64") == 0;
  std::vector<double> out(n);
  if (f64) {
    ff.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n * sizeof(double)));
    if (static_cast<std::size_t>(ff.gcount()) != n * sizeof(double) || ff.peek() != std::char_traits<char>::eof())
      throw JobError("carve " + flag + ": " + path + " is not " + std::to_string(n) + " float64 values");
  } else {
    std::vector<float> raw(n);
    ff.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(n * sizeof(float)));
    if (static_cast<std::size_t>(ff.gcount()) != n * sizeof(float) || ff.peek() != std::char_traits<char>::eof())
      throw JobError("carve " + flag + ": " + path + " is not " + std::to_string(n) + " float32 values");
    for (std::size_t v = 0; v < n; ++v) out[v] = static_cast<double>(raw[v]);
  }
  for (std::size_t v = 0; v < n; ++v)
    if (!std::isfinite(out[v])) throw JobError("carve " + flag + ": a value is not a number at voxel " + std::to_string(v));
  return out;
}

// WHEN A FRAME IS DUE (the plan's "snapshots every 5 rounds plus each step's end", the trial's timing): round 1
// (the start as the level set holds it), every `every` rounds, and each step's end. The frames themselves are
// to_carve_frames.inc's (frames.bin, FRAME lines).
bool carve_frame_due(const DensitySnapshotEvent& ev, int every) {
  return ev.boundary || ev.iteration == 1 || ev.iteration % every == 0;
}

// TEST ONLY (--frames-stl; step 3's decode test): the trial's snapshot mesh of a frame, the design's
// marching-cubes surface at 0.5 (frames_stl/r<step>_i<round>[_end].stl, the trial's names), and beside it
// the same frame read back from frames.bin on disk and meshed the same way (..._q8.stl), and the frame as
// shown, read back the same way (..._shown.stl).
void carve_write_frame_stl(const std::string& sdir, const CarveFrameFile& frames, const CarveFrame& f,
                           const VoxelGrid& G, const std::vector<double>& density) {
  char nm[64];
  std::snprintf(nm, sizeof(nm), "r%d_i%04d%s", f.step, f.round, (f.flags & kFrameStepEnd) ? "_end" : "");
  write_stl_file(join_path(sdir, std::string(nm) + ".stl"), marching_cubes(G, density, 0.5));
  write_stl_file(join_path(sdir, std::string(nm) + "_q8.stl"), marching_cubes(G, frames.read_back(f, false), 0.5));
  write_stl_file(join_path(sdir, std::string(nm) + "_shown.stl"), marching_cubes(G, frames.read_back(f, true), 0.5));
}

// The exact decimal of a number for the recipe (a redo reads back the same double).
std::string carve_num17(double v) {
  char b[40];
  std::snprintf(b, sizeof(b), "%.17g", v);
  return b;
}

// THE SOFT FLOOR'S BAND (stage 7 step 10c): the part's own, a tenth of the design box's shortest side, never under 2
// cubes (so it always reaches past the box's first cube layer); or the band given (TEST ONLY).
double carve_soft_floor_band_used(const CarveOptions& opt, const JobDescription& job, double h) {
  if (opt.soft_floor_band_mm > 0.0) return opt.soft_floor_band_mm;
  return soft_floor_band_for_box(job.design_box.min, job.design_box.max, h);
}

// ── RESUME (stage 7 step 15, the engine half): resume.json, a start's record of its last step end that is not the
// path's end, written at each one (carve_job). Everything a later step reads from the steps before it: where it
// carries on, the step design and remove-only limit it starts from, frames.bin's length to that step's end frame,
// the frame list and the steps' records as carve.json will list them, the first split, the last checked shape's
// weight (the "about" grams between step ends), and the estimate and check counts. Doubles that feed a frame are
// kept exactly (hex floats).
std::string carve_hex(double x) {
  char b[48];
  std::snprintf(b, sizeof(b), "%a", x);
  return std::string("\"") + b + "\"";
}
struct CarveResumeRecord {
  std::size_t next = 0;             // the step (index into the ladder) the run carries on at
  std::vector<double> ladder;       // the steps' targets, as this start's run made them (they must be the same)
  std::uint64_t frames_bytes = 0;   // frames.bin up to the last step end frame
  std::vector<CarveFrame> frames;   // the frames written so far
  std::string rungs_json;           // carve.json's "rungs" entries so far
  std::string fill_path, state_path;
  std::vector<double> fill;         // the last step's design, exactly
  int first_split = -1;
  double about_af = 0.0, about_g = 0.0, estimate_s = 0.0, frame_check_s = 0.0, t = 0.0;
  int estimates = 0, frames_checked = 0, frames_refused = 0;
  std::vector<int> resumed_at;      // the steps earlier carries-on began at
};
CarveResumeRecord carve_read_resume(const std::string& path, const std::string& cdir, std::size_t n) {
  namespace fj = flexible::json;
  std::ifstream in(path);
  if (!in)
    throw JobError("carve: resume: this start has no step end to carry on from (" + path + "): run it from its start");
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const fj::Value doc = fj::parse(text, path);
  auto num = [&](const fj::Value& o, const char* k) { return fj::as_number(fj::require(o, k, path), k); };
  auto hex = [&](const fj::Value& o, const char* k) {
    const std::string v = fj::as_string(fj::require(o, k, path), k);
    char* end = nullptr;
    const double x = std::strtod(v.c_str(), &end);
    if (end == v.c_str()) throw JobError("carve: resume: " + path + ": \"" + k + "\" is not a number");
    return x;
  };
  if (fj::as_int(fj::require(doc, "version", path), "version") != 1)
    throw JobError("carve: resume: " + path + " is from another build");
  CarveResumeRecord r;
  r.next = static_cast<std::size_t>(fj::as_int(fj::require(doc, "next_step", path), "next_step"));
  for (const fj::Value& x : fj::as_array(fj::require(doc, "ladder", path), "ladder").arr) {
    const std::string v = fj::as_string(x, "ladder");
    r.ladder.push_back(std::strtod(v.c_str(), nullptr));
  }
  r.frames_bytes = static_cast<std::uint64_t>(num(doc, "frames_bytes"));
  r.rungs_json = fj::as_string(fj::require(doc, "rungs_json", path), "rungs_json");
  r.fill_path = join_path(cdir, fj::as_string(fj::require(doc, "fill", path), "fill"));
  const std::string st = fj::as_string(fj::require(doc, "state", path), "state");
  if (!st.empty()) r.state_path = join_path(cdir, st);
  r.first_split = fj::as_int(fj::require(doc, "first_split", path), "first_split");
  r.about_af = hex(doc, "about_af");
  r.about_g = hex(doc, "about_g");
  r.t = hex(doc, "t");
  r.estimates = fj::as_int(fj::require(doc, "estimates", path), "estimates");
  r.estimate_s = num(doc, "estimate_s");
  r.frames_checked = fj::as_int(fj::require(doc, "frames_checked", path), "frames_checked");
  r.frames_refused = fj::as_int(fj::require(doc, "frames_refused", path), "frames_refused");
  r.frame_check_s = num(doc, "frame_check_s");
  for (const fj::Value& x : fj::as_array(fj::require(doc, "resumed_at", path), "resumed_at").arr)
    r.resumed_at.push_back(fj::as_int(x, "resumed_at"));
  for (const fj::Value& x : fj::as_array(fj::require(doc, "frames", path), "frames").arr) {
    CarveFrame f;
    f.step = fj::as_int(fj::require(x, "step", path), "step");
    f.round = fj::as_int(fj::require(x, "round", path), "round");
    f.flags = static_cast<std::uint32_t>(num(x, "flags"));
    f.pieces = fj::as_int(fj::require(x, "pieces", path), "pieces");
    f.share = hex(x, "share");
    f.grams = hex(x, "grams");
    f.margin = hex(x, "margin");
    f.estimate = hex(x, "estimate");
    f.t = hex(x, "t");
    f.joined = fj::as_int(fj::require(x, "joined", path), "joined");
    f.check_s = hex(x, "check_s");
    f.check_refused = fj::as_string(fj::require(x, "check_refused", path), "check_refused");
    f.offset = static_cast<std::uint64_t>(num(x, "offset"));
    f.bytes = static_cast<std::uint32_t>(num(x, "bytes"));
    r.frames.push_back(f);
  }
  // The last step's design, exactly as the stopped run saved it (raw little-endian float64).
  std::ifstream fin(r.fill_path, std::ios::binary);
  r.fill.resize(n);
  fin.read(reinterpret_cast<char*>(r.fill.data()), static_cast<std::streamsize>(n * sizeof(double)));
  if (!fin || fin.gcount() != static_cast<std::streamsize>(n * sizeof(double)) || fin.peek() != EOF)
    throw JobError("carve: resume: the last step's design " + r.fill_path + " is not this run's grid");
  return r;
}
void carve_write_resume(const std::string& path, const CarveResumeRecord& r) {
  std::string j = "{\"version\": 1, \"next_step\": " + std::to_string(r.next) + ", \"ladder\": [";
  for (std::size_t q = 0; q < r.ladder.size(); ++q) j += (q ? ", " : "") + carve_hex(r.ladder[q]);
  j += "], \"frames_bytes\": " + std::to_string(r.frames_bytes) + ", \"fill\": " + json_str(r.fill_path) +
       ", \"state\": " + json_str(r.state_path) + ", \"first_split\": " + std::to_string(r.first_split) +
       ", \"about_af\": " + carve_hex(r.about_af) + ", \"about_g\": " + carve_hex(r.about_g) + ", \"t\": " +
       carve_hex(r.t) + ", \"estimates\": " + std::to_string(r.estimates) + ", \"estimate_s\": " +
       std::to_string(r.estimate_s) + ", \"frames_checked\": " + std::to_string(r.frames_checked) +
       ", \"frames_refused\": " + std::to_string(r.frames_refused) + ", \"frame_check_s\": " +
       std::to_string(r.frame_check_s) + ", \"resumed_at\": [";
  for (std::size_t q = 0; q < r.resumed_at.size(); ++q) j += (q ? ", " : "") + std::to_string(r.resumed_at[q]);
  j += "],\n \"frames\": [";
  for (std::size_t q = 0; q < r.frames.size(); ++q) {
    const CarveFrame& f = r.frames[q];
    j += std::string(q ? "," : "") + "\n  {\"step\": " + std::to_string(f.step) + ", \"round\": " +
         std::to_string(f.round) + ", \"flags\": " + std::to_string(f.flags) + ", \"pieces\": " +
         std::to_string(f.pieces) + ", \"share\": " + carve_hex(f.share) + ", \"grams\": " + carve_hex(f.grams) +
         ", \"margin\": " + carve_hex(f.margin) + ", \"estimate\": " + carve_hex(f.estimate) + ", \"t\": " +
         carve_hex(f.t) + ", \"joined\": " + std::to_string(f.joined) + ", \"check_s\": " + carve_hex(f.check_s) +
         ", \"check_refused\": " + json_str(f.check_refused) + ", \"offset\": " + std::to_string(f.offset) +
         ", \"bytes\": " + std::to_string(f.bytes) + "}";
  }
  j += "\n ],\n \"rungs_json\": " + json_str(r.rungs_json) + "\n}\n";
  // whole or not at all: a stop while it is written leaves the one before
  {
    std::ofstream out(path + ".part", std::ios::binary | std::ios::trunc);
    out << j;
    if (!out) throw JobError("carve: cannot write " + path + ".part");
  }
  std::error_code ec;
  std::filesystem::rename(path + ".part", path, ec);
  if (ec) throw JobError("carve: cannot write " + path + ": " + ec.message());
}

}  // namespace

CarveJobResult carve_job(const JobDescription& job_asked, const std::string& job_dir, const std::string& out_dir,
                         const MaterialLibrary& materials, const SettingsRules& rules, const CarveOptions& opt) {
  const auto t_all = std::chrono::steady_clock::now();
  const bool redo = !opt.redo.input_run.empty();  // a redo (carve_redo_job): one step of a path, redone
  // STEP 12B: the job as it runs. Its resolution is the one asked, or with carve.resolution_fallback the one the
  // preview's grid used (carve_setup_on_grid below), so the run and every check it makes are on one grid.
  JobDescription job = job_asked;
  {
    const std::string why = carve_grid_keys_refusal(opt.role, job.resolution, opt.resolution_fallback);
    if (!why.empty()) throw JobError("carve: " + why);
  }
  // ── THE JOB'S OWN SETUP (the trial's grow_job, its --carve-fill branch) ──────────────────────
  if (opt.threads > 0) fea_set_matfree_threads(opt.threads);
  refuse_flexible_job(job, "carve_job");
  if (job.mode != "minimize_plastic") throw JobError("carve: unsupported mode: " + job.mode);
  if (materials.find(job.material) == materials.end())
    throw JobError("material \"" + job.material + "\" is not in the material library");
  if (opt.start_seed < 0 && (opt.fill.empty() || (opt.ref.empty() && !opt.move_only)))
    throw JobError("carve: give the start (--fill) and the reference (--ref), or a made start (--start-seed)");
  if (opt.start_seed >= 0 && !opt.fill.empty())
    throw JobError("carve: give one start: a file (--fill) or a made start (--start-seed), not both");
  if (opt.soft_floor && opt.remove_only)
    throw JobError("carve: the soft floor is Topology Optimization's: it is refused with --remove-only (Generative "
                   "Design)");
  if (opt.soft_floor && !job.has_design_box) throw JobError("carve: the soft floor needs the job's design box");
  if (!(opt.settle_cubes > 0.0) || opt.settle_cubes >= 1.0 || opt.settle_rounds < 1 || opt.settle_cap < 1 ||
      opt.snap_every < 1)
    throw JobError("carve: the settle limit is a share of a cube above 0 and under 1; its rounds, its cap and the "
                   "frame spacing are 1 or more");
  const bool model_is_mesh = part_format_for_path(job.model) != PartFormat::Step;
  StepModel model;
  try {
    model = import_part_file_resolved(join_path(job_dir, job.model));
  } catch (const PartError& e) {
    throw JobError(std::string("cannot import model \"") + job.model + "\": " + e.what());
  }
  // THE run's own setup: the kept bodies, keep-outs and keep-clears are the run's. With carve.resolution_fallback
  // (a preview; step 12b, to_carve_grid.inc) one step finer at a time until a load or kept region clears the floor.
  CarveGridWalk grid_walk;
  JobSetup setup = carve_setup_on_grid(job, model, model_is_mesh, materials, opt, &grid_walk);
  const SolvedDesignDomain domain = resolve_design_domain(setup.grid, setup.bcs, setup.options);
  const DesignMask mask = design_domain_mask(domain, setup.options);
  const VoxelGrid& G = domain.grid;
  const std::size_t n = G.voxel_count();
  const double h = G.spacing;
  // STEP 12B (TOSolver's 12-10 ruling): A PREVIEW ON A COARSER GRID CHECKS AT THE FINAL GRID. Every full check (the
  // start's, each step's end, a checked frame) reads the file at carve.resolution_fallback, the chosen Quality's
  // resolution: the coarse grid's own check reads about 1.5x too strong (the motor mount's 0.5 step: 17.51x at 45,
  // 11.25x at 64, the same step redone at 64 11.69x), so the numbers on the frames and the path's end are the final
  // grid's. The frames between step ends carry the run's own estimate on its grid scaled by the latest calibration:
  // the check at the final grid over the run's own reading of the same shape (the start's own check on this grid,
  // then each step's end). Without the key, a final, or a preview on its own grid: the job's own grid, as before.
  const bool check_final_grid = opt.role == CarveRole::Preview && opt.resolution_fallback > job.resolution;
  JobDescription job_check = job;
  if (check_final_grid) job_check.resolution = opt.resolution_fallback;
  double about_scale = 1.0;  // the frames' estimate x this: the final grid's check over the run's own reading
  double end_estimate = -1.0;  // a coarse preview: the run's own estimate of the step's end design (its calibration)
  // The kept cubes (the joined check): the voxels the design mask pins solid, and the load and
  // anchor voxels, inside the allowed space. (The trial grouped them into 26-connected islands
  // first; the check reads only their union, so the answer is the same.)
  std::vector<std::size_t> kept_voxels;
  for (std::size_t v = 0; v < n; ++v) {
    const bool solid = G.tags[v] != VoxelTag::Empty;
    const MaskValue mv = mask.size() == n ? mask[v] : MaskValue::Active;
    const bool allowed = solid && mv != MaskValue::FrozenVoid;
    if (allowed && (mv == MaskValue::FrozenSolid || G.tags[v] == VoxelTag::Load || G.tags[v] == VoxelTag::Fixture))
      kept_voxels.push_back(v);
  }
  // THE START: a file (--fill), or made here (--start-seed; to_carve_start.inc). A made start without --ref
  // is its own reference: the steps are shares of its own weight.
  std::vector<double> made_start;
  std::string fill_name = opt.fill, ref_name = opt.ref;
  if (opt.start_seed >= 0) {
    const CarveStartResult st = carve_make_start(job, model, model_is_mesh, materials, G, mask, opt, out_dir);
    if (opt.start_only) {
      CarveJobResult result;
      result.summary_path = st.json_path;
      return result;
    }
    made_start = st.fill;
    fill_name = join_path(out_dir, "start.fill.f32");
    if (ref_name.empty()) ref_name = fill_name + " (the start itself)";
  }
  // STEP 12B, THE MOVE ACROSS GRIDS (a redo from a coarser preview; to_carve_grid.inc): a start file on another grid
  // is moved onto this one with this grid's own kept zone; a start on this grid is read exactly as before.
  CarveMoved moved_fill, moved_ref;
  bool ref_made_here = false;
  std::string ref_final_grid_json;  // a preview's reference made on the final grid (below)
  auto zone_here = [&](std::vector<char>* allowed_c, std::vector<char>* kept_c) {  // this grid's own kept zone
    allowed_c->assign(n, 0), kept_c->assign(n, 0);
    for (std::size_t v = 0; v < n; ++v) {
      const MaskValue mv = mask.size() == n ? mask[v] : MaskValue::Active;
      (*allowed_c)[v] = G.tags[v] != VoxelTag::Empty && mv != MaskValue::FrozenVoid;
      (*kept_c)[v] = (*allowed_c)[v] && (mv == MaskValue::FrozenSolid || G.tags[v] == VoxelTag::Load ||
                                         G.tags[v] == VoxelTag::Fixture);
    }
  };
  auto start_file_in = [&](const std::string& path, const std::string& flag, const std::string& name,
                           CarveMoved* rec) -> std::vector<double> {
    if (opt.move_across_grids) {
      VoxelGrid from;
      const std::vector<double> vals = carve_read_fill_any(path, flag, &from);
      if (!carve_grid_is(from, G)) {
        if (from.spacing < G.spacing - 1e-9)
          throw JobError("carve " + flag + ": " + path + " is on a finer grid (" + std::to_string(from.spacing) +
                         " mm cubes) than this job's (" + std::to_string(G.spacing) +
                         " mm): a design moves to the same or a finer grid");
        std::vector<char> allowed_c, kept_c;
        zone_here(&allowed_c, &kept_c);
        return carve_move_fill_file(path, flag, from, vals, G, allowed_c, kept_c, out_dir, name, rec);
      }
    }
    return carve_read_fill(path, flag, G);
  };
  if (opt.move_only) {  // TEST ONLY: the move alone
    if (opt.fill.empty() || !opt.move_across_grids) throw JobError("carve: --move-only takes --fill");
    start_file_in(opt.fill, "--fill", "moved", &moved_fill);
    if (!moved_fill.moved) throw JobError("carve: --move-only: " + opt.fill + " is already on this job's grid");
    const std::string mj = join_path(out_dir, "moved.json.record");
    std::ofstream(mj) << moved_fill.json << "\n";
    CarveJobResult result;
    result.summary_path = mj;
    return result;
  }
  const std::vector<double> fill_in =
      opt.start_seed >= 0 ? made_start : start_file_in(opt.fill, "--fill", "moved", &moved_fill);
  const std::vector<double> ref_in = [&]() -> std::vector<double> {
    if (opt.start_seed >= 0 && opt.ref.empty() && opt.role == CarveRole::Preview &&
        opt.resolution_fallback > job.resolution) {
      // STEP 12B (TOSolver's 12-10 ruling): a preview on a coarser grid weighs each step as the FINAL's same step.
      // Its reference is the same seed's start made on the final grid (the chosen Quality's, resolution_fallback),
      // moved onto this grid by signed distance with this grid's own kept zone (as Acoarse's reference was), so a
      // preview step, the "Whole path alongside" final's step and the redo of it carve to the same weight.
      const auto t_ref = std::chrono::steady_clock::now();
      try {
        JobDescription jf = job;
        jf.resolution = opt.resolution_fallback;
        const JobSetup sf = build_job_setup(jf, model, model_is_mesh, materials);
        const SolvedDesignDomain df = resolve_design_domain(sf.grid, sf.bcs, sf.options);
        const DesignMask mf = design_domain_mask(df, sf.options);
        CarveOptions so = opt;
        so.role = CarveRole::Final;  // made as the final makes it
        so.resolution_fallback = 0;
        so.start_only = false;
        so.dump_layout.clear();
        const std::string fdir = join_path(out_dir, "final_grid_start");
        std::error_code fe;
        std::filesystem::create_directories(fdir, fe);
        std::fprintf(stderr, "[carve] the reference: this start (seed %d) made on the final grid (resolution %d)\n",
                     opt.start_seed, opt.resolution_fallback);
        const CarveStartResult sr = carve_make_start(jf, model, model_is_mesh, materials, df.grid, mf, so, fdir);
        std::vector<char> allowed_c, kept_c;
        zone_here(&allowed_c, &kept_c);
        const std::vector<double> r = carve_move_fill_file(join_path(fdir, "start.fill.f32"), "the reference",
                                                           df.grid, sr.fill, G, allowed_c, kept_c, out_dir,
                                                           "ref_final_grid", &moved_ref);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_ref).count();
        char b[200];
        std::snprintf(b, sizeof(b), "{\"resolution\": %d, \"seed\": %d, \"seconds\": %.3f}", opt.resolution_fallback,
                      opt.start_seed, secs);
        ref_final_grid_json = b;
        std::fprintf(stderr, "[carve] the reference made on the final grid and moved here in %.1f s\n", secs);
        ref_name = moved_ref.file + " (this start, seed " + std::to_string(opt.start_seed) +
                   ", made on the final grid, resolution " + std::to_string(opt.resolution_fallback) +
                   ", moved onto this grid)";
        return r;
      } catch (const std::exception& e) {
        std::fprintf(stderr, "[carve] the reference: the final grid (resolution %d) cannot be set up (%s); the start "
                             "itself is the reference\n", opt.resolution_fallback, e.what());
      }
      return made_start;
    }
    if (opt.start_seed >= 0 && opt.ref.empty()) return made_start;
    if (moved_fill.moved && opt.move_ref_seed >= 0) {
      // The input run's own start, made on THIS grid from its seed (the same blob on both grids): a step's weight
      // here is the share of it the final path's step would carve to.
      CarveOptions so = opt;
      so.start_seed = opt.move_ref_seed;
      so.start_only = false;
      so.dump_layout.clear();
      std::fprintf(stderr, "[carve] the reference on this grid: the input run's start (seed %d), made here\n",
                   opt.move_ref_seed);
      const CarveStartResult st = carve_make_start(job, model, model_is_mesh, materials, G, mask, so, out_dir);
      ref_made_here = true;
      ref_name = join_path(out_dir, "start.fill.f32") + " (the input run's start, seed " +
                 std::to_string(opt.move_ref_seed) + ", made on this grid)";
      return st.fill;
    }
    return start_file_in(opt.ref, "--ref", "ref_moved", &moved_ref);
  }();
  if (moved_fill.moved) fill_name = moved_fill.file + " (moved from " + opt.fill + ")";
  if (moved_ref.moved && ref_final_grid_json.empty()) ref_name = moved_ref.file + " (moved from " + opt.ref + ")";
  if (fill_in.size() != n || mask.size() != n) throw JobError("carve: the start is not on the solve grid");

  // ── THE START (the trial's grow_carve from here on) ─────────────────────────────────────────
  const std::string cdir = out_dir;
  const std::string sdir = join_path(cdir, "frames_stl");  // TEST ONLY (--frames-stl)
  std::error_code mk;
  std::filesystem::create_directories(cdir, mk);
  if (opt.frames_stl) std::filesystem::create_directories(sdir, mk);
  auto frozen = [&](std::size_t i) {
    return mask[i] == MaskValue::FrozenSolid || G.tags[i] == VoxelTag::Load || G.tags[i] == VoxelTag::Fixture;
  };
  // THE START FILL: the file's values clamped to 0..1 on design voxels; kept parts solid, keep-outs
  // and the space outside the part empty.
  std::vector<double> fill(n, 0.0);
  std::size_t n_active = 0;
  for (std::size_t i = 0; i < n; ++i) {
    if (G.tags[i] == VoxelTag::Empty || mask[i] == MaskValue::FrozenVoid) continue;
    if (frozen(i)) { fill[i] = 1.0; continue; }
    fill[i] = std::clamp(fill_in[i], 0.0, 1.0);
    if (mask[i] == MaskValue::Active) ++n_active;
  }
  // A saved step (--fill rung<r>.fill.f64) is the design the run's next step starts from, value for
  // value (load and anchor voxels the mask leaves free included): it is the seed exactly, so a later
  // run carries on as the first run would have.
  if (opt.fill.size() > 4 && opt.fill.compare(opt.fill.size() - 4, 4, ".f64") == 0) fill = fill_in;
  const double f_start = carve_active_fraction(G, mask, fill);
  const double vox = h * h * h;
  std::fprintf(stderr,
               "[carve] carve, the fill %s: the start fills %.4f of the design space (%zu voxels of %.3f mm, "
               "%.0f mm^3 of design material)\n",
               fill_name.c_str(), f_start, n_active, h, f_start * n_active * vox);
  const std::string fill_stl = join_path(cdir, "start_fill.stl");
  write_stl_file(fill_stl, marching_cubes(G, fill, 0.5));
  // The start's own check (the check `analyze` runs, on the fill's surface). It also registers the
  // job's analysis switches before the optimiser runs: keep it here, before the options are taken.
  double start_margin = -1.0, start_grams = 0.0, start_solid_grams = 0.0;
  try {
    const AnalyzeJobResult ar =
        analyze_job(job, job_dir, join_path(cdir, "start_check"), materials, rules, fill_stl, SmoothRequest{});
    start_margin = ar.analysis.margin_effective;
    start_grams = ar.voxel_mass_grams;
    start_solid_grams = ar.mesh_mass_grams;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[carve] the start's check refused: %s\n", e.what());
  }
  std::fprintf(stderr, "[carve] the start's own check (the fill's surface): margin %.3f, %.1f g printed (%.1f g solid)\n",
               start_margin, start_grams, start_solid_grams);
  if (check_final_grid) {
    const double m_own = start_margin;
    try {
      const AnalyzeJobResult ar = analyze_job(job_check, job_dir, join_path(cdir, "start_check_final_grid"), materials,
                                              rules, fill_stl, SmoothRequest{});
      start_margin = ar.analysis.margin_effective;
      start_grams = ar.voxel_mass_grams;
      start_solid_grams = ar.mesh_mass_grams;
      if (m_own > 0.0 && start_margin > 0.0) about_scale = start_margin / m_own;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "[carve] the start's check at the final grid refused: %s\n", e.what());
    }
    std::fprintf(stderr, "[carve] the preview checks at the final grid (resolution %d): the start reads margin %.3f, "
                         "%.1f g printed (%.1f g solid) there; the run's own estimates x %.4f until the first step's end\n",
                 job_check.resolution, start_margin, start_grams, start_solid_grams, about_scale);
  }
  std::string json = "{\n  \"kind\": \"carve\", \"mode\": \"" + std::string(redo ? "carve_redo" : "carve_path") +
                     "\", \"start_from\": \"" +
                     std::string(opt.start_seed < 0 ? "fill" : opt.start_seed == 0 ? "main_blob" : "random") + "\"" +
                     (opt.start_seed < 0 ? std::string() : ", \"start_seed\": " + std::to_string(opt.start_seed)) +
                     ", \"fill\": " + json_str(fill_name) +
                     ", \"step_rule\": \"" + carve_step_end_name(opt.step_end) + "\", \"start_fill\": " +
                     std::to_string(f_start) + ", \"design_voxels\": " + std::to_string(n_active) +
                     ", \"voxel_mm\": " + std::to_string(h) + ",\n  \"start_margin\": " +
                     std::to_string(start_margin) + ", \"start_printed_grams\": " + std::to_string(start_grams) +
                     ", \"start_solid_grams\": " + std::to_string(start_solid_grams);
  // STEP 12B: the grid (role, resolution asked and used, the fallback), and a start moved across grids.
  json += ",\n  " + carve_grid_json(opt, grid_walk).substr(2);
  if (moved_fill.moved) json += ",\n  \"moved\": " + moved_fill.json;
  if (moved_ref.moved) json += ",\n  \"ref_moved\": " + moved_ref.json;
  if (ref_made_here) json += ",\n  \"ref_made_here\": {\"seed\": " + std::to_string(opt.move_ref_seed) + "}";
  if (!ref_final_grid_json.empty()) json += ",\n  \"ref_final_grid\": " + ref_final_grid_json;
  // ── THE STEPS: the reference's own weight (measured as the start's: kept parts solid, keep-outs
  // and the space outside the part empty) times each --rungs share; those are the steps exactly. ──
  std::vector<double> rungs;
  double ref_af = 0.0;  // the reference's own weight (a share of the design space): the frames' shares are of it
  {
    std::vector<double> rf(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
      if (G.tags[i] == VoxelTag::Empty || mask[i] == MaskValue::FrozenVoid) continue;
      rf[i] = frozen(i) ? 1.0 : std::clamp(ref_in[i], 0.0, 1.0);
    }
    const double f_ref = carve_active_fraction(G, mask, rf);
    ref_af = f_ref;
    std::vector<double> x = opt.rungs;
    std::sort(x.begin(), x.end(), std::greater<double>());
    std::string s, exact;
    for (double m : x)
      if (m > 0.0) {
        rungs.push_back(m * f_ref);
        s += (s.empty() ? "" : ", ") + std::to_string(m);
        char e[40];
        std::snprintf(e, sizeof(e), "%.17g", m);
        exact += (exact.empty() ? "" : ", ") + std::string(e);
      }
    std::fprintf(stderr, "[carve] rungs measured against %s (its own weight %.6f of the design space): x %s\n",
                 ref_name.c_str(), f_ref, s.c_str());
    json += ", \"ref\": " + json_str(ref_name) + ", \"ref_fill\": " + std::to_string(f_ref);
    // THE RECIPE, EXACTLY (step 7): what a redo of one of these steps needs to make the step again bit for bit (the
    // start file, the reference file, the ladder's shares as given, the step rule's numbers, the frame spacing, the
    // threads); carve_redo_job reads it. Paths are absolute; a made start's files are this folder's start.fill.f32.
    std::error_code ae;
    // Step 12b: a start moved across grids is its moved file; a reference made or moved here is that one.
    const std::string start_file = opt.start_seed >= 0 ? join_path(out_dir, "start.fill.f32")
                                   : moved_fill.moved  ? moved_fill.file
                                                       : opt.fill;
    const std::string ref_file = ref_made_here    ? join_path(out_dir, "start.fill.f32")
                                 : moved_ref.moved ? moved_ref.file
                                 : opt.ref.empty() ? start_file
                                                   : opt.ref;
    char st[160];
    std::snprintf(st, sizeof(st), "\"settle\": [%.17g, %d, %d], \"snap_every\": %d, \"threads\": %d", opt.settle_cubes,
                  opt.settle_rounds, opt.settle_cap, opt.snap_every, opt.threads);
    json += ",\n  \"recipe\": {\"start_file\": " +
            json_str(std::filesystem::absolute(start_file, ae).lexically_normal().string()) + ", \"ref_file\": " +
            json_str(std::filesystem::absolute(ref_file, ae).lexically_normal().string()) + ", \"ladder\": [" + exact +
            "], \"step_base\": " + std::to_string(opt.step_base) + ", \"step_rule\": \"" +
            carve_step_end_name(opt.step_end) + "\", " + st + ", \"remove_only\": " +
            (opt.remove_only ? "true" : "false") + ", \"map_reuse\": " + (opt.map_reuse ? "true" : "false") +
            ", \"soft_floor\": " + (opt.soft_floor ? "true" : "false") + ", \"soft_floor_band_mm\": " +
            carve_num17(opt.soft_floor ? carve_soft_floor_band_used(opt, job, h) : 0.0) + "}";
  }
  if (rungs.empty()) throw JobError("carve: --rungs gives no share above 0 of the reference's weight");
  {
    std::string s;
    for (double r : rungs) s += (s.empty() ? "" : ", ") + std::to_string(r);
    std::fprintf(stderr, "[carve] rungs (fractions of the design space): %s\n", s.c_str());
  }
  // ── THE JOB'S OWN OPTIMISER: the options build_job_setup made for this job (as `run` does), with
  // `run`'s own additions; one step per call, as the job's strengthen search calls it. ──────────
  const Material& material = materials.find(job.material)->second;
  MinimizePlasticOptions o = setup.options;
  // The steps are fractions of the DESIGN SPACE (as carve_active_fraction measures them), so
  // the optimiser's target is too (trial d5a29a18: without it a job with a design box and no
  // "redesign" had each step rescaled to the part's own volume, and the target fell to its floor).
  o.volume_basis_domain = true;
  o.top_skin_mm = job.loads.top_solid_mm;
  o.bottom_skin_mm = job.loads.bottom_solid_mm;
  o.pocket_lattice_posture = job.lattice.present;
  if (opt.threads > 0) {
    fea_set_matfree_threads(opt.threads);
    if (o.plsm.mode == PlsmMode::Parametric) o.plsm.threads = opt.threads;
  }
  if (o.simp.use_solver_settings) o.simp.solver_settings = fea_current_solver_settings();
  o.on_variant = nullptr;
  o.progress = nullptr;
  carve_step_end(opt, h, o, json);
  if (opt.probe_estimate) {
    // The round's own trajectory tolerance (PlsmOptions::cg_tolerance_loose), else 1e-4.
    o.plsm.margin_estimate_tol = o.plsm.cg_tolerance_loose > 0.0 ? o.plsm.cg_tolerance_loose : 1e-4;
    o.plsm.margin_estimate_compare_all = opt.probe_compare;
    std::fprintf(stderr, "[carve] the preview's probe: strength readings estimated at %.1e from each round's own "
                         "solution, each step's first one checked against the full probe%s\n",
                 o.plsm.margin_estimate_tol, opt.probe_compare ? " (and every one, the diagnostic)" : "");
    json += ", \"probe\": \"estimate\"";
  }
  // THE COARSE MAP KEPT (stage 7 step 10b; PlsmOptions::map_reuse, carve.hpp): on for the carve, both processes.
  o.plsm.map_reuse = opt.map_reuse;
  std::fprintf(stderr, "[carve] coarse map: %s\n",
               opt.map_reuse ? "kept between rounds within each step (stage 7 step 10b)"
                             : "built on every solve (--map-reuse off, TEST ONLY)");
  json += std::string(", \"map_reuse\": ") + (opt.map_reuse ? "true" : "false");
  // THE SOFT FLOOR (stage 7 step 10c; carve.hpp, PlsmOptions::soft_floor_band_mm): Topology Optimization only.
  if (opt.soft_floor) {
    const double band = carve_soft_floor_band_used(opt, job, h);
    o.plsm.soft_floor_band_mm = band;
    o.plsm.soft_floor_cost = 3.0;
    o.plsm.soft_floor_box_min = job.design_box.min;
    o.plsm.soft_floor_box_max = job.design_box.max;
    std::fprintf(stderr,
                 "[carve] soft floor: on: within %.2f mm of any face of the design box (%s) plastic costs up to %.0f "
                 "times more (the push x 1/(1 + %.0f (1 - d/band)^2)); as without it within 2 mm of a kept part, "
                 "fully from 6 mm\n",
                 band,
                 opt.soft_floor_band_mm > 0.0 ? "the band given, TEST ONLY"
                                              : "the part's own band: a tenth of the box's shortest side, 2 cubes or more",
                 1.0 + o.plsm.soft_floor_cost, o.plsm.soft_floor_cost);
    json += ", \"soft_floor\": {\"band_mm\": " + carve_num17(band) + ", \"cost\": " +
            carve_num17(o.plsm.soft_floor_cost) + ", \"band_given\": " + (opt.soft_floor_band_mm > 0.0 ? "true" : "false") + "}";
  }
  // THE PATH'S END (his rule: "going till it breaks or fails is the best way to stop it"): the path ends at the
  // first step that FAILS (its full check under the pass mark, the job's safety margin) or BREAKS (after the
  // rejoin, a kept part not in the one printed body, or a kept cube unprinted); that step is kept, and marked.
  const double pass_mark = o.margin_stop > 0.0 ? o.margin_stop : 1.5;
  std::fprintf(stderr,
               "[carve] path end: the path ends at the first step that fails (its check under %.2fx, the job's "
               "safety margin) or breaks (a kept part loose or a kept cube unprinted after the rejoin); the first "
               "step whose last round is in two or more pieces before the rejoin is marked as the split\n",
               pass_mark);
  json += ", \"pass_mark\": " + std::to_string(pass_mark);
  // THE FULL STRENGTH CHECK (step 8; carve.hpp, CarveCheckFrames): at each step's end always; with "every_frame"
  // also every frame, on its own surface, as it is written.
  const bool check_every = opt.check_frames == CarveCheckFrames::EveryFrame;
  std::fprintf(stderr, "[carve] full strength check: %s\n",
               check_every ? "every frame (each frame's own surface, checked as it is written; the run waits for it) "
                             "and each step's end (the file run would ship)"
                           : "each step's end (the file run would ship); the frames between carry the run's own "
                             "estimate (about)");
  json += ", \"check_frames\": \"" + std::string(carve_check_frames_name(opt.check_frames)) + "\"";
  std::fprintf(stderr, "[carve] optimiser: %s, seed \"%s\", margin stop %.3g, %s basis\n",
               o.plsm.mode == PlsmMode::Parametric ? "level set" : "NOT the level set", o.plsm.seed.c_str(),
               o.margin_stop, o.volume_basis_domain ? "design-space" : "part");
  // ── RESUME (stage 7 step 15, the engine half): a stopped start carries on from its last step end ──
  CarveResumeRecord resumed;
  if (opt.resume) {
    if (redo) throw JobError("carve: a redo is one step: it is run again, not carried on");
    if (!opt.resume_state.empty()) throw JobError("carve: resume reads its own limit; give no resume state");
    resumed = carve_read_resume(join_path(cdir, "resume.json"), cdir, n);
    if (resumed.ladder != rungs || resumed.next == 0 || resumed.next >= rungs.size())
      throw JobError("carve: resume: the stopped run's steps are not this run's (its record: step " +
                     std::to_string(resumed.next) + " of " + std::to_string(resumed.ladder.size()) + ")");
    if (opt.remove_only && resumed.state_path.empty())
      throw JobError("carve: resume: the stopped run saved no remove-only limit");
    std::fprintf(stderr, "[carve] resume: carrying on at step %zu of %zu from %s (frames.bin cut back to %llu "
                         "bytes, %zu frames kept)\n",
                 resumed.next, rungs.size(), resumed.fill_path.c_str(),
                 static_cast<unsigned long long>(resumed.frames_bytes), resumed.frames.size());
    resumed.resumed_at.push_back(static_cast<int>(resumed.next));
  }
  // REMOVE ONLY (PlsmOptions::remove_only): one limit carried through every iteration of every step.
  if (opt.remove_only) {
    o.plsm.remove_only = std::make_shared<PlsmRemoveOnly>();
    const std::string state_in = opt.resume ? resumed.state_path : opt.resume_state;
    if (!state_in.empty()) {
      std::string err;
      if (!plsm_remove_only_load(o.plsm.remove_only.get(), state_in, &err))
        throw JobError("carve: the resume state: " + err);
      std::fprintf(stderr, "[carve] resume: the remove-only limit of the step before, from %s (%zu samples, %zu "
                           "grid values)\n",
                   state_in.c_str(), o.plsm.remove_only->last_samples.size(),
                   o.plsm.remove_only->last_grid.size());
      json += ", \"resume_state\": \"" + state_in + "\"";
    }
    std::fprintf(stderr,
                 "[carve] remove only: every iteration's shape map stays inside the one before it (no material "
                 "where the previous iteration had none), from the start through every rung; kept parts as they "
                 "are\n");
    json += ", \"remove_only\": true";
  }
  // A carried-on start writes its own (the stopped run's stay as they were).
  const std::string csv_tag = opt.resume ? ".resume" + std::to_string(resumed.next) : std::string();
  IterationCsvWriter csv(join_path(cdir, "iterations" + csv_tag + ".csv"));
  // Every step's skin move per iteration (settle.csv) and the run's own strength probes (probes.csv,
  // the run's estimate, every margin_probe_every iterations).
  std::ofstream settle_csv(join_path(cdir, "settle" + csv_tag + ".csv"));
  settle_csv << "rung,iter,symdiff_mm3,skin_mm2,moved_mm,moved_cubes,quiet\n";
  std::ofstream probes_csv(join_path(cdir, "probes" + csv_tag + ".csv"));
  probes_csv << "rung,iter,run_margin_estimate,load_path_ok\n";
  std::size_t rung_now = 0;
  o.on_iteration = [&](std::size_t, std::size_t, const SimpIterationObservation& ob) { csv.append(rung_now, ob); };
  // ── THE FRAMES, AS THEY ARE MADE (to_carve_frames.inc): frames.bin and one FRAME line each on stdout. ──
  // Between a step's ends a frame's grams are ABOUT (the last checked shape's grams scaled by weight) and its
  // strength is the run's own latest probe this step (the run's estimate), or none yet; a step's end frame is
  // written after its full check, with the checked numbers.
  std::vector<char> keptm(n, 0);
  for (const std::size_t v : kept_voxels) keptm[v] = 1;
  // HIS DRAWN PARTS, one mesh per run, written by the run's first start; and the trim zone every frame is shown
  // with (to_carve_frames.inc).
  // Step 12b: a design moved across grids is shown with drawn parts made on this grid's kept cubes (its own run's).
  const std::string dp_path = join_path(moved_fill.moved && !opt.move_run_dir.empty() ? opt.move_run_dir
                                        : opt.run_dir.empty()                       ? cdir
                                                                                    : opt.run_dir,
                                        "drawn_parts.stl");
  std::error_code dp_ec;
  const bool dp_have = std::filesystem::exists(dp_path, dp_ec);
  const CarveDrawn drawn = carve_drawn(G, keptm, model.drawn_mesh(), job.keep_regions, !dp_have);
  if (!dp_have) {
    if (!drawn.mesh.triangles.empty()) {
      write_stl_file(dp_path + ".part", drawn.mesh);
      std::filesystem::rename(dp_path + ".part", dp_path, dp_ec);
    }
    std::fprintf(stderr,
                 "[carve] his drawn parts: %zu triangles (his part inside the kept cubes and keep regions, on a "
                 "grid of %.3f mm; %lld samples, %lld measured to his surface) -> %s\n",
                 drawn.mesh.triangles.size(), drawn.sample_mm, drawn.samples, drawn.measured, dp_path.c_str());
  } else {
    std::fprintf(stderr, "[carve] his drawn parts: already written for this run (%s)\n", dp_path.c_str());
  }
  std::fprintf(stderr, "[carve] the frames' trim zone: %zu cubes (shown trimmed under his drawn faces); %.1f s\n",
               drawn.trim.zone.size(), drawn.seconds);
  json += ", \"drawn_parts\": {\"file\": " + json_str(dp_path) + ", \"written_here\": " +
          (dp_have ? "false" : "true") + ", \"triangles\": " + std::to_string(drawn.mesh.triangles.size()) +
          ", \"trim_zone_cubes\": " + std::to_string(drawn.trim.zone.size()) + ", \"seconds\": " +
          std::to_string(drawn.seconds) + "}";
  CarveFrameFile frames(join_path(cdir, "frames.bin"), G, keptm, drawn.trim, opt.resume ? resumed.frames_bytes : 0);
  // A redo's frames are its input start's (start<K>): they carry K.
  const std::string start_label = redo                 ? std::to_string(opt.redo.input_start)
                                  : opt.start_seed >= 0 ? std::to_string(opt.start_seed)
                                                        : std::string("file");
  std::vector<CarveFrame> frame_list;
  std::vector<int> piece_lab;
  std::vector<double> last_round, end_design;
  int end_round = 0;
  double about_af = f_start, about_g = start_grams;  // the last checked shape: the start, then each step's end
  double probe_now = -1.0;                            // this step's latest probe (a frame's estimate when it has none)
  double estimate_s = 0.0, last_estimate_s = 0.0;    // step 8b: the frames' own estimates, all told; the last one
  int estimates = 0;
  double frame_check_s = 0.0;                         // step 8: the frames' own checks, all told
  int frames_checked = 0, frames_refused = 0;
  // A REDO (carve_redo_job): its end frame and how that step ended, for the match below.
  std::size_t redo_end_frame = static_cast<std::size_t>(-1);
  bool redo_end_fails = false, redo_end_breaks = false;
  if (opt.resume) {
    frame_list = resumed.frames;
    about_af = resumed.about_af;
    about_g = resumed.about_g;
    estimates = resumed.estimates;
    estimate_s = resumed.estimate_s;
    frames_checked = resumed.frames_checked;
    frames_refused = resumed.frames_refused;
    frame_check_s = resumed.frame_check_s;
  }
  const double t_base = opt.resume ? resumed.t : 0.0;  // a carried-on start's frames go on from the last one's time
  auto since = [&]() {
    return t_base + std::chrono::duration<double>(std::chrono::steady_clock::now() - t_all).count();
  };
  const int start_no = redo ? opt.redo.input_start : opt.start_seed;
  auto frame_out = [&](CarveFrame& f, const std::vector<double>& d) {
    frames.add(f, d);
    frame_list.push_back(f);
    const char* g_is = (f.flags & kFrameGramsChecked) ? "checked" : f.grams >= 0.0 ? "about" : "none";
    const char* m_is = (f.flags & kFrameMarginChecked) ? "checked" : (f.flags & kFrameMarginAbout) ? "about" : "none";
    std::printf("FRAME start=%s step=%d round=%d end=%d share=%.4f grams=%.1f grams_is=%s margin=%.3f margin_is=%s "
                "pieces=%d split=%d fails=%d breaks=%d path_end=%d t=%.1f offset=%llu bytes=%u\n",
                start_label.c_str(), f.step, f.round, (f.flags & kFrameStepEnd) ? 1 : 0, f.share, f.grams, g_is,
                f.margin, m_is, f.pieces, (f.flags & kFrameFirstSplit) ? 1 : 0, (f.flags & kFrameFails) ? 1 : 0,
                (f.flags & kFrameBreaks) ? 1 : 0, (f.flags & kFramePathEnd) ? 1 : 0, f.t,
                static_cast<unsigned long long>(f.offset), f.bytes);
    std::fflush(stdout);
    if (opt.frames_stl) carve_write_frame_stl(sdir, frames, f, G, d);
    if (opt.on_frame) {
      CarveFrameEvent e;
      e.start_seed = start_no;
      e.step = f.step;
      e.round = f.round;
      e.flags = f.flags;
      e.pieces = f.pieces;
      e.share = f.share;
      e.grams = f.grams;
      e.margin = f.margin;
      e.seconds = f.t;
      e.offset = f.offset;
      e.bytes = f.bytes;
      opt.on_frame(e);
    }
  };
  o.plsm.on_margin_probe = [&](int, const PlsmMarginProbe& mp) {
    // Step 8b: the probe read as the full check reads it (its gated margin, the job's infill knockdown in), never
    // the stop rule's raw worst case (about 2.8x at 50 % infill); a probe without it shows none.
    if (mp.load_path_ok && !mp.non_convergent) probe_now = mp.effective >= 0.0 ? mp.effective : -1.0;
  };
  // STEP 8b: A FRAME'S OWN ESTIMATE between step ends, its design read as the full check reads it
  // (DensitySnapshotEvent::estimate: every load case on the run's own grid, no file); the step's latest probe when
  // the run gives none. None at a step's end: the full check runs there.
  auto own_estimate = [&](const DensitySnapshotEvent& ev) -> double {
    if (!(ev.estimate && *ev.estimate)) return probe_now;
    const auto te = std::chrono::steady_clock::now();
    const double e = (*ev.estimate)(*ev.density);
    last_estimate_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - te).count();
    estimate_s += last_estimate_s;
    ++estimates;
    return e;
  };
  o.on_density_snapshot = [&](const DensitySnapshotEvent& ev) {
    if (ev.boundary) {  // the step's design (after the rejoin): written after its check, below
      end_design = *ev.density;
      end_round = ev.iteration;
      // A coarse preview: the run's own estimate of this very shape, the same reading the frames between carry, so
      // the step's check at the final grid over it calibrates the next step's frames (one estimate, about 0.6 s on
      // the motor mount at 45; the run's own margin reads 1 to 3 % under it).
      end_estimate = check_final_grid ? own_estimate(ev) : -1.0;
      return;
    }
    last_round = *ev.density;  // the step's last round, as made (before the rejoin)
    if (opt.on_round) opt.on_round(static_cast<int>(rung_now), ev.iteration);
    if (!carve_frame_due(ev, opt.snap_every)) return;
    CarveFrame f;
    f.step = static_cast<int>(rung_now);
    f.round = ev.iteration;
    const double af = carve_active_fraction(G, mask, *ev.density);
    f.share = ref_af > 0.0 ? af / ref_af : 0.0;
    f.grams = about_g > 0.0 && about_af > 0.0 ? about_g * (af / about_af) : -1.0;
    const double est = own_estimate(ev);
    f.margin = check_final_grid && est >= 0.0 ? est * about_scale : est;
    f.estimate = est;
    if (est >= 0.0) f.flags |= kFrameMarginAbout;
    f.pieces = carve_pieces(G, *ev.density, keptm, kept_voxels, piece_lab);
    if (check_every) {  // step 8: this frame's own full check, before it is written
      char nm[48];
      std::snprintf(nm, sizeof(nm), "frame_s%d_r%d", f.step, f.round);
      const CarveCheck c =
          carve_check_surface(job_check, job_dir, materials, rules, G, *ev.density, cdir, nm, opt.check_stand_in);
      if (opt.threads > 0) fea_set_matfree_threads(opt.threads);  // the check re-pinned them
      f.check_s = c.seconds;
      frame_check_s += c.seconds;
      f.joined = carve_joined(G, *ev.density, kept_voxels) ? 1 : 0;
      if (c.read()) {
        f.grams = c.grams;
        f.margin = c.margin;
        f.flags = (f.flags & ~static_cast<std::uint32_t>(kFrameMarginAbout)) | kFrameGramsChecked | kFrameMarginChecked;
        about_af = af;
        about_g = c.grams;
        if (check_final_grid && f.estimate > 0.0) about_scale = c.margin / f.estimate;
        ++frames_checked;
        std::fprintf(stderr, "[carve] frame step %d round %d: the full check on its own surface: %.3fx (peak %.2f MPa), "
                             "%.1f g printed (%.1f g solid); %.1f s; the run's own estimate %.3fx (%.1f s)\n",
                     f.step, f.round, c.margin, c.peak, c.grams, c.solid, c.seconds, f.estimate, last_estimate_s);
      } else {
        f.check_refused = c.refused;
        f.check_code = c.code;
        ++frames_refused;
        std::fprintf(stderr, "[carve] frame step %d round %d: the full check gave no reading (%s; check_code %s); the "
                             "frame keeps the run's estimate; %.1f s\n",
                     f.step, f.round, c.refused.c_str(), c.code.c_str(), c.seconds);
      }
    }
    f.t = since();
    frame_out(f, *ev.density);
  };
  std::printf("PATH start=%s pass_mark=%.3f frames=%s cubes=%dx%dx%d h=%.6f\n", start_label.c_str(), pass_mark,
              frames.path().c_str(), G.nx, G.ny, G.nz, h);
  std::fflush(stdout);
  int first_split_step = -1;
  std::shared_ptr<const KeepClearCut> keep_cut_once;
  std::vector<double> seed_design = fill;
  json += ",\n  \"rungs\": [\n";
  const std::size_t rungs_at = json.size();  // the steps' records start here (resume.json keeps them)
  if (opt.resume) {  // the stopped run's steps, as it made them
    seed_design = resumed.fill;
    first_split_step = resumed.first_split;
    json += resumed.rungs_json;
  }
  o.cancel = opt.cancel;  // read by the optimiser once a round
  std::string path_tail;  // where and why the path ended
  for (std::size_t r = opt.resume ? resumed.next : 0; r < rungs.size(); ++r) {
    const std::size_t rs = r + static_cast<std::size_t>(opt.step_base);  // the path's step number (a redo's own)
    if (opt.cancel && opt.cancel->load())
      throw CarveCancelled("carve: cancelled before step " + std::to_string(rs));
    rung_now = rs;
    probe_now = -1.0;
    last_round.clear();
    end_design.clear();
    o.volume_fraction_ladder = {rungs[r]};
    o.initial_design = seed_design;
    // The check below re-runs the job's setup, which re-pins the solver's threads: --threads again.
    if (opt.threads > 0) fea_set_matfree_threads(opt.threads);
    const auto t0 = std::chrono::steady_clock::now();
    MinimizePlasticResult res = minimize_plastic(setup.grid, material, job.material, setup.bcs, rules, o);
    const double opt_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (res.cancelled) throw CarveCancelled("carve: cancelled in step " + std::to_string(rs));
    if (res.evaluated.empty()) throw JobError("carve: rung " + std::to_string(rs) + " made no design");
    MinimizePlasticVariant& v = res.evaluated.front();
    const VoxelGrid& sg = res.solved_grid;
    // ★ THE CAREFUL STEP'S FILE (12-13; the coordinator's rule after his stand's lump at 64, step 2): a careful step
    // with the calm surface off re-fits only as the backstop, so phi in the kept cells, which the old re-fit set to
    // the clamped distance from the skin every 5 rounds and nothing but the file reads, drifts with the knots that
    // carry the skin nearby. The FILE reads what that re-fit made phi there, from the skin in the design cells alone
    // (plsm_design_skin_distance): phi within the re-fit's band of that skin, the distance beyond
    // (function_surface_mesh: only in the kept cells a drawn body makes).
    // A copy for the file only: the knots, the rounds, the step's design and the next step's start are the run's.
    if (o.plsm.careful_rescale && !v.plsm_alpha.empty() && sg.voxel_count() == n) {
      std::vector<double> pc(n, 0.0);
      std::vector<char> des(n, 0);
      for (int kz = 0; kz < G.nz; ++kz)
        for (int j = 0; j < G.ny; ++j)
          for (int i = 0; i < G.nx; ++i) {
            const std::size_t c = G.index(i, j, kz);
            pc[c] = plsm_value_grad(v.plsm_lattice, v.plsm_basis_kind, v.plsm_alpha, i, j, kz, nullptr);
            des[c] = G.tags[c] != VoxelTag::Empty && (mask.size() != n || mask[c] == MaskValue::Active) &&
                     G.tags[c] != VoxelTag::Load && G.tags[c] != VoxelTag::Fixture;
          }
      v.plsm_kept_phi = plsm_design_skin_distance(G, des, pc, o.plsm.clamp_voxels * h, o.plsm.reinit_sweeps);
      v.plsm_kept_cells = keptm;
    }
    std::string stop = v.plsm_stop_reason;
    std::replace(stop.begin(), stop.end(), '"', '\'');
    const std::vector<double>& rho = v.optimization.physical_density;
    // Joined: every kept cube in ONE printed body (26-connected voxels over 0.5, the engine's own bodies).
    std::set<int> held_by;
    long long kept_unprinted = 0;
    int bodies_carrying = 0, specks = 0;
    if (rho.size() == sg.voxel_count() && sg.voxel_count() == n) {
      const PrintedBodies pb = printed_bodies(sg, rho, 0.5);
      for (std::size_t vv : kept_voxels) {
        const int b = vv < pb.body_of_voxel.size() ? pb.body_of_voxel[vv] : -1;
        if (b >= 0) held_by.insert(b); else ++kept_unprinted;
      }
      for (const PrintedBody& b : pb.bodies) (b.carries() ? bodies_carrying : specks) += 1;
    }
    const bool joined = held_by.size() == 1 && kept_unprinted == 0;
    // The file `run` would ship for this design (its finish), and the check `analyze` runs on it.
    const RunFinish fin = make_run_finish(job, o, &model, sg, &keep_cut_once);
    TriangleMesh m = variant_export_model_mesh(v, job.output, sg, run_printed_iso(o), &model, job.keep_regions, &fin);
    // STAGE 7 STEP 8 FIX (3): HIS KEEP REGIONS IN THE STEP'S FILE, as the finish welds them (to_carve_finish.inc,
    // keep_regions_exact). Where a keep region's face is his part's own face and the design meets it there (a
    // bracket's screw plate, the carved body against its inner face), the export's surface leaves the region's
    // part as a shell of its own beside the body, and the export keeps each carrying body's largest shell only: the
    // plate went, the file had no material under a load on it, and the check refused it. Welded here, the check
    // reads the shape that will ship. A job with no keep region is untouched.
    // ONE BODY (12-10): and the design is let into his kept part where it meets it, so the two are one body (the
    // bracket's web was a body of its own 0.02 mm off the plate); a loose skin under a fine cell (the finish's
    // quarter cube) across is dropped.
    if (!m.empty() && fin.part != nullptr && !job.keep_regions.empty())
      m = weld_as_written(keep_regions_exact(m, *fin.part, job.keep_regions, sg.spacing * sg.spacing * sg.spacing,
                                             sg.spacing / fine::kUp));
    const std::string rp = join_path(cdir, "rung" + std::to_string(rs) + ".stl");
    double chk_margin = -1.0, chk_grams = 0.0, chk_solid = 0.0, chk_peak = 0.0;
    // Why the check gave no reading, as the finish's machine code (finish_check_code; empty: it read): the end
    // frame carries it, and a redo's pick writes it (release 30, the reviewer 12-13).
    std::string chk_code;
    if (!m.empty()) {
      write_stl_file(rp, m);
      try {
        const AnalyzeJobResult ar =
            opt.check_stand_in ? opt.check_stand_in()  // TEST ONLY (CarveOptions::check_stand_in)
                               : analyze_job(job_check, job_dir, join_path(cdir, "rung" + std::to_string(rs) + "_check"),
                                             materials, rules, rp, SmoothRequest{});
        chk_margin = ar.analysis.margin_effective;
        chk_peak = ar.analysis.max_von_mises;
        chk_grams = ar.voxel_mass_grams;
        chk_solid = ar.mesh_mass_grams;
        if (!(chk_grams > 0.0)) {
          // STAGE 7 STEP 8 FIX (3): a refused file is no reading (as a check that throws), never a checked 0.000x
          chk_margin = -1.0;
          chk_code = kCarveCheckShapeUnusable;
          std::fprintf(stderr, "[carve] rung %zu: the check read no material (the file was refused: the line above says why)\n", rs);
        }
      } catch (const std::exception& e) {
        chk_code = finish_check_code(e);
        std::fprintf(stderr, "[carve] rung %zu: the check refused (check_code %s): %s\n", rs, chk_code.c_str(), e.what());
      }
    } else {
      chk_code = kCarveCheckShapeUnusable;  // the step's file is empty: no material to check
    }
    const double all_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr,
                 "[carve] carve rung %zu: target %.4f, reached %.4f of the design space; compliance %.6g; %d "
                 "iterations (%s); run's own margin %.3f (%s); the check: margin %.3f (peak %.2f MPa), %.1f g "
                 "printed (%.1f g solid); kept parts %s (%zu bodies hold them, %lld kept voxels unprinted; %d "
                 "carrying bodies, %d specks); optimiser %.0f s, with export and check %.0f s\n",
                 rs, rungs[r], v.optimization.volume_fraction, v.optimization.compliance,
                 v.optimization.iterations, v.plsm_stop_reason.c_str(), v.report.margin_effective,
                 v.accepted ? "accepted" : "not accepted", chk_margin, chk_peak, chk_grams, chk_solid,
                 joined ? "ALL JOINED" : "NOT ALL JOINED", held_by.size(), kept_unprinted, bodies_carrying, specks,
                 opt_s, all_s);
    std::fflush(stderr);
    // THE STEP'S END: split (its last round, before the rejoin), fails, breaks, and the end frame.
    const int pieces_last = carve_pieces(G, last_round.empty() ? rho : last_round, keptm, kept_voxels, piece_lab);
    const bool split_here = pieces_last >= 2;
    // A redo of a step after the input path's first split marks none (opt.split_before).
    const bool first_split = split_here && first_split_step < 0 && !opt.split_before;
    if (first_split) first_split_step = static_cast<int>(rs);
    const bool checked = chk_margin >= 0.0;
    // (a coarse preview's unchecked step: the run's own reading of its end, calibrated as the frames' are)
    const double own_end = end_estimate > 0.0 ? end_estimate : v.report.margin_effective;
    const double strength = checked            ? chk_margin
                            : check_final_grid ? own_end * about_scale
                                               : v.report.margin_effective;
    if (check_final_grid && checked && own_end > 0.0) {
      about_scale = chk_margin / own_end;
      std::fprintf(stderr, "[carve] rung %zu: checked at the final grid (resolution %d): %.3fx against the run's own %s "
                           "%.3fx on its grid; the next step's estimates x %.4f\n",
                   rs, job_check.resolution, chk_margin, end_estimate > 0.0 ? "estimate of the same shape" : "margin",
                   own_end, about_scale);
    }
    const double end_estimate_used = end_estimate;
    end_estimate = -1.0;
    const bool fails = strength < pass_mark;
    const bool breaks = !joined;
    const bool last = fails || breaks || r + 1 == rungs.size();  // the ladder stops after this step
    const bool path_end = last && !redo;                         // a redo is one step of a path, not its end
    {
      const std::vector<double>& d = end_design.size() == n ? end_design : rho;
      CarveFrame f;
      f.step = static_cast<int>(rs);
      f.round = end_design.size() == n ? end_round : v.optimization.iterations;
      f.flags = kFrameStepEnd;
      const double af = carve_active_fraction(G, mask, d);
      f.share = ref_af > 0.0 ? af / ref_af : 0.0;
      if (chk_grams > 0.0) {
        f.grams = chk_grams;
        f.flags |= kFrameGramsChecked;
      } else {
        f.grams = about_g > 0.0 && about_af > 0.0 ? about_g * (af / about_af) : -1.0;
      }
      f.margin = strength;
      f.estimate = -1.0;  // step 8b: none at a step's end, where the full check runs (main 12-09: no extra solve)
      f.flags |= checked ? kFrameMarginChecked : kFrameMarginAbout;
      if (first_split) f.flags |= kFrameFirstSplit;
      if (fails) f.flags |= kFrameFails;
      if (breaks) f.flags |= kFrameBreaks;
      if (path_end) f.flags |= kFramePathEnd;
      f.pieces = carve_pieces(G, d, keptm, kept_voxels, piece_lab);
      f.joined = joined ? 1 : 0;
      f.check_code = chk_code;
      f.t = since();
      frame_out(f, d);
      if (chk_grams > 0.0) {
        about_af = af;
        about_g = chk_grams;
      }
    }
    // This step's skin moves and probes to their files, and its record's path fields.
    for (std::size_t q = 0; q < v.plsm_settle_iterations.size(); ++q)
      settle_csv << rs << "," << v.plsm_settle_iterations[q] << "," << v.plsm_settle_symdiff_mm3[q] << ","
                 << v.plsm_settle_skin_mm2[q] << "," << v.plsm_settle_move_mm[q] << "," << v.plsm_settle_move_mm[q] / h
                 << "," << v.plsm_settle_quiet[q] << "\n";
    settle_csv.flush();
    int best_it = 0;
    double best_probe = 0.0;
    for (std::size_t q = 0; q < v.plsm_margin_probe_iterations.size(); ++q) {
      const bool ok = q < v.plsm_margin_probe_load_path_ok.size() && v.plsm_margin_probe_load_path_ok[q] != 0;
      probes_csv << rs << "," << v.plsm_margin_probe_iterations[q] << "," << v.plsm_margin_probe_values[q] << ","
                 << (ok ? 1 : 0) << "\n";
      if (ok && (best_it == 0 || v.plsm_margin_probe_values[q] > best_probe)) {
        best_it = v.plsm_margin_probe_iterations[q];
        best_probe = v.plsm_margin_probe_values[q];
      }
    }
    probes_csv.flush();
    std::string last10;
    const std::size_t nm = v.plsm_settle_move_mm.size();
    for (std::size_t q = nm > 10 ? nm - 10 : 0; q < nm; ++q)
      last10 += (last10.empty() ? "" : ", ") + std::to_string(v.plsm_settle_move_mm[q]);
    const std::string end = v.plsm_stop_reason == "settled"             ? "settled"
                            : v.plsm_stop_reason == "iteration-ceiling" ? "cap"
                                                                        : stop;
    const std::string path_json =
        ", \"step_end\": \"" + end + "\", \"settled_round\": " + std::to_string(v.plsm_settle_iteration) +
        ", \"kept_round\": " + std::to_string(v.optimization.iterations) + ", \"strongest_round\": " +
        std::to_string(best_it) + ", \"strongest_probe\": " + std::to_string(best_probe) +
        ", \"plateau_peak_round\": " + std::to_string(v.plsm_margin_peak_iteration) +
        ", \"last10_moved_mm\": [" + last10 + "], \"carrying_bodies\": " + std::to_string(bodies_carrying) +
        ", \"last_round_pieces\": " + std::to_string(pieces_last) + ", \"split\": " +
        (split_here ? "true" : "false") + ", \"first_split\": " + (first_split ? "true" : "false") +
        ", \"bridges\": " + std::to_string(v.report.bridges) + ", \"bridge_voxels\": " +
        std::to_string(v.report.bridge_voxels) + ", \"fails\": " + (fails ? "true" : "false") +
        ", \"breaks\": " + (breaks ? "true" : "false") + ", \"path_end\": " + (path_end ? "true" : "false");
    std::fprintf(stderr,
                 "[carve] path: rung %zu ended %s after %d iterations (settled at %d); kept iteration %d; strongest "
                 "probe %.3f at iteration %d (the run's estimate); last round in %d piece%s before the rejoin%s%s%s\n",
                 rs, end.c_str(), v.optimization.iterations, v.plsm_settle_iteration, v.optimization.iterations,
                 best_probe, best_it, pieces_last, pieces_last == 1 ? "" : "s",
                 first_split ? " (THE FIRST SPLIT, marked)" : "",
                 fails ? "; FAILS: under the pass mark" : "",
                 breaks ? "; BREAKS: kept parts not all joined after the rejoin" : "");
    if (end == "cap")
      std::fprintf(stderr, "[carve] path: rung %zu reached the cap (%d iterations) without settling\n", rs,
                   opt.settle_cap);
    json += std::string(r ? ",\n" : "") + "    {\"rung\": " + std::to_string(rs) + ", \"target\": " +
            std::to_string(rungs[r]) + ", \"reached\": " + std::to_string(v.optimization.volume_fraction) +
            ", \"compliance\": " + std::to_string(v.optimization.compliance) + ", \"iterations\": " +
            std::to_string(v.optimization.iterations) + ", \"stop\": \"" + stop +
            "\", \"run_margin\": " + std::to_string(v.report.margin_effective) + ", \"accepted\": " +
            (v.accepted ? "true" : "false") + ", \"check_margin\": " + std::to_string(chk_margin) +
            ", \"check_peak_mpa\": " + std::to_string(chk_peak) + ", \"printed_grams\": " +
            std::to_string(chk_grams) + ", \"solid_grams\": " + std::to_string(chk_solid) +
            ", \"joined\": " + (joined ? "true" : "false") + ", \"bodies_holding_kept\": " +
            std::to_string(held_by.size()) + ", \"kept_voxels_unprinted\": " + std::to_string(kept_unprinted) +
            ", \"specks\": " + std::to_string(specks) + ", \"optimiser_s\": " + std::to_string(opt_s) +
            ", \"total_s\": " + std::to_string(all_s) + ", \"stl\": \"rung" + std::to_string(rs) + ".stl\"" + path_json +
            (check_final_grid ? ", \"own_estimate_end\": " + std::to_string(end_estimate_used) + ", \"about_scale\": " +
                                    std::to_string(about_scale)
                              : std::string()) +
            "}";
    seed_design = rho;  // the next step starts from this one (the ladder's own warm start)
    // That design, saved exactly: rung<r>.fill.f64 (raw little-endian float64, one value per solve
    // voxel) and its sidecar rung<r>.fill.f64.json (the solve grid). `--fill rung<r>.fill.f64` starts a
    // later run from it as the next step here would start; with --ref and --rungs that run carries on down.
    if (rho.size() == n) {
      const std::string fp = join_path(cdir, "rung" + std::to_string(rs) + ".fill.f64");
      std::ofstream(fp, std::ios::binary)
          .write(reinterpret_cast<const char*>(rho.data()), static_cast<std::streamsize>(n * sizeof(double)));
      char side[256];
      std::snprintf(side, sizeof(side), "{\"origin\": [%.17g, %.17g, %.17g], \"h\": %.17g, \"n\": [%d, %d, %d]}\n",
                    G.origin.x, G.origin.y, G.origin.z, h, G.nx, G.ny, G.nz);
      std::ofstream(fp + ".json") << side;
    }
    // Remove only: the limit the next step starts inside (stage 7 step 15, resume), saved before the
    // path-end check below so the path's last step has its state too.
    if (opt.remove_only && o.plsm.remove_only) {
      std::string err;
      const std::string sp = join_path(cdir, "rung" + std::to_string(r) + ".state.bin");
      if (!plsm_remove_only_save(*o.plsm.remove_only, sp, &err))
        std::fprintf(stderr, "[carve] rung %zu: the resume state was not saved: %s\n", r, err.c_str());
    }
    // STAGE 7 STEP 15: what a stopped run needs to carry on after this step (a later step remains; not a redo)
    if (!redo && !last && rho.size() == n) {
      CarveResumeRecord rec;
      rec.next = r + 1;
      rec.ladder = rungs;
      rec.frames_bytes = frames.size();
      rec.frames = frame_list;
      rec.rungs_json = json.substr(rungs_at);
      rec.fill_path = "rung" + std::to_string(rs) + ".fill.f64";
      rec.state_path = opt.remove_only && o.plsm.remove_only ? "rung" + std::to_string(r) + ".state.bin" : "";
      rec.first_split = first_split_step;
      rec.about_af = about_af;
      rec.about_g = about_g;
      rec.t = frame_list.empty() ? 0.0 : frame_list.back().t;
      rec.estimates = estimates;
      rec.estimate_s = estimate_s;
      rec.frames_checked = frames_checked;
      rec.frames_refused = frames_refused;
      rec.frame_check_s = frame_check_s;
      rec.resumed_at = resumed.resumed_at;
      try {
        carve_write_resume(join_path(cdir, "resume.json"), rec);
      } catch (const std::exception& e) {
        std::fprintf(stderr, "[carve] rung %zu: the resume record was not saved: %s\n", rs, e.what());
      }
    }
    // The path's end: the step that fails or breaks is kept above (its file, check, saved design and
    // frame) and the ladder stops there; else the ladder's last step. A redo's one step is not a path's end.
    if (last && redo) {
      redo_end_frame = frame_list.size() - 1;
      redo_end_fails = fails;
      redo_end_breaks = breaks;
      break;
    }
    if (path_end) {
      const std::string why = fails && breaks ? "fails and breaks" : fails ? "fails" : breaks ? "breaks" : "ladder";
      path_tail = ",\n  \"path_end\": {\"rung\": " + std::to_string(rs) + ", \"why\": \"" + why +
                  "\", \"strength\": " + std::to_string(strength) + ", \"strength_checked\": " +
                  (checked ? "true" : "false") + ", \"joined\": " + (joined ? "true" : "false") + "}";
      std::fprintf(stderr, "[carve] path end: rung %zu (%s): strength %.3fx%s (pass mark %.2fx), kept parts %s\n", rs,
                   why == "ladder" ? "the ladder's last step" : why.c_str(), strength, checked ? "" : " (the run's own)",
                   pass_mark, joined ? "all joined" : "NOT all joined");
      std::printf("PATH_END start=%s step=%zu why=%s strength=%.3f joined=%d first_split=%d\n", start_label.c_str(), rs,
                  why == "fails and breaks" ? "fails_and_breaks" : why.c_str(), strength, joined ? 1 : 0,
                  first_split_step);
      std::fflush(stdout);
      break;
    }
  }
  // THE REDO'S MATCH (step 7): a pick at the step's end takes the redone step's end. A pick between step ends takes
  // the redone frame of the same weight, like measured with like: when the picked frame's grams were checked, the
  // redone frame whose printed grams are nearest (every redone frame is checked: step 8); when they were "about" (the
  // run's estimate, 3-4 % under the check) or none, the redone frame whose weight share is nearest, since the
  // estimate against checked grams always leans to the lightest frame. Ties go to the nearest round, then to a frame
  // between step ends. It passes when its full check holds at or over the pass mark and its kept parts are all in one
  // printed body. When its full check gave no reading, the redo's record says why in "check_code", as the finish's
  // does (release 30; the reviewer 12-13), and it does not pass.
  std::string redo_tail;
  if (redo) {
    if (redo_end_frame >= frame_list.size()) throw JobError("carve: the redo made no step end");
    std::size_t mi = redo_end_frame;
    const bool by_grams = opt.redo.picked_grams_is == "checked" && opt.redo.picked_grams > 0.0;
    if (opt.redo.input_round >= 0) {
      const double inf = std::numeric_limits<double>::infinity();
      const double tie = by_grams ? 1e-9 : 1e-6;  // carve.json writes the share to 6 decimals
      double best = inf;
      int best_dr = std::numeric_limits<int>::max();
      bool best_end = true;
      for (std::size_t q = 0; q < frame_list.size(); ++q) {
        const CarveFrame& f = frame_list[q];
        const double gap = by_grams ? ((f.flags & kFrameGramsChecked) ? std::fabs(f.grams - opt.redo.picked_grams) : inf)
                           : opt.redo.picked_share >= 0.0 ? std::fabs(f.share - opt.redo.picked_share)
                                                          : 0.0;
        const int dr = std::abs(f.round - opt.redo.input_round);
        const bool e = (f.flags & kFrameStepEnd) != 0;
        const bool better = gap < best - tie ||
                            (gap <= best + tie && (dr < best_dr || (dr == best_dr && best_end && !e)));
        if (better) {
          best = std::min(best, gap);
          best_dr = dr;
          best_end = e;
          mi = q;
        }
      }
    }
    const CarveFrame& mf = frame_list[mi];
    const bool m_end = (mf.flags & kFrameStepEnd) != 0;
    const bool m_checked = (mf.flags & kFrameMarginChecked) != 0;
    const bool m_fails = m_end ? redo_end_fails : !(m_checked && mf.margin >= pass_mark);
    const bool m_breaks = m_end ? redo_end_breaks : mf.joined != 1;
    // THE CHECK'S CODE (release 30; his decision via #362 12-12, "Its strength check stopped early" goes; the
    // reviewer 12-13: the redo's pick as the finish): the matched frame's full check gave no reading, and why, from
    // the exception's type by the finish's own function (finish_check_code, kept on the frame as its check ran) or
    // the check's own result (no printed grams, no surface: check_shape_unusable). A no reading with no cause kept
    // is engine_fault ("any other"). Empty: the check read normally (absent from the record).
    const std::string check_code = m_checked             ? std::string()
                                   : mf.check_code.empty() ? std::string(kCarveCheckEngineFault)
                                                           : mf.check_code;
    // The reason on screen (carve_words.hpp, his words 12-12): "Holds 1.7x; it needs 2.0x", "Loses a part", joined
    // as sentences, as the finish says them: a check with no reading says no strength sentence (its check_code is in
    // the record instead), and with free_space the reason is "Free space, then run again" alone. The technical text
    // (six decimals, the check's own words) goes to stderr only (the redo line below).
    std::string why, why_log;
    std::vector<std::string> said;
    if (!check_code.empty()) {
      why_log = "its full check gave no reading" +
                (mf.check_refused.empty() ? std::string() : " (" + mf.check_refused + ")") + " (check_code " +
                check_code + ")";
    } else if (m_fails) {
      why_log = "it holds " + std::to_string(mf.margin) + "x, under the pass mark " + std::to_string(pass_mark) + "x";
      said.push_back(carve_holds_needs(mf.margin, pass_mark));
    }
    if (m_breaks) {
      why_log += std::string(why_log.empty() ? "" : "; ") + "its kept parts are not all in one printed body";
      said.push_back(kCarveLosesAPart);
    }
    if (check_code == kCarveCheckFreeSpace) said.assign(1, kCarveFreeSpace);  // alone, as the finish's
    why = carve_join_reasons(said);
    const bool passes = !m_fails && !m_breaks && check_code.empty();
    auto num = [](double x) {
      char t[40];
      std::snprintf(t, sizeof(t), "%.6f", x);
      return std::string(t);
    };
    redo_tail = ",\n  \"redo\": {\"preview_run\": " + json_str(opt.redo.input_run) + ", \"input\": {\"run\": " +
                json_str(opt.redo.input_run) + ", \"start\": " + std::to_string(opt.redo.input_start) +
                ", \"step\": " + std::to_string(opt.redo.input_step) + ", \"round\": " +
                (opt.redo.input_round < 0 ? std::string("\"end\"") : std::to_string(opt.redo.input_round)) +
                "}, \"picked\": {\"share\": " + num(opt.redo.picked_share) + ", \"grams\": " +
                num(opt.redo.picked_grams) + ", \"grams_is\": " +
                json_str(opt.redo.picked_grams_is) + ", \"margin\": " + num(opt.redo.picked_margin) +
                ", \"margin_is\": " + json_str(opt.redo.picked_margin_is) + "}, \"matched_by\": " +
                json_str(opt.redo.input_round < 0 ? "the step's end" : by_grams ? "printed grams" : "weight share") +
                ", \"matched\": {\"step\": " +
                std::to_string(mf.step) + ", \"round\": " + std::to_string(mf.round) + ", \"end\": " +
                (m_end ? "true" : "false") + ", \"share\": " + num(mf.share) + ", \"grams\": " + num(mf.grams) + ", \"margin\": " + num(mf.margin) +
                ", \"checked\": " + (m_checked ? "true" : "false") + ", \"joined\": " +
                (mf.joined == 1 ? "true" : "false") + ", \"frame\": " + std::to_string(mi) + "}, \"passes\": " +
                (passes ? "true" : "false") + ", \"reason\": " + json_str(passes ? std::string() : why) +
                (check_code.empty() ? std::string() : ", \"check_code\": " + json_str(check_code)) + "}";
    std::fprintf(stderr,
                 "[carve] redo: run %s start %d step %d %s, picked at %.1f g (%s); matched the redone %s (round %d): "
                 "%.3fx, %.1f g printed (%s); %s\n",
                 opt.redo.input_run.c_str(), opt.redo.input_start, opt.redo.input_step,
                 opt.redo.input_round < 0 ? "its end" : ("round " + std::to_string(opt.redo.input_round)).c_str(),
                 opt.redo.picked_grams, opt.redo.picked_grams_is.c_str(), m_end ? "step's end" : "frame", mf.round,
                 mf.margin, mf.grams, m_checked ? "checked" : "no full check",
                 passes ? "PASSES" : ("DOES NOT PASS: " + why_log + " (on screen: \"" + why + "\")").c_str());
    std::printf("REDO run=%s start=%d step=%d round=%s matched_round=%d matched_end=%d grams=%.1f margin=%.3f passes=%d\n",
                opt.redo.input_run.c_str(), opt.redo.input_start, opt.redo.input_step,
                opt.redo.input_round < 0 ? "end" : std::to_string(opt.redo.input_round).c_str(), mf.round, m_end ? 1 : 0,
                mf.grams, mf.margin, passes ? 1 : 0);
    std::fflush(stdout);
  }
  // Every frame as written (the FRAME lines), and where the file is.
  json += "\n  ]" + path_tail + redo_tail + ",\n  \"first_split\": " +
          (first_split_step >= 0 ? std::to_string(first_split_step) : std::string("null")) +
          ",\n  \"frames_file\": \"frames.bin\", \"frames_bytes\": " + std::to_string(frames.size()) +
          ", \"frames_encoding\": \"" + (CarveFrameFile::compressed() ? "deflate" : "stored") +
          "\", \"frames_value\": \"x = 0.5 + 0.5 s e^2, e = 2q/255 - 1, s its sign\",\n  \"frames\": [";
  for (std::size_t q = 0; q < frame_list.size(); ++q) {
    const CarveFrame& f = frame_list[q];
    json += std::string(q ? "," : "") + "\n    {\"step\": " + std::to_string(f.step) + ", \"round\": " +
            std::to_string(f.round) + ", \"end\": " + ((f.flags & kFrameStepEnd) ? "true" : "false") +
            ", \"share\": " + std::to_string(f.share) + ", \"grams\": " + std::to_string(f.grams) +
            ", \"grams_is\": \"" +
            ((f.flags & kFrameGramsChecked) ? "checked" : f.grams >= 0.0 ? "about" : "none") +
            "\", \"margin\": " + std::to_string(f.margin) + ", \"margin_is\": \"" +
            ((f.flags & kFrameMarginChecked) ? "checked" : (f.flags & kFrameMarginAbout) ? "about" : "none") +
            "\", \"estimate\": " + std::to_string(f.estimate) +
            ", \"pieces\": " + std::to_string(f.pieces) + ", \"flags\": " + std::to_string(f.flags) +
            ", \"t\": " + std::to_string(f.t) + ", \"offset\": " + std::to_string(f.offset) +
            ", \"bytes\": " + std::to_string(f.bytes) +
            (f.joined >= 0 ? std::string(", \"joined\": ") + (f.joined ? "true" : "false") : std::string()) +
            (f.check_s >= 0.0 ? ", \"check_s\": " + std::to_string(f.check_s) : std::string()) +
            (f.check_refused.empty() ? std::string() : ", \"check_refused\": " + json_str(f.check_refused)) + "}";
  }
  json += "\n  ]";
  if (check_every)
    json += ",\n  \"frame_checks\": {\"checked\": " + std::to_string(frames_checked) + ", \"no_reading\": " +
            std::to_string(frames_refused) + ", \"seconds\": " + std::to_string(frame_check_s) + "}";
  // Step 8b: the frames' own estimates, how many and their seconds all told.
  json += ",\n  \"estimates\": {\"count\": " + std::to_string(estimates) + ", \"seconds\": " + std::to_string(estimate_s) + "}";
  std::fprintf(stderr, "[carve] the frames' own estimates: %d, %.1f s all told\n", estimates, estimate_s);
  if (!resumed.resumed_at.empty()) {
    json += ",\n  \"resumed_at_steps\": [";
    for (std::size_t q = 0; q < resumed.resumed_at.size(); ++q)
      json += (q ? ", " : "") + std::to_string(resumed.resumed_at[q]);
    json += "]";
  }
  json += ",\n  \"seconds\": " +
          std::to_string(std::chrono::duration<double>(std::chrono::steady_clock::now() - t_all).count()) + "\n}\n";
  const std::string summary = join_path(cdir, "carve.json");
  std::ofstream(summary) << json;
  {
    std::error_code rm;
    std::filesystem::remove(join_path(cdir, "resume.json"), rm);  // the start is whole: nothing to carry on
  }
  CarveJobResult result;
  result.summary_path = summary;
  return result;
}

// THE REDO (carve.hpp, carve_redo_job; stage 7 step 7, "Exact shape: Picked step only"): the input run's own files
// and recipe are read, and carve_job runs the one step again from the step before's exact design.
CarveJobResult carve_redo_job(const JobDescription& job, const std::string& job_dir, const MaterialLibrary& materials,
                              const SettingsRules& rules, const CarveRedoAsk& ask) {
  namespace fj = flexible::json;
  const CarveOptions::Redo& in = ask.input;
  const int k = in.input_step;
  if (in.input_run.empty() || k < 0 || in.input_start < 0)
    throw JobError("carve redo: name the input by run, start and step (step 0 and up)");
  const std::string in_run_dir = join_path(ask.runs_dir, in.input_run);
  const std::string in_dir = join_path(in_run_dir, "start" + std::to_string(in.input_start));
  const std::string cj_path = join_path(in_dir, "carve.json");
  std::ifstream cj(cj_path);
  if (!cj) throw JobError("carve redo: run " + in.input_run + " has no start " + std::to_string(in.input_start) + " (" + cj_path + ")");
  const std::string text((std::istreambuf_iterator<char>(cj)), std::istreambuf_iterator<char>());
  CarveOptions o;
  o.redo = in;
  o.cancel = ask.cancel;
  o.on_frame = ask.on_frame;
  o.on_round = ask.on_round;
  try {
    const fj::Value doc = fj::parse(text, cj_path);
    const fj::Value* rec = fj::find(doc, "recipe");
    if (rec == nullptr)
      throw JobError("run " + in.input_run + " has no recipe (a run made before step 7): its steps cannot be made again "
                     "exactly");
    if (fj::as_bool(fj::require(*rec, "remove_only", cj_path), "remove_only"))
      throw JobError("run " + in.input_run + " is a Generative Design run (remove only): its frames are final as they "
                     "go, so a step is never redone");
    const int base = fj::as_int(fj::require(*rec, "step_base", cj_path), "step_base");
    const fj::Value& ladder = fj::as_array(fj::require(*rec, "ladder", cj_path), "ladder");
    const int idx = k - base;
    // The step must be one this run made (its carve.json lists it).
    bool made = false;
    for (const fj::Value& r : fj::as_array(fj::require(doc, "rungs", cj_path), "rungs").arr)
      if (fj::as_int(fj::require(r, "rung", cj_path), "rung") == k) made = true;
    if (!made || idx < 0 || idx >= static_cast<int>(ladder.arr.size()))
      throw JobError("run " + in.input_run + " start " + std::to_string(in.input_start) + " made no step " + std::to_string(k));
    // The picked frame: its numbers as the input run wrote them (the match is by its printed grams, or by its weight
    // share when its grams are the run's estimate).
    bool found = false;
    for (const fj::Value& f : fj::as_array(fj::require(doc, "frames", cj_path), "frames").arr) {
      if (fj::as_int(fj::require(f, "step", cj_path), "step") != k) continue;
      const bool end = fj::as_bool(fj::require(f, "end", cj_path), "end");
      if (in.input_round < 0 ? !end : (end || fj::as_int(fj::require(f, "round", cj_path), "round") != in.input_round))
        continue;
      o.redo.picked_grams = fj::as_number(fj::require(f, "grams", cj_path), "grams");
      o.redo.picked_margin = fj::as_number(fj::require(f, "margin", cj_path), "margin");
      o.redo.picked_grams_is = fj::as_string(fj::require(f, "grams_is", cj_path), "grams_is");
      o.redo.picked_share = fj::as_number(fj::require(f, "share", cj_path), "share");
      o.redo.picked_margin_is = fj::as_string(fj::require(f, "margin_is", cj_path), "margin_is");
      found = true;
    }
    if (!found)
      throw JobError("run " + in.input_run + " start " + std::to_string(in.input_start) + " step " + std::to_string(k) +
                     " wrote no frame " + (in.input_round < 0 ? std::string("at its end") : "at round " + std::to_string(in.input_round)));
    // THE STEP BEFORE: its end design exactly, or the start for the run's first step.
    o.fill = idx == 0 ? fj::as_string(fj::require(*rec, "start_file", cj_path), "start_file")
                      : join_path(in_dir, "rung" + std::to_string(k - 1) + ".fill.f64");
    o.ref = fj::as_string(fj::require(*rec, "ref_file", cj_path), "ref_file");
    // STEP 12B: THE TARGET GRID IS THIS JOB'S (its root resolution, the chosen Quality's). When the preview ran
    // coarser, the step before's design is moved onto this grid (CarveOptions::move_across_grids), and the step's
    // weight is a share of the run's own start made on this grid from its seed, when the run measured its steps
    // against that start (a made start, no separate reference), else of its reference file moved the same way.
    o.move_across_grids = true;
    o.move_run_dir = join_path(ask.runs_dir, ask.run_id);
    {
      const fj::Value* sf = fj::find(doc, "start_from");
      const fj::Value* ss = fj::find(doc, "start_seed");
      const std::string start_file = fj::as_string(fj::require(*rec, "start_file", cj_path), "start_file");
      // (a coarse preview's reference made on the final grid, "ref_final_grid": the same start, made here)
      if (sf != nullptr && ss != nullptr && ss->is_number() && fj::as_string(*sf, "start_from") != "fill" &&
          (o.ref == start_file || fj::find(doc, "ref_final_grid") != nullptr))
        o.move_ref_seed = static_cast<int>(ss->num);
    }
    o.rungs = {fj::as_number(ladder.arr[static_cast<std::size_t>(idx)], "ladder")};
    o.step_base = k;
    const fj::Value& st = fj::as_array(fj::require(*rec, "settle", cj_path), "settle");
    if (st.arr.size() != 3) throw JobError("the recipe's settle takes three numbers");
    o.step_end = CarveStepEnd::Settled10;  // the careful way, whatever rule the input run used
    o.settle_cubes = ask.settle_set ? ask.settle_cubes : fj::as_number(st.arr[0], "settle");
    o.settle_rounds = ask.settle_set ? ask.settle_rounds : fj::as_int(st.arr[1], "settle");
    o.settle_cap = ask.settle_set ? ask.settle_cap : fj::as_int(st.arr[2], "settle");
    o.snap_every = ask.snap_set ? ask.snap_every : fj::as_int(fj::require(*rec, "snap_every", cj_path), "snap_every");
    o.threads = ask.threads >= 0 ? ask.threads : fj::as_int(fj::require(*rec, "threads", cj_path), "threads");
    // THE COARSE MAP KEPT (step 10b): the run's own setting, so the step is made as the run made it; a run made
    // before step 10b has none (it built a map on every solve).
    const fj::Value* mr = fj::find(*rec, "map_reuse");
    o.map_reuse = mr != nullptr && fj::as_bool(*mr, "map_reuse");
    // THE SOFT FLOOR (step 10c): the run's own, with the band it used; a run made before step 10c has none (off).
    const fj::Value* sf = fj::find(*rec, "soft_floor");
    o.soft_floor = sf != nullptr && fj::as_bool(*sf, "soft_floor");
    if (o.soft_floor)
      o.soft_floor_band_mm = fj::as_number(fj::require(*rec, "soft_floor_band_mm", cj_path), "soft_floor_band_mm");
    // A step after the input path's first split is not its first split again.
    const fj::Value* fs = fj::find(doc, "first_split");
    o.split_before = fs != nullptr && fs->is_number() && static_cast<int>(fs->num) < k;
  } catch (const JobError& e) {
    throw JobError(std::string("carve redo: ") + e.what());
  } catch (const std::exception& e) {
    throw JobError("carve redo: " + cj_path + ": " + e.what());
  }
  std::error_code ec;
  if (!std::filesystem::exists(o.fill, ec))
    throw JobError("carve redo: the step before's design is gone (" + o.fill + ")");
  // Between step ends every redone frame gets its own full check (step 8), so the match is by measured grams.
  o.check_frames = in.input_round >= 0 ? CarveCheckFrames::EveryFrame : CarveCheckFrames::StepEnds;
  o.frames_stl = ask.frames_stl;
  o.check_stand_in = ask.check_stand_in;  // TEST ONLY (empty: the check itself)
  // His drawn parts: the input run's (its files never change); written for the redo's own run only when it has none.
  o.run_dir = std::filesystem::exists(join_path(in_run_dir, "drawn_parts.stl"), ec) ? in_run_dir
                                                                                     : join_path(ask.runs_dir, ask.run_id);
  const std::string out_dir = join_path(join_path(ask.runs_dir, ask.run_id), "start" + std::to_string(in.input_start));
  std::fprintf(stderr,
               "[carve] redo: run %s start %d step %d (%s), the careful way (settled10), from %s at the step's own "
               "weight (x %.6f of the reference); into %s\n",
               in.input_run.c_str(), in.input_start, k,
               in.input_round < 0 ? "a pick at its end" : ("a pick at round " + std::to_string(in.input_round)).c_str(),
               o.fill.c_str(), o.rungs.front(), out_dir.c_str());
  return carve_job(job, job_dir, out_dir, materials, rules, o);
}
