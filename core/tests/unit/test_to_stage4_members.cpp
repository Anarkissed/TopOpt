// TO rebuild stage 4a: find_members and section_force_stress (topopt/member_find.hpp)
// on made shapes. Plain main, PASS / FAIL lines, non-zero on any failure. Minimal on
// purpose: a bar, an L-bracket, a block, the two-member indeterminate case of
// to_strength_cut_skin (found planes against the hand-placed ones), a quarter ring
// (PRINT ONLY: curved members are not solved), one timing line.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/member_find.hpp"
#include "topopt/simp.hpp"
#include "topopt/voxel.hpp"

using namespace topopt;

namespace {

int failures = 0;

void expect(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
  if (!ok) ++failures;
}

struct Shape {
  VoxelGrid g;
  std::vector<double> d;
};

Shape make(int nx, int ny, int nz, double h = 0.5) {
  Shape s;
  s.g.nx = nx;
  s.g.ny = ny;
  s.g.nz = nz;
  s.g.spacing = h;
  s.g.origin = Vec3{0.0, 0.0, 0.0};
  s.g.tags.assign(static_cast<std::size_t>(nx) * ny * nz, VoxelTag::Empty);  // voxel_count() = tags.size()
  s.d.assign(s.g.voxel_count(), 0.0);
  return s;
}

// Half-open box [i0,i1) x [j0,j1) x [k0,k1), full.
void box(Shape& s, int i0, int i1, int j0, int j1, int k0, int k1) {
  for (int k = k0; k < k1; ++k)
    for (int j = j0; j < j1; ++j)
      for (int i = i0; i < i1; ++i) {
        s.g.set_tag(i, j, k, VoxelTag::Interior);
        s.d[s.g.index(i, j, k)] = 1.0;
      }
}

double deg_from_axis(Vec3 n, Vec3 axis) {
  const double c = std::fabs(n.x * axis.x + n.y * axis.y + n.z * axis.z) /
                   std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
  return std::acos(std::min(1.0, c)) * 180.0 / M_PI;
}

constexpr double kE = 3500.0;

SimpParams params_real() {
  SimpParams p;
  p.youngs_modulus = kE;
  p.poisson = 0.33;
  p.penalty = 1.0;  // E x fill
  return p;
}

// ── The two-member indeterminate case, as to_strength_cut_skin's ind::build(1, ..).
namespace ind {
constexpr double kY1a = 0.75, kY1b = 3.25, kY2a = 9.25, kY2b = 15.75;  // voxels
constexpr int kLength = 64, kWidth = 12, kBlock = 6, kNy = 17;
constexpr double kH = 0.5;

double overlap(double a0, double a1, double b0, double b1) {
  return std::max(0.0, std::min(a1, b1) - std::max(a0, b0));
}

struct Model {
  Shape s;
  std::vector<NodalLoad> loads;
  std::vector<DirichletBC> bcs;
};

Model build(bool tension) {
  Model md;
  md.s = make(kLength, kNy, kWidth, kH);
  VoxelGrid& g = md.s.g;
  for (int i = 0; i < g.nx; ++i) {
    const bool block = i < kBlock || i >= kLength - kBlock;
    for (int j = 0; j < g.ny; ++j) {
      const double f = block ? overlap(j, j + 1, kY1a, kY2b)
                             : overlap(j, j + 1, kY1a, kY1b) + overlap(j, j + 1, kY2a, kY2b);
      if (!(f > 0.0)) continue;
      for (int k = 0; k < g.nz; ++k) {
        g.set_tag(i, j, k, VoxelTag::Interior);
        md.s.d[g.index(i, j, k)] = f;
      }
    }
  }
  double fa = 0.0, fy = 0.0;
  for (int j = 0; j < g.ny; ++j) {
    const double f = md.s.d[g.index(0, j, 0)];
    fa += f;
    fy += f * (j + 0.5) * kH;
  }
  const double yc = fy / fa;
  for (int j = 0; j < g.ny; ++j)
    for (int k = 0; k < g.nz; ++k) {
      const double f = md.s.d[g.index(0, j, k)];
      if (!(f > 0.0)) continue;
      const double t = tension ? 1.0 : ((j + 0.5) * kH - yc);
      const double q = 0.25 * kH * kH * f * t;
      for (int dk = 0; dk < 2; ++dk)
        for (int dj = 0; dj < 2; ++dj) {
          md.loads.push_back({fea_node_index(g, g.nx, j + dj, k + dk), 0, q});
          md.loads.push_back({fea_node_index(g, 0, j + dj, k + dk), 0, -q});
        }
    }
  const int a = fea_node_index(g, 0, 8, 0), b = fea_node_index(g, g.nx, 8, 0), c = fea_node_index(g, 0, 8, g.nz);
  md.bcs = {{a, 0, 0.0}, {a, 1, 0.0}, {a, 2, 0.0}, {b, 1, 0.0}, {b, 2, 0.0}, {c, 1, 0.0}};
  return md;
}
}  // namespace ind

void run_indeterminate() {
  for (bool tension : {true, false}) {
    const char* cname = tension ? "tension" : "bending";
    const ind::Model md = ind::build(tension);
    const VoxelGrid& g = md.s.g;
    const SimpParams params = params_real();
    const SimpCompliance own = simp_compliance(g, params, md.s.d, md.bcs, md.loads, 1e-9, 60000, nullptr,
                                               nullptr, SolverKind::MultigridCG_Matfree);
    // 6.5 voxels through is above the default 6: this case runs at 8.
    MemberFindOptions opt;
    opt.max_thickness_voxels = 8.0;
    const MemberFind mf = find_members(g, md.s.d, opt);
    std::printf("[indeterminate] %s: %zu skeleton voxels, %d runs, %zu members found\n", cname,
                mf.skeleton_voxels, mf.runs, mf.members.size());
    const double ya[2] = {ind::kY1a * ind::kH, ind::kY2a * ind::kH}, yb[2] = {ind::kY1b * ind::kH, ind::kY2b * ind::kH};
    for (int q = 0; q < 2; ++q) {
      const double yt = 0.5 * (ya[q] + yb[q]);
      const SectionStress hand = section_force_stress(
          g, md.s.d, params, own.solution.u, {Vec3{g.nx / 2 * ind::kH, yt, 0.5 * g.nz * ind::kH}, Vec3{1, 0, 0}});
      const FoundMember* found = nullptr;
      for (const FoundMember& m : mf.members)
        if (m.cut_point.y > ya[q] && m.cut_point.y < yb[q] && deg_from_axis(m.cut_normal, Vec3{1, 0, 0}) < 5.0 &&
            m.cut_point.x > ind::kBlock * ind::kH && m.cut_point.x < (ind::kLength - ind::kBlock) * ind::kH)
          found = &m;
      char what[400];
      if (!found) {
        std::snprintf(what, sizeof what, "indeterminate %s: member %d (t %.1f) found", cname, q + 1,
                      (yb[q] - ya[q]) / ind::kH);
        expect(false, what);
        continue;
      }
      const SectionStress at = section_force_stress(g, md.s.d, params, own.solution.u,
                                                    {found->cut_point, found->cut_normal});
      const double pct = 100.0 * (at.stress / hand.stress - 1.0);
      std::snprintf(what, sizeof what,
                    "indeterminate %s: member %d (true %.1f voxels, found %.2f, cut at x %.2f mm) section-force stress "
                    "at the FOUND plane %.4f vs hand-placed %.4f MPa (%+.2f %%, within 2 %%)",
                    cname, q + 1, (yb[q] - ya[q]) / ind::kH, found->thickness_voxels_at_cut, at.point.x, at.stress,
                    hand.stress, pct);
      expect(at.ok && hand.ok && std::fabs(pct) <= 2.0, what);
    }
  }
}

// A quarter ring (inner radius 12, outer 15 voxels, 3 through in z), pure end
// moments; fills from the true shape. PRINT ONLY against the curved-beam (Winkler)
// textbook stress at the inner fibre, and the straight-beam M c / I.
void run_quarter_ring() {
  const double Ri = 12.0, Ro = 15.0;
  const double h = 0.5;
  Shape s = make(16, 16, 3, h);
  VoxelGrid& g = s.g;
  for (int j = 0; j < g.ny; ++j)
    for (int i = 0; i < g.nx; ++i) {
      int in = 0;
      for (int b = 0; b < 8; ++b)
        for (int a = 0; a < 8; ++a) {
          const double x = i + (a + 0.5) / 8.0, y = j + (b + 0.5) / 8.0, r = std::sqrt(x * x + y * y);
          if (r >= Ri && r <= Ro) ++in;
        }
      if (!in) continue;
      for (int k = 0; k < g.nz; ++k) {
        g.set_tag(i, j, k, VoxelTag::Interior);
        s.d[g.index(i, j, k)] = in / 64.0;
      }
    }
  // End faces: y = 0 (theta 0, outward -y) and x = 0 (theta 90, outward -x); traction
  // sigma = (r - rc) along the outward normal; rc the face's fill centroid.
  double fa = 0.0, fr = 0.0;
  for (int i = 0; i < g.nx; ++i) {
    const double f = s.d[g.index(i, 0, 0)];
    fa += f;
    fr += f * (i + 0.5) * h;
  }
  const double rc = fr / fa;
  std::vector<NodalLoad> loads;
  double M_applied = 0.0;
  for (int t = 0; t < g.nx; ++t)
    for (int k = 0; k < g.nz; ++k) {
      const double f = s.d[g.index(t, 0, k)];
      if (!(f > 0.0)) continue;
      const double q = 0.25 * h * h * f * ((t + 0.5) * h - rc);
      for (int dk = 0; dk < 2; ++dk)
        for (int dt = 0; dt < 2; ++dt) {
          loads.push_back({fea_node_index(g, t + dt, 0, k + dk), 1, -q});  // face y = 0
          loads.push_back({fea_node_index(g, 0, t + dt, k + dk), 0, -q});  // face x = 0
          M_applied += (t + dt) * h * (-q);
        }
    }
  M_applied = std::fabs(M_applied);
  const int a = fea_node_index(g, 14, 0, 0), b = fea_node_index(g, 0, 14, 0), c = fea_node_index(g, 14, 0, 3);
  const std::vector<DirichletBC> bcs = {{a, 0, 0.0}, {a, 1, 0.0}, {a, 2, 0.0}, {b, 0, 0.0}, {b, 2, 0.0}, {c, 0, 0.0}};
  const SimpParams params = params_real();
  const SimpCompliance own = simp_compliance(g, params, s.d, bcs, loads, 1e-10, 200000);
  const MemberFind mf = find_members(g, s.d);
  // Textbook values for the true section (t = 3 voxels radial, b = 3 voxels).
  const double ri = Ri * h, ro = Ro * h, t = ro - ri, bw = g.nz * h, A = t * bw;
  const double rn = t / std::log(ro / ri), rcent = 0.5 * (ri + ro), e = rcent - rn;
  const double winkler_inner = M_applied * (rn - ri) / (A * e * ri);
  const double straight = 6.0 * M_applied / (bw * t * t);
  std::printf("[quarter ring] PRINT ONLY: %zu members found (non-convergent solve: %d)\n", mf.members.size(),
              own.cg.converged ? 0 : 1);
  for (const FoundMember& m : mf.members) {
    const SectionStress at = section_force_stress(g, s.d, params, own.solution.u, {m.cut_point, m.cut_normal});
    const double ang = std::atan2(m.cut_point.y, m.cut_point.x) * 180.0 / M_PI;
    std::printf("[quarter ring] cut at %.1f deg, thickness %.2f voxels, normal (%.3f, %.3f, %.3f), node plane %d: "
                "section-force stress %.4f MPa (N %.4f, M %.4f vs applied %.4f); textbook curved beam (Winkler) "
                "inner fibre %.4f (reading %+.1f %%), straight-beam M c / I %.4f (reading %+.1f %%)\n",
                ang, m.thickness_voxels_at_cut, m.cut_normal.x, m.cut_normal.y, m.cut_normal.z,
                at.on_node_plane ? 1 : 0, at.stress, at.axial, at.bending_moment, M_applied, winkler_inner,
                100.0 * (at.stress / winkler_inner - 1.0), straight, 100.0 * (at.stress / straight - 1.0));
  }
}

}  // namespace

