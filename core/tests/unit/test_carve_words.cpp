// The carve's words on screen (release 30; his answer 12-12 03:49 EST, "Those look good."; carve_words.hpp):
//   1 the pick's reasons, word for word: "Holds 1.7x; it needs 2.0x", "Its strength check stopped early", "Loses a
//     part", "Print file has open edges", joined as sentences;
//   2 the margin is rounded DOWN to one decimal, so a failing margin never reads as equal to or above the pass mark
//     (1.96 against 2.0 reads "Holds 1.9x"), and the pass mark has one decimal, or two if one would change it (2.25);
//     swept over every failing pair on a fine grid;
//   3 a failed carve run's one sentence: a CarveScreenError's own ("Free space, then run again", "The setup changed:
//     run again"), a full disk's, else "The carve stopped early"; what() keeps the technical text for the log.
// Pure C++/std (header only), so it builds and runs in every configuration.

#include "topopt/carve_words.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

using namespace topopt;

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

static void same(const std::string& got, const std::string& want, const char* msg, int line) {
  ++g_checks;
  if (got == want) return;
  ++g_failures;
  std::fprintf(stderr, "FAIL (line %d): %s\n  got  \"%s\"\n  want \"%s\"\n", line, msg, got.c_str(), want.c_str());
}
#define SAME(got, want, msg) same((got), (want), (msg), __LINE__)

// The number a "Holds a.bx; it needs c.d(e)x" text shows, each side.
static void shown(const std::string& s, double* held, double* needs) {
  *held = *needs = -1.0;
  std::sscanf(s.c_str(), "Holds %lfx; it needs %lfx", held, needs);
}

