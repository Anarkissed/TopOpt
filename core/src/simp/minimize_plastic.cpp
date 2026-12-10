// M5.3 — the minimize_plastic end-to-end driver (topopt/pipeline.hpp).
//
// Self-weight loading + a descending volume-fraction ladder, stopping at the
// first rung whose worst-case stress margin drops below options.margin_stop.
// See pipeline.hpp for the contract and the modeling choices. This TU drives
// simp_optimize / simp_compliance (Eigen), so it is gated on Eigen in CMake
// alongside simp.cpp.

#include "topopt/printed_mass.hpp"  // release 29 (C, D, E): dropped_piece_list, ...
#include "topopt/to_stage_switch.hpp"  // TO rebuild stage 1
#include "topopt/pipeline.hpp"
#include "topopt/part_scale.hpp"  // TO rebuild stage 4 "member"
#include "topopt/plsm.hpp"

#include <optional>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <cstdio>
#include <utility>
#include <vector>

#include "topopt/analyze.hpp"
#include "topopt/fea.hpp"
#include "topopt/gate_diagnosis_eval.hpp"  // diagnose_gate (post-pass, verdict-free)
#include "topopt/observability.hpp"        // steady_clock_ms (pre-solve wall)
#include "topopt/orient.hpp"
#include "topopt/production.hpp"  // knockdown_spec_for
#include "topopt/warm_start.hpp"
#include "../fea/fea_matfree.hpp"  // RunStateScope: the frame estimate solves on its own state (stage 7 step 8b)

namespace topopt {

namespace {

// The M3.5 iso threshold: a voxel is "printed" (solid material) when its
// physical density exceeds this.
constexpr double kIso = 0.5;

// --- THE CELLS-PER-MEMBER FLOOR, MEASURED ON A LIVE DESIGN -------------------
// (task multiscale-lattice-to, item 4.)
//
// A member thinner than `floor_cells` lattice cells cannot hold the homogenized
// tensor's scale separation, so the grading law leaves it SOLID (grading.hpp bar
// L4) — which is exactly how the two-step pipeline lost 99-100% of every lattice
// region. Making that a differentiable in-loop CONSTRAINT is not tractable: local
// member width is a distance transform of the THRESHOLDED design, so it is both
// non-differentiable and discontinuous in rho. What IS tractable, and what this
// does, is MEASURE it — on the live design, on a stride — so the failure is
// visible while it is happening rather than at export.
//
// READ-ONLY by construction: it takes the density by const reference and returns
// counts. It never moves a density, a verdict or a tolerance.
struct FloorOccupancy {
  std::size_t measured = 0;   // printed region voxels the EDT resolved
  std::size_t below = 0;      // ... whose member is below the floor
  double min_cells = 0.0;     // thinnest member in cells (0 when nothing measured)
  std::vector<std::size_t> histogram;  // 1-cell buckets, last is [10, inf)
};

FloorOccupancy measure_floor_occupancy(const VoxelGrid& grid,
                                       const std::vector<double>& density,
                                       const std::vector<char>& region,
                                       double iso, double cell_mm,
                                       double floor_cells, bool want_histogram) {
  FloorOccupancy out;
  if (!(cell_mm > 0.0) || !(floor_cells > 0.0)) return out;
  // The SAME local-member-thickness EDT the grading law and the gate use (PR 206),
  // at the same 32-voxel radius cap they use — one definition of "how thick is the
  // member here", never a second one.
  constexpr int kThicknessCapVoxels = 32;
  const std::vector<double> width_mm =
      lattice_member_width_mm(grid, density, iso, kThicknessCapVoxels,
                              floor_cells * cell_mm, cell_mm);  // the law's (rulings 11-09)
  if (want_histogram) out.histogram.assign(11, 0);
  double min_cells = std::numeric_limits<double>::infinity();
  for (std::size_t e = 0; e < density.size(); ++e) {
    if (!region.empty() && region[e] == 0) continue;
    if (!(density[e] > iso)) continue;  // only PRINTED voxels have a member
    const double w = width_mm[e];
    // A width at or past the EDT cap is the "thicker than we measure" sentinel:
    // counted as measured and comfortably ABOVE the floor, never as below it.
    const double cells = std::isfinite(w) ? w / cell_mm
                                          : std::numeric_limits<double>::infinity();
    ++out.measured;
    if (cells < floor_cells) ++out.below;
    if (cells < min_cells) min_cells = cells;
    if (want_histogram) {
      const std::size_t b =
          std::isfinite(cells)
              ? std::min<std::size_t>(10, static_cast<std::size_t>(cells))
              : 10;
      ++out.histogram[b];
    }
  }
  out.min_cells = std::isfinite(min_cells) ? min_cells : 0.0;
  return out;
}

Vec3 normalized(const Vec3& v) {
  const double n = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
  return Vec3{v.x / n, v.y / n, v.z / n};
}

// infill_margin_knockdown (the M7.infill-margin seed curve) and element_dofs (the
// per-element displacement gather) moved to analyze.cpp when the recovery/
// certification block was extracted into analyze_fixed_design (handoff
// 2026-07-26-constrained-smooth). infill_margin_knockdown is now called through
// topopt/analyze.hpp so the ladder gate and a standalone re-analysis share ONE
// definition; element_dofs lives with the stress loop it feeds, inside analyze.cpp.

// THE ONE self-weight-under-a-mask derivation (task 2026-08-03-selfweight-
// clearance-void-crash). Self-weight is the weight of the material that is
// THERE: `self_weight_loads` keys on the grid's TAGS, but a design mask can
// remove material the tags still call solid — `expand_design_domain` tags every
// in-box Active voxel `Interior`, and the "Keep clear" overlay (handoff 100)
// then pins some of those FrozenVoid. A FrozenVoid voxel is driven to rho_min
// and its DOFs are eliminated by the M3.1 void gate, so weighing it puts body
// force on a DOF with no stiffness path and the solver refuses the whole run
// ("under-constrained system"). Voiding the tag first is exactly what
// expand_design_domain already does for a keep-out box ("Tag Empty so it
// carries no FEA element and no self-weight"); a clearance arrives later, as a
// mask, and could not.
//
// Every self-weight load case in this file goes through here — the design load
// (design_domain_loads) and the coarse warm-start pre-solve's own — so the two
// cannot drift, and neither can weigh material its mask has removed.
//
// A mask with no FrozenVoid entry over a solid voxel writes nothing (Empty over
// Empty), so this is bit-identical to weighing `grid` unmasked on every
// clearance-free run: THE ONE RULE.
std::vector<NodalLoad> masked_self_weight_loads(const VoxelGrid& grid,
                                                const DesignMask& mask,
                                                double density, double gravity,
                                                Vec3 direction) {
  if (mask.size() != grid.voxel_count())
    throw std::invalid_argument(
        "masked_self_weight_loads: mask size != grid.voxel_count()");
  VoxelGrid weighed = grid;
  for (std::size_t idx = 0; idx < mask.size(); ++idx)
    if (mask[idx] == MaskValue::FrozenVoid) weighed.tags[idx] = VoxelTag::Empty;
  return self_weight_loads(weighed, density, gravity, direction);
}

// The SAME weight as masked_self_weight_loads, said per voxel (the connection
// rule's caller change, TO rebuild stage 5): force[e] = gravity x density x voxel
// volume on every voxel that function weighs (solid by tag, not FrozenVoid), else
// 0. The solve is handed this (FeaBodyLoadScope) so that a loose piece's own
// weight can leave the solve with it; it only ever subtracts it. THE ONE RULE:
// the two functions weigh exactly the same voxels.
std::vector<double> masked_self_weight_voxel_force(const VoxelGrid& grid,
                                                   const DesignMask& mask,
                                                   double density, double gravity) {
  if (mask.size() != grid.voxel_count())
    throw std::invalid_argument(
        "masked_self_weight_voxel_force: mask size != grid.voxel_count()");
  const double per_voxel = gravity * density * grid.voxel_volume();
  std::vector<double> force(grid.voxel_count(), 0.0);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        const std::size_t idx = grid.index(i, j, k);
        if (grid.solid(i, j, k) && mask[idx] != MaskValue::FrozenVoid) force[idx] = per_voxel;
      }
  return force;
}

// CORE LIST item 42 B — THE BRIDGE HOLDS ITSELF (the reviewer's values of 2026-10-25
// 07:05). Each piece a bridge joined hangs from that bridge ALONE: every other printed
// voxel is clamped (the rest of the design taken as rigid; the piece's own anchors are
// not used), and the piece carries three times its own weight plus a tenth of the real
// load's resultant, across the bridge's axis. The bridge's own margin is read on its
// voxels with the certification's knockdown. One solve per round; a bridge under
// margin_stop is thickened one voxel layer, at most three times; one that still fails
// is LIFTED (its voxels restored), so the belt and item 47 judge the split as before.
// One receipt per bridge; `bridge.voxels` follows what is printed at the end.
std::vector<BridgeHoldReport> hold_bridges(
    const VoxelGrid& G, std::vector<double>& rho, double iso, BridgeResult& bridge,
    const std::vector<char>& allowed, const std::vector<NodalLoad>& real_loads,
    double weight_per_voxel, const Vec3& gravity_dir, const SimpParams& params,
    const Material& material, const Vec3& build_dir, const SimpOptions& opt,
    double margin_stop, const KnockdownSpec& knockdown, double part_solid) {
  constexpr int kMaxThickenings = 3;
  constexpr double kNoStress = 1e6;  // the margin of a bridge the hold load does not stress
  const std::size_t nb = bridge.laid.size();
  std::vector<BridgeHoldReport> out(nb);
  if (nb == 0) return out;
  Vec3 F{0.0, 0.0, 0.0};
  for (const NodalLoad& l : real_loads)
    (l.component == 0 ? F.x : l.component == 1 ? F.y : F.z) += l.value;
  const double f_mag = std::sqrt(F.x * F.x + F.y * F.y + F.z * F.z);
  const Vec3 gd = normalized(gravity_dir);
  const Vec3 bn = normalized(build_dir);
  std::vector<double> margin(nb, 0.0);
  for (int round = 0;; ++round) {
    std::vector<char> hangs(G.voxel_count(), 0);
    for (const LaidBridge& b : bridge.laid) {
      for (const auto& nd : b.laid) hangs[nd.first] = 1;
      for (const std::size_t p : b.path) hangs[p] = 1;
      for (const std::size_t t : b.target) hangs[t] = 1;
    }
    const int num_nodes = fea_node_count(G);
    std::vector<char> clamped(static_cast<std::size_t>(num_nodes), 0);
    std::vector<std::array<double, 3>> nodef(static_cast<std::size_t>(num_nodes),
                                             std::array<double, 3>{0.0, 0.0, 0.0});
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t idx = G.index(i, j, k);
          if (hangs[idx] || G.tags[idx] == VoxelTag::Empty || !(rho[idx] > iso)) continue;
          for (const int n : fea_element_nodes(G, i, j, k))
            clamped[static_cast<std::size_t>(n)] = 1;
        }
    for (const LaidBridge& b : bridge.laid) {
      auto centre = [&](std::size_t idx) {
        const int nx = G.nx, ny = G.ny;
        return G.voxel_center(static_cast<int>(idx % static_cast<std::size_t>(nx)),
                              static_cast<int>((idx / static_cast<std::size_t>(nx)) %
                                               static_cast<std::size_t>(ny)),
                              static_cast<int>(idx / (static_cast<std::size_t>(nx) *
                                                      static_cast<std::size_t>(ny))));
      };
      const Vec3 p0 = b.path.size() > 1 ? centre(b.path.back()) : centre(b.path.front());
      const Vec3 p1 = b.path.size() > 1 ? centre(b.path.front()) : centre(b.target.front());
      Vec3 a{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
      if (!(std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z) > 0.0)) a = Vec3{1.0, 0.0, 0.0};
      a = normalized(a);
      const double fa = F.x * a.x + F.y * a.y + F.z * a.z;
      Vec3 perp{F.x - fa * a.x, F.y - fa * a.y, F.z - fa * a.z};
      if (!(std::sqrt(perp.x * perp.x + perp.y * perp.y + perp.z * perp.z) > 1e-9 * (1.0 + f_mag)))
        perp = std::fabs(a.x) < 0.9 ? Vec3{0.0, -a.z, a.y} : Vec3{-a.z, 0.0, a.x};
      perp = normalized(perp);
      const double per = 1.0 / static_cast<double>(b.target.size());
      const Vec3 fv{3.0 * weight_per_voxel * gd.x + 0.1 * f_mag * perp.x * per,
                    3.0 * weight_per_voxel * gd.y + 0.1 * f_mag * perp.y * per,
                    3.0 * weight_per_voxel * gd.z + 0.1 * f_mag * perp.z * per};
      for (const std::size_t t : b.target) {
        const int ti = static_cast<int>(t % static_cast<std::size_t>(G.nx));
        const int tj = static_cast<int>((t / static_cast<std::size_t>(G.nx)) %
                                        static_cast<std::size_t>(G.ny));
        const int tk = static_cast<int>(t / (static_cast<std::size_t>(G.nx) *
                                             static_cast<std::size_t>(G.ny)));
        for (const int n : fea_element_nodes(G, ti, tj, tk)) {
          std::array<double, 3>& f = nodef[static_cast<std::size_t>(n)];
          f[0] += fv.x / 8.0;
          f[1] += fv.y / 8.0;
          f[2] += fv.z / 8.0;
        }
      }
    }
    std::vector<DirichletBC> bcs;
    std::vector<NodalLoad> loads;
    for (int n = 0; n < num_nodes; ++n) {
      const std::size_t u = static_cast<std::size_t>(n);
      for (int c = 0; c < 3; ++c) {
        if (clamped[u]) bcs.push_back({n, c, 0.0});
        else if (nodef[u][static_cast<std::size_t>(c)] != 0.0)
          loads.push_back({n, c, nodef[u][static_cast<std::size_t>(c)]});
      }
    }
    const FixedDesignAnalysis fa =
        analyze_fixed_design(G, params, rho, bcs, loads, material, build_dir,
                             opt.cg_tolerance, opt.cg_max_iterations, opt.solver,
                             margin_stop, knockdown, true, part_solid);
    const double kd = fa.margin.worst_case > 0.0 ? fa.margin_effective / fa.margin.worst_case
                                                 : 1.0;
    for (std::size_t bi = 0; bi < nb; ++bi) {
      const LaidBridge& b = bridge.laid[bi];
      double vm = 0.0, tn = 0.0;
      auto read = [&](std::size_t n) {
        // A stalled solve has no field: nothing to read (its margin is 0 below).
        if (fa.non_convergent || fa.von_mises_field.size() != G.voxel_count()) return;
        vm = std::max(vm, fa.von_mises_field[n]);
        if (fa.stress_tensor_field.size() == 6 * G.voxel_count()) {
          const double* s = &fa.stress_tensor_field[6 * n];
          tn = std::max(tn, bn.x * bn.x * s[0] + bn.y * bn.y * s[1] + bn.z * bn.z * s[2] +
                                2.0 * bn.x * bn.y * s[3] + 2.0 * bn.y * bn.z * s[4] +
                                2.0 * bn.z * bn.x * s[5]);
        }
      };
      for (const auto& nd : b.laid) read(nd.first);
      for (const std::size_t p : b.path) read(p);
      const double in_plane = vm > 0.0 && fa.max_von_mises > 0.0
                                  ? fa.margin.in_plane * fa.max_von_mises / vm : kNoStress;
      const double inter = tn > 0.0 && fa.max_interlayer_tension > 0.0
                               ? fa.margin.interlayer * fa.max_interlayer_tension / tn
                               : kNoStress;
      margin[bi] = fa.non_convergent ? 0.0 : std::min(kNoStress, kd * std::min(in_plane, inter));
    }
    bool again = false;
    for (std::size_t bi = 0; bi < nb; ++bi) {
      if (margin[bi] >= margin_stop || out[bi].thickenings >= kMaxThickenings) continue;
      LaidBridge& b = bridge.laid[bi];
      bridge.voxels += lay_bridge(G, rho, iso, allowed, b, b.radius + 1);
      ++out[bi].thickenings;
      again = true;
    }
    if (!again) break;
  }
  std::vector<char> kept(G.voxel_count(), 0);
  for (std::size_t bi = 0; bi < nb; ++bi)
    if (margin[bi] >= margin_stop)
      for (const auto& nd : bridge.laid[bi].laid) kept[nd.first] = 1;
  for (std::size_t bi = nb; bi-- > 0;) {
    const LaidBridge& b = bridge.laid[bi];
    out[bi].size_mm = (2.0 * b.radius + 1.0) * G.spacing;
    out[bi].hold_margin = margin[bi];
    out[bi].held = margin[bi] >= margin_stop;
    if (out[bi].held) continue;
    for (auto it = b.laid.rbegin(); it != b.laid.rend(); ++it) {
      if (kept[it->first]) continue;
      if (!(it->second > iso) && rho[it->first] > iso) --bridge.voxels;
      rho[it->first] = it->second;
    }
  }
  return out;
}

// FRAGILE JOINTS (reviewer's ruling 2026-10-26 00:08 UTC; a report line only, no
// fix): the places where the printed part holds together only along an EDGE or
// at a CORNER. The solve's connection rule is FACE connectivity (a hex8 edge or
// corner contact is a hinge that carries no load), while the export's bodies
// (items 41 / 47, unchanged) are 26-connected; a joint is a pair of
// face-connected pieces of printed voxels that touch through edge / corner
// neighbours only. One pass on the final printed voxels: label the face
// components, then count the distinct component pairs met across an edge or a
// corner. Deterministic; no ids reach any user-facing text; each joint's
// position (mm, model frame) is the midpoint of its first contact.
struct FragileJoints {
  int count = 0;
  std::vector<Vec3> positions_mm;  // at most kFragileJointPositionsMax
};
FragileJoints fragile_joints(const VoxelGrid& g, const std::vector<double>& rho,
                             double iso) {
  FragileJoints out;
  const std::size_t nv = g.voxel_count();
  if (rho.size() != nv) return out;
  auto printed = [&](std::size_t e) {
    return g.tags[e] != VoxelTag::Empty && rho[e] > iso;
  };
  std::vector<int> label(nv, -1);
  std::vector<int> queue;
  int id = 0;
  const int nx = g.nx, ny = g.ny, nz = g.nz;
  for (std::size_t seed = 0; seed < nv; ++seed) {
    if (!printed(seed) || label[seed] >= 0) continue;
    queue.clear();
    queue.push_back(static_cast<int>(seed));
    label[seed] = id;
    for (std::size_t q = 0; q < queue.size(); ++q) {
      const int e = queue[q];
      const int i = e % nx, j = (e / nx) % ny, k = e / (nx * ny);
      const int nb[6][3] = {{i - 1, j, k}, {i + 1, j, k}, {i, j - 1, k},
                            {i, j + 1, k}, {i, j, k - 1}, {i, j, k + 1}};
      for (const auto& c : nb) {
        if (c[0] < 0 || c[0] >= nx || c[1] < 0 || c[1] >= ny || c[2] < 0 ||
            c[2] >= nz)
          continue;
        const std::size_t f = g.index(c[0], c[1], c[2]);
        if (printed(f) && label[f] < 0) {
          label[f] = id;
          queue.push_back(static_cast<int>(f));
        }
      }
    }
    ++id;
  }
  // Every edge / corner contact between two different face-pieces, keyed by
  // the piece pair; per pair the FIRST contact in ascending voxel order gives
  // the joint's position (the midpoint of the two voxel centres).
  struct Contact {
    std::uint64_t key;
    std::size_t e, f;
  };
  std::vector<Contact> contacts;
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        const std::size_t e = g.index(i, j, k);
        if (label[e] < 0) continue;
        for (int dz = -1; dz <= 1; ++dz)
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
              if (std::abs(dx) + std::abs(dy) + std::abs(dz) < 2) continue;  // self / face
              const int a = i + dx, b = j + dy, c = k + dz;
              if (a < 0 || a >= nx || b < 0 || b >= ny || c < 0 || c >= nz) continue;
              const std::size_t f = g.index(a, b, c);
              const int lf = label[f];
              if (lf < 0 || lf == label[e]) continue;
              const std::uint64_t lo = static_cast<std::uint64_t>(std::min(lf, label[e]));
              const std::uint64_t hi = static_cast<std::uint64_t>(std::max(lf, label[e]));
              contacts.push_back({(lo << 32) | hi, e, f});
            }
      }
  std::stable_sort(contacts.begin(), contacts.end(),
                   [](const Contact& x, const Contact& y) { return x.key < y.key; });
  for (std::size_t q = 0; q < contacts.size(); ++q) {
    if (q > 0 && contacts[q].key == contacts[q - 1].key) continue;
    ++out.count;
    if (out.positions_mm.size() >= kFragileJointPositionsMax) continue;
    auto centre = [&](std::size_t v) {
      const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                     static_cast<std::size_t>(ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                          static_cast<std::size_t>(ny)));
      return g.voxel_center(i, j, k);
    };
    const Vec3 ce = centre(contacts[q].e), cf = centre(contacts[q].f);
    out.positions_mm.push_back(
        Vec3{0.5 * (ce.x + cf.x), 0.5 * (ce.y + cf.y), 0.5 * (ce.z + cf.z)});
  }
  return out;
}

// STAGE 7 STEP 8b: A DESIGN READ AS THE FULL CHECK READS IT (to_analyze.inc, a file analysed on the run's grid). The
// check meshes the design's `iso` crossing on the solve grid (marching_cubes) and voxelizes that file onto the same
// grid (voxelize_onto_grid, all or nothing by cube centre: the default re-check, TOPOPT_RECHECK unset); its design
// grid is the file's cubes, solid, with the load and anchor tags where the file covers them, and nothing elsewhere
// (no element). Here the same two calls and the same grid, without the file. (On the stand and the motor mount the
// file's cubes are exactly the design over `iso`.) The run's own design is soft at its skin, a band of part-filled
// cubes solved at part stiffness, and on thin members most of a section is that band: read as it is, the "about"
// strength fell to half the check on the stand's late steps (12-09).
struct CheckReading {
  VoxelGrid grid;               // the solve grid, with the file's cubes as its solid ones
  std::vector<double> density;  // 1 in the file's cubes, 0 elsewhere
};

CheckReading check_reading(const VoxelGrid& G, const std::vector<double>& d, double iso) {
  CheckReading r;
  r.grid = G;
  r.density.assign(d.size(), 0.0);
  const TriangleMesh m = marching_cubes(G, d, iso);
  if (m.empty()) {
    std::fill(r.grid.tags.begin(), r.grid.tags.end(), VoxelTag::Empty);
    return r;
  }
  const VoxelGrid f = voxelize_onto_grid(m, G);
  for (std::size_t idx = 0; idx < d.size(); ++idx) {
    if (f.tags[idx] == VoxelTag::Empty) {
      r.grid.tags[idx] = VoxelTag::Empty;
      continue;
    }
    const VoxelTag tg = G.tags[idx];
    r.grid.tags[idx] = tg == VoxelTag::Load || tg == VoxelTag::Fixture ? tg : f.tags[idx];
    r.density[idx] = 1.0;
  }
  return r;
}

}  // namespace

// TO rebuild stage 4, piece "pocket" (pipeline.hpp). The SAME rule as
// plsm_void_topology (plsm_topology.hpp, which is not changed): the void inside
// the part, 6-connected; the escape set is everything not printed, Empty voxels
// included; a void component is sealed when its escape component touches none of
// the grid's six boundary planes. Per pocket, so the largest can be told.
SealedPocketSummary sealed_pocket_summary(int nx, int ny, int nz, double h,
                                          const std::vector<double>& occ, double iso,
                                          const std::vector<char>& in_part) {
  SealedPocketSummary out;
  const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
                        static_cast<std::size_t>(nz);
  if (n == 0 || occ.size() != n || in_part.size() != n) return out;
  auto at = [&](int i, int j, int k) { return plsm_at(nx, ny, i, j, k); };
  std::vector<char> isvoid(n, 0), escape(n, 0);
  for (std::size_t v = 0; v < n; ++v) {
    const bool printed = occ[v] > iso;
    escape[v] = printed ? 0 : 1;
    isvoid[v] = (in_part[v] && !printed) ? 1 : 0;
  }
  PlsmDisjointSet dv(n), de(n);
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        const std::size_t v = at(i, j, k);
        if (!escape[v]) continue;
        const std::size_t nb[3] = {i > 0 ? at(i - 1, j, k) : v, j > 0 ? at(i, j - 1, k) : v,
                                   k > 0 ? at(i, j, k - 1) : v};
        for (const std::size_t w : nb) {
          if (w == v || !escape[w]) continue;
          de.join(static_cast<int>(v), static_cast<int>(w));
          if (isvoid[v] && isvoid[w]) dv.join(static_cast<int>(v), static_cast<int>(w));
        }
      }
  std::vector<char> reaches(n, 0);
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        if (i != 0 && j != 0 && k != 0 && i != nx - 1 && j != ny - 1 && k != nz - 1)
          continue;
        const std::size_t v = at(i, j, k);
        if (escape[v]) reaches[static_cast<std::size_t>(de.find(static_cast<int>(v)))] = 1;
      }
  std::vector<long long> size(n, 0);
  for (std::size_t v = 0; v < n; ++v) {
    if (!isvoid[v]) continue;
    if (reaches[static_cast<std::size_t>(de.find(static_cast<int>(v)))]) continue;
    const std::size_t r = static_cast<std::size_t>(dv.find(static_cast<int>(v)));
    if (size[r] == 0) ++out.count;
    ++size[r];
    ++out.voxels;
    out.largest_voxels = std::max(out.largest_voxels, size[r]);
  }
  out.volume_mm3 = static_cast<double>(out.voxels) * h * h * h;
  out.largest_mm3 = static_cast<double>(out.largest_voxels) * h * h * h;
  return out;
}

std::string scenario_unheld_reason(const std::string& name) {
  return "Scenario \u201C" + name + "\u201D's load has no path to its anchors";
}

std::string scenario_too_light_reason(
    const std::vector<std::pair<std::string, double>>& name_and_load_n) {
  if (name_and_load_n.size() < 2) return "";
  std::size_t heaviest = 0;
  for (std::size_t s = 1; s < name_and_load_n.size(); ++s)
    if (name_and_load_n[s].second > name_and_load_n[heaviest].second) heaviest = s;
  const double top = name_and_load_n[heaviest].second;
  const double floor_n = kScenarioMinLoadShare * top;
  for (const auto& [name, load] : name_and_load_n) {
    if (!(load < floor_n * (1.0 - 1e-9))) continue;  // exactly at the line runs
    // kg to 3 significant figures, plain decimals (never an exponent: 1534 kg is
    // "1530 kg"), '.' as the point, no grouping, trailing zeros dropped. The app
    // (LoadScenarioRule.tooLightLine) prints the same characters.
    auto kg = [](double n) {
      const double x = n / 9.80665;
      int decimals = 0;
      if (x > 0.0) decimals = std::max(0, 2 - static_cast<int>(std::floor(std::log10(x))));
      const double step = std::pow(10.0, 2 - static_cast<int>(std::floor(std::log10(x > 0.0 ? x : 1.0))));
      const double rounded = x > 0.0 ? std::round(x * step) / step : 0.0;
      char b[64];
      std::snprintf(b, sizeof b, "%.*f", decimals, rounded);
      std::string s = b;
      if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
      }
      return s + " kg";
    };
    char pct[16];
    std::snprintf(pct, sizeof pct, "%.0f%%", 100.0 * kScenarioMinLoadShare);
    return "Scenario \u201C" + name + "\u201D is too light: its load is " + kg(load) +
           ", but it needs at least " + kg(floor_n) + " (" + pct + " of Scenario \u201C" +
           name_and_load_n[heaviest].first + "\u201D's " + kg(top) +
           "). Raise it or remove the scenario.";
  }
  return "";
}

