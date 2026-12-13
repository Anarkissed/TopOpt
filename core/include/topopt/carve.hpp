// THE CARVE (stage 7, step 1 "Port"; docs/design/to-rebuild/stages/stage-7-app-plan.md, sections A
// and B). One start fill is carved down a ladder of steps by the job's own optimiser (the level
// set, with the job's own settings), each step starting from the design the step before ended on.
// Every step is a share of a REFERENCE fill's own weight (its share of the design space), so the
// ladder means the same on any imported model.
//
// Ported from the trial's `grow --carve --carve-fill` route (local/s7-path bd509973 for Path A,
// local/s7-pathb 23397990 for Path B), with the grower left out: nothing is grown or drawn. The
// arithmetic on every path the carve uses is the trial's, as written, so a replay gives the
// trial's step designs byte for byte. Nothing in `run` calls it.
//
// Per start, into the output folder (`<runs>/<run>/start<seed>/`, or --out):
//   start_fill.stl, start_check/   the start fill's surface and the check `analyze` runs on it;
//   rung<r>.stl, rung<r>_check/     the file `run` would ship for step r and its check;
//   rung<r>.fill.f64 (+ .json)      step r's design exactly (raw little-endian float64, one value
//                                   per solve voxel; the sidecar names the solve grid). A later
//                                   run started from it (--fill rung<r>.fill.f64) carries on
//                                   exactly as this run's next step would have;
//   frames.bin                      THE FRAMES, each written the moment it is made (stage 7 step 3;
//                                   to_carve_frames.inc): the design every `snap_every` rounds, at
//                                   round 1 and at each step's end, 8 bits a cube, compressed, with
//                                   its step, round, weight, grams and strength (checked at a step's
//                                   end, "about" in between), pieces, the first split and the path's
//                                   end; each also as SHOWN (trimmed under his drawn faces, the
//                                   run's trim zone only); one `FRAME ...` line on stdout for each as
//                                   it is written. With check_frames "every_frame" (step 8) every
//                                   frame's numbers are its own full check (the check's files are
//                                   deleted once read; its numbers and seconds are in carve.json);
//   rung<r>.state.bin               remove only: step r's limit (CarveOptions::resume_state), which
//                                   a run carrying on from step r also needs;
//   iterations.csv, settle.csv, probes.csv
//                                   every round's record, the skin's move per round, and the
//                                   run's own strength probes (the run's estimate);
//   carve.json                      the steps: weight, strength (the run's and the check's),
//                                   grams, joined (every kept part in ONE printed body), kept
//                                   cubes unprinted, bodies holding kept parts, how the step
//                                   ended, where the path ended and why, the first split, and
//                                   every frame.
// Per run (`<runs>/<run>/`, or --out): drawn_parts.stl, his drawn parts inside the kept zone, one mesh,
// written by the run's first start (for display: the frames are drawn with it).
//
// THE PATH'S END: the path ends at the first step that FAILS (its full check under the job's safety margin,
// 1.5x when the job does not state one) or BREAKS (after the rejoin, a kept part not in the one printed body,
// or a kept cube unprinted); that step is kept and marked, and the ladder stops. The first step whose last
// round is in two or more pieces BEFORE the rejoin is marked as the split; the path goes on past it.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "topopt/carve_words.hpp"  // the carve's words on screen (release 30, his 12-12 answer)
#include "topopt/job.hpp"
#include "topopt/voxel.hpp"
#include "topopt/materials.hpp"
#include "topopt/settings.hpp"

