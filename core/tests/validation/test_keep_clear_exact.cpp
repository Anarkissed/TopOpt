// KEEP CLEAR, EXACTLY (reviewer's ruling 2026-11-03 19:55, FINDING 1): a file prints
// nothing inside a Keep clear. The exports put material there on 7 of his jobs (up to
// 14,988 voxels on efe18e33 by the voxel test, against 0 in the designs), so every file
// is cut out of its Keep clears by Manifold: file - (Keep clears - part).
//
// On a block (40 x 20 x 10 mm, built here with Manifold) with a vertical bore r 3, and a
// "file" that is the block plus material in the air where a voxel export puts it:
//   a plug inside the bore, a pad r 6 on the top face around the bore (over the bore's
//   mouth too), a bump under a TILTED face slab, and a bump far from every Keep clear.
// Keep clears (manual primitives, the app's form): a bolt on the bore (keep-out r 5,
// 2 mm past each end) and a face slab whose normal leans 30 degrees from Z.
//   (a) no point inside a Keep clear and outside the part is in the cut file;
//   (b) the part's own material inside a Keep clear stays (part wins);
//   (c) the round side is CIRCUMSCRIBED: no point at r 4.999 (inside the true keep-out,
//       outside an inscribed 128-gon) at any angle stays; the pad past r 5 stays;
//   (d) the far bump stays, its vertices bit-identical;
//   (e) one closed shell (no edge on more than two triangles, no open edge, no point
//       contact);
//   (f) a file that reaches into no Keep clear (its bore wall within 2 um of the part's)
//       comes back unchanged; the volume cut is reported (> 0 here, 0 there).
//   (g) the part's own surface inside a Keep clear is not re-cut: the bore's bottom rim
//       (in the bolt's Keep clear, on the file's surface) is in the cut file bit for bit
//       (cut against the part itself, his efe18e33 lost 13,151 such vertices).

#include "topopt/finish.hpp"
#include "topopt/job.hpp"
#include "topopt/mesh.hpp"
#include "topopt/step.hpp"

#include <manifold/manifold.h>

#include <cmath>
#include <cstdio>
#include <set>
#include <array>
#include <vector>

using namespace topopt;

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

namespace {

constexpr double kPi = 3.14159265358979323846;
const Vec3 kBore{-10.0, 0.0, 0.0};
constexpr double kBoreR = 3.0, kKeepR = 5.0;  // keep-out = bore + 2 mm margin
const double kS30 = 0.5, kC30 = std::sqrt(3.0) / 2.0;
const Vec3 kSlabAt{10.0, 0.0, 10.0};
const Vec3 kSlabN{kS30, 0.0, kC30};

TriangleMesh to_mesh(const manifold::Manifold& m) {
  const manifold::MeshGL g = m.GetMeshGL();
  TriangleMesh out;
  for (std::size_t v = 0; v < g.NumVert(); ++v)
    out.vertices.push_back({g.vertProperties[v * g.numProp], g.vertProperties[v * g.numProp + 1],
                            g.vertProperties[v * g.numProp + 2]});
  for (std::size_t t = 0; t < g.NumTri(); ++t)
    out.triangles.push_back({static_cast<int>(g.triVerts[3 * t]),
                             static_cast<int>(g.triVerts[3 * t + 1]),
                             static_cast<int>(g.triVerts[3 * t + 2])});
  return out;
}

manifold::Manifold box(double x0, double y0, double z0, double x1, double y1, double z1) {
  return manifold::Manifold::Cube({x1 - x0, y1 - y0, z1 - z0}).Translate({x0, y0, z0});
}

manifold::Manifold column(double r, double z0, double z1, int segments = 96) {
  return manifold::Manifold::Cylinder(z1 - z0, r, r, segments).Translate({kBore.x, kBore.y, z0});
}

std::set<std::array<float, 3>> vertex_set(const TriangleMesh& m) {
  std::set<std::array<float, 3>> s;
  for (const Vec3& v : m.vertices)
    s.insert({static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)});
  return s;
}

}  // namespace

