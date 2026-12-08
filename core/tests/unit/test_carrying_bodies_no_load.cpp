// test_carrying_bodies_no_load — release 29, F2: with NO Load voxel and at least one
// Fixture voxel (a self-weight job, or any job whose loads are not Load-tagged), the
// export carries the bodies that reach an anchor, not the single largest shell.
//
// Hand-made grids through printed_bodies / carrying_body_shells; no solve.
//   1. Two anchored bodies and a bigger floating one: both anchored bodies are kept,
//      the floating one is dropped (the old rule kept the floating one alone).
//   2. One anchored body that is NOT the largest: it is kept (the old rule kept the
//      wrong one).
//   3. Fixture voxels, but none in a printed body: "none held"; the mesh stays the
//      largest shell, as before.
//   3b. No tag at all (anchors that are not Fixture-tagged): today's rule, unchanged:
//      not "none held", the largest shell.
//   4. The largest body is the only anchored one: on this made case the same bytes as
//      keep_largest_component (measured here, not traced for every field).
//   5. With Load voxels nothing changed: the values the base build (4ce123c2) gives,
//      pinned (Load + Fixture: every body holding either is kept; a Load and no
//      Fixture: the largest shell).
//   6. R3: check_v3 carries carrying_body_shells' none-held status (V3Report::none_held)
//      for the smooth_factor 1 export.
//   7. C: one large anchored body, two unanchored ones, a keep region beside one of
//      them: the dropped list's centres, boxes, shares, grams and touches flags.
//   8. C: 70 dropped crumbs: 64 listed, the other 6 summed.
//   9. D: a bar cut in two under a kept boss: the smaller side is listed; uncut, none.
//  10. D: two arms meeting only at a kept boss: no note uncut; one arm cut again under a
//      second kept boss: that arm's smaller piece is listed.
//  11. E: a kept part on a body reaching no anchor, under applied loads and under self
//      weight; joined, it is not loose; with no Fixture voxel nothing changes.
//  12. D: two anchored bodies cut apart, a kept boss joining nothing: no note.
//  13. E/C: the design's blob in a keep region's air is not a kept part; a part voxel is.
//  14. C: a piece carried into a baked file's frame.

#include "topopt/failure_notice.hpp"
#include "topopt/mesh.hpp"
#include "topopt/pipeline.hpp"
#include "topopt/printed_mass.hpp"
#include "topopt/voxel.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace topopt;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                          \
  do {                                                            \
    ++g_checks;                                                   \
    if (!(cond)) {                                                \
      ++g_failures;                                               \
      std::fprintf(stderr, "FAIL (line %d): %s\n", __LINE__, msg); \
    }                                                             \
  } while (0)