int main() {
  // 1 the four reasons, word for word (his words)
  SAME(carve_holds_needs(1.734512, 2.0), "Holds 1.7x; it needs 2.0x", "too weak: the redo's six-decimal margin");
  SAME(kCarveCheckStoppedEarly, "Its strength check stopped early", "the check could not finish");
  SAME(kCarveLosesAPart, "Loses a part", "a kept part comes off");
  SAME(kCarveOpenEdges, "Print file has open edges", "the file is not one clean solid");
  SAME(carve_join_reasons({carve_holds_needs(1.7, 2.0), kCarveLosesAPart}), "Holds 1.7x; it needs 2.0x. Loses a part",
       "two reasons joined as sentences (the app adds \". Try the step before it.\")");
  SAME(carve_join_reasons({kCarveCheckStoppedEarly, kCarveLosesAPart, kCarveOpenEdges}),
       "Its strength check stopped early. Loses a part. Print file has open edges", "three reasons");
  SAME(carve_join_reasons({kCarveOpenEdges}), "Print file has open edges", "one reason, no full stop");
  SAME(carve_join_reasons({}), "", "no reason: empty (the shape passes)");
  SAME(carve_join_reasons({"", kCarveLosesAPart, ""}), "Loses a part", "an empty reason is skipped");

  // 2 rounding: the margin DOWN to one decimal, the pass mark with one decimal or two
  SAME(carve_holds_needs(1.96, 2.0), "Holds 1.9x; it needs 2.0x", "1.96 against 2.0 reads 1.9 (never 2.0)");
  SAME(carve_holds_needs(std::nextafter(2.0, 0.0), 2.0), "Holds 1.9x; it needs 2.0x", "a hair under 2.0 reads 1.9");
  SAME(carve_holds_needs(1.999999, 2.0), "Holds 1.9x; it needs 2.0x", "1.999999 reads 1.9");
  SAME(carve_holds_needs(1.7, 2.0), "Holds 1.7x; it needs 2.0x", "1.7 exactly reads 1.7 (not 1.6)");
  SAME(carve_holds_needs(1.62, 2.0), "Holds 1.6x; it needs 2.0x", "the finish's 1.62 reads 1.6");
  SAME(carve_holds_needs(2.2, 2.25), "Holds 2.2x; it needs 2.25x", "a pass mark of 2.25 reads 2.25x");
  SAME(carve_holds_needs(2.249, 2.25), "Holds 2.2x; it needs 2.25x", "2.249 against 2.25");
  SAME(carve_holds_needs(1.4, 1.5), "Holds 1.4x; it needs 1.5x", "1.5 reads 1.5x");
  SAME(carve_holds_needs(2.9, 3.0), "Holds 2.9x; it needs 3.0x", "3 reads 3.0x");
  SAME(carve_holds_needs(0.04, 2.0), "Holds 0.0x; it needs 2.0x", "under a tenth reads 0.0");
  SAME(carve_holds_needs(12.34, 20.0), "Holds 12.3x; it needs 20.0x", "two digits before the point");
  SAME(carve_holds_needs(1.0, 2.125), "Holds 1.0x; it needs 2.13x", "a three-decimal mark: two decimals, rounded up");
  SAME(carve_holds_needs(-1.0, 2.0), "Holds 0.0x; it needs 2.0x", "a negative margin reads 0.0");
  SAME(carve_holds_needs(std::nan(""), 2.0), "Holds 0.0x; it needs 2.0x", "no number reads 0.0");
  // Every failing pair on a fine grid: the margin shown is under the pass mark shown, and never above the margin.
  {
    const double marks[] = {1.0, 1.2, 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0, 4.0, 2.125, 1.333};
    int bad = 0, pairs = 0;
    for (const double p : marks)
      for (int i = 0; i < 40000; ++i) {
        const double m = p * i / 40000.0;  // under the mark
        double h, n;
        shown(carve_holds_needs(m, p), &h, &n);
        ++pairs;
        if (!(h < n) || h > m + 1e-12 || n < p - 1e-12 || m - h >= 0.1 + 1e-12) ++bad;
      }
    char msg[160];
    std::snprintf(msg, sizeof msg, "%d failing pairs: the margin shown is under the mark shown, at or under the margin, "
                  "within a tenth of it; the mark shown at or over the mark (%d bad)", pairs, bad);
    CHECK(bad == 0, msg);
  }

  // 3 a failed carve run's one sentence
  SAME(kCarveStoppedEarly, "The carve stopped early", "the default sentence");
  SAME(kCarveFreeSpace, "Free space, then run again", "a full disk");
  SAME(kCarveSetupChanged, "The setup changed: run again", "the setup changed since the preview");
  SAME(kCarveMessagePrefix, "MESSAGE: ", "the CLI's machine-readable line (tools/topopt-worker reads it)");
  {
    const CarveScreenError frames(kCarveFreeSpace, "carve: cannot write the frames file /x/start0/frames.bin");
    SAME(carve_screen_sentence(frames), "Free space, then run again", "the frames file: its own sentence");
    SAME(frames.what(), "carve: cannot write the frames file /x/start0/frames.bin", "what() keeps the technical text");
    const CarveScreenError setup(kCarveSetupChanged, "the setup changed since this preview: run p1 was made with ...");
    SAME(carve_screen_sentence(setup), "The setup changed: run again", "the setup changed: its own sentence");
    bool is_job_error = false;
    try {
      throw CarveScreenError(kCarveSetupChanged, "technical");
    } catch (const JobError& e) {
      is_job_error = carve_screen_sentence(e) == kCarveSetupChanged;
    }
    CHECK(is_job_error, "a CarveScreenError is caught as a JobError and keeps its sentence");
    SAME(carve_screen_sentence(CarveScreenError("", "x")), "The carve stopped early", "an empty sentence: the default");
    SAME(carve_screen_sentence(JobError("carve: the start grid has no kept cubes")), "The carve stopped early",
         "any other JobError: the default");
    SAME(carve_screen_sentence(std::runtime_error("the solver stopped")), "The carve stopped early",
         "any other exception: the default");
    const std::filesystem::filesystem_error full("write", std::make_error_code(std::errc::no_space_on_device));
    SAME(carve_screen_sentence(full), "Free space, then run again", "no space left on device: free space");
    const std::filesystem::filesystem_error denied("write", std::make_error_code(std::errc::permission_denied));
    SAME(carve_screen_sentence(denied), "The carve stopped early", "another file error: the default");
  }

  std::printf("carve_words: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