int main() {
  {  // a straight bar 3 voxels thick
    Shape s = make(46, 7, 7);
    box(s, 3, 43, 2, 5, 2, 5);
    const MemberFind mf = find_members(s.g, s.d);
    const bool one = mf.members.size() == 1;
    char what[300];
    std::snprintf(what, sizeof what, "bar 3 through: %zu member(s) found (1)", mf.members.size());
    expect(one, what);
    if (one) {
      const FoundMember& m = mf.members[0];
      std::snprintf(what, sizeof what,
                    "bar: normal %.2f deg from the bar (within 5), thickness %.3f voxels (3), length %.1f mm",
                    deg_from_axis(m.cut_normal, Vec3{1, 0, 0}), m.thickness_voxels_at_cut, m.length_mm);
      expect(deg_from_axis(m.cut_normal, Vec3{1, 0, 0}) < 5.0 && std::fabs(m.thickness_voxels_at_cut - 3.0) < 0.05,
             what);
    }
  }
  {  // an L-bracket: a thick arm (10 x 8) up y, a thin arm (3 x 8) along x
    Shape s = make(44, 44, 12);
    box(s, 2, 12, 2, 42, 2, 10);
    box(s, 12, 42, 2, 5, 2, 10);
    const MemberFind mf = find_members(s.g, s.d);
    bool thin_arm = mf.members.size() == 1;
    if (thin_arm) {
      const FoundMember& m = mf.members[0];
      thin_arm = m.cut_point.x > 12 * 0.5 && m.cut_point.y < 5 * 0.5 &&
                 deg_from_axis(m.cut_normal, Vec3{1, 0, 0}) < 5.0 && std::fabs(m.thickness_voxels_at_cut - 3.0) < 0.05;
    }
    char what[300];
    std::snprintf(what, sizeof what, "L-bracket: %zu member(s) found, exactly the thin arm", mf.members.size());
    expect(thin_arm, what);
  }
  {  // a solid block
    Shape s = make(24, 24, 24);
    box(s, 2, 22, 2, 22, 2, 22);
    const MemberFind mf = find_members(s.g, s.d);
    char what[200];
    std::snprintf(what, sizeof what, "solid block 20^3: %zu member(s) found (0)", mf.members.size());
    expect(mf.members.empty(), what);
  }
  run_indeterminate();
  run_quarter_ring();
  {  // timing at 128 x 128 x 64: a floor plate, 3 x 3 posts every 16, bars along x on top
    Shape s = make(128, 128, 64);
    box(s, 0, 128, 0, 128, 0, 8);
    for (int y = 8; y < 128; y += 16) {
      for (int x = 8; x < 128; x += 16) box(s, x - 1, x + 2, y - 1, y + 2, 8, 58);
      box(s, 7, 122, y - 1, y + 2, 55, 58);
    }
    const auto t0 = std::chrono::steady_clock::now();
    const MemberFind mf = find_members(s.g, s.d);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[timing] find_members at 128 x 128 x 64 (a plate, 64 posts, 8 bars): %.0f ms, %zu skeleton voxels, "
                "%d runs, %zu members\n", ms, mf.skeleton_voxels, mf.runs, mf.members.size());
  }
  std::printf("%s: %d failure(s)\n", failures == 0 ? "ALL PASS" : "FAILED", failures);
  return failures == 0 ? 0 : 1;
}
