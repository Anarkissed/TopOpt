// TO stage 5, section 7: THE FAILURE NOTICE (his yes 2026-11-29: "Yes, opens by itself").
//
// One reason per failure, carried end to end. A run that cannot finish, and every
// version the ladder refuses, carries a `failure` block in report.json:
//   {"code", "title", "cause", "fix", "show_me", "place", "detail"}
// The app (#362) shows it as ONE centred pop-up: the title, the cause, "Try this:"
// and the fix, and "Show me" when there is a place. The WORDS below are the ones he
// approved (stage-5-faster-solves.md section 7): change them only on his word.
// His rules for them: positive words (no "don't/can't"); a title of 5 words or
// fewer; the fix names the edit to the model; never a face number on screen
// ("Show me" shows the place as a picture).
//
// Codes the existing pop-ups already word ("Not strong enough to print", "No print
// file passed the final check", the nozzle advice) carry the code only: the app
// keeps its own words for them.
//
// Header-only on purpose: the CLI and the solver both use it, with no link change.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

namespace topopt {

// Where "Show me" points. Empty = nothing to show.
struct FailurePlace {
  std::vector<int> faces;         // part face ids (the app draws them; never shown as numbers)
  bool load_and_anchors = false;  // the job's own loads and anchors
  bool has_box = false;           // a box in model mm
  double lo[3] = {0.0, 0.0, 0.0};
  double hi[3] = {0.0, 0.0, 0.0};
  bool empty() const { return faces.empty() && !load_and_anchors && !has_box; }
};

struct FailureWords {
  const char* code;
  const char* title;  // 5 words or fewer
  const char* cause;  // what happened, one sentence
  const char* fix;    // "Try this:" -- "{mm}" is filled with a measured size
  bool show_me;       // the code can carry a place
};

// THE CATALOGUE: his approved words, word for word (section 7's two tables).
inline constexpr FailureWords kFailureCatalogue[] = {
    // Step 1: versions refused for a reason other than strength.
    {"version_path_lost", "Choose a smaller weight saving",
     "At this weight saving the design let go of the load.",
     "Choose a smaller weight saving, or add an anchor nearer the load.", true},
    {"version_ran_away", "Choose a smaller weight saving",
     "At this weight saving the design's maths ran away.",
     "Choose a smaller weight saving.", false},
    {"version_too_slow", "Lower the detail level",
     "This version ran far slower than the first, so it was stopped.",
     "Lower the detail level, or choose a smaller weight saving.", false},
    // Steps 2 to 4: every way a run can fail.
    {"model_unreadable", "Re-export as a solid",
     "This file holds surfaces only, or its skin has gaps.",
     "Export it again from Shapr3D as a solid body (STEP or 3MF).", false},
    {"no_force", "Give this load a force", "This load is set to zero.",
     "Enter its force in the load settings.", true},
    {"face_too_small", "Pick a larger load face",
     "This load face is finer than the detail level sees.",
     "Pick a larger face, or raise the detail level.", true},
    {"anchor_too_small", "Pick larger anchor faces",
     "These anchor faces are finer than the detail level sees.",
     "Pick larger faces, or raise the detail level.", true},
    {"path_severed", "Shrink this keep-clear zone",
     "This keep-clear zone sits across the only way from the load to an anchor.",
     "Make it {mm} mm or smaller, or move it aside.", true},
    {"load_unheld", "Join this piece",
     "This loaded piece doesn't touch any anchor face, so nothing holds it.",
     "Join it to the rest of the part, or add an anchor on it.", true},
    // Release 29 (F1/F2, "not held": a piece is held only when it reaches an anchor).
    // Neither carries a place yet, so neither offers "Show me".
    {"not_held", "Anchor this part",
     "This part doesn't touch any anchor face, so nothing holds it.",
     "Add an anchor on it, or join it to an anchored piece.", false},
    {"anchor_line", "Widen the anchor",
     "This part touches its anchors only along one line.",
     "Anchor a face, or add a second anchor.", false},
    {"kept_part_loose", "Join your protected face",
     "One protected face ended up on a piece that doesn't touch any anchor face, "
     "so nothing holds it.",
     "Pick a heavier version, or add an anchor on that piece.", false},
    {"moves_too_far", "Check the anchors",
     "Under its load this part moves more than ten times its own size.",
     "Hold it with a larger anchor, or lower the load.", false},
    {"solve_stalled", "Thicken this area",
     "This area is held so loosely that the maths keeps moving.",
     "Thicken it or join it to the rest; an anchor near it also works.", true},
    {"no_material", "Choose a smaller weight saving",
     "At this weight saving too little material is left to carry the load.",
     "Choose a smaller weight saving.", true},
    {"scenario_too_light", "Raise this scenario's load",
     "This scenario is too light to shape the design.",
     "Raise its load, or remove the scenario.", false},
    {"out_of_memory", "Lower the detail level",
     "At this detail level the part needs more memory than this Mac has free.",
     "Lower the detail level, or close other apps and run it again.", false},
    {"stopped_unexpectedly", "Run it once more",
     "The run stopped before it could report why.",
     "Run it again; if it stops again, send us the report.", false},
    {"unknown", "Send us the report", "Something unexpected stopped the run.",
     "Send us the report from \"Show the details\".", false},
};

inline const FailureWords* failure_words(const std::string& code) {
  for (const FailureWords& w : kFailureCatalogue)
    if (code == w.code) return &w;
  return nullptr;
}

// The code a refused version's rejection_reason maps to (pipeline.hpp's reason
// constants, compared as text so this header stays free of the pipeline). Codes
// with no catalogue entry are the ones the existing pop-ups word.
inline std::string failure_code_for_rejection(const std::string& reason) {
  if (reason.empty()) return {};
  if (reason == "rung infeasible (load path lost)") return "version_path_lost";
  if (reason == "load path not connected") return "version_path_lost";
  if (reason == "rung diverging (objective exploded)") return "version_ran_away";
  if (reason == "iteration time budget exceeded") return "version_too_slow";
  if (reason == "the load has no path to a mount") return "load_unheld";
  // Release 29 (F1/F2): the reason alone, or after a scenario's name
  // ("Scenario “X”: not held: ...", scenario_not_held_reason).
  auto ends = [&](const char* tail) {
    const std::string t(tail);
    return reason.size() >= t.size() &&
           reason.compare(reason.size() - t.size(), t.size(), t) == 0;
  };
  if (ends("not held: the part reaches no anchor")) return "not_held";
  if (ends("not held: a loaded piece reaches no anchor")) return "load_unheld";
  if (ends("not held: the part touches its anchors only along a line, so it can turn"))
    return "anchor_line";
  if (ends("not held: one of your kept parts is not joined to the part"))
    return "kept_part_loose";
  if (ends("not held: the part moves more than ten times its own size under the load"))
    return "moves_too_far";
  if (reason.rfind("rung non-convergent", 0) == 0 ||
      reason.find("did not converge") != std::string::npos)
    return "solve_stalled";
  if (reason == "margin below required") return "not_strong_enough";
  if (reason == "anchored piece detached") return "anchor_let_go";
  if (reason.find("load has no path to its anchors") != std::string::npos)
    return "version_path_lost";  // a scenario's load let go (scenario_unheld_reason)
  return "refused_other";        // the final check and the rest: the app's own words
}

// A failure the shared library words with a fixed phrase, recognised by that
// phrase where the throw site is outside the files this change may touch (the job
// parser): scenario_too_light_reason (minimize_plastic.cpp) says "too light".
inline std::string failure_code_for_message(const std::string& what) {
  if (what.find("Scenario") != std::string::npos &&
      what.find("too light") != std::string::npos)
    return "scenario_too_light";
  return {};
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
inline std::string failure_json_string(const std::string& s) {
  std::string o = "\"";
  for (const char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(c));
          o += b;
        } else {
          o += c;
        }
    }
  }
  return o + "\"";
}

