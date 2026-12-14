// printed_mass.hpp -- the grams a part really takes on the printer, at the
// user's walls and infill (TO rebuild stage 2; ledger M-07).
//
// Today the margin assumes the user's infill while "grams" and "saved" are the
// SOLID volume. The maintainer's decision (2026-11-25): grams and "saved" count
// the plastic really used, "Never the solid unless the user set infill to 100%".
//
// The model is the one the strength check already uses for stiffness
// (wall_area_fraction, analyze.hpp): a member of local width W is wrapped by a
// solid wall ring of thickness t, and its core is filled at the infill
// percentage. So a voxel's printed share of its own material is
//     f_wall + (1 - f_wall) * infill / 100,   f_wall = wall_area_fraction(W, t)
// A member thinner than two walls is all wall (share 1). Infill 100 gives the
// solid mass exactly. Solid top and bottom layers are NOT modelled (they add
// plastic on flat, wide parts); the number is a floor on the printed grams, and
// says so where it is shown.
//
// Pure arithmetic over fields the caller already has; nothing is solved.
#pragma once

#include <vector>

#include "topopt/build_frame.hpp"  // BuildFrameRotation (release 29, C)
#include "topopt/report.hpp"  // DroppedPiece (release 29, C)
#include "topopt/voxel.hpp"

namespace topopt {

struct PrintedMass {
  double grams = 0.0;        // at the user's walls and infill
  double solid_grams = 0.0;  // the same material printed solid (today's number)
  double wall_share = 0.0;   // share of the solid volume that is wall ring
};

// `density` is each voxel's fill (grid.voxel_count()); a voxel is printed when
// its fill is at least `iso`. `member_width_mm` is local_member_thickness_mm's
// field for the same design (a non-finite or <= 0 width means "too thick to
// measure": a wide body, whose wall share is taken as 0, the same conservative
// reading the strength check makes). Throws std::invalid_argument on a size
// mismatch.
PrintedMass printed_mass(const VoxelGrid& grid, const std::vector<double>& density,
                         double iso, const std::vector<double>& member_width_mm,
                         double wall_thickness_mm, double infill_percent,
                         double material_density_g_cm3);

// THE SHELL MODEL (2026-11-26; replaces the member-width model above for the
// grams he is shown). Checked against a real slicer on the made sample bracket
// (Bambu Studio, 50 % infill, six walls): the member-width model read 12 % low,
// because it gives a body wider than its measuring reach NO walls at all (the
// conservative choice for strength, the wrong one for grams) and counts no top or
// bottom skins.
//
// Here a printed voxel is SHELL, printed solid, when it lies
//   - within `wall_mm` of the part's side surface, measured in the layer plane
//     (the perimeters a slicer lays around every layer's outline), or
//   - within `top_mm` below a surface that faces up the build direction, or
//     within `bottom_mm` above one that faces down (the solid skins);
// every other printed voxel is CORE, printed at the infill percentage. Infill
// 100 gives the solid mass exactly. The build direction is the grid's +z (a job
// printed in another direction is turned before it reaches here).
// The solid skins a slicer lays by default (Bambu Studio: five top layers and
// three bottom layers at 0.2 mm). ASSUMED until the job states its own.
inline constexpr double kStage2TopSkinMm = 1.0;
inline constexpr double kStage2BottomSkinMm = 0.6;

PrintedMass printed_mass_shell(const VoxelGrid& grid, const std::vector<double>& density,
                               double iso, double wall_mm, double top_mm, double bottom_mm,
                               double infill_percent, double material_density_g_cm3);

// ---- Release 29 (C, D, E): what the export drops, read from the grid's bodies -----

// The grams basis a version's grams are on (analyze.cpp): the shell model at the job's
// walls, skins and infill (stage 2, no lattice), else the solid volume.
struct PieceGramsBasis {
  bool shell = false;
  double wall_mm = 0.0, top_mm = 0.0, bottom_mm = 0.0;
  double infill_percent = 100.0;
  double material_density_g_cm3 = 1.0;
};

// The kept part's voxels: every voxel of the drawn part (`part`, grid-indexed) whose
// centre lies inside a keep region, the voxels the load case freezes (loadcase.cpp,
// item KEEP). The region's air is not a kept part. Empty when `keeps` is.
std::vector<char> keep_voxel_mask(const VoxelGrid& grid, const std::vector<KeepRegion>& keeps,
                                  const std::vector<char>& part);

// Per body, 1 when the export drops it: carrying_body_shells' own decision on the grid.
// With a Load and a Fixture voxel, or a Fixture voxel and no Load voxel (and some body
// holding one), every body that carries nothing; otherwise (or when no body carries)
// every body but the largest, as the single largest shell is kept.
std::vector<char> dropped_bodies(const PrintedBodies& bodies);

// A piece carried into the frame the file is written in when its version is baked
// (export_variant_mesh's rotate_mesh, the same rotation): the centre rotated, the box
// the axis-aligned box of its eight rotated corners.
void piece_to_build_frame(DroppedPiece& piece, const BuildFrameRotation& rotation);

struct PieceList {
  std::vector<DroppedPiece> listed;  // the `max_listed` largest, largest first
  long long more_count = 0;          // the rest, summed
  double more_grams = 0.0;
  double more_share = 0.0;
};
// The bodies `dropped` marks, each with its centre, box, printed grams (one shell pass
// over a field holding only them), share of all printed voxels, and whether it has a
// voxel inside or 26-adjacent to a keep voxel (`keep_mask`, may be empty).
PieceList dropped_piece_list(const VoxelGrid& grid, const PrintedBodies& bodies,
                             const std::vector<char>& dropped, const std::vector<char>& keep_mask,
                             const PieceGramsBasis& basis, std::size_t max_listed = 64);

// Release 29 (E): a grid with a Fixture voxel, and a printed keep voxel on a body that
// holds no Fixture voxel. False when `keep_mask` is empty or no Fixture voxel is tagged.
bool kept_part_loose(const PrintedBodies& bodies, const std::vector<char>& keep_mask);

// Release 29 (D): the drawn part (`drawn`, grid-indexed) and the version's kept bodies
// (those `dropped` does not mark) each flooded 26-connected with the keep voxels left
// out. Pieces are grouped by (drawn piece, full printed body with the keep voxels): two
// pieces of one group are joined only through kept voxels. For each group of two or
// more, every piece but the largest (64 at most, largest first). A version piece's
// drawn piece is the first one the drawn flood meets it in (a piece wholly outside the
// drawn part, in a design box, has none and is not listed).
std::vector<DroppedPiece> joined_by_kept_part(const VoxelGrid& grid, const PrintedBodies& bodies,
                                              const std::vector<char>& dropped,
                                              const std::vector<char>& keep_mask,
                                              const std::vector<char>& drawn,
                                              const PieceGramsBasis& basis,
                                              std::size_t max_listed = 64);

}  // namespace topopt
