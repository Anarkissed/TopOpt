// TO stage 5, section 7: THE FAILURE NOTICE (his yes 2026-11-29, "Yes, opens by
// itself"; stage-5-faster-solves.md section 7). Checks:
//   * the catalogue: his approved words, a title of 5 words or fewer, positive
//     words (no "don't/can't/not"), one entry per code;
//   * every refusal reason maps to its code (step 1: a version refused for a
//     reason other than strength never reads as "not strong enough");
//   * the block: the measured size fills the fix, and a fix with no size still
//     reads; "Show me" only when there is a place;
//   * the note: used only for the exception that carries its message;
//   * report.json: a refused version carries the block, an accepted one never
//     does (a run with no refused version writes the same bytes);
//   * the solver's places: an unheld load's box is its loose piece's box, and a
//     stalled solve's box is the weakly held area, not the whole part; the place is
//     taken once, and a solve that passes leaves none.

#include "topopt/failure_notice.hpp"
#include "topopt/fea.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/report.hpp"
#include "topopt/voxel.hpp"

#include "fea/fea_matfree.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace topopt;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                           \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(cond)) {                                                 \
      ++g_failures;                                                \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                              \
  } while (0)

namespace {

int words(const std::string& s) {
  int n = 0;
  bool in = false;
  for (char c : s) {
    const bool w = !std::isspace(static_cast<unsigned char>(c));
    if (w && !in) ++n;
    in = w;
  }
  return n;
}

bool has(const std::string& s, const std::string& t) { return s.find(t) != std::string::npos; }

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// A block on the floor (k < 4) and a cube (i 8..13, j 3..8, k 9..13) above it.
// `neck`: joined to the block by one column of voxels at `neck_e` (else floating
// in the 1e-9 void). The cube is pressed sideways on its top.
struct Case {
  VoxelGrid g;
  std::vector<double> E;
  std::vector<DirichletBC> bcs;
  std::vector<NodalLoad> loads;
};

Case make(bool neck, double neck_e) {
  Case c;
  c.g.nx = 24; c.g.ny = 12; c.g.nz = 16;
  c.g.spacing = 1.0;
  c.g.origin = Vec3{0.0, 0.0, 0.0};
  c.g.tags.assign(static_cast<std::size_t>(c.g.nx) * c.g.ny * c.g.nz, VoxelTag::Interior);
  c.E.assign(c.g.tags.size(), 1e-9 * 1000.0);
  for (int k = 0; k < c.g.nz; ++k)
    for (int j = 0; j < c.g.ny; ++j)
      for (int i = 0; i < c.g.nx; ++i) {
        const bool block = k < 4;
        const bool cube = i >= 8 && i < 14 && j >= 3 && j < 9 && k >= 9 && k < 14;
        const bool col = neck && i == 10 && j == 5 && k >= 4 && k < 9;
        if (block || cube) c.E[c.g.index(i, j, k)] = 1000.0;
        if (col) c.E[c.g.index(i, j, k)] = neck_e;
      }
  for (int j = 0; j <= c.g.ny; ++j)
    for (int i = 0; i <= c.g.nx; ++i)
      for (int d = 0; d < 3; ++d) c.bcs.push_back({fea_node_index(c.g, i, j, 0), d, 0.0});
  for (int j = 3; j <= 9; ++j)
    for (int i = 8; i <= 14; ++i) c.loads.push_back({fea_node_index(c.g, i, j, 14), 0, 0.002});
  return c;
}

}  // namespace

