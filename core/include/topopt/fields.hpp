#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

#include "topopt/pipeline.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

// Handoff 122 — the per-voxel result FIELDS container (out/fields.bin).
//
// WHY: a LAN remote run (tools/topopt-worker + app RemoteRunner) receives each
// accepted variant's MESH + the scalar report.json, but NOT the per-voxel arrays
// the results overlays consume — so the stress overlay, flex/deflection, the
// load-path overlay and the voxel mass all rendered "n/a — computed on Mac"
// (handoff 097). This container serialises exactly those arrays so a remote run
// lights up the same overlays a local run does. It is an ADDITIVE artifact: the
// CLI writes it after a run alongside the meshes; older readers ignore it.
//
// *** WHICH FRAME THIS FILE IS IN (handoff 2026-08-01-bake-build-orientation).
// EVERYTHING HERE IS IN THE MODEL FRAME — the input geometry's own coordinates.
// The voxel grid, the per-voxel scalars and the per-node DISPLACEMENT VECTORS
// are all indexed to and expressed in the grid the solve ran on, and that grid
// never moves. The exported MESH may be rotated so the certified build direction
// is +Z in the file; this container is NOT, and must not be read as though it
// were. A viewer that draws fields.bin over the EXPORTED mesh would be mixing
// two frames — draw them over the model-frame mesh, or rotate the fields by
// run_info.json's `export_frame.rotation` first. run_info records the rotation
// precisely so this can be done; the container carries no orientation of its own
// because it has none to carry. ***
//
// FORMAT (fields.bin v1). All integers/floats little-endian. The VERSION BYTE is
// first so the schema can evolve; a reader MUST check it before anything else.
// The container is ONE run-level header (the solved grid the fields index to)
// followed by one block per ACCEPTED variant. Byte layout:
//
//   run header
//     u8    version            = kFieldsFormatVersion (1)
//     u8    reserved[3]        (0)                  -- pad the header to 4 bytes
//     i32   grid_nx            solved-grid dims (the grid every field indexes to)
//     i32   grid_ny
//     i32   grid_nz
//     f64   grid_origin_x      solved-grid minimum corner (mm)
//     f64   grid_origin_y
//     f64   grid_origin_z
//     f64   spacing            cubic voxel edge (mm)
//     f64   voxel_volume_mm3   spacing^3, carried so the app need not recompute
//     i32   variant_count      number of accepted-variant blocks that follow
//     i32   reserved           (0)
//
//   per accepted variant (variant_count of these, in ladder order)
//     f64   requested_volume_fraction   the ladder rung — the app's join key
//     f64   mass_grams                  printed mass (g); scalar summary
//     i32   support_volume_voxels       support proxy count; scalar summary
//     i32   reserved                    (0)
//     i64   von_mises_count             == grid.voxel_count()  (or 0 if absent)
//     i64   stress_tensor_count         == 6*voxel_count       (0 in v1, see below)
//     i64   displacement_count          == 3*fea_node_count    (or 0 if absent)
//     f32[von_mises_count]              per-voxel von Mises (MPa), grid-indexed
//     f32[stress_tensor_count]          per-voxel Cauchy tensor, Voigt (empty v1)
//     f32[displacement_count]           per-node displacement (mm), DOF-ordered
//
// The three arrays are stored as float32 — the SAME narrowing the bridge applies
// (OptimizeVariant carries std::vector<float>), so the wire bytes are identical
// to what the app consumes locally, not an approximation.
//
// SIZE (v1, at 128^3): von Mises 128^3*4 = 8.4 MB; displacement 3*129^3*4 =
// 25.8 MB; scalars ~52 B. ~34.1 MB / accepted variant; a 4-rung ladder ~136 MB.
// The 6-component stress tensor (another ~50 MB/variant) is DELIBERATELY omitted
// in v1: only the load->anchor flow sub-mode consumes it, and it is 60% of the
// wire cost. The block is still length-prefixed (stress_tensor_count) so a later
// version can populate it with NO format change. See the handoff for the wire
// budget.

class FieldsError : public std::runtime_error {
 public:
  explicit FieldsError(const std::string& msg) : std::runtime_error(msg) {}
};
// fields.bin could not be written or published (a full disk, or a folder that cannot be written). A FieldsError, so
// every existing catch is unchanged; release 30's carve finish reads the type (check_code "free_space").
class FieldsWriteError : public FieldsError {
 public:
  explicit FieldsWriteError(const std::string& msg) : FieldsError(msg) {}
};

// The version byte written at the head of fields.bin. Bump when the schema
// changes; readers reject an unrecognised version rather than misparse.
inline constexpr std::uint8_t kFieldsFormatVersion = 1;