std::vector<SimpScenario> sized_scenarios(std::vector<SimpScenario> scenarios,
                                          double youngs_modulus_mpa, double spacing,
                                          double weak_spring_rel, double weak_spring_min_scale) {
  // The springs follow the scenario's load (his ask, 2026-10-28): (F_s / F_max)^2, F the
  // 2-norm of its nodal loads. A 1 % twist on fixed springs sat on them cheaply, so the
  // optimizer never joined the arms, and any connection sized for 1 % was softer than
  // the springs ("unheld"). Scaled, an unconnected light arm costs what a full-load one
  // does and the connection it needs follows the load; the weak share is load-consistent.
  std::vector<double> f2(scenarios.size(), 0.0);
  double f2_max = 0.0;
  for (std::size_t s = 0; s < scenarios.size(); ++s) {
    for (const NodalLoad& l : scenarios[s].loads) f2[s] += l.value * l.value;
    f2_max = std::max(f2_max, f2[s]);
  }
  for (std::size_t s = 0; s < scenarios.size(); ++s) {
    const double scale =
        f2_max > 0.0 ? std::max(f2[s] / f2_max, weak_spring_min_scale) : 1.0;
    for (DirichletBC& b : scenarios[s].bcs)
      if (b.spring > 0.0 && !b.contact)
        b.spring = b.spring_tangent =
            weak_spring_rel * youngs_modulus_mpa * spacing * scale;
  }
  return scenarios;
}

ScenarioCertification certify_scenarios(
    const VoxelGrid& G, const std::vector<SimpScenario>& scenarios,
    const std::function<FixedDesignAnalysis(const std::vector<DirichletBC>&,
                                            const std::vector<NodalLoad>&)>& certify,
    bool keep_fields, double unheld_share) {
  ScenarioCertification out;
  if (scenarios.empty()) return out;
  std::size_t worst = 0;
  std::vector<FixedDesignAnalysis> per;
  per.reserve(scenarios.size());
  for (std::size_t s = 0; s < scenarios.size(); ++s) {
    const SimpScenario& sc = scenarios[s];
    per.push_back(certify(sc.bcs, sc.loads));
    const FixedDesignAnalysis& a = per.back();
    ScenarioReport r;
    r.name = sc.name;
    r.margin = a.margin_effective;
    r.peak_mpa = a.max_von_mises;
    std::size_t pk = 0;
    for (std::size_t e = 0; e < a.von_mises_field.size(); ++e)
      if (a.von_mises_field[e] > a.von_mises_field[pk]) pk = e;
    if (!a.von_mises_field.empty())
      r.peak_mm = G.voxel_center(
          static_cast<int>(pk % static_cast<std::size_t>(G.nx)),
          static_cast<int>((pk / static_cast<std::size_t>(G.nx)) %
                           static_cast<std::size_t>(G.ny)),
          static_cast<int>(pk / (static_cast<std::size_t>(G.nx) *
                                 static_cast<std::size_t>(G.ny))));
    Vec3 W{0.0, 0.0, 0.0}, F{0.0, 0.0, 0.0};
    if (a.displacement_field.size() == static_cast<std::size_t>(3 * fea_node_count(G)))
      for (const DirichletBC& bc : sc.bcs) {
        if (!(bc.spring > 0.0) || bc.contact) continue;  // the weak (OFF) springs
        const double* u = &a.displacement_field[3 * static_cast<std::size_t>(bc.node)];
        W.x += bc.spring * u[0];
        W.y += bc.spring * u[1];
        W.z += bc.spring * u[2];
      }
    for (const NodalLoad& l : sc.loads)
      (l.component == 0 ? F.x : l.component == 1 ? F.y : F.z) += l.value;
    const double fm = std::sqrt(F.x * F.x + F.y * F.y + F.z * F.z);
    r.weak_share = fm > 0.0 ? std::sqrt(W.x * W.x + W.y * W.y + W.z * W.z) / fm : 0.0;
    r.unheld = r.weak_share > unheld_share;
    if (r.unheld && out.unheld.empty()) out.unheld = sc.name;
    out.reports.push_back(r);
    if (keep_fields)
      out.fields.push_back({sc.name,
                            std::vector<float>(a.von_mises_field.begin(),
                                               a.von_mises_field.end()),
                            std::vector<float>(a.displacement_field.begin(),
                                               a.displacement_field.end())});
    const auto worse = [](const FixedDesignAnalysis& x, const FixedDesignAnalysis& y) {
      if (x.non_convergent != y.non_convergent) return x.non_convergent;
      return x.margin_effective < y.margin_effective;
    };
    if (s > 0 && worse(a, per[worst])) worst = s;
  }
  out.reports[worst].governs = true;
  out.governing = std::move(per[worst]);
  if (!out.unheld.empty()) out.governing.accepted = false;
  return out;
}

// --- THE ONE design-domain resolution (pipeline.hpp) -------------------------
// The expansion + BC/load remap minimize_plastic used to perform inline, lifted
// so the re-certification paths in run_job call the SAME code rather than a
// second reconstruction of it (task 2026-08-03-design-box-recertification).
// minimize_plastic below now calls this; there is no other implementation.
SolvedDesignDomain resolve_design_domain(const VoxelGrid& part_grid,
                                         const std::vector<DirichletBC>& bcs,
                                         const MinimizePlasticOptions& options) {
  SolvedDesignDomain out;
  out.expanded = options.design_box.has_value();
  if (!out.expanded) {
    // No box: the caller's inputs verbatim. The mask stays EMPTY (the driver
    // then builds make_active_mask / uses the caller's own design_mask), so
    // this branch cannot perturb a no-box run.
    if (!options.design_mask.empty() &&
        options.design_mask.size() != part_grid.voxel_count())
      throw std::invalid_argument(
          "resolve_design_domain: design_mask size != grid.voxel_count()");
    out.grid = part_grid;
    out.bcs = bcs;
    out.external_loads = options.external_loads;
    out.scenarios = options.scenarios;
    return out;
  }

  // M7.anchor-integrity on the box path (handoff 082): a caller `design_mask` is
  // the anchor PAD (mask_step_face FrozenSolid, PART-grid indexed; diagnosis 064).
  // Its validity depends on freeze_imported_part:
  //   * freeze_imported_part == true (the "add material" feature): the WHOLE import
  //     is already FrozenSolid and the box builds the mask itself, so a caller pad
  //     is redundant AND ambiguous — REJECT it, exactly as the pre-082 driver did
  //     (test_design_domain's add-material contract still throws here).
  //   * freeze_imported_part == false (whole-domain optimize, the DEFAULT): handoff
  //     080 made the imported part an Active/REMOVABLE region, so only the 1-voxel
  //     Load/Fixture BC skin is pinned and the optimizer can carve an anchor boss
  //     thin. A caller pad is now MEANINGFUL — it re-freezes that N-voxel boss — so
  //     MERGE it into the expanded mask (below) instead of rejecting it.
  if (!options.design_mask.empty()) {
    if (options.freeze_imported_part)
      throw std::invalid_argument(
          "minimize_plastic: a caller design_mask is rejected together with a "
          "design_box when freeze_imported_part is set (the frozen box builds "
          "the effective mask itself)");
    if (options.design_mask.size() != part_grid.voxel_count())
      throw std::invalid_argument(
          "minimize_plastic: design_mask size != part grid.voxel_count()");
  }
  // Align the expanded grid's element dims to a power of two (8 => >= 3
  // multigrid levels) by appending Empty high-side voxels. The design-box
  // system is ~1e-9-contrast and ~2M-DOF; without an even-dimensioned grid the
  // geometric-multigrid hierarchy cannot coarsen (an odd axis makes it bail to
  // an effectively-hung Jacobi-CG). The padding adds no physics (Empty voxels,
  // void-gated) and leaves the BC/load remap offset unchanged. See voxel.hpp.
  const DesignDomain domain = expand_design_domain(
      part_grid, *options.design_box, options.keep_out_boxes,
      options.freeze_imported_part, kDesignBoxCoarsenAlign);
  // MERGE the caller anchor pad into the expanded mask. The pad is indexed on the
  // PART grid; the expanded grid is LARGER and sits at a whole-voxel offset
  // (domain.offset_*, the SAME offset remap_node_to_domain applies to the BCs and
  // loads just below). MERGE RULE: a part voxel the caller marked FrozenSolid
  // becomes FrozenSolid at its offset location in the expanded mask;
  // expand_design_domain's Active / FrozenVoid / Empty classification stands
  // everywhere else. The pad only ADDS keep-in (FrozenSolid) voxels — the sole
  // value mask_step_face writes — so nothing else is propagated and the box's own
  // domain is never un-frozen. A pad FrozenSolid voxel always sits on a part-solid
  // voxel (mask_step_face walks solid layers), which the whole-domain expand left
  // Active; the overlay pins it back to a keep-in boss.
  out.grid = domain.grid;
  out.mask = domain.mask;
  out.offset_i = domain.offset_i;
  out.offset_j = domain.offset_j;
  out.offset_k = domain.offset_k;
  if (!options.design_mask.empty()) {
    for (int pk = 0; pk < part_grid.nz; ++pk)
      for (int pj = 0; pj < part_grid.ny; ++pj)
        for (int pi = 0; pi < part_grid.nx; ++pi) {
          if (options.design_mask[part_grid.index(pi, pj, pk)] !=
              MaskValue::FrozenSolid)
            continue;
          out.mask[domain.grid.index(pi + domain.offset_i, pj + domain.offset_j,
                                     pk + domain.offset_k)] =
              MaskValue::FrozenSolid;
        }
  }
  // CORE LIST item 50 — domain_box_only: the part outside the box is not design
  // space unless something froze it; it is emptied (no element, no variable).
  if (options.domain_box_only) {
    const DesignBox& box = *options.design_box;
    for (int pk = 0; pk < part_grid.nz; ++pk)
      for (int pj = 0; pj < part_grid.ny; ++pj)
        for (int pi = 0; pi < part_grid.nx; ++pi) {
          const VoxelTag t = part_grid.tag(pi, pj, pk);
          if (t == VoxelTag::Empty || t == VoxelTag::Load || t == VoxelTag::Fixture)
            continue;
          const int i = pi + domain.offset_i, j = pj + domain.offset_j,
                    k = pk + domain.offset_k;
          const std::size_t idx = out.grid.index(i, j, k);
          if (out.mask[idx] == MaskValue::FrozenSolid) continue;
          const Vec3 c = out.grid.voxel_center(i, j, k);
          if (c.x >= box.min.x && c.x <= box.max.x && c.y >= box.min.y &&
              c.y <= box.max.y && c.z >= box.min.z && c.z <= box.max.z)
            continue;
          out.grid.tags[idx] = VoxelTag::Empty;
          out.mask[idx] = MaskValue::FrozenVoid;
        }
  }
  out.bcs.reserve(bcs.size());
  for (const DirichletBC& bc : bcs) {
    DirichletBC remapped = bc;  // every field, bearing springs included (REAL BOLTS)
    remapped.node = remap_node_to_domain(part_grid, domain, bc.node);
    out.bcs.push_back(remapped);
  }
  if (!options.external_loads.empty()) {
    out.external_loads.reserve(options.external_loads.size());
    for (const NodalLoad& nl : options.external_loads)
      out.external_loads.push_back(
          {remap_node_to_domain(part_grid, domain, nl.node), nl.component,
           nl.value});
  }
  for (const SimpScenario& sc : options.scenarios) {  // LOAD SCENARIOS
    SimpScenario r;
    r.name = sc.name;
    for (const DirichletBC& bc : sc.bcs) {
      DirichletBC remapped = bc;
      remapped.node = remap_node_to_domain(part_grid, domain, bc.node);
      r.bcs.push_back(remapped);
    }
    for (const NodalLoad& nl : sc.loads)
      r.loads.push_back({remap_node_to_domain(part_grid, domain, nl.node), nl.component,
                         nl.value});
    out.scenarios.push_back(std::move(r));
  }
  return out;
}

// --- THE ONE effective design mask (pipeline.hpp) ----------------------------
// The base classification plus the "Keep clear" overlay, composed in one place
// so the mask a run OPTIMISES under and the load it SOLVES under are derived
// from the same object. minimize_plastic below consumes it; design_domain_loads
// consumes it to decide which voxels still hold material to weigh.
DesignMask design_domain_mask(const SolvedDesignDomain& domain,
                              const MinimizePlasticOptions& options) {
  const VoxelGrid& G = domain.grid;
  // Mask-aware optimize. With a design box the effective mask is built by
  // expand_design_domain (imported part FrozenSolid, keep-out FrozenVoid, the
  // rest of the design volume Active). Otherwise: an all-Active mask — Fixture
  // voxels are implicitly FrozenSolid (M3.7), so the §7 V3 retention gate holds
  // structurally. M7.anchor-integrity (FIX 1): when the caller supplies a design
  // mask (no design box) it REPLACES the all-Active default, letting the
  // anchor/load faces freeze an N-voxel structural pad (FrozenSolid) rather than
  // only the 1-voxel BC skin (diagnosis 064). Load/Fixture tags are still forced
  // FrozenSolid on top of it by the mask-aware simp path (effective_mask), so the
  // mask only ADDS keep-in pad voxels; it never un-freezes a tagged BC voxel.
  if (!domain.expanded && !options.design_mask.empty() &&
      options.design_mask.size() != G.voxel_count())
    throw std::invalid_argument(
        "minimize_plastic: design_mask size != grid.voxel_count()");
  DesignMask mask =
      domain.expanded ? domain.mask
                      : (options.design_mask.empty() ? make_active_mask(G)
                                                     : options.design_mask);

  // Handoff 100 — OR the "Keep clear" clearance overlay into the effective mask.
  // `clearance_void` is SOLVED-grid-indexed: each FrozenVoid entry forbids
  // NEW growth into a declared clearance region (a swept bolt cylinder / a slab
  // in front of a mounting face), EXCEPT where the effective mask already pins
  // the voxel FrozenSolid — the imported part / anchor pad WINS (design 095
  // STEP 1c; the rasterizer already excluded part material, this guards the pad
  // + frozen box too). EMPTY (the default) → no clearance → this is skipped and
  // the run is byte-for-byte identical to before (THE ONE RULE).
  if (!options.clearance_void.empty()) {
    if (options.clearance_void.size() != G.voxel_count())
      throw std::invalid_argument(
          "minimize_plastic: clearance_void size != solved grid voxel_count()");
    for (std::size_t idx = 0; idx < mask.size(); ++idx)
      if (options.clearance_void[idx] == MaskValue::FrozenVoid &&
          mask[idx] != MaskValue::FrozenSolid)
        mask[idx] = MaskValue::FrozenVoid;
  }
  return mask;
}

// --- PRE-FLIGHT LOAD-PATH CONNECTIVITY (pipeline.hpp, guard 1) ---------------
// The maximal structure this job could ever produce — density 1 wherever the
// optimizer is ALLOWED to hold material — walked by the connectivity belt. If
// even that field cannot carry force from the load to the anchor, no field the
// optimizer can produce will, and no amount of solving will discover it.
PreflightLoadPath preflight_load_path(const SolvedDesignDomain& domain,
                                      const MinimizePlasticOptions& options) {
  const double t0 = steady_clock_ms();
  PreflightLoadPath pf;
  pf.ran = true;
  const VoxelGrid& G = domain.grid;
  // THE optimizer's own two calls, in the optimizer's own order — the clearance
  // overlay first (design_domain_mask), then the M1.6 tag reclassification
  // (effective_design_mask). Nothing here re-derives what "allowed" means.
  const DesignMask eff =
      effective_design_mask(G, design_domain_mask(domain, options));
  std::vector<double> allowed(G.voxel_count(), 0.0);
  for (std::size_t idx = 0; idx < eff.size(); ++idx) {
    if (eff[idx] == MaskValue::FrozenVoid) {
      ++pf.forbidden_voxels;
      continue;
    }
    allowed[idx] = 1.0;
    if (eff[idx] == MaskValue::FrozenSolid)
      ++pf.allowed_frozen_solid;
    else
      ++pf.allowed_active;
  }
  pf.walk = walk_load_path(G, allowed, 0.5);
  pf.wall_ms = steady_clock_ms() - t0;
  return pf;
}

std::vector<NodalLoad> design_domain_loads(const SolvedDesignDomain& domain,
                                           const MinimizePlasticOptions& options,
                                           double material_density_g_cm3) {
  // The design load (pipeline.hpp modeling note). Mode (a): a caller-supplied
  // external load case (the user's tagged Load faces via traction_loads, already
  // remapped onto the expanded grid by resolve_design_domain) takes precedence.
  // A declared traction is a SURFACE load on the part's own faces, so the
  // clearance below has nothing to say about it.
  if (!options.external_loads.empty()) return domain.external_loads;

  // Mode (b): self-weight on the effective solid grid (self_weight_loads
  // validates density/gravity/direction and normalizes the direction
  // internally; with a design box the weight covers the frozen part plus the
  // Active design envelope).
  //
  // ...MINUS the material the effective mask has removed — see
  // masked_self_weight_loads above for why weighing a FrozenVoid voxel refuses
  // the run, and pipeline.hpp for the modeling statement. With no clearance
  // nothing in `mask` is FrozenVoid over a voxel the grid does not already tag
  // Empty, so this is bit-identical to weighing `domain.grid` itself — THE ONE
  // RULE, asserted in test_selfweight_clearance_void SW3(a).
  return masked_self_weight_loads(domain.grid, design_domain_mask(domain, options),
                                  material_density_g_cm3, options.gravity,
                                  options.gravity_direction);
}

std::vector<char> original_part_voxels(const VoxelGrid& part_grid,
                                       const SolvedDesignDomain& domain) {
  std::vector<char> in_part(domain.grid.voxel_count(), 0);
  for (int pk = 0; pk < part_grid.nz; ++pk)
    for (int pj = 0; pj < part_grid.ny; ++pj)
      for (int pi = 0; pi < part_grid.nx; ++pi) {
        if (part_grid.tags[part_grid.index(pi, pj, pk)] == VoxelTag::Empty)
          continue;
        in_part[domain.grid.index(pi + domain.offset_i, pj + domain.offset_j,
                                  pk + domain.offset_k)] = 1;
      }
  return in_part;
}

VoxelGrid minimize_plastic_solved_grid(const VoxelGrid& grid,
                                       const MinimizePlasticOptions& options) {
  // Mirror EXACTLY the design-domain expansion minimize_plastic performs: it is
  // now literally the same call (resolve_design_domain), so the two cannot
  // drift. Expansion is pure geometry (no voxelization, no solve), so this
  // returns the identical grid the driver solves on without running the ladder.
  // With no design box the solved grid IS the caller's grid.
  if (!options.design_box.has_value()) return grid;
  return resolve_design_domain(grid, /*bcs=*/{}, options).grid;
}

// The gate's arming predicate. Declared in pipeline.hpp; see the reasoning
// there. Defined here because this is the only place that consults it, so the
// declaration and the use cannot drift.
bool conditional_mma_projection_armed(const MinimizePlasticOptions& options) {
  return options.conditional_mma_projection_mnd_threshold > 0.0 &&
         options.updater == SimpUpdater::MMA && !options.simp.mma_projection &&
         !options.simp.semdot && options.plsm.mode != PlsmMode::Parametric;
}

namespace {

// Material -> SIMP params (penalty p = 3 per ARCHITECTURE §4), the classic posture
// every run starts from; a lattice run adds its lattice material on top.
SimpParams run_simp_params(const Material& material, const MinimizePlasticOptions& options) {
  SimpParams params;
  // E-01 (TO rebuild stage 5): every solve of the run gets the run's settings.
  if (options.simp.use_solver_settings) params.solver_settings = &options.simp.solver_settings;
  params.youngs_modulus = material.youngs_modulus_mpa;
  params.poisson = material.poisson;
  params.penalty = 3.0;
  return params;
}

// THE CONNECTION RULE (to_stage_switch.hpp, TOPOPT_CONNECTION=support; unset =
// today's bytes). Held for as long as this object lives: every solve counts a piece
// as held only when it reaches a support. In the self-weight mode the solve is also
// told each voxel's weight, so a loose piece leaves with its own weight; with an
// external load case nothing is registered, so every load is an applied load and a
// loose piece that carries one refuses the version (FeaLoadUnheld).
struct ConnectionRuleScope {
  std::vector<double> body_voxel_force;
  std::optional<FeaAnchorBySupportOnly> held_by_support_only;
  std::optional<FeaBodyLoadScope> body_load_scope;
  ConnectionRuleScope(const SolvedDesignDomain& domain, const MinimizePlasticOptions& options,
                      const Material& material) {
    if (to_connection_rule_on()) {
      held_by_support_only.emplace();
      if (options.external_loads.empty()) {
        body_voxel_force = masked_self_weight_voxel_force(
            domain.grid, design_domain_mask(domain, options), material.density_g_cm3,
            options.gravity);
        body_load_scope.emplace(body_voxel_force, normalized(options.gravity_direction));
      }
    }
  }
  ConnectionRuleScope(const ConnectionRuleScope&) = delete;
  ConnectionRuleScope& operator=(const ConnectionRuleScope&) = delete;
};

// TO rebuild stage 2, TOPOPT_STRENGTH=surface only: THE STRESS VIEW the margin probe
// and the certificate solve read stress on (the reviewer's ruling: drawn-face fills
// in the loop, never fill^3). A copy of the solved grid G and of the design in which
//  - a voxel whose centre is inside the DRAWN part (not Empty in the part grid),
//    not Load or Fixture, holds min(design, drawn fill);
//  - a voxel Empty in G that the drawn faces cut (fill >= kStressMaterialFloor)
//    beside printed material (a 6-neighbour >= 0.5) gets an element at its fill.
// The part grid sits in G at domain.offset_*; G's voxels outside the part grid's
// extent are left as they are. Mass, grams, V3 and the files stay on the design
// itself (analyze_fixed_design's stress_view). Null in every other mode. `*said`
// makes the log line once per run.
std::unique_ptr<StressView> drawn_fill_stress_view(const VoxelGrid& part_grid,
                                                   const SolvedDesignDomain& domain,
                                                   const MinimizePlasticOptions& options,
                                                   const std::vector<double>& rho_d,
                                                   bool* said) {
  const VoxelGrid& G = domain.grid;
  const bool drawn_view_on = strength_mode() == StrengthMode::Surface &&
                             !options.drawn_fill.empty() &&
                             options.drawn_fill.size() == part_grid.voxel_count();
  if (!drawn_view_on || rho_d.size() != G.voxel_count()) return nullptr;
  auto sv = std::make_unique<StressView>();
  sv->grid = G;
  sv->density = rho_d;
  std::size_t lowered = 0, added = 0;
  for (int kp = 0; kp < part_grid.nz; ++kp)
    for (int jp = 0; jp < part_grid.ny; ++jp)
      for (int ip = 0; ip < part_grid.nx; ++ip) {
        const int i = ip + domain.offset_i, j = jp + domain.offset_j, k = kp + domain.offset_k;
        if (i < 0 || j < 0 || k < 0 || i >= G.nx || j >= G.ny || k >= G.nz) continue;
        const std::size_t p = part_grid.index(ip, jp, kp), g = G.index(i, j, k);
        const double f = options.drawn_fill[p];
        const VoxelTag tg = G.tags[g];
        if (part_grid.tags[p] != VoxelTag::Empty) {
          if (tg == VoxelTag::Empty || tg == VoxelTag::Load || tg == VoxelTag::Fixture) continue;
          if (f < rho_d[g]) {
            sv->density[g] = f;
            ++lowered;
          }
        } else if (tg == VoxelTag::Empty && f >= kStressMaterialFloor) {
          const int di[6] = {1, -1, 0, 0, 0, 0}, dj[6] = {0, 0, 1, -1, 0, 0}, dk[6] = {0, 0, 0, 0, 1, -1};
          bool beside = false;
          for (int q = 0; q < 6 && !beside; ++q) {
            const int a = i + di[q], b = j + dj[q], c = k + dk[q];
            if (a < 0 || b < 0 || c < 0 || a >= G.nx || b >= G.ny || c >= G.nz) continue;
            const std::size_t u = G.index(a, b, c);
            beside = G.tags[u] != VoxelTag::Empty && rho_d[u] >= 0.5;
          }
          if (beside) {
            sv->grid.tags[g] = VoxelTag::Interior;
            sv->density[g] = f;
            ++added;
          }
        }
      }
  if (!*said) {
    *said = true;
    std::fprintf(stderr,
                 "[drawn fill] stress view: %zu voxel(s) lowered to their drawn fill, %zu "
                 "sliver voxel(s) added\n",
                 lowered, added);
  }
  return sv;
}

// THE CERTIFICATION of one design on the solved domain: one penalized solve per
// load case (analyze_fixed_design), every scenario when there are scenarios (the
// worst governs, certify_scenarios). The rung gate (minimize_plastic) and
// certify_design_on_domain both run THIS, so the two cannot drift.
struct DomainCertification {
  const VoxelGrid* grid = nullptr;
  const SimpParams* params = nullptr;
  const std::vector<DirichletBC>* bcs = nullptr;
  const std::vector<NodalLoad>* loads = nullptr;
  const std::vector<SimpScenario>* scenarios = nullptr;
  const Material* material = nullptr;
  Vec3 build_dir;
  double cg_tolerance = 0.0;
  int cg_max_iterations = 0;
  SolverKind solver{};
  double margin_stop = 0.0;
  const KnockdownSpec* knockdown = nullptr;
  double part_solid = 0.0;
  const LatticePosture* lattice = nullptr;
  bool score_orientations = false;
  bool build_direction_inferred = false;
  bool auto_apply_orientation = false;
  double iso = kIso;
  bool gate_on_strut_strength = false;
};

ScenarioCertification certify_on_domain(const DomainCertification& c,
                                        const std::vector<double>& rho, bool load_path_ok,
                                        const StressView* view) {
  auto certify = [&](const std::vector<DirichletBC>& cert_bcs,
                     const std::vector<NodalLoad>& cert_loads) {
    return analyze_fixed_design(
        *c.grid, *c.params, rho, cert_bcs, cert_loads, *c.material, c.build_dir,
        c.cg_tolerance, c.cg_max_iterations, c.solver, c.margin_stop, *c.knockdown,
        load_path_ok, c.part_solid, c.lattice, c.score_orientations,
        c.build_direction_inferred, c.auto_apply_orientation, c.iso,
        c.gate_on_strut_strength, /*knobs=*/nullptr, view);
  };
  if (c.scenarios->empty()) {
    ScenarioCertification sc;
    sc.governing = certify(*c.bcs, *c.loads);
    return sc;
  }
  return certify_scenarios(*c.grid, *c.scenarios, certify, /*keep_fields=*/true);
}

}  // namespace