int main() {
  // ---- The catalogue: his words.
  {
    std::set<std::string> codes;
    int n = 0;
    for (const FailureWords& w : kFailureCatalogue) {
      ++n;
      codes.insert(w.code);
      CHECK(words(w.title) >= 1 && words(w.title) <= 5, w.code);
      CHECK(std::string(w.cause).size() > 0 && std::string(w.fix).size() > 0, w.code);
      for (const std::string t : {std::string(w.title), std::string(w.cause), std::string(w.fix)}) {
        const std::string l = " " + lower(t) + " ";
        CHECK(!has(l, "don't") && !has(l, "can't") && !has(l, " not ") && !has(l, "cannot"),
              (std::string("positive words: ") + w.code).c_str());
      }
    }
    // Release 29 (F1/F2, "not held"): not_held, moves_too_far, anchor_line and
    // kept_part_loose joined the 15.
    CHECK(n == 19 && codes.size() == 19, "19 codes, each once");
    const FailureWords* kp = failure_words("kept_part_loose");
    CHECK(kp != nullptr && std::string(kp->title) == "Join your protected face" &&
              std::string(kp->cause) ==
                  "One protected face ended up on a piece that doesn't touch any anchor face, "
                  "so nothing holds it." &&
              std::string(kp->fix) == "Pick a heavier version, or add an anchor on that piece." &&
              !kp->show_me,
          "kept_part_loose reads as ruled");
    CHECK(failure_code_for_rejection(
              "not held: one of your kept parts is not joined to the part") == "kept_part_loose",
          "the kept-part reason maps to kept_part_loose");
    const FailureWords* al = failure_words("anchor_line");
    CHECK(al != nullptr && std::string(al->title) == "Widen the anchor" &&
              std::string(al->cause) == "This part touches its anchors only along one line." &&
              std::string(al->fix) == "Anchor a face, or add a second anchor." && !al->show_me,
          "anchor_line reads as ruled");
    CHECK(failure_code_for_rejection(
              "not held: the part touches its anchors only along a line, so it can turn") ==
              "anchor_line",
          "the hinge reason maps to anchor_line");
    const FailureWords* nh = failure_words("not_held");
    CHECK(nh != nullptr && std::string(nh->title) == "Anchor this part" &&
              std::string(nh->cause) ==
                  "This part doesn't touch any anchor face, so nothing holds it." &&
              std::string(nh->fix) == "Add an anchor on it, or join it to an anchored piece.",
          "not_held reads as ruled");
    const FailureWords* mf = failure_words("moves_too_far");
    CHECK(mf != nullptr && std::string(mf->title) == "Check the anchors" &&
              std::string(mf->cause) ==
                  "Under its load this part moves more than ten times its own size." &&
              std::string(mf->fix) == "Hold it with a larger anchor, or lower the load.",
          "moves_too_far reads as ruled");
    CHECK(failure_code_for_rejection("not held: the part reaches no anchor") == "not_held" &&
              failure_code_for_rejection("not held: a loaded piece reaches no anchor") ==
                  "load_unheld" &&
              failure_code_for_rejection("not held: the part moves more than ten times its "
                                         "own size under the load") == "moves_too_far",
          "the three not-held reasons map to their codes");
    CHECK(failure_code_for_rejection(
              "Scenario “Side”: not held: a loaded piece reaches no anchor") ==
                  "load_unheld" &&
              failure_code_for_rejection(
                  "Scenario “Side”: not held: the part reaches no anchor") == "not_held",
          "a not-held reason under a scenario's name maps to the same code");
    const FailureWords* w = failure_words("load_unheld");
    CHECK(w != nullptr && std::string(w->title) == "Join this piece" &&
              std::string(w->cause) ==
                  "This loaded piece doesn't touch any anchor face, so nothing holds it." &&
              std::string(w->fix) == "Join it to the rest of the part, or add an anchor on it.",
          "load_unheld reads as he approved it");
    CHECK(failure_words("not_strong_enough") == nullptr,
          "the existing pop-ups keep their own words (no catalogue entry)");
  }
  // ---- Step 1: each refusal reason maps to its code.
  {
    CHECK(failure_code_for_rejection(kRungInfeasibleReason) == "version_path_lost", "infeasible");
    CHECK(failure_code_for_rejection(kLoadPathNotConnectedReason) == "version_path_lost", "not connected");
    CHECK(failure_code_for_rejection(kRungDivergedReason) == "version_ran_away", "diverged");
    CHECK(failure_code_for_rejection(kRungTimeBudgetReason) == "version_too_slow", "time budget");
    CHECK(failure_code_for_rejection(kRungNonConvergentReason) == "solve_stalled", "non-convergent");
    CHECK(failure_code_for_rejection(kLoadUnheldReason) == "load_unheld", "unheld");
    CHECK(failure_code_for_rejection(kMarginBelowRequiredReason) == "not_strong_enough", "margin");
    CHECK(failure_code_for_rejection(kAnchorDetachedReason) == "anchor_let_go", "anchor detached");
    CHECK(failure_code_for_rejection(scenario_unheld_reason("Side")) == "version_path_lost",
          "a scenario's load let go");
    CHECK(failure_code_for_rejection("").empty(), "an accepted version has no code");
    const std::string light = scenario_too_light_reason({{"Main", 1000.0}, {"Tap", 1.0}});
    CHECK(!light.empty() && failure_code_for_message(light) == "scenario_too_light",
          "a too-light scenario is recognised by its own words");
  }
  // ---- The block.
  {
    FailurePlace none;
    const std::string a = failure_json("path_severed", none, "", 4.0);
    CHECK(has(a, "\"fix\": \"Make it 4 mm or smaller, or move it aside.\""), "the measured size fills the fix");
    const std::string b = failure_json("path_severed", none, "");
    CHECK(has(b, "\"fix\": \"Make it smaller, or move it aside.\""), "with no size the fix still reads");
    CHECK(has(b, "\"show_me\": false") && !has(b, "\"place\""), "no place: no Show me");
    FailurePlace p;
    p.faces = {3, 7};
    p.load_and_anchors = true;
    const std::string c = failure_json("path_severed", p, "engine words");
    CHECK(has(c, "\"show_me\": true") && has(c, "\"faces\": [3, 7]") &&
              has(c, "\"load_and_anchors\": true") && has(c, "\"detail\": \"engine words\""),
          "a place: Show me, the faces, the loads and anchors, the detail");
    CHECK(failure_json("not_strong_enough", none, "") == "{\"code\": \"not_strong_enough\"}",
          "an existing pop-up's code carries the code only");
    CHECK(has(failure_json_for_rejection(kRungInfeasibleReason, none), "\"load_and_anchors\": true"),
          "a version that let go of the load shows the loads and anchors");
  }
  // ---- The note.
  {
    failure_note("no_force", "the declared load case produced NO external load");
    CHECK(failure_note_for("run: the declared load case produced NO external load — group 0").code == "no_force",
          "the note labels the exception that carries its message");
    CHECK(failure_note_for("something else entirely").code.empty(),
          "the note never labels a different failure");
  }
  // ---- report.json: refused versions only.
  {
    JobReport rep;
    rep.material = "PLA";
    VariantReport ok;
    ok.accepted = true;
    rep.variants.push_back(ok);
    const std::string clean = job_report_json(rep);
    CHECK(!has(clean, "\"failure\""), "no refused version: no failure block anywhere");
    VariantReport bad;
    bad.accepted = false;
    bad.rejection_reason = kRungDivergedReason;
    rep.rejected.push_back(bad);
    const std::string with = job_report_json(rep);
    CHECK(has(with, "\"failure\": {\"code\": \"version_ran_away\", \"title\": \"Choose a smaller weight saving\""),
          "a diverged version carries its own reason, in his words");
  }
  // ---- The solver: an unheld load's box is its loose piece.
  {
    const Case c = make(/*neck=*/false, 0.0);
    fea_matfree_reset_mg_stagnation_latch();
    bool unheld = false;
    FailurePlace pl;
    try {
      FeaAnchorBySupportOnly rule;
      fea_solve_mgcg_matfree(c.g, c.E, 0.39, c.bcs, c.loads, 1e-8, 20000, nullptr, nullptr, nullptr);
    } catch (const FeaLoadUnheld& e) {
      unheld = true;
      pl = e.place;
    }
    CHECK(unheld, "the floating pressed cube is refused (FeaLoadUnheld)");
    CHECK(pl.has_box && pl.lo[0] == 8 && pl.lo[1] == 3 && pl.lo[2] == 9 && pl.hi[0] == 14 &&
              pl.hi[1] == 9 && pl.hi[2] == 14,
          "its box is the cube's box, in mm");
    std::printf("unheld box: [%.0f %.0f %.0f] - [%.0f %.0f %.0f]\n", pl.lo[0], pl.lo[1], pl.lo[2],
                pl.hi[0], pl.hi[1], pl.hi[2]);
    const FailurePlace t1 = fea_take_failure_place();
    const FailurePlace t2 = fea_take_failure_place();
    CHECK(t1.has_box && t1.lo[2] == 9, "the place is taken once by the refusing caller");
    CHECK(t2.empty(), "and a second reader gets nothing");
  }
  // ---- The solver: a stalled solve's box is the weakly held area.
  {
    const Case c = make(/*neck=*/true, 1e-3 * 1000.0);
    bool stalled = false;
    FailurePlace pl;
    try {
      fea_solve_cg_matfree(c.g, c.E, 0.39, c.bcs, c.loads, 1e-14, 400, nullptr, nullptr, nullptr);
    } catch (const SolverNonConvergence& e) {
      stalled = true;
      pl = e.place;
    }
    CHECK(stalled, "the cube on a soft neck does not settle in 400 iterations");
    std::printf("stall box: [%.0f %.0f %.0f] - [%.0f %.0f %.0f]\n", pl.lo[0], pl.lo[1], pl.lo[2],
                pl.hi[0], pl.hi[1], pl.hi[2]);
    const bool covers_neck = pl.has_box && pl.lo[0] <= 10 && pl.hi[0] >= 11 && pl.lo[1] <= 5 &&
                             pl.hi[1] >= 6 && pl.lo[2] <= 8 && pl.hi[2] >= 5;
    const double vol = (pl.hi[0] - pl.lo[0]) * (pl.hi[1] - pl.lo[1]) * (pl.hi[2] - pl.lo[2]);
    CHECK(covers_neck, "the stall box holds the soft neck");
    CHECK(vol < 0.25 * 24 * 12 * 16, "and is a small part of the whole grid");
    fea_take_failure_place();
    // A solve that passes leaves no place behind.
    const Case ok = make(/*neck=*/true, 1000.0);
    fea_solve_cg_matfree(ok.g, ok.E, 0.39, ok.bcs, ok.loads, 1e-6, 20000, nullptr, nullptr, nullptr);
    CHECK(fea_take_failure_place().empty(), "a solve that passes leaves no place");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