namespace {

struct Box {
  int i0, j0, k0, n;  // a cube of n voxels a side
};

struct Field {
  VoxelGrid g;
  std::vector<double> rho;
};

// A 40 x 12 x 12 grid, every voxel Interior; the boxes printed (density 1), the rest
// empty material (density 0). `fixture` / `load`: one voxel of that box tagged.
Field make(const std::vector<Box>& boxes, const std::vector<int>& fixture_box,
           const std::vector<int>& load_box) {
  Field f;
  f.g.nx = 40;
  f.g.ny = 12;
  f.g.nz = 12;
  f.g.spacing = 1.0;
  f.g.origin = Vec3{0.0, 0.0, 0.0};
  f.g.tags.assign(static_cast<std::size_t>(f.g.nx) * f.g.ny * f.g.nz, VoxelTag::Interior);
  f.rho.assign(f.g.voxel_count(), 0.0);
  for (const Box& b : boxes)
    for (int k = b.k0; k < b.k0 + b.n; ++k)
      for (int j = b.j0; j < b.j0 + b.n; ++j)
        for (int i = b.i0; i < b.i0 + b.n; ++i) f.rho[f.g.index(i, j, k)] = 1.0;
  for (int bi : fixture_box) {
    const Box& b = boxes[static_cast<std::size_t>(bi)];
    f.g.tags[f.g.index(b.i0, b.j0, b.k0)] = VoxelTag::Fixture;
  }
  for (int bi : load_box) {
    const Box& b = boxes[static_cast<std::size_t>(bi)];
    f.g.tags[f.g.index(b.i0 + b.n - 1, b.j0, b.k0)] = VoxelTag::Load;
  }
  return f;
}

// Does the mesh have a vertex inside box b (grown half a voxel)?
bool touches(const TriangleMesh& m, const Box& b) {
  for (const Vec3& p : m.vertices)
    if (p.x >= b.i0 - 0.5 && p.x <= b.i0 + b.n + 0.5 && p.y >= b.j0 - 0.5 &&
        p.y <= b.j0 + b.n + 0.5 && p.z >= b.k0 - 0.5 && p.z <= b.k0 + b.n + 0.5)
      return true;
  return false;
}

bool same_mesh(const TriangleMesh& a, const TriangleMesh& b) {
  if (a.vertices.size() != b.vertices.size() || a.triangles.size() != b.triangles.size())
    return false;
  for (std::size_t v = 0; v < a.vertices.size(); ++v)
    if (a.vertices[v].x != b.vertices[v].x || a.vertices[v].y != b.vertices[v].y ||
        a.vertices[v].z != b.vertices[v].z)
      return false;
  for (std::size_t t = 0; t < a.triangles.size(); ++t)
    if (a.triangles[t] != b.triangles[t]) return false;
  return true;
}

bool near(double a, double b) { return std::fabs(a - b) <= 1e-9 * (1.0 + std::fabs(b)); }
bool near3(const Vec3& a, double x, double y, double z) {
  return near(a.x, x) && near(a.y, y) && near(a.z, z);
}

// A 40 x 12 x 12 grid (spacing 1), every voxel Interior, the boxes [lo, hi] (inclusive
// voxel ranges) printed, the rest at 0.
struct Range {
  int i0, i1, j0, j1, k0, k1;
};
Field made(const std::vector<Range>& on, const std::vector<Range>& off = {}) {
  Field f;
  f.g.nx = 40;
  f.g.ny = 12;
  f.g.nz = 12;
  f.g.spacing = 1.0;
  f.g.origin = Vec3{0.0, 0.0, 0.0};
  f.g.tags.assign(static_cast<std::size_t>(f.g.nx) * f.g.ny * f.g.nz, VoxelTag::Interior);
  f.rho.assign(f.g.voxel_count(), 0.0);
  for (const Range& r : on)
    for (int k = r.k0; k <= r.k1; ++k)
      for (int j = r.j0; j <= r.j1; ++j)
        for (int i = r.i0; i <= r.i1; ++i) f.rho[f.g.index(i, j, k)] = 1.0;
  for (const Range& r : off)
    for (int k = r.k0; k <= r.k1; ++k)
      for (int j = r.j0; j <= r.j1; ++j)
        for (int i = r.i0; i <= r.i1; ++i) f.rho[f.g.index(i, j, k)] = 0.0;
  return f;
}
// The keep region holding exactly the voxel centres of `r`.
KeepRegion keep_of(const Range& r) {
  KeepRegion k;
  k.min = Vec3{r.i0 + 0.25, r.j0 + 0.25, r.k0 + 0.25};
  k.max = Vec3{r.i1 + 0.75, r.j1 + 0.75, r.k1 + 0.75};
  return k;
}
std::vector<char> printed_mask(const Field& f) {
  std::vector<char> m(f.g.voxel_count(), 0);
  for (std::size_t i = 0; i < m.size(); ++i) m[i] = f.rho[i] > 0.5;
  return m;
}

}  // namespace

