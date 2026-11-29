// to_stage_switch.hpp -- TO rebuild: THE ONE TEMPORARY SWITCH of the stage in
// progress (docs/design/to-rebuild/02-plan.md section 3: a stage's new behaviour
// sits behind one switch until its gate passes; the switch and the old path are
// deleted in the same stage's close-out).
//
// SWITCHED ON BY DEFAULT 2026-11-28 (stage 2's close, the maintainer's word):
// with the environment UNSET the core runs TOPOPT_FACE_LOADS=face,
// TOPOPT_STRENGTH=size and TOPOPT_SHOWN=lower. Each keeps one plainly named OFF
// value that gives exactly the old behaviour (the old build's bytes):
// TOPOPT_FACE_LOADS=voxel, TOPOPT_STRENGTH=today, TOPOPT_SHOWN=recheck. An empty
// or unknown value means the default. Everything else in this file stays OFF
// unless set.
//
// STAGE 1 (true loads and honest results). TOPOPT_FACE_LOADS:
//   "voxel"         : the OLD behaviour everywhere (loads on the tagged voxels).
//   unset / "face"  : THE DEFAULT. Loads, pads and protection depths from the drawn face
//                     (face_loads.hpp), pads and protections in mm; a glued
//                     anchor holds the drawn face's own nodes, in a plain job
//                     and in every load scenario; the optimiser's stop rule
//                     watches the design's own stress, not the stress in the
//                     voxels a load or an anchor sits on (ledger P-15).
//   "face_spring"   : as "face", and each anchor node is held by a spring in
//                     proportion to the drawn area it stands for.
#pragma once

#include <cstdlib>
#include <string>

