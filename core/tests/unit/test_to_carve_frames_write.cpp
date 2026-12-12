// Release 30 (the engine words): a frames file that cannot be written while the carve runs (a full disk, or any other
// write error) ends the carve with "Free space, then run again" (carve_words.hpp) and leaves no half-written frames.bin
// behind. The write is made to fail for real: the process's file size limit (RLIMIT_FSIZE, with SIGXFSZ ignored, so
// the write fails as on a full disk) is set part way into the second frame, so that frame is cut off part way, as
// when the disk fills mid-run; and once inside the file's head. The writer is the engine's own (CarveFrameFile in
// to_carve_frames.inc, compiled here inside namespace topopt as run_job.cpp compiles it). Under a second.

#include "topopt/carve.hpp"
#include "topopt/job.hpp"
#include "topopt/mesh.hpp"
#include "topopt/mesh_distance.hpp"
#include "topopt/voxel.hpp"
#include "topopt/voxel_sdf.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <unistd.h>
#ifdef TOPOPT_HAVE_ZLIB
#include <zlib.h>
#endif

namespace topopt {
#include "../../src/cli/to_carve_frames.inc"
}  // namespace topopt

using namespace topopt;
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

int main() {
  std::error_code ec;
  const fs::path dir = fs::temp_directory_path() / ("topopt_frames_write_" + std::to_string(::getpid()));
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  const std::string path = (dir / "frames.bin").string();

  // A 24-cube grid, no kept cubes, no trim zone; a design of scattered values, so a frame packs to about a byte a cube
  // and is written in several pieces.
  VoxelGrid G;
  G.nx = G.ny = G.nz = 24;
  G.spacing = 1.0;
  G.tags.assign(static_cast<std::size_t>(24 * 24 * 24), VoxelTag::Interior);
  const std::vector<char> keptm(G.voxel_count(), 0);
  const CarveTrim trim;
  std::vector<double> d(G.voxel_count());
  std::uint32_t s = 12345u;
  for (double& x : d) {
    s = s * 1664525u + 1013904223u;
    x = static_cast<double>(s >> 8) / static_cast<double>(1u << 24);
  }
  auto frame = [](int round) {
    CarveFrame f;
    f.step = 1;
    f.round = round;
    return f;
  };

  // 1 With no limit: the head and two frames are written whole (the sizes the limits below are set from).
  std::uint64_t head = 0, one = 0;
  {
    CarveFrameFile w(path, G, keptm, trim);
    head = w.size();
    CarveFrame f1 = frame(1), f2 = frame(2);
    w.add(f1, d);
    w.add(f2, d);
    one = f1.bytes;
    CHECK(f2.offset == head + one && w.size() == head + one + f2.bytes, "two frames, one after the other");
  }
  CHECK(fs::file_size(path, ec) == head + 2 * one, "with no limit the file is whole");
  CHECK(one > 8192, "a frame is written in several pieces");
  fs::remove(path, ec);

  std::signal(SIGXFSZ, SIG_IGN);  // past the limit a write fails (EFBIG), as on a full disk (ENOSPC)
  rlimit old{};
  getrlimit(RLIMIT_FSIZE, &old);
  auto limit = [&](rlim_t bytes) {
    rlimit r = old;
    r.rlim_cur = bytes;
    return setrlimit(RLIMIT_FSIZE, &r) == 0;
  };

  // 2 The disk fills part way into the second frame: the carve stops with the one sentence, and no file is left.
  std::string said, what;
  bool threw = false, first_whole = false;
  CHECK(limit(static_cast<rlim_t>(head + one + one / 2)), "the file size limit is set");
  try {
    CarveFrameFile w(path, G, keptm, trim);
    CarveFrame f1 = frame(1), f2 = frame(2);
    w.add(f1, d);
    first_whole = fs::file_size(path, ec) == head + one;
    w.add(f2, d);
  } catch (const std::exception& e) {
    threw = true;
    said = carve_screen_sentence(e);
    what = e.what();
  }
  setrlimit(RLIMIT_FSIZE, &old);
  CHECK(first_whole, "the first frame fits under the limit and is written whole");
  CHECK(threw, "a frame cut off part way stops the carve");
  CHECK(said == "Free space, then run again", "on screen: \"Free space, then run again\"");
  CHECK(!fs::exists(path, ec), "no half-written frames file is left");
  CHECK(what.find(path) != std::string::npos && what.find("frame 2 of step 1") != std::string::npos,
        "what() names the file and the frame, for the log");
  std::printf("  part way into frame 2: \"%s\"; the log: %s\n", said.c_str(), what.c_str());

  // 3 The disk fills inside the file's head: the same sentence, and no file is left.
  said.clear();
  what.clear();
  threw = false;
  CHECK(limit(static_cast<rlim_t>(head / 2)), "the file size limit is set inside the head");
  try {
    CarveFrameFile w(path, G, keptm, trim);
  } catch (const std::exception& e) {
    threw = true;
    said = carve_screen_sentence(e);
    what = e.what();
  }
  setrlimit(RLIMIT_FSIZE, &old);
  CHECK(threw && said == "Free space, then run again", "a head cut off part way: \"Free space, then run again\"");
  CHECK(!fs::exists(path, ec), "no half-written head is left");
  CHECK(what.find("its head") != std::string::npos, "what() names the head, for the log");

  fs::remove_all(dir, ec);
  if (g_failures == 0) {
    std::printf("to_carve_frames_write: all %d checks passed\n", g_checks);
    return 0;
  }
  std::fprintf(stderr, "to_carve_frames_write: %d of %d checks FAILED\n", g_failures, g_checks);
  return 1;
}