// Stage 6 (TOReview 11-29 12:06Z): a rung's certification on a density the caller
// made, on the solved grid (pipeline.hpp).
FixedDesignAnalysis certify_design_on_domain(const VoxelGrid& part_grid,
                                             const Material& material,
                                             const std::vector<DirichletBC>& bcs,
                                             const MinimizePlasticOptions& options,
                                             const std::vector<double>& density_on_solved_grid) {
  if (options.multiscale_lattice || options.frozen_lattice)
    throw std::invalid_argument(
        "certify_design_on_domain: a lattice run is certified on its rung's own lattice "
        "posture, which only minimize_plastic builds");
  const SolvedDesignDomain domain = resolve_design_domain(part_grid, bcs, options);
  const VoxelGrid& G = domain.grid;
  if (density_on_solved_grid.size() != G.voxel_count())
    throw std::invalid_argument(
        "certify_design_on_domain: density size != solved-grid voxel_count "
        "(build it against minimize_plastic_solved_grid)");
  const std::vector<SimpScenario> scenarios =
      sized_scenarios(domain.scenarios, material.youngs_modulus_mpa, G.spacing);
  const std::vector<NodalLoad> loads =
      design_domain_loads(domain, options, material.density_g_cm3);
  const ConnectionRuleScope connection_rule(domain, options, material);
  const SimpParams params = run_simp_params(material, options);
  const KnockdownSpec knockdown = knockdown_spec_for(options);
  const bool load_path_ok = load_path_connected(G, density_on_solved_grid, kIso);
  bool said = false;
  const std::unique_ptr<StressView> view =
      drawn_fill_stress_view(part_grid, domain, options, density_on_solved_grid, &said);
  DomainCertification c;
  c.grid = &G;
  c.params = &params;
  c.bcs = &domain.bcs;
  c.loads = &loads;
  c.scenarios = &scenarios;
  c.material = &material;
  c.build_dir = resolve_build_direction(options);
  c.cg_tolerance = options.simp.cg_tolerance;
  c.cg_max_iterations = options.simp.cg_max_iterations;
  c.solver = options.simp.solver;
  c.margin_stop = options.margin_stop;
  c.knockdown = &knockdown;
  c.part_solid = static_cast<double>(part_grid.solid_count());
  c.build_direction_inferred = resolve_build_direction_is_inferred(options);
  return certify_on_domain(c, density_on_solved_grid, load_path_ok, view.get()).governing;
}

