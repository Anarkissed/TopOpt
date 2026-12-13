// to_carve_job.inc -- THE CARVE'S JOB MODES (stage 7 step 9; carve.hpp carve_mode_job; the keys in
// docs/design/to-rebuild/stages/stage-7-app-plan.md section B2). Included at the end of run_job.cpp, inside
// `namespace topopt`, after to_carve.inc and to_carve_finish.inc.
//
// A job whose mode is carve_path, carve_redo or carve_finish (JobCarve; every key checked by parse_job) runs the
// carve the dev doors run (`topopt-cli carve`, `topopt-cli carve-finish`): its keys become CarveOptions,
// CarveRedoAsk and CarveFinishAsk here, one key to one engine setting, and nothing else is changed. The engine reads
// the job's root keys as it reads a minimize_plastic job's (B2: "Their meaning does not change"), so it is handed
// the job with that mode.
//
// What this file adds to the engine's own files is the run's RECORD, <runs>/<carve.run>/run.json: the run, mode,
// process and role, each start's kind and seed, the resolution asked and used, the step rule, the weight steps
// (a redo's and a finish's are their input run's), exact, the pairing (a final's preview_run; a redo's preview_run
// and input; a finish's input and whether its frame was a final), the
// setup fingerprint (job_setup_hash) and, for a redo or a finish, passes with the reason. It is written before the
// first start and again at the end; the same object goes into each start's carve.json as "job". A redo, a finish
// and a final that names its preview read their input run's record: its process, role, seeds and grid, and its
// setup_hash, which must be theirs ("the setup changed since this preview").

