// test_to_carve_mirror.cpp -- MIRROR (stage 7 step 13): the plane, the reflection, the clip to the allowed space,
// the join with the kept cubes, the kept parts' match, the design, the finish's hook and its refusals. Hand-made
// boxes on a 12-cube grid (2 mm cubes, a 24 mm design box, so every plane is at 12 mm).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "topopt/carve_mirror.hpp"

using namespace topopt;

static int failures = 0;
static void check(bool ok, const char* what) {
  std::printf("  %s: %s\n", ok ? "pass" : "FAIL", what);
  if (!ok) ++failures;
}

static void add_box(TriangleMesh& m, Vec3 a, Vec3 b) {
  const int o = static_cast<int>(m.vertices.size());
  m.vertices.push_back({a.x, a.y, a.z});
  m.vertices.push_back({b.x, a.y, a.z});
  m.vertices.push_back({b.x, b.y, a.z});
  m.vertices.push_back({a.x, b.y, a.z});
  m.vertices.push_back({a.x, a.y, b.z});
  m.vertices.push_back({b.x, a.y, b.z});
  m.vertices.push_back({b.x, b.y, b.z});
  m.vertices.push_back({a.x, b.y, b.z});
  const int t[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
                        {3, 7, 6}, {3, 6, 2}, {0, 4, 7}, {0, 7, 3}, {1, 2, 6}, {1, 6, 5}};
  for (const auto& f : t) m.triangles.push_back({o + f[0], o + f[1], o + f[2]});
}

static VoxelGrid grid12() {
  VoxelGrid g;
  g.nx = g.ny = g.nz = 12;
  g.spacing = 2.0;
  g.origin = Vec3{0, 0, 0};
  g.tags.assign(12 * 12 * 12, VoxelTag::Interior);
  return g;
}

static bool any_vertex(const TriangleMesh& m, bool (*pred)(const Vec3&)) {
  return std::any_of(m.vertices.begin(), m.vertices.end(), pred);
}

static bool throws(const std::function<void()>& f) {
  try {
    f();
  } catch (const std::invalid_argument&) {
    return true;
  }
  return false;
}

