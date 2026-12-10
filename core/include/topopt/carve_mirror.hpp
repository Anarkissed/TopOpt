// carve_mirror.hpp -- MIRROR (stage 7 step 13; docs/design/to-rebuild/stages/stage-7-app-plan.md section B row 13,
// B2 `finish.mirror`).
//
// His 12-07 idea: "a simple add-on *after* the optimization has run. We show one way with it mirroring one side, the
// other showing the other." The pick's kept half is reflected onto the other side, across the plane through the design
// space's centre, normal to one axis. The reflected half is clipped to the allowed space (which leaves out every
// no-grow zone: the keep-outs and Keep clears are not allowed cubes) and joined with the kept cubes there; the kept
// half is left exactly as the step made it. The finish then runs as it does for any pick (the rejoin, the passes, his
// drawn parts welded, the file check on every kept part, the full check), so a model whose kept parts are not mirror
// images fails the file check ("Loses a part"), never a silent pass.
//
// The reflection is taken on the finish's own fine grid (a quarter of a solve cube), as a signed distance, so the
// step's file keeps its own smoothness: the field is the step file's own distance on the kept side and the same
// distance read at the reflected point on the other, which agree on the plane, so members crossing it join.
//
// For ANY imported model: the plane, the clip and the join read only the job's own cubes and design box.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "topopt/mesh.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

// The plane's coordinate (mm) along `axis` (0 = X, 1 = Y, 2 = Z): the design box's centre when the job has one, else
// the centre of the allowed cubes' bounding box (the grid's centre when no cube is allowed).
double carve_mirror_plane(const VoxelGrid& g, const std::vector<char>& allowed, const DesignBox* box, int axis);

// How nearly the kept cubes are their own mirror image across each axis's plane (X, Y, Z): the share of kept cubes
// whose reflected centre falls in a kept cube. 1 = mirror images; the app suggests the highest. No kept cube: 1.
std::array<double, 3> carve_mirror_match(const VoxelGrid& g, const std::vector<char>& kept,
                                         const std::vector<char>& allowed, const DesignBox* box);

struct CarveMirror {
  TriangleMesh file;           // the mirrored file: one closed, welded skin (the finish's own mesher)
  std::vector<double> design;  // the mirrored design, g-indexed (empty when no design was given)
  int axis = 2;                // 0 = X, 1 = Y, 2 = Z
  bool keep_high = false;      // the half kept: above the plane (true) or below it
  double plane_mm = 0.0;       // the plane's coordinate along `axis`
  double match = 1.0;          // carve_mirror_match for this axis
  double volume_in = 0.0;      // mm^3 of the input file, on the mirror's fine grid
  double volume_out = 0.0;     // mm^3 of the mirrored file, on the same grid
  long long clipped_cells = 0; // fine cells of the reflected half outside the allowed space: cut
  long long kept_cells = 0;    // fine cells of kept cubes on the mirrored side the reflection did not cover: added
};

// `plane` is "x", "y" or "z" (B2: the plane through the design box's centre, normal to that axis); `keep` is "low" or
// "high" (the half kept). `allowed` and `kept` are g-indexed (the carve's P and kept cubes); `design` may be empty.
// Throws std::invalid_argument on another word, and when the kept half holds no material.
CarveMirror carve_mirror(const TriangleMesh& file, const std::vector<double>& design, const VoxelGrid& g,
                         const std::vector<char>& allowed, const std::vector<char>& kept, const DesignBox* box,
                         const std::string& plane, const std::string& keep);

// THE FINISH'S HOOK (one call where the finish makes its input file). Without a mirror (`plane` empty) it returns
// `file` as it is and `*record` holds only the three planes' match (", \"mirror_match\": {...}"), so every finished
// result tells the app which plane to suggest. With one, it returns the mirrored file, mirrors `design` in place,
// scales `*target_grams` (the grams the finish keeps) by the mirrored file's volume over the step file's (> 0 only),
// prints one "[finish] mirror ..." line on stderr, and `*record` holds ", \"mirror\": {...}" too.
TriangleMesh carve_mirror_input(const std::string& plane, const std::string& keep, const TriangleMesh& file,
                                std::vector<double>& design, const VoxelGrid& g, const std::vector<char>& allowed,
                                const std::vector<char>& kept, const DesignBox* box, double* target_grams,
                                std::string* record);

}  // namespace topopt
