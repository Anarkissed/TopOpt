// GROWN BRANCHES: a look-first sample of the connect-first idea (his request 12-01:
// "make a version of the algorithm using the grown branches (space colonization) ...
// a sample done by tomorrow"; research: reports/Connect first shape algorithms.md,
// route 1). A TRIAL on its own branch: `topopt-cli grow`, nothing else in the engine
// changes.
//
// The job's KEPT bodies (the voxels its design mask pins solid: anchor pads, load
// faces, keep regions) are found as separate islands. Branches grow from the anchor
// islands, a step of one voxel at a time, toward attraction points: every other
// island (its points hold on until a branch reaches them, so every island is joined)
// and points scattered in a corridor around the straight line from each island to
// its nearest anchor island (they give the routes their curve; a different seed
// gives a different layout). Growth stays in the space the job allows: never in a
// keep-out box, a keep-clear zone or outside the design box. Branches that reach no
// island are trimmed. Each branch is thickened by the pipe rule (thicker where more
// branches join, toward the anchors), never under the radius floor, and the whole set
// is scaled so the part (branches and kept bodies) has a chosen solid volume, e.g.
// the volume of today's version 1. The skeleton becomes rounded tubes with smooth
// joins, blended into the kept bodies, the keep-outs carved out, and the engine's own
// surface mesher writes the STL. No strength loop: the existing `analyze --mesh`
// reads each sample's margin and grams.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "topopt/job.hpp"
#include "topopt/materials.hpp"

namespace topopt {

struct GrowOptions {
  int seeds = 4;                    // samples made: seeds first_seed .. first_seed + seeds - 1
  int first_seed = 1;
  double match_volume_mm3 = 0.0;    // > 0: scale the radii so the part has this solid volume
  double corridor_mm = 15.0;        // attraction points scattered this far from each line
  int attractors = 1500;            // corridor attraction points, in all
  double blend_mm = 1.5;            // the smooth join between branches (and into kept bodies)
  double min_radius_voxels = 1.0;   // radius floor, in solve voxels (2 voxels across)
  double pipe_exponent = 2.5;       // r^e of a branch = sum of its children's r^e
  int max_steps = 4000;             // growth steps before giving up
  int links = 0;                    // anchor islands each kept island is reached from (0 = every one)
  int points_per_island = 12;      // food sources spread over each kept island (fewer = fewer branches)
  double thickness = 1.0;          // the chosen thickness: every radius x this (no volume matching)
  bool taper = true;               // false: no thickening toward the anchors, every branch at the floor
  double anchor_group_mm = 25.0;   // anchor islands this close are one anchor (one flange's bolts)
  bool loops = true;               // bridges where branches far apart along the tree pass close
  double loop_join_mm = 0.0;        // how close they must pass (0 = 3 solve voxels)
  int loop_min_steps = 10;          // how far apart along the branches (another tree always counts)
  int outline_keepout = -1;         // >= 0: walls hugging keep_outs[K] become its outline frame + loops
  double outline_spacing_mm = 20.0; // food points along the frame, this far apart
  int knife_passes = 0;             // > 0: TOSurface's spreading knife on the mesh, this many passes
  double knife_scale = 0.0;         // its sizes x this (0 = the thinnest branch's radius / 4 mm, at most 1)
};

struct GrowSample {
  int seed = 0;
  int islands = 0;          // kept islands found
  int joined = 0;           // islands the branches reached (anchor islands count as joined)
  bool all_joined = false;
  std::size_t nodes = 0;    // skeleton nodes kept after trimming
  int steps = 0;            // growth steps taken
  double scale = 0.0;       // the radius scale chosen to meet the volume
  double volume_mm3 = 0.0;  // solid volume of the part written (branches + kept bodies)
  std::string stl;          // the file
};

struct GrowJobResult {
  std::vector<GrowSample> samples;
  double kept_volume_mm3 = 0.0;  // the kept bodies alone
  std::string summary_path;      // grow.json
};

// Grow the samples for `job` (a minimize_plastic job with a load case) into
// `out_dir`: grown_seed<k>.stl and grow.json. Throws JobError on an unreadable job.
GrowJobResult grow_job(const JobDescription& job, const std::string& job_dir,
                       const std::string& out_dir, const MaterialLibrary& materials,
                       const GrowOptions& options);

}  // namespace topopt