namespace topopt {

enum class FaceLoadMode { Voxel, Face, FaceSpring };

inline FaceLoadMode face_load_mode() {
  const char* v = std::getenv("TOPOPT_FACE_LOADS");
  if (v == nullptr) return FaceLoadMode::Face;
  const std::string m(v);
  if (m == "voxel") return FaceLoadMode::Voxel;
  if (m == "face_spring") return FaceLoadMode::FaceSpring;
  return FaceLoadMode::Face;
}

inline bool to_stage1_on() { return face_load_mode() != FaceLoadMode::Voxel; }

// STAGE 2 (a strength number that holds), written ahead of its gate.
// TOPOPT_STRENGTH:
//   "today" : the OLD strength check everywhere (one-voxel reading, solid grams).
//   "stiff" : MEASURING ARM ONLY. A voxel cut by the surface is solved at its
//             real stiffness (E x fill, not E x fill^3; ledger A-01). Alone it
//             reads 6 to 18 % low on the textbook cases, so it never ships alone.
//   unset / "size" : THE DEFAULT, the form that ships. Real stiffness AND the deciding stress read over
//             the material's length (material_length.hpp; ledger A-02), judged
//             together: never more than 5 % below the textbook at any
//             resolution (reviewer, 2026-11-26). A material with no published
//             length says so and keeps today's solve and reading whole.
//   "surface" : as "size" in everything, EXCEPT that wherever "size" falls back to
//             today's solve and one-voxel reading (a size under the switch point:
//             the whole part; thin members: those voxels) it reads the real-
//             stiffness solve at the TRUE SURFACE instead (stress_carried_to_surface,
//             shape 1; the reviewer's ruling 2026-11-27).
enum class StrengthMode { Today, Stiff, Size, Surface };

inline StrengthMode strength_mode() {
  const char* v = std::getenv("TOPOPT_STRENGTH");
  if (v == nullptr) return StrengthMode::Size;
  const std::string m(v);
  if (m == "today") return StrengthMode::Today;
  if (m == "stiff") return StrengthMode::Stiff;
  if (m == "surface") return StrengthMode::Surface;
  return StrengthMode::Size;
}

inline bool to_stage2_on() { return strength_mode() != StrengthMode::Today; }

// ONE JUDGE (stage 2, ledger R-08; the reviewer's ruling 2026-11-27, first in the
// stage because it is the number the user is shown). TOPOPT_RECHECK=fill makes the
// re-check of a finished FILE analyse each voxel's FILL (the share of the voxel
// inside the file's surface, file_fill.hpp) by the same form as the loop's
// certificate, in place of today's all-or-nothing voxels. TOPOPT_RECHECK=fill:<k>
// sets the sub-sampling (k points along each voxel edge). The default is 8, by
// measurement and the reviewer's ruling of 2026-11-27 06:34Z: at 8 the size form
// gives the certificate's number within 0.5 % on 16 textbook rows and moves under
// 0.5 % when k doubles; 4 is not enough (one row 9.6 % off). Unset = today's bytes.
// Returns 0 when off.
inline int recheck_fill_sub() {
  const char* v = std::getenv("TOPOPT_RECHECK");
  if (v == nullptr) return 0;
  const std::string s(v);
  if (s.rfind("fill", 0) != 0) return 0;
  const int k = s.size() > 5 && s[4] == ':' ? std::atoi(s.c_str() + 5) : 0;
  return k >= 1 ? k : 8;
}

// THE SHOWN MARGIN IS THE LOWER ONE (stage 2, interim; the reviewer's ruling of
// 2026-11-27 16:34Z, maintainer-approved). TOPOPT_SHOWN=lower (THE DEFAULT, also
// when unset) makes the margin shown
// for a finished version, and the margin it is judged on, the LOWER of the loop's
// certificate and the finished file's re-check. The two are different analyses of
// the voxels the surface cuts (ledger A-07) and today the re-check can show more
// than the loop certified (the sample hook: 2.66 certified, 3.89 shown). With the
// switch the screen never shows more than was certified. TOPOPT_SHOWN=recheck is
// the OLD behaviour (the file re-check is shown as it reads), today's bytes.
// It goes when one judge flips with the real cut-voxel reading.
inline bool shown_margin_lower_on() {
  const char* v = std::getenv("TOPOPT_SHOWN");
  return v == nullptr || std::string(v) != "recheck";
}

// STAGE 4, RULES INSIDE THE OPTIMISER (started 2026-11-27 by the maintainer's word).
// TOPOPT_STAGE4 is a comma-separated list of the stage's pieces to turn on, or
// "all": each piece sits behind its own name until the stage's gate passes.
//   wall : a SOLID part's smallest wall is ONE outer line width (his ruling of
//          2026-11-26; two lines is the lattice's rule), where today's finish
//          holds two.
//   pocket : a sealed pocket (an enclosed void nothing can drain from) is
//          ALLOWED in a solid part and told: a "sealed_pockets" block on the
//          version's report line and one [pocket] log line; in a lattice it
//          stays refused, with the plain reason "A sealed pocket has no way out".
//   member : a NOTICE only: an accepted version whose thinnest member is under 8
//          voxels through (ledger A-06) gets a "thin_member" block and one
//          [member] log line with the resolution that would resolve it.
// Unset = today's bytes.
inline bool stage4_on(const char* piece) {
  const char* v = std::getenv("TOPOPT_STAGE4");
  if (v == nullptr) return false;
  const std::string s(v), want(piece);
  if (s == "all") return true;
  std::size_t from = 0;
  while (from <= s.size()) {
    const std::size_t to = s.find(',', from);
    const std::string item = s.substr(from, to == std::string::npos ? std::string::npos : to - from);
    if (item == want) return true;
    if (to == std::string::npos) break;
    from = to + 1;
  }
  return false;
}

// THE CONNECTION RULE (stage 5; the reviewer's ruling of 2026-11-26, maintainer-
// approved): TOPOPT_CONNECTION=support makes a piece of the design count as held
// only when it reaches a SUPPORT (a fixed face). A loose piece that carries only
// its own weight leaves the solve with that weight; a loose piece that carries an
// applied load refuses the version in plain words ("the load has no path to a
// mount"). Unset = today: a piece is held by a support OR by any load, so under
// self-weight nothing loose is ever taken out. Temporary, like the others.
inline bool to_connection_rule_on() {
  const char* v = std::getenv("TOPOPT_CONNECTION");
  return v != nullptr && std::string(v) == "support";
}

// STAGE 6, GENERATIVE (the maintainer's yes of 2026-11-28; plan in
// docs/design/to-rebuild/stages/stage-6-generative.md). TOPOPT_GENERATIVE=on runs
// the search for the lightest part that meets the strength he set, inside one run
// (the stress constraint through PlsmOptions::constraint_hook). Unset or anything
// else = today's bytes. Temporary, like the others.
inline bool generative_on() {
  const char* v = std::getenv("TOPOPT_GENERATIVE");
  return v != nullptr && std::string(v) == "on";
}

}  // namespace topopt