namespace topopt {

// HOW A STEP ENDS. One switch point (carve_step_end in to_carve.inc): each rule is turned into the
// level set's own settings there, and nothing else in the carve reads the rule.
enum class CarveStepEnd {
  // "settled10", the reference (the trial's rule, both paths): a step ends once the skin moves
  // under `settle_cubes` of a cube per round for `settle_rounds` rounds in a row, counted only on
  // rounds that may ship (after the weight ramp has reached the step's weight); that last shape is
  // the step's design. At most `settle_cap` rounds a step. With the calm surface off on plastic moves (12-13, the
  // careful-settle study): the same rule, with the skin's slope held by rescaling (a re-fit only as the backstop)
  // and the gentle asymptotes when the job sends far ones (carve_step_end).
  Settled10,
  // "quiet3", Generative Design's rule (stage 7 step 4; the plan's speed idea 3): the same measure,
  // but a step ends after 3 counted rounds in a row that each move under a TENTH of `settle_cubes`.
  // A remove-only step carves down to its weight and then cannot move, so it waits 3 still rounds,
  // not 10 slow ones. At most `settle_cap` rounds a step. `settle_rounds` is not read.
  Quiet3,
  // "net10", Topology Optimization's PREVIEW rule (stage 7 step 5; the plan's speed idea 2): a step
  // ends on the first counted round whose shape is within 10 x `settle_cubes` of the shape 10
  // counted rounds earlier (the NET move, PlsmOptions::settle_span). The re-fit's jolt every few
  // rounds goes back and forth and cancels out; a slow creep still adds up. Rounds the weight ramp
  // holds are not counted, so a step runs at least 11 counted rounds. At most `settle_cap` rounds a
  // step. `settle_rounds` is not read. Its frames are the preview; the export comes from a careful
  // (settled10) step.
  Net10,
};

// "settled10" -> CarveStepEnd::Settled10, "quiet3" -> CarveStepEnd::Quiet3, "net10" ->
// CarveStepEnd::Net10. False for any other name.
bool carve_step_end_from_name(const std::string& name, CarveStepEnd* out);
const char* carve_step_end_name(CarveStepEnd rule);

// WHEN THE FULL STRENGTH CHECK RUNS (stage 7 step 8, the Setup page's "Full strength check"; the job key
// `carve.check_frames`, its values spelled as the app saves them). The full check is the check `analyze` runs on a
// shape's own file (the same check a finished part gets), not the run's own estimate.
enum class CarveCheckFrames {
  // "step_ends" (the default): each step's end frame gets it (on the file `run` would ship for that step); the
  // frames in between carry the run's own estimate, marked "about".
  StepEnds,
  // "every_frame": every frame gets it too, on its own as it is written: the frame's own surface (its design at
  // 0.5, the surface the frame is drawn with) is written and checked in the run's own thread before the frame goes
  // to frames.bin, so its FRAME line carries the checked numbers; the run waits for each check. The step ends are
  // checked as with "step_ends". The step designs are the same bytes either way.
  EveryFrame,
};

// "step_ends" / "every_frame" -> CarveCheckFrames. False for any other name.
bool carve_check_frames_from_name(const std::string& name, CarveCheckFrames* out);
const char* carve_check_frames_name(CarveCheckFrames rule);

// PREVIEW OR FINAL (stage 7 step 12b, his 12-07 ruling; the job key `carve.role`, spelled as B2 spells it). The
// preview runs on a grid 1.42 times coarser than the chosen Quality's and comes in first; the final runs at the
// chosen Quality. The engine records it, and only a preview may take `resolution_fallback` (CarveOptions below).
enum class CarveRole { Final, Preview };
// "final" / "preview" -> CarveRole. False for any other name.
bool carve_role_from_name(const std::string& name, CarveRole* out);
const char* carve_role_name(CarveRole role);

// THE APP'S LIVE RUN (stage 7 step 15, the engine half). One frame as it goes to frames.bin: the numbers of its FRAME
// line, and where its record sits in the file. `start_seed` is the start's own seed (a redo's: its input start).
struct CarveFrameEvent {
  int start_seed = 0;
  int step = 0, round = 0;
  std::uint32_t flags = 0;  // as in frames.bin (to_carve_frames.inc): step end 1, grams checked 2, margin checked 4,
                            // margin about 8, first split 16, path end 32, fails 64, breaks 128
  int pieces = 0;
  double share = 0.0, grams = -1.0, margin = -1.0;
  double seconds = 0.0;      // since the carve began (a resumed start carries on from the stopped run's last frame)
  std::uint64_t offset = 0;  // its record in frames.bin
  std::uint32_t bytes = 0;
};
// What a carve throws when its cancel flag was seen: the round under way ends, nothing after it is written. The
// start's files keep every step end made before it.
struct CarveCancelled : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct CarveOptions {
  // THE START (stage 7 step 2; to_carve_start.inc). -1: the start is the file `fill` (below). 0: the main blob
  // (the convex hull of every kept part, pushed out 1 cube, clipped to the allowed space, lightly settled;
  // the "joined" rule when the hull leaves the kept parts in more than one body), made on the job's grid.
  // 1 and up: a random liquid start (his set Wb), made in millimetres on the start grid (the job's setup at
  // resolution 64) from this seed and then put on the job's grid, so a seed is the same blob on any grid.
  // A made start is written as start.fill.f32 (+ sidecar), start.stl and start.json. With a made start and
  // no `ref`, the steps are shares of the start's own weight.
  int start_seed = -1;
  // Make the start, write it and stop (no check, no carve; `rungs` may be empty).
  bool start_only = false;
  // TEST ONLY: seed 0 by the "joined" rule even when the hull leaves one body (to test the fallback).
  bool start_force_joined = false;
  // TEST ONLY: with a made start, also write the layout the starts read (the grid, the allowed cubes and
  // the kept parts) in the trial's `grow --dump-layout` format, for the Python references.
  std::string dump_layout;
  // The start: raw little-endian float32, one value 0..1 per solve voxel (index i + nx (j + ny k)),
  // or raw float64 when the name ends ".f64" (a step this carve saved). Its sidecar (<file>.json,
  // else the name less ".f32", else less ".fill.f32", + ".json") names the grid ("origin", "h",
  // "n"), which must be the job's solve grid. A float32 start: kept parts solid, keep-outs and the
  // space outside the part empty, whatever the file holds, every other value clamped to 0..1. A
  // saved step (.f64): the seed value for value, so the run carries on exactly.
  std::string fill;
  // The reference whose own weight the steps are measured against (read and checked as `fill`;
  // its share of the design space is measured as the start's own is).
  std::string ref;
  // The steps: shares of the reference's weight (1 = its weight), heaviest first; values at or
  // under 0 are skipped.
  std::vector<double> rungs;