inline std::string failure_place_json(const FailurePlace& p) {
  std::string o = "{";
  bool first = true;
  auto sep = [&]() { if (!first) o += ", "; first = false; };
  if (!p.faces.empty()) {
    sep();
    o += "\"faces\": [";
    for (std::size_t i = 0; i < p.faces.size(); ++i)
      o += (i ? ", " : "") + std::to_string(p.faces[i]);
    o += "]";
  }
  if (p.load_and_anchors) { sep(); o += "\"load_and_anchors\": true"; }
  if (p.has_box) {
    sep();
    char b[200];
    std::snprintf(b, sizeof b, "\"box_mm\": [[%.3f, %.3f, %.3f], [%.3f, %.3f, %.3f]]",
                  p.lo[0], p.lo[1], p.lo[2], p.hi[0], p.hi[1], p.hi[2]);
    o += b;
  }
  return o + "}";
}

// The `failure` block (one line). `mm` < 0 = no measured size; a fix that names
// one then reads without it ("Make it smaller, or move it aside.").
inline std::string failure_json(const std::string& code, const FailurePlace& place,
                                const std::string& detail, double mm = -1.0) {
  std::string o = "{\"code\": " + failure_json_string(code);
  if (const FailureWords* w = failure_words(code)) {
    std::string fix = w->fix;
    const std::size_t at = fix.find("{mm}");
    if (at != std::string::npos) {
      if (mm >= 0.0) {
        char b[32];
        std::snprintf(b, sizeof b, "%.0f", mm);
        fix.replace(at, 4, b);
      } else {
        fix.replace(at, 11, "");  // "{mm} mm or " -> "": "Make it smaller, or move it aside."
      }
    }
    o += ", \"title\": " + failure_json_string(w->title) +
         ", \"cause\": " + failure_json_string(w->cause) +
         ", \"fix\": " + failure_json_string(fix) +
         ", \"show_me\": " + ((w->show_me && !place.empty()) ? "true" : "false");
  }
  if (!place.empty()) o += ", \"place\": " + failure_place_json(place);
  if (!detail.empty()) o += ", \"detail\": " + failure_json_string(detail);
  return o + "}";
}

