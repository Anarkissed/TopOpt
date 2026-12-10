// carve_frames_read.hpp -- A RUN'S FRAMES, READ BACK FOR THE APP (stage 7 step 20, "frames on disk and on screen",
// docs/design/to-rebuild/stages/stage-7-app-plan.md, section B row 20).
//
// The carve writes every frame to frames.bin the moment it is made (to_carve_frames.inc, step 3). This reader is the
// app's side of that file: it lists the frames, decodes one, and meshes it at 0.5 with the engine's own marching
// cubes, so the app shows exactly the surface the engine's own read-back shows (to_carve.inc's --frames-stl test
// writes it as r<step>_i<round>[_end]_q8.stl for the design and ..._shown.stl for the frame as shown).
//
// The file (little-endian; to_carve_frames.inc is the writer and the authority):
//   file header, 72 bytes: "TOFRAME1", u32 72, u32 encoding (1 deflate, 0 stored), i32 nx, ny, nz,
//     f64 origin x, y, z (mm), f64 h (mm), u32 trim-zone cubes, u32 trim-zone stored bytes, u32 0;
//     then the trim zone's cube numbers (u32 each, ascending), stored as the frames are;
//   each frame: a 72-byte record header -- "FRM1", u32 72, u32 step, u32 round, u32 flags, i32 pieces,
//     f64 share, f64 grams, f64 margin, u32 cubes, u32 design stored bytes, f64 seconds, u32 shown stored bytes,
//     u32 0 -- then the design (one byte a cube), then the shown values (one byte per trim-zone cube).
//
// A run that is still going appends frames: refresh() picks up every frame written whole since the last read and
// leaves a record still being written for the next call. Nothing here writes the file.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "topopt/mesh.hpp"

namespace topopt {

// The frame flags (to_carve_frames.inc's CarveFrameFlag, the same bits).
enum CarveFrameReadFlag : std::uint32_t {
  kCarveFrameStepEnd = 1u,          // the step's last frame
  kCarveFrameGramsChecked = 2u,     // grams from the full check (else about; none when grams < 0)
  kCarveFrameMarginChecked = 4u,    // margin from the full check
  kCarveFrameMarginAbout = 8u,      // margin = the run's own estimate
  kCarveFrameFirstSplit = 16u,      // the first step whose last round is in 2 or more pieces
  kCarveFramePathEnd = 32u,         // the path ends here
  kCarveFrameFails = 64u,           // this step's check is under the pass mark
  kCarveFrameBreaks = 128u,         // after the rejoin a kept part is loose or a kept cube unprinted
};

// One frame, as its record header gives it.
struct CarveFrameInfo {
  std::uint32_t step = 0;
  std::uint32_t round = 0;
  std::uint32_t flags = 0;
  int pieces = 0;
  double share = 0.0;     // the frame's weight, a share of the start's
  double grams = -1.0;    // printed grams (-1 = none)
  double margin = -1.0;   // strength, x the load (-1 = none)
  double seconds = 0.0;   // since the carve began
  std::uint64_t offset = 0;         // where its record starts in frames.bin
  std::uint32_t design_bytes = 0;   // stored
  std::uint32_t shown_bytes = 0;    // stored
};

// The 8-bit value code, finer near 0.5 (to_carve_frames.inc's carve_uncode, the same arithmetic).
double carve_frame_uncode(unsigned char q);

class CarveFramesReader {
 public:
  // Reads the file header, the trim zone and every whole frame. Throws std::runtime_error when the file is missing,
  // is not a frames file, or is compressed and this build has no zlib.
  explicit CarveFramesReader(const std::string& path);

  // Reads the frames written whole since the last read; returns how many are new.
  std::size_t refresh();

  const std::string& path() const { return path_; }
  int nx() const { return nx_; }
  int ny() const { return ny_; }
  int nz() const { return nz_; }
  double spacing() const { return h_; }
  const Vec3& origin() const { return origin_; }
  bool compressed() const { return encoding_ == 1u; }
  std::size_t trim_zone_size() const { return zone_.size(); }
  const std::vector<CarveFrameInfo>& frames() const { return frames_; }

  // Frame k's values, one per cube (cube order i + nx (j + ny k)): the design, or (shown) the design with the trim
  // zone's shown values in place. Throws std::out_of_range for a k past the frames read, std::runtime_error when
  // the record does not read back.
  std::vector<double> values(std::size_t k, bool shown) const;

  // Frame k meshed at 0.5 with the engine's marching cubes on the run's grid.
  TriangleMesh mesh(std::size_t k, bool shown) const;

 private:
  std::string path_;
  std::uint32_t encoding_ = 0;
  int nx_ = 0, ny_ = 0, nz_ = 0;
  Vec3 origin_;
  double h_ = 0.0;
  std::vector<std::uint32_t> zone_;
  std::vector<CarveFrameInfo> frames_;
  std::uint64_t next_ = 0;   // where the next record would start
};

}  // namespace topopt