  CarveStepEnd step_end = CarveStepEnd::Settled10;
  // settled10's numbers (the trial's values). A share of one cube, so it means the same at any grid.
  double settle_cubes = 0.023717;
  int settle_rounds = 10;
  int settle_cap = 300;

  // The run's folder (`<runs>/<run>/`): his drawn parts are written there once per run. Empty: the output
  // folder itself.
  std::string run_dir;
  // TEST ONLY (step 3's decode test): every frame also as the trial's snapshot mesh, and as read back from
  // frames.bin and meshed (frames_stl/).
  bool frames_stl = false;
  // A frame every this many rounds (and at round 1 and each step's end).
  int snap_every = 5;
  // When the full strength check runs (CarveCheckFrames above).
  CarveCheckFrames check_frames = CarveCheckFrames::StepEnds;
  // Every round's shape map stays inside the one before it (no material where the previous round
  // had none), from the start through every step (PlsmOptions::remove_only).
  bool remove_only = false;
  // > 0: the solver's thread count, pinned before the setup, the optimiser and every step.
  int threads = 0;
  // THE PREVIEW'S PROBE (stage 7 step 6, PlsmOptions::margin_estimate_tol): the run's own strength
  // readings are estimates solved to the round's own tolerance from the round's own solution; each
  // step's first one is checked against the full probe (within 10 %, else the full probe every 20
  // rounds). The shapes do not change (with the settle stop the probe neither stops nor picks).
  bool probe_estimate = false;
  // Diagnostic: the full probe beside every estimate, both in the log.
  bool probe_compare = false;
  // THE COARSE MAP KEPT (stage 7 step 10b; PlsmOptions::map_reuse; his 12-09 "yes"): each step's state solves
  // keep the solver's coarse map between rounds (built afresh at the step's first round, when the shape has moved
  // past a share of a cube since, and every few rounds). On for the carve, both processes; written into the
  // recipe, so a redo makes its step as the run did (a run made before step 10b has none: off). false: TEST ONLY
  // (--map-reuse off), today's solves.
  bool map_reuse = true;
  // THE SOFT FLOOR (stage 7 step 10c; PlsmOptions::soft_floor_band_mm; his 12-09 "yes"): plastic near the design
  // box's faces costs more (up to 4 times). Topology Optimization only (refused with remove_only), Off by default.
  // soft_floor_band_mm 0: the part's own band (carve_soft_floor_band: a tenth of the design box's shortest side,
  // never under 2 cubes); > 0: that band (TEST ONLY, --soft-floor-band). Written into the recipe as used, so a
  // redo makes its step with it.
  bool soft_floor = false;
  double soft_floor_band_mm = 0.0;
  // RESUME (stage 7 step 15): with remove only, every step also saves its limit, rung<r>.state.bin
  // (plsm_remove_only_save). A run that carries on from step r (--fill rung<r>.fill.f64, the steps
  // after it) loads it here first, and its steps are the stopped run's, byte for byte. Empty: the
  // limit starts from the start fill, as before.
  std::string resume_state;
  // RESUME A STOPPED START (stage 7 step 15, the engine half): carry on in this start's own folder from its last
  // step end, as `resume.json` there records it (written at each step end that is not the path's end). The start
  // is made again from its seed (the same bytes), the step designs, the frame list, frames.bin up to that step's
  // end frame, the remove-only limit and the numbers carried between steps are read back, and the steps after it
  // run as the unbroken run would run them: the same step designs, byte for byte. Not for a redo.
  bool resume = false;
  // The app's live run: read once a round (the round under way ends, then CarveCancelled); each frame as it is
  // written; each round as it ends (step, round). All optional; none changes a design.
  const std::atomic<bool>* cancel = nullptr;
  std::function<void(const CarveFrameEvent&)> on_frame;
  std::function<void(int step, int round)> on_round;
  // TEST ONLY (test_carve_redo_check_code): called in place of every full check's analyze_job (a step's end and, with
  // check_frames "every_frame", each frame); its result or its throw is the check's, so a test can give each
  // check_code its cause on the redo path. Empty: the check itself.
  std::function<AnalyzeJobResult()> check_stand_in;