MinimizePlasticResult minimize_plastic(const VoxelGrid& grid,
                                       const Material& material,
                                       const std::string& material_name,
                                       const std::vector<DirichletBC>& bcs,
                                       const SettingsRules& rules,
                                       const MinimizePlasticOptions& options) {
  // --- Argument validation (the driver's own inputs) -----------------------
  const std::vector<double>& ladder = options.volume_fraction_ladder;
  if (ladder.empty())
    throw std::invalid_argument(
        "minimize_plastic: volume_fraction_ladder is empty");
  // ── REDUCTION or GROWTH (task 2026-08-03-growth-ladder) ───────────────────
  // A ladder rung above 1.0 asks the run to print MORE material than the
  // imported part carries — the mirror of reduction, for a part that is too WEAK
  // rather than too heavy (production_growth_ladder). It is the SAME walk in the
  // SAME direction: rungs descend, the first rung under margin_stop stops the
  // ladder, and the LAST ACCEPTED rung is the recommendation — which on a growth
  // ladder reads "the SMALLEST addition that passes".
  //
  // The pre-growth rule was `vf in (0, 1]` and it is UNCHANGED for every ladder
  // that stays at or below 1.0. Above it, THREE further conditions hold, each
  // closing a way the feature could lie:
  //   (i)  ALL-OR-NOTHING. Either every rung is <= 1.0 (reduction) or every rung
  //        is > 1.0 (growth). A mixed ladder would ask one run to both remove and
  //        add against the same part reference and there is no honest way to name
  //        its recommendation, so it is refused rather than silently ordered.
  //   (ii) BOUNDED by kMaxLadderVolumeFraction (report.hpp), so a mistyped rung
  //        (2.5 for 0.25) is a refusal, not an expensive silent success.
  //   (iii) A DESIGN BOX. Checked below, where the domain is resolved: growth
  //        needs somewhere to GO, and without it the run could only redistribute
  //        the part's own material while calling the result growth.
  const bool growth_ladder = ladder.front() > 1.0;
  for (std::size_t r = 0; r < ladder.size(); ++r) {
    if (!std::isfinite(ladder[r]) || !(ladder[r] > 0.0))
      throw std::invalid_argument(
          "minimize_plastic: a ladder volume fraction is not in (0, 1]");
    if (!growth_ladder && !(ladder[r] <= 1.0))
      throw std::invalid_argument(
          "minimize_plastic: a ladder volume fraction is not in (0, 1]");
    if (growth_ladder && !(ladder[r] > 1.0))
      throw std::invalid_argument(
          "minimize_plastic: volume_fraction_ladder mixes GROWTH rungs (> 1) "
          "with reduction rungs (<= 1) — rung " +
          std::to_string(r) + " is " + std::to_string(ladder[r]) +
          ". One run reduces plastic against the part or grows it, not both: "
          "there is no honest recommendation for a ladder that does each on "
          "different rungs.");
    if (growth_ladder && !(ladder[r] <= kMaxLadderVolumeFraction))
      throw std::invalid_argument(
          "minimize_plastic: growth rung " + std::to_string(r) + " is " +
          std::to_string(ladder[r]) + ", above the " +
          std::to_string(kMaxLadderVolumeFraction) +
          " ladder cap (at most double the imported part)");
    if (r > 0 && !(ladder[r] < ladder[r - 1]))
      throw std::invalid_argument(
          "minimize_plastic: volume_fraction_ladder is not strictly "
          "descending");
  }
  if (!std::isfinite(options.margin_stop) || options.margin_stop < 0.0)
    throw std::invalid_argument(
        "minimize_plastic: margin_stop must be finite and >= 0");
  // M7.anchor-integrity (FIX 2): the floor multiple is >= 1.0 or +infinity
  // (disabled). NaN and values < 1 are rejected; +infinity is allowed as the
  // "disabled" sentinel (the default). `>= 1.0` is false for NaN, so this also
  // rejects NaN.
  if (!(options.margin_floor_multiple >= 1.0))
    throw std::invalid_argument(
        "minimize_plastic: margin_floor_multiple must be >= 1 or +infinity");
  if (!std::isfinite(options.min_feature_mm) || options.min_feature_mm < 0.0)
    throw std::invalid_argument(
        "minimize_plastic: min_feature_mm must be finite and >= 0");
  // Handoff 123 — the conditional MMA-projection grayness gate threshold; 0 (the
  // default) disables it, so this rejects only a genuinely malformed value and
  // every existing caller is unaffected.
  if (!std::isfinite(options.conditional_mma_projection_mnd_threshold) ||
      options.conditional_mma_projection_mnd_threshold < 0.0)
    throw std::invalid_argument(
        "minimize_plastic: conditional_mma_projection_mnd_threshold must be "
        "finite and >= 0");
  if (!std::isfinite(options.infill_percent))
    throw std::invalid_argument(
        "minimize_plastic: infill_percent must be finite");
  // Width-aware knockdown inputs (handoff 2026-07-26-width-aware-knockdown). Both
  // default to a no-op (wall_loops 0, and width_aware_knockdown false), so this
  // rejects only a genuinely malformed value and every existing caller is unaffected.
  if (options.wall_loops < 0)
    throw std::invalid_argument("minimize_plastic: wall_loops must be >= 0");
  if (!std::isfinite(options.wall_line_width_mm) ||
      options.wall_line_width_mm < 0.0)
    throw std::invalid_argument(
        "minimize_plastic: wall_line_width_mm must be finite and >= 0");
  // The outer-wall width's < 0 is the "mirror inner" sentinel (the default), so only a
  // finite value is required here — a NaN / +inf outer width is still rejected.
  if (!std::isfinite(options.wall_line_width_outer_mm))
    throw std::invalid_argument(
        "minimize_plastic: wall_line_width_outer_mm must be finite");
  // Diagnosis 095 — the silent-self-weight-fall-through guard. A load-case caller
  // sets require_external_loads; an empty external_loads then means the user's
  // force never reached the solver, and falling through to self-weight would ship
  // a fragmented, tab-removed design as if it succeeded. Refuse it explicitly.
  // Default false, so genuine self-weight runs and every existing caller are
  // unaffected (byte-identical).
  if (options.require_external_loads && options.external_loads.empty())
    throw std::invalid_argument(
        "minimize_plastic: require_external_loads is set but external_loads is "
        "empty — a load case produced no non-zero force, so the run would fall "
        "through to a self-weight optimize (which strips the unloaded tab and "
        "fragments the design). Refusing to silently run self-weight; check that "
        "the load case's force reached the solver.");
  // `gravity` is only the SELF-WEIGHT magnitude; it is unused when the caller
  // supplies an external load case, so only require it there.
  if (options.external_loads.empty() &&
      (!std::isfinite(options.gravity) || !(options.gravity > 0.0)))
    throw std::invalid_argument(
        "minimize_plastic: gravity must be finite and > 0");
  {
    // Always required: it defines the reported build orientation + interlayer axis.
    const Vec3& d = options.gravity_direction;
    if (!(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) > 1e-300))
      throw std::invalid_argument(
          "minimize_plastic: gravity_direction is (near) zero length");
  }

  // --- M7.dom-core: optional design-volume expansion -----------------------
  // With a design box supplied, expand the run onto a LARGER grid whose mask
  // freezes the imported part (FrozenSolid), voids the keep-out boxes
  // (FrozenVoid) and opens the rest of the design volume to the optimizer
  // (Active) — the "add material" feature. The mounting BCs and any external
  // loads are node-indexed to the imported part, so they are remapped onto the
  // expanded grid. When no design box is supplied, `G` / `B` alias the caller's
  // `grid` / `bcs` and every quantity derived below is byte-for-byte identical to
  // the pre-M7.dom-core driver (the design-box branch is simply skipped).
  //
  // THE expansion + remap lives in resolve_design_domain (above, pipeline.hpp)
  // so the re-certification paths call the SAME code rather than reconstruct it
  // (task 2026-08-03-design-box-recertification). This site is unchanged in what
  // it computes — the identical expand_design_domain call, the identical anchor-
  // pad merge and the identical remap_node_to_domain over BCs and external loads
  // — it simply no longer owns the only copy.
  const SolvedDesignDomain domain = resolve_design_domain(grid, bcs, options);
  // LOAD SCENARIOS: the weak springs that hold an anchor OFF in a scenario are sized
  // HERE, where the material is known: kScenarioWeakSpringRel of the part's own
  // element stiffness per node (E x h), which is what a clamp holds the part with. The
  // load case's value is a placeholder.
  const std::vector<SimpScenario> run_scenarios =
      sized_scenarios(domain.scenarios, material.youngs_modulus_mpa, domain.grid.spacing);
  const bool expanded = domain.expanded;
  // The effective grid + BCs the whole pipeline runs on (the expanded pair with a
  // design box, else the caller's inputs verbatim).
  const VoxelGrid& G = domain.grid;
  const std::vector<DirichletBC>& B = domain.bcs;

  // TO rebuild stage 2, TOPOPT_STRENGTH=surface only: THE STRESS VIEW the margin probe
  // and the certificate solve and read stress on (the reviewer's ruling: drawn-face
  // fills in the loop, never fill^3). A copy of G and of the design in which
  //  - a voxel whose centre is inside the DRAWN part (not Empty in the part grid),
  //    not Load or Fixture, holds min(design, drawn fill);
  //  - a voxel Empty in G that the drawn faces cut (fill >= kStressMaterialFloor)
  //    beside printed material (a 6-neighbour >= 0.5) gets an element at its fill.
  // The part grid sits in G at domain.offset_*; G's voxels outside the part grid's
  // extent are left as they are. Mass, grams, V3 and the files stay on the design
  // itself (analyze_fixed_design's stress_view). Null in every other mode.
  bool drawn_view_said = false;
  auto drawn_stress_view = [&](const std::vector<double>& rho_d) -> std::unique_ptr<StressView> {
    return drawn_fill_stress_view(grid, domain, options, rho_d, &drawn_view_said);
  };

  // Handoff 127 (Amendment 2): start this run's multigrid stagnation latch fresh,
  // on the (single) thread that will issue every solve below — the warm-start
  // pre-solve, the ladder rungs, and the recovery solves. The latch is sticky
  // within a run and per-thread, so without this reset a prior run's stagnation
  // could carry over. Inert for the JacobiCG library default (nothing reads it).
  fea_matfree_reset_mg_stagnation_latch();
  // Handoff 133 — same discipline for the Krylov recycle basis: it is sticky and
  // thread-local, so a prior run's subspace must never leak into this one. Inert
  // when recycling is off (the library default).
  fea_reset_krylov_recycle_space();
  // Handoff 2026-07-29-geneo-arming — same discipline for the GenEO deflation
  // basis + its lifecycle counters: a prior run's coarse space (or its
  // degradation reference) must never leak into this one. Inert when the
  // deflation is off (the library default).
  fea_reset_geneo_basis();

  // --- Fixed pipeline setup (shared across every rung) ---------------------
  // The design load, computed once and held across rungs (pipeline.hpp modeling
  // note). Mode (a): a caller-supplied external load case (the user's tagged Load
  // faces via traction_loads, remapped onto the expanded grid when a design box
  // is set) takes precedence. Mode (b): self-weight on the effective solid grid
  // (self_weight_loads validates density/gravity/direction and normalizes the
  // direction internally; with a design box the weight covers the frozen part
  // plus the Active design envelope, held fixed across rungs). ONE definition
  // (design_domain_loads), shared with every re-certification site — so "the
  // load this run certified under" is reconstructed, never re-derived.
  const std::vector<NodalLoad> loads =
      design_domain_loads(domain, options, material.density_g_cm3);

  // THE CONNECTION RULE (to_stage_switch.hpp, TOPOPT_CONNECTION=support; unset =
  // today's bytes). Held for the whole run: every solve below counts a piece as
  // held only when it reaches a support. In the self-weight mode the solve is
  // also told each voxel's weight, so a loose piece leaves with its own weight;
  // with an external load case nothing is registered, so every load is an applied
  // load and a loose piece that carries one refuses the version (FeaLoadUnheld).
  const ConnectionRuleScope connection_rule(domain, options, material);

  // The reported / analysed build direction is the build-plate normal — "which
  // way is up on the plate", a DIFFERENT question from "which way is down in
  // service" (handoff 2026-08-01-build-direction-separation). Resolved through
  // THE ONE resolver: the job's explicit build direction when it set one, else
  // the documented gravity fallback (unit(-gravity), byte-identical to what this
  // site derived inline before). Never re-derived here.
  const Vec3 build_dir = resolve_build_direction(options);

  // THE ONE BAKE DECISION (handoff 2026-08-01-bake-build-orientation): does this
  // run get to CHOOSE the orientation, and is the export rotated onto it? Read
  // once here, never re-derived per rung, so every rung of one run is governed by
  // the same plan.
  const BuildOrientationBakePlan bake_plan = resolve_bake_plan(options);
  // The scorer is armed when the ranking was ASKED FOR, or when the plan needs a
  // recommendation to act on — it cannot choose an orientation without one. This
  // is the only implicit arming in the codebase, and it is warranted: the
  // alternative is auto-apply silently doing nothing on an ordinary job.
  const bool score_orientations =
      options.build_orientation_report || bake_plan.needs_scorer;

  // THE PRINTED-SET THRESHOLD for this run. Shadows the file-scope M3.5 constant
  // so every "is there material here" test below asks THIS run's question. 0.5 on
  // every classic run — identical to the constant it shadows, so those paths are
  // byte-for-byte unchanged — and, on a MULTISCALE run, a value below the
  // certified band's floor so "printed" means "not void". See pipeline.hpp.
  const double kIso = options.multiscale_lattice
                          ? multiscale_printed_iso(options.multiscale_topology)
                          : 0.5;
  if (!(kIso > 0.0 && kIso < 1.0))
    throw std::invalid_argument("minimize_plastic: printed_iso must be in (0, 1)");

  // Material -> SIMP params (penalty p = 3 per ARCHITECTURE §4).
  SimpParams params = run_simp_params(material, options);

  // --- MULTISCALE LATTICE MATERIAL (task multiscale-lattice-to) ---------------
  // Built ONCE per run, before the ladder, so every rung of one run optimizes
  // against the SAME material curve and the same region. Not armed => `ms_model`
  // stays empty, params.lattice_material stays null, and the SIMP loop below is
  // the classic penalized isotropic one, element-for-element (THE ONE RULE).
  std::unique_ptr<LatticeMaterialModel> ms_model;
  std::vector<char> ms_region;  // owns the storage params.lattice_region points at
  if (options.multiscale_lattice) {
    // REFUSE an untrustworthy topology rather than optimize on a fiction. Only
    // octet's table supports steering a design loop today; the other six stop at
    // rho ~0.5-0.6 and the model spans their upper gap by pure interpolation
    // across a 3.9-5.2x stiffness swing (handoff 2026-07-31-multiscale-lattice-
    // feasibility, G4/G4b). This is a REFUSAL, not a downgrade: silently
    // optimizing against an interpolated stretch is precisely the "steer on a
    // fiction" failure the probe named.
    std::string why;
    if (!lattice_material_model_trustworthy(options.multiscale_topology, &why))
      throw std::invalid_argument(
          "minimize_plastic: multiscale_lattice cannot be armed on this "
          "topology — " + why);
    // The region is indexed on the SOLVED grid (G) — the expanded pair on a
    // design-box run, the caller's grid otherwise. minimize_plastic_solved_grid
    // is the public helper a caller uses to build it against the right one.
    if (!options.multiscale_region.empty() &&
        options.multiscale_region.size() != G.voxel_count())
      throw std::invalid_argument(
          "minimize_plastic: multiscale_region size != solved-grid voxel_count "
          "(build it against minimize_plastic_solved_grid)");
    ms_model.reset(new LatticeMaterialModel(build_lattice_material_model(
        options.multiscale_topology, material.youngs_modulus_mpa,
        material.poisson)));
    params.lattice_material = ms_model.get();
    if (!options.multiscale_region.empty()) {
      ms_region = options.multiscale_region;
      params.lattice_region = &ms_region;
    }
    // else: null region == every design voxel is latticed (a whole-part job).
  }
  // THE CEILING, measured ONCE on the FULLY SOLID part (task item 4's honest
  // companion). A design can only REMOVE material, and removing material only
  // thins members, so a region voxel whose member is already below the
  // cells-per-member floor when every solid voxel is at density 1 can NEVER
  // clear it — no optimizer, multiscale or otherwise, can lattice it. This is
  // therefore a hard upper bound on latticed_voxels for this part at this cell
  // size, and it is what lets a disappointing latticed fraction be told apart
  // from "that fraction was all there ever was".
  FloorOccupancy ms_ceiling;
  if (ms_model != nullptr && options.multiscale_floor_cell_mm > 0.0) {
    std::vector<double> solid_field(G.voxel_count(), 0.0);
    for (std::size_t e = 0; e < solid_field.size(); ++e)
      solid_field[e] = G.tags[e] == VoxelTag::Empty ? 0.0 : 1.0;
    ms_ceiling = measure_floor_occupancy(
        G, solid_field, ms_region, kIso, options.multiscale_floor_cell_mm,
        lattice_cells_per_member_min(options.multiscale_topology),
        /*want_histogram=*/false);
  }

  // The region voxel count, for the receipts (0 with no model; the whole solid
  // set when the model is armed with no explicit region).
  const std::size_t ms_region_voxels =
      ms_model == nullptr
          ? 0
          : (ms_region.empty()
                 ? static_cast<std::size_t>(G.solid_count())
                 : static_cast<std::size_t>(std::count_if(
                       ms_region.begin(), ms_region.end(),
                       [](char c) { return c != 0; })));

  // The effective mask, from THE ONE definition (design_domain_mask,
  // pipeline.hpp) — the base classification plus the "Keep clear" overlay,
  // composed exactly as this site used to compose it inline. It is shared with
  // design_domain_loads above precisely so the mask this run optimises under and
  // the load it solves under cannot describe different material: weighing a
  // voxel this mask has voided is the under-constrained system the M3.1 void
  // gate refuses (task 2026-08-03-selfweight-clearance-void-crash).
  DesignMask mask = design_domain_mask(domain, options);

  // --- ★ LATTICE AS A MATERIAL over the FROZEN region -------------------------
  //     (task 2026-08-13-lattice-as-a-material)
  //
  // Resolved ONCE per run, before the ladder, for the same reason the multiscale
  // block above is: every rung of one run must optimise against the same material
  // curve over the same region, or a rung comparison is comparing two parts.
  //
  // ★ THE VALIDITY MEASUREMENT IS TAKEN ON THE FULLY SOLID PART, and that is the
  // conservative direction rather than a convenience. A design can only REMOVE
  // material and removing material only thins members, so a region's
  // cells-per-member on the solid part is an UPPER BOUND on what any rung of this
  // run can give it. A region that misses the homogenisation floor there misses
  // it everywhere, and refusing on that bound cannot refuse a region a later rung
  // would have rescued. Each rung re-measures on its OWN converged design for the
  // receipt (R5), so the number a user reads is that rung's, not this bound.
  FrozenLatticeReport fl_report;             // copied onto `result` once it exists
  std::vector<char> fl_mask;                 // grid-indexed, 1 = latticed frozen
  std::vector<double> fl_rho;                // its relative density there
  // ★ MODE 2's coupling, held across the WHOLE ladder so beta carries from rung
  // to rung exactly as the density warm start does — restarting it each rung
  // would throw away the field the previous rung paid for.
  std::unique_ptr<LatticeFieldCoupling> fl_coupling;
  std::vector<double> lat_rho_override;      // owns SimpParams::lattice_relative_density
  std::unique_ptr<LatticeMaterialModel> fl_model;
  std::vector<LatticeRegionValidity> fl_validity;
  std::vector<int> fl_refused;
  double fl_freed_mass_voxels = 0.0;
  std::size_t fl_latticed_voxels = 0;
  ResolvedLatticeDensityField fl_field;
  if (options.frozen_lattice) {
    std::string why;
    if (!lattice_material_model_trustworthy(options.frozen_lattice_topology, &why))
      throw std::invalid_argument(
          "minimize_plastic: frozen_lattice cannot be armed on this topology — " +
          why);
    if (options.multiscale_lattice &&
        options.multiscale_topology != options.frozen_lattice_topology)
      throw std::invalid_argument(
          "minimize_plastic: multiscale_lattice and frozen_lattice declare "
          "DIFFERENT topologies. One run optimises against one material curve; "
          "two curves in one compliance would make the objective a function of "
          "which voxel you asked about.");
    if (options.frozen_lattice_region_id.empty())
      throw std::invalid_argument(
          "minimize_plastic: frozen_lattice is armed but no "
          "frozen_lattice_region_id was supplied — there is no region to lattice");
    if (options.frozen_lattice_region_id.size() != G.voxel_count())
      throw std::invalid_argument(
          "minimize_plastic: frozen_lattice_region_id size != solved-grid "
          "voxel_count (build it against minimize_plastic_solved_grid)");
    // ★ PRINTABILITY IS ENTIRELY USER INPUT — REFUSE, NEVER ASSUME. The minimum
    // extrudable strut width comes from the project's print profile, which the
    // user chose and the software may not change. There is no default that is
    // right for two different nozzles, and a strut narrower than one bead does
    // not come out of ANY of them. A run that cannot state the number cannot
    // decide printability, and a lattice whose printability was never decided is
    // not something to emit.
    if (!(options.frozen_lattice_min_extrudable_width_mm > 0.0) ||
        !std::isfinite(options.frozen_lattice_min_extrudable_width_mm))
      throw std::invalid_argument(
          "minimize_plastic: frozen_lattice is armed but "
          "frozen_lattice_min_extrudable_width_mm is not set (it must be finite "
          "and > 0). This is the MINIMUM EXTRUDABLE STRUT WIDTH from the "
          "project's own print profile — the job's "
          "\"min_extrudable_width_mm\" / the app's strut line width. It has no "
          "default: a 0.25 mm nozzle and a 0.8 mm nozzle disagree about the "
          "printability floor by more than 3x, so assuming one would either "
          "refuse a lattice that prints or approve one that comes out as gaps.");

    // The frozen set the LOOP holds — `effective_design_mask`, not the caller's
    // raw mask, for the reason that function's own comment gives: a receipt built
    // from the raw mask under-counts the frozen set by every anchor/load-face
    // voxel the loop pins on its own, and the maintainer's case is exactly a run
    // whose frozen set is dominated by a face-protection collar.
    const DesignMask fl_eff = effective_design_mask(G, mask);
    std::vector<char> frozen_solid(G.voxel_count(), 0);
    for (std::size_t e = 0; e < frozen_solid.size(); ++e)
      frozen_solid[e] = fl_eff[e] == MaskValue::FrozenSolid ? 1 : 0;

    // Cells per member, PER REGION, on the fully solid part (the bound above).
    if (options.frozen_lattice_cell_mm > 0.0) {
      std::vector<double> solid_field(G.voxel_count(), 0.0);
      for (std::size_t e = 0; e < solid_field.size(); ++e)
        solid_field[e] = G.tags[e] == VoxelTag::Empty ? 0.0 : 1.0;
      // The SAME thickness-EDT cap the width-aware gate and the strut-strength
      // regime guard use (analyze.cpp kWidthAwareThicknessCapVoxels = 32), so a
      // region's cells-per-member here and the cells-per-member the certificate
      // reports are the same measurement and cannot disagree about a member being
      // "thicker than we measured".
      constexpr int kFrozenLatticeThicknessCapVoxels = 32;
      const std::vector<double> width = lattice_member_width_mm(
          G, solid_field, kIso, kFrozenLatticeThicknessCapVoxels,
          lattice_cells_per_member_min(options.frozen_lattice_topology) *
              options.frozen_lattice_cell_mm,
          options.frozen_lattice_cell_mm);  // the certificate's (rulings 11-09)
      fl_validity = lattice_region_validity(
          G, options.frozen_lattice_region_id, options.frozen_lattice_regions,
          width, options.frozen_lattice_topology, options.frozen_lattice_cell_mm,
          options.frozen_lattice_min_extrudable_width_mm,
          options.frozen_lattice_max_relative_density);  // D1
      // ★ REFUSE ONLY WHAT NO CELL CAN RESCUE. The cells-per-member floor is a
      // property of the region AND the cell, not of the region alone: a 6.8 mm
      // wall misses 5 cells at a 2 mm cell and clears them at a 1.3 mm one. An
      // earlier cut of this task refused on the RUN'S cell and threw away every
      // region that was perfectly latticeable at a cell derived from its own
      // thickness — which on his part was the region holding 73% of the prize.
      //
      // So a region in cell mode FIT is refused only when
      // `lattice_derive_cell_for_member` says NO (cell, density) pair in the band
      // fits its member at the user's own stated strut width. That is the one
      // case a finer cell cannot fix, and its remedy is a thicker member or a
      // finer nozzle — which the refusal names.
      for (std::size_t q = 0; q < fl_validity.size(); ++q) {
        const LatticeRegionValidity& v = fl_validity[q];
        const bool fits =
            q < options.frozen_lattice_regions.size() &&
                    options.frozen_lattice_regions[q].cell_mode ==
                        LatticeRegionCellMode::Fit
                ? v.fit_feasible
                : v.in_validity_range;
        if (!fits) fl_refused.push_back(v.id);
      }
    }
    // ★ THE SECOND BAR, AND IT BINDS FROM THE OTHER DIRECTION: PRINTABILITY. A
    // density whose strut is thinner than one bead does not come out of the
    // nozzle, whatever the homogenisation floor says. It is REFUSED and never
    // clamped up: clamping would print a heavier lattice than the user asked for
    // and report the lighter one, which is the one failure mode a mass feature
    // must not have. A MODE 2 region takes the same bar as a band NARROWING,
    // because there the density is the optimiser's to choose and the honest move
    // is to give it a printable interval rather than a refusal.
    std::vector<LatticeRegionSpec> fl_specs = options.frozen_lattice_regions;
    if (options.frozen_lattice_cell_mm > 0.0) {
      const double lightest = lattice_min_density_for_strut(
          options.frozen_lattice_topology, options.frozen_lattice_cell_mm,
          options.frozen_lattice_min_extrudable_width_mm,
          options.frozen_lattice_max_relative_density);
      for (LatticeRegionSpec& s : fl_specs) {
        // ★ A FITTED REGION IS NOT JUDGED AT THE RUN'S CELL. Its density floor
        // is the fitted cell's own, and `resolve_lattice_density_field` RAISES a
        // lighter declaration to it and reports the raise. Refusing here would
        // refuse it for failing a test about a cell it is not built at.
        if (s.cell_mode == LatticeRegionCellMode::Fit) continue;
        if (s.mode == LatticeRegionMode::Declared &&
            s.declared_density < kLatticeSolidAt &&
            !lattice_density_printable(
                options.frozen_lattice_topology, s.declared_density,
                options.frozen_lattice_cell_mm,
                options.frozen_lattice_min_extrudable_width_mm)) {
          if (options.frozen_lattice_refuse_below_floor)
            fl_refused.push_back(s.id);
        }
        if (s.mode == LatticeRegionMode::Optimised && lightest > 0.0)
          s.optimised_rho_min = std::max(s.optimised_rho_min, lightest);
      }
    } else if (options.frozen_lattice_refuse_below_floor) {
      // No cell => no way to ask the cells-per-member question => nothing may be
      // approved. Refusing loudly beats latticing a region whose law nobody
      // measured the validity of (§1d).
      throw std::invalid_argument(
          "minimize_plastic: frozen_lattice is armed with no "
          "frozen_lattice_cell_mm, so the cells-per-member validity of the "
          "rho->stiffness law cannot be measured for any region. Set the cell "
          "size, or set frozen_lattice_refuse_below_floor = false to MEASURE an "
          "unvalidated run (which is not certifiable and reports itself as such).");
    }
    if (!options.frozen_lattice_refuse_below_floor) fl_refused.clear();

    LatticeBetaField beta_field;
    const bool have_beta = !options.frozen_lattice_beta.empty();
    if (have_beta) {
      LatticeBetaKnots k = options.frozen_lattice_beta_knots;
      if (!(k.dx > 0.0 && k.dy > 0.0 && k.dz > 0.0))
        k = lattice_beta_knots_for_grid(G, 0.0, 0.0, 0.0);
      beta_field.lattice = plsm_make_lattice(G.nx, G.ny, G.nz, k.dx, k.dy, k.dz,
                                             options.frozen_lattice_beta_support);
      if (options.frozen_lattice_beta_basis == "wendland")
        beta_field.basis = PlsmBasisKind::Wendland;
      else if (options.frozen_lattice_beta_basis == "gaussian")
        beta_field.basis = PlsmBasisKind::Gaussian;
      else
        throw std::invalid_argument(
            "minimize_plastic: frozen_lattice_beta_basis must be \"gaussian\" "
            "or \"wendland\", got \"" + options.frozen_lattice_beta_basis + "\"");
      beta_field.support = options.frozen_lattice_beta_support;
      beta_field.steepness = options.frozen_lattice_beta_steepness;
      beta_field.beta = options.frozen_lattice_beta;
    }

    fl_field = resolve_lattice_density_field(
        G, options.frozen_lattice_region_id, fl_specs,
        options.frozen_lattice_topology, have_beta ? &beta_field : nullptr,
        &frozen_solid, fl_refused,
        fl_validity.empty() ? nullptr : &fl_validity);
    fl_mask = fl_field.mask;
    fl_rho = fl_field.rho;
    fl_latticed_voxels = fl_field.latticed_voxels;
    fl_freed_mass_voxels = fl_field.freed_mass_voxels;

    // ★ MODE 2 (task 2026-08-13 §3, and the maintainer's §0.5 ruling). Built
    // ONLY when a surviving region is actually Optimised: a run whose regions
    // are all Declared is Mode 1 and must take no new branch at all.
    //
    // ★ THE CONVENTION IS `growth_ladder`, WHICH IS THE `minimize_plastic`
    // CHECKBOX — cli/loadcase.cpp sets `growth = !lc.minimize_plastic`. It is
    // read here rather than given an option of its own, because that checkbox
    // ALREADY is the question "am I chasing lightness or performance?" and a
    // second control deciding the same thing is exactly the duplication that
    // produced the probe/ladder volume mismatch.
    //
    //   minimize_plastic ON  -> reduction ladder -> shares_budget FALSE -> BANKED
    //   minimize_plastic OFF -> growth ladder    -> shares_budget TRUE  -> SPENT
    //
    // The allowance is the SEED field's own occupied mass (passed as 0.0, which
    // the coupling resolves to exactly that): under BANKED the region holds the
    // mass Mode 1 would have printed and Mode 2 only redistributes it.
    if (have_beta && !fl_field.empty()) {
      bool any_optimised = false;
      for (const LatticeRegionSpec& s2 : fl_specs)
        if (s2.mode == LatticeRegionMode::Optimised &&
            std::find(fl_refused.begin(), fl_refused.end(), s2.id) ==
                fl_refused.end())
          any_optimised = true;
      if (any_optimised)
        fl_coupling = std::make_unique<LatticeFieldCoupling>(
            G, options.frozen_lattice_region_id, fl_specs,
            options.frozen_lattice_topology, beta_field, frozen_solid,
            fl_refused, fl_validity, /*allowance_voxels=*/0.0,
            /*shares_budget=*/growth_ladder, kLatticeBetaBox,
            fea_matfree_thread_count());
    }

    // ★ C0 (bar R1): a field that lattices NOTHING — every region solid, or every
    // declared density 1.0, or every region refused — arms not one branch below.
    // The run is byte-identical to one that never set `frozen_lattice`.
    if (fl_latticed_voxels > 0) {
      if (ms_model == nullptr) {
        ms_model.reset(new LatticeMaterialModel(build_lattice_material_model(
            options.frozen_lattice_topology, material.youngs_modulus_mpa,
            material.poisson)));
        params.lattice_material = ms_model.get();
      }
      // The lattice REGION the material law applies over is the union: whatever
      // multiscale already selected, plus the latticed frozen voxels. A null
      // multiscale region meant "every design voxel", and that already covers
      // these, so it stays null.
      const bool region_is_everything =
          options.multiscale_lattice && options.multiscale_region.empty();
      if (!region_is_everything) {
        if (ms_region.empty()) ms_region.assign(G.voxel_count(), 0);
        for (std::size_t e = 0; e < fl_mask.size(); ++e)
          if (fl_mask[e]) ms_region[e] = 1;
        params.lattice_region = &ms_region;
      }
      // WHERE THE LAW READS ITS RELATIVE DENSITY. -1 means "the voxel's own
      // design density" — the multiscale case, unchanged — and a frozen latticed
      // voxel overrides it with the declared/derived rho, because ITS design
      // density is the envelope occupancy (1.0) and not a relative density.
      lat_rho_override.assign(G.voxel_count(), -1.0);
      for (std::size_t e = 0; e < fl_mask.size(); ++e)
        if (fl_mask[e]) lat_rho_override[e] = fl_rho[e];
      params.lattice_relative_density = &lat_rho_override;
    }

    // The receipt. Filled whether or not anything was latticed — a run that
    // declared a field and latticed NOTHING because every region was refused is
    // exactly the run whose receipt has to say so, region by region.
    FrozenLatticeReport& flr = fl_report;
    flr.armed = true;
    flr.topology = lattice_topology_name(options.frozen_lattice_topology);
    flr.cell_mm = options.frozen_lattice_cell_mm;
    flr.min_extrudable_width_mm = options.frozen_lattice_min_extrudable_width_mm;
    flr.refuse_below_floor = options.frozen_lattice_refuse_below_floor;
    flr.gate_on_strut_strength =
        fl_latticed_voxels > 0 && options.frozen_lattice_gate_on_strut_strength;
    flr.freed_mass_return =
        fl_freed_mass_voxels > 0.0 ? options.frozen_lattice_freed_mass_return : 0.0;
    for (char c : frozen_solid)
      if (c) ++flr.frozen_solid_voxels;
    flr.latticed_voxels = fl_latticed_voxels;
    flr.freed_mass_voxels = fl_freed_mass_voxels;
    for (std::size_t q = 0; q < fl_specs.size(); ++q) {
      const LatticeRegionSpec& spec = fl_specs[q];
      FrozenLatticeReport::Region r;
      r.id = spec.id;
      r.name = spec.name;
      r.mode = lattice_region_mode_name(spec.mode);
      r.declared_density = spec.declared_density;
      r.latticed = q < fl_field.region_latticed_voxels.size()
                       ? fl_field.region_latticed_voxels[q]
                       : 0;
      r.mean_rho =
          q < fl_field.region_mean_rho.size() ? fl_field.region_mean_rho[q] : 0.0;
      r.freed_mass_voxels = q < fl_field.region_freed_mass_voxels.size()
                                ? fl_field.region_freed_mass_voxels[q]
                                : 0.0;
      for (const LatticeRegionValidity& v : fl_validity) {
        if (v.id != spec.id) continue;
        r.voxels = v.voxels;
        r.member_width_median_mm = v.member_width_median_mm;
        r.cells_per_member_median = v.cells_per_member_median;
        r.cells_per_member_p10 = v.cells_per_member_p10;
        r.floor_certifiable = v.floor_certifiable;
        r.floor_buildable = v.floor_buildable;
        r.fraction_above_floor = v.fraction_above_floor;
        r.in_validity_range = v.in_validity_range;
        r.buildable_not_certifiable = v.buildable_not_certifiable;
        r.refusal = v.refusal;
        break;
      }
      r.cell_mode = lattice_region_cell_mode_name(spec.cell_mode);
      r.cell_used_mm = q < fl_field.region_cell_mm.size() &&
                               fl_field.region_cell_mm[q] > 0.0
                           ? fl_field.region_cell_mm[q]
                           : options.frozen_lattice_cell_mm;
      r.density_raised_to_print =
          q < fl_field.region_density_raised.size() &&
          fl_field.region_density_raised[q] != 0;
      for (const LatticeRegionValidity& v : fl_validity) {
        if (v.id != spec.id) continue;
        r.fit_feasible = v.fit_feasible;
        r.fit_cell_mm = v.fit_cell_mm;
        r.fit_min_density = v.fit_min_density;
        break;
      }
      r.refused =
          std::find(fl_refused.begin(), fl_refused.end(), spec.id) != fl_refused.end();
      flr.regions.push_back(std::move(r));
    }
  }


  // Handoff 080 (Option 2 — "whole-domain optimize"): on a design-box run that does
  // NOT freeze the imported part, the part is an Active design region the optimizer
  // may remove. Two quantities must then be normalised to the PART rather than to
  // the Active envelope, so the run reduces plastic against the part and the app's
  // savings/baseline are the honest part reference:
  //   (1) each ladder rung's volume-fraction TARGET — simp's volume constraint is
  //       `vf * n_active` over the Active envelope (part interior + add-region),
  //       which for a loose box permits far MORE material than the part; rescale it
  //       to `vf * part_solid` so rung `vf` means "keep vf of the part's worth of
  //       material" (see the near-solid diagnosis, handoff 080);
  //   (2) the reported ACHIEVED fraction — set below to printed_voxels / part_solid
  //       so `savings = 1 - achieved` and the implied baseline (mass / achieved)
  //       resolve to the part's mass, not the filled expanded domain.
  // `active_effective` mirrors what effective_mask (simp) actually optimises: Active
  // voxels minus the Empty/Load/Fixture voxels it reclassifies out of the budget.
  // Gated on the box path only, so the no-box run is byte-identical.
  const bool part_relative = expanded && !options.freeze_imported_part &&
                             !options.volume_basis_domain;  // item 50
  const double part_solid = static_cast<double>(grid.solid_count());

  // ── GROWTH NEEDS SOMEWHERE TO GO (task 2026-08-03-growth-ladder, rule (iii)) ──
  // `part_relative` is precisely the condition under which a rung's target is
  // "vf x the PART's worth of material" over an Active envelope that extends
  // BEYOND the part — i.e. the only condition under which asking for vf > 1 can
  // be answered with real added material. Without it the rung target degenerates
  // to simp's own `vf x n_active` over the part alone, which cannot exceed the
  // part: the run would print AT MOST the part, report a growth request it never
  // honoured, and present redistribution as growth. Refuse instead, naming which
  // of the two conditions is missing.
  if (growth_ladder && !part_relative)
    throw std::invalid_argument(
        std::string(
            "minimize_plastic: the volume_fraction_ladder asks to GROW material "
            "(rungs above 1.0), but this run has no design volume to grow "
            "into — ") +
        (!expanded
             ? "no design box is set, so the optimizer's domain is the imported "
               "part itself and it can only REDISTRIBUTE that material. Draw a "
               "design box (or let the front-end derive one) so the growth has "
               "somewhere to go."
             : "freeze_imported_part is set, so the part is pinned solid and "
               "the ladder target is not part-relative. A growth run must leave "
               "the part as a design region (whole-domain optimize).") +
        " Refusing to redistribute and call it growth.");
  double active_effective = 0.0;   // voxels simp's volume constraint moves
  double frozen_effective = 0.0;   // voxels effective_mask pins solid (always printed)
  // CORE LIST item 40 — the same frozen set COUNTED BY SOURCE, for the receipt of a
  // rung whose ask falls under it: the Load/Fixture skin, and the mask's other
  // FrozenSolid voxels (which options.frozen_mask_sources attributes). Plain counts,
  // never read by the optimizer.
  long long frozen_bc_voxels = 0;
  long long frozen_mask_voxels = 0;
  if (part_relative) {
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t idx = G.index(i, j, k);
          const VoxelTag t = G.tag(i, j, k);
          // effective_mask (simp) pins these FrozenSolid: always printed, never
          // move, so they spend part of the part budget. TWO sources: the M1.6
          // Load/Fixture BC tags, AND (handoff 082) any voxel the merged anchor pad
          // marked FrozenSolid — the re-frozen boss behind the BC skin. Counting the
          // pad here keeps each rung's TOTAL printed material at `vf * part_solid`
          // (the target below is `vf*part_solid - frozen_effective`, so the active
          // budget shrinks by exactly the pad); omitting it would silently overshoot
          // the part budget by the pad size. No pad => no FrozenSolid on this path,
          // so this is byte-identical to the pre-082 whole-domain run.
          if (t == VoxelTag::Load || t == VoxelTag::Fixture ||
              mask[idx] == MaskValue::FrozenSolid) {
            // ★ AND HERE IS THE FOURTH ROW OF THE DEFECT TABLE (task
            // 2026-08-13-lattice-as-a-material): a frozen voxel spends its
            // ENVELOPE against the part budget only if it is SOLID. Declared as a
            // lattice at relative density rho it spends rho, because that is the
            // material it is made of. `fl_rho` is empty on every run that has not
            // declared a field, so this is `+= 1.0` bit-for-bit everywhere else.
            frozen_effective +=
                (!fl_mask.empty() && fl_mask[idx]) ? fl_rho[idx] : 1.0;
            if (t == VoxelTag::Load || t == VoxelTag::Fixture) ++frozen_bc_voxels;
            else ++frozen_mask_voxels;
            continue;
          }
          if (mask[idx] != MaskValue::Active) continue;  // FrozenVoid
          if (t == VoxelTag::Empty) continue;  // effective_mask -> FrozenVoid
          active_effective += 1.0;
        }
  }

  // Part size for the settings size class: the largest grid bounding-box edge.
  const double part_dim_mm =
      std::max({static_cast<double>(G.nx), static_cast<double>(G.ny),
                static_cast<double>(G.nz)}) *
      G.spacing;

  // The acceptance-gate knockdown posture (handoff 2026-07-26-width-aware-knockdown),
  // resolved once and shared by every rung's certification. THE ONE builder
  // (knockdown_spec_for) — the SAME one the CLI re-analysis and the on-device bridge
  // use, so all three gate identically. The scalar seed is infill_margin_knockdown of
  // the job infill (1.0 for solid/unset, so byte-identical to pre-M7.infill);
  // width_aware defaults false → the pure scalar `worst_case * infill_knockdown` path.
  // When armed, the gate credits the slicer's solid wall loops per member.
  const KnockdownSpec knockdown = knockdown_spec_for(options);

  MinimizePlasticResult result;
  // The lattice density field's receipt, resolved before this struct existed
  // (it has to be built before the volume budget reads it). Moved on here so the
  // caller reads it off the run and not off a second object.
  result.frozen_lattice = std::move(fl_report);
  result.report.material = material_name;
  result.growth_ladder = growth_ladder;  // task 2026-08-03-growth-ladder
  // Record the grid every evaluated variant's fields are indexed to — the
  // expanded domain grid under a design box, else the caller's grid. This IS the
  // grid solved on (G), not a re-derivation, so a caller reporting grid metadata
  // from it samples the von-Mises/displacement fields at the correct voxels. It
  // equals minimize_plastic_solved_grid(grid, options) voxel-for-voxel.
  result.solved_grid = G;
  // The fine grid's DOF count, by the ONE definition documented on
  // MinimizePlasticResult::warm_start_coarse_dof_touches. Recorded always (not
  // only when the cascade is armed) so the denominator of any DOF-weighted
  // comparison is in the run record either way.
  result.solved_grid_dofs = grid_nodal_dofs(G);

  // Reserve result.evaluated to the ladder length (its known maximum: at most one
  // entry per rung, and the walk stops early on the first rejected/cancelled rung)
  // so it NEVER reallocates while the ladder runs. The progressive-results stream
  // (options.on_variant, below) hands its callback a reference to a variant that
  // lives inside result.evaluated; a mid-run reallocation would free the block
  // that reference points into (ASan heap-buffer-overflow, read-after-realloc —
  // the empty keyframeMeshes / displacementField symptoms). Reserving up front
  // removes the reallocation entirely; the per-push assert guards the invariant.
  result.evaluated.reserve(ladder.size());

  // Rung-vf helper (handoff 110): the SAME "fraction of Active envelope" the loop
  // below computes for a rung, so the Part B coarse pre-solve targets rung 0 at the
  // identical effective fraction. Off the box path this is exactly `vf`.
  auto effective_vf = [&](double vf) {
    if (part_relative && active_effective > 0.0) {
      const double active_target = vf * part_solid - frozen_effective;
      return std::min(1.0,
                      std::max(params.density_min, active_target / active_effective));
    }
    return vf;
  };

  // ── THE HEADLINE OF A GROWTH RUN (task 2026-08-03-growth-ladder) ───────────
  // "How much plastic did you add, and where." Measured ONLY on a growth ladder,
  // so every reduction run — and every run predating this task — leaves
  // `report.added_material.evaluated` false, the block is omitted from
  // report.json, and those documents keep their exact bytes (THE ONE RULE).
  //
  // The inside/outside split is taken against original_part_voxels — THE ONE
  // definition of "this voxel was in the imported part", the same one PR 285's
  // design-box lattice receipt uses — so a solid growth run and a latticed one
  // cannot disagree about what counts as added.
  const std::vector<char> in_part =
      growth_ladder ? original_part_voxels(grid, domain) : std::vector<char>();
  // CORE LIST item 47 — the part AS DRAWN, as bodies, once per run: which anchors
  // it joins to a load. A rung that leaves one of those anchors on a body holding
  // no load has let it go (lost_anchored_pieces).
  const PrintedBodies as_drawn_bodies = [&] {
    const std::vector<char> drawn = original_part_voxels(grid, domain);
    std::vector<double> drawn_density(drawn.size(), 0.0);
    for (std::size_t idx = 0; idx < drawn.size(); ++idx)
      if (drawn[idx]) drawn_density[idx] = 1.0;
    return printed_bodies(G, drawn_density, kIso);
  }();
  // Release 29 (C, D, E): the solve grid's voxels inside the job's keep regions, once
  // per run (empty, and nothing below reads it, when the job has none).
  const std::vector<char> keep_mask =
      options.keep_regions.empty()
          ? std::vector<char>()
          : keep_voxel_mask(G, options.keep_regions, original_part_voxels(grid, domain));
  const double voxel_mm3 = G.voxel_volume();
  const double part_mm3 = part_solid * voxel_mm3;
  auto measure_added_material = [&](const std::vector<double>& rho_field,
                                    VariantReport& vr, bool saturated) {
    if (!growth_ladder) return;
    AddedMaterialReport& a = vr.added_material;
    a.evaluated = true;
    a.part_solid_voxels = static_cast<long long>(part_solid);
    for (std::size_t idx = 0; idx < in_part.size(); ++idx) {
      if (rho_field[idx] <= kIso) continue;
      ++a.printed_voxels;
      if (in_part[idx]) ++a.inside_part; else ++a.outside_part;
    }
    a.outside_fraction =
        a.printed_voxels > 0
            ? static_cast<double>(a.outside_part) /
                  static_cast<double>(a.printed_voxels)
            : 0.0;
    a.outside_volume_mm3 = static_cast<double>(a.outside_part) * voxel_mm3;
    a.net_added_volume_mm3 =
        static_cast<double>(a.printed_voxels) * voxel_mm3 - part_mm3;
    // Mass on the SAME voxel basis the reported mass_grams uses (density x volume
    // / 1000), so "added mass" and "printed mass" are two views of one count.
    a.outside_mass_grams =
        material.density_g_cm3 * a.outside_volume_mm3 / 1000.0;
    a.net_added_mass_grams =
        material.density_g_cm3 * a.net_added_volume_mm3 / 1000.0;
    vr.growth_target_saturated = saturated;
  };
  // The report fraction, on the scale the run is actually being read on. A
  // reduction line is capped at 1 exactly as before; a GROWTH line is not, because
  // a growth rung that prints 1.3x the part must SAY 1.3, not 1.0 (the cap would
  // silently erase the very quantity the run exists to report). Only the
  // never-analysed branches (infeasible / non-convergent) route through here — the
  // fully analysed line has carried an uncapped printed_fraction since handoff 104.
  auto report_fraction = [&](double f) {
    return growth_ladder ? f : std::min(1.0, f);
  };

  // --- Handoff 110 (Part B): coarse-to-fine cascade ------------------------
  // The fine-grid warm-start seed handed to the NEXT rung's simp_optimize
  // (SimpOptions::initial_design). EMPTY => that rung starts uniform. With
  // warm_start_coarse we fill it now from a res/2 pre-solve so RUNG 0 starts warm;
  // with warm_start_inherit each rung then re-seeds it from its own converged
  // density (below). With BOTH features off it stays empty for the whole ladder and
  // every simp_optimize call takes the uniform-start path — byte-for-byte identical
  // to the pre-110 driver (THE ONE RULE). The coarse solve is an ORDINARY
  // simp_optimize on the coarsened effective problem (grid/BCs/loads/mask), with its
  // own guard rails; its cost is reported in result.warm_start_coarse_iterations so
  // no speedup claim can hide it. Peak memory is unchanged: the coarse transient is
  // smaller but the fine rungs still each pay the full iteration-0 build (091).
  std::vector<double> warm_seed;
  // CORE LIST item 50 — a repair starts from the version it repairs.
  if (!options.warm_start_coarse && options.initial_design.size() == G.voxel_count())
    warm_seed = options.initial_design;
  if (options.warm_start_coarse) {
    // The pre-solve's own wall, charged as a separate line (AC3 of handoff
    // 2026-08-02-warm-start-coarse-experiment). The span covers EVERYTHING the
    // cascade costs — coarsening the effective problem, the res/2 solve, and the
    // prolongation — so no part of the price can hide outside it. Same steady
    // clock as the per-iteration phase instrument (handoff 2026-08-02-iteration-
    // phase-timing), so the two numbers are comparable without conversion.
    const double warm_t0 = steady_clock_ms();
    const long long warm_mv0 = fea_matvec_count();
    const VoxelGrid Gc = coarsen_grid(G);
    const std::vector<DirichletBC> Bc = coarsen_bcs(G, Gc, B);
    const DesignMask mask_c = coarsen_mask(G, Gc, mask);
    // Self-weight through THE ONE masked derivation, on the COARSE pair — the
    // pre-solve has the same exposure the fine load did, one level up.
    // coarsen_grid tags a coarse cell solid if ANY child is solid, while
    // coarsen_mask votes it FrozenVoid when every solid child is FrozenVoid, so
    // a clearance-voided region produces coarse cells that are tag-solid and
    // mask-void — exactly the mismatch that refuses the run (task 2026-08-03-
    // selfweight-clearance-void-crash). A keep-out box never reached this
    // because its voxels are tagged Empty and coarsen_mask skips non-solid
    // children, which is also why this is byte-identical with no clearance
    // declared.
    const std::vector<NodalLoad> loads_c =
        !options.external_loads.empty()
            ? restrict_loads(G, Gc, loads)
            : masked_self_weight_loads(Gc, mask_c, material.density_g_cm3,
                                       options.gravity,
                                       options.gravity_direction);

    SimpOptions opt_c = options.simp;
    opt_c.scenarios.clear();  // the coarse seed solves the first load case alone
    opt_c.updater = options.updater;
    opt_c.volume_fraction = effective_vf(ladder[0]);
    if (options.min_feature_mm > 0.0)
      opt_c.filter_radius =
          physical_filter_radius(options.min_feature_mm, Gc.spacing);
    opt_c.cancel = options.cancel;   // a cancel during the pre-solve aborts it
    opt_c.progress = nullptr;        // the pre-solve is not a reported rung
    opt_c.keyframe = nullptr;
    opt_c.keyframe_stride = 0;
    opt_c.observe = nullptr;         // handoff 114: not a reported rung, not observed
    opt_c.density_observer = nullptr;
    opt_c.initial_design.clear();    // the coarse solve itself starts uniform

    const SimpOptimizeResult coarse =
        simp_optimize(Gc, params, Bc, loads_c, opt_c, mask_c);
    result.warm_start_coarse_iterations = coarse.iterations;
    // Upsample the converged coarse density to the fine grid to seed rung 0. A
    // cancelled pre-solve leaves the seed empty (rung 0 then starts uniform and the
    // ladder's own cancel poll stops it immediately).
    if (!coarse.cancelled)
      warm_seed = prolong_density(Gc, G, coarse.physical_density);
    result.warm_start_coarse_ms = steady_clock_ms() - warm_t0;
    result.warm_start_coarse_matvecs = fea_matvec_count() - warm_mv0;
    // DOF-WEIGHT the pre-solve's applies at the COARSE grid's DOF count — the
    // unit that is valid ACROSS the two resolutions. Every apply counted in the
    // span above ran on Gc.
    result.warm_start_coarse_grid_dofs = grid_nodal_dofs(Gc);
    result.warm_start_coarse_dof_touches =
        result.warm_start_coarse_matvecs * result.warm_start_coarse_grid_dofs;
  }

  // --- Multigrid-usage tally (loud-fallback honesty) -----------------------
  // Aggregate whether the linear solves actually engaged the geometric-multigrid
  // accelerator across ALL optimize iterations of the run, so a caller can report
  // a silent Jacobi-CG fallback (run_info.json cg_multigrid + the CLI warning).
  // A single solve is NOT representative: the first iterations of a rung start
  // from a near-uniform density on which MG can stagnate past its budget and fall
  // back, even when the grid coarsens fine and the steady-state iterations run MG.
  // So `used_multigrid` is reported only when MG carried the MAJORITY of solves —
  // that cleanly separates the coarsenability BUG (MG never engages, all fall
  // back) from benign early-iteration stagnation. Tallied via the always-present
  // observe hook below; the reported grid coarsenability is grid-determined, so
  // these counts are stable run-to-run.
  std::size_t mg_solve_count = 0;
  std::size_t total_solve_count = 0;
  int observed_mg_levels = 0;
  // Handoff 128 — did ANY solve build a hierarchy? Splits a fallback into
  // stagnation (built but never carried) vs build-rejection (never coarsenable)
  // for run_info.json mg_mode. Tallied by the same always-present observe hook.
  bool mg_hierarchy_ever_built = false;

  // --- Handoff 123: conditional MMA-projection gate ------------------------
  // The gate is ARMED only on the MMA grayscale path with a positive threshold.
  // With updater == OC projection is the OC `projection` schedule (not this), and
  // with simp.mma_projection already true every rung projects unconditionally
  // (the always-on path), so in both cases the gate is inert and the run is
  // byte-identical to what it would be without this field. Loop-invariant, so
  // computed once. When disarmed the per-rung result vectors below stay EMPTY.
  // SEMDOT (task 2026-08-08-semdot-does-it-come-out-smoother) DISARMS it too, and
  // this is the seam that would otherwise kill the run rather than change it:
  // simp_optimize REFUSES semdot together with a Heaviside projection (the level
  // set is the sharpening mechanism; a β-continuation on top of it is two
  // sharpeners fighting, and β is exactly the control parameter SEMDOT claims not
  // to need), so a fired conditional gate would throw mid-rung. Disarming it here
  // means the SEMDOT ladder walks the same rungs, ends them by the same plateau
  // test, and simply never enters the polish phase. Recorded in run_info via
  // `conditional_projection_fired` staying empty, exactly as any other disarmed
  // run reports it.
  const bool conditional_projection_armed =
      conditional_mma_projection_armed(options);

  // --- Handoff 2026-07-25-draft-quality: the draft posture, resolved once ---
  // ARMED only when draft_quality is set AND the loose endpoint is genuinely looser
  // than the tight certification tolerance — a loose <= tight value would be a knob
  // that silently does nothing, the failure mode this codebase keeps re-learning
  // (125 §0), so it is treated as OFF (byte-identical). `kCertTol` is the tight
  // certification tolerance the whole run must never soften below (B2), captured
  // once so every assert reads the same number. `kDraftTightBand` is the derived-k
  // band: a trajectory tolerance at/below it counts as "tight" (within one decade of
  // the certification floor) for the tail measurement.
  const double kCertTol = options.simp.cg_tolerance;
  // ★ AND THE PARAMETRIC PATH DISARMS THE DRAFT POSTURE TOO, for the same reason
  // it disarms the projection gate: the escalation re-runs `simp_optimize` from
  // the rung's own warm-start seed, which on this path would replace the
  // parametric design with a voxel one. It is not a loss of the feature —
  // `PlsmOptions::cg_tolerance_loose` IS the loose trajectory tolerance on this
  // path, and `plsm_optimize` ends every rung with its own TIGHT final solve on
  // the shipped field, which is the guarantee the draft escalation exists to
  // recover. Nothing is silently ignored: the draft_rung_* vectors stay empty,
  // exactly as on any un-armed run.
  const bool draft_armed = options.plsm.mode != PlsmMode::Parametric &&
                           options.draft_quality &&
                           options.draft_loose_tol > kCertTol;
  const double kDraftTightBand = kCertTol * 10.0;
  // Record one draft-outcome entry per EVALUATED rung, so the three vectors stay
  // aligned with `evaluated` / `rung_infeasible` across every terminal branch
  // (normal / infeasible / cancelled). No-op when draft is disarmed, so the vectors
  // stay empty on a non-draft run. A cancelled/infeasible rung records the sentinel
  // (k 0, gap -1 = not measured, not escalated).
  auto record_draft_rung = [&](int k, double gap, int escalated,
                               double probe_flip, long long probe_cg,
                               double probe_tightmove) {
    if (!draft_armed) return;
    result.draft_rung_tail_k.push_back(k);
    result.draft_rung_c_gap.push_back(gap);
    result.draft_rung_escalated.push_back(static_cast<char>(escalated));
    result.draft_rung_probe_flip.push_back(probe_flip);
    result.draft_rung_probe_cg.push_back(probe_cg);
    result.draft_rung_probe_tightmove.push_back(probe_tightmove);
  };
  // Handoff 2026-07-27-nonconvergence-rejection — record one non-convergence entry
  // per EVALUATED rung, so the three vectors stay aligned with `evaluated` /
  // `rung_infeasible` across EVERY terminal branch (normal / cancelled / infeasible /
  // non-convergent). Always filled (like rung_infeasible): all-zeros is the positive
  // statement "every rung's solves converged". Called exactly once per loop iteration,
  // beside the matching result.rung_infeasible.push_back.
  auto record_rung_convergence = [&](bool non_convergent, int iteration,
                                     double residual, double tolerance = 0.0) {
    // The tolerance the failed solve ran at (0 = not recorded: the reader falls
    // back to the configured one). Aligned with the three vectors below.
    result.rung_non_convergent_tolerance.push_back(tolerance);
    result.rung_non_convergent.push_back(non_convergent ? 1 : 0);
    result.rung_non_convergent_iteration.push_back(iteration);
    result.rung_non_convergent_residual.push_back(residual);
    // Task 2026-08-03-preflight-feasibility-and-divergence — the two DIVERGENCE
    // guards' per-rung slots are pushed HERE, in the one lambda every terminal
    // branch already calls exactly once, so they cannot fall out of alignment
    // with `evaluated`. A branch that actually trips a guard then overwrites the
    // entry it just pushed (record_rung_guards below).
    result.rung_diverged.push_back(0);
    result.rung_diverged_iteration.push_back(0);
    result.rung_diverged_c_ratio.push_back(0.0);
    result.rung_diverged_cg_ratio.push_back(0.0);
    result.rung_diverged_wall_ratio.push_back(0.0);
    result.rung_time_budget.push_back(0);
    result.rung_time_budget_iteration.push_back(0);
    result.rung_time_budget_ms.push_back(0.0);
    result.rung_time_budget_elapsed_ms.push_back(0.0);
    result.rung_time_budget_baseline_ms.push_back(0.0);
    result.rung_time_budget_phase.push_back(std::string());
    result.rung_time_budget_phase_ms.push_back(0.0);
  };
  auto record_rung_guards = [&](const SimpOptimizeResult& o) {
    if (result.rung_diverged.empty()) return;
    result.rung_diverged.back() = o.diverged ? 1 : 0;
    result.rung_diverged_iteration.back() = o.diverged_iteration;
    result.rung_diverged_c_ratio.back() = o.diverged_compliance_ratio;
    result.rung_diverged_cg_ratio.back() = o.diverged_cg_ratio;
    result.rung_diverged_wall_ratio.back() = o.diverged_wall_ratio;
    result.rung_time_budget.back() = o.time_budget_exceeded ? 1 : 0;
    result.rung_time_budget_iteration.back() = o.time_budget_iteration;
    result.rung_time_budget_ms.back() = o.time_budget_ms;
    result.rung_time_budget_elapsed_ms.back() = o.time_budget_elapsed_ms;
    result.rung_time_budget_baseline_ms.back() = o.time_budget_baseline_ms;
    result.rung_time_budget_phase.back() = o.time_budget_phase;
    result.rung_time_budget_phase_ms.back() = o.time_budget_phase_ms;
  };
  // Phase 2 design-space trigger: ARMED only when draft is armed AND the maintainer
  // opted in (draft_use_design_trigger). The threshold draft_escalation_design_flip
  // (default 0 = the measured negative-control floor) is then how much classification
  // disagreement is tolerated before escalating. When disarmed the Phase-1 compliance-
  // gap decision runs and no probe is taken (byte-identical to pre-phase2).
  const bool draft_design_trigger_armed =
      draft_armed && options.draft_use_design_trigger;

  // MULTISCALE: the current rung's per-iteration floor samples, accumulated by
  // the density observer and moved onto the variant at rung end. Declared out
  // here (not per rung) so the observer lambda can capture it by reference;
  // cleared at the head of every rung. Empty unless the floor stride is armed.
  std::vector<MinimizePlasticVariant::MultiscaleReport::FloorSample>
      rung_floor_history;
  // The current rung's certification posture (multiscale only; null otherwise, so
  // every classic rung passes the same nullptr it always did). Rebuilt per rung
  // from that rung's own projected design.
  std::unique_ptr<LatticePosture> ms_posture;

  // --- Walk the ladder -----------------------------------------------------
  for (std::size_t rung = 0; rung < ladder.size(); ++rung) {
    const double vf = ladder[rung];
    // Handoff 133 — recycle-space lifetime (see MinimizePlasticOptions). A rung
    // boundary steps the volume target and jumps the design, so by default the
    // basis harvested from the previous rung is dropped here rather than applied
    // to a system it no longer describes. Inert when recycling is off.
    if (options.krylov_recycle_reset_per_rung) fea_reset_krylov_recycle_space();
    SimpOptions opt = options.simp;
    opt.scenarios = run_scenarios;  // LOAD SCENARIOS (empty when none)
    // ★ THE FREED MASS, INTO THE BUDGET (task 2026-08-13-lattice-as-a-material).
    // Both stay 0.0 unless a lattice density field actually latticed something,
    // and `vf_target` inside simp_optimize is then `volume_fraction` bit-for-bit.
    // See SimpOptions::freed_mass_return for what the two ends of the knob mean
    // and why the assignment table and the buttressing measurement need opposite
    // ends of it.
    opt.freed_mass_voxels = fl_freed_mass_voxels;
    opt.freed_mass_return =
        fl_freed_mass_voxels > 0.0 ? options.frozen_lattice_freed_mass_return : 0.0;
    // ★ MODE 2. Null on every Mode 1 run, so the loop takes no new branch there.
    //
    // ★ AND UNDER MODE 2 THE FREED-MASS KNOB IS SUPPRESSED, not merely ignored.
    // `freed_mass_return` splits a CONSTANT saving between the two blocks; under
    // Mode 2 that split is what MMA solves, and the lattice's mass is on the
    // constraint's left-hand side instead of folded into the target. Leaving the
    // knob live would fold the same mass in twice — the double-count this whole
    // convention exists to avoid — and it would do so silently.
    opt.lattice_coupling = fl_coupling.get();
    if (fl_coupling) {
      opt.freed_mass_return = 0.0;
      opt.freed_mass_voxels = 0.0;
    }
    // Handoff 123 — when the conditional gate fires, this rung runs in TWO
    // phases (grayscale MMA, then β-projection seeded from it) as two
    // simp_optimize calls. The projection phase's own iteration counter restarts
    // at 1, so this base offsets its forwarded progress/observe/snapshot iteration
    // numbers by the grayscale phase's iteration count, keeping `iter` MONOTONE
    // within the rung across both phases. 0 for the (single-phase) grayscale phase
    // and for every non-firing rung; captured by reference by the hooks below and
    // raised to the grayscale iteration count just before the projection phase.
    std::size_t rung_iter_base = 0;
    // Whole-domain optimize (handoff 080): rescale the rung's fraction from
    // "fraction of the Active envelope" to "fraction of the part" so a loose box
    // does not let the optimizer keep MORE material than the part. Target total
    // printed material is `vf * part_solid` voxels; `frozen_effective` of those are
    // spent on the always-printed Load/Fixture skin, so the Active budget targets
    // the remainder, and dividing by the Active count gives the simp fraction that
    // lands the TOTAL at `vf * part_solid`. Clamped to (0, 1]. Off the box path this
    // is exactly `vf` (byte-identical).
    opt.volume_fraction = vf;
    // Task 2026-08-03-growth-ladder — the box could not hold this rung's ask. The
    // `min(1.0, ...)` below is a CLAMP, and on a reduction ladder it can never
    // bind (vf <= 1 and frozen_effective >= 0, so the ratio is <= 1 whenever the
    // Active envelope covers the part). A growth rung CAN exceed it: asking for
    // 1.55x the part inside a box with less than 0.55x the part of add-region
    // means "fill the box completely", and the rung then runs at a fraction lower
    // than its line requests. That is not a strength verdict and does not stop the
    // ladder — but it must never be readable as if the request were honoured, so
    // it is recorded on the rung's report line and surfaced in the receipt.
    bool growth_target_saturated = false;
    // CORE LIST item 40 — THE OTHER CLAMP. The `max(density_min, ...)` binds when a
    // reduction rung asks for LESS than the frozen material alone prints (raw < the
    // floor): the target is raised to the floor, the optimizer removes every free
    // voxel, and the rung prints the frozen share whatever it asked for. His
    // Carriage Arms (13185527, 29 protected faces): 0.68 / 0.52 / 0.38 / 0.26 all
    // printed 0.758, and nothing said so.
    bool rung_target_saturated = false;
    if (part_relative && active_effective > 0.0) {
      const double active_target = vf * part_solid - frozen_effective;
      const double raw = active_target / active_effective;
      growth_target_saturated = growth_ladder && raw > 1.0;
      rung_target_saturated = !growth_ladder && raw < params.density_min;
      opt.volume_fraction =
          std::min(1.0, std::max(params.density_min, raw));
    }
    if (rung_target_saturated) {
      FrozenShareReport& fs = result.report.frozen_share;
      if (!fs.evaluated) {
        fs.evaluated = true;
        fs.part_solid_voxels = static_cast<long long>(part_solid);
        fs.frozen_voxels = frozen_bc_voxels + frozen_mask_voxels;
        fs.frozen_material_voxels = frozen_effective;
        fs.active_voxels = static_cast<long long>(active_effective);
        fs.share = frozen_effective / part_solid;
        fs.smallest_honoured_fraction =
            (frozen_effective + params.density_min * active_effective) / part_solid;
        // What froze it, each voxel once: the BC skin, then the caller's own
        // attribution of the mask, then whatever that attribution leaves over.
        fs.sources.push_back({"anchor_and_load_faces", -1, -1, frozen_bc_voxels});
        long long attributed = 0;
        for (const FrozenSourceCount& s : options.frozen_mask_sources) {
          fs.sources.push_back(s);
          attributed += s.voxels;
        }
        if (frozen_mask_voxels != attributed)
          fs.sources.push_back({"other", -1, -1, frozen_mask_voxels - attributed});
      }
      // THE SKIP. Every saturated rung gets the SAME target (the floor), so once the
      // first floor rung has been run, a later one would only repeat its design.
      // Whatever its verdict: an accepted floor rung seeds the next one with the
      // floor design itself, and a rejected one (severed, infeasible, non-
      // convergent) leaves the warm seed untouched, so the next floor rung would
      // start from the very seed it started from, at the very same target.
      // Measured, the skipped rung run alone reproduces the floor rung's density
      // exactly (test_starved_rung), and on 13185527 the four rungs printed
      // 0.7578-0.7580 at margins 7.93-8.17, i.e. warm-start noise. So it is not
      // run: its line says why and names the rung it would repeat, and it writes
      // no variant and no file. (A floor rung under the margin stops the walk
      // before this is reached, as every rung under the margin does.)
      const MinimizePlasticVariant* floor_rung = nullptr;
      for (const MinimizePlasticVariant& ev : result.evaluated)
        if (ev.report.target_saturated) {
          floor_rung = &ev;
          break;
        }
      if (floor_rung != nullptr) {
        const std::string verdict =
            floor_rung->accepted
                ? std::string("accepted")
                : "rejected: " + floor_rung->report.rejection_reason;
        char reason[400];
        std::snprintf(reason, sizeof(reason),
                      "skipped: it asks for %.3g of the part, but the frozen "
                      "material alone prints %.3g, so its target clamps to the "
                      "density floor rung %.3g already ran with (%s); it would "
                      "repeat that design",
                      vf, fs.share, floor_rung->requested_volume_fraction,
                      verdict.c_str());
        fs.skipped_rungs.push_back(
            {vf, floor_rung->requested_volume_fraction, reason});
        continue;
      }
    }
    // M7.mma.4 — the switchover: the driver, not the shared SimpOptions default,
    // owns the updater. Defaults to MMA (options.updater) so real runs use MMA;
    // set options.updater = OC to fall back. Overrides any simp.updater.
    opt.updater = options.updater;

    // Handoff draft-quality (a)+(b): drive this rung's adaptive loose→tight
    // trajectory tolerance. Draft writes ONLY the loose endpoint — opt.cg_tolerance
    // (the certification tolerance) is left untouched, so the final/certification
    // solves stay tight (B2). Disarmed => opt.cg_tolerance_loose keeps options.simp's
    // value (0 in production), byte-identical. Per-rung draft measurements (the
    // derived k, the escalation gap/verdict) reset here for this rung.
    if (draft_armed) opt.cg_tolerance_loose = options.draft_loose_tol;
    int draft_trailing_tight = 0;  // running trailing-tight count -> derived k
    int draft_k = 0;               // this rung's measured k (captured pre-projection)
    double draft_gap = -1.0;       // this rung's escalation signal (-1 = not measured)
    int draft_escalated = 0;       // 1 iff this rung was re-run tight (part d)
    double draft_probe_flip = -1.0;  // Phase 2 design-space signal (-1 = not probed)
    long long draft_probe_cg = 0;    // Phase 2 probe cost (CG iters)
    double draft_probe_tightmove = -1.0;  // diagnostic: flip(plateau, tight-step)

    // Handoff 110 — the warm-start seed for THIS rung (Part B coarse upsample for
    // rung 0, Part A carry-over from the previous rung otherwise). EMPTY (the
    // default with both features off) selects simp_optimize's uniform start, so
    // the default path is byte-identical. The driver OWNS this field: any value on
    // options.simp.initial_design is overridden here, exactly like progress/cancel.
    opt.initial_design = warm_seed;

    // M7.rmin: derive the density-filter radius from a PHYSICAL length scale so
    // the filtered minimum member thickness is resolution independent. When
    // min_feature_mm is 0 the caller's voxel-unit simp.filter_radius is used
    // unchanged (back-compat: the Gate-V2 fixture and every direct simp caller
    // are untouched — they never set min_feature_mm and never route here).
    if (options.min_feature_mm > 0.0)
      opt.filter_radius =
          physical_filter_radius(options.min_feature_mm, G.spacing);

    // M7.0a: the driver owns the optimizer's progress/cancel hooks (any set on
    // options.simp are overridden — pipeline.hpp). Per-rung progress forwards
    // (rung index, rung count, iteration); the cancel flag is polled by the
    // optimizer once per OC iteration.
    opt.cancel = options.cancel;
    opt.progress = nullptr;
    if (options.progress) {
      const std::size_t rung_count = ladder.size();
      opt.progress = [&options, &rung_iter_base, rung, rung_count](
                         int iteration, double, double) {
        options.progress(rung, rung_count,
                         iteration + static_cast<int>(rung_iter_base));
      };
    }

    // Handoff 114 — per-iteration observability forwarding. `observe` carries the
    // rich per-row record (CSV) with the rung index attached; `density_observer`
    // feeds the raw per-iteration physical field to the snapshot writer as a
    // non-boundary event. Both wired only when the caller attached the driver-level
    // sink, so the default path leaves opt.observe / opt.density_observer null and
    // is byte-identical. `G` (the solved grid) outlives the synchronous solve.
    // The observe hook is ALWAYS set now (read-only, does not change the design):
    // it tallies multigrid engagement for the loud-fallback report, and ALSO
    // forwards to the caller's on_iteration sink when one is attached. With no
    // sink attached the tally is the only effect, and the design is byte-identical
    // (observability, not solver behavior — THE ONE RULE, handoff 114).
    {
      const std::size_t rung_count = ladder.size();
      opt.observe = [&, rung, rung_count](const SimpIterationObservation& obs) {
        ++total_solve_count;
        if (obs.cg_used_multigrid) {
          ++mg_solve_count;
          observed_mg_levels = obs.cg_mg_levels;
        }
        if (obs.cg_hier_built) mg_hierarchy_ever_built = true;
        // Handoff draft-quality: the DERIVED k. Count this rung's TRAILING
        // iterations whose adaptive trajectory tolerance has tightened to within one
        // decade of the certification floor. A tight iteration extends the run; a
        // loose one resets it, so at rung end the counter holds the trailing tight
        // tail. Read before any conditional-projection phase (which reuses this same
        // hook) so it is the grayscale draft rung's tail, not the projection's.
        if (draft_armed) {
          if (obs.cg_trajectory_tol <= kDraftTightBand) ++draft_trailing_tight;
          else draft_trailing_tight = 0;
        }
        if (options.on_iteration) {
          // Offset the projection phase's restarted iteration counter so `iter`
          // stays monotone within the rung (handoff 123). obs.beta already carries
          // the continuation sharpness (0 in the grayscale phase).
          SimpIterationObservation o = obs;
          o.iteration += static_cast<int>(rung_iter_base);
          options.on_iteration(rung, rung_count, o);
        }
      };
    }
    // MULTISCALE — THE FLOOR, MEASURED WHILE THE DESIGN IS FORMING (task item 4).
    // The cells-per-member floor is not tractable as a differentiable in-loop
    // constraint (see measure_floor_occupancy), so this is the reporting the task
    // names as the fallback, and it is deliberately LIVE rather than post-hoc: a
    // run whose members are starving below the floor says so per iteration,
    // instead of only revealing it at export. Read-only — the callback takes the
    // field by const reference and appends counts.
    //
    // It rides `density_observer`, which fires every iteration with the pinned
    // PHYSICAL field, and applies its own stride because the EDT is not free.
    // stride 0 (the default) leaves this null entirely.
    rung_floor_history.clear();
    const bool ms_floor_armed =
        ms_model != nullptr && options.multiscale_floor_stride > 0 &&
        options.multiscale_floor_cell_mm > 0.0;
    const double ms_floor_cells =
        ms_model != nullptr
            ? lattice_cells_per_member_min(options.multiscale_topology)
            : 0.0;
    opt.density_observer = nullptr;
    // Stage 7 step 8b: the frames' own estimate (DensitySnapshotEvent::estimate), set with the margin probe below.
    std::function<double(const std::vector<double>&)> frame_estimate;
    if (options.on_density_snapshot || ms_floor_armed) {
      const std::size_t rung_count = ladder.size();
      opt.density_observer = [&, rung, rung_count](
                                 int iteration, const std::vector<double>& d) {
        if (ms_floor_armed &&
            iteration % options.multiscale_floor_stride == 0) {
          const FloorOccupancy fo = measure_floor_occupancy(
              G, d, ms_region, kIso, options.multiscale_floor_cell_mm,
              ms_floor_cells, /*want_histogram=*/false);
          MinimizePlasticVariant::MultiscaleReport::FloorSample s;
          s.iteration = iteration + static_cast<int>(rung_iter_base);
          s.measured = fo.measured;
          s.below = fo.below;
          s.min_cells_per_member = fo.min_cells;
          rung_floor_history.push_back(s);
        }
        if (!options.on_density_snapshot) return;
        DensitySnapshotEvent ev;
        ev.rung_index = rung;
        ev.rung_count = rung_count;
        ev.iteration = iteration + static_cast<int>(rung_iter_base);
        ev.boundary = false;
        ev.density = &d;
        ev.grid = &G;
        ev.estimate = frame_estimate ? &frame_estimate : nullptr;
        options.on_density_snapshot(ev);
      };
    }

    MinimizePlasticVariant variant;
    // The connection rule: did a solve of THIS rung refuse an unheld load?
    const long long load_unheld_before = fea_matfree_load_unheld_count();
    // The optimiser's own word when it gave one (it must, if it steps back: a rung
    // that stepped back and later failed for a real non-convergence has made the
    // counter grow without ending on it; TOSurface's catch, 2026-11-27); else the
    // solver's counter since the rung began.
    const auto rung_load_unheld = [&]() {
      if (variant.optimization.stop_cause_load_unheld >= 0)
        return variant.optimization.stop_cause_load_unheld == 1;
      return fea_matfree_load_unheld_count() > load_unheld_before;
    };
    variant.requested_volume_fraction = vf;
    // CORE LIST item 40 — the line carries its ask and the clamp verdict; both are
    // emitted only if some rung of this run saturates (`request_reported`, set
    // after the walk).
    variant.report.requested_volume_fraction = vf;
    variant.report.target_saturated = rung_target_saturated;

    // Playback keyframes (M7): capture ~keyframe_count meshes of the analysis
    // density across this rung's iterations (stride spreads them over the run —
    // projection = summed stage iterations, else max_iterations). The callback
    // extracts a raw marching-cubes isosurface per snapshot, so no density fields
    // accumulate. `variant` outlives the (synchronous) simp_optimize call.
    if (options.keyframe_count > 0) {
      int total_iters = 0;
      if (!opt.projection.empty())
        for (const ProjectionStage& s : opt.projection) total_iters += s.iterations;
      else
        total_iters = opt.max_iterations;
      opt.keyframe_stride =
          std::max(1, total_iters / std::max(1, options.keyframe_count));
      opt.keyframe = [&variant, &G, kIso](const std::vector<double>& d) {
        variant.keyframe_meshes.push_back(marching_cubes(G, d, kIso));
      };
    }

    // ★ DIAGNOSTIC ONLY (task 2026-08-13-lattice-as-a-material, bar R4). A probe
    // that wants the margin as a per-iteration CURVE needs the analysis density
    // at EVERY iteration, which no production consumer wants. Null by default;
    // nothing in production sets it, and with it null not one line below runs.
    //
    // ★ It COMPOSES with the playback keyframe rather than replacing it — an
    // earlier draft assigned `opt.keyframe` directly and would have silently
    // disabled playback for any caller that asked for both.
    //
    // ★ AND IT MUST NOT CERTIFY IN HERE. `analyze_fixed_design` is not pure
    // (2026-08-11), so calling it mid-loop would let a diagnostic change the
    // trajectory it is measuring. The hook HANDS OUT the density; certifying it
    // is the caller's problem, offline.
    if (options.iteration_density) {
      const auto playback = opt.keyframe;
      // ★ The playback hook keeps ITS OWN cadence. Forcing the stride to 1 for
      // the diagnostic would otherwise hand playback every iteration instead of
      // the ~keyframe_count it asked for — a diagnostic must not change what the
      // other consumer receives.
      const int playback_stride = std::max(1, opt.keyframe_stride);
      int seen = 0;
      opt.keyframe_stride = 1;
      opt.keyframe = [&options, playback, playback_stride,
                      seen](const std::vector<double>& d) mutable {
        ++seen;
        if (playback && (seen - 1) % playback_stride == 0) playback(d);
        options.iteration_density(seen, d);
      };
    }

    // ── THE ONE BRANCH (task 2026-08-10-plsm-production) ────────────────────
    //
    // ★ PlsmMode::Off IS THE DEFAULT AND IS THE ENTIRE EXISTING WORLD. This `if`
    // is the ONLY place the parametric level set enters the driver; with the mode
    // Off the `else` is the historical line, unmoved, and not one line of
    // plsm.cpp executes. Everything AFTER this block — the draft escalation, the
    // conditional projection, the certification, the ladder walk — reads
    // `variant.optimization` and cannot tell which optimiser filled it, which is
    // the point: a PLSM rung produces the same SimpOptimizeResult a SIMP rung
    // does, on the same volume constraint over the same Active set.
    if (options.plsm.mode == PlsmMode::Parametric) {
      // ── ★★ THE MARGIN PROBE THE STOPPING RULE WATCHES ────────────────────
      //
      // Built HERE and not in `plsm_optimize`, because certifying needs a
      // material, a build direction, a knockdown posture and an acceptance
      // threshold — four job-level facts an optimiser has no business learning.
      // The optimiser gets a function from a density to a margin and a
      // connectivity verdict, and nothing else.
      //
      // ★ IT IS THE SAME CALL THE PER-RUNG CERTIFICATION MAKES, with the same
      // arguments, so an in-loop probe and the rung's own certificate are the
      // same measurement of the same object and not two conventions. The two
      // post-passes that can MOVE a verdict — the orientation scorer and its
      // auto-apply — are passed FALSE: a probe is a reading, and a reading may
      // not re-seal the direction the run is certifying against.
      //
      // ★ AND `load_path_connected` IS CALLED ON THE CANDIDATE, not assumed. A
      // severed design measures ~zero stress and therefore an enormous margin;
      // without this the rule would select the worst design in the run.
      // ★ AND IT IS REFUSED, NOT DEGRADED, UNDER MULTISCALE. A multiscale rung's
      // certificate is taken against the LatticePosture built from THAT rung's
      // own design, which does not exist until after this call returns. A probe
      // could only pass the PREVIOUS rung's posture or none at all, and either
      // would certify a different object than the rung's own certificate — the
      // loop/export disagreement this repository has already paid for once. The
      // run then keeps the compliance-plateau rule and says so.
      PlsmOptions plsm_opts = options.plsm;
      plsm_opts.line_width_mm = options.wall_line_width_mm;  // TO stage 3 (P-03)
      if (plsm_opts.margin_probe_every > 0 && !options.multiscale_lattice) {
        // One reading at a solve tolerance: the probe at the certification's (kCertTol); the
        // preview's estimate (stage 7 step 6, PlsmOptions::margin_estimate_tol) at its own.
        const auto probe_at = [&](const std::vector<double>& density, const FeaSolution* warm,
                                  double probe_tol) -> PlsmMarginProbe {
          PlsmMarginProbe mp;
          const auto t0 = std::chrono::steady_clock::now();
          mp.load_path_ok = load_path_connected(G, density, kIso);
          const std::unique_ptr<StressView> probe_view = drawn_stress_view(density);
          const FixedDesignAnalysis a = analyze_fixed_design(
              G, params, density, B, loads, material, build_dir, probe_tol,
              opt.cg_max_iterations, opt.solver, options.margin_stop, knockdown,
              mp.load_path_ok, part_solid, /*lattice=*/nullptr,
              /*score_build_orientation=*/false,
              /*build_direction_inferred=*/false,
              /*auto_apply_build_orientation=*/false, kIso,
              /*gate_on_strut_strength=*/false, /*knobs=*/nullptr, probe_view.get(), warm);
          mp.margin = a.margin.worst_case;
          mp.effective = a.margin_effective;  // stage 7 step 8b: the reading as the full check reads it (shown only)
          if (to_stage1_on() && a.max_von_mises > 0.0 &&
              a.von_mises_field.size() == G.tags.size()) {
            // Stage 1 (ledger P-15): the margin without the load and anchor voxels,
            // by the ratio of the two stress peaks over the printed voxels.
            double own = 0.0;
            for (std::size_t v = 0; v < G.tags.size(); ++v) {
              if (G.tags[v] == VoxelTag::Load || G.tags[v] == VoxelTag::Fixture) continue;
              if (density[v] < kIso) continue;
              own = std::max(own, a.von_mises_field[v]);
            }
            if (own > 0.0) mp.design_margin = a.margin.worst_case * a.max_von_mises / own;
          }
          mp.non_convergent = a.non_convergent;
          mp.wall_s = std::chrono::duration<double>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
          return mp;
        };
        plsm_opts.margin_probe = [probe_at, kCertTol](const std::vector<double>& density,
                                                      const FeaSolution* warm) -> PlsmMarginProbe {
          return probe_at(density, warm, kCertTol);
        };
        // STAGE 7 STEP 8b: THE FRAMES' OWN ESTIMATE. A frame's design read as the full check reads it
        // (check_reading: the file's cubes, no stress view, as the check) and certified as the rung is (every load
        // case of the job, the worst governs, certify_scenarios; the probe above reads only the main one), on a
        // solver state of its own (the run's solves carry state from one to the next; this one leaves it as it
        // was). An estimate's cost (main 12-09): solved to the preview's loose tolerance (cg_tolerance_loose, else
        // 1e-4, as the step 6 estimate), each load case starting from the last frame's answer for it (this rung's;
        // the first frame starts cold). Asked for only by a snapshot sink (the carve's frames); the probe, which
        // the stop rule watches, is unchanged. The references below all outlive the rung (none is local to this
        // block).
        if (options.on_density_snapshot)
          frame_estimate = [&, warm = std::vector<FeaSolution>()](const std::vector<double>& d) mutable -> double {
            SolverRunState own;
            const fea_detail::RunStateScope own_scope(&own);
            const CheckReading r = check_reading(G, d, 0.5);
            const double tol = options.plsm.cg_tolerance_loose > 0.0 ? options.plsm.cg_tolerance_loose : 1e-4;
            const bool path_ok = load_path_connected(r.grid, r.density, kIso);
            const std::size_t nu = 3 * static_cast<std::size_t>(fea_node_count(r.grid));
            std::size_t sc_at = 0;
            auto certify = [&](const std::vector<DirichletBC>& cb, const std::vector<NodalLoad>& cl) {
              if (warm.size() <= sc_at) warm.resize(sc_at + 1);
              const FeaSolution* guess = warm[sc_at].u.size() == nu ? &warm[sc_at] : nullptr;
              FixedDesignAnalysis a = analyze_fixed_design(
                  r.grid, params, r.density, cb, cl, material, build_dir, tol, opt.cg_max_iterations, opt.solver,
                  options.margin_stop, knockdown, path_ok, part_solid, /*lattice=*/nullptr,
                  /*score_build_orientation=*/false, /*build_direction_inferred=*/false,
                  /*auto_apply_build_orientation=*/false, kIso, /*gate_on_strut_strength=*/false, /*knobs=*/nullptr,
                  /*stress_view=*/nullptr, guess);
              if (a.displacement_field.size() == nu) warm[sc_at].u = a.displacement_field;
              else warm[sc_at].u.clear();
              ++sc_at;
              return a;
            };
            const FixedDesignAnalysis a =
                run_scenarios.empty() ? certify(B, loads)
                                      : certify_scenarios(r.grid, run_scenarios, certify, /*keep_fields=*/false).governing;
            return path_ok && !a.non_convergent && a.margin_effective >= 0.0 ? a.margin_effective : -1.0;
          };
        if (plsm_opts.margin_estimate_tol > 0.0) {
          const double est_tol = plsm_opts.margin_estimate_tol;
          plsm_opts.margin_estimate = [probe_at, est_tol](const std::vector<double>& density,
                                                          const FeaSolution* warm) -> PlsmMarginProbe {
            return probe_at(density, warm, est_tol);
          };
        }
      } else {
        plsm_opts.margin_probe_every = 0;
      }
      PlsmRunResult pr =
          plsm_optimize(G, params, B, loads, opt, mask, plsm_opts);
      variant.optimization = std::move(pr.optimization);
      // The analytic design, carried out beside the voxel field (S1(d)).
      variant.plsm_alpha = std::move(pr.alpha);
      variant.plsm_limit = std::move(pr.limit_samples);  // remove only (trial); empty when off
      variant.plsm_limit_slot = std::move(pr.limit_slot);
      variant.plsm_limit_k = pr.limit_k;
      variant.plsm_lattice = pr.lattice;
      variant.plsm_basis_kind = pr.basis_kind;
      variant.plsm_eta_voxels = pr.eta_voxels;
      variant.plsm_frozen_floor_occupancy = pr.frozen_floor_occupancy;
      variant.plsm_ersatz = pr.ersatz;
      variant.plsm_sens_weight = pr.sens_weight;
      variant.plsm_frac_samples = pr.frac_samples;
      variant.plsm_frac_cut_cells = pr.frac_cut_cells;
      variant.plsm_frac_sample_wall_s = pr.frac_sample_wall_s;
      variant.plsm_frac_sens_wall_s = pr.frac_sens_wall_s;
      variant.plsm_topology = pr.topology;
      variant.plsm_stop_reason = pr.stop_reason;
      variant.plsm_margin_probe_iterations =
          std::move(pr.margin_probe_iterations);
      variant.plsm_margin_probe_values = std::move(pr.margin_probe_values);
      variant.plsm_margin_probe_load_path_ok =
          std::move(pr.margin_probe_load_path_ok);
      variant.plsm_margin_probe_wall_s = pr.margin_probe_wall_s;
      variant.plsm_margin_peak_iteration = pr.margin_peak_iteration;
      variant.plsm_margin_peak = pr.margin_peak;
      // SHAPE SETTLED (TRIAL): the per-iteration move record; empty when off.
      variant.plsm_settle_iterations = std::move(pr.settle_iterations);
      variant.plsm_settle_symdiff_mm3 = std::move(pr.settle_symdiff_mm3);
      variant.plsm_settle_skin_mm2 = std::move(pr.settle_skin_mm2);
      variant.plsm_settle_move_mm = std::move(pr.settle_move_mm);
      variant.plsm_settle_quiet = std::move(pr.settle_quiet);
      variant.plsm_settle_iteration = pr.settle_iteration;
    } else {
      variant.optimization = simp_optimize(G, params, B, loads, opt, mask);
    }

    // --- Handoff 2026-07-25-draft-quality (d): THE ESCALATION GATE ------------
    // The draft grayscale rung is done. Its self-contained divergence signal is the
    // gap between its FINAL LOOSE trajectory compliance (history.back()) and its
    // EXACT CERTIFIED compliance (variant.optimization.compliance — the tight final
    // solve inside simp_optimize, B2). Both are already computed; NO exact trajectory
    // is run to obtain the signal, which is the whole point. If the gap exceeds the
    // envelope the draft basin diverged, so RE-RUN this rung at the tight tolerance
    // from its OWN warm-start seed — opt.initial_design still holds `warm_seed`,
    // which is not mutated until AFTER this rung (the seed guard runs post-analysis
    // below), so the rung IS re-runnable from recoverable state. Measured here,
    // before conditional projection, so projection (if it fires) runs on the
    // corrected field. Skipped for a cancelled/infeasible rung (no terminal design
    // to trust). Inert (and the draft_rung_* vectors stay empty) unless draft armed.
    if (draft_armed && !variant.optimization.cancelled &&
        !variant.optimization.infeasible && !variant.optimization.non_convergent) {
      draft_k = draft_trailing_tight;  // grayscale draft rung's tightening tail
      const double c_cert = variant.optimization.compliance;  // tight final solve (B2)
      const double c_traj = variant.optimization.history.empty()
                                ? c_cert
                                : variant.optimization.history.back().compliance;
      draft_gap = c_cert > 0.0 ? std::fabs(c_cert - c_traj) / c_cert : 0.0;

      // --- Phase 2 (2026-07-26): the DESIGN-SPACE escalation decision -----------
      // Phase 1 escalated on `draft_gap`, which was MEASURED not to separate. When
      // the design trigger is armed the decision is made instead on a self-contained
      // DESIGN-SPACE probe that asks, directly: at THIS rung's converged loose design,
      // does a TIGHT solve want to move the design somewhere a LOOSE solve does not?
      //
      // The probe takes TWO one-step reseeds from the SAME plateau design
      // (variant.optimization.physical_density), with the memoryless OC updater:
      //   rho_loose = one OC step whose FEA is solved at the trajectory's LOOSE tol,
      //   rho_tight = one OC step whose FEA is solved at the exact cert tol,
      // and reports the fraction of solid voxels whose printed<->void classification
      // DIFFERS between them. Both steps reseed identically (same warm_start_design
      // inverse-filter of the same field) and take one OC step, so the reseed / filter
      // / volume-bisection displacement is COMMON to both and cancels in the diff — a
      // naive "plateau vs one tight step" comparison instead carried that displacement
      // as a 0.36 spurious floor (measured). What survives is only the difference the
      // FEA tolerance makes to the step direction: ~0 when the loose sensitivities
      // already agree with tight (converged), and large when the loose trajectory
      // settled on sensitivities a tight solve rejects (diverged). The negative-
      // control floor (D2, tight-vs-tighter) is this same construction with the loose
      // tol set barely above cert, so it needs no special path.
      //
      // Both probe results are DISCARDED (never assigned back into `variant`), so the
      // probe is read-only with respect to the trajectory it measures — the
      // BLOCKED-STOP condition (a probe that disturbs its own measurement) does not
      // arise. When the trigger is disarmed the Phase-1 gap decision runs unchanged.
      bool escalate;
      if (draft_design_trigger_armed) {
        const std::vector<double> plateau = variant.optimization.physical_density;
        // One memoryless OC step from `plateau`, its FEA solved at `step_loose_tol`
        // (0 => exact cert tol). max_iterations == draft_probe_iters. Tally-only
        // observe (counts CG cost; never a second on_iteration/CSV row for this rung).
        auto probe_step = [&](double step_loose_tol, long long& cg_out) {
          SimpOptions op = opt;
          op.updater = SimpUpdater::OC;   // memoryless: a KKT point maps to itself
          op.adaptive_move = false;       // OC path: adaptive move is MMA-only (rejected)
          op.cg_tolerance = kCertTol;     // the tight endpoint is always exact (D6)
          op.cg_tolerance_loose = step_loose_tol;  // this step's FEA tolerance
          op.max_iterations = std::max(1, options.draft_probe_iters);
          op.mma_plateau_window = 0;      // run the fixed budget, no early plateau stop
          op.projection.clear();
          op.mma_projection = false;
          op.initial_design = plateau;
          op.progress = nullptr;
          op.density_observer = nullptr;
          op.keyframe = nullptr;
          op.cancel = options.cancel;
          op.observe = [&](const SimpIterationObservation& o) {
            ++total_solve_count;
            cg_out += o.cg_iterations;
            if (o.cg_used_multigrid) {
              ++mg_solve_count;
              observed_mg_levels = o.cg_mg_levels;
            }
            if (o.cg_hier_built) mg_hierarchy_ever_built = true;
          };
          return simp_optimize(G, params, B, loads, op, mask).physical_density;
        };
        long long cg_loose = 0, cg_tight = 0;
        const std::vector<double> rho_loose =
            probe_step(options.draft_loose_tol, cg_loose);  // loose-FEA step
        const std::vector<double> rho_tight = probe_step(0.0, cg_tight);  // tight step
        assert(opt.cg_tolerance == kCertTol &&
               "draft quality: the design-space probe's tight endpoint must equal the "
               "certification tolerance — the gate never softens (D6)");
        draft_probe_cg = cg_loose + cg_tight;
        // Design-space divergence: fraction of the plateau design's SOLID voxels whose
        // classification differs between the loose-FEA and tight-FEA one-step iterates.
        // Also the DIAGNOSTIC `tightmove`: how far the tight step alone moves the
        // plateau (flip(plateau, rho_tight)) — near 0 means the plateau is already
        // tight-stationary, a locally stable basin the probe cannot escape.
        long long ref_solid = 0, flips = 0, tmove = 0;
        for (std::size_t v = 0; v < plateau.size(); ++v) {
          const bool s = plateau[v] > kIso;   // count over the shipped design's solid
          if (s) ++ref_solid;
          if ((rho_loose[v] > kIso) != (rho_tight[v] > kIso)) ++flips;
          if (s != (rho_tight[v] > kIso)) ++tmove;
        }
        draft_probe_flip =
            ref_solid > 0 ? static_cast<double>(flips) / static_cast<double>(ref_solid)
                          : 0.0;
        draft_probe_tightmove =
            ref_solid > 0 ? static_cast<double>(tmove) / static_cast<double>(ref_solid)
                          : 0.0;
        escalate = draft_probe_flip > options.draft_escalation_design_flip;
      } else {
        // Phase 1 fallback: the provisional compliance-gap trigger (superseded). A
        // threshold <= 0 escalates EVERY rung (the maximally-conservative posture).
        escalate = options.draft_escalation_c_gap <= 0.0 ||
                   draft_gap > options.draft_escalation_c_gap;
      }
      if (escalate) {
        // Re-run at the tight tolerance from the SAME seed. Disable the loose
        // schedule; leave cg_tolerance (certification) untouched. The re-run's
        // observe is TALLY-ONLY: its iterations are real cost counted toward the
        // multigrid tally, but they are not a second set of per-iteration CSV /
        // on_iteration rows for the same rung index, and they must not disturb the
        // already-captured draft_k.
        SimpOptions opt_esc = opt;
        opt_esc.cg_tolerance_loose = 0.0;
        assert(opt_esc.cg_tolerance == kCertTol &&
               "draft quality: escalation must never loosen the certification "
               "tolerance");
        opt_esc.progress = nullptr;
        opt_esc.density_observer = nullptr;
        opt_esc.keyframe = nullptr;
        opt_esc.observe = [&](const SimpIterationObservation& o) {
          ++total_solve_count;
          if (o.cg_used_multigrid) {
            ++mg_solve_count;
            observed_mg_levels = o.cg_mg_levels;
          }
          if (o.cg_hier_built) mg_hierarchy_ever_built = true;
        };
        variant.optimization = simp_optimize(G, params, B, loads, opt_esc, mask);
        draft_escalated = 1;
      }
    }

    // --- Handoff 123: conditional MMA projection ("polish only when gray") ----
    // After the rung's GRAYSCALE MMA converges, measure the design-region
    // grayness of the converged field. BELOW the threshold the rung is already
    // crisp — keep it as-is (the whole cost was one field scan; the always-on
    // ~4× projection tax is never charged). ABOVE it, continue THE SAME RUNG into
    // β-continuation seeded from the converged gray field (handoff 116's
    // machinery, β restarting at β0 and staging to the capped-β plateau, exactly
    // as a warm-started rung projects — 116 interaction a). The two phases are
    // merged into one rung result: summed iterations, contiguous history, the
    // rung's true grayscale start compliance, and the CRISP projected field the
    // downstream stress/mass/V3 analysis reads. Only on a non-cancelled rung; a
    // cancel in either phase falls through to the cancelled branch below. When the
    // gate is disarmed this block is skipped entirely (byte-identical).
    double rung_mnd = std::numeric_limits<double>::quiet_NaN();
    bool rung_fired = false;
    // Handoff 131 — an INFEASIBLE grayscale phase is never polished: β-projection
    // on a severed structure is hours spent sharpening a corpse. The gate is
    // skipped exactly as it is for a cancelled rung.
    if (conditional_projection_armed && !variant.optimization.cancelled &&
        !variant.optimization.infeasible && !variant.optimization.non_convergent) {
      rung_mnd = design_discreteness_mnd(G, variant.optimization.physical_density,
                                         mask);
      if (rung_mnd > options.conditional_mma_projection_mnd_threshold) {
        rung_fired = true;
        std::vector<double> gray_field = variant.optimization.physical_density;
        std::vector<SimpIteration> gray_history =
            std::move(variant.optimization.history);
        const int gray_iters = variant.optimization.iterations;
        const double gray_initial_c = variant.optimization.initial_compliance;

        // Seed the projection phase from the converged gray density and turn the
        // MMA-correct Heaviside continuation ON for this rung only. `opt` is a
        // per-rung copy (rebuilt from options.simp next iteration), so this never
        // leaks to another rung. rung_iter_base makes the forwarded progress/
        // observe/snapshot iteration numbers continue this rung's count.
        opt.mma_projection = true;
        opt.initial_design = std::move(gray_field);
        rung_iter_base = static_cast<std::size_t>(gray_iters);

        SimpOptimizeResult proj =
            simp_optimize(G, params, B, loads, opt, mask);

        proj.iterations += gray_iters;
        // Handoff 131 — if the PROJECTION phase is the one that went infeasible,
        // its iteration counter restarted at 1, so offset it by the grayscale
        // phase exactly as `iterations` and the forwarded CSV `iter` are offset.
        // The reported firing iteration then indexes the rung, not the phase.
        if (proj.infeasible) proj.infeasible_iteration += gray_iters;
        proj.initial_compliance = gray_initial_c;
        std::vector<SimpIteration> merged = std::move(gray_history);
        merged.insert(merged.end(), proj.history.begin(), proj.history.end());
        proj.history = std::move(merged);
        variant.optimization = std::move(proj);
      }
    }
    // Record the per-rung gate outcome (aligned with `evaluated` — one push per
    // loop iteration, exactly like the evaluated push below / in the cancel
    // branch). Left EMPTY across the whole run when the gate is disarmed.
    if (conditional_projection_armed) {
      result.rung_grayscale_mnd.push_back(rung_mnd);
      result.conditional_projection_fired.push_back(rung_fired ? 1 : 0);
    }

    if (variant.optimization.cancelled) {
      // Cancelled mid-rung: report this rung as the rejected terminal rung and
      // stop. The per-rung analysis (stress solve, V3 suite, settings) is
      // skipped — the caller asked to abort, and the half-optimized field is
      // not shipped (pipeline.hpp `cancelled` contract).
      variant.accepted = false;
      result.evaluated.push_back(std::move(variant));
      result.rung_infeasible.push_back(0);
      record_rung_convergence(false, 0, 0.0);  // cancelled: no solve verdict
      record_draft_rung(draft_k, draft_gap, draft_escalated, draft_probe_flip, draft_probe_cg, draft_probe_tightmove);  // sentinel: cancelled
      result.cancelled = true;
      break;
    }

    // --- Handoff 131: RUNG INFEASIBLE (load path lost) -----------------------
    // The optimizer ended this rung on the infeasibility signature: for 5
    // consecutive iterations the objective sat >= 100x the rung's starting
    // compliance, FROZEN to within 1e-3 (the design no longer moves it at all),
    // with a >= 4x CG blow-up (simp.hpp rung_infeasible). The design is a corpse.
    // Three things follow, and each one is a fix for something the motivating 96³
    // run actually did:
    //   (1) NO ANALYSIS. The stress solve, V3 suite and settings engine are
    //       skipped, exactly as for a cancelled rung. Analysing a corpse produces
    //       confident nonsense: that run's severed rung measured margin 680.9 —
    //       a structure carrying nothing has no stress — and was ACCEPTED and
    //       exported as variant_038.stl on the strength of it.
    //   (2) NO INHERITANCE. `warm_seed` is left UNTOUCHED, so it still holds the
    //       last FEASIBLE rung's converged density (or is empty when there has
    //       been none / inheritance is off). That run seeded rung 3 from rung 2's
    //       corpse and spent 27 more iterations at the same dead compliance —
    //       and, note, a rung seeded from a corpse cannot even be DETECTED,
    //       because its own starting compliance is already the dead value, so
    //       nothing is ever 100x above it. Not inheriting is what keeps the
    //       detector able to see the next rung at all.
    //   (3) NO STOP. The ladder continues. Infeasibility is a failure of THIS
    //       carve — not the strength verdict that `stopped_on_margin` is — so the
    //       next (lighter) rung gets a fresh attempt from the last feasible field.
    //       If it too disconnects it also fast-fails, so the worst case is
    //       window+1 iterations per remaining rung instead of a full rung each.
    // The rung is REPORTED, never silently dropped: a rejected report line whose
    // rejection_reason says why, with the measured geometry it does have
    // (achieved/printed fraction) and zero placeholders for everything the skipped
    // analysis would have filled.
    // Task 2026-08-03-preflight-feasibility-and-divergence — the two DIVERGENCE
    // guards land in the SAME branch as infeasibility, because everything that
    // follows an infeasible rung is what a diverged / timed-out rung needs too:
    // no analysis (a diverging or abandoned field is not something to certify),
    // no inheritance (the next rung must not be seeded from it), no stop (the
    // ladder gets a fresh attempt at the next carve). Only the LABEL differs,
    // and it differs on purpose — see kRungDivergedReason.
    if (variant.optimization.infeasible || variant.optimization.diverged ||
        variant.optimization.time_budget_exceeded) {
      variant.infeasible = true;
      variant.accepted = false;

      // Geometry is a voxel count, not an analysis: report it honestly.
      std::size_t printed_voxels = 0;
      for (int k = 0; k < G.nz; ++k)
        for (int j = 0; j < G.ny; ++j)
          for (int i = 0; i < G.nx; ++i) {
            if (!G.solid(i, j, k)) continue;
            if (variant.optimization.physical_density[G.index(i, j, k)] > kIso)
              ++printed_voxels;
          }
      const double printed_fraction =
          part_solid > 0.0 ? static_cast<double>(printed_voxels) / part_solid
                           : 0.0;

      VariantReport& vr = variant.report;
      vr.volume_fraction = report_fraction(printed_fraction);
      vr.printed_fraction = report_fraction(printed_fraction);
      vr.accepted = false;
      vr.margin_required = options.margin_stop;
      // WHICH of the three stop conditions ended this rung. All three land in
      // this branch (no analysis, no inheritance, no ladder stop); only the LABEL
      // differs, and it differs on purpose — neither divergence guard claims the
      // load path was lost. See kRungDivergedReason.
      vr.rejection_reason =
          variant.optimization.infeasible
              ? kRungInfeasibleReason
              : (variant.optimization.diverged ? kRungDivergedReason
                                               : kRungTimeBudgetReason);
      // The geometry IS honest here (a voxel count, not an analysis), so a growth
      // run still gets its where-is-the-plastic accounting on this line — for a
      // guard-stopped rung exactly as for an infeasible one.
      measure_added_material(variant.optimization.physical_density, vr,
                             growth_target_saturated);
      // Every other field stays default-constructed: zero stress, zero margin,
      // zero orientation, empty settings. They are NOT measurements — the
      // rejection_reason is the flag that says so (report.hpp).

      result.evaluated.push_back(std::move(variant));
      result.rung_infeasible.push_back(variant.optimization.infeasible ? 1 : 0);
      record_rung_convergence(false, 0, 0.0);  // infeasible: the solves converged
      record_rung_guards(variant.optimization);
      record_draft_rung(draft_k, draft_gap, draft_escalated, draft_probe_flip, draft_probe_cg, draft_probe_tightmove);  // sentinel: infeasible
      result.report.rejected.push_back(result.evaluated.back().report);
      assert(result.evaluated.size() <= ladder.size() &&
             "minimize_plastic: result.evaluated grew past its reserved capacity");
      continue;  // (2) warm_seed untouched, (3) ladder continues
    }

    // --- Handoff 2026-07-27-nonconvergence-rejection: RUNG NON-CONVERGENT --------
    // A TRAJECTORY solve for this rung did not converge (SolverNonConvergence: CG
    // hit its cap short of tolerance), so simp_optimize ended the rung with
    // `non_convergent` set instead of throwing out of the whole run (PR 209's AD-on-
    // at-L posture is exactly this: it does not converge at all). This rung is
    // handled EXACTLY as an infeasible one — the SAME three consequences, each for
    // the same reason:
    //   (1) NO ANALYSIS. There is no trustworthy field: the solver could not resolve
    //       the displacement, so stress/margin/mesh would be built on garbage. The
    //       stress solve, V3 suite and settings are skipped, exactly as for a
    //       cancelled or infeasible rung.
    //   (2) NO INHERITANCE. This branch sits BEFORE the warm_seed update below, so
    //       `warm_seed` is left holding the last FEASIBLE (converged, connected)
    //       rung's density (or empty). A rung that could not be solved must not seed
    //       the next — handoff 131's rule, for the same reason. Shown by the test:
    //       the rung AFTER a non-convergent one inherits what it would have inherited
    //       had the non-convergent rung not run.
    //   (3) NO STOP. The ladder continues. Non-convergence is a property of THIS
    //       carve's operator (a near-singular high-contrast field), not a strength
    //       verdict about lighter targets, so the next rung gets a fresh attempt.
    // Reported, never dropped: a rejected line whose rejection_reason is
    // kRungNonConvergentReason, carrying the geometry it honestly has (printed voxel
    // count) and ZERO placeholders for the analysis it never ran; the iteration and
    // residual the solve reached go to run_info.json (rung_non_convergent_*).
    if (variant.optimization.non_convergent) {
      variant.non_convergent = true;
      variant.accepted = false;

      std::size_t printed_voxels = 0;
      for (int k = 0; k < G.nz; ++k)
        for (int j = 0; j < G.ny; ++j)
          for (int i = 0; i < G.nx; ++i) {
            if (!G.solid(i, j, k)) continue;
            if (variant.optimization.physical_density[G.index(i, j, k)] > kIso)
              ++printed_voxels;
          }
      const double printed_fraction =
          part_solid > 0.0 ? static_cast<double>(printed_voxels) / part_solid
                           : 0.0;

      VariantReport& vr = variant.report;
      vr.volume_fraction = report_fraction(printed_fraction);
      vr.printed_fraction = report_fraction(printed_fraction);
      vr.accepted = false;
      vr.margin_required = options.margin_stop;
      vr.rejection_reason =
          rung_load_unheld() ? kLoadUnheldReason : kRungNonConvergentReason;
      vr.failure_place = fea_take_failure_place();  // TO stage 5, section 7
      measure_added_material(variant.optimization.physical_density, vr,
                             growth_target_saturated);
      // Every other field stays default-constructed — NOT measurements. The
      // rejection_reason is the flag that says so.

      const int nc_iter = variant.optimization.non_convergent_iteration;
      const double nc_resid = variant.optimization.non_convergent_residual;
      const double nc_tol = variant.optimization.non_convergent_tolerance;
      result.evaluated.push_back(std::move(variant));
      result.rung_infeasible.push_back(0);
      record_rung_convergence(true, nc_iter, nc_resid, nc_tol);
      record_draft_rung(draft_k, draft_gap, draft_escalated, draft_probe_flip, draft_probe_cg, draft_probe_tightmove);  // sentinel: non-convergent
      result.report.rejected.push_back(result.evaluated.back().report);
      assert(result.evaluated.size() <= ladder.size() &&
             "minimize_plastic: result.evaluated grew past its reserved capacity");
      continue;  // (2) warm_seed untouched, (3) ladder continues
    }

    // --- MULTISCALE: PROJECT ONTO THE FEASIBLE SET, AND CHARGE IT ------------
    // (task multiscale-lattice-to, item 3.) The optimizer's converged field is
    // continuous in rho, but a printable, certifiable voxel is void, in-band
    // lattice, or solid: {0} u [rho_lo, rho_hi] u {1}. The probe measured that NO
    // in-loop strategy zeroes the two gaps — 96.5-100% of gap voxels sit on the
    // density filter's own void<->band / band<->solid transition ring, which the
    // filter GUARANTEES is nonempty — and that snapping the survivors costs
    // +0.13-0.18% volume for -0.4-0.5% compliance.
    //
    // So it is done HERE: before the connectivity belt, before the certification
    // solve, before anything reads this rung. The design that gets certified,
    // exported and latticed is the PROJECTED one — the same field in all three
    // places, which is the whole reason the two-step broke.
    //
    // THE VOLUME CONSTRAINT IS BROKEN BY THIS, BY A LITTLE, AND THAT IS REPORTED.
    // The optimizer satisfied `vf` on the unprojected field; the projection then
    // moves voxels to the nearest legal density and the achieved fraction shifts.
    // It is CHARGED (volume_constraint_violation, signed) and carried on the
    // variant, never absorbed into a re-normalization that would hide it.
    if (ms_model != nullptr) {
      MinimizePlasticVariant::MultiscaleReport& msr = variant.multiscale;
      msr.multiscale = true;
      msr.topology = lattice_topology_name(options.multiscale_topology);
      msr.region_voxels = ms_region_voxels;
      msr.fit_rows = ms_model->rows;
      msr.rho_lo = ms_model->rho_lo;
      msr.rho_hi = ms_model->rho_hi;
      msr.volume_fraction_target = vf;

      const double solid_above = 1.0 - options.multiscale_void_below;
      // The projection runs over the LATTICE REGION only: outside it the material
      // law was the classic penalized isotropic one, whose intermediate densities
      // are the ordinary SIMP grayscale the existing pipeline already handles.
      // Snapping those too would be a silent change to the non-lattice path.
      const std::vector<char>* proj_mask =
          ms_region.empty() ? nullptr : &ms_region;
      const LatticeProjectionReport pr = lattice_project_field(
          *ms_model, variant.optimization.physical_density, proj_mask,
          options.multiscale_void_below, solid_above,
          /*n_counted=*/static_cast<double>(ms_region_voxels), vf);
      msr.projected_lower = pr.projected_lower;
      msr.projected_upper = pr.projected_upper;
      msr.projection_volume_delta = pr.volume_delta;
      msr.projection_max_density_move = pr.max_density_move;
      msr.volume_fraction_before_projection = pr.volume_fraction_before;
      msr.volume_fraction_after_projection = pr.volume_fraction_after;
      msr.volume_constraint_violation = pr.volume_constraint_violation;

      // Occupancy of the PROJECTED design, by feasible class — what the receipt
      // states the lattice pass will find.
      const std::vector<double>& pd = variant.optimization.physical_density;
      double band_lo = std::numeric_limits<double>::infinity(), band_hi = 0.0;
      for (std::size_t e = 0; e < pd.size(); ++e) {
        if (!ms_region.empty() && ms_region[e] == 0) continue;
        if (G.tags[e] == VoxelTag::Empty) continue;
        switch (lattice_density_class(*ms_model, pd[e],
                                      options.multiscale_void_below, solid_above)) {
          case LatticeDensityClass::Void: ++msr.voxels_void; break;
          case LatticeDensityClass::Solid: ++msr.voxels_solid; break;
          case LatticeDensityClass::Band:
            ++msr.voxels_band;
            band_lo = std::min(band_lo, pd[e]);
            band_hi = std::max(band_hi, pd[e]);
            break;
          case LatticeDensityClass::LowerGap: ++msr.voxels_lower_gap; break;
          case LatticeDensityClass::UpperGap: ++msr.voxels_upper_gap; break;
        }
      }
      msr.band_rho_min = std::isfinite(band_lo) ? band_lo : 0.0;
      msr.band_rho_max = band_hi;
      // The projection is onto the feasible set, so nothing may survive in a gap.
      // Assert it rather than trust it — a survivor would be refused later by the
      // E5 band gate with a far less legible message.
      assert(msr.voxels_lower_gap == 0 && msr.voxels_upper_gap == 0 &&
             "multiscale: projection left a voxel inside a forbidden interval");

      // The cells-per-member floor on the CONVERGED design, with the histogram
      // M3 reports. Independent of the per-iteration stride: this one always runs
      // when a cell size is known, because it is the number the receipt needs.
      msr.floor_cells = lattice_cells_per_member_min(options.multiscale_topology);
      msr.floor_cell_mm = options.multiscale_floor_cell_mm;
      const FloorOccupancy fo = measure_floor_occupancy(
          G, pd, ms_region, kIso, options.multiscale_floor_cell_mm,
          msr.floor_cells, /*want_histogram=*/true);
      msr.floor_measured_voxels = fo.measured;
      msr.floor_below_voxels = fo.below;
      msr.floor_min_cells_per_member = fo.min_cells;
      msr.floor_ceiling_measured = ms_ceiling.measured;
      msr.floor_ceiling_eligible = ms_ceiling.measured - ms_ceiling.below;
      msr.floor_ceiling_min_cells = ms_ceiling.min_cells;
      msr.floor_histogram = fo.histogram;
      msr.floor_history = std::move(rung_floor_history);
      rung_floor_history.clear();

      // THE CERTIFICATION POSTURE for this variant — the object the gate is
      // about to certify, stated explicitly. A voxel joins it when it is in the
      // lattice region, PRINTED (density > kIso, which on this path is below the
      // band floor) and lands in the BAND after projection. Voxels projected to
      // solid stay solid (they are not lattice); voxels projected to void are not
      // printed. By construction every relative_density here is inside
      // [rho_lo, rho_hi], which is what the E5 band gate demands — so the gate
      // refusing this posture would mean the projection failed, and that is a
      // real refusal we want, not one to dodge.
      ms_posture.reset(new LatticePosture());
      ms_posture->topology = options.multiscale_topology;
      ms_posture->cell_size_mm = options.multiscale_floor_cell_mm;
      ms_posture->mask.assign(pd.size(), 0);
      ms_posture->relative_density.assign(pd.size(), 0.0);
      std::size_t posture_voxels = 0;
      for (std::size_t e = 0; e < pd.size(); ++e) {
        if (!ms_region.empty() && ms_region[e] == 0) continue;
        if (G.tags[e] == VoxelTag::Empty) continue;
        if (!(pd[e] > kIso)) continue;
        if (lattice_density_class(*ms_model, pd[e],
                                  options.multiscale_void_below,
                                  solid_above) != LatticeDensityClass::Band)
          continue;
        ms_posture->mask[e] = 1;
        ms_posture->relative_density[e] = pd[e];
        ++posture_voxels;
      }
      if (posture_voxels == 0) ms_posture.reset();  // nothing latticed: solid path
    } else {
      ms_posture.reset();
    }

    // ★ AND THE FROZEN REGION JOINS THE POSTURE (task 2026-08-13-lattice-as-a-
    // material). The certification must solve the object that will be PRINTED, and
    // a declared frozen region is printed as a lattice. Its voxels' DESIGN density
    // is 1.0 — they are frozen, fully occupied envelopes — so no threshold test
    // applies to them and none is made: they are latticed because the run declared
    // them so, at the relative density it declared, which is the same field the
    // optimiser's own compliance was evaluated with.
    //
    // Merged onto the multiscale posture rather than replacing it, so a run that
    // is BOTH multiscale and frozen-lattice certifies one composite object. When
    // multiscale is off this creates the posture, and that is the whole reason a
    // classic SIMP run can now certify a latticed frozen region at all.
    if (fl_latticed_voxels > 0) {
      if (ms_posture == nullptr) {
        ms_posture.reset(new LatticePosture());
        ms_posture->topology = options.frozen_lattice_topology;
        ms_posture->cell_size_mm = options.frozen_lattice_cell_mm;
        ms_posture->mask.assign(G.voxel_count(), 0);
        ms_posture->relative_density.assign(G.voxel_count(), 0.0);
      }
      for (std::size_t e = 0; e < fl_mask.size(); ++e) {
        if (!fl_mask[e]) continue;
        ms_posture->mask[e] = 1;
        ms_posture->relative_density[e] = fl_rho[e];
      }
      // ★ AND THE FITTED CELL GOES WITH IT. `analyze_fixed_design`'s
      // cells-per-member regime guard asks "how many cells across this member?",
      // and on a run whose regions were each fitted to their own thickness there
      // is no single right answer to ask it with. `LatticePosture::cell_size_field`
      // is exactly the SWEPT posture that question needs (handoff
      // 2026-08-01-lattice-cell-size-sweep) — each voxel judged at ITS OWN cell.
      // Without this the certificate would judge a 1.3 mm-cell region against the
      // run's 2 mm and report it out of regime when it is not.
      if (!fl_field.cell_mm.empty()) {
        if (ms_posture->cell_size_field.size() != G.voxel_count())
          ms_posture->cell_size_field.assign(G.voxel_count(),
                                             ms_posture->cell_size_mm);
        for (std::size_t e = 0; e < fl_mask.size(); ++e)
          if (fl_mask[e] && fl_field.cell_mm[e] > 0.0)
            ms_posture->cell_size_field[e] = fl_field.cell_mm[e];
      }
    }

    // CORE LIST item 42, option B — ONE PIECE: bridge what the design split before
    // anything below measures or certifies it, so every number includes the bridge.
    BridgeResult bridge;
    std::vector<BridgeHoldReport> bridge_holds;
    if (options.bridge_pieces) {
      std::vector<char> allowed(G.voxel_count(), 0);
      for (std::size_t i = 0; i < allowed.size(); ++i)
        allowed[i] = mask[i] == MaskValue::Active || mask[i] == MaskValue::FrozenSolid;
      // The bridge's floor (07:05): two walls thick where the job prints walls, else
      // the min feature.
      const double floor_mm = options.wall_loops > 0
                                  ? 2.0 * options.wall_loops * options.wall_line_width_mm
                                  : options.min_feature_mm;
      const int radius =
          std::max(1, static_cast<int>(std::lround(0.5 * floor_mm / G.spacing)));
      bridge = bridge_split_bodies(G, variant.optimization.physical_density, kIso,
                                   as_drawn_bodies, allowed, radius);
      bridge_holds = hold_bridges(
          G, variant.optimization.physical_density, kIso, bridge, allowed, loads,
          options.gravity * material.density_g_cm3 * G.spacing * G.spacing * G.spacing,
          options.gravity_direction, params, material, build_dir, opt, options.margin_stop,
          knockdown, part_solid);
    }
    const std::vector<double>& rho = variant.optimization.physical_density;

    // --- The CONNECTIVITY BELT ------------------------------------------------
    // (handoff 2026-07-23-gate-honesty-connectivity-rejection). Ask the converged
    // geometry the one question the margin cannot answer: is there any path of
    // PRINTED material from the anchor to the load? A severed design carries
    // nothing, so it measures NO stress, and no stress reads as an ENORMOUS margin
    // — the motivating run's severed rung measured 680.9 and was accepted and
    // exported on that basis (handoff 131 §evidence). The rung-infeasibility
    // fast-fail catches the SUSTAINED case mid-rung; this belt covers the window it
    // cannot see: a design that breaks LATE and then converges, whose compliance
    // never sits frozen at 100x its start for 5 iterations.
    //
    // Measured HERE (read-only on `rho`, before anything consumes this rung) so the
    // verdict governs BOTH the warm seed below and the acceptance gate further down;
    // it is the gate that acts on it, so no variant is ever certified without it.
    // Vacuously true when the run has no Load or no Fixture voxels (a self-weight
    // run tags no load faces), so a CONNECTED variant — every existing fixture —
    // takes exactly the pre-belt path to exactly the pre-belt verdict.
    const bool load_path_ok = load_path_connected(G, rho, kIso);
    // CORE LIST item 47 — the second connectivity fact: did this design let go of
    // an anchored piece the part as drawn joined to a load? Measured here for the
    // same reason as the belt: it governs the warm seed below AND the verdict.
    const LostAnchors lost_anchors =
        lost_anchored_pieces(G, as_drawn_bodies, printed_bodies(G, rho, kIso));
    const bool anchors_kept = lost_anchors.design_bodies.empty();

    // Handoff 110 (Part A) — carry this rung's CONVERGED density forward to seed
    // the next (lighter) rung when inheritance is on; otherwise clear the seed so
    // the next rung starts uniform (Part B only warm-starts rung 0). Copied HERE,
    // before `variant` is moved into result.evaluated below, since `rho` aliases
    // its density. With warm_start_inherit off this always clears to empty, so the
    // next rung's opt.initial_design is empty — the uniform, byte-identical path.
    //
    // A DISCONNECTED rung never seeds anything — handoff 131's rule (2) for the
    // same reason: seeding the next rung from a severed field propagates the
    // severance and buries the evidence of where it started. `warm_seed` is left
    // UNTOUCHED, so it still holds the last CONNECTED rung's density (or is empty).
    // With inheritance off it is empty either way, so this guard is inert there.
    // A rung that let go of an anchored piece (item 47) seeds nothing either.
    if (load_path_ok && anchors_kept)
      warm_seed = options.warm_start_inherit ? rho : std::vector<double>();

    // Handoff 114 — rung-BOUNDARY density snapshot: the converged physical field
    // of this (non-cancelled) rung. `rho` already carries the mask pins (it is
    // variant.optimization.physical_density). The last boundary emitted across the
    // ladder is the terminal design. Only fired when a sink is attached.
    if (options.on_density_snapshot) {
      DensitySnapshotEvent ev;
      ev.rung_index = rung;
      ev.rung_count = ladder.size();
      ev.iteration = variant.optimization.iterations;
      ev.boundary = true;
      ev.density = &rho;
      ev.grid = &G;
      ev.estimate = frame_estimate ? &frame_estimate : nullptr;
      options.on_density_snapshot(ev);
    }

    // The per-rung CERTIFICATION: ONE penalized solve on the converged density,
    // recovering the per-voxel von Mises / Cauchy-tensor / displacement fields,
    // printed mass, the support proxy, the worst-case margin, the §7 V3 suite and
    // the acceptance verdict. Extracted to analyze_fixed_design (handoff
    // 2026-07-26-constrained-smooth) so a standalone re-analysis of an edited /
    // smoothed mesh runs the IDENTICAL code: handed THIS variant's own converged
    // density (with the same grid/BCs/loads/params/solver/tolerance) it reproduces
    // every number below bit-for-bit — the correctness bar test_analyze_fixed_design
    // pins.
    //
    // Solver selection (handoff 073) and the cert tolerance / max-iterations flow
    // from `opt` exactly as the inline recovery block used them; default JacobiCG
    // keeps this byte-identical. B2 (draft quality): the certification solve ALWAYS
    // runs at the tight cg_tolerance — draft mode writes only cg_tolerance_loose —
    // asserted (not commented) so draft is structurally incapable of certifying a
    // stress margin on a loosened solve. load_path_ok is the connectivity belt
    // verdict measured above, on the converged density; analyze_fixed_design gates
    // on it so a severed rung is rejected however good its (meaningless) margin.
    assert(opt.cg_tolerance == kCertTol &&
           "draft quality: recovery/certification solve must use the tight "
           "tolerance");
    const std::unique_ptr<StressView> cert_view = drawn_stress_view(rho);
    // The certification's inputs (certify_on_domain: the code certify_design_on_domain
    // runs too, so a standalone certificate cannot drift from the rung's).
    DomainCertification cert_in;
    cert_in.grid = &G;
    cert_in.params = &params;
    cert_in.bcs = &B;
    cert_in.loads = &loads;
    cert_in.scenarios = &run_scenarios;
    cert_in.material = &material;
    cert_in.build_dir = build_dir;
    cert_in.cg_tolerance = opt.cg_tolerance;
    cert_in.cg_max_iterations = opt.cg_max_iterations;
    cert_in.solver = opt.solver;
    cert_in.margin_stop = options.margin_stop;
    cert_in.knockdown = &knockdown;
    cert_in.part_solid = part_solid;
    // *** THE GAP THIS TASK EXISTS TO CLOSE. *** Until now this argument was
    // an unconditional nullptr: the per-rung CERTIFICATION solved the design
    // as if every voxel were SOLID material, even on a job that was about to
    // be latticed. On a multiscale run that would certify a different object
    // than the one the optimizer built and the exporter will print — the same
    // loop/export disagreement the two-step failed on, moved one stage later.
    // So a multiscale variant hands the certification the posture it was
    // actually optimized under: the projected in-band voxels, each at its OWN
    // relative density, carrying the measured homogenized cubic tensor. The
    // gate's verdict logic and tolerance are untouched; it is given the right
    // object to apply them to.
    cert_in.lattice = ms_posture ? ms_posture.get() : nullptr;
    // The orientation ranking rides on THIS rung's certification solve
    // (handoff 2026-08-01-build-direction-separation). Per-rung, because
    // each rung is a different design and so has its own overhangs and its
    // own interlayer field — a ranking taken from one rung would not
    // describe the others. PR 266 measured the sweep at 0.1-0.4% of the
    // solve it rides on, so paying it per rung is a rounding error.
    // Disarmed by default => byte-identical.
    cert_in.score_orientations = score_orientations;
    cert_in.build_direction_inferred = resolve_build_direction_is_inferred(options);
    // AUTO-APPLY (handoff 2026-08-01-bake-build-orientation): when no build
    // direction was declared, the recommendation BECOMES this rung's
    // certified orientation and the export below is rotated onto it. Never
    // when the user declared one — resolve_bake_plan is what guarantees that.
    cert_in.auto_apply_orientation = bake_plan.auto_apply;
    // The printed-set threshold this run reads designs at (0.5 on every
    // classic run — byte-identical; below the band floor when multiscale).
    // A frozen-lattice run does NOT move it: a latticed frozen voxel's DESIGN
    // density is 1.0, so nothing about it needs the threshold lowered, and
    // lowering it would change how the ACTIVE set is read for no reason (bar
    // R6 — every instrument keeps reading one density per voxel).
    cert_in.iso = kIso;
    // ★ §1(c): gate on the measured strut bound over the latticed region, not
    // only on the solid region's margin. Armed only when this run actually
    // latticed something, so bar L1 stands everywhere else.
    cert_in.gate_on_strut_strength =
        fl_latticed_voxels > 0 && options.frozen_lattice_gate_on_strut_strength;
    // LOAD SCENARIOS (the reviewer's overnight ruling of 2026-10-26 03:45): every
    // scenario is certified on this rung's design; the WORST governs (its analysis is
    // the rung's, so every number below is the governing scenario's), and a scenario
    // whose weak springs (its OFF anchors) carry more than kScenarioUnheldShare of its
    // load is unheld: no path to its anchors, the rung is not accepted.
    std::vector<ScenarioReport> scenario_reports;
    std::vector<ScenarioFields> scenario_fields;  // every scenario's own (the views)
    std::string unheld_scenario;
    // The certification solve's own unheld load is judged from HERE, not from the
    // rung's start: the trajectory may have stepped back (the counter grew) and then
    // finished well.
    const long long load_unheld_before_cert = fea_matfree_load_unheld_count();
    ScenarioCertification cert = certify_on_domain(cert_in, rho, load_path_ok, cert_view.get());
    FixedDesignAnalysis fda = std::move(cert.governing);
    if (!run_scenarios.empty()) {
      scenario_reports = std::move(cert.reports);
      scenario_fields = std::move(cert.fields);
      unheld_scenario = std::move(cert.unheld);
    }

    // --- Handoff 2026-07-27-nonconvergence-rejection: CERTIFICATION NON-CONVERGENT ─
    // The trajectory converged to a connected design, but the CERTIFICATION solve —
    // stateless, cold, at the tight cg_tolerance — did not converge (PR 200 found a
    // real variant that does exactly this during re-certification). N2's rule is
    // absolute: the certification tolerance was NOT softened (analyze_fixed_design
    // asserts it), so a design the certification solve cannot resolve is REJECTED,
    // never certified. `fda.accepted` is forced false on this path, but we branch on
    // the flag directly and reject here — before reading ANY of fda's default/empty
    // fields as if they were measurements.
    //
    // Warm-start (N3): unlike the trajectory-non-convergent branch above, warm_seed
    // was ALREADY updated (a few lines up, gated on load_path_ok) with THIS rung's
    // converged, connected density — and it is left as-is. That is handoff 131's rule
    // exactly: warm_seed carries the last rung that produced a converged, connected
    // field, whether or not it was ultimately accepted (a too-weak rung seeds the next
    // one the same way). The certification solve failing does not make the trajectory
    // design a corpse: it converged, it is connected, and it is the right seed. What
    // does NOT seed is a rung whose TRAJECTORY could not be solved (handled above,
    // before this update). The two branches differ because the facts differ.
    if (fda.non_convergent) {
      variant.non_convergent = true;
      variant.accepted = false;

      // The trajectory converged, so `rho` is a real design: count its printed
      // voxels honestly (analyze returned early with printed_voxels == 0, so we do
      // NOT read that). This is the one geometry number we legitimately have.
      std::size_t printed_voxels_nc = 0;
      for (int k = 0; k < G.nz; ++k)
        for (int j = 0; j < G.ny; ++j)
          for (int i = 0; i < G.nx; ++i) {
            if (!G.solid(i, j, k)) continue;
            if (rho[G.index(i, j, k)] > kIso) ++printed_voxels_nc;
          }
      VariantReport& vr = variant.report;
      const double printed_fraction_nc =
          part_solid > 0.0
              ? static_cast<double>(printed_voxels_nc) / part_solid
              : 0.0;
      vr.volume_fraction = report_fraction(printed_fraction_nc);
      vr.printed_fraction = report_fraction(printed_fraction_nc);
      vr.accepted = false;
      vr.margin_required = options.margin_stop;
      vr.rejection_reason =
          fea_matfree_load_unheld_count() > load_unheld_before_cert
              ? kLoadUnheldReason
              : kRungNonConvergentReason;
      vr.failure_place = fea_take_failure_place();  // TO stage 5, section 7
      measure_added_material(rho, vr, growth_target_saturated);
      // No margin, stress, orientation or settings — the certification never
      // completed. The rejection_reason is the flag that says so.

      result.evaluated.push_back(std::move(variant));
      result.rung_infeasible.push_back(0);
      record_rung_convergence(true, fda.non_convergent_iteration,
                              fda.non_convergent_residual);
      record_draft_rung(draft_k, draft_gap, draft_escalated, draft_probe_flip, draft_probe_cg, draft_probe_tightmove);  // sentinel: non-convergent
      result.report.rejected.push_back(result.evaluated.back().report);
      assert(result.evaluated.size() <= ladder.size() &&
             "minimize_plastic: result.evaluated grew past its reserved capacity");
      continue;  // (3) ladder continues
    }

    variant.von_mises_field = std::move(fda.von_mises_field);
    variant.stress_tensor_field = std::move(fda.stress_tensor_field);
    variant.displacement_field = std::move(fda.displacement_field);
    variant.scenario_fields = std::move(scenario_fields);
    variant.mass_grams = fda.mass_grams;
    variant.support_volume_voxels = fda.support_volume_voxels;
    // The orientation RANKING for this rung (empty unless armed). Carried onto
    // the variant beside the numbers it was measured with; it is a
    // recommendation and nothing downstream may gate on it.
    variant.build_orientation = std::move(fda.build_orientation);
    // The orientation this rung is CERTIFIED in, and whether its exported mesh
    // carries it (handoff 2026-08-01-bake-build-orientation). `applied_build_dir`
    // is `build_dir` unless the orientation was chosen for the user; `bake`
    // comes from the ONE plan, so the file and this record cannot disagree.
    variant.applied_build_dir = fda.applied_build_dir;
    variant.build_direction_auto_applied = fda.build_direction_auto_applied;
    variant.export_baked = bake_plan.bake;
    const std::size_t printed_voxels = fda.printed_voxels;
    const double max_von_mises = fda.max_von_mises;
    const double max_interlayer = fda.max_interlayer_tension;

    // --- Two-basis volume reporting (handoff 104, resolving 102) --------------
    // TWO distinct quantities are reported, each answering ONE question, because on
    // a grayscale MMA field the two genuinely disagree and grow apart as the target
    // shrinks (MMA has no Heaviside projection — projection_supported(MMA)==false —
    // so the physical density is a ramp ~1 filter-radius wide, and a large
    // sub-threshold fringe carries real mass in Σρ but 0 in #{ρ>0.5}):
    //
    //  (1) variant.optimization.volume_fraction — the OPTIMIZER'S ACHIEVED fraction
    //      ("did the solve hit its volume target?"). NO-BOX path: the optimizer's
    //      continuous fraction Σρ/n_active over the active design set (== the part
    //      here: G==grid, and the only frozen voxels are the 1-voxel BC skin), which
    //      the volume constraint drives to the request — 0.6997/0.4997/0.2997 for
    //      0.7/0.5/0.3 (102's transcripts). It is simp_optimize's own value, left
    //      UNTOUCHED here: handoff 094 had overwritten it with the count basis (2)
    //      below, which silently redefined the cli_demo line-252 invariant to test
    //      the count instead of the achieved fraction; 104 reverts that. BOX path
    //      (080 whole-domain): the solve targets the Active ENVELOPE, so simp's raw
    //      fraction is not part-relative; 080's overwrite to printed_voxels/part_solid
    //      stands (the `part_relative` branch below) — the "same part-relative
    //      normalization handoff 080 established on the box path".
    //
    //  (2) printed_fraction — the PRINTED / thresholded count basis ("how much
    //      material actually prints?") = #{ρ>0.5}/part_solid, the SAME voxel count the
    //      reported mass is built from (mass = density·printed_voxels·voxel_volume
    //      /1000). Savings% (= 1 - printed_fraction) and mass are therefore two views
    //      of one count and can never disagree — this is handoff 094's fix, preserved
    //      exactly but moved to its own field. On the no-box path printed_voxels is the
    //      printed shape on the part grid; on the box add-material path it counts kept
    //      part + grown material, so the value can exceed 1 (net material added →
    //      negative savings), which is honest.
    //
    // Both bases, and why they diverge on gray MMA fields, are stated in
    // tests/fixtures/demo/expected_values.json and docs/handoffs/104.
    const double printed_fraction =
        part_solid > 0.0 ? static_cast<double>(printed_voxels) / part_solid : 0.0;
    if (part_relative && part_solid > 0.0)
      variant.optimization.volume_fraction = printed_fraction;

    // Worst-case stress margin (M5.2 locked definition) and the §7 V3 property
    // suite (M3.5), both computed inside analyze_fixed_design above.
    const StressMargin margin = fda.margin;
    variant.v3 = std::move(fda.v3);
    // The acceptance verdict, also decided inside analyze_fixed_design: gate on the
    // INFILL-ADJUSTED margin (margin_effective), rejected if the load path is
    // severed. The stored/displayed margin (vr.margin) stays the SOLID margin.
    // margin_ok is the margin test ALONE (no belt) — it decides whether the LADDER
    // stops (below), exactly the pre-belt condition on the pre-belt numbers.
    const double margin_effective = fda.margin_effective;
    const bool margin_ok = margin_effective >= options.margin_stop;
    variant.accepted = fda.accepted && anchors_kept;

    // Assemble this rung's report line (M5.2 / M5.2b).
    VariantReport& vr = variant.report;
    // (1) the optimizer's achieved fraction (continuous no-box; 080 part-relative
    // count on the box path — see the two-basis note above). (2) the printed/count
    // basis that savings% and mass share (handoff 104).
    vr.volume_fraction = variant.optimization.volume_fraction;
    vr.printed_fraction = printed_fraction;
    vr.contact_rounds = fda.contact_rounds;  // REAL BOLTS
    vr.contact_tangent_share = fda.contact_tangent_share;
    vr.contact_held_by_sliding = fda.contact_held_by_sliding;
    vr.contact_settled = fda.contact_settled;
    vr.contact_kept_last = fda.contact_kept_last;
    vr.contact_engaged = fda.contact_engaged;
    vr.contact_released = fda.contact_released;
    vr.contact_load_share = fda.contact_load_share;
    // Task 2026-08-03-growth-ladder — the HEADLINE on a growth run: how much
    // plastic this rung prints, how much of it is outside the imported part, and
    // whether the box could hold what the rung asked for. No-op on a reduction
    // ladder (the block stays unevaluated and unemitted).
    measure_added_material(rho, vr, growth_target_saturated);
    vr.max_stress_mpa = max_von_mises;
    vr.max_interlayer_tension_mpa = max_interlayer;
    vr.margin = margin;
    // `orientation` is the build direction IN THE FRAME OF THE EXPORTED MESH
    // (handoff 2026-08-01-bake-build-orientation). Un-baked: the model-frame
    // direction, exactly as before. Baked: +Z, because the exported vertices
    // were rotated so that is true of the file — and the model-frame direction
    // travels beside it so nothing is lost.
    vr.export_baked = variant.export_baked;
    vr.orientation_model = variant.applied_build_dir;
    vr.orientation = variant.export_baked ? Vec3{0.0, 0.0, 1.0}
                                          : variant.applied_build_dir;
    vr.settings = recommend_settings(rules, material.family, margin.worst_case,
                                     part_dim_mm);
    // Report-honesty (handoff: multigrid-coarsenability-padding): when the job
    // requested a SPARSE infill (< 100), the run gated the margin for THAT infill
    // (the knockdown below), so the report's slicer infill must ECHO the job's
    // infill — the value the part is actually printed at and that run_info.json
    // records — not the rules engine's margin-derived recommendation, which would
    // slice the part at a different infill than its accepted margin assumes. At
    // solid/unset infill (100) the knockdown is a no-op and the engine
    // recommendation stands, so this is byte-identical for every existing run.
    if (options.infill_percent < 100.0)
      vr.settings.infill_percent =
          static_cast<int>(std::lround(options.infill_percent));
    vr.min_feature_violations = variant.v3.min_feature_violations;
    vr.min_feature_warning =
        min_feature_warning_text(rules, variant.v3.min_feature_violations);

    // The acceptance verdict (variant.accepted) and margin_effective were computed
    // by analyze_fixed_design above. Carry the numbers behind the verdict on the
    // report line so a REJECTED rung reports its own margin-vs-required (not a
    // silent omission).
    vr.accepted = variant.accepted;
    vr.margin_required = options.margin_stop;
    vr.margin_effective = margin_effective;
    // REJECTION SPEAKS: a rejected line always names its cause. When BOTH tests
    // fail the CONNECTIVITY reason wins, because it is the more fundamental fact
    // and it tells the reader what the margin on that line is worth: a number
    // measured on a severed structure, whichever side of the threshold it landed.
    // A lost anchored piece (item 47) is the second connectivity fact: below the
    // belt, above the margin.
    if (!variant.accepted)
      vr.rejection_reason = !load_path_ok   ? std::string(kLoadPathNotConnectedReason)
                            : !anchors_kept ? std::string(kAnchorDetachedReason)
                            : !unheld_scenario.empty()
                                ? scenario_unheld_reason(unheld_scenario)
                            : fda.contact_held_by_sliding ? std::string(kAnchorsSlidingReason)
                                                          : std::string(kMarginBelowRequiredReason);

    // CORE LIST items 41 + 47 — the line's bodies: how many the file carries, the
    // specks dropped, and the anchored pieces let go of, named by the anchor faces
    // or regions whose own Fixture voxels they hold.
    vr.bodies_exported = variant.v3.bodies_exported;
    vr.specks_dropped = variant.v3.specks_dropped;
    vr.speck_voxels = variant.v3.speck_voxels;
    vr.speck_volume_mm3 = static_cast<double>(variant.v3.speck_voxels) * G.voxel_volume();
    vr.anchored_pieces_lost = static_cast<int>(lost_anchors.design_bodies.size());
    vr.lost_anchor_voxels = lost_anchors.voxels;
    if (!anchors_kept) {
      std::vector<char> lost_fixture(G.voxel_count(), 0);
      for (const std::size_t idx : lost_anchors.fixture_voxels) lost_fixture[idx] = 1;
      for (const MinimizePlasticOptions::AnchorVoxels& a : options.anchor_voxels) {
        bool hit = false;
        for (const std::size_t p : a.part_voxels) {
          const int pi = static_cast<int>(p % static_cast<std::size_t>(grid.nx));
          const int pj = static_cast<int>((p / static_cast<std::size_t>(grid.nx)) %
                                          static_cast<std::size_t>(grid.ny));
          const int pk = static_cast<int>(p / (static_cast<std::size_t>(grid.nx) *
                                               static_cast<std::size_t>(grid.ny)));
          if (lost_fixture[G.index(pi + domain.offset_i, pj + domain.offset_j,
                                   pk + domain.offset_k)]) {
            hit = true;
            break;
          }
        }
        if (!hit) continue;
        if (a.face_id >= 0) vr.lost_anchor_face_ids.push_back(a.face_id);
        if (a.region_id >= 0) vr.lost_anchor_region_ids.push_back(a.region_id);
      }
    }
    vr.bridges = bridge.bridges;
    vr.bridge_voxels = bridge.voxels;
    vr.bridge_holds = bridge_holds;
    // Release 29 (C, D, E) — what the export drops, decided once on the grid's bodies by
    // carrying_body_shells' own rule (dropped_bodies): the dropped list with its printed
    // grams on the version's own basis (analyze.cpp: the shell model under stage 2 with
    // no lattice, else the solid volume); for a job with keep regions, the pieces a kept
    // part alone joins and whether a kept part is loose.
    {
      const PrintedBodies pb = printed_bodies(G, variant.optimization.physical_density, kIso);
      const std::vector<char> dropped = dropped_bodies(pb);
      PieceGramsBasis basis;
      basis.material_density_g_cm3 = material.density_g_cm3;
      if (to_stage2_on() && fda.lattice_voxels == 0) {
        basis.shell = true;
        const double blen = std::sqrt(build_dir.x * build_dir.x + build_dir.y * build_dir.y +
                                      build_dir.z * build_dir.z);
        const bool along_z = blen > 0.0 && std::fabs(build_dir.z) > 0.99 * blen;
        const bool up = build_dir.z >= 0.0;
        const double skin_top =
            knockdown.top_skin_mm >= 0.0 ? knockdown.top_skin_mm : kStage2TopSkinMm;
        const double skin_bottom =
            knockdown.bottom_skin_mm >= 0.0 ? knockdown.bottom_skin_mm : kStage2BottomSkinMm;
        basis.wall_mm = knockdown.wall_thickness_mm;
        basis.top_mm = along_z ? (up ? skin_top : skin_bottom) : 0.0;
        basis.bottom_mm = along_z ? (up ? skin_bottom : skin_top) : 0.0;
        basis.infill_percent = knockdown.infill_percent;
      }
      PieceList dl = dropped_piece_list(G, pb, dropped, keep_mask, basis, 64);
      vr.dropped_pieces = std::move(dl.listed);
      vr.dropped_more_count = dl.more_count;
      vr.dropped_more_grams = dl.more_grams;
      vr.dropped_more_share = dl.more_share;
      if (!keep_mask.empty()) {
        vr.joined_by_kept_part = joined_by_kept_part(
            G, pb, dropped, keep_mask, original_part_voxels(grid, domain), basis, 64);
        variant.kept_part_loose = kept_part_loose(pb, keep_mask);
      }
      // A baked version's file is written rotated (export_variant_mesh): its pieces too.
      if (variant.export_baked && (!vr.dropped_pieces.empty() || !vr.joined_by_kept_part.empty())) {
        const BuildFrameRotation R = build_frame_rotation(variant.applied_build_dir);
        for (DroppedPiece& d : vr.dropped_pieces) piece_to_build_frame(d, R);
        for (DroppedPiece& d : vr.joined_by_kept_part) piece_to_build_frame(d, R);
      }
    }
    vr.scenarios = scenario_reports;  // LOAD SCENARIOS (empty when none)
    vr.bodies_reported = vr.bodies_exported > 1 || vr.specks_dropped > 0 ||
                         vr.anchored_pieces_lost > 0 || vr.bridges > 0 ||
                         !vr.dropped_pieces.empty() || !vr.joined_by_kept_part.empty();
    // Edge / corner-only joints in what prints: reported as fragile, not fixed.
    {
      FragileJoints fj = fragile_joints(G, variant.optimization.physical_density, kIso);
      vr.fragile_joints = fj.count;
      vr.fragile_joint_positions_mm = std::move(fj.positions_mm);
    }
    // TO rebuild stage 4, piece "pocket": a SOLID part's sealed pockets are
    // allowed and told (report line + one log line). A latticed job's are the
    // lattice pass's to refuse (to_run.inc), so nothing is written here for it.
    // Read on the field this line describes, at this run's printed threshold.
    if (stage4_on("pocket") && !options.pocket_lattice_posture &&
        !options.multiscale_lattice && !options.frozen_lattice) {
      std::vector<char> in_part(G.voxel_count(), 0);
      for (std::size_t q = 0; q < in_part.size(); ++q)
        in_part[q] = G.tags[q] != VoxelTag::Empty ? 1 : 0;
      const SealedPocketSummary sp =
          sealed_pocket_summary(G.nx, G.ny, G.nz, G.spacing,
                                variant.optimization.physical_density, kIso, in_part);
      if (sp.count > 0) {
        vr.sealed_pockets = sp.count;
        vr.sealed_pockets_volume_mm3 = sp.volume_mm3;
        vr.sealed_pockets_largest_mm3 = sp.largest_mm3;
        std::fprintf(stderr,
                     "[pocket] version vf %.2f: %lld sealed pocket(s), %.1f mm3 in all "
                     "(allowed in a solid part)\n",
                     variant.requested_volume_fraction, sp.count, sp.volume_mm3);
        std::fflush(stderr);
      }
    }
    // TO rebuild stage 4, piece "member": a NOTICE on an accepted version whose
    // thinnest member is under 8 voxels through (part_scale.hpp thin_member). It
    // changes nothing else: not the resolution, not the verdict.
    if (stage4_on("member") && variant.accepted) {
      const ThinMember tm = thin_member(G, variant.optimization.physical_density, kIso);
      if (!tm.resolved) {
        vr.thin_member_reported = true;
        vr.thin_member_mm = tm.thinnest_mm;
        vr.thin_member_voxels_through = tm.voxels_through;
        vr.thin_member_resolution_needed = tm.resolution_needed;
        std::fprintf(stderr,
                     "[member] version vf %.2f: thinnest member %.2f mm = %.1f voxels through "
                     "(8 needed); resolution %d would resolve it\n",
                     variant.requested_volume_fraction, tm.thinnest_mm, tm.voxels_through,
                     tm.resolution_needed);
        std::fflush(stderr);
      }
    }

    // ── WHY (handoff 2026-08-02-gate-diagnosis-recommendations) ───────────────
    // A POST-PASS, exactly like the build-orientation ranking: it runs AFTER
    // `variant.accepted` / `vr.margin_effective` above were sealed, it reads
    // them as INPUTS, and it writes ONLY to `vr.diagnosis`. It cannot move a
    // verdict — there is no assignment back to any gate field below this line.
    //
    // Every recommendation it emits was priced by gate_margin_effective, the
    // same expression the verdict came from. Off by default; production arms it
    // (configure_production_options), and with it off `vr.diagnosis.evaluated`
    // stays false and report.json is byte-for-byte what it was.
    if (options.gate_diagnosis) {
      GateDiagnosisInputs gd;
      gd.accepted = variant.accepted;
      gd.load_path_ok = load_path_ok;
      gd.margin_stop = options.margin_stop;
      gd.margin_effective = margin_effective;
      gd.margin = margin;
      gd.material = material;
      gd.material_name = material_name;
      gd.knockdown = knockdown;
      gd.max_von_mises = max_von_mises;
      gd.max_von_mises_effective = max_von_mises;  // default posture: unused
      gd.max_interlayer = max_interlayer;
      gd.infill_percent = options.infill_percent;
      gd.wall_loops = options.wall_loops;
      gd.wall_line_width_mm = options.wall_line_width_mm;
      gd.wall_line_width_outer_mm = options.wall_line_width_outer_mm;
      gd.min_feature_violations = vr.min_feature_violations;
      // 0 disables the min-feature binding entirely, which is the right reading
      // of an absent rules section ("no warning is configured").
      gd.min_feature_warning_threshold =
          rules.min_feature_warning.message_template.empty()
              ? 0
              : rules.min_feature_warning.threshold;
      gd.voxel_spacing_mm = G.spacing;
      gd.orientation = variant.build_orientation.evaluated
                           ? &variant.build_orientation
                           : nullptr;
      gd.materials = options.material_catalog;
      // A material swap only leaves the solved stress field alone when the
      // modulus is the ONLY thing that moves — true for a FORCE-driven linear
      // solve. A prescribed NON-ZERO displacement breaks that cancellation, so
      // the diagnosis is told and refuses to recommend a material swap.
      gd.poisson_locked = true;
      for (const DirichletBC& bc : bcs)
        if (bc.value != 0.0) { gd.poisson_locked = false; break; }
      gd.this_volume_fraction = vr.volume_fraction;
      for (const MinimizePlasticVariant& ev : result.evaluated) {
        GateSolvedRung r;
        r.volume_fraction = ev.report.volume_fraction;
        r.margin_effective = ev.report.margin_effective;
        r.accepted = ev.accepted;
        gd.solved_rungs.push_back(r);
      }
      // The width-aware posture's per-voxel population, so a candidate infill /
      // wall ring can be repriced exactly. Empty on the default (production)
      // path — analyze_fixed_design only fills them when width_aware is armed.
      gd.printed_von_mises = std::move(fda.gate_printed_von_mises);
      gd.printed_member_width_mm = std::move(fda.gate_printed_member_width_mm);
      // The RESOLUTION lever's one input. Measured only when the min-feature term
      // can actually bind (the strength gate passed and a warning is configured
      // and tripped) — the distance transform is O(cap · voxels) and no other
      // lever reads it, so no run pays for it speculatively.
      if (variant.accepted && gd.min_feature_warning_threshold > 0 &&
          vr.min_feature_violations >= gd.min_feature_warning_threshold) {
        const std::vector<double> thick =
            local_member_thickness_mm(G, rho, kIso, 32);
        double thinnest = std::numeric_limits<double>::infinity();
        for (std::size_t e = 0; e < thick.size(); ++e)
          if (rho[e] > kIso && thick[e] > 0.0 && thick[e] < thinnest)
            thinnest = thick[e];
        if (std::isfinite(thinnest)) gd.min_member_thickness_mm = thinnest;
      }
      vr.diagnosis = diagnose_gate(gd);
    }

    result.evaluated.push_back(std::move(variant));
    result.rung_infeasible.push_back(0);  // handoff 131 (aligned with `evaluated`)
    record_rung_convergence(false, 0, 0.0);  // analysed rung: solves converged
    record_draft_rung(draft_k, draft_gap, draft_escalated, draft_probe_flip, draft_probe_cg, draft_probe_tightmove);  // draft outcome (aligned)
    // Storage never reallocates (reserved to ladder.size() above), so the
    // references taken below stay valid for the whole run — see the reserve() note.
    assert(result.evaluated.size() <= ladder.size() &&
           "minimize_plastic: result.evaluated grew past its reserved capacity");

    if (result.evaluated.back().accepted) {
      result.report.variants.push_back(result.evaluated.back().report);
      // Progressive results: stream this accepted variant now, before optimizing
      // the next lighter rung. This hands the callback (bridge to_optimize_variant)
      // a REFERENCE to the variant living inside result.evaluated, which reads its
      // keyframe-mesh vector and displacement field. That is safe ONLY because
      // result.evaluated is reserved to its final size up front and so never
      // reallocates: without the reserve, a later rung's push_back that grew the
      // vector past capacity would reallocate and free the block a streamed
      // reference pointed into (ASan heap-buffer-overflow, read-after-realloc),
      // surfacing downstream as empty keyframeMeshes / displacementField.
      // The second argument is `result.evaluated` itself — the live container, so
      // a caller needing every rung so far reads it fresh rather than holding
      // pointers across calls (see MinimizePlasticOptions::on_variant).
      if (options.on_variant)
        options.on_variant(result.evaluated.back(), result.evaluated);

      // M7.anchor-integrity (FIX 2): the ladder FLOOR. Once an accepted rung
      // already clears the comfort floor, stop — do NOT keep stripping toward the
      // lightest rung just because the part could survive there. The comparison
      // uses `margin_effective` — the SAME infill-adjusted margin the acceptance
      // gate above uses (the width-aware composite when armed, else the scalar
      // worst_case·infill_knockdown), so the floor and the ceiling stay on one
      // scale (byte-identical to the pre-width test on the default path, where
      // margin_effective == worst_case·infill_knockdown). Disabled by default
      // (margin_floor_multiple == +infinity): the RHS is +infinity (or NaN when
      // margin_stop == 0), so the test is false for every finite margin and the
      // walk is byte-identical to the pre-M7.anchor-integrity ladder.
      if (margin_effective >=
          options.margin_floor_multiple * options.margin_stop) {
        result.stopped_on_floor = true;
        break;
      }
    } else {
      // A rejected rung is NOT dropped from the report — record it in
      // report.rejected (accepted=false, with its margin_effective vs
      // margin_required AND its rejection_reason) so the gate rejection is
      // reported, not a silent lie of absence.
      result.report.rejected.push_back(result.evaluated.back().report);
      // WHETHER THE LADDER STOPS is decided by the MARGIN TEST ALONE — exactly the
      // pre-belt condition, on exactly the pre-belt numbers. Strength is monotone in
      // the ladder direction, so once a rung falls under margin_stop no lighter rung
      // can pass and the walk ends; that is true whether or not the rung was also
      // severed, so the belt never suppresses a margin stop (a rung failing both
      // tests still ends the ladder, and its report line names the connectivity
      // failure as the reason it cannot be built).
      //
      // A rung rejected ONLY by the belt does NOT stop the walk. Severance is not a
      // strength verdict and is NOT monotone: each rung is optimized independently,
      // so it is a failure of THIS carve, and a lighter rung can perfectly well
      // converge to a connected topology. Measured on the 8x3x8 L-bracket
      // (test_warm_start_integration's fixture): rung 0 at vf 0.68 comes out SEVERED
      // while rungs 1 and 2 at 0.52 and 0.38 are connected and accepted. Stopping at
      // rung 0 there would return the user NOTHING while two good variants existed.
      // This mirrors an INFEASIBLE rung (handoff 131 rule (3)); like it, the walk
      // continues from the last CONNECTED design (the warm-seed guard above).
      if (!margin_ok) {
        result.stopped_on_margin = true;
        break;
      }
      continue;
    }
  }

  // CORE LIST item 40 — on a run where some rung's target clamped to the floor,
  // EVERY line says what it asked for beside what it got (Q40a: only such runs, so
  // every other document keeps its bytes). The copies in report.variants /
  // report.rejected were taken during the walk, so they are marked too.
  if (result.report.frozen_share.evaluated) {
    for (MinimizePlasticVariant& v : result.evaluated) v.report.request_reported = true;
    for (VariantReport& r : result.report.variants) r.request_reported = true;
    for (VariantReport& r : result.report.rejected) r.request_reported = true;
  }

  // Finalize the multigrid-usage report: MG "ran" for the run iff it carried the
  // majority of the optimize solves (see the tally note above). mg_levels is the
  // hierarchy depth observed on those MG solves (0 when MG did not carry the run).
  result.used_multigrid =
      total_solve_count > 0 && 2 * mg_solve_count >= total_solve_count;
  result.mg_levels = result.used_multigrid ? observed_mg_levels : 0;
  result.mg_hierarchy_ever_built = mg_hierarchy_ever_built;

  return result;
}

}  // namespace topopt