int main() {
  // Three bodies, 3 voxels apart: two 3-cubes and a 5-cube (the largest).
  const Box s1{2, 2, 2, 3}, s2{9, 2, 2, 3}, big{20, 2, 2, 5};
  const std::vector<Box> three{s1, s2, big};

  {  // 1. two anchored bodies + a bigger floating one
    const Field f = make(three, {0, 1}, {});
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, printed_bodies(f.g, f.rho, 0.5));
    CHECK(!s.none_held, "1: held");
    CHECK(s.bodies_exported == 2 && s.specks_dropped == 1 && !s.same_as_largest,
          "1: both anchored bodies exported, the floating one dropped");
    CHECK(touches(s.mesh, s1) && touches(s.mesh, s2) && !touches(s.mesh, big),
          "1: the file holds the two anchored bodies and not the bigger floating one");
  }
  {  // 2. one anchored body, not the largest
    const Field f = make(three, {1}, {});
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, printed_bodies(f.g, f.rho, 0.5));
    CHECK(!s.none_held && s.bodies_exported == 1 && s.specks_dropped == 2,
          "2: the one anchored body is exported, the other two dropped");
    CHECK(touches(s.mesh, s2) && !touches(s.mesh, big) && !touches(s.mesh, s1),
          "2: the anchored body is kept, not the largest (the old rule kept the wrong one)");
  }
  {  // 3. Fixture voxels, none in a printed body
    Field f = make(three, {}, {});
    f.g.tags[f.g.index(35, 10, 10)] = VoxelTag::Fixture;  // an anchor no body reaches
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, pb);
    CHECK(printed_bodies_none_held(pb) && s.none_held, "3: none held is reported");
    CHECK(s.same_as_largest && same_mesh(s.mesh, keep_largest_component(raw)),
          "3: the mesh stays the largest shell, byte for byte (callers that read only it)");
  }
  {  // 3b. no tag at all: today's rule
    const Field f = make(three, {}, {});
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, pb);
    CHECK(!printed_bodies_none_held(pb) && !s.none_held,
          "3b: no Fixture voxel at all: never none held (no refusal)");
    CHECK(s.same_as_largest && s.bodies_exported == 0 && s.specks_dropped == 0 &&
              same_mesh(s.mesh, keep_largest_component(raw)),
          "3b: no Fixture voxel at all: the largest shell, as on the base build");
  }
  {  // 4. the largest body is the only anchored one: the same bytes as before
    const Field f = make(three, {2}, {});
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, printed_bodies(f.g, f.rho, 0.5));
    CHECK(!s.none_held && s.same_as_largest &&
              same_mesh(s.mesh, keep_largest_component(raw)),
          "4: the largest body alone anchored: exactly keep_largest_component's mesh");
  }
  {  // 5a. Load + Fixture (decidable): unchanged. Base pins: 2 exported, 1 speck.
    const Field f = make(three, {0}, {1});
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, pb);
    CHECK(!printed_bodies_none_held(pb) && !s.none_held, "5a: a Load voxel: never none held");
    CHECK(s.bodies_exported == 2 && s.specks_dropped == 1 && !s.same_as_largest &&
              touches(s.mesh, s1) && touches(s.mesh, s2) && !touches(s.mesh, big),
          "5a: as on the base build: the anchored and the loaded body, not the speck");
  }
  {  // 5b. A Load and no Fixture (not decidable): unchanged. Base pins: the largest shell.
    const Field f = make(three, {}, {0});
    const TriangleMesh raw = marching_cubes(f.g, f.rho, 0.5);
    const BodyShells s = carrying_body_shells(raw, f.g, printed_bodies(f.g, f.rho, 0.5));
    CHECK(!s.none_held && s.same_as_largest && s.bodies_exported == 0 &&
              s.specks_dropped == 0 && same_mesh(s.mesh, keep_largest_component(raw)),
          "5b: as on the base build: the largest shell (the gap is reported, not changed)");
  }

  {  // 6. R3: check_v3 hands on none-held (the smooth_factor 1 export reads it)
    Field none = make(three, {}, {});
    none.g.tags[none.g.index(35, 10, 10)] = VoxelTag::Fixture;
    CHECK(check_v3(none.g, none.rho, 0.5).none_held,
          "6: an anchor no printed body reaches: V3Report::none_held");
    const Field held = make(three, {0, 1}, {});
    CHECK(!check_v3(held.g, held.rho, 0.5).none_held, "6: anchored bodies: not none held");
  }
  PieceGramsBasis solid;
  solid.material_density_g_cm3 = 1.24;
  {  // 7. C: the dropped list
    Field f = made({{2, 7, 2, 7, 2, 7}, {12, 14, 2, 4, 2, 4}, {20, 21, 2, 3, 2, 3}});
    f.g.tags[f.g.index(2, 2, 2)] = VoxelTag::Fixture;
    f.g.tags[f.g.index(7, 2, 2)] = VoxelTag::Load;
    // The drawn part fills the grid here (a solid block carved down), so the region's
    // voxels are part voxels: the kept part.
    const std::vector<char> keep = keep_voxel_mask(
        f.g, {keep_of({15, 15, 2, 4, 2, 4})}, std::vector<char>(f.g.voxel_count(), 1));
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    const std::vector<char> dropped = dropped_bodies(pb);
    const PieceList l = dropped_piece_list(f.g, pb, dropped, keep, solid);
    CHECK(l.listed.size() == 2 && l.more_count == 0, "7: two dropped bodies, nothing summed");
    if (l.listed.size() == 2) {
      const DroppedPiece& a = l.listed[0];
      const DroppedPiece& b = l.listed[1];
      CHECK(near3(a.center_mm, 13.5, 3.5, 3.5) && near3(a.box_min_mm, 12, 2, 2) &&
                near3(a.box_max_mm, 15, 5, 5),
            "7: the larger dropped body first, its centre and box");
      CHECK(near(a.share, 27.0 / 251.0) && near(a.grams, 27 * 1e-3 * 1.24) && a.touches_kept_part,
            "7: its share of all printed voxels, its grams, and it touches the keep region");
      CHECK(near3(b.center_mm, 21, 3, 3) && near3(b.box_min_mm, 20, 2, 2) &&
                near3(b.box_max_mm, 22, 4, 4) && near(b.share, 8.0 / 251.0) &&
                !b.touches_kept_part,
            "7: the smaller one, away from the keep region");
    }
    PieceGramsBasis shell = solid;
    shell.shell = true;
    shell.wall_mm = 0.8;
    shell.infill_percent = 100.0;
    const PieceList s100 = dropped_piece_list(f.g, pb, dropped, keep, shell);
    CHECK(s100.listed.size() == 2 && near(s100.listed[0].grams, 27 * 1e-3 * 1.24),
          "7: the shell model at 100 % infill gives the solid grams");
    shell.infill_percent = 20.0;
    const PieceList s20 = dropped_piece_list(f.g, pb, dropped, keep, shell);
    CHECK(s20.listed.size() == 2 && s20.listed[0].grams < s100.listed[0].grams &&
              s20.listed[0].grams > 0.0,
          "7: printed grams at 20 % infill are under the solid grams");
    const PieceList none = dropped_piece_list(f.g, pb, std::vector<char>(pb.bodies.size(), 0),
                                              keep, solid);
    CHECK(none.listed.empty() && none.more_count == 0, "7: nothing dropped, nothing listed");
  }
  {  // 8. C: 70 crumbs
    std::vector<Range> on{{2, 5, 2, 5, 2, 5}};
    const int rows[4][2] = {{8, 8}, {8, 10}, {10, 8}, {10, 10}};
    for (int r = 0, n = 0; r < 4; ++r)
      for (int i = 0; i < 40 && n < 70; i += 2, ++n)
        on.push_back({i, i, rows[r][0], rows[r][0], rows[r][1], rows[r][1]});
    Field f = made(on);
    f.g.tags[f.g.index(2, 2, 2)] = VoxelTag::Fixture;
    f.g.tags[f.g.index(5, 2, 2)] = VoxelTag::Load;
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    const PieceList l = dropped_piece_list(f.g, pb, dropped_bodies(pb), {}, solid);
    CHECK(pb.bodies.size() == 71 && l.listed.size() == 64 && l.more_count == 6,
          "8: 70 crumbs: 64 listed, 6 summed");
    CHECK(near(l.more_grams, 6 * 1e-3 * 1.24) && near(l.more_share, 6.0 / 134.0),
          "8: the summed line's grams and share");
  }
  {  // 9. D: a bar cut in two under a kept boss
    const Range bar{0, 29, 2, 5, 2, 5}, boss{13, 16, 2, 5, 6, 9};
    const std::vector<char> drawn = printed_mask(made({bar, boss}));
    const std::vector<char> keep = keep_voxel_mask(made({}).g, {keep_of(boss)}, drawn);
    for (int cut = 0; cut < 2; ++cut) {
      Field f = cut ? made({bar, boss}, {{15, 15, 2, 5, 2, 5}}) : made({bar, boss});
      f.g.tags[f.g.index(0, 2, 2)] = VoxelTag::Fixture;
      f.g.tags[f.g.index(29, 2, 2)] = VoxelTag::Load;
      const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
      const std::vector<char> dropped = dropped_bodies(pb);
      const std::vector<DroppedPiece> j = joined_by_kept_part(f.g, pb, dropped, keep, drawn, solid);
      if (!cut) {
        CHECK(j.empty(), "9: uncut: no note");
        continue;
      }
      CHECK(pb.bodies.size() == 1 && j.size() == 1, "9: cut under the boss: one piece listed");
      if (j.size() == 1)
        CHECK(near3(j[0].center_mm, 23.0, 4.0, 4.0) && near3(j[0].box_min_mm, 16, 2, 2) &&
                  near3(j[0].box_max_mm, 30, 6, 6) && near(j[0].share, 224.0 / 528.0) &&
                  j[0].touches_kept_part,
              "9: the smaller side (14 x 4 x 4), its share, touching the kept boss");
      CHECK(!kept_part_loose(pb, keep), "9: the kept boss is on the anchored body");
    }
  }
  {  // 10. D: two arms meeting only at a kept boss
    const Range arm1{0, 11, 2, 5, 2, 5}, hub{12, 17, 2, 5, 2, 5}, arm2{18, 29, 2, 5, 2, 5},
        boss2{22, 25, 2, 5, 6, 9};
    const std::vector<char> drawn = printed_mask(made({arm1, hub, arm2, boss2}));
    const std::vector<char> keep =
        keep_voxel_mask(made({}).g, {keep_of(hub), keep_of(boss2)}, drawn);
    for (int cut = 0; cut < 2; ++cut) {
      Field f = cut ? made({arm1, hub, arm2, boss2}, {{23, 23, 2, 5, 2, 5}})
                    : made({arm1, hub, arm2, boss2});
      f.g.tags[f.g.index(0, 2, 2)] = VoxelTag::Fixture;
      f.g.tags[f.g.index(29, 2, 2)] = VoxelTag::Load;
      const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
      const std::vector<DroppedPiece> j =
          joined_by_kept_part(f.g, pb, dropped_bodies(pb), keep, drawn, solid);
      if (!cut) {
        CHECK(j.empty(), "10: two arms drawn apart, uncut: no note");
        continue;
      }
      CHECK(j.size() == 1, "10: the arm cut again under a second kept boss: one piece listed");
      if (j.size() == 1)
        CHECK(near3(j[0].center_mm, 20.5, 4.0, 4.0) && near3(j[0].box_min_mm, 18, 2, 2) &&
                  near3(j[0].box_max_mm, 23, 6, 6),
              "10: its smaller piece (5 x 4 x 4)");
    }
  }
  {  // 11. E: a kept part loose
    const Range body{2, 9, 2, 9, 2, 9}, block{20, 23, 2, 5, 2, 5}, web{10, 19, 2, 3, 2, 3};
    const std::vector<char> keep =
        keep_voxel_mask(made({}).g, {keep_of(block)}, printed_mask(made({body, web, block})));
    auto loose = [&](bool joined, bool fixture, bool load) {
      Field f = joined ? made({body, web, block}) : made({body, block});
      if (fixture) f.g.tags[f.g.index(2, 2, 2)] = VoxelTag::Fixture;
      if (load) f.g.tags[f.g.index(9, 9, 9)] = VoxelTag::Load;
      return kept_part_loose(printed_bodies(f.g, f.rho, 0.5), keep);
    };
    CHECK(loose(false, true, true), "11: applied loads: a kept block on no anchored body is loose");
    CHECK(!loose(true, true, true), "11: applied loads: joined to the anchored body, not loose");
    CHECK(loose(false, true, false), "11: self weight: the kept block reaches no anchor: loose");
    CHECK(!loose(false, false, true), "11: no Fixture voxel: nothing changes");
    CHECK(!kept_part_loose(printed_bodies(made({body, block}).g, made({body, block}).rho, 0.5), {}),
          "11: no keep regions: nothing changes");
    CHECK(std::string(kNotHeldKeptPartLooseReason) ==
              "not held: one of your kept parts is not joined to the part" &&
              failure_code_for_rejection(kNotHeldKeptPartLooseReason) == "kept_part_loose",
          "11: the refusal's words and its notice code");
  }

  {  // 12. stage 6 (review C): two anchored bodies the design cut apart, a kept boss
     // elsewhere that joins nothing: no note (the pieces are two bodies, not one body
     // joined through the kept part).
    const Range bar{0, 29, 2, 5, 2, 5}, boss{2, 5, 2, 5, 6, 9};
    const std::vector<char> drawn = printed_mask(made({bar, boss}));
    const std::vector<char> keep = keep_voxel_mask(made({}).g, {keep_of(boss)}, drawn);
    Field f = made({bar, boss}, {{15, 15, 2, 5, 2, 5}});
    f.g.tags[f.g.index(0, 2, 2)] = VoxelTag::Fixture;
    f.g.tags[f.g.index(29, 2, 2)] = VoxelTag::Fixture;
    f.g.tags[f.g.index(29, 5, 5)] = VoxelTag::Load;
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    CHECK(pb.bodies.size() == 2 &&
              joined_by_kept_part(f.g, pb, dropped_bodies(pb), keep, drawn, solid).empty(),
          "12: two anchored bodies cut apart, the kept boss joining nothing: no note");
  }
  {  // 13. stage 6 (review B): the kept part is the drawn part inside the region, not the
     // region's air. On a design-box grid the design's own blob floating inside a keep
     // region, away from every part voxel, is not a kept part (only a dropped piece);
     // a loose part voxel inside the region is.
    const Range body{2, 9, 2, 9, 2, 9}, blob{20, 23, 2, 5, 2, 5}, region{18, 25, 0, 7, 0, 7};
    Field f = made({body, blob});
    f.g.tags[f.g.index(2, 2, 2)] = VoxelTag::Fixture;
    f.g.tags[f.g.index(9, 9, 9)] = VoxelTag::Load;
    const PrintedBodies pb = printed_bodies(f.g, f.rho, 0.5);
    const std::vector<char> part_body = printed_mask(made({body}));        // drawn: the body
    const std::vector<char> part_both = printed_mask(made({body, blob}));  // drawn: both
    const std::vector<char> air = keep_voxel_mask(f.g, {keep_of(region)}, part_body);
    CHECK(!kept_part_loose(pb, air), "13: the design's blob in the region's air: not refused");
    const PieceList l = dropped_piece_list(f.g, pb, dropped_bodies(pb), air, solid);
    CHECK(l.listed.size() == 1 && !l.listed[0].touches_kept_part,
          "13: it is a dropped piece, touching no kept part");
    CHECK(kept_part_loose(pb, keep_voxel_mask(f.g, {keep_of(region)}, part_both)),
          "13: a loose part voxel inside the region: refused");
  }
  {  // 14. stage 6 (review note 8): a piece in a baked file's frame
    DroppedPiece d;
    d.center_mm = Vec3{1.0, 2.0, 3.0};
    d.box_min_mm = Vec3{0.0, 1.0, 2.0};
    d.box_max_mm = Vec3{2.0, 4.0, 3.5};
    const BuildFrameRotation r = build_frame_rotation(Vec3{1.0, 0.0, 0.0});
    piece_to_build_frame(d, r);
    const Vec3 c = to_build_frame(r, Vec3{1.0, 2.0, 3.0});
    CHECK(near3(d.center_mm, c.x, c.y, c.z), "14: the centre is rotated");
    bool inside = true;
    for (int k = 0; k < 8; ++k) {
      const Vec3 q = to_build_frame(r, Vec3{(k & 1) ? 2.0 : 0.0, (k & 2) ? 4.0 : 1.0,
                                            (k & 4) ? 3.5 : 2.0});
      inside = inside && q.x >= d.box_min_mm.x - 1e-12 && q.x <= d.box_max_mm.x + 1e-12 &&
               q.y >= d.box_min_mm.y - 1e-12 && q.y <= d.box_max_mm.y + 1e-12 &&
               q.z >= d.box_min_mm.z - 1e-12 && q.z <= d.box_max_mm.z + 1e-12;
    }
    const double vol = (d.box_max_mm.x - d.box_min_mm.x) * (d.box_max_mm.y - d.box_min_mm.y) *
                       (d.box_max_mm.z - d.box_min_mm.z);
    CHECK(inside && near(vol, 2.0 * 3.0 * 1.5),
          "14: the box is the axis-aligned box of the rotated corners (a cube-axis turn)");
  }

  std::printf("test_carrying_bodies_no_load: %d/%d checks passed\n", g_checks - g_failures,
              g_checks);
  return g_failures == 0 ? 0 : 1;
}