  // ── THE PREVIEW'S GRID (stage 7 step 12b; to_carve_grid.inc) ──
  // `carve.role`: recorded in carve.json; only a preview may take a fallback.
  CarveRole role = CarveRole::Final;
  // `carve.resolution_fallback` (a preview only; 0 = absent, off): the app sends the chosen Quality's resolution.
  // If the job's setup at its own `resolution` is refused because a load, anchor or kept region falls under the
  // job's 16-cube floor there (carve_grid_refusal), the setup is tried one step finer at a time up to this value and
  // the carve runs at the first that passes; the log says so and carve.json records `resolution_used`. Without it a
  // refused resolution is refused as today. Refused on a final, and when not above `resolution` or above 512.
  // It also names the FINAL grid of a preview that runs coarser (TOSolver's 12-10 ruling: a preview step, the
  // "Whole path alongside" final's step and the redo of it weigh the same): a made main blob is pushed out one cube
  // of the final grid (a length), and a made start without a reference file is measured against the same seed's
  // start made on the final grid and moved onto the preview's (ref_final_grid.fill.f32; carve.json
  // "ref_final_grid"), as Acoarse's reference was. A redo of such a preview remakes that start on its own grid.
  // And every full check of such a preview (the start's, each step's end, a checked frame) runs at the final grid
  // (TOSolver's 12-10 ruling: the coarse grid's own check reads about 1.5x too strong); the frames between step ends
  // carry the run's own estimate x the latest calibration (the final grid's check over the run's own reading of the
  // same shape). carve.json records "check_resolution" and each step's "about_scale".
  int resolution_fallback = 0;
  // THE MOVE ACROSS GRIDS (set by carve_redo_job: a redo from a coarser preview). When the start (`fill`) is on
  // another grid than this job's, it is moved onto this grid by signed distance with this grid's own kept zone
  // (carve_fill_to_grid; the Python's resample_fill.py) instead of being refused, and written as moved.fill.f32. The
  // reference is then the start made on this grid from `move_ref_seed` (the input run's made start: the same blob
  // on both grids, so a step's weight means what the final path's means), or, for a file start (-1), the reference
  // file moved the same way. His drawn parts are written for `move_run_dir` (the redo's own run): the input run's
  // were drawn on its own grid's kept cubes. A start on this job's grid is read exactly as before.
  bool move_across_grids = false;
  int move_ref_seed = -1;
  std::string move_run_dir;
  // TEST ONLY (--move-only, the move's check against the Python's resample_fill.py): `fill` moved onto this job's
  // grid, written as moved.fill.f32 (+ sidecar) to the output folder, and nothing else (no start, no check, no carve).
  bool move_only = false;