// Write the fields container for `result`'s ACCEPTED variants to `path`, indexed
// to `solved_grid` (result.solved_grid — the grid the variants' von_mises /
// displacement fields are sized to). Only accepted variants are serialised (a
// cancelled/rejected terminal rung's fields are default-constructed and not part
// of the results the app shows). Writes the v1 format above. Throws FieldsError
// if the file cannot be opened/written, or if an accepted variant's field sizes
// disagree with the grid (a bug — better to fail loudly than ship a corrupt
// container the app would misindex). Returns the number of accepted variants
// written (0 writes a valid header with variant_count 0).
//
// `accepted_only = false` serialises EVERY evaluated variant that carries a
// field, regardless of verdict. The ANALYZE route needs this (task
// analyze-loadcase-resolution, N3): its one pseudo-variant mirrors the margin
// verdict, and under the default filter a REJECTED analyze wrote an EMPTY
// container — the field was computed and then dropped, so the app's Auto
// density overlay went flat exactly when the part was overstressed (when the
// field matters most). The field describes the design under the declared load
// either way; the verdict travels separately in the receipt. The optimize
// (`run`) path keeps the default — byte-identical behavior.
int write_fields_file(const std::string& path,
                      const MinimizePlasticResult& result,
                      const VoxelGrid& solved_grid,
                      bool accepted_only = true);

// The same writer over a BORROWED variant list, so a run can publish the fields
// of the rungs it has produced SO FAR (task 2026-08-03-variant-postprocessing-
// concurrency). A four-rung ladder takes hours; rung 1's von Mises field is what
// the lattice page's AUTO density grades from and what the results overlays draw,
// and it existed in memory the moment rung 1 finished — while the file that
// carries it was not written until rung 4 was done, or never, if the run died.
//
// Pointers, not copies: a per-rung flush costs no extra memory, where at 128³ a
// copy would have been ~33 MB of field per rung. As in design_store.hpp, THE
// POINTERS MUST NOT OUTLIVE THE CALL — run_job builds the list inside the
// `on_variant` callback from the live container that callback is handed, and
// drops it on return. Nothing here keeps them alive, and nothing should.
//
// Publication is ATOMIC (a rename), because the LAN worker now serves this file
// while a later rung is rewriting it.
int write_fields_file(const std::string& path,
                      const std::vector<const MinimizePlasticVariant*>& variants,
                      const VoxelGrid& solved_grid,
                      bool accepted_only = true);

// Brief E4 (Organic strength): ONE more block in fields.bin's own v1 layout, appended to a file write_fields_file
// wrote: variant_count goes up by one and a block follows the others with requested_volume_fraction = `marker`,
// mass_grams 0, support_volume_voxels 0, von_mises_count = grid.voxel_count() holding `values` (float32, grid-indexed),
// stress_tensor_count 0 and displacement_count 0. The Organic check writes the SOLID's EFFECTIVE margin per voxel this
// way (marker -1; NaN where the solid is not judged). Throws FieldsError when the file is not a v1 container of `grid`
// or `values` is not one per voxel. Published atomically, as the writer does.
void append_fields_block(const std::string& path, const VoxelGrid& grid, double marker,
                         const std::vector<float>& values);

// LOAD SCENARIOS — every scenario's OWN fields (out/scenario_fields.bin; his "the
// scenario selector changes the views", 2026-10-27). fields.bin carries the GOVERNING
// scenario's fields only, and stays exactly that; this sibling carries each
// scenario's, so the Scenario menu can swap the stress / bend / load-flow / break
// views. Same frame, grid and array layouts as fields.bin; ADDITIVE, written only on a
// run whose accepted variants carry 2+ scenarios (a run without scenarios writes none).
//
// FORMAT (scenario_fields.bin v1). Little-endian, version byte first.
//
//   run header
//     u8    version            = kScenarioFieldsFormatVersion (1)
//     u8    reserved[3]        (0)
//     i32   grid_nx            the solved grid (== fields.bin's)
//     i32   grid_ny
//     i32   grid_nz
//     f64   grid_origin_x      (mm)
//     f64   grid_origin_y
//     f64   grid_origin_z
//     f64   spacing            (mm)
//     i32   scenario_count     S, the scenarios of report.json's `scenarios`, in order
//     i32   variant_count      V, one block per ACCEPTED variant: fields.bin's blocks
//   S names
//     i32   byte_count         then that many UTF-8 bytes (no terminator)
//   per accepted variant (V of these, in fields.bin's order)
//     f64   requested_volume_fraction   the join key (fields.bin's, design.bin's)
//     i32   governing          index of the scenario whose fields are fields.bin's
//     i32   reserved           (0)
//     per scenario (S of these, in name order)
//       i64   von_mises_count     == grid.voxel_count()
//       i64   displacement_count  == 3 * fea_node_count
//       f32[von_mises_count]      per-voxel von Mises (MPa), grid-indexed
//       f32[displacement_count]   per-node displacement (mm), DOF-ordered
//
// SIZE: S x fields.bin's per-variant arrays (~34 MB per scenario per variant at
// 128^3). Atomic publish, as fields.bin. Throws FieldsError on a write failure or an
// array that disagrees with the grid; returns V (0 = nothing written).
inline constexpr std::uint8_t kScenarioFieldsFormatVersion = 1;
int write_scenario_fields_file(const std::string& path,
                               const std::vector<const MinimizePlasticVariant*>& variants,
                               const VoxelGrid& solved_grid);
int write_scenario_fields_file(const std::string& path,
                               const MinimizePlasticResult& result,
                               const VoxelGrid& solved_grid);

}  // namespace topopt
