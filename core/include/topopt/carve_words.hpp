#pragma once
// THE CARVE'S WORDS ON SCREEN (release 30; his answer 12-12 03:49 EST on the word sweep: "Those look good.").
// Every sentence the carve sends to the screen is here, word for word. The technical text (the check's own words,
// six-decimal numbers, run ids, setup fingerprints, file paths) goes to the log only, never into these.
//
// 1. THE PICK'S REASONS. The pick pop-up "This shape does not pass" reads "<reason>. Try the step before it." (the
//    app adds the last sentence). <reason> is carve.json's redo.reason (to_carve.inc) or the finish's reason
//    (to_carve_finish.inc): one or more of the three said below, joined as sentences ("Holds 1.7x; it needs 2.0x.
//    Loses a part"), the strength first, then the kept parts, then the file; or "Free space, then run again" alone
//    (check_code free_space, section 3).
// 2. A FAILED CARVE RUN: one plain sentence (carve_screen_sentence). The CLI prints it last on stderr as
//    "MESSAGE: <sentence>" (the worker sends only that sentence as the job's message); the iPad bridge puts it in
//    BridgeError::message. The technical text stays in the log (stderr, worker.log, the bridge's log).
// 3. THE CHECK CODE (his decision via #362, 12-12): a machine code, never on screen. When the finish's full check
//    gives no reading, its carve.json says why in "check_code" (absent when the check read normally), in place of
//    "Its strength check stopped early" (which nothing says on screen now), and the app acts on the code. A redo's
//    pick does the same (the reviewer 12-13): carve.json's redo."check_code", right after redo."reason".

#include <cmath>
#include <exception>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "topopt/job.hpp"

namespace topopt {

// ── 1. the pick's reasons ──
// (the first one is said on screen by nothing now: the finish and the redo's pick give the check code instead,
// section 3; it stays as the words the tests prove absent: test_carve_words, test_carve_check_code,
// test_carve_redo_check_code)
inline constexpr char kCarveCheckStoppedEarly[] = "Its strength check stopped early";  // the full check gave no reading
inline constexpr char kCarveLosesAPart[] = "Loses a part";                // a kept part comes off, or is not in one printed body
inline constexpr char kCarveOpenEdges[] = "Print file has open edges";    // the file is not one clean solid
// ── 2. a failed carve run ──
inline constexpr char kCarveStoppedEarly[] = "The carve stopped early";   // every cause without its own sentence
inline constexpr char kCarveFreeSpace[] = "Free space, then run again";   // a full disk (the frames file cannot be written)
inline constexpr char kCarveSetupChanged[] = "The setup changed: run again";  // the job's setup is not its preview's
// The CLI's last stderr line on a failed carve job: "MESSAGE: <sentence>" (tools/topopt-worker reads it).
inline constexpr char kCarveMessagePrefix[] = "MESSAGE: ";
// ── 3. the check code, the finish's and the redo's pick's (to_carve.inc finish_check_code; decided by the exception's
// type and the check's own result fields, never by its words) ──
// the check could not make its folder or write a file, or the finished file could not be written for it (a full
// disk): the reason on screen is kCarveFreeSpace, "Free space, then run again"
inline constexpr char kCarveCheckFreeSpace[] = "free_space";
// std::bad_alloc inside the check: release 29's out_of_memory (the app runs the finish once more, then release 29's
// pop-up); no sentence in the reason
inline constexpr char kCarveCheckOutOfMemory[] = "out_of_memory";
// the check read no material in the file (no printed grams: a loaded node with no material beyond the share that may
// move, a file not held), or the part gives it nothing to hold (fixture faces tagged no voxels): no sentence; the app
// finishes the next heavier step
inline constexpr char kCarveCheckShapeUnusable[] = "check_shape_unusable";
// any other refusal (the model or the file not imported, not watertight, the material, no external load): no
// sentence, the log only (stderr has the technical text)
inline constexpr char kCarveCheckEngineFault[] = "engine_fault";

namespace carve_words_detail {
inline double clamp_number(double x) { return std::isfinite(x) && x > 0.0 ? (x < 1e12 ? x : 1e12) : 0.0; }
// The largest k with k / den <= x, judged by the double the text stands for (k / den), so 1.7 reads "1.7".
inline long long floor_at(double x, double den) {
  long long k = static_cast<long long>(std::floor(x * den));
  while (static_cast<double>(k + 1) / den <= x) ++k;
  while (k > 0 && static_cast<double>(k) / den > x) --k;
  return k;
}
// The smallest k with k / den >= x.
inline long long ceil_at(double x, double den) {
  long long k = static_cast<long long>(std::ceil(x * den));
  while (k > 0 && static_cast<double>(k - 1) / den >= x) --k;
  while (static_cast<double>(k) / den < x) ++k;
  return k;
}
inline std::string fixed(long long k, int decimals) {
  const long long den = decimals == 1 ? 10 : 100;
  std::string frac = std::to_string(k % den);
  while (frac.size() < static_cast<std::size_t>(decimals)) frac = "0" + frac;
  return std::to_string(k / den) + "." + frac;
}
}  // namespace carve_words_detail

// "Holds 1.7x; it needs 2.0x". The margin is rounded DOWN to one decimal, so a margin under the pass mark never reads
// as equal to it or above it (1.96 against 2.0 reads "Holds 1.9x; it needs 2.0x"). The pass mark has one decimal, or
// two if one decimal would change it (2.25 reads "2.25x"; rounded up, so it never reads under itself).
inline std::string carve_holds_needs(double margin, double pass_mark) {
  using namespace carve_words_detail;
  const double m = clamp_number(margin), p = clamp_number(pass_mark);
  const std::string held = fixed(floor_at(m, 10.0), 1);
  const long long p10 = static_cast<long long>(std::llround(p * 10.0));
  const std::string needs = static_cast<double>(p10) / 10.0 == p ? fixed(p10, 1) : fixed(ceil_at(p, 100.0), 2);
  return "Holds " + held + "x; it needs " + needs + "x";
}

// The reasons joined as sentences: "Holds 1.7x; it needs 2.0x. Loses a part" (the app adds ". Try the step before it.").
inline std::string carve_join_reasons(const std::vector<std::string>& reasons) {
  std::string s;
  for (const std::string& r : reasons)
    if (!r.empty()) s += (s.empty() ? "" : ". ") + r;
  return s;
}

// A carve refusal whose cause has its own sentence on screen (kCarveFreeSpace, kCarveSetupChanged). what() stays the
// technical text, for the log.
class CarveScreenError : public JobError {
 public:
  CarveScreenError(std::string sentence, const std::string& technical)
      : JobError(technical), sentence_(std::move(sentence)) {}
  const std::string& sentence() const { return sentence_; }

 private:
  std::string sentence_;
};

// The one plain sentence on screen for a failed carve run: a CarveScreenError's own; a full disk ("no space left on
// device") "Free space, then run again"; anything else "The carve stopped early".
inline std::string carve_screen_sentence(const std::exception& e) {
  if (const auto* s = dynamic_cast<const CarveScreenError*>(&e)) return s->sentence().empty() ? kCarveStoppedEarly : s->sentence();
  if (const auto* s = dynamic_cast<const std::system_error*>(&e))
    if (s->code() == std::errc::no_space_on_device) return kCarveFreeSpace;
  return kCarveStoppedEarly;
}

}  // namespace topopt