  // Set by carve_redo_job (below) only; a path leaves them as they are.
  int step_base = 0;           // the steps are numbered from this (a redo of path step k is step k)
  bool split_before = false;   // the input path split before this step: no step here is its first split
  struct Redo {                // the redo's pick (empty input_run: not a redo)
    std::string input_run;     // input.run
    int input_start = 0;       // input.start
    int input_step = -1;       // input.step
    int input_round = -1;      // input.round; -1 = "end"
    double picked_grams = -1.0, picked_margin = -1.0;  // the picked frame's numbers, as the input run wrote them
    std::string picked_grams_is, picked_margin_is;
    double picked_share = -1.0;  // ... and its weight (a share of the start's), the match's measure when its grams are "about"
  } redo;
};

struct CarveJobResult {
  std::string summary_path;  // carve.json
};

// Carve `job` (a minimize_plastic job) into `out_dir`. Throws JobError for a job, fill or reference
// it cannot use.
// HOW A STEP ENDS, the one switch point (to_carve.inc): `options`' step rule turned into the level set's own
// settings in `o.plsm` (`h`, the solve cube in mm, for the log line), its numbers appended to carve.json's `json`.
// settled10 with the calm surface off on plastic moves: the per-round rule, the skin's slope held by rescaling
// every coefficient (PlsmOptions::careful_rescale, a re-fit only as the backstop, 10c's rule on its two moves) and
// the gentle asymptotes (4 move boxes) when the job sends 0; with the calm surface on, or remove only: as before.
struct MinimizePlasticOptions;
void carve_step_end(const CarveOptions& options, double h, MinimizePlasticOptions& o, std::string& json);

CarveJobResult carve_job(const JobDescription& job, const std::string& job_dir,
                         const std::string& out_dir, const MaterialLibrary& materials,
                         const SettingsRules& rules, const CarveOptions& options);

// THE REDO (stage 7 step 7, "Exact shape: Picked step only"; the job mode `carve_redo`, B2). The input is named
// by run, start, step and round, never by a file path: the run's files are found under
// `<runs_dir>/<input.run>/start<input.start>/` (its carve.json, its saved step designs and its frames). ONE step,
// the careful way (settled10, today's probe): step `input.step` redone at that step's weight, from the step
// before's end design exactly (rung<k-1>.fill.f64), or from the start for step 0, with the input run's own recipe
// (its carve.json "recipe": the ladder, the reference, the settle numbers, the frame spacing, the threads).
// `settle_set` / `snap_set`: the redo's own --settle / --snap numbers in place of the input run's. A Generative
// Design (remove only) run is refused: its frames are final as they go. THE TARGET GRID IS THE JOB'S ROOT
// `resolution` (step 12b): when the preview ran coarser, the step before's design is moved onto this grid by signed
// distance with this grid's own kept zone (CarveOptions::move_across_grids; written as moved.fill.f32 beside the
// redo), and the step's weight is measured against the input run's start made on this grid from its own seed (the
// same blob on both grids); a preview on a finer grid than the job's is refused.
// THE MATCH: a pick at the step's end takes the redone step's end; a pick between step ends takes the redone frame
// whose printed grams are nearest the picked frame's when those were checked (every redone frame then gets its own
// full check, step 8, so its grams are measured), else the one whose weight share is nearest (the run's "about"
// grams read 3-4 % under the check), ties to the nearest round. The matched frame is checked; `passes` is false, with the reason, when it holds under the
// job's safety margin or its kept parts are not all in one printed body. When the matched frame's full check gives
// no reading, the redo's record says why in "check_code" (right after "reason"; absent when the check read), decided
// as the finish's is (carve_words.hpp section 3; release 30, the reviewer 12-13): "free_space" (the reason is "Free
// space, then run again" alone), "out_of_memory", "check_shape_unusable" or "engine_fault" (no strength sentence);
// passes is then false. Writes to
// `<runs_dir>/<run_id>/start<input.start>/`: the redone step's files (rung<k>.*, numbered as the path's step k),
// its frames, and carve.json with mode "carve_redo", preview_run = input.run, the input, the match and passes;
// one `REDO ...` line on stdout. His drawn parts are the input run's (not written again).
struct CarveRedoAsk {
  std::string runs_dir, run_id;
  CarveOptions::Redo input;
  bool settle_set = false, snap_set = false;
  double settle_cubes = 0.023717;
  int settle_rounds = 10, settle_cap = 300, snap_every = 5;
  int threads = -1;  // -1: the input run's own
  bool frames_stl = false;  // TEST ONLY
  // Stage 7 step 15: the app's live run (CarveOptions').
  const std::atomic<bool>* cancel = nullptr;
  std::function<void(const CarveFrameEvent&)> on_frame;
  std::function<void(int step, int round)> on_round;
  // TEST ONLY (test_carve_redo_check_code): CarveOptions::check_stand_in for the redone step's checks.
  std::function<AnalyzeJobResult()> check_stand_in;
};
CarveJobResult carve_redo_job(const JobDescription& job, const std::string& job_dir, const MaterialLibrary& materials,
                              const SettingsRules& rules, const CarveRedoAsk& ask);

// ── THE PREVIEW'S GRID (stage 7 step 12b; to_carve_grid.inc), the pieces the carve and the finish share ──────────
// The refusal of the grid keys, or "" when they may run: `resolution_fallback` (0 = absent) on a final, not above
// `resolution`, or above 512.
std::string carve_grid_keys_refusal(CarveRole role, int resolution, int resolution_fallback);
// True when `what` (a job setup's refusal) is one a finer grid can clear: a load, anchor or kept region under the
// job's 16-cube floor at this resolution (a split region's sliver floor; a load's or the anchors' faces that tag no
// cube). `region` (when given) gets the region and its count, for the log. False for every other refusal.
bool carve_grid_refusal(const std::string& what, std::string* region);
// THE FALLBACK'S STEPS: `try_at(r)` sets the job up at resolution r and returns "" when it passes, else its refusal.
// From `asked` one step finer at a time up to `fallback`, the first that passes is used; a refusal that is not a
// grid refusal is thrown as it is (JobError); every one refused up to `fallback` is thrown naming the range and the
// last refusal. `fallback` 0 (absent): only `asked` is tried, and its refusal is thrown as it is.
struct CarveGridWalk {
  int asked = 0, used = 0;
  struct Refused {
    int resolution = 0;
    std::string region;  // carve_grid_refusal's region
  };
  std::vector<Refused> refused;
};
CarveGridWalk carve_walk_resolution(int asked, int fallback, const std::function<std::string(int)>& try_at);
// THE MOVE ACROSS GRIDS (the Python's resample_fill.py, as the coarse study's Arefine and "Finish it" used it): a
// fill (0..1 per cube of `from`, index i + nx (j + ny k)) moved onto `to`, any two grids of one job:
//   1 the fill to a signed distance f in mm on `from`: inside its own skin band (0 < fill < 1) f = (0.5 - fill) h;
//     elsewhere the exact Euclidean distance between cube centres to the other side (fill >= 0.5 is the body),
//     shifted half a cube to the skin;
//   2 f read at every cube centre of `to` (trilinear; beyond `from`'s outer centres, its edge values);
//   3 the fill there = clamp(0.5 - f / h_to, 0, 1), the same rule at the target's own cube size;
//   4 THAT GRID'S OWN KEPT ZONE: every `kept` cube (to-indexed) 1, every cube not `allowed` 0.
// Only the geometry of `from` and `to` is read (nx, ny, nz, spacing, origin). `info` (when given) gets the design
// volumes (mm^3, the fills' sums times the cube volume) before and after, and the body cubes (fill >= 0.5) after.
struct CarveMoveInfo {
  double volume_from_mm3 = 0.0, volume_to_mm3 = 0.0;
  std::size_t body_cubes = 0, kept_cubes = 0;
};
std::vector<double> carve_fill_to_grid(const VoxelGrid& from, const std::vector<double>& fill, const VoxelGrid& to,
                                       const std::vector<char>& allowed, const std::vector<char>& kept,
                                       CarveMoveInfo* info = nullptr);

// THE FINISH ON THE PICK (stage 7 step 12; the job mode `carve_finish`, B2; to_carve_finish.inc, the geometry in
// fine_finish.hpp). The input is named by run, start, step and round (`input.*`), never by a file path: a frame
// of a run under `<runs_dir>/<input.run>/start<input.start>/`. A step's END (input.round "end"): rung<k>.stl, the
// file the step shipped, and rung<k>.fill.f64, its design; the grams kept are its checked grams. A frame BETWEEN a
// step's ends (input.round a number): its design read back from frames.bin and meshed at 0.5, as the run's own
// frame check meshes it; the grams kept are the frame's (checked, or the run's estimate). In order:
//   1 the input to the fine grid (a quarter of a solve cube, about 0.53 mm at Fast), around the file and every
//     kept cube; each pass after reads the last pass's file back (its exact distance);
//   2 THE REJOIN (his save fix): a kept part the step's file lost, or left apart from the body, is put back from
//     his drawn part inside its kept cubes, then joined by the step's own design around it: face to face at its
//     0.5 level, else through the design's own edge and corner joins (rods one cube thick);
//   3 the tube re-skin when `finish.tubes` (Round tube members);
//   4 L1 smoothing and the exact wall cut (fine::WallCut);
//   5 Rounded edges (`finish.round_box`: "floor", "walls", "off"; fine::RoundBox, radius fine::round_box_mm);
//   6 E1's chain: his keep regions as drawn and his Keep clears cut exactly (Manifold), welded as written; a file
//     the cut leaves not clean is meshed again through the fine grid;
//   7 THE FILE CHECK ON EVERY KEPT PART: each kept part present AND joined IN THE FILE (the file read, not the
//     field), what his drawn parts rejoined, and what still falls off;
//   8 the full strength check; the printed grams matched to the step's own checked grams within 0.5 % (the last
//     pass run again aimed at the miss, at most three times).
// `passes` is false, with the reason, when a kept part is missing or loose in the file, the check holds under the
// job's safety margin, or the file is not clean; such a file is never offered. When the check gives no reading,
// carve.json's "check_code" says why (carve_words.hpp section 3; release 30): "free_space", "out_of_memory",
// "check_shape_unusable" or "engine_fault"; passes is then false and carve.json is still written (with free_space
// the big files are given back first: finished.stl and finished_check/ removed, no finished.fill.f64 and no
// design.bin; the reason is "Free space, then run again"). A carve.json that cannot be written ends the finish with
// "Free space, then run again" (CarveScreenError). Writes to
// `<runs_dir>/<run_id>/start<input.start>/`: finished.stl, finished.fill.f64 (+ .json), finished_check/, and
// carve.json with mode "carve_finish", the input, every kept part, passes and the reason; one `FINISH ...` line
// on stdout.
// STEP 12B, A FRAME OF A PREVIEW ON A COARSER GRID (the input run's carve.json: role "preview", resolution_used below
// this job's resolution): "Finish it" moves the frame onto `grid_resolution`'s grid (the job's root resolution when
// 0; never under the preview's) by signed distance with that grid's own kept zone (carve_fill_to_grid), meshes it at
// 0.5 there, checks it, keeps those grams, and runs the finish above. "Keep it as it is" (`keep_as_is`) keeps the
// frame's own surface (the step's file, or the frame meshed on the preview's grid): no rejoin, no smoothing, no
// tubes, no Rounded edges; the wall cut alone (fine::WallCut without L1), his drawn parts welded, the file check on
// every kept part and the full check on the job's own grid; no grams matched. Refused: `keep_as_is` on a final frame
// (or a preview on the job's own grid), with `tubes` or `grid_resolution`; `grid_resolution` other than the job's for
// a final frame. carve.json's input records "frame" (the input run's role), "resolution_used" and the picked
// frame's own numbers; "finish" records keep_as_is, the grid and the check's grid, and "moved".
struct CarveFinishAsk {
  std::string runs_dir, run_id;
  CarveOptions::Redo input;         // input.run, input.start, input.step, input.round (-1 = "end")
  bool keep_as_is = false;          // finish.keep_as_is
  int grid_resolution = 0;          // finish.grid_resolution; 0 = the job's root resolution
  bool tubes = false;               // finish.tubes
  std::string round_box = "floor";  // finish.round_box: "floor", "walls", "off"
  int threads = 0;                  // the finish's threads (0: the machine's cores, at most 8); the bytes never change
  bool keep_stages = false;         // TEST ONLY: each stage's own file written too (stage_<name>.stl)
  bool no_thin = false;             // TEST ONLY (--finish-no-thin): the weld's input not thinned first (mesh_thin.hpp)
  bool whole_weld = false;          // TEST ONLY (--finish-whole-weld): the whole file welded, not near the keeps only
  // TEST ONLY (test_carve_check_code): called in place of the full check's analyze_job; its result or its throw is
  // the check's, so a test can give each check_code its cause. Empty: the check itself.
  std::function<AnalyzeJobResult()> check_stand_in;
};
CarveJobResult carve_finish_job(const JobDescription& job, const std::string& job_dir, const MaterialLibrary& materials,
                                const SettingsRules& rules, const CarveFinishAsk& ask);

// THE JOB MODES (stage 7 step 9; to_carve_job.inc; the keys in stage-7-app-plan.md section B2, parsed and checked by
// parse_job into JobDescription::carve). `topopt-cli run <job.json> --runs DIR` with mode "carve_path",
// "carve_redo" or "carve_finish" runs the carve the dev doors run, the keys mapped one to one:
//   carve_path   -> carve_job, one start after another (carve.start_seeds; Topology Optimization the main blob
//                   once), into <runs>/<carve.run>/start<seed>/: carve.rungs, carve.step_end (B2's "preview10" is
//                   CarveStepEnd::Net10), carve.settle, carve.snap_every, carve.check_frames; Generative Design is
//                   remove only;
//   carve_redo   -> carve_redo_job (input.*, carve.settle, carve.snap_every);
//   carve_finish -> carve_finish_job (input.*, finish.tubes, finish.round_box, finish.grid_resolution).
// The FRAME, REDO and FINISH lines go to stdout as the engine makes them, then one CARVE line (run, mode, process,
// role, state, starts, passes, setup_hash). Inputs are named by run, start, step and round, never by a file path.
// Before anything runs: the run id must be new in the runs folder; a redo's input must be a Topology Optimization
// preview on this grid, a finish's a final frame (a final path's or a redo's), a final's preview a preview with
// the same process, seeds and steps; and their setup_hash (job_setup_hash) must be this job's, else "the setup
// changed since this preview". The run's record, <runs>/<carve.run>/run.json, is written before the first start
// and at the end (and goes into each start's carve.json as "job"): run, mode, process, role, exact, step_end,
// check_frames, soft_floor, resolution and resolution_used, setup_hash, the pairing (preview_run, input,
// input_frame), every start's seed, kind and state, the run's state, and a redo's or finish's passes and reason.
// A start that fails is recorded and the next one runs; throws JobError when the job is refused or no start made
// a result.
struct CarveModeAsk {
  std::string runs_dir;  // the project's runs folder (the worker's --runs; the iPad bridge passes its own)
  int threads = 0;       // > 0: the solver's threads (topopt-cli --threads); 0: each engine's own default
  // STAGE 7 STEP 15 (the engine half). `resume`: carry on the STOPPED run `carve.run` (carve_run_state "stopped"; a
  // carve_path only): its finished starts are kept, a start stopped after a step end carries on from it
  // (CarveOptions::resume), a start with none runs from its beginning. The job must be the run's own (its setup
  // fingerprint). `cancel` (read once a round), `on_frame`, `on_round`: CarveOptions'.
  bool resume = false;
  const std::atomic<bool>* cancel = nullptr;
  std::function<void(const CarveFrameEvent&)> on_frame;
  std::function<void(int start_seed, int step, int round)> on_round;
  // TEST ONLY (test_carve_check_code): a carve_finish's CarveFinishAsk::check_stand_in.
  std::function<AnalyzeJobResult()> finish_check_stand_in;
  // TEST ONLY (test_carve_redo_check_code): a carve_redo's CarveRedoAsk::check_stand_in.
  std::function<AnalyzeJobResult()> redo_check_stand_in;
};
struct CarveModeResult {
  std::string run_json;                // <runs>/<carve.run>/run.json
  std::vector<std::string> summaries;  // each start's carve.json that was made
  std::string state;                   // "done" (at least one start made its result), "cancelled", "failed"
  bool passes = true;                  // carve_redo / carve_finish: the result passes (B2)
  int failed_starts = 0;
  bool cancelled = false;              // the cancel flag was seen: run.json says "cancelled"; nothing is thrown
  bool resumed = false;                // a stopped run carried on
};
CarveModeResult carve_mode_job(const JobDescription& job, const std::string& job_dir, const MaterialLibrary& materials,
                               const SettingsRules& rules, const CarveModeAsk& ask);

// A RUN'S STATE, FROM ITS FILES ALONE (stage 7 step 15): "none" (no run.json), "done", "cancelled", "failed", or
// "stopped": its record says it was running (nothing is running it now: the caller does not ask about a run it is
// running) and a carve_path start kept work to carry on from (a finished start, or a step end), so
// carve_mode_job with `resume` carries it on. A stopped redo or finish has no step end to carry on from: "failed"
// (run it again).
std::string carve_run_state(const std::string& runs_dir, const std::string& run);

// HOW MUCH MEMORY ONE CARVE RUN TAKES, in GB of 2^30 bytes (TOSurface 12-12, measured): it goes with the grid's
// cubes (nx*ny*nz after the design box pads the part's grid), not with the resolution: 0.25 GiB + 9 KiB a cube, at
// least 0.5 GiB (the measured peak with a margin of at least 1.21x; the finish takes less than its carve). Its
// starts run one after another, so they do not add.
double carve_memory_gb_for_cubes(long long cubes);
// The grid a carve of `job` runs on (carve_job's own setup up to its grid: the part imported from job_dir, no
// solve). Throws JobError when the part does not import or the job does not set up.
struct CarveGridSize {
  int nx = 0, ny = 0, nz = 0;
  long long cubes = 0;
  double spacing_mm = 0.0;
};
CarveGridSize carve_grid_size(const JobDescription& job, const std::string& job_dir);
// The job's own grid, at its root resolution: the figure to check before a run.
double carve_memory_estimate_gb(const JobDescription& job, const std::string& job_dir);
// When only the resolution is known: a cube-shaped grid (resolution^3 cubes). A part with a large design box can
// pass it; a slim part takes far less. Prefer the job's own figure.
double carve_memory_estimate_gb(int resolution);

}  // namespace topopt