int main() {
  const VoxelGrid g = grid12();
  const std::size_t n = g.voxel_count();
  const DesignBox box{Vec3{0, 0, 0}, Vec3{24, 24, 24}};
  const std::vector<char> all(n, 1), none(n, 0);
  TriangleMesh file;
  add_box(file, {3, 3, 3}, {9, 9, 9});  // 216 mm3, all below the X plane
  const std::vector<double> no_design;

  std::printf("the plane\n");
  check(std::fabs(carve_mirror_plane(g, all, &box, 0) - 12.0) < 1e-12, "through the design box's centre");
  std::vector<char> left(n, 0);
  for (int k = 0; k < 12; ++k)
    for (int j = 0; j < 12; ++j)
      for (int i = 2; i <= 7; ++i) left[g.index(i, j, k)] = 1;  // x in [4, 16)
  check(std::fabs(carve_mirror_plane(g, left, nullptr, 0) - 10.0) < 1e-12, "no box: the allowed cubes' centre");
  check(std::fabs(carve_mirror_plane(g, none, nullptr, 2) - 12.0) < 1e-12, "nothing allowed: the grid's centre");

  std::printf("the reflection\n");
  const CarveMirror m = carve_mirror(file, no_design, g, all, none, &box, "x", "low");
  std::printf("    in %.2f mm3, out %.2f mm3, %zu triangles\n", m.volume_in, m.volume_out, m.file.triangles.size());
  check(std::fabs(m.volume_in - 216.0) < 216.0 * 0.03, "the step's file read on the fine grid (216 mm3)");
  check(std::fabs(m.volume_out / m.volume_in - 2.0) < 0.03, "the kept half and its mirror image: twice the volume");
  check(any_vertex(m.file, [](const Vec3& v) { return v.x > 20.5; }) &&
            !any_vertex(m.file, [](const Vec3& v) { return v.x > 21.4 || (v.x > 9.4 && v.x < 14.6); }),
        "the mirror image at x 15-21, nothing between");
  check(m.clipped_cells == 0 && m.kept_cells == 0, "nothing clipped or joined in an open space");
  check(throws([&] { carve_mirror(file, no_design, g, all, none, &box, "x", "high"); }),
        "the high half holds none of the file: refused");
  check(throws([&] { carve_mirror(file, no_design, g, all, none, &box, "w", "low"); }) &&
            throws([&] { carve_mirror(file, no_design, g, all, none, &box, "x", "left"); }),
        "another word: refused");
  const CarveMirror again = carve_mirror(file, no_design, g, all, none, &box, "x", "low");
  bool same = again.file.vertices.size() == m.file.vertices.size() && again.file.triangles == m.file.triangles;
  for (std::size_t i = 0; same && i < m.file.vertices.size(); ++i)
    same = again.file.vertices[i].x == m.file.vertices[i].x && again.file.vertices[i].y == m.file.vertices[i].y &&
           again.file.vertices[i].z == m.file.vertices[i].z;
  check(same, "the same bytes run again");

  std::printf("the clip to the allowed space\n");
  std::vector<char> slab = all;
  for (int k = 0; k < 12; ++k)
    for (int j = 0; j < 12; ++j)
      for (int i = 8; i <= 9; ++i) slab[g.index(i, j, k)] = 0;  // a no-grow slab at x 16-20
  const CarveMirror c = carve_mirror(file, no_design, g, slab, none, &box, "x", "low");
  std::printf("    out %.2f mm3, %lld cells clipped\n", c.volume_out, c.clipped_cells);
  check(c.clipped_cells > 0, "cells clipped");
  check(std::fabs(c.volume_out / c.volume_in - 4.0 / 3.0) < 0.06, "the mirror image less the slab (x 15-16 and 20-21)");
  check(!any_vertex(c.file, [](const Vec3& v) { return v.x > 16.6 && v.x < 19.4; }), "nothing inside the slab");

  std::printf("the join with the kept cubes\n");
  std::vector<char> kept(n, 0);
  kept[g.index(9, 9, 9)] = 1;  // a kept cube at 18-20 on every axis, which the mirror image does not reach
  const CarveMirror kj = carve_mirror(file, no_design, g, all, kept, &box, "x", "low");
  std::printf("    out %.2f mm3, %lld kept cells joined, match %.2f\n", kj.volume_out, kj.kept_cells, kj.match);
  check(kj.kept_cells > 0, "the kept cube joined");
  check(std::fabs(kj.volume_out - kj.volume_in * 2.0 - 8.0) < 0.03 * kj.volume_in, "its 8 mm3 added");
  check(any_vertex(kj.file, [](const Vec3& v) { return v.x > 17.5 && v.y > 17.5 && v.z > 17.5; }), "it is in the file");
  check(kj.match == 0.0, "a kept cube with no mirror image: match 0");

  std::printf("the kept parts' match\n");
  std::vector<char> pair(n, 0);
  pair[g.index(1, 1, 1)] = pair[g.index(10, 1, 1)] = 1;  // mirror images across X only
  const auto mm = carve_mirror_match(g, pair, all, &box);
  check(mm[0] == 1.0 && mm[1] == 0.0 && mm[2] == 0.0, "X matches, Y and Z do not");
  const auto empty = carve_mirror_match(g, none, all, &box);
  check(empty[0] == 1.0 && empty[1] == 1.0 && empty[2] == 1.0, "no kept cube: every plane matches");

  std::printf("the design\n");
  std::vector<double> d(n, 0.0);
  d[g.index(2, 5, 5)] = 1.0;   // centre x 5 -> 19, cube 9
  d[g.index(10, 0, 0)] = 1.0;  // on the mirrored side: replaced by the image of cube 1 (empty)
  std::vector<char> al = all;
  al[g.index(9, 6, 6)] = 0;
  d[g.index(2, 6, 6)] = 1.0;   // its image falls on a cube that is not allowed
  const CarveMirror dm = carve_mirror(file, d, g, al, pair, &box, "x", "low");
  check(dm.design[g.index(2, 5, 5)] == 1.0 && std::fabs(dm.design[g.index(9, 5, 5)] - 1.0) < 1e-12,
        "the kept half's cube and its image");
  check(dm.design[g.index(10, 0, 0)] == 0.0, "the other half's own cube gone");
  check(dm.design[g.index(9, 6, 6)] == 0.0, "nothing on a cube that is not allowed");
  check(dm.design[g.index(10, 1, 1)] == 1.0, "every kept cube solid");

  std::printf("the finish's hook\n");
  std::vector<double> dd = d;
  double grams = 100.0;
  std::string rec;
  const TriangleMesh same_file = carve_mirror_input("", "", file, dd, g, all, pair, &box, &grams, &rec);
  check(same_file.vertices.size() == file.vertices.size() && grams == 100.0 && dd == d,
        "no mirror: the file, the design and the grams as they were");
  check(rec.find("\"mirror_match\": {\"x\": 1, \"y\": 0, \"z\": 0}") != std::string::npos &&
            rec.find("\"mirror\":") == std::string::npos,
        "no mirror: the record holds the three planes' match only");
  const TriangleMesh mf = carve_mirror_input("x", "low", file, dd, g, all, none, &box, &grams, &rec);
  std::printf("    grams kept %.2f; %s\n", grams, rec.c_str());
  check(std::fabs(grams - 200.0) < 6.0, "the grams kept scaled by the volume");
  check(mf.triangles.size() == m.file.triangles.size() && dd[g.index(9, 5, 5)] > 0.99, "the mirrored file and design");
  check(rec.find("\"mirror\": {\"plane\": \"x\", \"keep\": \"low\", \"plane_mm\": 12,") != std::string::npos,
        "the record names the plane and the half");
  double no_target = -1.0;
  (void)carve_mirror_input("x", "low", file, dd, g, all, none, &box, &no_target, &rec);
  check(no_target == -1.0, "no grams to keep: none made up");

  std::printf("%s\n", failures == 0 ? "ALL PASS" : "FAILURES");
  return failures == 0 ? 0 : 1;
}
