#pragma once
// ── THE FINISH'S THIN MESH (the maintainer's 12-11 decisions "Let's do both. Weld locally and a thin mesh", "Gentle";
// agent-scratch/tosurface/plan-weld.md) ─────────────────────────────────────────────────────────────────────────────
// The finish meshes its last pass's map with marching tetrahedra on a fine grid: millions of small triangles, most of
// them on surface that hardly curves. The weld (keep regions as drawn, Keep clears cut) then holds that whole file in
// Manifold. This thins the file first: fewer, larger triangles wherever the surface allows, within stated bounds.
//
// THE METHOD: edge collapse ordered by the quadric error metric (Garland & Heckbert, SIGGRAPH '97), under bounds:
//   - the QUADRIC bound: every vertex's area-weighted RMS distance to the planes of the original triangles it stands
//     for stays within `quadric_mm` (0.007 mm, the gentle setting). A collapse is costed by the larger of its two ends'
//     RMS at the new point, so a vertex standing for a large flat area cannot dilute a small curved one's error;
//   - the HARD bound, both ways, `max_move_mm` (0.035 mm): every new vertex lies within it of the ORIGINAL surface
//     (the exact unsigned distance, MeshDistance, to the tile's original triangles), and every original vertex lies
//     within it of the new surface (each is kept attached to its nearest triangle of the new fan, measured exactly,
//     after every collapse that touches it), and so is a point every 0.15 mm or less along every BENT original edge
//     (its normals over 8 degrees apart). The second catches what a quadric misses: a thin member or a tip shortened
//     along its own sides, and a ridge drawn by small triangles chorded across with every vertex in bound.
// The new point is the merged planes' least-error point that KEEPS THE FAN'S VOLUME (Lindstrom & Turk, IEEE Vis '98),
// so chords across a curved surface do not shrink the part: the grams stay (a 10 mm sphere meshed at 0.2 mm, thinned
// to 2 % of its triangles, moves its volume by under 1e-7). Where the planes pin no point (a flat, a crease) it is the
// better end or the middle.
// A collapse is refused if it fails the link condition (the two ends share exactly the two neighbours across the
// edge: no edge on more than two triangles, the surface never pinched to a point), leaves a vertex with fewer than
// three neighbours, turns a triangle's normal by more than acos(min_normal_dot) or makes it far worse shaped, or moves
// a locked vertex. The output stays a closed 2-manifold, wound as the input. Two sheets of the surface closer than
// twice the bound could in principle be brought to touch (no geometric intersection test): the finish's walls are far
// thicker than 0.07 mm.
//
// IN FIXED TILES, ONE AT A TIME: each triangle belongs to the cube (`tile_mm`, from the mesh's lowest corner) holding
// its centroid; a vertex used by two tiles is LOCKED (never moved or removed), so the tiles always meet exactly. The
// working memory (adjacency, quadrics, the heap, the original tile's distance accelerator) is a tile's; the mesh is
// thinned in place. Collapses into a locked vertex see its whole current neighbourhood (the other tiles' triangles
// around it, already thinned or not), so a seam can never gain an edge on four triangles.
//
// DETERMINISTIC: one thread, a fixed tile order, a heap ordered by (cost, then the two local vertex ids), no hashing
// and no randomness: the same input gives the same bytes on any thread count.

#include <cstddef>
#include <functional>

#include "topopt/mesh.hpp"

namespace topopt {

struct ThinOptions {
  double quadric_mm = 0.007;    // each vertex's area-weighted RMS distance to the planes it stands for
  double max_move_mm = 0.035;   // the new surface's vertices to the old surface, and the old vertices to the new one
  double tile_mm = 64.0;        // the tile cube's side (<= 0: one tile)
  double min_normal_dot = 0.3;  // a changed triangle's normal may turn by at most acos of this
  // A vertex for which this is true is kept as it is (never moved or removed), so the surface there, every triangle
  // with three such corners, stays as meshed (the finish: near his keep regions and Keep clears, where the weld's
  // booleans cut). Null: none.
  std::function<bool(const Vec3&)> fixed;
};

struct ThinStats {
  long long triangles_in = 0, triangles_out = 0;
  long long vertices_in = 0, vertices_out = 0;
  int tiles = 0;                    // tiles holding triangles
  long long locked = 0;             // vertices on a tile seam, and (per tile) any whose fan is not a closed disk
  long long fixed = 0;              // vertices kept by ThinOptions::fixed
  long long crease_points = 0;      // points along bent original edges held to the bound as the vertices are
  long long collapses = 0;
  long long refused_topology = 0;   // the link condition, a vertex left with under three neighbours
  long long refused_shape = 0;      // a normal turned too far, a triangle made far worse shaped
  long long refused_move = 0;       // the hard bound, either way
  double max_vertex_off_mm = 0.0;   // the furthest a moved vertex stands from the original surface
  double max_original_off_mm = 0.0; // the furthest an original vertex stands from the new surface (as attached)
  long long peak_tile_triangles = 0;
  double seconds = 0.0;
};

// `m` thinned (moved in, thinned in place, unused vertices dropped; the kept vertices and triangles in their original
// order). An empty mesh is returned as it is.
TriangleMesh thin_mesh(TriangleMesh m, const ThinOptions& opt = ThinOptions{}, ThinStats* stats = nullptr);

}  // namespace topopt