// A refused version's block: its code, and "Show me" the job's loads and anchors
// when the design let go of the load and no closer place is known.
inline std::string failure_json_for_rejection(const std::string& reason,
                                              const FailurePlace& place) {
  const std::string code = failure_code_for_rejection(reason);
  FailurePlace p = place;
  if (p.empty() && (code == "version_path_lost" || code == "no_material"))
    p.load_and_anchors = true;
  return failure_json(code, p, "");
}

// ---------------------------------------------------------------------------
// THE NOTE: a throw site that knows its cause leaves a note just before it
// throws; the CLI's top-level catch reads it. The note names the message it was
// left for, and is used only when the exception that arrives CARRIES that
// message, so a note left by a failure something caught and recovered from can
// never label a later, different failure.
// ---------------------------------------------------------------------------
struct FailureNote {
  std::string code;
  std::string message;
  FailurePlace place;
  double mm = -1.0;
};

inline FailureNote& failure_note_slot() {
  static FailureNote note;
  return note;
}

inline void failure_note(const std::string& code, const std::string& message,
                         const FailurePlace& place = {}, double mm = -1.0) {
  FailureNote& n = failure_note_slot();
  n.code = code;
  n.message = message;
  n.place = place;
  n.mm = mm;
}

// The note left for `what` (the arriving exception's text), or an empty note.
inline FailureNote failure_note_for(const std::string& what) {
  const FailureNote& n = failure_note_slot();
  if (n.code.empty() || n.message.empty() ||
      what.find(n.message) == std::string::npos)
    return {};
  return n;
}

}  // namespace topopt