int main() {
  // The part's bore in 96 facets; the file's in 200, as the CAD projection puts the file's
  // vertices ON the cylinder between the part's own: the two walls are within 2 um of
  // each other and cross along the part's edges, never one surface.
  const manifold::Manifold part_m =
      box(-20.0, -10.0, 0.0, 20.0, 10.0, 10.0) - column(kBoreR, -1.0, 11.0);
  const manifold::Manifold file_part_m =
      box(-20.0, -10.0, 0.0, 20.0, 10.0, 10.0) - column(kBoreR, -1.0, 11.0, 200);
  const manifold::Manifold far_m = box(14.0, 6.0, 10.0, 18.0, 9.0, 11.0);
  const manifold::Manifold file_m = file_part_m + column(2.0, 3.0, 7.0) +   // a plug in the bore
                                    column(6.0, 10.0, 11.0) +           // a pad on the top
                                    box(8.0, -2.0, 10.0, 12.0, 2.0, 11.5) +  // under the slab
                                    far_m;
  StepModel model;
  model.mesh = to_mesh(part_m);
  const TriangleMesh file = to_mesh(file_m);

  JobDescription job;
  job.loads.present = true;
  JobClearance bolt;
  bolt.kind = "bolt";
  bolt.manual = true;
  bolt.axis_point = Vec3{kBore.x, kBore.y, 5.0};
  bolt.axis_dir = Vec3{0.0, 0.0, 1.0};
  bolt.radius_mm = kBoreR;
  bolt.half_length_mm = 5.0;
  bolt.concentric_margin_mm = kKeepR - kBoreR;
  bolt.axial_clearance_mm = 2.0;
  job.loads.clearances.push_back(bolt);
  JobClearance slab;
  slab.kind = "face";
  slab.manual = true;
  slab.origin = kSlabAt;
  slab.normal = kSlabN;
  slab.half_u_mm = 4.0;
  slab.half_w_mm = 4.0;
  slab.slab_depth_mm = 3.0;
  job.loads.clearances.push_back(slab);

  double cut = 0.0;
  const TriangleMesh out = cut_keep_clears(file, job, model, 0.01, &cut);
  std::printf("[kc] file %zu triangles -> %zu; cut %.4f mm3\n", file.triangles.size(),
              out.triangles.size(), cut);

  // (a) inside a Keep clear, outside the part: gone.
  const Vec3 plug{kBore.x, kBore.y, 5.0};
  const Vec3 mouth{kBore.x + 1.0, kBore.y, 10.5};   // over the bore's mouth
  const Vec3 pad_in{kBore.x + 4.0, kBore.y, 10.5};  // on the top, inside r 5
  const Vec3 under_slab{10.0, 0.0, 11.2};           // 1.2 mm above the face, in the slab
  CHECK(mesh_encloses(file, plug) && mesh_encloses(file, mouth) && mesh_encloses(file, pad_in) &&
            mesh_encloses(file, under_slab),
        "precondition: the file prints into both Keep clears");
  CHECK(!mesh_encloses(out, plug), "(a) the plug in the bore is cut");
  CHECK(!mesh_encloses(out, mouth), "(a) the pad over the bore's mouth is cut");
  CHECK(!mesh_encloses(out, pad_in), "(a) the pad inside the keep-out on the top is cut");
  CHECK(!mesh_encloses(out, under_slab), "(a) the bump inside the tilted slab is cut");

  // (b) the part's own material inside a Keep clear stays.
  CHECK(mesh_encloses(out, Vec3{kBore.x + 4.0, kBore.y, 5.0}),
        "(b) the part around the bore, inside the keep-out, stays");
  CHECK(mesh_encloses(out, Vec3{10.0, 0.0, 9.5}), "(b) the part under the tilted slab stays");

  // (c) circumscribed: nothing at r 4.999 at any angle; the pad past r 5 stays.
  int left = 0;
  for (int a = 0; a < 1440; ++a) {
    const double t = 2.0 * kPi * a / 1440.0;
    left += mesh_encloses(out, Vec3{kBore.x + 4.999 * std::cos(t), kBore.y + 4.999 * std::sin(t), 10.5});
  }
  std::printf("[kc] points at r 4.999 still printed: %d of 1440\n", left);
  CHECK(left == 0, "(c) no point inside the true keep-out stays (the cutter is circumscribed)");
  CHECK(mesh_encloses(out, Vec3{kBore.x + 5.3, kBore.y, 10.5}), "(c) the pad past the keep-out stays");

  // (d) the far bump stays, its corners bit-identical.
  CHECK(mesh_encloses(out, Vec3{16.0, 7.5, 10.5}), "(d) the far bump stays");
  const std::set<std::array<float, 3>> have = vertex_set(out);
  int far_kept = 0, far_all = 0;
  for (const Vec3& v : to_mesh(far_m).vertices) {
    ++far_all;
    far_kept += have.count({static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)}) > 0;
  }
  CHECK(far_kept == far_all, "(d) the far bump's corners are in the cut file, bit for bit");

  // (e) one closed shell.
  const WrittenAudit w = audit_as_written(out);
  std::printf("[kc] cut file: %d edge(s) on >2 triangles, %d open, %d point contact(s), %d shell(s)\n",
              w.non_manifold_edges, w.boundary_edges, w.non_manifold_vertices, w.shells);
  CHECK(w.non_manifold_edges == 0 && w.boundary_edges == 0 && w.non_manifold_vertices == 0,
        "(e) the cut file is clean as written");
  CHECK(w.shells == 1 && w.bodies == 1, "(e) one closed shell");

  // (g) the bore's bottom rim stays, bit for bit.
  int rim = 0, rim_kept = 0;
  for (const Vec3& v : file.vertices) {
    const double r = std::hypot(v.x - kBore.x, v.y - kBore.y);
    if (std::fabs(v.z) > 1e-9 || std::fabs(r - kBoreR) > 1e-3) continue;
    ++rim;
    rim_kept += have.count({static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)}) > 0;
  }
  std::printf("[kc] the bore's bottom rim: %d of %d vertices kept\n", rim_kept, rim);
  CHECK(rim > 0 && rim_kept == rim, "(g) the part's own surface inside a Keep clear is not re-cut");

  // (f) the volume cut is reported; a file reaching into no Keep clear is unchanged.
  CHECK(cut > 1.0, "(f) the volume cut is reported");
  const TriangleMesh far_only = to_mesh(file_part_m + far_m);
  double cut2 = -1.0;
  const TriangleMesh same = cut_keep_clears(far_only, job, model, 0.01, &cut2);
  bool identical = same.triangles == far_only.triangles &&
                   same.vertices.size() == far_only.vertices.size();
  for (std::size_t i = 0; identical && i < same.vertices.size(); ++i)
    identical = same.vertices[i].x == far_only.vertices[i].x &&
                same.vertices[i].y == far_only.vertices[i].y &&
                same.vertices[i].z == far_only.vertices[i].z;
  CHECK(identical && cut2 == 0.0, "(f) a file reaching into no Keep clear comes back unchanged");

  // (h) a Keep clear closed in on every side: a lid over the bore's mouth to 3 mm above
  // the top and a plate under it to 3 mm below, both wider than the keep-out (his
  // ad68d4c0 at 1.55 and 1.25: material over both ends of two bolt holes). Counted on
  // the file whoever closed it in: the design (the bore left empty under the lid), or
  // the cut (the export had filled the bore; emptied, it is a void). An open one is not.
  {
    VoxelGrid g;  // 0.5 mm voxels over the block and 4 mm round it
    g.spacing = 0.5;
    g.origin = {-24.0, -14.0, -6.0};
    g.nx = 96, g.ny = 56, g.nz = 40;
    g.tags.assign(static_cast<std::size_t>(g.nx) * g.ny * g.nz, VoxelTag::Empty);
    DesignMask clear(g.tags.size(), MaskValue::Active);  // the bolt's keep-out, r 5, z -2..12
    for (int k = 0; k < g.nz; ++k)
      for (int j = 0; j < g.ny; ++j)
        for (int i = 0; i < g.nx; ++i) {
          const Vec3 c = g.voxel_center(i, j, k);
          if (std::hypot(c.x - kBore.x, c.y - kBore.y) < kKeepR && c.z > -2.0 && c.z < 12.0)
            clear[g.index(i, j, k)] = MaskValue::FrozenVoid;
        }
    const manifold::Manifold lids =
        box(-16.0, -6.0, 10.0, -4.0, 6.0, 13.0) + box(-16.0, -6.0, -3.0, -4.0, 6.0, 0.0);
    const TriangleMesh lidded = to_mesh(file_part_m + lids);
    const TriangleMesh filled = to_mesh(file_part_m + lids + column(kBoreR + 0.5, -1.0, 11.0));
    double cut_h = 0.0;
    const TriangleMesh h = cut_keep_clears(filled, job, model, 0.01, &cut_h);
    const WrittenAudit wl = audit_as_written(lidded), wf = audit_as_written(filled),
                       wh = audit_as_written(h);
    const int by_design = file_sealed_keep_clears(lidded, g, &clear);
    const int by_cut = file_sealed_keep_clears(h, g, &clear);
    const int uncut = file_sealed_keep_clears(filled, g, &clear);
    const int open = file_sealed_keep_clears(out, g, &clear);
    std::printf("[kc] (h) lidded bore: left empty %d sealed (%d shells); filled %d (%d shells), cut "
                "%.3f mm3 -> %d sealed (%d shells, %d body); open bore %d\n",
                by_design, wl.shells, uncut, wf.shells, cut_h, by_cut, wh.shells, wh.bodies, open);
    CHECK(wl.shells == 2 && wf.shells == 1 && !mesh_encloses(h, plug) && wh.shells == 2 &&
              wh.bodies == 1,
          "(h) precondition: closed in by the design, or by the cut emptying a filled bore");
    CHECK(by_design == 1, "(h) a Keep clear the design closed in is counted");
    CHECK(by_cut == 1 && uncut == 0, "(h) one the cut emptied is counted (filled, it was not)");
    CHECK(open == 0, "(h) a Keep clear open to the air is not sealed");
  }

  // (i) a piece the cut leaves loose, 0.4 mm thin: a plate 1.6 mm over the top, held up
  // by a post inside the keep-out. The cut takes the post and the plate's middle; the
  // rest (71 mm3) is loose and under the printable minimum, so with that line given it
  // goes (his efe18e33 at 1.10: 0.89 mm3, 0.72 mm thin, just over one voxel).
  {
    const TriangleMesh propped =
        to_mesh(file_part_m + box(kBore.x + 3.5, -0.5, 10.0, kBore.x + 4.5, 0.5, 11.6) +
                box(-18.0, -8.0, 11.6, -2.0, 8.0, 12.0));
    const WrittenAudit kept = audit_as_written(cut_keep_clears(propped, job, model, 0.01));
    const WrittenAudit gone = audit_as_written(cut_keep_clears(propped, job, model, 0.01, nullptr, 0.84));
    std::printf("[kc] (i) propped plate: no line %d body(ies); line 0.84 mm %d body(ies)\n",
                kept.bodies, gone.bodies);
    CHECK(kept.bodies == 2, "(i) precondition: the cut leaves the plate loose");
    CHECK(gone.bodies == 1 && gone.shells == 1, "(i) the loose piece under the printable minimum goes");
  }

  // (j) E4, ruling 2026-11-07 19:55: a Keep clear on a CUT PIECE cuts the file in front of
  // that piece only. The top face (z = 10) is face 0 here, cut at x = 0; a face Keep clear
  // (3 mm) on its right half takes the bump under the tilted slab (x 8..12) and the far
  // bump (x 14..18) and leaves the pad around the bore (x -16..-4). The same Keep clear on
  // the whole top face takes the pad too (the control).
  {
    StepModel faced = model;
    faced.face_count = 2;
    faced.faces.assign(2, StepFaceInfo{});
    faced.faces[0].kind = StepSurfaceKind::Plane;
    faced.faces[0].plane_origin = Vec3{0.0, 0.0, 10.0};
    faced.faces[0].plane_normal = Vec3{0.0, 0.0, 1.0};
    faced.triangle_face.assign(faced.mesh.triangles.size(), 1);
    for (std::size_t t = 0; t < faced.mesh.triangles.size(); ++t) {
      bool top = true;
      for (int v : faced.mesh.triangles[t])
        top = top && std::fabs(faced.mesh.vertices[static_cast<std::size_t>(v)].z - 10.0) < 1e-9;
      if (top) faced.triangle_face[t] = 0;
    }
    auto top_job = [&](bool piece) {
      JobDescription j;
      j.loads.present = true;
      FaceRegionSpec spec;
      spec.id = 7;
      spec.name = "Top, right half";
      spec.add = {0};
      RegionCut cut;
      cut.point = Vec3{0.0, 0.0, 0.0};
      cut.normal = Vec3{1.0, 0.0, 0.0};
      spec.cuts = {cut};
      j.loads.face_regions.push_back(spec);
      JobClearance c;
      c.kind = "face";
      c.slab_depth_mm = 3.0;
      if (piece)
        c.region_id = 7;
      else
        c.face_id = 0;
      j.loads.clearances.push_back(c);
      return j;
    };
    const Vec3 pad{kBore.x + 4.0, kBore.y, 10.5};
    const Vec3 far_bump{16.0, 7.5, 10.5};
    double cut_piece = 0.0, cut_whole = 0.0;
    const TriangleMesh piece_out = cut_keep_clears(file, top_job(true), faced, 0.01, &cut_piece);
    const TriangleMesh whole_out = cut_keep_clears(file, top_job(false), faced, 0.01, &cut_whole);
    std::printf("[kc] (j) cut piece: %.4f mm3 cut; whole top face: %.4f mm3\n", cut_piece,
                cut_whole);
    CHECK(!mesh_encloses(whole_out, pad), "(j) control: the whole top face's Keep clear takes the pad");
    CHECK(mesh_encloses(piece_out, pad), "(j) the right half's Keep clear leaves the pad on the left");
    CHECK(!mesh_encloses(piece_out, under_slab) && !mesh_encloses(piece_out, far_bump),
          "(j) and takes what is in front of the right half");
    CHECK(cut_piece > 0.0 && cut_piece < cut_whole, "(j) the piece cuts less than its face");
    // The plug in the bore is in no Keep clear here, so it stays a body of its own in
    // both files: the piece's file is clean and has the bodies the whole face's has.
    const WrittenAudit wa = audit_as_written(piece_out), ww = audit_as_written(whole_out);
    std::printf("[kc] (j) piece: %d edge(s) on >2 triangles, %d open, %d point contact(s), "
                "%d body(ies); whole face: %d body(ies)\n",
                wa.non_manifold_edges, wa.boundary_edges, wa.non_manifold_vertices, wa.bodies,
                ww.bodies);
    CHECK(wa.non_manifold_edges == 0 && wa.boundary_edges == 0 && wa.non_manifold_vertices == 0,
          "(j) the piece's cut file is clean as written");
    CHECK(wa.bodies == 2 && ww.bodies == 2 && wa.shells == wa.bodies,
          "(j) the part and the plug, each one closed shell, in both files");
  }

  // (k) KEEP REGIONS THAT MEET ONLY ALONG AN EDGE (his stand v4, 2026-11-20). Two keep
  // boxes are diagonal neighbours: they share the line x = 10, y = 10 and nothing else.
  // The export stands 0.07 mm proud of the part's top face, as a voxel surface does.
  // Cut at the regions exactly, the proud skin's other two quadrants touched along that
  // line with no part solid there to fuse them: an edge on four triangles, and the file
  // refused as not one clean solid.
  {
    const manifold::Manifold part_k = box(0.0, 0.0, 0.0, 20.0, 20.0, 10.0);
    const manifold::Manifold file_k = box(0.0, 0.0, 0.0, 20.0, 20.0, 10.07);
    KeepRegion a, b;
    a.min = Vec3{2.0, 2.0, 9.0};
    a.max = Vec3{10.0, 10.0, 12.0};
    b.min = Vec3{10.0, 10.0, 9.0};
    b.max = Vec3{18.0, 18.0, 12.0};
    const TriangleMesh fused =
        fuse_keep_regions(to_mesh(file_k), to_mesh(part_k), {a, b}, 0.01);
    const WrittenAudit wk = audit_as_written(fused);
    std::printf("[kc] (k) diagonal keep regions under a proud skin: %d edge(s) on >2 "
                "triangles, %d open, %d point contact(s), %d body(ies)\n",
                wk.non_manifold_edges, wk.boundary_edges, wk.non_manifold_vertices, wk.bodies);
    CHECK(wk.non_manifold_edges == 0 && wk.boundary_edges == 0 && wk.non_manifold_vertices == 0,
          "(k) keep regions meeting along an edge leave a clean file");
    CHECK(wk.bodies == 1, "(k) and it is still one body");
  }

  // (l) ONE BODY (the coordinator's ruling 12-10; his bracket sample). A screw plate is a keep region whose box is the
  // plate itself, and the carved web meets it exactly on that box's face (y = 5). The export is a voxel surface: its
  // plate short of the face (y 4.4), the web running into it, and a skin 0.09 mm proud of the plate's side face (x =
  // 20, the design box's face there, as the finish's fine surface leaves it). As every export did, the part side stops
  // at the face and the export side kCut past it: the web is a body of its own (the control). Joined (the carve's
  // step files and the finish): one clean body; the web reaches into the plate; the plate's face away from the web
  // stays exact; the loose skin is gone.
  {
    const manifold::Manifold plate = box(0.0, 0.0, 0.0, 20.0, 5.0, 20.0);
    const manifold::Manifold file_l = box(0.0, 0.0, 0.0, 20.0, 4.4, 20.0) + box(6.0, 3.0, 6.0, 14.0, 25.0, 14.0) +
                                      box(19.5, 0.5, 0.5, 20.09, 4.0, 19.5);
    KeepRegion k;
    k.min = Vec3{0.0, 0.0, 0.0};
    k.max = Vec3{20.0, 5.0, 20.0};
    const TriangleMesh as_before = fuse_keep_regions(to_mesh(file_l), to_mesh(plate), {k}, 0.01);
    const TriangleMesh joined = fuse_keep_regions(to_mesh(file_l), to_mesh(plate), {k}, 0.01, 0.5);
    const WrittenAudit wb = audit_as_written(as_before), wj = audit_as_written(joined);
    std::printf("[kc] (l) a web meeting a plate on its keep box's face: as before %d body(ies); joined %d body(ies), "
                "%d edge(s) on >2 triangles, %d open, %d point contact(s)\n",
                wb.bodies, wj.bodies, wj.non_manifold_edges, wj.boundary_edges, wj.non_manifold_vertices);
    CHECK(wb.bodies >= 2, "(l) control: as before, the web is a body of its own beside the plate");
    CHECK(wj.bodies == 1 && wj.shells == 1, "(l) joined: the plate and the web are one body");
    CHECK(wj.non_manifold_edges == 0 && wj.boundary_edges == 0 && wj.non_manifold_vertices == 0,
          "(l) joined: clean as written");
    CHECK(mesh_encloses(joined, Vec3{10.0, 5.005, 10.0}) && mesh_encloses(joined, Vec3{10.0, 15.0, 10.0}),
          "(l) joined: the web, and the web at the plate's face");
    CHECK(mesh_encloses(joined, Vec3{3.0, 4.99, 3.0}) && !mesh_encloses(joined, Vec3{3.0, 5.005, 3.0}),
          "(l) joined: the plate's face away from the web is the part's own (y = 5)");
    CHECK(!mesh_encloses(joined, Vec3{20.05, 2.0, 10.0}) && mesh_encloses(joined, Vec3{19.99, 2.0, 10.0}),
          "(l) joined: the skin proud of the side face is gone, the plate's side face stays");
    // As a step's surface gives it: the web cut 0.02 mm past the face, the plate not in the export at all.
    const manifold::Manifold step_l = box(6.0, 5.02, 6.0, 14.0, 25.0, 14.0);
    const TriangleMesh step_before = fuse_keep_regions(to_mesh(step_l), to_mesh(plate), {k}, 0.01);
    const TriangleMesh step_joined = fuse_keep_regions(to_mesh(step_l), to_mesh(plate), {k}, 0.01, 0.5);
    const WrittenAudit sb = audit_as_written(step_before), sj = audit_as_written(step_joined);
    std::printf("[kc] (l) the web 0.02 mm off the face, no plate in the export: as before %d body(ies); joined %d "
                "body(ies), %d edge(s) on >2 triangles, %d open, %d point contact(s)\n",
                sb.bodies, sj.bodies, sj.non_manifold_edges, sj.boundary_edges, sj.non_manifold_vertices);
    CHECK(sb.bodies == 2, "(l) control: the web 0.02 mm off the plate is a body of its own");
    CHECK(sj.bodies == 1 && sj.shells == 1 && sj.non_manifold_edges == 0 && sj.boundary_edges == 0 &&
              sj.non_manifold_vertices == 0,
          "(l) joined: one clean body");
    CHECK(mesh_encloses(step_joined, Vec3{10.0, 5.01, 10.0}) && !mesh_encloses(step_joined, Vec3{3.0, 5.005, 3.0}),
          "(l) joined: the joint at the web, the plate's face exact away from it");
  }

  if (g_failures == 0) {
    std::printf("keep clear exact: all %d checks passed\n", g_checks);
    return 0;
  }
  std::fprintf(stderr, "keep clear exact: %d/%d checks FAILED\n", g_failures, g_checks);
  return 1;
}