namespace {

// carve.step_end, as B2 spells it, to the engine's rule ("preview10" is the engine's net10).
CarveStepEnd carve_step_end_for_key(const std::string& key) {
  if (key == "preview10") return CarveStepEnd::Net10;
  if (key == "quiet3") return CarveStepEnd::Quiet3;
  return CarveStepEnd::Settled10;
}

// What a run says about itself (its run.json).
struct CarveRunRecord {
  std::string path, mode, process, role, setup_hash, state;
  int resolution = 0, resolution_used = 0;
  bool soft_floor = false;
  std::vector<int> seeds;
  std::vector<double> rungs;
};

CarveRunRecord carve_read_run_record(const std::string& runs_dir, const std::string& run, const std::string& key) {
  namespace fj = flexible::json;
  CarveRunRecord r;
  r.path = join_path(join_path(runs_dir, run), "run.json");
  std::ifstream in(r.path);
  if (!in)
    throw JobError("\"" + key + "\" \"" + run + "\" is not a run of this project (no " + r.path +
                   "; a run made by the dev door `carve` has no record)");
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  try {
    const fj::Value doc = fj::parse(text, r.path);
    r.mode = fj::as_string(fj::require(doc, "mode", r.path), "mode");
    r.process = fj::as_string(fj::require(doc, "process", r.path), "process");
    r.role = fj::as_string(fj::require(doc, "role", r.path), "role");
    r.setup_hash = fj::as_string(fj::require(doc, "setup_hash", r.path), "setup_hash");
    r.state = fj::as_string(fj::require(doc, "state", r.path), "state");
    r.resolution = fj::as_int(fj::require(doc, "resolution", r.path), "resolution");
    r.resolution_used = fj::as_int(fj::require(doc, "resolution_used", r.path), "resolution_used");
    r.soft_floor = fj::as_bool(fj::require(doc, "soft_floor", r.path), "soft_floor");
    for (const fj::Value& s : fj::as_array(fj::require(doc, "starts", r.path), "starts").arr)
      r.seeds.push_back(fj::as_int(fj::require(s, "seed", r.path), "seed"));
    if (const fj::Value* rv = fj::find(doc, "rungs"))
      if (rv->is_array())
        for (const fj::Value& x : rv->arr) r.rungs.push_back(fj::as_number(x, "rungs"));
  } catch (const std::exception& e) {
    throw JobError("\"" + key + "\" \"" + run + "\": its record " + r.path + " does not read: " + e.what());
  }
  return r;
}

// A run's text written whole: to <path>.part, then renamed over <path>. A record that cannot be written (a full disk,
// or a folder that cannot be written) ends the run with "Free space, then run again" (carve_words.hpp; release 30,
// the finish's check_code contract: when even run.json cannot be written, the worker's failure block says so).
void carve_write_whole(const std::string& path, const std::string& text) {
  try {
    write_text_file(path + ".part", text);
  } catch (const JobWriteError& e) {
    std::error_code rm;
    std::filesystem::remove(path + ".part", rm);
    throw CarveScreenError(kCarveFreeSpace, std::string("the run's record could not be written: ") + e.what());
  }
  std::error_code ec;
  std::filesystem::rename(path + ".part", path, ec);
  if (ec) {
    std::error_code rm;
    std::filesystem::remove(path + ".part", rm);
    throw CarveScreenError(kCarveFreeSpace, "cannot write " + path + ": " + ec.message());
  }
}

// The "job" object of a start's carve.json, added at its end (the engine's own fields stay as written). A file that
// would not read back is left as the engine wrote it, and the log says so.
void carve_add_job_block(const std::string& carve_json, const std::string& block) {
  std::ifstream in(carve_json);
  if (!in) return;
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();
  if (text.find("\n  \"job\": {\"kind\": \"carve_run\"") != std::string::npos) return;  // a carried-on run's, added before
  const std::size_t close = text.rfind('}');
  if (close == std::string::npos) return;
  std::size_t end = close;
  while (end > 0 && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
  const std::string out = text.substr(0, end) + ",\n  \"job\": " + block + "\n}\n";
  try {
    (void)flexible::json::parse(out, carve_json);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[carve job] %s: the job record was not added (%s)\n", carve_json.c_str(), e.what());
    return;
  }
  carve_write_whole(carve_json, out);
}

std::string carve_int_list(const std::vector<int>& v) {
  std::string s = "[";
  for (std::size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + std::to_string(v[i]);
  return s + "]";
}

std::string carve_num_list(const std::vector<double>& v) {
  std::string s = "[";
  for (std::size_t i = 0; i < v.size(); ++i) {
    char b[40];   // the shortest text that reads back as the same double (0.9, never 0.90000000000000002)
    for (int p = 15; p <= 17; ++p) {
      std::snprintf(b, sizeof(b), "%.*g", p, v[i]);
      if (std::stod(b) == v[i]) break;
    }
    s += (i ? ", " : "") + std::string(b);
  }
  return s + "]";
}

}  // namespace

CarveModeResult carve_mode_job(const JobDescription& job_in, const std::string& job_dir, const MaterialLibrary& materials,
                               const SettingsRules& rules, const CarveModeAsk& ask) {
  namespace fj = flexible::json;
  const JobCarve& c = job_in.carve;
  const std::string& mode = job_in.mode;
  if (!c.present)
    throw JobError("carve job: mode \"" + mode + "\" is not a carve mode (carve_path, carve_redo, carve_finish)");
  if (ask.runs_dir.empty()) throw JobError("carve job: give the project's runs folder (--runs DIR)");
  // The engine reads the root keys as a minimize_plastic job's (B2): their meaning does not change.
  JobDescription job = job_in;
  job.mode = "minimize_plastic";
  const std::string run_dir = join_path(ask.runs_dir, c.run);
  const std::string record_path = join_path(run_dir, "run.json");
  std::error_code ec;
  // STAGE 7 STEP 15: a stopped run carries on under its own id; any other run id is new in the project.
  CarveRunRecord stopped;
  if (ask.resume) {
    if (mode != "carve_path")
      throw JobError("carry on: only a carve carries on (a " + mode + " is one piece of work: run it again)");
    const std::string was = carve_run_state(ask.runs_dir, c.run);
    if (was != "stopped")
      throw JobError("carry on: run " + c.run + " is " + (was == "none" ? std::string("not a run of this project") : was) +
                     ": only a stopped run carries on");
    stopped = carve_read_run_record(ask.runs_dir, c.run, "carve.run");
  } else if (std::filesystem::exists(record_path, ec)) {
    throw JobError("\"carve.run\" \"" + c.run + "\" is already a run in this project (" + record_path +
                   "): a run id is new in the project");
  }

  // ── THE INPUT RUN (a redo's or a finish's) or THE PREVIEW (a final's): its own record ──
  const bool redo = mode == "carve_redo", finish = mode == "carve_finish";
  std::string process = c.process, role = c.role, step_end = c.step_end;
  std::vector<int> seeds = c.start_seeds;
  bool soft_floor = c.soft_floor;
  CarveRunRecord in;
  bool have_in = false;
  if (redo || finish) {
    in = carve_read_run_record(ask.runs_dir, c.input_run, "input.run");
    have_in = true;
    if (in.mode == "carve_finish")
      throw JobError("\"input.run\" \"" + c.input_run + "\" is a finished result, not a frame of a carve or a redo");
    if (std::find(in.seeds.begin(), in.seeds.end(), c.input_start) == in.seeds.end())
      throw JobError("\"input.start\" " + std::to_string(c.input_start) + ": run " + c.input_run +
                     " has no start with that seed (its seeds: " + carve_int_list(in.seeds) + ")");
    if (redo) {
      // B2: "A carve_redo input must be a Topology Optimization preview frame."
      if (in.mode != "carve_path" || in.role != "preview" || in.process != "topology_optimization")
        throw JobError("carve_redo takes a frame of a Topology Optimization preview: run " + c.input_run + " is a " +
                       in.mode + " (" + in.process + ", " + in.role + ")");
      if (in.resolution_used < job.resolution)
        throw JobError("a redo from a preview on a coarser grid (run " + c.input_run + " ran at resolution " +
                       std::to_string(in.resolution_used) + ", this job's is " + std::to_string(job.resolution) +
                       ") is not in this build: moving a design across grids (stage 7 step 12b) is not on this "
                       "branch yet");
      if (in.resolution_used != job.resolution)
        throw JobError("run " + c.input_run + " ran at resolution " + std::to_string(in.resolution_used) +
                       "; this redo's \"resolution\" is " + std::to_string(job.resolution) + ": a redo runs on its "
                       "preview's grid");
      process = "topology_optimization";
      role = "final";
      step_end = "settled10";  // the careful way, whatever rule the preview used (carve_redo_job)
      // B2 (job.cpp): a redo takes carve.soft_floor from its run. carve_redo_job runs the run's recipe (the soft floor
      // and its band), so the record and the setup hash take the run's value too, whatever the job states: the three
      // always agree, and a stated value that differs is said on stderr and left
      soft_floor = in.soft_floor;
      if (c.soft_floor_stated && c.soft_floor != in.soft_floor)
        std::fprintf(stderr, "[carve job] carve.soft_floor %s on a redo: a redo takes its run's (%s, run %s)\n",
                     c.soft_floor ? "true" : "false", in.soft_floor ? "on" : "off", c.input_run.c_str());
    } else {
      // B2's input rules: a final frame (a final path or a redo), or a coarse preview frame (step 12b).
      if (in.mode == "carve_path" && in.role == "preview") {
        if (in.resolution_used < job.resolution)
          throw JobError("finishing a preview frame from a coarser grid (run " + c.input_run + " ran at resolution " +
                         std::to_string(in.resolution_used) + ": \"Finish it\" / \"Keep it as it is\") is not in this "
                         "build: stage 7 step 12b is not on this branch yet");
        throw JobError("run " + c.input_run + " is a preview that ran on the full grid: finish a final frame (a "
                       "final carve's, or the redo of the picked step)");
      }
      if (in.resolution_used != job.resolution)
        throw JobError("run " + c.input_run + " ran at resolution " + std::to_string(in.resolution_used) +
                       "; this finish's \"resolution\" is " + std::to_string(job.resolution));
      process = in.process;
      role = "final";
      step_end.clear();
      soft_floor = in.soft_floor;  // a finish takes its run's setup
    }
    seeds = {c.input_start};
  } else if (!c.preview_run.empty()) {
    in = carve_read_run_record(ask.runs_dir, c.preview_run, "carve.preview_run");
    have_in = true;
    if (in.mode != "carve_path" || in.role != "preview")
      throw JobError("\"carve.preview_run\" names run " + c.preview_run + ", which is not a preview (" + in.mode + ", " +
                     in.role + ")");
    if (in.process != c.process)
      throw JobError("\"carve.preview_run\": run " + c.preview_run + " is a " + in.process + " preview; this final is " +
                     c.process + " (a final has its preview's process)");
    if (in.seeds != c.start_seeds)
      throw JobError("\"carve.preview_run\": run " + c.preview_run + " ran the seeds " + carve_int_list(in.seeds) +
                     "; this final asks " + carve_int_list(c.start_seeds) + " (a final runs its preview's seeds)");
    if (!in.rungs.empty() && in.rungs != c.rungs)
      throw JobError("\"carve.rungs\": a final uses its preview's weight steps (run " + c.preview_run + ": " +
                     carve_num_list(in.rungs) + ")");
  }
  // The fingerprint's carve part is the process and the effective weight steps (job_setup_hash). A redo or a
  // finish states neither: it runs its input run's, so they are hashed (and recorded) from that run's record.
  std::vector<double> rungs = c.rungs;
  JobDescription hashed = job_in;
  if (redo || finish) {
    if (in.rungs.empty())
      throw JobError("run " + c.input_run + "'s record names no weight steps (\"rungs\"): it was made by an older "
                     "build; carve it again");
    rungs = in.rungs;
    hashed.carve.process = process;
    hashed.carve.rungs = rungs;
  }
  const std::string setup_hash = job_setup_hash(hashed, job_dir, soft_floor);
  if (have_in && in.setup_hash != setup_hash)  // on screen: "The setup changed: run again" (carve_words.hpp)
    throw CarveScreenError(kCarveSetupChanged,
                           "the setup changed since this preview: run " +
                               (c.preview_run.empty() ? c.input_run : c.preview_run) + " was made with setup " +
                               in.setup_hash + ", this job's is " + setup_hash);
  if (ask.resume && (stopped.setup_hash != setup_hash || stopped.seeds != seeds))  // on screen: as above
    throw CarveScreenError(kCarveSetupChanged, "carry on: run " + c.run + " was made with setup " + stopped.setup_hash +
                                                   " (seeds " + carve_int_list(stopped.seeds) + "), this job's is " +
                                                   setup_hash + " (seeds " + carve_int_list(seeds) +
                                                   "): the job changed since it stopped");

  // ── THE RECORD ──
  const bool to = process == "topology_optimization";
  std::string head = "{\"kind\": \"carve_run\", \"run\": " + json_str(c.run) + ", \"mode\": " + json_str(mode) +
                     ", \"process\": " + json_str(process) + ", \"role\": " + json_str(role) +
                     ", \"exact\": " + (mode == "carve_path" && to ? json_str(c.exact) : std::string("null")) +
                     ", \"step_end\": " + (step_end.empty() ? std::string("null") : json_str(step_end)) +
                     ", \"check_frames\": " + (mode == "carve_path" ? json_str(c.check_frames) : std::string("null")) +
                     ", \"soft_floor\": " + (soft_floor ? "true" : "false") +
                     ", \"resolution\": " + std::to_string(job.resolution) +
                     ", \"resolution_used\": " + std::to_string(job.resolution) +
                     ", \"setup_hash\": " + json_str(setup_hash) + ", \"rungs\": " + carve_num_list(rungs);
  if (ask.resume) head += ", \"carried_on\": true";
  if (mode == "carve_path")
    head += ", \"preview_run\": " + (c.preview_run.empty() ? std::string("null") : json_str(c.preview_run));
  else
    head += std::string(", \"preview_run\": ") + (redo ? json_str(c.input_run) : std::string("null")) +
            ", \"input\": {\"run\": " + json_str(c.input_run) + ", \"start\": " + std::to_string(c.input_start) +
            ", \"step\": " + std::to_string(c.input_step) + ", \"round\": " +
            (c.input_round < 0 ? std::string("\"end\"") : std::to_string(c.input_round)) + "}" +
            (finish ? ", \"input_frame\": \"final\"" : "");
  struct StartState {
    int seed;
    std::string state = "waiting", reason, carve_json;
    std::string sentence;  // a failed start's sentence on screen (carve_words.hpp carve_screen_sentence)
  };
  std::vector<StartState> starts;
  for (const int s : seeds) starts.push_back(StartState{s});
  bool passes = true, cancelled = false;
  std::string reason, run_state = "running";
  auto write_record = [&]() {
    std::string j = head + ",\n  \"starts\": [";
    for (std::size_t q = 0; q < starts.size(); ++q)
      j += std::string(q ? "," : "") + "\n    {\"seed\": " + std::to_string(starts[q].seed) + ", \"kind\": " +
           (starts[q].seed == 0 ? "\"main_blob\"" : "\"random\"") + ", \"dir\": " +
           json_str("start" + std::to_string(starts[q].seed)) + ", \"state\": " + json_str(starts[q].state) +
           (starts[q].reason.empty() ? std::string() : ", \"reason\": " + json_str(starts[q].reason)) + "}";
    j += "\n  ],\n  \"state\": " + json_str(run_state);
    if (redo || finish)
      j += std::string(", \"passes\": ") + (run_state == "done" ? (passes ? "true" : "false") : "null") +
           ", \"reason\": " + json_str(reason);
    carve_write_whole(record_path, j + "\n}\n");
  };
  std::filesystem::create_directories(run_dir, ec);
  write_record();
  std::fprintf(stderr, "[carve job] %s run %s: %s, %s%s; setup %s; record %s\n", mode.c_str(), c.run.c_str(),
               process.c_str(), role.c_str(),
               have_in ? (" (from run " + (c.preview_run.empty() ? c.input_run : c.preview_run) + ")").c_str() : "",
               setup_hash.c_str(), record_path.c_str());

  CarveModeResult result;
  result.run_json = record_path;
  auto run_engine = [&](StartState& st, const std::function<CarveJobResult()>& go) {
    st.state = "running";
    write_record();
    try {
      st.carve_json = go().summary_path;
      st.state = "done";
    } catch (const JobError& e) {
      st.state = "failed";
      st.reason = e.what();
      st.sentence = carve_screen_sentence(e);
      std::fprintf(stderr, "[carve job] run %s start %d: %s\n", c.run.c_str(), st.seed, e.what());
    } catch (const SolverStopped& e) {
      st.state = "failed";
      st.reason = std::string("the solver stopped: ") + e.what();
      st.sentence = kCarveStoppedEarly;
      std::fprintf(stderr, "[carve job] run %s start %d: %s\n", c.run.c_str(), st.seed, st.reason.c_str());
    } catch (const CarveCancelled& e) {  // stage 7 step 15: the app's cancel; no later start runs
      st.state = "cancelled";
      st.reason = e.what();
      cancelled = true;
      std::fprintf(stderr, "[carve job] run %s start %d: %s\n", c.run.c_str(), st.seed, e.what());
    } catch (...) {
      st.state = "failed";
      st.reason = "stopped by an error (see the log)";
      run_state = "failed";
      write_record();
      throw;
    }
    write_record();
  };
  // Stage 7 step 15: the app's round callback, with the start's seed.
  auto round_for = [&ask](int seed) -> std::function<void(int, int)> {
    if (!ask.on_round) return nullptr;
    return [&ask, seed](int step, int round) { ask.on_round(seed, step, round); };
  };
  if (mode == "carve_path") {
    // One start after another (B2: Topology Optimization runs the main blob once; Generative Design its seeds).
    for (StartState& st : starts) {
      if (cancelled) break;
      // Carrying on: a finished start is kept; a start with a step end carries on from it; any other runs again.
      const std::string sd = join_path(run_dir, "start" + std::to_string(st.seed));
      bool carry = false;
      if (ask.resume) {
        result.resumed = true;
        if (std::filesystem::exists(join_path(sd, "carve.json"), ec)) {
          st.state = "done";
          st.carve_json = join_path(sd, "carve.json");
          std::fprintf(stderr, "[carve job] run %s start %d: finished before the stop, kept\n", c.run.c_str(), st.seed);
          continue;
        }
        carry = std::filesystem::exists(join_path(sd, "resume.json"), ec);
        std::fprintf(stderr, "[carve job] run %s start %d: %s\n", c.run.c_str(), st.seed,
                     carry ? "carries on from its last step end" : "no step end was saved: runs from its start");
      }
      run_engine(st, [&]() {
        CarveOptions o;
        o.resume = carry;
        o.cancel = ask.cancel;
        o.on_frame = ask.on_frame;
        o.on_round = round_for(st.seed);
        o.start_seed = st.seed;
        o.run_dir = run_dir;
        o.rungs = c.rungs;
        o.step_end = carve_step_end_for_key(c.step_end);
        if (c.settle_stated) {
          o.settle_cubes = c.settle_cubes;
          o.settle_rounds = c.settle_rounds;
          o.settle_cap = c.settle_cap;
        }
        if (c.snap_every_stated) o.snap_every = c.snap_every;
        carve_check_frames_from_name(c.check_frames, &o.check_frames);
        o.remove_only = !to;  // Generative Design is remove only
        // THE SOFT FLOOR (stage 7 step 10c): carve.soft_floor, as recorded and hashed above (Topology Optimization
        // only, with a design box: parse_job refuses it otherwise); the part's own band. A redo takes its run's from
        // the run's recipe (carve_redo_job).
        o.soft_floor = soft_floor;
        o.threads = ask.threads > 0 ? ask.threads : 0;
        return carve_job(job, job_dir, sd, materials, rules, o);
      });
    }
  } else if (redo) {
    run_engine(starts.front(), [&]() {
      CarveRedoAsk r;
      r.runs_dir = ask.runs_dir;
      r.run_id = c.run;
      r.input.input_run = c.input_run;
      r.input.input_start = c.input_start;
      r.input.input_step = c.input_step;
      r.input.input_round = c.input_round;
      if (c.settle_stated) {
        r.settle_set = true;
        r.settle_cubes = c.settle_cubes;
        r.settle_rounds = c.settle_rounds;
        r.settle_cap = c.settle_cap;
      }
      if (c.snap_every_stated) {
        r.snap_set = true;
        r.snap_every = c.snap_every;
      }
      r.threads = ask.threads > 0 ? ask.threads : -1;  // -1: the input run's own
      r.cancel = ask.cancel;
      r.on_frame = ask.on_frame;
      r.on_round = round_for(c.input_start);
      r.check_stand_in = ask.redo_check_stand_in;  // TEST ONLY (empty: the check itself)
      return carve_redo_job(job, job_dir, materials, rules, r);
    });
  } else {
    run_engine(starts.front(), [&]() {
      CarveFinishAsk f;
      f.runs_dir = ask.runs_dir;
      f.run_id = c.run;
      f.input.input_run = c.input_run;
      f.input.input_start = c.input_start;
      f.input.input_step = c.input_step;
      f.input.input_round = c.input_round;
      f.keep_as_is = c.keep_as_is;
      f.grid_resolution = c.grid_resolution;
      f.tubes = c.tubes;
      f.round_box = c.round_box;
      f.threads = ask.threads > 0 ? ask.threads : 0;
      f.check_stand_in = ask.finish_check_stand_in;  // TEST ONLY (empty: the check itself)
      return carve_finish_job(job, job_dir, materials, rules, f);
    });
  }

  // ── THE RESULT: each start's carve.json gets the record; a redo's and a finish's passes come up to it ──
  int done = 0;
  for (StartState& st : starts) {
    if (st.state != "done") {
      if (st.state == "failed") ++result.failed_starts;
      continue;
    }
    ++done;
    carve_add_job_block(st.carve_json, head + ", \"start\": {\"seed\": " + std::to_string(st.seed) +
                                           ", \"kind\": " + (st.seed == 0 ? "\"main_blob\"" : "\"random\"") + "}}");
    result.summaries.push_back(st.carve_json);
    if (redo || finish) {
      try {
        std::ifstream cj(st.carve_json);
        const std::string text((std::istreambuf_iterator<char>(cj)), std::istreambuf_iterator<char>());
        const fj::Value doc = fj::parse(text, st.carve_json);
        const fj::Value& at = redo ? fj::require(doc, "redo", st.carve_json) : doc;
        passes = fj::as_bool(fj::require(at, "passes", st.carve_json), "passes");
        reason = fj::as_string(fj::require(at, "reason", st.carve_json), "reason");
      } catch (const std::exception& e) {
        passes = false;
        reason = std::string("the result did not read: ") + e.what();
      }
    }
  }
  if (done == 0) {
    passes = false;
    reason = starts.empty() ? "no start" : starts.front().reason;
  }
  if (cancelled) {  // stage 7 step 15: a cancelled run is not carried on
    passes = false;
    reason = "cancelled";
  }
  run_state = cancelled ? "cancelled" : done > 0 ? "done" : "failed";
  write_record();
  result.passes = passes;
  result.state = run_state;
  result.cancelled = cancelled;
  std::printf("CARVE run=%s mode=%s process=%s role=%s state=%s starts=%zu failed=%d passes=%s setup_hash=%s\n",
              c.run.c_str(), mode.c_str(), process.c_str(), role.c_str(), run_state.c_str(), starts.size(),
              result.failed_starts, (redo || finish) ? (passes ? "1" : "0") : "-", setup_hash.c_str());
  std::fflush(stdout);
  if (done == 0 && !cancelled)  // on screen: the first start's sentence, else "The carve stopped early" (carve_words.hpp)
    throw CarveScreenError(starts.empty() || starts.front().sentence.empty() ? std::string(kCarveStoppedEarly)
                                                                              : starts.front().sentence,
                           "carve job: run " + c.run + " made no result: " + reason);
  return result;
}

// A RUN'S STATE, FROM ITS FILES ALONE (carve.hpp; stage 7 step 15).
std::string carve_run_state(const std::string& runs_dir, const std::string& run) {
  const std::string run_dir = join_path(runs_dir, run);
  std::error_code ec;
  if (!std::filesystem::exists(join_path(run_dir, "run.json"), ec)) return "none";
  CarveRunRecord r;
  try {
    r = carve_read_run_record(runs_dir, run, "run");
  } catch (const JobError&) {
    return "failed";  // a record that does not read: nothing to carry on from
  }
  if (r.state == "done" || r.state == "cancelled" || r.state == "failed") return r.state;
  // "waiting" or "running", and nothing runs it now: work kept to carry on from?
  if (r.mode != "carve_path") return "failed";
  for (const int seed : r.seeds) {
    const std::string sd = join_path(run_dir, "start" + std::to_string(seed));
    if (std::filesystem::exists(join_path(sd, "carve.json"), ec) || std::filesystem::exists(join_path(sd, "resume.json"), ec))
      return "stopped";
  }
  return "failed";
}

// THE MEASURED MEMORY RULE (carve.hpp; TOSurface 12-12, the table on #TOGroup). One carve run's peak footprint goes
// with its grid's cubes, not with its resolution: the stand and the motor mount at 64 / 96 / 128 measured about
// 0.15 GiB + 7.0 KiB a cube (within 8 % of every run; the finish lower than its carve every time). With a margin:
// 0.25 GiB + 9 KiB a cube (at least 1.21x every measured run), and never under 0.5 GiB.
double carve_memory_gb_for_cubes(long long cubes) {
  const double kib = 9.0 * static_cast<double>(std::max(0LL, cubes));
  return std::max(0.5, 0.25 + kib / (1024.0 * 1024.0));
}

double carve_memory_estimate_gb(int resolution) {
  const long long r = std::max(1, resolution);
  return carve_memory_gb_for_cubes(r * r * r);
}

CarveGridSize carve_grid_size(const JobDescription& job_in, const std::string& job_dir) {
  JobDescription job = job_in;
  job.mode = "minimize_plastic";  // the root keys as the carve reads them (carve_mode_job, B2)
  const bool model_is_mesh = part_format_for_path(job.model) != PartFormat::Step;
  StepModel model;
  try {
    model = import_part_file_resolved(join_path(job_dir, job.model));
  } catch (const PartError& e) {
    throw JobError(std::string("cannot import model \"") + job.model + "\": " + e.what());
  }
  // carve_job's own setup, up to its grid: the materials only feed the gate diagnosis, never the grid.
  const MaterialLibrary no_materials;
  const JobSetup setup = build_job_setup(job, model, model_is_mesh, no_materials);
  const SolvedDesignDomain domain = resolve_design_domain(setup.grid, setup.bcs, setup.options);
  CarveGridSize g;
  g.nx = domain.grid.nx;
  g.ny = domain.grid.ny;
  g.nz = domain.grid.nz;
  g.cubes = static_cast<long long>(g.nx) * g.ny * g.nz;
  g.spacing_mm = domain.grid.spacing;
  return g;
}

double carve_memory_estimate_gb(const JobDescription& job, const std::string& job_dir) {
  return carve_memory_gb_for_cubes(carve_grid_size(job, job_dir).cubes);
}
