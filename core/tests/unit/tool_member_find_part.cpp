// TO rebuild stage 4a, a look tool (not a test): run find_members (topopt/member_find.hpp)
// on a REAL part and write what it found as JSON, for pictures. No stress, no solve.
//
//   to_member_find_part <part.stl> <voxel_mm> <max_long_side_voxels> <out.json> [max_thickness_voxels]
//
// The part is read with read_stl_file, voxelised with voxelize() at
// resolution = min(ceil(longest side / voxel_mm), max_long_side_voxels), and each
// voxel's FILL (the share of it inside the surface) counted by file_fill_fractions
// (sub 4). A voxel with any fill is tagged Interior (the design-domain reading the
// run gives find_members), the rest Empty. find_members runs with the thickness
// limit max_thickness_voxels (default 6). JSON: grid, counts, run time, and per
// member its skeleton points (mm), thickness per point (voxels), cut centre and
// normal, thickness at the cut in voxels and mm, length (mm).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "topopt/file_fill.hpp"
#include "topopt/member_find.hpp"
#include "topopt/stl.hpp"
#include "topopt/voxel.hpp"

using namespace topopt;

int main(int argc, char** argv) {
  if (argc < 5) {
    std::fprintf(stderr,
                 "usage: %s <part.stl> <voxel_mm> <max_long_side_voxels> <out.json> [max_thickness_voxels]\n",
                 argv[0]);
    return 2;
  }
  const std::string in = argv[1];
  const double voxel_mm = std::atof(argv[2]);
  const int max_long = std::atoi(argv[3]);
  const std::string out_path = argv[4];
  const double max_t = argc > 5 ? std::atof(argv[5]) : 6.0;

  const auto t0 = std::chrono::steady_clock::now();
  const StlMesh stl = read_stl_file(in);
  const TriangleMesh& mesh = stl.mesh;
  Vec3 lo = mesh.vertices.front(), hi = mesh.vertices.front();
  for (const Vec3& p : mesh.vertices) {
    lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
    hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
  }
  const double longest = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
  const int res = std::min(max_long, static_cast<int>(std::ceil(longest / voxel_mm)));
  VoxelGrid grid = voxelize(mesh, res);
  const std::vector<double> fill = file_fill_fractions(mesh, grid, 4);
  std::size_t tagged = 0;
  for (std::size_t v = 0; v < fill.size(); ++v) {
    grid.tags[v] = fill[v] > 0.0 ? VoxelTag::Interior : VoxelTag::Empty;
    tagged += fill[v] > 0.0 ? 1 : 0;
  }
  const auto t1 = std::chrono::steady_clock::now();

  MemberFindOptions opt;
  opt.max_thickness_voxels = max_t;
  const MemberFind mf = find_members(grid, fill, opt);
  const auto t2 = std::chrono::steady_clock::now();
  const double s_vox = std::chrono::duration<double>(t1 - t0).count();
  const double s_find = std::chrono::duration<double>(t2 - t1).count();

  double thinnest = 0.0;
  for (const FoundMember& m : mf.members)
    if (thinnest == 0.0 || m.thickness_voxels_at_cut < thinnest) thinnest = m.thickness_voxels_at_cut;

  FILE* f = std::fopen(out_path.c_str(), "w");
  if (!f) {
    std::fprintf(stderr, "cannot write %s\n", out_path.c_str());
    return 1;
  }
  std::fprintf(f, "{\n\"part\": \"%s\",\n", in.c_str());
  std::fprintf(f, "\"grid\": {\"nx\": %d, \"ny\": %d, \"nz\": %d, \"spacing_mm\": %.6f, \"origin\": [%.6f, %.6f, %.6f]},\n",
               grid.nx, grid.ny, grid.nz, grid.spacing, grid.origin.x, grid.origin.y, grid.origin.z);
  std::fprintf(f, "\"max_thickness_voxels\": %.3f,\n\"solid_voxels\": %zu,\n\"skeleton_voxels\": %zu,\n", max_t, tagged,
               mf.skeleton_voxels);
  std::fprintf(f, "\"runs\": %d,\n\"member_count\": %zu,\n\"thinnest_voxels\": %.4f,\n", mf.runs, mf.members.size(),
               thinnest);
  std::fprintf(f, "\"seconds_voxelise\": %.3f,\n\"seconds_find\": %.3f,\n\"members\": [\n", s_vox, s_find);
  for (std::size_t m = 0; m < mf.members.size(); ++m) {
    const FoundMember& fm = mf.members[m];
    std::fprintf(f, "{\"points\": [");
    for (std::size_t p = 0; p < fm.points.size(); ++p)
      std::fprintf(f, "%s[%.4f, %.4f, %.4f]", p ? ", " : "", fm.points[p].x, fm.points[p].y, fm.points[p].z);
    std::fprintf(f, "],\n \"thickness_voxels\": [");
    for (std::size_t p = 0; p < fm.thickness_voxels.size(); ++p)
      std::fprintf(f, "%s%.3f", p ? ", " : "", std::isfinite(fm.thickness_voxels[p]) ? fm.thickness_voxels[p] : -1.0);
    std::fprintf(f, "],\n \"cut_point\": [%.4f, %.4f, %.4f], \"cut_normal\": [%.5f, %.5f, %.5f],\n", fm.cut_point.x,
                 fm.cut_point.y, fm.cut_point.z, fm.cut_normal.x, fm.cut_normal.y, fm.cut_normal.z);
    std::fprintf(f, " \"thickness_voxels_at_cut\": %.4f, \"thickness_mm\": %.4f, \"length_mm\": %.4f}%s\n",
                 fm.thickness_voxels_at_cut, fm.thickness_mm, fm.length_mm, m + 1 < mf.members.size() ? "," : "");
  }
  std::fprintf(f, "]\n}\n");
  std::fclose(f);
  std::printf("%s: grid %dx%dx%d at %.4f mm, solid %zu, skeleton %zu, runs %d, members %zu, thinnest %.3f vox, "
              "voxelise %.1f s, find %.1f s\n",
              in.c_str(), grid.nx, grid.ny, grid.nz, grid.spacing, tagged, mf.skeleton_voxels, mf.runs,
              mf.members.size(), thinnest, s_vox, s_find);
  return 0;
}
