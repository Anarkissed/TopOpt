// plsm.cpp — THE PARAMETRIC LEVEL-SET OPTIMISER, on the production path.
//
// See plsm.hpp for what this is and why it exists. This file is the loop; the
// basis, the field kernel and the coefficient-space MMA step are in
// `topopt/plsm_basis.hpp`, `topopt/plsm_kernel.hpp` and `topopt/plsm_mma.hpp` —
// the SAME headers `plsm_probe` and `levelset_probe --plsm` use, so there is one
// implementation of the representation in the repository and not two.
//
// ★ WHAT IS CARRIED ACROSS FROM PR 324's ARM 2, AND WHAT IS NOT.
//
// CARRIED: the seed fit, the volume offset added to EVERY COEFFICIENT (so phi
// stays inside the span of the basis), the surface-delta shape derivative, the
// delta-weighted multiplier, the projection onto the basis by one transpose
// apply, MMA on the coefficients with the move limit DERIVED from interface
// motion, and the approximate re-initialisation. Each of those is a measured
// decision in that handoff's §6 and §9; none is re-decided here.
//
// NOT CARRIED, and each says why at its site: the Hamilton-Jacobi advection (the
// coefficient step IS the motion), the Hilbertian extension (a no-op under MMA —
// PR 324 measured it matching the control to twelve digits, because MMA consumes
// SENSITIVITIES and the extension produces a DESCENT DIRECTION), and the hard
// stamp of the frozen mask (S1(b): it is a smooth boolean, mandatorily).
//
// ★ TWO THINGS ARE DELIBERATELY DIFFERENT FROM THE PROBE, because production has
// a contract the probe does not:
//
//   (1) THE VOLUME CONSTRAINT IS SIMP'S. The probe targets `rung * part_solid`
//       over every non-Empty voxel. `simp_optimize`'s mask-aware overload targets
//       `volume_fraction * n_active` over the ACTIVE set, with the frozen solid
//       outside the budget. A ladder rung has to mean the same thing on both
//       paths or the ladder is comparing two different requests, so this file
//       uses simp's.
//
//   (2) THE FROZEN VOID IS THE KEEP-OUTS, NOT THE EMPTY SPACE. PR 324's boolean
//       put Empty voxels into the frozen-VOID distance, which pulls the ersatz
//       down to 0.74 in the part's own outermost solid layer and moves the
//       exported skin inward by ~0.2 voxels — a CAD-error cost with nothing to
//       buy. Empty is not a keep-out the optimiser must respect; it is OUTSIDE
//       THE DOMAIN, contributes no element, and every other path in this
//       repository writes 0 there. So it is 0 here too, and the smooth boolean
//       governs the sets that are genuinely INSIDE the domain and frozen: the
//       load pad, the anchor, the face protection, the clearances and any
//       design-box keep-out.

#include "topopt/plsm.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "topopt/level_surface.hpp"
#include "topopt/plsm_frac.hpp"
#include "topopt/plsm_kernel.hpp"
#include "topopt/plsm_mma.hpp"
#include "topopt/plsm_topology.hpp"
#include "topopt/to_stage_switch.hpp"

namespace topopt {
namespace {

double steady_s() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// ── ★★ THE TWO COMPLIANCE WEIGHTS, AND WHY THE DEFAULT CHANGED ─────────────
//
// The measure (`delta`) says WHERE the boundary moves; the weight says WHAT THAT
// COSTS. They are separate choices and only one of them was ever verified.
//
// `energy_from` is the CONTINUUM one: the strain-energy density `q E0` that the
// classical shape derivative integrates, recovered from core's `dcompliance`.
// It is correct when material appears across the interface as a 0 -> 1 JUMP —
// which is the continuum picture, and which is also the DISCRETE picture when
// the stiffness law is linear. GridapTopOpt's is: E(rho) = rho E0, p = 1.
//
// ★★ PRODUCTION'S IS NOT. The trajectory runs SIMP at penalty p = 3, so the
// derivative of the ersatz compliance the solver actually minimises is
//
//     dC/dalpha_i = SUM_v (dC/drho_v) (1 - rho_min) d f_v/d alpha_i
//
// and the continuum weight differs from it by a per-voxel factor
// `p (1 - rho_min) rho_v^(p-1)` — about 0.75 at rho = 0.5, and VARYING across
// the band, so it is not even a constant rescaling a step size could absorb.
//
// ★★ R2 MEASURED IT AND IT IS LARGE: on this part the continuum weight
// finite-differences at +56.0% and +45.0% on two random directions, FLAT to five
// digits across a factor of ten in step size, while the discrete weight reads
// −0.31% and +0.97% on the same directions and the same solves. Flatness is what
// makes it a gradient error rather than noise — the criterion PR 327 established
// for the `|grad phi|` defect, applied to the other half of the same expression.
//
// ★ AND SINGLE COEFFICIENTS DO NOT SHOW IT: the continuum weight reads 6-7%
// there against the discrete form's 1.5-1.8%. This is the same trap PR 327's
// sub-cell-psi ablation fell into — a single-coefficient check would have passed
// it. Only a general direction, where many knots combine over the band, separates
// the two.
//
// So `PlsmSensWeight::Discrete` is the default and `Continuum` is kept reachable,
// because it is what PR 324/325/326/327 and the shipped `--plsm` mode all ran and
// the control arm has to be able to reproduce it exactly.
double energy_from(double dc, double rho, double p, double e0) {
  const double r = std::max(rho, 0.1);
  return -dc / (p * std::pow(r, p - 1.0) * e0);
}

// The DISCRETE weight: the derivative of the ACTUAL stiffness law. `dc` is
// `dC/drho_v` as core computes it, and `rho = rho_min + (1 - rho_min) * f_v`, so
// `drho/df = 1 - rho_min`. The sign is flipped for the same reason
// `energy_from`'s is — the scatter's convention is that a POSITIVE weight is
// material coming IN.
double discrete_weight_from(double dc, double rho_min) {
  return -dc * (1.0 - rho_min);
}

PlsmBasisKind parse_basis(const std::string& s) {
  PlsmBasisKind b;
  if (plsm_parse_basis(s, b)) return b;
  throw std::invalid_argument(
      "plsm_optimize: basis must be \"gaussian\", \"wendland\", \"wendland_c4\" or "
      "\"bspline\", got \"" + s + "\"");
}

// ── TO rebuild stage 3: THE FUNCTION CARRIED ACROSS THE DRAWN FACES ─────────
//
// Outside the part (Empty voxels) nothing acts on phi -- no density, no
// sensitivity -- so before this its zero set floated in the band between the
// last part voxel and the drawn face, a smoothed copy of the voxel staircase.
// The print surface is now phi cut by the drawn part, so phi there must carry the
// design's own decision out to the face: each Empty voxel within `layers` of the
// part takes the value of its nearest part voxel (breadth-first, six neighbours,
// in index order, so it is the same every run) before the re-distance and the
// fit. Where the design keeps the skin the solid now reaches past the drawn face
// and the cut makes the face; where it cuts, the wall runs on through the face.
void extend_into_empty(const VoxelGrid& grid, std::vector<double>& phi, int layers) {
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  const std::size_t n = grid.voxel_count();
  std::vector<int> depth(n, -1);
  std::vector<std::size_t> front, next;
  for (std::size_t v = 0; v < n; ++v)
    if (grid.tags[v] != VoxelTag::Empty) {
      depth[v] = 0;
      front.push_back(v);
    }
  for (int d = 1; d <= layers && !front.empty(); ++d) {
    next.clear();
    for (std::size_t v : front) {
      const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
      const int nb[6][3] = {{i - 1, j, k}, {i + 1, j, k}, {i, j - 1, k},
                            {i, j + 1, k}, {i, j, k - 1}, {i, j, k + 1}};
      for (const auto& q : nb) {
        if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[0] >= nx || q[1] >= ny || q[2] >= nz) continue;
        const std::size_t u = plsm_at(nx, ny, q[0], q[1], q[2]);
        if (depth[u] >= 0) continue;
        depth[u] = d;
        phi[u] = phi[v];
        next.push_back(u);
      }
    }
    std::sort(next.begin(), next.end());
    front.swap(next);
  }
}

}  // namespace

// ── THE PRODUCTION KNOT LATTICE ─────────────────────────────────────────────
//
// ★ R4 — PER AXIS, AND NOT A MINIMUM OVER THEM. The rule is stated as a rule and
// not as a number, because the number that ships has to follow the grid: a job
// at resolution 192 has voxels 1.5x smaller and a spacing of "2 voxels" would be
// a 1.5x finer FEATURE SCALE at the same nominal setting, which is not what a
// production default should mean.
//
// THE RULE: the knot spacing is a LENGTH — the smallest structure the basis can
// express — held at kPlsmKnotMm millimetres, converted to voxels on each axis
// through that axis's own spacing, and floored at 2 voxels so the basis can
// never out-resolve the lattice its ersatz is sampled on. The voxels are cubic,
// so the three numbers come out equal on every grid this repository makes; they
// are carried separately anyway, because the day a non-cubic voxel exists the
// rule must not silently start reading one axis.
//
// ★ NOTHING HERE TAKES A MINIMUM OR A MAXIMUM OVER THE AXES. That is the trap
// PR 323 lost a day to (GridapTopOpt's alpha rule reads `minimum(el_size)` and
// sized a regularity length for a 31³ mesh on his 128 x 31 x 118 slab) and the
// one PR 324 reproduced on purpose to measure. A rule keyed to the EXTENT of the
// thin axis would give 1 voxel on a 128 x 8 x 118 slab and blow the coefficient
// count past the voxel count; a rule keyed to the SPACING cannot, because the
// spacing is a property of the voxel and not of the part's aspect ratio.
//
// The VALUE — 3.4 mm, two voxels at his production resolution — is the S2
// frontier's chosen point. See the task handoff for the four lattices it was
// chosen from and what each cost on carved roughness, margin and mass.
namespace {
constexpr double kPlsmKnotMm = 3.410558;  // = 2 x 1.705279 mm, his voxel
constexpr double kPlsmKnotMinVoxels = 2.0;
}  // namespace

PlsmKnots plsm_knots_for_grid(const VoxelGrid& grid) {
  const double h = grid.spacing;
  const double per_axis =
      h > 0.0 ? std::max(kPlsmKnotMinVoxels, kPlsmKnotMm / h) : kPlsmKnotMinVoxels;
  PlsmKnots k;
  k.dx = per_axis;
  k.dy = per_axis;
  k.dz = per_axis;
  return k;
}

// ── THE FROZEN SET AS A SMOOTH BOOLEAN ──────────────────────────────────────
PlsmFrozenBoolean plsm_build_frozen_boolean(const VoxelGrid& grid,
                                            const DesignMask& effective,
                                            int sweeps) {
  const std::size_t n = grid.voxel_count();
  if (effective.size() != n)
    throw std::invalid_argument(
        "plsm_build_frozen_boolean: mask size != voxel_count");
  PlsmFrozenBoolean fb;
  fb.phi_solid.assign(n, 0.0);
  fb.phi_void.assign(n, 0.0);
  const double h = grid.spacing;
  fb.spacing_mm = h;
  for (std::size_t v = 0; v < n; ++v) {
    const bool empty = grid.tags[v] == VoxelTag::Empty;
    const bool solid = !empty && effective[v] == MaskValue::FrozenSolid;
    // ★ EMPTY IS NOT A KEEP-OUT (see the file header). A voxel outside the part
    // contributes no element and is written 0 unconditionally below; folding it
    // into the void distance would carve the part's own skin for nothing.
    const bool keepout = !empty && effective[v] == MaskValue::FrozenVoid;
    // Half a voxel is the only defensible signed distance for a cell-centred
    // indicator: the boundary runs through the shared face.
    fb.phi_solid[v] = solid ? -0.5 * h : 0.5 * h;
    fb.phi_void[v] = keepout ? -0.5 * h : 0.5 * h;
    if (solid) ++fb.n_solid;
    if (keepout) ++fb.n_void;
    if (!empty && effective[v] == MaskValue::Active) ++fb.n_active;
  }
  // The SAME reinitialisation the optimiser's own re-fit uses, so the frozen
  // boundary and the design boundary are described by one distance function and
  // not by two conventions.
  plsm_reinitialise(grid.nx, grid.ny, grid.nz, fb.phi_solid, h, sweeps, false);
  if (fb.n_void > 0)
    plsm_reinitialise(grid.nx, grid.ny, grid.nz, fb.phi_void, h, sweeps, false);
  return fb;
}

double plsm_frozen_floor_occupancy(const PlsmFrozenBoolean& fb, double eta_voxels) {
  if (fb.n_solid == 0) return 1.0;  // nothing frozen: the guarantee is vacuous
  // phi_eff <= phi_solid at every frozen-solid voxel BY CONSTRUCTION (it is a
  // `min`), so the worst case is the LARGEST phi_solid over that set — the
  // shallowest frozen voxel — and the floor is H_eta of its negation.
  double worst = -std::numeric_limits<double>::infinity();
  for (std::size_t v = 0; v < fb.phi_solid.size(); ++v)
    if (fb.phi_solid[v] < 0.0) worst = std::max(worst, fb.phi_solid[v]);
  if (!(worst > -std::numeric_limits<double>::infinity())) return 1.0;
  // `worst` and eta are both in the field's own length unit (mm): the distances
  // were built with the grid spacing, so eta_voxels converts through it.
  return plsm_heaviside(-worst, eta_voxels * fb.spacing_mm);
}

namespace {

// CALM SURFACE AUTO helpers. A box dilation of a 0/1 voxel field by r_a voxels per
// axis, and a box maximum of a field by r voxels per axis; one serial pass per axis.
std::vector<unsigned char> calm_box_dilate(int nx, int ny, int nz, std::vector<unsigned char> f,
                                           const int r[3]) {
  const int dims[3] = {nx, ny, nz};
  const std::size_t st[3] = {1, static_cast<std::size_t>(nx),
                             static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)};
  for (int ax = 0; ax < 3; ++ax) {
    if (r[ax] <= 0) continue;
    const int len = dims[ax];
    const std::size_t s = st[ax];
    std::vector<unsigned char> g(f.size(), 0);
    std::vector<int> pre(static_cast<std::size_t>(len) + 1, 0);
    for (std::size_t v0 = 0; v0 < f.size(); ++v0) {
      if ((v0 / s) % static_cast<std::size_t>(len) != 0) continue;  // a line's start
      for (int i = 0; i < len; ++i)
        pre[static_cast<std::size_t>(i) + 1] = pre[static_cast<std::size_t>(i)] + (f[v0 + i * s] ? 1 : 0);
      for (int i = 0; i < len; ++i) {
        const int lo = std::max(0, i - r[ax]), hi = std::min(len - 1, i + r[ax]);
        g[v0 + i * s] = pre[static_cast<std::size_t>(hi) + 1] - pre[static_cast<std::size_t>(lo)] > 0;
      }
    }
    f.swap(g);
  }
  return f;
}

std::vector<double> calm_box_max(int nx, int ny, int nz, std::vector<double> f, int r) {
  const int dims[3] = {nx, ny, nz};
  const std::size_t st[3] = {1, static_cast<std::size_t>(nx),
                             static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)};
  for (int ax = 0; ax < 3; ++ax) {
    const int len = dims[ax];
    const std::size_t s = st[ax];
    std::vector<double> g(f.size(), 0.0);
    for (std::size_t v0 = 0; v0 < f.size(); ++v0) {
      if ((v0 / s) % static_cast<std::size_t>(len) != 0) continue;
      for (int i = 0; i < len; ++i) {
        double m = f[v0 + i * s];
        for (int j = std::max(0, i - r); j <= std::min(len - 1, i + r); ++j)
          m = std::max(m, f[v0 + j * s]);
        g[v0 + i * s] = m;
      }
    }
    f.swap(g);
  }
  return f;
}

// STAGE 7 STEP 10b (PlsmOptions::map_reuse): how far the shape has moved since `then`, in cubes: the volume
// between the two shapes (the design cells' occupancy) over the skin area (its total variation, |grad f| by
// central differences, one-sided at the grid's edge), on the design cells: the settle stop's measure of a
// round's move, here against the shape the coarse map was built on.
double plsm_map_move_cubes(const VoxelGrid& grid, const DesignMask& eff, int nx, int ny, int nz,
                           const std::vector<double>& occ, const std::vector<double>& then) {
  const std::size_t sy = static_cast<std::size_t>(nx),
                    sz = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
  double moved_cells = 0.0, tv = 0.0;
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        const std::size_t v = plsm_at(nx, ny, i, j, k);
        if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
        moved_cells += std::fabs(occ[v] - then[v]);
        const double gx = (occ[i + 1 < nx ? v + 1 : v] - occ[i > 0 ? v - 1 : v]) /
                          ((i + 1 < nx ? 1.0 : 0.0) + (i > 0 ? 1.0 : 0.0));
        const double gy = (occ[j + 1 < ny ? v + sy : v] - occ[j > 0 ? v - sy : v]) /
                          ((j + 1 < ny ? 1.0 : 0.0) + (j > 0 ? 1.0 : 0.0));
        const double gz = (occ[k + 1 < nz ? v + sz : v] - occ[k > 0 ? v - sz : v]) /
                          ((k + 1 < nz ? 1.0 : 0.0) + (k > 0 ? 1.0 : 0.0));
        tv += std::sqrt(gx * gx + gy * gy + gz * gz);
      }
  return tv > 0.0 ? moved_cells / tv : 0.0;
}

}  // namespace

std::vector<double> plsm_design_skin_distance(const VoxelGrid& grid, const std::vector<char>& design,
                                              const std::vector<double>& phi, double clamp, int sweeps) {
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  const std::size_t n = grid.voxel_count();
  if (design.size() != n || phi.size() != n)
    throw std::invalid_argument("plsm_design_skin_distance: design and phi must match the grid");
  // Each voxel that is not a design voxel takes its nearest design voxel's value (breadth-first, six
  // neighbours, in index order: the same every run), as extend_into_empty carries phi across the drawn
  // faces before the re-fit; so the only crossings are the design cells' skin (and its carry).
  std::vector<double> ext = phi;
  std::vector<char> done(n, 0);
  std::vector<std::size_t> front, next;
  for (std::size_t v = 0; v < n; ++v)
    if (design[v] != 0) {
      done[v] = 1;
      front.push_back(v);
    }
  while (!front.empty()) {
    next.clear();
    for (std::size_t v : front) {
      const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
      const int nb[6][3] = {{i - 1, j, k}, {i + 1, j, k}, {i, j - 1, k},
                            {i, j + 1, k}, {i, j, k - 1}, {i, j, k + 1}};
      for (const auto& q : nb) {
        if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[0] >= nx || q[1] >= ny || q[2] >= nz) continue;
        const std::size_t u = plsm_at(nx, ny, q[0], q[1], q[2]);
        if (done[u]) continue;
        done[u] = 1;
        ext[u] = ext[v];
        next.push_back(u);
      }
    }
    std::sort(next.begin(), next.end());
    front.swap(next);
  }
  plsm_reinitialise(nx, ny, nz, ext, grid.spacing, sweeps, false);
  for (double& x : ext) x = std::max(-clamp, std::min(clamp, x));
  return ext;
}

double plsm_calm_skin(int nx, int ny, int nz, double h, const std::vector<double>& phi,
                      const std::vector<unsigned char>& in, double l, double vstar,
                      double eps, std::vector<double>* dS_dphi,
                      const std::vector<double>* weight) {
  const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) *
                        static_cast<std::size_t>(nz);
  if (phi.size() != n || in.size() != n || !(h > 0.0) || !(eps > 0.0) || !(vstar > 0.0) ||
      !(l > 0.0))
    throw std::invalid_argument("plsm_calm_skin: a size or a scale is wrong");
  if (weight != nullptr && weight->size() != n)
    throw std::invalid_argument("plsm_calm_skin: the weight's size is wrong");
  if (dS_dphi) dS_dphi->assign(n, 0.0);
  constexpr double kPi = 3.14159265358979323846;
  const double k = l / vstar;
  const std::size_t sx = 1, sy = static_cast<std::size_t>(nx),
                    sz = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
  const double i2h = 1.0 / (2.0 * h);
  double sum = 0.0;
  for (int z = 1; z + 1 < nz; ++z)
    for (int y = 1; y + 1 < ny; ++y)
      for (int x = 1; x + 1 < nx; ++x) {
        const std::size_t v = static_cast<std::size_t>(x) + sy * static_cast<std::size_t>(y) +
                              sz * static_cast<std::size_t>(z);
        if (!in[v]) continue;
        const double wv = weight != nullptr ? (*weight)[v] : 1.0;
        if (!(wv > 0.0)) continue;
        const double gx = (phi[v + sx] - phi[v - sx]) * i2h;
        const double gy = (phi[v + sy] - phi[v - sy]) * i2h;
        const double gz = (phi[v + sz] - phi[v - sz]) * i2h;
        const double g = std::sqrt(gx * gx + gy * gy + gz * gz);
        if (!(g > 1e-12)) continue;
        const double d = phi[v] / g;
        if (!(std::fabs(d) < eps)) continue;
        sum += wv * (1.0 + std::cos(kPi * d / eps)) / (2.0 * eps);
        if (dS_dphi) {
          std::vector<double>& w = *dS_dphi;
          // k * delta'(d), then d = phi_v / g: d(d)/dphi_v = 1/g directly, and
          // d(d)/dg = -phi_v / g^2 with dg/dphi_(v +- a) = +- g_a / (2 h g).
          const double dd = wv * k * (-(kPi / (2.0 * eps * eps)) * std::sin(kPi * d / eps));
          w[v] += dd / g;
          const double c = dd * (-phi[v] / (g * g)) / g * i2h;
          w[v + sx] += c * gx;
          w[v - sx] -= c * gx;
          w[v + sy] += c * gy;
          w[v - sy] -= c * gy;
          w[v + sz] += c * gz;
          w[v - sz] -= c * gz;
        }
      }
  return k * sum;
}

// ── SMOOTH THE PUSH (stage 7, the smooth carve, stage 4, placement P1) ───────────
// (I - len^2 Laplacian) v = f on the cubes with in[v] set, the Laplacian the 6-neighbour one
// between two such cubes only (no flow to any other cube: a zero-flux wall at every drawn,
// kept, frozen or empty cube); f is replaced by v there and left as it is elsewhere. The
// matrix is symmetric positive definite, so conjugate gradients with its diagonal; f is the
// first guess. Every sum is serial and every product writes its own entry, so the result is
// the same at any thread count.
struct PushSmoothInfo {
  int iterations = 0;
  double rel_residual = 0.0;
};
static PushSmoothInfo push_smooth(int nx, int ny, int nz, double h, double len_mm,
                                  const std::vector<unsigned char>& in, std::vector<double>& f,
                                  int threads) {
  PushSmoothInfo info;
  const std::size_t n = f.size();
  const double c = (len_mm * len_mm) / (h * h);
  const std::size_t sy = static_cast<std::size_t>(nx);
  const std::size_t sz = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
  auto apply = [&](const std::vector<double>& x, std::vector<double>& y) {
    plsm_parallel_for(n, threads, [&](std::size_t v) {
      if (!in[v]) {
        y[v] = 0.0;
        return;
      }
      const int i = static_cast<int>(v % sy);
      const int j = static_cast<int>((v / sy) % static_cast<std::size_t>(ny));
      const int k = static_cast<int>(v / sz);
      const double xv = x[v];
      double s = 0.0;
      if (i > 0 && in[v - 1]) s += xv - x[v - 1];
      if (i + 1 < nx && in[v + 1]) s += xv - x[v + 1];
      if (j > 0 && in[v - sy]) s += xv - x[v - sy];
      if (j + 1 < ny && in[v + sy]) s += xv - x[v + sy];
      if (k > 0 && in[v - sz]) s += xv - x[v - sz];
      if (k + 1 < nz && in[v + sz]) s += xv - x[v + sz];
      y[v] = xv + c * s;
    });
  };
  std::vector<double> diag(n, 1.0);
  plsm_parallel_for(n, threads, [&](std::size_t v) {
    if (!in[v]) return;
    const int i = static_cast<int>(v % sy);
    const int j = static_cast<int>((v / sy) % static_cast<std::size_t>(ny));
    const int k = static_cast<int>(v / sz);
    int d = 0;
    if (i > 0 && in[v - 1]) ++d;
    if (i + 1 < nx && in[v + 1]) ++d;
    if (j > 0 && in[v - sy]) ++d;
    if (j + 1 < ny && in[v + sy]) ++d;
    if (k > 0 && in[v - sz]) ++d;
    if (k + 1 < nz && in[v + sz]) ++d;
    diag[v] = 1.0 + c * static_cast<double>(d);
  });
  auto dot = [&](const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0.0;
    for (std::size_t v = 0; v < n; ++v)
      if (in[v]) s += a[v] * b[v];
    return s;
  };
  const double fn = std::sqrt(dot(f, f));
  if (!(fn > 0.0)) return info;
  std::vector<double> x = f, r(n, 0.0), z(n, 0.0), p(n, 0.0), q(n, 0.0);
  apply(x, q);
  for (std::size_t v = 0; v < n; ++v)
    if (in[v]) r[v] = f[v] - q[v];
  for (std::size_t v = 0; v < n; ++v)
    if (in[v]) p[v] = z[v] = r[v] / diag[v];
  double rz = dot(r, z);
  double rn = std::sqrt(dot(r, r));
  int it = 0;
  for (; it < 2000 && rn > 1e-8 * fn; ++it) {
    apply(p, q);
    const double pq = dot(p, q);
    if (!(pq > 0.0)) break;
    const double a = rz / pq;
    for (std::size_t v = 0; v < n; ++v)
      if (in[v]) {
        x[v] += a * p[v];
        r[v] -= a * q[v];
      }
    rn = std::sqrt(dot(r, r));
    for (std::size_t v = 0; v < n; ++v)
      if (in[v]) z[v] = r[v] / diag[v];
    const double rz1 = dot(r, z);
    const double b = rz1 / rz;
    rz = rz1;
    for (std::size_t v = 0; v < n; ++v)
      if (in[v]) p[v] = z[v] + b * p[v];
  }
  for (std::size_t v = 0; v < n; ++v)
    if (in[v]) f[v] = x[v];
  info.iterations = it;
  info.rel_residual = rn / fn;
  return info;
}

PlsmRunResult plsm_optimize(const VoxelGrid& grid, const SimpParams& params,
                            const std::vector<DirichletBC>& bcs,
                            const std::vector<NodalLoad>& loads,
                            const SimpOptions& options, const DesignMask& mask,
                            const PlsmOptions& plsm) {
  const std::size_t n = grid.voxel_count();
  if (mask.size() != n)
    throw std::invalid_argument("plsm_optimize: mask size != voxel_count");
  // REAL BOLTS (bearing anchors): the contact set this run solves with, re-read from
  // the field every kPlsmContactEvery iterations, as simp_optimize does.
  constexpr int kPlsmContactEvery = 10;
  std::vector<DirichletBC> contact_bcs;
  const bool bearing = has_contact_springs(bcs);
  ScenarioSolveState scenario_state;  // LOAD SCENARIOS; untouched when there are none
  if (bearing) contact_bcs = bcs;
  const std::vector<DirichletBC>& live_bcs = bearing ? contact_bcs : bcs;
  if (!(options.volume_fraction > 0.0))
    throw std::invalid_argument("plsm_optimize: volume_fraction must be > 0");
  if (!(plsm.support >= 1.0))
    throw std::invalid_argument("plsm_optimize: support must be >= 1");
  if (!(plsm.eta_voxels > 0.0))
    throw std::invalid_argument("plsm_optimize: eta_voxels must be > 0");
  if (!(plsm.mma_asymptote_boxes >= 0.0) || !std::isfinite(plsm.mma_asymptote_boxes))
    throw std::invalid_argument("plsm_optimize: mma_asymptote_boxes must be >= 0 (0 = today's step)");
  if (plsm.weight_ramp_steps < 0)
    throw std::invalid_argument("plsm_optimize: weight_ramp_steps must be >= 0 (0 = off)");
  if (!(plsm.push_smooth_mm >= 0.0) || !std::isfinite(plsm.push_smooth_mm))
    throw std::invalid_argument("plsm_optimize: push_smooth_mm must be >= 0 (0 = off)");
  const bool frac = plsm.ersatz == PlsmErsatz::VolumeFraction;
  // REMOVE ONLY (TRIAL, PlsmOptions::remove_only; grow --carve-remove-only). Null: nothing below runs.
  const bool ro_on = plsm.remove_only != nullptr;
  if (ro_on && !frac)
    throw std::invalid_argument("plsm_optimize: remove_only holds the volume fraction's samples: "
                                "it needs the fraction ersatz");
  if (ro_on && plsm.constraint_hook)
    throw std::invalid_argument("plsm_optimize: remove_only is a carve trial: not with a constraint hook");
  // ★ REFUSED RATHER THAN CLAMPED. k = 1 is the cell centre — the substitution
  // the fraction exists to remove, silently reinstated — and a large k is O(k^3)
  // per active cell with nothing measured above 4. A caller that writes a number
  // outside the band gets told, not corrected.
  if (frac && (plsm.frac_samples < 2 || plsm.frac_samples > 16))
    throw std::invalid_argument(
        "plsm_optimize: frac_samples is the SUB-CELL sampling per axis and must "
        "be in [2, 16], got " + std::to_string(plsm.frac_samples) +
        " — 1 would put the only sample back at the cell centre, which is the "
        "approximation the volume fraction replaces.");
  if (frac && !(plsm.frac_eps_mult > 0.0))
    throw std::invalid_argument(
        "plsm_optimize: frac_eps_mult must be > 0 (it is the quadrature "
        "bandwidth in units of the sample spacing; 1.0 is the derived value)");

  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  const double h = grid.spacing;
  const double eta = plsm.eta_voxels * h;
  const int threads = plsm_hw_threads(plsm.threads);
  // TO rebuild stage 3: with the switch on, the basis and its reach are the
  // stage's (level_surface.hpp), and the function is carried across the drawn
  // faces (extend_into_empty).
  const SurfaceSwitch surf = to_surface_switch();
  // The job's basis is checked whether or not the switch is on (TOReview 11-30
  // 15:40Z): an unknown name is refused, never silently replaced by the stage's.
  const PlsmBasisKind asked_basis = parse_basis(plsm.basis);
  const PlsmBasisKind basis =
      surf.on ? (surf.basis_set ? surf.basis : PlsmBasisKind::BSpline3) : asked_basis;
  const double support =
      plsm_effective_support(basis, surf.on && surf.basis_set ? surf.reach : plsm.support);
  const int fk = plsm.frac_samples;

  // ★ THE MASK THE RUN ACTUALLY HOLDS FROZEN, not a second opinion about it.
  // `effective_design_mask` is the SAME function `simp_optimize`'s loop calls, so
  // the Load/Fixture voxels this path pins are exactly the ones SIMP pins.
  const DesignMask eff = effective_design_mask(grid, mask);
  // The solver's floating-speck drop (multigrid safe retry, arm G) must never
  // touch a frozen voxel: hand it exactly this run's FrozenSolid set.
  std::vector<char> island_keep(n, 0);
  for (std::size_t v = 0; v < n; ++v)
    island_keep[v] = eff[v] == MaskValue::FrozenSolid ? 1 : 0;
  const FeaIslandKeepMask island_keep_scope(&island_keep);

  // ★ ALL THREE ZERO MEANS "DERIVE FROM THE GRID"; A PARTIAL SPEC IS REFUSED.
  // Silently substituting the derived rule for the two axes a job forgot would
  // be the worst of both — the run would honour one number the job wrote and
  // invent the other two, and the receipt would report a spacing nobody chose.
  // Three numbers or none.
  PlsmKnots knots = plsm.knots;
  const bool any = knots.dx != 0.0 || knots.dy != 0.0 || knots.dz != 0.0;
  const bool all = knots.dx > 0.0 && knots.dy > 0.0 && knots.dz > 0.0;
  if (any && !all)
    throw std::invalid_argument(
        "plsm_optimize: the knot spacing is THREE numbers, PER AXIS, in voxels, "
        "and all three must be > 0 — or all three zero to derive them from the "
        "grid. A partial spec would honour one axis and invent the others.");
  if (!any) knots = plsm_knots_for_grid(grid);
  if (!any && surf.on && (surf.knot_line_widths > 0.0 || surf.knot_voxels > 0.0) && h > 0.0) {
    // Stage 3: the knot spacing in print line widths (ledger P-03) or, for a
    // measurement arm, in voxels; floored at ONE voxel (a crease-free basis at the
    // voxel is still smooth; the plan's 2-4 line widths are under two voxels at
    // every resolution he runs).
    const double lw = plsm.line_width_mm > 0.0 ? plsm.line_width_mm : 0.45;
    const double per = std::max(1.0, surf.knot_voxels > 0.0 ? surf.knot_voxels
                                                            : surf.knot_line_widths * lw / h);
    knots.dx = knots.dy = knots.dz = per;
  }

  PlsmRunResult out;
  out.lattice = plsm_make_lattice(nx, ny, nz, knots.dx, knots.dy, knots.dz, support);
  out.basis_kind = basis;
  out.eta_voxels = plsm.eta_voxels;
  out.ersatz = plsm.ersatz;
  out.sens_weight = plsm.sens_weight;
  out.frac_samples = frac ? fk : 0;
  out.spacing_mm = h;
  const PlsmKnotLattice& L = out.lattice;

  const double t_run0 = steady_s();

  // ── the frozen boolean, and the load-path guarantee, BEFORE the first solve ──
  const PlsmFrozenBoolean fb =
      plsm_build_frozen_boolean(grid, eff, plsm.reinit_sweeps);
  out.frozen_solid_voxels = fb.n_solid;
  out.frozen_void_voxels = fb.n_void;
  out.active_voxels = fb.n_active;
  // ── ★★ THE FLOOR OCCUPANCY IS WHAT THE RUN ACTUALLY GIVES THE FROZEN SET,
  //    AND UNDER THE FRACTION THAT IS NOT AN `H_eta` ────────────────────────
  //
  // ★ THIS LINE WAS VESTIGIAL FOR ONE COMMIT AND THE ENUMERATION CAUGHT IT.
  // Under `VolumeFraction` a FrozenSolid cell is STAMPED to 1.0 by
  // `build_fields` — it is never sampled and `H_eta` is never evaluated on it —
  // so reporting `H_eta(h/2)` here described a density the run does not use.
  // The number came out 0.909155 while the actual occupancy was 1.0, the
  // assertion below passed for a reason unrelated to what shipped, and the
  // receipt published the wrong one. A guarantee that is measured on the wrong
  // quantity is the shape of defect this whole task keeps finding.
  //
  // ★ THE ASSERTION ITSELF IS UNCHANGED AND STILL FIRES ON BOTH PATHS (R7 does
  // not permit deleting a check because one path stopped needing it). What
  // changes is that each path now reports ITS OWN floor: the stamped 1.0 under
  // the fraction, `H_eta` of the shallowest frozen voxel under the Heaviside.
  out.frozen_floor_occupancy =
      frac ? 1.0 : plsm_frozen_floor_occupancy(fb, plsm.eta_voxels);
  // ★ THE ASSERTION PR 324 §5 PAID FOR. Every fit it ran was REJECTED on the LOAD
  // PATH, not on the margin, because an analytic phi leaked 40 frozen voxels of
  // 40,216 below the iso and `load_path_connected` then found no route from the
  // anchor to the load. Under the smooth boolean that cannot happen — phi_eff is
  // a `min` with a field that is <= -h/2 on the whole frozen set — and this is
  // where that stops being an argument and becomes a check the run cannot pass
  // without. It is a property of (eta, the mask) on the Heaviside path and of
  // the STAMP on the fraction path, so either way it is decidable here, once,
  // before any wall clock is spent.
  if (fb.n_solid > 0 && !(out.frozen_floor_occupancy > 0.5))
    throw std::invalid_argument(
        "plsm_optimize: the smooth frozen boolean does not hold the frozen set "
        "above the 0.5 iso at this band width (floor occupancy " +
        std::to_string(out.frozen_floor_occupancy) + " over " +
        std::to_string(fb.n_solid) +
        " FrozenSolid voxels) — the anchor-to-load walk would break and every "
        "certification would be rejected on the LOAD PATH. Reduce eta_voxels "
        "below 2.0 or widen the frozen pad.");

  // ── ★ THE PROPERTY THE VOLUME-FRACTION PATH REPLACES THE BOOLEAN WITH ─────
  //
  // Under `VolumeFraction` the ersatz is sampled ONLY on the ACTIVE cells and
  // the frozen ones are STAMPED (1 for FrozenSolid, 0 for FrozenVoid), so the
  // load-path guarantee stops being a band-width argument and becomes exact. The
  // reason that is legitimate — rather than the boolean being quietly dropped —
  // is a property of the two distance fields, and it is CHECKED here rather than
  // asserted in a comment:
  //
  //   `phi_eff = max(min(phi, phi_solid), -phi_void)` can only change the SIGN
  //   of phi at a voxel where `phi_solid < 0` (a FrozenSolid voxel) or
  //   `phi_void < 0` (a keep-out). Both distances are STRICTLY POSITIVE
  //   everywhere else by construction — `plsm_build_frozen_boolean` seeds them
  //   at +h/2 and `plsm_reinitialise` preserves the sign — so on every ACTIVE
  //   cell the smooth boolean is a no-op on the sign, and a volume fraction
  //   counts SIGNS. Stamping the frozen cells is therefore not an approximation
  //   of the boolean; on this partition it IS the boolean.
  //
  // If that ever stops holding, the fraction would silently start ignoring a
  // frozen region, which is exactly the failure PR 324 §5 spent a day on.
  if (frac) {
    std::size_t bad = 0;
    for (std::size_t v = 0; v < n; ++v) {
      if (grid.tags[v] == VoxelTag::Empty) continue;
      if (eff[v] != MaskValue::FrozenSolid && !(fb.phi_solid[v] > 0.0)) ++bad;
      if (eff[v] != MaskValue::FrozenVoid && !(fb.phi_void[v] > 0.0)) ++bad;
    }
    if (bad > 0)
      throw std::invalid_argument(
          "plsm_optimize: the frozen distance fields are not strictly positive "
          "off their own sets (" + std::to_string(bad) +
          " voxels) — the volume-fraction ersatz stamps the frozen cells and "
          "relies on the smooth boolean being sign-neutral on the ACTIVE ones, "
          "so a frozen region could be silently ignored. This is the load-path "
          "failure PR 324 section 5 diagnosed, one representation later.");
  }

  // ── the basis ─────────────────────────────────────────────────────────────
  // CARVE MEMORY (brief_carve_memory B1): the table worked out when needed, not stored twice (plsm_basis.hpp
  // PlsmPsiTable): every product and every sum as the two stored tables gave them, so the same bytes.
  const PlsmPsiTable psi_table(nx, ny, nz, L, basis, threads);
  const PlsmPsiView Psi = psi_table.A();
  const PlsmPsiView PsiT = psi_table.At();
  std::vector<double> psi_sum(n, 0.0);
  {
    const std::vector<double> ones(L.count(), 1.0);
    plsm_spmv(Psi, ones, psi_sum, threads);
  }

  // ── (a) PHI, SEEDED ───────────────────────────────────────────────────────
  //
  // "inherit" takes the driver's warm-start seed when there is one — which on the
  // ladder is the PREVIOUS RUNG's converged design, exactly what
  // SimpOptions::initial_design carries on the SIMP path — and falls back to the
  // hole array when there is not. So rung 0 starts from holes with no SIMP
  // anywhere (PR 324's Arm 2) and rung k+1 starts from rung k, which is the
  // ladder's own warm start and costs nothing to honour.
  std::vector<double> phi(n, 0.0);
  bool seeded_from_design = false;
  if (plsm.seed == "inherit" && options.initial_design.size() == n) {
    for (std::size_t v = 0; v < n; ++v) phi[v] = 0.5 - options.initial_design[v];
    seeded_from_design = true;
  } else if (plsm.seed != "inherit" && plsm.seed != "holes") {
    throw std::invalid_argument(
        "plsm_optimize: seed must be \"inherit\" or \"holes\", got \"" +
        plsm.seed + "\"");
  }
  if (!seeded_from_design) {
    // A regular array of holes, the classic level-set start: phi is a product of
    // cosines, negative (solid) between the holes. Centred on the lattice, so the
    // start is the same object at any resolution of the part.
    const double per = plsm.hole_period_voxels > 0.0 ? plsm.hole_period_voxels : 8.0;
    for (int k = 0; k < nz; ++k)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
          phi[plsm_at(nx, ny, i, j, k)] =
              -0.4 + std::cos(2.0 * kPlsmPi * i / per) *
                         std::cos(2.0 * kPlsmPi * j / per) *
                         std::cos(2.0 * kPlsmPi * k / per);
  }
  // ★ NOT russo_smereka HERE. The seed is a near-binary step field saturated at
  // +-0.5: its per-cell differences are ~1 rather than ~h, so |phi|/|grad phi| is
  // not a distance. The edge-ratio crossing interpolation is well defined for ANY
  // monotone field and is what the seed needs; RS applies from the first re-fit
  // onward, once phi genuinely is a distance function.
  const int extend_layers =
      surf.on ? static_cast<int>(std::ceil(support * knots.dx)) + 2 : 0;
  if (extend_layers > 0) extend_into_empty(grid, phi, extend_layers);
  plsm_reinitialise(nx, ny, nz, phi, h, plsm.reinit_sweeps, false);
  // REMOVE ONLY: ro_lim_grid / ro_lim = the previous iteration's map at the cell centres / on the
  // fraction's samples. The rung's start map is the seed AS THE OPTIMISER HOLDS IT (the seed fit
  // below, the same first shape every carve starts from); from the second rung on it is also held
  // inside the last rung's last map. (A first draft read the start as the seed's grid distance,
  // trilinear between cell centres: its kinks at every cube face showed as stripes on the blob's
  // sloping faces, and a remove-only run could never smooth them away.)
  std::vector<double> ro_lim_grid, ro_lim, ro_occ_prev, ro_best_lim, ro_peak_lim;
  std::vector<double> ro_settle_lim;  // REMOVE ONLY + SHAPE SETTLED: the last analysed iterate's limited map

  // ── the seed fit: the SAME weighted least squares plsm_probe runs ─────────
  std::vector<double> alpha;
  {
    std::vector<double> target(n, 0.0);
    std::vector<double> w(n, 1.0);
    for (std::size_t v = 0; v < n; ++v)
      target[v] = std::max(-plsm.clamp_voxels * h,
                           std::min(plsm.clamp_voxels * h, phi[v]));
    if (surf.fit_band_voxels > 0.0)  // stage 3: as the re-fit below
      for (std::size_t v = 0; v < n; ++v)
        if (std::fabs(phi[v]) > surf.fit_band_voxels * h) w[v] = plsm_band_far_weight();
    // Stage 3 (TOReview 11-28 (b)): the band-weighted system by IC(0)-preconditioned
    // CG (plsm_basis.hpp); off: today's Jacobi CG, the same bytes.
    const PlsmFitResult fr =
        surf.on && surf.fit_band_voxels > 0.0
            ? plsm_solve_normal_ic(Psi, PsiT, target, w, plsm.ridge,
                                   plsm.fit_cg_iterations, 1e-10, threads, L)
            : plsm_solve_normal(Psi, PsiT, target, w, plsm.ridge,
                                plsm.fit_cg_iterations, 1e-10, threads);
    alpha = fr.alpha;
  }
  auto sync = [&]() {
    plsm_spmv(Psi, alpha, phi, threads);
    if (ro_on && !ro_lim_grid.empty())  // REMOVE ONLY: the grid map never below the previous iteration's
      for (std::size_t v = 0; v < n; ++v) phi[v] = std::max(phi[v], ro_lim_grid[v]);
  };
  sync();
  if (ro_on) {  // REMOVE ONLY: the start map at the cell centres (the seed fit, inside the last rung's last map)
    ro_lim_grid = phi;
    const PlsmRemoveOnly& st = *plsm.remove_only;
    if (st.last_grid.size() == n)
      for (std::size_t v = 0; v < n; ++v) ro_lim_grid[v] = std::max(ro_lim_grid[v], st.last_grid[v]);
    phi = ro_lim_grid;
  }

  // The coefficient box, sized from the SEED: an RBF coefficient is scaled like
  // the distance it interpolates (mm here) and there is no universal bound to
  // write down.
  double alpha_bound = 1.0;
  for (double c : alpha) alpha_bound = std::max(alpha_bound, std::fabs(c));
  alpha_bound *= plsm.bound;
  double psi_max = 0.0;
  for (std::size_t v = 0; v < n; ++v)
    if (grid.tags[v] != VoxelTag::Empty) psi_max = std::max(psi_max, psi_sum[v]);
  if (!(psi_max > 0.0)) psi_max = 1.0;

  // ── the ersatz, and the volume it measures ────────────────────────────────
  //
  // ★ THE SMOOTH BOOLEAN, which is where the frozen set enters and the only place
  // it does. With solid = {phi < 0}, union is `min` and intersection is `max`:
  //
  //     phi_eff = max( min(phi + c*psi_sum, phi_solid), -phi_void )
  //
  // "what the optimiser chose, PLUS the frozen material, MINUS the keep-outs" —
  // exactly, smoothly, with no tags surviving into the result.
  const double rho_min = params.density_min;
  std::vector<double> occ(n, 0.0), rho(n, 0.0);
  const bool have_void = fb.n_void > 0;

  auto phi_eff_at = [&](std::size_t v, double offset) {
    double p = phi[v] + offset * psi_sum[v];
    p = std::min(p, fb.phi_solid[v]);
    if (have_void) p = std::max(p, -fb.phi_void[v]);
    return p;
  };

  // ── ★ THE VOLUME FRACTION'S OWN STATE ────────────────────────────────────
  //
  // `sample` is the set the sub-cell lattice is ever laid over: the ACTIVE
  // cells, and nothing else. On his part that is 70,688 of 468,224 voxels — the
  // other 397,536 are stamped by the mask and the optimiser never had any say
  // over them.
  std::vector<char> sample(n, 0);
  if (frac)
    for (std::size_t v = 0; v < n; ++v)
      sample[v] = (grid.tags[v] != VoxelTag::Empty && eff[v] == MaskValue::Active)
                      ? 1
                      : 0;
  PlsmFracCache fcache;
  // The scale the quadrature bandwidth is tied to, per cell. L2 by default; L1
  // when the (measured, and losing) Engquist-Tornberg-Tsai variant is armed.
  std::vector<double> frac_gs(frac ? n : 0, 0.0);
  auto refresh_frac_gradscale = [&]() {
    if (!frac) return;
    plsm_parallel_for(n, threads, [&](std::size_t v) {
      if (!sample[v]) { frac_gs[v] = 0.0; return; }
      const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) %
                                     static_cast<std::size_t>(ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) *
                                          static_cast<std::size_t>(ny)));
      frac_gs[v] = plsm.frac_eps_l1
                       ? plsm_frac_grad_l1(nx, ny, nz, phi, i, j, k, h)
                       : plsm_grad_mag(nx, ny, nz, phi, i, j, k, h);
    });
  };
  // f_v at one ACTIVE cell, at a rigid offset of the level set. The mollified
  // value is the default; both agree on the volume they measure to 0.037%.
  // Stage 3 (ledger P-16): with the switch on the hard 1/64-step count is gone.
  const bool mollified = plsm.frac_mollified || surf.on;
  // REMOVE ONLY: f_v with every sample held at or above the previous map (max), at a rigid
  // offset; `lim_only`: every sample AT the previous map (the most material it allows).
  auto ro_frac_at = [&](std::size_t v, double offset, bool lim_only) {
    const int s = fcache.slot[v];
    if (s < 0) return -1.0;
    const int kk = fcache.per_cell();
    const std::size_t o = static_cast<std::size_t>(s) * static_cast<std::size_t>(kk);
    const double eps = mollified ? plsm_frac_eps(frac_gs[v], h, fk, plsm.frac_eps_mult) : 0.0;
    double acc = 0.0;
    for (int m = 0; m < kk; ++m) {
      const double p = lim_only ? ro_lim[o + m]
                                : std::max(fcache.phis[o + m] + offset * fcache.psis[o + m], ro_lim[o + m]);
      acc += mollified ? plsm_frac_soft_step(p, eps) : (p < 0.0 ? 1.0 : 0.0);
    }
    return acc / static_cast<double>(kk);
  };
  auto frac_at = [&](std::size_t v, double offset) {
    if (ro_on && !ro_lim.empty()) return ro_frac_at(v, offset, false);
    return mollified
               ? plsm_frac_of_soft(
                     fcache, v,
                     plsm_frac_eps(frac_gs[v], h, fk, plsm.frac_eps_mult), offset)
               : plsm_frac_of(fcache, v, offset);
  };

  // ★ THE OCCUPANCY. Under `VolumeFraction` the frozen cells are STAMPED and the
  // active ones carry the exact fraction; under `Heaviside` this is PR 324's
  // smooth boolean, unmoved, so the A/B changes one thing.
  auto build_fields = [&](double offset) {
    for (std::size_t v = 0; v < n; ++v) {
      double o;
      if (grid.tags[v] == VoxelTag::Empty) {
        o = 0.0;
      } else if (!frac) {
        o = plsm_heaviside(-phi_eff_at(v, offset), eta);
      } else if (eff[v] == MaskValue::FrozenSolid) {
        o = 1.0;
      } else if (eff[v] == MaskValue::FrozenVoid) {
        o = 0.0;
      } else {
        o = frac_at(v, offset);
      }
      occ[v] = o;
      rho[v] = rho_min + (1.0 - rho_min) * o;
    }
  };
  // ★ THE CONSTRAINT IS SIMP'S: the occupancy summed over the ACTIVE set against
  // `volume_fraction * n_active`. Frozen solid is printed either way and is
  // outside the budget, exactly as `simp_optimize`'s mask-aware overload has it.
  //
  // ★ AND UNDER THE FRACTION IT IS THE SAME FIELD THE DENSITY IS. That closes a
  // drift the smeared ersatz carried: `H_eta` is antisymmetric about a PLANE, so
  // summing it credited material that is not there wherever the boundary is
  // CURVED — PR 327 §7 measured 365.8 voxels, 1.08% of extra stiffness, biased
  // toward branched designs and invisible to a volume constraint that summed the
  // same smeared field. Summing `f_v` IS summing the volume.
  // ★ THE FRACTION'S BRANCH IS A DETERMINISTIC PARALLEL REDUCTION, AND BOTH
  // WORDS ARE LOAD-BEARING. The bisection below evaluates this 100 times per
  // iteration, and on his part each evaluation is 70,688 cells x 64 samples =
  // 4.5 million mollified steps — serially that is over a second per iteration,
  // several times the sampling it is meant to ride along with. Fixed chunks with
  // the partials summed IN CHUNK ORDER make it reproducible run to run: a
  // reduction whose combination order followed thread completion would move the
  // seventh digit of the volume between two runs of the same job, and the
  // constraint is compared against a target to that precision.
  // The chunks are kVolChunk CELLS, not one per thread (reviewer, 11-28): one
  // chunk per thread made the sum, and so the file, depend on the machine's core
  // count. Each chunk is summed in cell order and the chunks in chunk order, so
  // the volume is the same at every thread count; a part under one chunk keeps
  // the old serial bytes.
  constexpr std::size_t kVolChunk = 1024;
  std::vector<double> vol_chunk;
  auto active_volume_at = [&](double offset) {
    double s = 0.0;
    if (frac) {
      const std::size_t nch = (fcache.ncell + kVolChunk - 1) / kVolChunk;
      vol_chunk.assign(nch, 0.0);
      auto sum_chunk = [&](std::size_t c) {
        const std::size_t lo = c * kVolChunk;
        const std::size_t hi = std::min(fcache.ncell, lo + kVolChunk);
        double p = 0.0;
        for (std::size_t sl = lo; sl < hi; ++sl)
          p += frac_at(static_cast<std::size_t>(fcache.cell[sl]), offset);
        vol_chunk[c] = p;
      };
      const int t = static_cast<int>(
          std::min<std::size_t>(static_cast<std::size_t>(std::max(1, threads)), nch));
      if (t <= 1) {
        for (std::size_t c = 0; c < nch; ++c) sum_chunk(c);
      } else {
        std::vector<std::thread> pool;
        pool.reserve(static_cast<std::size_t>(t));
        for (int q = 0; q < t; ++q)
          pool.emplace_back([&, q] {
            for (std::size_t c = static_cast<std::size_t>(q); c < nch;
                 c += static_cast<std::size_t>(t))
              sum_chunk(c);
          });
        for (auto& th : pool) th.join();
      }
      for (double p : vol_chunk) s += p;
      return s;
    }
    for (std::size_t v = 0; v < n; ++v) {
      if (grid.tags[v] == VoxelTag::Empty) continue;
      if (eff[v] != MaskValue::Active) continue;
      s += plsm_heaviside(-phi_eff_at(v, offset), eta);
    }
    return s;
  };
  const double target_volume =
      options.volume_fraction * static_cast<double>(fb.n_active);
  // Stage 6 (maintainer's decision 11-28, TOReview 22:32Z): the volume the loop holds;
  // today's target until a constraint hook sets PlsmHookOutput::target_volume.
  double target_now = target_volume;
  // The slow weight ramp (PlsmOptions::weight_ramp_steps): the seed's volume, read at the
  // first iteration before any shift; this iteration's floor; the steps it held. 0 = off:
  // ramp_floor stays 0 and nothing below changes the run. OFF under a constraint hook (stage
  // 6, Generative): a volume-minimising hook sets the offset to 0 after step 1, and the
  // ramp's floor would force an offset solve there (TOSurface's review, 12-03).
  const int ramp_steps = plsm.constraint_hook ? 0 : plsm.weight_ramp_steps;
  if (plsm.constraint_hook && plsm.weight_ramp_steps > 0)
    std::fprintf(stderr, "[ramp] off: this run has a constraint hook (Generative keeps today's run)\n");
  double ramp_v0 = -1.0, ramp_floor = 0.0;
  int ramp_held = 0;
  bool ramp_ship_reset = false;

  // ── ★ CALM SURFACE (the maintainer 11-29; stages/calm-surface.md) ─────────────
  // J = ln C + w S (ln V + w S under a volume-minimising hook): a 1 % loss of
  // stiffness trades for 0.01 / w of S at every iteration, so the pull does not drift
  // as C falls over a run. S is measured on the ACTIVE voxels only (frozen bodies,
  // Keep regions and drawn faces get no push) against the run's fixed target volume.
  // Manual: w is calm_weight. AUTO (EXPERIMENTAL; the maintainer 11-29: "implement auto
  // based on the research"; calm-auto-research.md section 6): w and a per-voxel bump
  // size are chosen from the run itself (the AUTO block at the update). Neither = 0:
  // nothing below is computed and the run is today's bytes.
  const char* calm_env = std::getenv("TOPOPT_CALM");
  const bool calm_auto =
      plsm.calm_auto || (calm_env != nullptr && std::string(calm_env) == "auto");
  double calm_w = calm_auto ? 0.0 : plsm.calm_weight;
  if (!calm_auto && calm_env != nullptr) calm_w = std::atof(calm_env);
  if (!(calm_w > 0.0)) calm_w = 0.0;  // also a NaN
  const double calm_k_mm = (L.dx + L.dy + L.dz) / 3.0 * h;
  const double calm_l = plsm.calm_length_mm > 0.0 ? plsm.calm_length_mm : calm_k_mm;
  const bool calm_on = calm_w > 0.0 || calm_auto;
  std::vector<unsigned char> calm_in;
  bool calm_first = true;
  // The Auto readings (beta, eta), logged every 5th iteration: with the term on, or with
  // TOPOPT_CALM_LOG set. Logging alone changes nothing in the run.
  const bool calm_log = calm_on || std::getenv("TOPOPT_CALM_LOG") != nullptr;
  // AUTO's state. a_tol = half the printer's line width (0.45 mm when not supplied):
  // a ripple under it does not print. gamma = 0.1: a member of thickness T is calmed at
  // most at 0.1 T, so it runs at most about sqrt(1.2) = 10 % hotter.
  constexpr double kCalmGamma = 0.1;
  constexpr double kCalmPi = 3.14159265358979323846;
  const double calm_atol = 0.5 * (plsm.line_width_mm > 0.0 ? plsm.line_width_mm : 0.45);
  std::vector<unsigned char> calm_knot_near;  // knots left out of eta (see below)
  std::vector<double> calm_rho;               // Auto: r*(v) / r*, per voxel; empty = 1
  double calm_auto_w = 0.0, calm_auto_target = 0.0, calm_beta_ema = 0.0, calm_eta_ema = 0.0;
  double calm_rstar = 0.0, calm_rmin = 0.0;
  int calm_auto_start = 0;
  bool calm_res_limited = false;
  if (calm_on) {
    calm_in.assign(n, 0);
    for (std::size_t v = 0; v < n; ++v)
      calm_in[v] = (grid.tags[v] != VoxelTag::Empty && eff[v] == MaskValue::Active) ? 1 : 0;
    out.calm_weight = calm_w;
    out.calm_length_mm = calm_l;
    out.calm_auto = calm_auto;
  }
  if (calm_auto) {
    // Knots whose support touches a load, a support, or a frozen voxel (Keep, drawn
    // faces, keep-outs) are left out of eta: real stress gradients sit there, not noise.
    std::vector<unsigned char> prot(n, 0);
    for (std::size_t v = 0; v < n; ++v)
      prot[v] = (grid.tags[v] == VoxelTag::Load || grid.tags[v] == VoxelTag::Fixture ||
                 (grid.tags[v] != VoxelTag::Empty && eff[v] != MaskValue::Active))
                    ? 1
                    : 0;
    const int rr3[3] = {static_cast<int>(std::ceil(L.rx)), static_cast<int>(std::ceil(L.ry)),
                        static_cast<int>(std::ceil(L.rz))};
    const std::vector<unsigned char> near = calm_box_dilate(nx, ny, nz, std::move(prot), rr3);
    calm_knot_near.assign(L.count(), 0);
    for (int c3 = 0; c3 < L.mz; ++c3)
      for (int b3 = 0; b3 < L.my; ++b3)
        for (int a3 = 0; a3 < L.mx; ++a3) {
          const int x = std::min(nx - 1, std::max(0, static_cast<int>(std::lround(L.ux(a3)))));
          const int y = std::min(ny - 1, std::max(0, static_cast<int>(std::lround(L.uy(b3)))));
          const int z = std::min(nz - 1, std::max(0, static_cast<int>(std::lround(L.uz(c3)))));
          calm_knot_near[L.at(a3, b3, c3)] =
              near[static_cast<std::size_t>(x) + static_cast<std::size_t>(nx) *
                       (static_cast<std::size_t>(y) + static_cast<std::size_t>(ny) * z)];
        }
  }

  // `active_volume_at` is non-increasing in `offset` by construction (psi_sum >= 0
  // for both bases, and raising phi can only move material out of a sub-level
  // set), so a bisection is unconditionally convergent and needs no tuning. The
  // bracket is far wider than the part; 100 halvings take it to machine
  // precision.
  // REMOVE ONLY: a target over what the previous map holds cannot be reached by removing: it is
  // held just under that (all but 1e-6 of a cube), the smallest shift that keeps every sample
  // the map allows, and the iteration is counted as out of reach.
  int ro_out_of_reach = 0;
  bool ro_reach_now = false;
  std::size_t ro_added_all = 0;
  double ro_soft_rise_max = 0.0;
  auto solve_offset = [&](double want) {
    if (ro_on && !ro_lim.empty()) {
      double vmax = 0.0;
      for (std::size_t sl = 0; sl < fcache.ncell; ++sl)
        vmax += ro_frac_at(static_cast<std::size_t>(fcache.cell[sl]), 0.0, true);
      if (want > vmax - 1e-6) {
        want = vmax - 1e-6;
        ro_reach_now = true;
      }
    }
    if (surf.on) {
      // Stage 3 (ledger P-05): the offset is near zero after the previous fold, so
      // a bracket grown from one voxel and halved to 1e-10 voxel needs about 40
      // volume passes where the fixed +-400 mm bracket took 100.
      double lo = -h, hi = h;
      for (int g = 0; g < 30 && active_volume_at(lo) < want; ++g) lo *= 2.0;
      for (int g = 0; g < 30 && active_volume_at(hi) > want; ++g) hi *= 2.0;
      while (hi - lo > 1e-10 * h) {
        const double mid = 0.5 * (lo + hi);
        if (active_volume_at(mid) > want) lo = mid; else hi = mid;
      }
      return 0.5 * (lo + hi);
    }
    double lo = -400.0, hi = 400.0;
    if (active_volume_at(lo) < want) return lo;
    if (active_volume_at(hi) > want) return hi;
    for (int it = 0; it < 100; ++it) {
      const double mid = 0.5 * (lo + hi);
      if (active_volume_at(mid) > want) lo = mid; else hi = mid;
    }
    return 0.5 * (lo + hi);
  };

  // REMOVE ONLY: the start limit on the fraction's samples, made once the cache exists (the first
  // iteration, the cache then being the seed fit's own samples), held from the second rung on inside
  // the last rung's last map (its own samples when the layout is the same, else its cell centres,
  // trilinear).
  auto ro_trilinear = [&](const std::vector<double>& f, double x, double y, double z) {
    auto axis = [](double t, int m, int& i0, double& w) {
      if (m < 2) { i0 = 0; w = 0.0; return; }
      i0 = std::min(m - 2, std::max(0, static_cast<int>(std::floor(t))));
      w = std::min(1.0, std::max(0.0, t - i0));
    };
    int i0, j0, k0;
    double wx, wy, wz;
    axis(x, nx, i0, wx);
    axis(y, ny, j0, wy);
    axis(z, nz, k0, wz);
    double acc = 0.0;
    for (int c = 0; c < 2; ++c)
      for (int b = 0; b < 2; ++b)
        for (int a = 0; a < 2; ++a) {
          const int ii = std::min(nx - 1, i0 + a), jj = std::min(ny - 1, j0 + b), kz = std::min(nz - 1, k0 + c);
          acc += (a ? wx : 1.0 - wx) * (b ? wy : 1.0 - wy) * (c ? wz : 1.0 - wz) * f[plsm_at(nx, ny, ii, jj, kz)];
        }
    return acc;
  };
  auto ro_start_samples = [&]() {
    const int kk = fcache.per_cell();
    const PlsmRemoveOnly& st = *plsm.remove_only;
    ro_lim.assign(fcache.ncell * static_cast<std::size_t>(kk), 0.0);
    const bool same = st.k == fcache.k && st.last_cells == fcache.cell && st.last_samples.size() == ro_lim.size();
    const double inv = 1.0 / static_cast<double>(fcache.k);
    for (std::size_t s = 0; s < fcache.ncell; ++s) {
      const std::size_t v = static_cast<std::size_t>(fcache.cell[s]);
      const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
      const int kz = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
      std::size_t o = s * static_cast<std::size_t>(kk);
      for (int r3 = 0; r3 < fcache.k; ++r3)
        for (int q3 = 0; q3 < fcache.k; ++q3)
          for (int p3 = 0; p3 < fcache.k; ++p3, ++o) {
            const double x = i + (p3 + 0.5) * inv - 0.5, y = j + (q3 + 0.5) * inv - 0.5,
                         z = kz + (r3 + 0.5) * inv - 0.5;
            double val = fcache.phis[o];
            if (same) val = std::max(val, st.last_samples[o]);
            else if (st.last_grid.size() == n) val = std::max(val, ro_trilinear(st.last_grid, x, y, z));
            ro_lim[o] = val;
          }
    }
    std::fprintf(stderr, "[remove-only] rung vf %.4g: the start limit = %s\n", options.volume_fraction,
                 same ? "the seed fit, held inside the last rung's last map (its own samples)"
                      : st.last_grid.size() == n ? "the seed fit, held inside the last rung's last map (its cell centres)"
                                                 : "the seed fit (the start shape as the optimiser holds it)");
  };

  // ── the run ───────────────────────────────────────────────────────────────
  PlsmMmaState mma_state;
  int mma_iter = 0;
  // THE GENTLE STEP (PlsmOptions::mma_asymptote_boxes, in move boxes; plsm_mma.hpp): near
  // asymptotes, so each move is sized by how strongly the part wants it. 0 = today's step.
  // The normal level-set step only (plsm_mma_update, the path the carve and `run` use): a run
  // with a constraint hook (stage 6, Generative) keeps today's step on both of its paths.
  const double mma_asy_box = plsm.constraint_hook ? 0.0 : plsm.mma_asymptote_boxes;
  if (mma_asy_box > 0.0) std::fprintf(stderr, "[mma] near asymptotes: %.3g move boxes\n", mma_asy_box);
  if (mma_asy_box > 0.0 && !(plsm.mma_asymptote_floor > 0.0))
    throw std::invalid_argument("plsm.mma_asymptote_floor must be more than 0 (move boxes)");
  if (mma_asy_box > 0.0 && plsm.mma_asymptote_floor != 0.5)
    std::fprintf(stderr, "[mma] MMA may pull an asymptote as near as %.3g move boxes (a knot that flips settles)\n",
                 plsm.mma_asymptote_floor);
  // TEST-ONLY (local/s7-test, never on the product branch): TOPOPT_MMA_DIAG, log only.
  const bool mma_diag = std::getenv("TOPOPT_MMA_DIAG") != nullptr;
  std::vector<double> diag_prev;
  // SMOOTH THE PUSH (PlsmOptions::push_smooth_mm; push_smooth above): the length, floored at
  // 2 cubes; the design cubes it runs on (the same test that zeroes the push below). 0 = off:
  // nothing below runs. The normal level-set step only, as the gentle step.
  const double push_asked = plsm.constraint_hook ? 0.0 : plsm.push_smooth_mm;
  const double push_len = push_asked > 0.0 ? std::max(push_asked, 2.0 * h) : 0.0;
  if (plsm.constraint_hook && plsm.push_smooth_mm > 0.0)
    std::fprintf(stderr, "[push smooth] off: this run has a constraint hook (Generative keeps today's push)\n");
  std::vector<unsigned char> push_in;
  if (push_len > 0.0) {
    push_in.assign(n, 0);
    for (std::size_t v = 0; v < n; ++v)
      push_in[v] = (grid.tags[v] != VoxelTag::Empty && eff[v] == MaskValue::Active) ? 1 : 0;
    std::fprintf(stderr, "[push smooth] length %.2f mm (asked %.2f; the floor is 2 cubes, %.2f mm)\n",
                 push_len, push_asked, 2.0 * h);
  }
  std::vector<double> delta(n, 0.0), raw_vel(n, 0.0);
  std::vector<double> best_rho, best_occ, best_alpha;
  double best_compliance = std::numeric_limits<double>::infinity();
  int best_iter = -1;
  // Stage 6 (TOReview 11-28): under a volume-minimising hook the LIGHTEST iterate the
  // hook marked feasible ships, recorded at evaluation time as best_rho is; the last
  // evaluated one when none was.
  std::vector<double> light_rho, light_occ, light_alpha, last_rho, last_occ, last_alpha;
  double light_volume = std::numeric_limits<double>::infinity();
  int light_iter = -1, last_iter = -1;
  // ── ★ THE MARGIN PEAK — a SECOND candidate design, and the one that ships
  //    when a probe is attached. Held separately from the best-compliance
  //    iterate because the two are not the same iterate: PR 326 measured a
  //    margin that DOUBLED between iterations 40 and 60 while compliance moved
  //    2%, and PR 327 measured a margin that PEAKED at 80 and fell 19.4% by 120
  //    while compliance was flat.
  std::vector<double> peak_rho, peak_occ, peak_alpha;
  double peak_margin = -std::numeric_limits<double>::infinity();
  int peak_iter = -1;
  int stale_probes = 0;
  double peak_watched = 0.0;  // the watched margin at the peak (see the probe)
  bool margin_stop_now = false;
  // CALM SURFACE, WHICH ITERATES MAY SHIP (11-29, the first Auto run on stand v4: its
  // vf 0.68 version shipped byte for byte the no-calm one). Every rule above and below
  // keeps the stiffest, highest-margin or lightest iterate, and the calm term costs
  // stiffness, so left alone they ship the least-calmed iterate: under Auto one from
  // before the term began, and the margin plateau can stop the run before it acts.
  // With the term on, an iterate qualifies once the full weight has acted for 5 updates;
  // at the first that does, the candidates restart (earlier ones stay as the fallback
  // until replaced) and only qualifying probes count toward the plateau. Off: every
  // iterate qualifies and nothing restarts. The phi copies feed the end-of-run check.
  int calm_full_it = 0;
  bool calm_ship_reset = false, peak_restart = false;
  std::vector<double> best_phi, peak_phi, light_phi, last_phi;
  // Stage 6 (stage-6-generative.md 4.7): the constraint hook's answer this iteration.
  const bool hooked = static_cast<bool>(plsm.constraint_hook);
  PlsmHookOutput hook_out;
  bool hook_stop_now = false;
  const bool margin_rule =
      static_cast<bool>(plsm.margin_probe) && plsm.margin_probe_every > 0;
  // THE PREVIEW'S PROBE (PlsmOptions::margin_estimate_tol): estimates on the cadence, the run's
  // first probe checked against the full one. Off: probe_every is margin_probe_every, as today.
  bool estimate_on = margin_rule && plsm.margin_estimate_tol > 0.0 &&
                     static_cast<bool>(plsm.margin_estimate);
  bool estimate_checked = false;
  int probe_every = plsm.margin_probe_every;
  // SHAPE SETTLED (TRIAL, PlsmOptions::settle_cubes): the last analysed shape (it ships), the shape
  // before it (the move is measured against it) and the quiet count. Off: none of it is used.
  const bool settle_on = plsm.settle_cubes > 0.0 && !hooked;
  if (plsm.settle_cubes > 0.0 && hooked)
    std::fprintf(stderr, "[settle] off: this run has a constraint hook\n");
  if (settle_on)
    std::fprintf(stderr,
                 "[settle] on: a step ends once the skin moves under %.4f of a cube (%.4f mm) per "
                 "iteration for %d iterations in a row; the settled (last) shape ships; ceiling %d "
                 "iterations\n",
                 plsm.settle_cubes, plsm.settle_cubes * h, plsm.settle_rounds, plsm.max_iterations);
  std::vector<double> settle_prev_occ, settle_rho, settle_occ, settle_alpha;
  int settle_quiet = 0, settle_last_iter = -1;
  // THE SOFT FLOOR'S QUIET COUNT (stage 7 step 10c fix): the iteration of the last re-fit (0: none yet). With the
  // soft floor on, the two moves measured across a re-fit (the re-fit re-normalises phi, and the shape's zero set
  // moves by a few hundredths of a cube, back and forth) neither count as quiet nor break the quiet run; every
  // other iteration counts as before. Off: never read.
  int settle_refit_it = 0;
  bool settle_stop_now = false;
  if (estimate_on && !settle_on) {
    std::fprintf(stderr, "[probe] the estimate is off: it is only for a run with the settle stop on\n");
    estimate_on = false;
  }
  if (estimate_on)
    std::fprintf(stderr,
                 "[probe] estimates: every %d iterations, the reading solved to %.1e from the iteration's own "
                 "solution%s; the first is checked against the full probe (within %.0f %% or the full probe "
                 "every %d iterations from then on)\n",
                 plsm.margin_probe_every, plsm.margin_estimate_tol,
                 options.scenarios.empty() ? "" : " (load scenarios: started cold)",
                 plsm.margin_estimate_band * 100.0, 2 * plsm.margin_probe_every);
  // NET MOVE (PlsmOptions::settle_span > 1): the last settle_span counted shapes, oldest first, as
  // the design cells' occupancy (float, in the measure's cell order).
  const bool settle_net = settle_on && plsm.settle_span > 1;
  // ★ THE CALM SURFACE WITH THE CAREFUL STEP END (stage 7, the sample study of 12-12, the coordinator's (4)):
  // with the calm term on, plastic moves (not remove only) and the per-round settle stop (settled10), the
  // re-fit is left out. The calm term reads phi across the skin (phi / |grad phi| over a band of 3 cubes),
  // and between re-fits it bends phi's slope there; each re-fit puts the slope back to one, the calm push
  // changes, and the skin moves again. On the bracket's careful step the skin itself (the cubes changing
  // side of 0.5) moved 0.05-0.12 of a cube every round, most in the round after each re-fit, against the
  // 0.0237 line, and the step ran to the 300-round cap (a re-fit every 10 rounds or half the move limit
  // alike; the re-fit reported moving the skin 3.7 mm rms, 0.45 mm without the calm term). With no re-fit
  // the same step settled in 71 rounds. The calm term off, the net move (the preview's net10) or remove
  // only: the re-fit runs as written (the same bytes).
  // A CAREFUL STEP: the per-round settle stop (settled10) on plastic moves: not the net move (the preview's
  // net10) and not remove only (Generative Design).
  const bool careful_step = settle_on && !settle_net && !ro_on;
  const bool calm_no_refit = calm_on && careful_step;
  if (calm_no_refit)
    std::fprintf(stderr,
                 "[calm] the careful step end: no re-fit while the calm surface is on (each re-fit changes the "
                 "calm term's push, and the skin would move again every few rounds)\n");
  // THE SKIN'S SLOPE: |grad phi| over the design cubes the zero set passes through (phi changes sign to a face
  // neighbour), gathered in the grid's order and sorted, so the same values at any thread count. Returns how many
  // cubes; the 10th percentile, the median and the 90th percentile out.
  auto skin_slope = [&](const std::vector<double>& ph, double* p10, double* med, double* p90) -> int {
    std::vector<double> sl;
    for (int kz = 0; kz < nz; ++kz)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          const std::size_t v = plsm_at(nx, ny, i, j, kz);
          if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
          const bool solid = ph[v] < 0.0;
          const bool skin = (i > 0 && (ph[plsm_at(nx, ny, i - 1, j, kz)] < 0.0) != solid) ||
                            (i + 1 < nx && (ph[plsm_at(nx, ny, i + 1, j, kz)] < 0.0) != solid) ||
                            (j > 0 && (ph[plsm_at(nx, ny, i, j - 1, kz)] < 0.0) != solid) ||
                            (j + 1 < ny && (ph[plsm_at(nx, ny, i, j + 1, kz)] < 0.0) != solid) ||
                            (kz > 0 && (ph[plsm_at(nx, ny, i, j, kz - 1)] < 0.0) != solid) ||
                            (kz + 1 < nz && (ph[plsm_at(nx, ny, i, j, kz + 1)] < 0.0) != solid);
          if (skin) sl.push_back(plsm_grad_mag(nx, ny, nz, ph, i, j, kz, h));
        }
    if (sl.empty()) return 0;
    std::sort(sl.begin(), sl.end());
    const std::size_t m = sl.size() - 1;
    *p10 = sl[static_cast<std::size_t>(0.1 * m)];
    *med = sl[static_cast<std::size_t>(0.5 * m)];
    *p90 = sl[static_cast<std::size_t>(0.9 * m)];
    return static_cast<int>(sl.size());
  };
  // ★ A CAREFUL STEP WITH THE CALM SURFACE OFF HOLDS THE SKIN'S SLOPE BY RESCALING, NOT BY THE RE-FIT
  // (PlsmOptions::careful_rescale; the careful-settle study, 12-12/13). The re-fit every refit_every rounds puts
  // phi's slope back to one, but it is a least-squares fit on the basis (a knot every 2 cubes), and where the
  // basis cannot follow the skin it moves the skin by its fit error, differently each time (the motor mount at
  // 32, 4.2 mm cubes, 168 design cubes: up to 1.8 mm rms a re-fit); the step then spends the next rounds moving
  // back, lands somewhere a little different, and never counts as stopped changing (300-round cap). So at the
  // end of each round EVERY coefficient is multiplied by 1 / (the skin's median slope): phi is linear in them,
  // so its zero set (the skin) does not move, the median is one and the move limit is a length again. The
  // optimiser's state is in the same units and is scaled with them. A rescale cannot hold the SPREAD of the slope
  // along the skin; a real re-fit is the backstop once the spread (10th and 90th percentile over the median)
  // leaves careful_spread times the spread the last fit left (measured the round after that fit), or a rescale
  // would carry a coefficient past the coefficient box, no sooner than refit_every rounds after the last fit;
  // settle_skip_refit leaves that re-fit's two moves out of the quiet count (10c's rule). The calm surface on
  // (calm_no_refit), the net move (the preview) and remove only: as written (the same bytes).
  const bool careful_rescale = plsm.careful_rescale && careful_step && !calm_on;
  if (plsm.careful_rescale && !(plsm.careful_spread > 1.0))
    throw std::invalid_argument("plsm_optimize: careful_spread must be > 1");
  int careful_last_fit = 0;                           // the round of the last fit (0: the seed's)
  double careful_ref10 = -1.0, careful_ref90 = -1.0;  // the spread the last fit left (-1: measure it next round)
  if (careful_rescale)
    std::fprintf(stderr,
                 "[settle] the careful step, the calm surface off: the skin's median slope held at one by rescaling "
                 "every coefficient each round (the skin does not move); a re-fit only once the slope's spread "
                 "leaves %.3g x the spread the last fit left (no sooner than %d rounds after it), its two moves "
                 "not counted\n",
                 plsm.careful_spread, plsm.refit_every);
  std::deque<std::vector<float>> settle_net_ring;
  if (settle_net)
    std::fprintf(stderr,
                 "[settle] net move: measured against the shape %d counted iterations earlier (the weight "
                 "ramp's held iterations not counted); the limit %.4f of a cube (%.4f mm) is on that net "
                 "move\n",
                 plsm.settle_span, plsm.settle_cubes, plsm.settle_cubes * h);
  // THE COARSE MAP KEPT (stage 7 step 10b; PlsmOptions::map_reuse; fea.hpp MgMapKeeper): one keeper for
  // this step's state solves, so the step's first round always builds; the shape the kept map was built on
  // (`map_occ`, empty: none yet) and its round. Off: nothing here exists and nothing below changes.
  if (plsm.map_reuse && (!(plsm.map_move_cubes > 0.0) || plsm.map_every < 1))
    throw std::invalid_argument("plsm_optimize: map_move_cubes must be > 0 and map_every >= 1");
  std::unique_ptr<MgMapKeeper> map_keeper;
  if (plsm.map_reuse) {
    map_keeper = std::make_unique<MgMapKeeper>();
    std::fprintf(stderr,
                 "[map] the coarse map is kept between rounds (its coarse stiffness made again for each solve where "
                 "cubes changed, exactly as a build): built afresh at the step's first round, when the shape has "
                 "moved more than %.3f of a cube (%.3f mm) since it was built, and every %d rounds\n",
                 plsm.map_move_cubes, plsm.map_move_cubes * h, plsm.map_every);
  }
  // CARVE MEMORY (brief_carve_memory B2; fea.hpp MgMapAsideScope): while the step runs, a solve outside the state
  // solves (the margin probe's, a frame's own estimate) sets the idle kept map aside before it builds its own solver,
  // so the two never sit side by side; the next round builds a fresh map, the kept one byte for byte.
  std::optional<MgMapAsideScope> map_aside;
  if (map_keeper) map_aside.emplace(map_keeper.get());
  std::vector<double> map_occ;
  int map_it = 0, map_moved = 0, map_every_n = 0, map_fresh = 0, map_rounds = 0, map_built_rounds = 0;
  int map_after_aside = 0, map_aside_seen = 0;
  // THE SOFT FLOOR (stage 7 step 10c; PlsmOptions::soft_floor_band_mm): each design cell's push factor near the
  // design box's faces (empty: off, nothing below reads it). The distance to kept cells is a 3x3x3 chamfer (two
  // passes), in mm.
  std::vector<double> soft_f;
  if (plsm.soft_floor_band_mm > 0.0) {
    if (!(plsm.soft_floor_cost >= 0.0) || !(plsm.soft_floor_box_max.x > plsm.soft_floor_box_min.x) ||
        !(plsm.soft_floor_box_max.y > plsm.soft_floor_box_min.y) ||
        !(plsm.soft_floor_box_max.z > plsm.soft_floor_box_min.z))
      throw std::invalid_argument("plsm_optimize: the soft floor needs a cost >= 0 and a design box");
    std::vector<double> dk(n, 1e30);
    for (std::size_t v = 0; v < n; ++v)
      if (grid.tags[v] != VoxelTag::Empty && eff[v] == MaskValue::FrozenSolid) dk[v] = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
      const int sgn = pass == 0 ? 1 : -1;
      for (int kk = 0; kk < nz; ++kk)
        for (int jj = 0; jj < ny; ++jj)
          for (int ii = 0; ii < nx; ++ii) {
            const int k = pass == 0 ? kk : nz - 1 - kk, j = pass == 0 ? jj : ny - 1 - jj,
                      i = pass == 0 ? ii : nx - 1 - ii;
            const std::size_t v = plsm_at(nx, ny, i, j, k);
            double best = dk[v];
            for (int dz = -1; dz <= 1; ++dz)
              for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                  const int o = dz * 9 + dy * 3 + dx;  // the half of the neighbours this pass has visited
                  if (sgn * o >= 0) continue;
                  const int a = i + dx, b = j + dy, c = k + dz;
                  if (a < 0 || b < 0 || c < 0 || a >= nx || b >= ny || c >= nz) continue;
                  const double step = h * std::sqrt(static_cast<double>(dx * dx + dy * dy + dz * dz));
                  best = std::min(best, dk[plsm_at(nx, ny, a, b, c)] + step);
                }
            dk[v] = best;
          }
    }
    const double band = plsm.soft_floor_band_mm;
    const Vec3& lo = plsm.soft_floor_box_min;
    const Vec3& hi = plsm.soft_floor_box_max;
    soft_f.assign(n, 1.0);
    long long nband = 0;
    double fmin = 1.0;
    for (int k = 0; k < nz; ++k)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          const std::size_t v = plsm_at(nx, ny, i, j, k);
          if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
          const Vec3 c = grid.voxel_center(i, j, k);
          const double d = std::min({c.x - lo.x, hi.x - c.x, c.y - lo.y, hi.y - c.y, c.z - lo.z, hi.z - c.z});
          if (d >= band) continue;
          double ramp = 1.0 - std::max(d, 0.0) / band;
          ramp *= ramp;
          const double wk = std::clamp((dk[v] - 2.0) / 4.0, 0.0, 1.0);  // 0 within 2 mm of a kept cell, 1 from 6
          soft_f[v] = 1.0 / (1.0 + plsm.soft_floor_cost * ramp * wk);
          fmin = std::min(fmin, soft_f[v]);
          if (soft_f[v] < 1.0) ++nband;
        }
    std::fprintf(stderr,
                 "[soft floor] within %.2f mm of the design box's faces: %lld design cells' push discounted (the "
                 "strongest x %.3f, plastic there up to %.2f times dearer)\n",
                 band, nband, fmin, fmin > 0.0 ? 1.0 / fmin : 0.0);
  }
  int refit_cg_iters_max = 0;  // stage 3: the re-fit's own convergence, reported
  double refit_rel_resid_max = 0.0;
  double refit_wall_s = 0.0;
  FeaSolution warm;
  bool have_warm = false;
  bool non_convergent = false;
  int non_convergent_iteration = 0;
  double non_convergent_residual = 0.0;
  double non_convergent_tolerance = 0.0;
  bool cancelled = false;
  int done_iters = 0;

  // ── ★ THE STEP-BACK (connection rule only; TOReview 2026-11-27 01:26Z, from the
  //    reviewer's ruling 00:22Z). Under TOPOPT_CONNECTION=support a state solve
  //    REFUSES a design whose applied load reaches no support (FeaLoadUnheld, a
  //    SolverNonConvergence), and today that ends the rung. Here the rung keeps the
  //    design of its last state solve that succeeded (alpha as solved, and the MMA
  //    state that goes with it; the sub-cell cache is rebuilt from alpha at the top
  //    of every iteration, so alpha carries it), and on an unheld load it goes back
  //    to that design with the move limit halved, up to kStepBacksPerRung times. The
  //    fourth unheld load, and any real non-convergence, end the rung as today.
  //    Switch off = today's bytes: nothing is kept, and move_scale stays 1.0 (an
  //    exact multiply). TOPOPT_STEP_BACK=off turns it off under the rule too, for
  //    the off/on measurement.
  const bool connection_rule = to_connection_rule_on();
  const bool step_back_on = connection_rule && [] {
    const char* v = std::getenv("TOPOPT_STEP_BACK");
    return v == nullptr || std::string(v) != "off";
  }();
  constexpr int kStepBacksPerRung = 3;
  int step_backs = 0;
  double move_scale = 1.0;
  int kept_iter = 0;  // 0 = no state solve of this rung has succeeded yet
  std::vector<double> kept_alpha;
  PlsmMmaState kept_mma;
  int kept_mma_iter = 0;
  ScenarioSolveState kept_scenarios;
  // SimpOptimizeResult::stop_cause_load_unheld (TOReview c4d5e24a): under the rule,
  // why the rung ended non-convergent (1 an unheld load, 0 a real non-convergence),
  // because a step-back makes the solver's counter grow without ending the rung on
  // it. -1 with the rule off.
  int stop_cause_load_unheld = -1;

  // Bound BEFORE the loop, because the per-iteration record is part of
  // `SimpOptimizeResult`'s contract and is filled as the loop runs.
  SimpOptimizeResult& r = out.optimization;

  const double tol_tight = options.cg_tolerance;
  const double tol_loose = plsm.cg_tolerance_loose > tol_tight
                               ? plsm.cg_tolerance_loose
                               : tol_tight;

  for (int it = 1; it <= plsm.max_iterations; ++it) {
    if (options.cancel && *options.cancel) { cancelled = true; break; }
    const double t_it0 = steady_s();
    // Baselines for this design iteration's WORK COUNTERS, read here so the
    // delta at the observe hook spans exactly one iteration. Both are global
    // monotone counters; taking a delta is the only correct way to attribute
    // them, and the SIMP loop does the same (simp.cpp, `s.solves0`/`s.matvecs0`).
    const long long solves0 = simp_compliance_call_count();
    const long long matvecs0 = fea_matvec_count();

    // ★ THE OFFSET IS ADDED TO EVERY COEFFICIENT, NOT TO PHI. That keeps phi
    // inside the span of the basis — the whole representation claim would be void
    // if the design carried a per-voxel term beside it — and it moves the surface
    // by offset * sum_i psi_i, which is a near-rigid move because psi_sum is
    // nearly constant in the interior.
    // ── ★ THE SUB-CELL SAMPLE CACHE, BUILT ONCE PER ITERATION ──────────────
    //
    // Before the offset, so the bisection can evaluate a candidate THROUGH the
    // cache (phi = Psi alpha, so alpha_i += c moves every sample by c * SUM psi
    // exactly) instead of re-evaluating the basis a hundred times. The chosen
    // offset is then folded into the cache by that same identity, so the samples
    // the density and the sensitivity read are the samples of the alpha the
    // state solve is about to run on — not a rebuild that could differ.
    if (frac) {
      const double t_fb = steady_s();
      plsm_frac_build(nx, ny, nz, L, basis, alpha, sample, fk, threads, fcache);
      out.frac_sample_wall_s += steady_s() - t_fb;
      refresh_frac_gradscale();
    }
    if (ro_on) {
      if (ro_lim.empty()) ro_start_samples();
      ro_reach_now = false;
    }
    // Stage 6 (TOReview 11-28): under a volume-minimising hook the volume fraction sets
    // the STARTING volume only; shifting back to it every iteration would hold the
    // volume there. Iteration 1 shifts as today; later ones do not (offset 0).
    double offset = (hooked && it > 1 && hook_out.minimise_volume)
                        ? 0.0
                        : solve_offset(target_now);
    // The slow weight ramp: the volume is held at or above this iteration's floor.
    ramp_floor = 0.0;
    if (ramp_steps > 0 && it <= ramp_steps) {
      if (ramp_v0 < 0.0) ramp_v0 = active_volume_at(0.0);
      ramp_floor = ramp_v0 * (1.0 - static_cast<double>(it) / static_cast<double>(ramp_steps));
      if (active_volume_at(offset) < ramp_floor) {
        if (ro_on) ro_reach_now = false;
        offset = solve_offset(ramp_floor);
        ++ramp_held;
      }
    }
    for (double& c : alpha) c += offset;
    if (frac) plsm_frac_shift(fcache, offset);
    if (ro_on)  // REMOVE ONLY: every sample held at or above the previous iteration's map
      for (std::size_t o = 0; o < fcache.phis.size(); ++o) fcache.phis[o] = std::max(fcache.phis[o], ro_lim[o]);
    sync();
    if (frac) {
      // |grad phi| moved with the offset (psi_sum is not exactly constant), and
      // the bandwidth is a function of it. One more pass rather than a stale
      // field: it is 468k central differences against a 28 s state solve.
      refresh_frac_gradscale();
      out.frac_cut_cells = fcache.n_boundary;
      out.frac_full_cells = fcache.n_full;
      out.frac_empty_cells = fcache.n_empty;
    }
    build_fields(0.0);
    if (ro_on) {
      // REMOVE ONLY, the check (every iteration): solid samples where the previous map had none
      // (0 by construction, counted rather than assumed), and the design volume. The fill of a
      // cell can still rise a little where no sample moved, because the smoothing width of the
      // fraction (eps, from |grad phi|) changes: reported apart as "fill rise".
      const int kk = fcache.per_cell();
      std::size_t added = 0;
      for (std::size_t o = 0; o < fcache.phis.size(); ++o)
        if (fcache.phis[o] < 0.0 && !(ro_lim[o] < 0.0)) ++added;
      double vol = 0.0, rise = 0.0;
      for (std::size_t v = 0; v < n; ++v) {
        if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
        vol += occ[v];
        if (!ro_occ_prev.empty()) rise += std::max(0.0, occ[v] - ro_occ_prev[v]);
      }
      const double vox = h * h * h, na = fb.n_active > 0 ? static_cast<double>(fb.n_active) : 1.0;
      std::fprintf(stderr,
                   "[remove-only] it %d: design %.1f mm^3 (%.5f of the design space; target %.5f%s), "
                   "offset %.4g; solid added where the previous map had none: %.4f mm^3 (%zu samples); "
                   "fill rise from the smoothing width %.4f mm^3\n",
                   it, vol * vox, vol / na, std::max(target_now, ramp_floor) / na,
                   ro_reach_now ? ", OUT OF REACH: held at the previous map" : "", offset,
                   static_cast<double>(added) * vox / kk, added, rise * vox);
      ro_added_all += added;
      ro_soft_rise_max = std::max(ro_soft_rise_max, rise * vox);
      if (ro_reach_now) ++ro_out_of_reach;
      ro_lim = fcache.phis;
      ro_lim_grid = phi;
      ro_occ_prev = occ;
    }

    // ── THE STATE SOLVE. Core's, unmodified. ────────────────────────────────
    //
    // S3: LOOSE + WARM. The tolerance is already an argument and the warm start
    // is now honoured by the matrix-free path (SimpOptions::matfree_warm_start
    // wires it for SIMP; here it is passed directly). PR 324 measured the pair at
    // 76% fewer solver steps and 59% less wall on the same design to seven
    // significant figures. The FINAL compliance solve below and every
    // certification solve stay TIGHT and COLD.
    SimpCompliance sc;
    const long long unheld0 = connection_rule ? fea_matfree_load_unheld_count() : 0;
    // THE COARSE MAP KEPT (stage 7 step 10b): this round's solves run on the kept map unless it is the step's
    // first round, the shape has moved more than map_move_cubes since the map was built, or map_every rounds
    // have passed; then the round's first solve builds one. Only these solves see the keeper (its scope ends
    // with them): the probes, the certification and the checks build their own maps, as without it.
    std::optional<MgMapKeepScope> map_scope;
    const char* map_why = nullptr;
    if (map_keeper) {
      ++map_rounds;
      double moved = 0.0;
      if (map_occ.empty()) {
        map_why = "the step's first round";
      } else if (it - map_it >= plsm.map_every) {
        map_why = "every";
      } else {
        moved = plsm_map_move_cubes(grid, eff, nx, ny, nz, occ, map_occ);
        if (moved > plsm.map_move_cubes) map_why = "moved";
      }
      map_scope.emplace(map_keeper.get(), map_why == nullptr);
      if (map_why != nullptr && map_why[0] == 'm')
        std::fprintf(stderr, "[map] it %d: a fresh coarse map: the shape moved %.4f of a cube since round %d "
                     "(the limit %.3f)\n", it, moved, map_it, plsm.map_move_cubes);
      else if (map_why != nullptr && map_why[0] == 'e')
        std::fprintf(stderr, "[map] it %d: a fresh coarse map: %d rounds since round %d\n", it, it - map_it,
                     map_it);
    }
    try {
      // LOAD SCENARIOS: every scenario, each warm-started, the smooth max governs.
      sc = !options.scenarios.empty()
               ? simp_scenarios_compliance(grid, params, rho, options.scenarios, tol_loose,
                                           options.cg_max_iterations, options.solver,
                                           scenario_state, true)
               : simp_compliance(grid, params, rho, live_bcs, loads, tol_loose,
                           options.cg_max_iterations,
                           (plsm.warm_start && have_warm) ? &warm : nullptr,
                           nullptr, options.solver);
    } catch (const SolverNonConvergence& e) {
      if (step_back_on && kept_iter > 0 && step_backs < kStepBacksPerRung &&
          fea_matfree_load_unheld_count() > unheld0) {
        // An unheld load, not a solver that failed: back to the kept design. `warm`
        // was not touched by the refused solve (it throws before the assignment
        // below), so it is still the kept design's solution.
        ++step_backs;
        move_scale *= 0.5;
        alpha = kept_alpha;
        mma_state = kept_mma;
        mma_iter = kept_mma_iter;
        if (!options.scenarios.empty()) scenario_state = kept_scenarios;
        sync();  // phi follows alpha before the next offset bisection reads it
        int pieces = 0;
        long long voxels = 0;
        fea_matfree_last_load_unheld(&pieces, &voxels);
        std::fprintf(stderr,
                     "[step-back] rung vf %.4g: the load lost its path at iteration %d "
                     "(%d piece(s), %lld voxels cut off); back to iteration %d, move limit "
                     "halved (%d of %d)\n",
                     options.volume_fraction, it, pieces, voxels, kept_iter, step_backs,
                     kStepBacksPerRung);
        // A step-back iteration records nothing: no row in iterations.csv (its
        // number is skipped), no keyframe or observe call, and done_iters is not
        // set by it (stage 3 file, TOReview's pre-review 11-27).
        continue;
      }
      non_convergent = true;
      if (connection_rule)
        stop_cause_load_unheld = fea_matfree_load_unheld_count() > unheld0 ? 1 : 0;
      // The CG iteration count the failing solve reached (simp.hpp's contract), not
      // the design step; and the tolerance it ran at.
      non_convergent_iteration = e.iterations;
      non_convergent_residual = e.residual;
      non_convergent_tolerance = tol_loose;
      break;
    }
    if (map_keeper) {  // stage 7 step 10b: a map built this round is now the kept one; this round's shape is its
      const int aside_now = map_keeper->counts().set_aside;
      const bool was_aside = aside_now > map_aside_seen;
      map_aside_seen = aside_now;
      if (map_scope->built() > 0) {
        map_occ = occ;
        map_it = it;
        ++map_built_rounds;
        if (map_why == nullptr && was_aside) ++map_after_aside;  // B2: set aside for another solver since
        else if (map_why == nullptr) ++map_fresh;  // the kept map could not serve (fea.hpp MgMapKeeper::Counts)
        else if (map_why[0] == 'm') ++map_moved;
        else if (map_why[0] == 'e') ++map_every_n;
      }
      map_scope.reset();
    }
    if (plsm.warm_start) { warm = sc.solution; have_warm = true; }
    if (step_back_on) {  // the design this solve succeeded on, before MMA moves it
      kept_iter = it;
      kept_alpha = alpha;
      kept_mma = mma_state;
      kept_mma_iter = mma_iter;
      if (!options.scenarios.empty()) kept_scenarios = scenario_state;
    }
    if (bearing && it % kPlsmContactEvery == 0)
      (void)contact_update(contact_bcs, sc.solution.u);
    out.total_solve_wall_s += sc.t_solve_ms / 1000.0;

    double active_sum = 0.0;
    for (std::size_t v = 0; v < n; ++v)
      if (grid.tags[v] != VoxelTag::Empty && eff[v] == MaskValue::Active)
        active_sum += occ[v];
    const double achieved =
        fb.n_active > 0 ? active_sum / static_cast<double>(fb.n_active) : 0.0;

    // ★ STAGE 6: THE CONSTRAINT HOOK (stage-6-generative.md 4.7). Once per iteration,
    // after the state solve and the volume sum, before the sensitivities. Empty: not
    // called, and nothing below changes (the same bytes).
    if (hooked) {
      PlsmHookInput hin;
      hin.iteration = it;
      hin.grid = &grid;
      hin.params = &params;
      hin.fill = &rho;
      hin.alpha = &alpha;  // the alpha that built rho (the offset applied before build_fields)
      hin.mask = &eff;
      if (!options.scenarios.empty()) {
        for (std::size_t s = 0; s < options.scenarios.size(); ++s) {
          hin.u.push_back(s < scenario_state.warm.size() ? &scenario_state.warm[s] : nullptr);
          hin.bcs.push_back(&options.scenarios[s].bcs);
          hin.loads.push_back(&options.scenarios[s].loads);
        }
      } else {
        hin.u.push_back(&sc.solution);
        hin.bcs.push_back(&live_bcs);
        hin.loads.push_back(&loads);
      }
      hin.volume = active_sum;
      hin.volume_target = target_now;
      hin.compliance = sc.compliance;
      hook_out = plsm.constraint_hook(hin);
      if (hook_out.dg_dfill.size() != hook_out.g.size())
        throw std::invalid_argument("plsm_optimize: constraint hook: dg_dfill.size() != g.size()");
      for (const std::vector<double>& d : hook_out.dg_dfill)
        if (d.size() != n)
          throw std::invalid_argument("plsm_optimize: constraint hook: a dg_dfill is not one value per voxel");
      hook_stop_now = hook_out.stop;
      // Stage 6: a new volume target, held from here (this iteration's volume
      // constraint and every later offset); minimise_volume stays false.
      if (hook_out.target_volume > 0.0) target_now = hook_out.target_volume;
    }

    const bool calm_ship_ok = !calm_on || (calm_full_it > 0 && it >= calm_full_it + 5);
    if (calm_on && calm_ship_ok && !calm_ship_reset) {
      calm_ship_reset = true;
      out.calm_ship_from = it;
      best_compliance = std::numeric_limits<double>::infinity();
      light_volume = std::numeric_limits<double>::infinity();
      peak_restart = true;
      stale_probes = 0;
    }
    // The slow weight ramp: iterates the ramp holds ABOVE the target weight ship only if no
    // later one reaches it (the stiffest iterate would be an early heavy one: the v4 stand at
    // 64, ramp 40, 12-02, shipped 231 g printed for today's 62 g). As the calm term does, the
    // choice restarts once, at the first iterate the ramp no longer holds up; the probe skips
    // held iterates. Ramp off: ramp_floor is 0, nothing here changes the run.
    const bool ramp_ship_ok = !(ramp_floor > target_now);
    if (ramp_steps > 0 && ramp_ship_ok && !ramp_ship_reset) {
      ramp_ship_reset = true;
      best_compliance = std::numeric_limits<double>::infinity();
      peak_restart = true;
      stale_probes = 0;
      std::fprintf(stderr, "[ramp] iterates ship from %d (the floor reached the target)\n", it);
    }
    // SHAPE SETTLED (TRIAL, PlsmOptions::settle_cubes): how far the skin moved since the last
    // iteration, on the shape this iteration analysed (occ, after the volume offset). Off: nothing.
    if (settle_on) {
      settle_rho = rho;
      settle_occ = occ;
      settle_alpha = alpha;
      settle_last_iter = it;
      if (ro_on) ro_settle_lim = ro_lim;  // remove only: that iterate's own limited map (it ships)
      if (settle_net) {
        // NET MOVE (stage 7 step 5): this shape against the one settle_span counted iterations ago.
        const bool counts = ramp_ship_ok && calm_ship_ok;
        if (!counts) {
          std::fprintf(stderr, "[settle] it %d: the weight ramp still holds: not counted\n", it);
        } else {
          const std::size_t sy = static_cast<std::size_t>(nx),
                            sz = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
          std::vector<float> now;
          if (!settle_net_ring.empty()) now.reserve(settle_net_ring.back().size());
          double tv = 0.0;
          for (int k = 0; k < nz; ++k)
            for (int j = 0; j < ny; ++j)
              for (int i = 0; i < nx; ++i) {
                const std::size_t v = plsm_at(nx, ny, i, j, k);
                if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
                now.push_back(static_cast<float>(occ[v]));
                // |grad f| by central differences (one-sided at the grid's edge), in 1/cells
                const double gx = (occ[i + 1 < nx ? v + 1 : v] - occ[i > 0 ? v - 1 : v]) /
                                  ((i + 1 < nx ? 1.0 : 0.0) + (i > 0 ? 1.0 : 0.0));
                const double gy = (occ[j + 1 < ny ? v + sy : v] - occ[j > 0 ? v - sy : v]) /
                                  ((j + 1 < ny ? 1.0 : 0.0) + (j > 0 ? 1.0 : 0.0));
                const double gz = (occ[k + 1 < nz ? v + sz : v] - occ[k > 0 ? v - sz : v]) /
                                  ((k + 1 < nz ? 1.0 : 0.0) + (k > 0 ? 1.0 : 0.0));
                tv += std::sqrt(gx * gx + gy * gy + gz * gz);
              }
          if (!settle_net_ring.empty() && settle_net_ring.front().size() != now.size()) {
            std::fprintf(stderr, "[settle] it %d: the design cells changed; the net count starts again\n", it);
            settle_net_ring.clear();
            settle_quiet = 0;
          }
          if (settle_net_ring.size() >= static_cast<std::size_t>(plsm.settle_span)) {
            const std::vector<float>& then = settle_net_ring.front();
            double moved_cells = 0.0;
            for (std::size_t c = 0; c < now.size(); ++c)
              moved_cells += std::fabs(static_cast<double>(now[c]) - static_cast<double>(then[c]));
            // net volume between the two shapes / skin area, in cubes
            const double move_cubes = tv > 0.0 ? moved_cells / tv : 0.0;
            settle_quiet = move_cubes < plsm.settle_cubes ? settle_quiet + 1 : 0;
            out.settle_iterations.push_back(it);
            out.settle_symdiff_mm3.push_back(moved_cells * h * h * h);
            out.settle_skin_mm2.push_back(tv * h * h);
            out.settle_move_mm.push_back(move_cubes * h);
            out.settle_quiet.push_back(settle_quiet);
            std::fprintf(stderr,
                         "[settle] it %d: net move over %d counted iterations %.4f mm (%.4f of a cube; %.0f "
                         "mm^3 over %.0f mm^2 of skin); quiet %d of %d (under %.4f of a cube = %.4f mm)\n",
                         it, plsm.settle_span, move_cubes * h, move_cubes, moved_cells * h * h * h, tv * h * h,
                         settle_quiet, plsm.settle_rounds, plsm.settle_cubes, plsm.settle_cubes * h);
            if (settle_quiet >= plsm.settle_rounds) {
              settle_stop_now = true;
              out.settle_iteration = it;
            }
            settle_net_ring.pop_front();
          } else {
            std::fprintf(stderr, "[settle] it %d: counted %zu of %d before the first net move\n", it,
                         settle_net_ring.size() + 1, plsm.settle_span + 1);
          }
          settle_net_ring.push_back(std::move(now));
        }
      } else if (!settle_prev_occ.empty()) {
        const std::size_t sy = static_cast<std::size_t>(nx),
                          sz = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
        double moved_cells = 0.0, tv = 0.0;
        for (int k = 0; k < nz; ++k)
          for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
              const std::size_t v = plsm_at(nx, ny, i, j, k);
              if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
              moved_cells += std::fabs(occ[v] - settle_prev_occ[v]);
              // |grad f| by central differences (one-sided at the grid's edge), in 1/cells
              const double gx = (occ[i + 1 < nx ? v + 1 : v] - occ[i > 0 ? v - 1 : v]) /
                                ((i + 1 < nx ? 1.0 : 0.0) + (i > 0 ? 1.0 : 0.0));
              const double gy = (occ[j + 1 < ny ? v + sy : v] - occ[j > 0 ? v - sy : v]) /
                                ((j + 1 < ny ? 1.0 : 0.0) + (j > 0 ? 1.0 : 0.0));
              const double gz = (occ[k + 1 < nz ? v + sz : v] - occ[k > 0 ? v - sz : v]) /
                                ((k + 1 < nz ? 1.0 : 0.0) + (k > 0 ? 1.0 : 0.0));
              tv += std::sqrt(gx * gx + gy * gy + gz * gz);
            }
        // volume between the two shapes / skin area, in cubes: (cells * h^3) / (tv * h^2) / h
        const double move_cubes = tv > 0.0 ? moved_cells / tv : 0.0;
        const bool counts = ramp_ship_ok && calm_ship_ok;
        // 10c's rule (the soft floor's; with PlsmOptions::settle_skip_refit, any step's): the two moves measured
        // across a re-fit neither count nor break the quiet run.
        const bool soft_floor_skip = !soft_f.empty() && plsm.soft_floor_cost > 0.0;
        const bool across_refit =
            (soft_floor_skip || plsm.settle_skip_refit) && settle_refit_it > 0 && it - settle_refit_it <= 2;
        if (!across_refit) settle_quiet = counts && move_cubes < plsm.settle_cubes ? settle_quiet + 1 : 0;
        out.settle_iterations.push_back(it);
        out.settle_symdiff_mm3.push_back(moved_cells * h * h * h);
        out.settle_skin_mm2.push_back(tv * h * h);
        out.settle_move_mm.push_back(move_cubes * h);
        out.settle_quiet.push_back(settle_quiet);
        std::fprintf(stderr,
                     "[settle] it %d: the skin moved %.4f mm (%.4f of a cube; %.0f mm^3 between this "
                     "shape and the last over %.0f mm^2 of skin); quiet %d of %d (under %.4f of a cube "
                     "= %.4f mm)%s\n",
                     it, move_cubes * h, move_cubes, moved_cells * h * h * h, tv * h * h, settle_quiet,
                     plsm.settle_rounds, plsm.settle_cubes, plsm.settle_cubes * h,
                     across_refit ? (soft_floor_skip ? " (across a re-fit with the soft floor on: not counted, the run kept)"
                                                     : " (across a re-fit: not counted, the run kept)")
                     : counts     ? ""
                                  : " (the weight ramp still holds: not counted)");
        if (settle_quiet >= plsm.settle_rounds) {
          settle_stop_now = true;
          out.settle_iteration = it;
        }
      }
      if (!settle_net) settle_prev_occ = occ;
    }
    if (sc.compliance < best_compliance) {
      best_compliance = sc.compliance;
      if (calm_log) best_phi = phi;
      best_rho = rho;
      if (ro_on) ro_best_lim = ro_lim;
      best_occ = occ;
      best_alpha = alpha;
      best_iter = it;
    }
    if (hooked && hook_out.minimise_volume) {  // stage 6: see light_rho
      last_rho = rho;
      if (calm_log) last_phi = phi;
      last_occ = occ;
      last_alpha = alpha;
      last_iter = it;
      if (hook_out.feasible && active_sum < light_volume) {
        light_volume = active_sum;
        light_rho = rho;
        if (calm_log) light_phi = phi;
        light_occ = occ;
        light_alpha = alpha;
        light_iter = it;
      }
    }

    // ── ★★ THE MARGIN PROBE, ON ITS CADENCE ─────────────────────────────────
    //
    // HERE, and not at the bottom of the loop, because `rho`, `occ` and `alpha`
    // describe ONE design at exactly this point: the MMA update below moves
    // alpha, and a probe taken after it would certify a field that no longer
    // belongs to the coefficients stored beside it.
    //
    // ★ A PROBE THAT IS NOT LOAD-PATH CONNECTED IS DISCARDED, NOT RECORDED AS A
    // PEAK. A severed design measures ~zero stress and therefore an enormous and
    // meaningless margin; taking the maximum over margins without that guard
    // would make the rule select the worst design in the run. The same is true
    // of a certification solve that did not converge.
    if (margin_rule && ramp_ship_ok && it % probe_every == 0) {
      // Test P (TOReview's ruling 11-28): with the switch on, the probe starts from
      // this iteration's solution of the same rho (same tolerance); off, it is cold.
      PlsmMarginProbe mp;
      if (!estimate_on) {
        mp = plsm.margin_probe(rho, surf.on && options.scenarios.empty() ? &sc.solution : nullptr);
      } else {
        // THE PREVIEW'S PROBE (stage 7 step 6): the estimate; the run's first one (and every one
        // with the diagnostic) beside the full probe.
        mp = plsm.margin_estimate(rho, options.scenarios.empty() ? &sc.solution : nullptr);
        if (!estimate_checked || plsm.margin_estimate_compare_all) {
          const PlsmMarginProbe full =
              plsm.margin_probe(rho, surf.on && options.scenarios.empty() ? &sc.solution : nullptr);
          out.margin_probe_wall_s += full.wall_s;
          const bool both_ok = full.load_path_ok && !full.non_convergent && mp.load_path_ok &&
                               !mp.non_convergent && full.margin > 0.0;
          const double off = both_ok ? std::fabs(mp.margin - full.margin) / full.margin : 1.0;
          std::fprintf(stderr,
                       "[probe] it %d: estimate %.4f (%.2f s) against the full probe %.4f (%.2f s): %.2f %% "
                       "off%s\n",
                       it, mp.margin, mp.wall_s, full.margin, full.wall_s, off * 100.0,
                       both_ok ? "" : " (one of them has no load path or did not converge)");
          if (!estimate_checked) {
            estimate_checked = true;
            if (!(off <= plsm.margin_estimate_band)) {
              estimate_on = false;
              probe_every = 2 * plsm.margin_probe_every;
              mp = full;
              std::fprintf(stderr,
                           "[probe] the estimate is more than %.0f %% off: the full probe from here, every %d "
                           "iterations\n",
                           plsm.margin_estimate_band * 100.0, probe_every);
            }
          }
        }
      }
      out.margin_probe_iterations.push_back(it);
      out.margin_probe_values.push_back(mp.margin);
      out.margin_probe_load_path_ok.push_back(
          static_cast<char>(mp.load_path_ok && !mp.non_convergent ? 1 : 0));
      out.margin_probe_wall_s += mp.wall_s;
      if (plsm.on_margin_probe) plsm.on_margin_probe(it, mp);
      if (mp.load_path_ok && !mp.non_convergent) {
        // What the rule watches: the design's own margin when the driver supplies
        // it (stage 1, ledger P-15), else the certified one.
        const double watched = mp.design_margin > 0.0 ? mp.design_margin : mp.margin;
        const bool improved =
            peak_iter < 0 || peak_restart ||
            watched > peak_watched * (1.0 + plsm.margin_plateau_tol);
        if (improved) {
          peak_watched = watched;
          peak_margin = mp.margin;
          peak_iter = it;
          peak_rho = rho;
          if (ro_on) ro_peak_lim = ro_lim;
          if (calm_log) peak_phi = phi;
          peak_restart = false;
          peak_occ = occ;
          peak_alpha = alpha;
          stale_probes = 0;
        } else {
          // ★ The peak is KEPT even when a later probe is nominally higher but
          // inside the tolerance: the design that ships is the one whose margin
          // was measured, and re-selecting on noise would make the shipped
          // design depend on the reproduction floor.
          if (calm_ship_ok) {
            ++stale_probes;
            if (stale_probes >= plsm.margin_plateau_probes) margin_stop_now = true;
          }
        }
      }
    }

    // ── THE SHAPE DERIVATIVE, WITH THE SURFACE DELTA ────────────────────────
    //
    // dJ/dalpha_i     = integral (C:eps(u):eps(u)) psi_i DH_eta(phi) |grad phi|
    // dV/dalpha_i     = integral            -1     psi_i DH_eta(phi) |grad phi|
    //
    // Both carry the IDENTICAL factor, so it comes out front: `delta` is that
    // factor and the two sensitivities differ only in replacing the energy
    // density by a constant. The delta is evaluated at phi ITSELF because the
    // volume offset has already been folded into the coefficients, so {phi = 0}
    // is the one interface the ersatz, the constraint and this delta all read.
    // ★ UNDER THE FRACTION THE MEASURE CHANGES AND THE `|grad phi|` GOES AWAY.
    // `dfrac[v] = (1/k^3) SUM_s delta_q(phi_s)` is the derivative of f_v with
    // respect to a rigid shift of phi, which is `dS/|grad phi|` by the co-area
    // formula — and `dS/|grad phi|` is what the derivative of a VOLUME FRACTION
    // actually is. The old `DH_eta(phi)*|grad phi|` is `dS`, the CONTINUUM shape
    // derivative's measure, and the two agree only on a true signed distance.
    // This phi is not one, and PR 327 §4 measured what that was costing: up to
    // 23%, flat across two decades of step size.
    if (frac) {
      const double t_fs = steady_s();
      plsm_frac_band(fcache, frac_gs, h, plsm.frac_eps_mult, delta, threads);
      out.frac_sens_wall_s += steady_s() - t_fs;
    }
    for (int k = 0; k < nz; ++k)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          const std::size_t v = plsm_at(nx, ny, i, j, k);
          if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) {
            delta[v] = 0.0;
            raw_vel[v] = 0.0;
            continue;
          }
          if (!frac) {
            const double dh = plsm_dheaviside(phi[v], eta);
            delta[v] =
                dh > 0.0 ? dh * plsm_grad_mag(nx, ny, nz, phi, i, j, k, h) : 0.0;
          }
          // ★ THE WEIGHT. See the two functions at the top of this file: the
          // continuum strain-energy density is right for a LINEAR stiffness law
          // and production's trajectory is SIMP at p = 3. R2 measured the
          // difference at 45-56% on a general direction, flat across step size.
          raw_vel[v] =
              plsm.sens_weight == PlsmSensWeight::Continuum
                  ? energy_from(sc.dcompliance[v], rho[v], params.penalty,
                                params.youngs_modulus)
                  : discrete_weight_from(sc.dcompliance[v], rho_min);
        }

    // SMOOTH THE PUSH (stage 7, stage 4, P1): the energy density smoothed over push_len
    // before it is read at the skin, by both projections below (Psi^T and the scatter).
    if (push_len > 0.0) {
      const double t_ps = steady_s();
      const PushSmoothInfo ps = push_smooth(nx, ny, nz, h, push_len, push_in, raw_vel, threads);
      if (it == 1 || it % 10 == 0)
        std::fprintf(stderr, "[push smooth] it %d: %d CG iterations, residual %.1e, %.0f ms\n", it,
                     ps.iterations, ps.rel_residual, 1e3 * (steady_s() - t_ps));
    }
    // THE SOFT FLOOR (stage 7 step 10c): plastic near a design box face buys less (after the smoothing, as the
    // 12-08 trial did).
    if (!soft_f.empty())
      for (std::size_t v = 0; v < n; ++v) raw_vel[v] *= soft_f[v];

    // ★ THERE IS NO EXPLICIT VOLUME MULTIPLIER HERE, AND PR 324's DESCENT ARM IS
    // WHY THERE WOULD BE. A steepest-descent step needs the delta-weighted mean
    // energy subtracted to make the flow volume-neutral to first order. MMA does
    // not: it is handed dc and dv SEPARATELY and solves its own dual for the
    // multiplier that fits inside this step's asymptotes. Computing a second one
    // here and folding it into dc would price the constraint twice. The residual
    // MMA leaves is what the offset bisection removes at the top of the next
    // iteration, so the two do not fight: one is a projection, the other a
    // search direction.

    // ── THE COEFFICIENT UPDATE: MMA (plsm_mma.hpp — core's mma_update step) ──
    //
    // beta = -alpha so that "design up" means "material in", which is the sign
    // convention core's MMA assumes. dc and dv are the two projections; no
    // Hilbertian extension, because the step alpha <- alpha - dt Psi^T v already
    // moves phi by Psi Psi^T v — the velocity spread over every knot whose
    // support the interface passes through, a positive semi-definite smoothing
    // and therefore still a descent direction. PR 324 ablated the extension under
    // MMA and it changed NOTHING to twelve digits, for a structural reason: MMA
    // consumes SENSITIVITIES and an extension produces a DESCENT DIRECTION, which
    // is not a derivative.
    {
      std::vector<double> dc(L.count(), 0.0), dv(L.count(), 0.0);
      if (frac && plsm.frac_sens_exact) {
        // ★ THE SCATTER, NOT `Psi^T`. `Psi` is built on the CELL-CENTRE lattice,
        // so `Psi^T` evaluates psi_i at the centre and factors it out of the
        // sub-cell sum — the same substitution this change exists to remove,
        // made one level down, and it would have been INVISIBLE (still a descent
        // direction, still converges). PR 327 §4(c)(i) priced it: ~15 percentage
        // points of gradient accuracy on a general direction, and NOTHING on a
        // single coefficient, so a single-coefficient check would have said the
        // scatter was unnecessary.
        //
        // The two weights ride the SAME measure and differ only in w — the
        // identity the whole level-set formulation rests on — so one pass over
        // the samples produces both. `raw_vel` is the energy density already
        // recovered above; the volume's weight is 1.
        const double t_fs = steady_s();
        std::vector<double> wc(n, 0.0), wv(n, 0.0);
        for (std::size_t v = 0; v < n; ++v) {
          if (!(delta[v] > 0.0)) continue;
          wc[v] = raw_vel[v];
          wv[v] = 1.0;
        }
        plsm_frac_scatter(fcache, nx, ny, nz, L, basis, frac_gs, h,
                          plsm.frac_eps_mult, wc, dc, wv, dv, threads);
        out.frac_sens_wall_s += steady_s() - t_fs;
      } else {
        std::vector<double> edelta(n, 0.0);
        for (std::size_t v = 0; v < n; ++v) edelta[v] = raw_vel[v] * delta[v];
        plsm_spmv(PsiT, edelta, dc, threads);
        plsm_spmv(PsiT, delta, dv, threads);
      }
      // Stage 6: each hook constraint's gradient on the coefficients, projected
      // exactly as dv is (its weight is a derivative with respect to the fill, as
      // the volume's 1 is), so it is NOT flipped as dc is.
      std::vector<std::vector<double>> dgs;
      if (hooked && !hook_out.g.empty()) {
        const std::size_t m = hook_out.g.size();
        dgs.assign(m, std::vector<double>(L.count(), 0.0));
        if (frac && plsm.frac_sens_exact) {
          const double t_fs = steady_s();
          std::vector<double> wa(n, 0.0), wb(n, 0.0), scratch(L.count(), 0.0);
          for (std::size_t i = 0; i < m; i += 2) {
            std::fill(wa.begin(), wa.end(), 0.0);
            std::fill(wb.begin(), wb.end(), 0.0);
            for (std::size_t v = 0; v < n; ++v) {
              if (!(delta[v] > 0.0)) continue;
              wa[v] = hook_out.dg_dfill[i][v];
              if (i + 1 < m) wb[v] = hook_out.dg_dfill[i + 1][v];
            }
            plsm_frac_scatter(fcache, nx, ny, nz, L, basis, frac_gs, h, plsm.frac_eps_mult,
                              wa, dgs[i], wb, i + 1 < m ? dgs[i + 1] : scratch, threads);
          }
          out.frac_sens_wall_s += steady_s() - t_fs;
        } else {
          std::vector<double> wdelta(n, 0.0);
          for (std::size_t i = 0; i < m; ++i) {
            for (std::size_t v = 0; v < n; ++v) wdelta[v] = hook_out.dg_dfill[i][v] * delta[v];
            plsm_spmv(PsiT, wdelta, dgs[i], threads);
          }
        }
      }
      for (double& c : dc) c = -c;  // material IN lowers compliance
      // ── CALM SURFACE, THE READINGS (calm-auto-research.md 1.2 and 2) ──────────
      // For each band knot i (dv_i above 1e-3 of the largest; under Auto, not near a
      // load, support or frozen voxel), g_i = |dC/dbeta_i| / dV/dbeta_i, the stiffness
      // bought per voxel of plastic there. beta = V* median(g) / C is the volume price in
      // ln C units (V* / V under a volume-minimising hook); eta = 1.4826 median |g_i -
      // the mean of its band neighbours (26)| / median(g), the knot-scale noise of that
      // price. Medians on copies, serial loops: the same bytes at any thread count.
      double rd_beta = -1.0, rd_eta = -1.0;
      std::size_t rd_knots = 0;
      if (calm_auto || (calm_log && (it == 1 || it % 5 == 0))) {
        double dvmax = 0.0;
        for (double x : dv) dvmax = std::max(dvmax, x);
        std::vector<double> gk(L.count(), -1.0), gs;
        for (std::size_t i2 = 0; i2 < L.count(); ++i2)
          if (dv[i2] > 1e-3 * dvmax && (calm_knot_near.empty() || !calm_knot_near[i2])) {
            gk[i2] = std::fabs(dc[i2]) / dv[i2];
            gs.push_back(gk[i2]);
          }
        auto median_of = [](std::vector<double> a) {
          std::nth_element(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(a.size() / 2),
                           a.end());
          return a[a.size() / 2];
        };
        if (gs.size() > 10) {
          const double gm = median_of(gs);
          const bool vol_obj = hooked && hook_out.minimise_volume;
          rd_beta = vol_obj ? (active_sum > 0.0 ? target_volume / active_sum : 1.0)
                            : (sc.compliance > 0.0 ? target_volume * gm / sc.compliance : 0.0);
          std::vector<double> rr;
          for (int c3 = 0; c3 < L.mz; ++c3)
            for (int b3 = 0; b3 < L.my; ++b3)
              for (int a3 = 0; a3 < L.mx; ++a3) {
                const std::size_t i2 = L.at(a3, b3, c3);
                if (gk[i2] < 0.0) continue;
                double sum = 0.0;
                int cnt = 0;
                for (int dz = -1; dz <= 1; ++dz)
                  for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                      if (dx == 0 && dy == 0 && dz == 0) continue;
                      const int a4 = a3 + dx, b4 = b3 + dy, c4 = c3 + dz;
                      if (a4 < 0 || b4 < 0 || c4 < 0 || a4 >= L.mx || b4 >= L.my || c4 >= L.mz)
                        continue;
                      const double gn = gk[L.at(a4, b4, c4)];
                      if (gn < 0.0) continue;
                      sum += gn;
                      ++cnt;
                    }
                if (cnt > 0) rr.push_back(std::fabs(gk[i2] - sum / cnt));
              }
          rd_eta = (rr.size() > 10 && gm > 0.0) ? 1.4826 * median_of(rr) / gm : 0.0;
          rd_knots = gs.size();
        }
      }
      // ── CALM SURFACE AUTO (EXPERIMENTAL; calm-auto-research.md section 6) ──────
      // At a stationary design e/C = (beta/V*)(1 + (w l / beta) H): the term calms
      // bumps (and rounds inside corners) below r* = w l / beta. Auto chooses r* and sets
      // w = beta r* / l:
      //  - r* = min(eta k^2 / (pi^2 a_tol), k): calm until the knot-scale noise leaves a
      //    ripple under half a line width; above one knot spacing k the lattice draws
      //    real shape, so the cap binds and the run says "resolution-limited";
      //  - per voxel, r*(v) = min(r*, 0.1 T(v)), T = the local member thickness (thin
      //    members are protected); the term's weight at v is r*(v) / r*;
      //  - it starts at iteration 10 once the volume is within 5 % of its target, ramps
      //    in over 5 iterations, re-chooses every 5 (beta and eta smoothed, each step
      //    within x0.8-1.25), and is frozen for the last quarter of max_iterations.
      if (calm_auto && rd_beta > 0.0) {
        calm_beta_ema = calm_beta_ema > 0.0 ? 0.7 * calm_beta_ema + 0.3 * rd_beta : rd_beta;
        calm_eta_ema = calm_eta_ema > 0.0 ? 0.7 * calm_eta_ema + 0.3 * rd_eta : rd_eta;
        const bool vol_ok = (hooked && hook_out.minimise_volume) ||
                            std::fabs(active_sum - target_now) <= 0.05 * target_now;
        if (calm_auto_start == 0 && it >= 10 && vol_ok) calm_auto_start = it;
        const bool frozen_now = calm_auto_w > 0.0 && 4 * it > 3 * plsm.max_iterations;
        if (calm_auto_start > 0 && !frozen_now) {
          if ((it - calm_auto_start) % 5 == 0) {
            const double r_raw =
                calm_eta_ema * calm_k_mm * calm_k_mm / (kCalmPi * kCalmPi * calm_atol);
            calm_res_limited = r_raw > calm_k_mm;
            calm_rstar = std::min(r_raw, calm_k_mm);
            if (calm_rstar > 0.0) {
              // T up to r* / gamma is all that can bind: the radius sweep stops there.
              const int cap = static_cast<int>(std::ceil(calm_rstar / kCalmGamma / (2.0 * h))) + 1;
              std::vector<double> T = local_member_thickness_mm(grid, occ, 0.5, cap);
              // the void side of the surface reads the member beside it (2 voxels)
              T = calm_box_max(nx, ny, nz, std::move(T), 2);
              calm_rho.assign(n, 0.0);
              calm_rmin = calm_rstar;
              for (std::size_t v = 0; v < n; ++v) {
                if (!calm_in[v]) continue;
                const double r = std::min(calm_rstar, kCalmGamma * T[v]);
                calm_rho[v] = r / calm_rstar;
                if (occ[v] >= 0.5) calm_rmin = std::min(calm_rmin, r);
              }
              calm_auto_target = calm_beta_ema * calm_rstar / calm_l;
            } else {
              calm_auto_target = 0.0;
            }
          }
          const int j = it - calm_auto_start + 1;
          double wn = j <= 5 ? calm_auto_target * j / 5.0 : calm_auto_target;
          if (j > 5 && calm_auto_w > 0.0)
            wn = std::min(std::max(wn, 0.8 * calm_auto_w), 1.25 * calm_auto_w);
          calm_auto_w = wn;
        }
      }
      const double calm_w_now = calm_auto ? calm_auto_w : calm_w;
      if (calm_on && calm_full_it == 0 && calm_w_now > 0.0 &&
          (!calm_auto || (calm_auto_start > 0 && it - calm_auto_start + 1 >= 5)))
        calm_full_it = it;
      if (calm_log && rd_beta >= 0.0 && (it == 1 || it % 5 == 0)) {
        if (calm_on)
          std::fprintf(stderr,
                       "[calm] it %d: beta %.3f, eta %.3f, %zu band knots, knot %.2f mm; "
                       "w %.4g gives r* %.3f mm%s\n",
                       it, rd_beta, rd_eta, rd_knots, calm_k_mm, calm_w_now,
                       rd_beta > 0.0 ? calm_w_now * calm_l / rd_beta : 0.0,
                       calm_auto ? " (Auto)" : "");
        else
          std::fprintf(stderr,
                       "[calm] it %d: beta %.3f, eta %.3f, %zu band knots, knot %.2f mm\n", it,
                       rd_beta, rd_eta, rd_knots, calm_k_mm);
      }
      // CALM SURFACE, THE TERM: dJ/dbeta = dc / C - w dS/dalpha (beta = -alpha), or
      // dv / V - w dS/dalpha when the hook's objective is the volume. S reads the
      // cell-centre phi (= Psi alpha after this iteration's offset), so dS/dalpha =
      // Psi^T dS/dphi exactly. Fixed-order projections: the same bytes at any thread count.
      std::vector<double> calm_obj;
      if (calm_w_now > 0.0) {
        std::vector<double> wphi, dsa(L.count(), 0.0);
        const double S = plsm_calm_skin(nx, ny, nz, h, phi, calm_in, calm_l,
                                        target_volume > 0.0 ? target_volume : 1.0, 1.5 * h,
                                        &wphi, calm_rho.empty() ? nullptr : &calm_rho);
        plsm_spmv(PsiT, wphi, dsa, threads);
        if (calm_first) out.calm_skin_first = S;
        calm_first = false;
        out.calm_skin_last = S;
        out.calm_weight = calm_w_now;
        if (hooked && hook_out.minimise_volume) {
          const double V = active_sum > 0.0 ? active_sum : 1.0;
          calm_obj.resize(L.count());
          for (std::size_t i2 = 0; i2 < L.count(); ++i2)
            calm_obj[i2] = dv[i2] / V - calm_w_now * dsa[i2];
        } else {
          const double C = sc.compliance > 0.0 ? sc.compliance : 1.0;
          for (std::size_t i2 = 0; i2 < L.count(); ++i2)
            dc[i2] = dc[i2] / C - calm_w_now * dsa[i2];
        }
      }
      std::vector<double> beta(L.count(), 0.0);
      for (std::size_t i2 = 0; i2 < L.count(); ++i2) beta[i2] = -alpha[i2];
      const double g0 = active_sum - std::max(target_now, ramp_floor);  // the ramp's floor, when on
      // ★ THE MOVE LIMIT IS A LENGTH, NOT A FRACTION, AND PR 324's FIRST MMA RUN
      // IS WHY. Core's MMA takes `move` as a fraction of the design range because
      // its range is [rho_min, 1] and a fraction of that is a density step. An
      // RBF coefficient's range is set by the seed and is ~1365 mm wide on his
      // part, so the inherited default of 0.05 is a 68 mm step per coefficient
      // per iteration: compliance went 0.00287 -> 0.00848 in ONE iteration. So
      // the fraction is DERIVED from the motion a step should buy — gamma *
      // substeps * h of interface displacement — divided by how far a unit
      // coefficient move carries phi.
      const int steps = plsm.step_substeps > 0 ? plsm.step_substeps : 1;
      const double want_dphi = plsm.gamma * steps * h;
      const double xrange = 2.0 * alpha_bound;
      const double mv = plsm.move * want_dphi / (xrange * psi_max) * move_scale;
      if (hooked && (hook_out.minimise_volume || !hook_out.g.empty())) {
        // Stage 6: the objective is the volume (gradient dv) when the hook asks,
        // else compliance (dc); the constraints are today's volume constraint
        // (only when the volume is not the objective) and then the hook's.
        std::vector<double> g;
        std::vector<std::vector<double>> dg;
        if (!hook_out.minimise_volume) {
          g.push_back(g0);
          dg.push_back(dv);
        }
        for (std::size_t i = 0; i < hook_out.g.size(); ++i) {
          g.push_back(hook_out.g[i]);
          dg.push_back(std::move(dgs[i]));
        }
        const std::vector<double>& obj_grad =
            hook_out.minimise_volume ? (calm_obj.empty() ? dv : calm_obj) : dc;
        PlsmMmaMInfo minfo;
        beta = plsm_mma_update_m(mma_state, ++mma_iter, beta, obj_grad, dg, g,
                                 -alpha_bound, alpha_bound, mv, &minfo);
        if (!hook_out.g.empty()) {  // the diagnostic record (TOReview 11-28 21:59Z)
          PlsmRunResult::HookDiag d;
          d.iteration = it;
          d.delegated = minfo.delegated;
          d.lambda = minfo.lambda;
          d.y = minfo.y;
          d.obj_scale = minfo.obj_scale;
          d.dual_iters = minfo.dual_iters;
          d.dual_proj_grad = minfo.dual_proj_grad;
          d.converged = minfo.converged;
          d.move = mv;
          if (!mma_state.low.empty()) {
            d.asym_span_min = std::numeric_limits<double>::infinity();
            d.asym_span_max = 0.0;
            for (std::size_t e = 0; e < mma_state.low.size(); ++e) {
              const double s = mma_state.upp[e] - mma_state.low[e];
              d.asym_span_min = std::min(d.asym_span_min, s);
              d.asym_span_max = std::max(d.asym_span_max, s);
            }
          }
          for (const std::vector<double>& gi : dg) {
            double mx = 0.0;
            for (double v : gi) mx = std::max(mx, std::fabs(v));
            d.dg_max.push_back(mx);
          }
          for (double v : obj_grad) d.dobj_max = std::max(d.dobj_max, std::fabs(v));
          out.hook_diag.push_back(std::move(d));
        }
      } else {
        // MMA DIAGNOSTICS (log only, TOPOPT_MMA_DIAG; "Teaching the optimiser smooth shapes",
        // check 1): over the band knots (dv above 1e-3 of the largest), the share whose move
        // reached the move box (|d beta| >= 0.999 mv xrange), the share whose move changed
        // sign since the last step, the median asymptote distance and the rms move, both in
        // box widths. Changes nothing.
        std::vector<double> diag_x;
        if (mma_diag) diag_x = beta;
        beta = plsm_mma_update(mma_state, ++mma_iter, beta, dc, dv, g0,
                               -alpha_bound, alpha_bound, mv, mma_asy_box, plsm.mma_asymptote_floor);
        if (mma_diag) {
          const double box = mv * xrange;
          double dvm = 0.0;
          for (double x : dv) dvm = std::max(dvm, x);
          std::size_t nb = 0, nedge = 0, nflip = 0, nprev = 0;
          double ss = 0.0;
          std::vector<double> asy, dmove(L.count(), 0.0);
          for (std::size_t i2 = 0; i2 < L.count(); ++i2) {
            const double d = beta[i2] - diag_x[i2];
            dmove[i2] = d;
            if (!(dv[i2] > 1e-3 * dvm)) continue;
            ++nb;
            if (std::fabs(d) >= 0.999 * box) ++nedge;
            ss += (d / box) * (d / box);
            if (!diag_prev.empty() && diag_prev[i2] != 0.0 && d != 0.0) {
              ++nprev;
              if ((d > 0.0) != (diag_prev[i2] > 0.0)) ++nflip;
            }
            asy.push_back(std::min(mma_state.upp[i2] - diag_x[i2], diag_x[i2] - mma_state.low[i2]) /
                          box);
          }
          double amed = 0.0;
          if (!asy.empty()) {
            std::nth_element(asy.begin(), asy.begin() + static_cast<std::ptrdiff_t>(asy.size() / 2),
                             asy.end());
            amed = asy[asy.size() / 2];
          }
          std::fprintf(stderr,
                       "[mma diag] it %d: %zu band knots, at the box %.1f %%, flipped %.1f %%, "
                       "asymptote %.1f box (median), move rms %.2f box, box %.4g\n",
                       it, nb, nb ? 100.0 * nedge / nb : 0.0, nprev ? 100.0 * nflip / nprev : 0.0,
                       amed, nb ? std::sqrt(ss / nb) : 0.0, box);
          diag_prev = dmove;
        }
      }
      for (std::size_t i2 = 0; i2 < L.count(); ++i2) alpha[i2] = -beta[i2];
    }
    sync();

    // ── the approximate re-initialisation ───────────────────────────────────
    //
    // Re-distance phi ON THE GRID, then RE-PROJECT it onto the basis, so the
    // design variable stays the coefficients. PR 324's ablation measured this as
    // what holds |grad phi| near 1 — which keeps the band the width eta claims,
    // which keeps the volume measure from drifting.
    // ★ STAGE 3: THE SLOPE HELD AT EVERY CERTIFIED DESIGN. The re-fit re-normalises
    // phi (slope one in the surface band); between re-fits the MMA steps steepen it
    // (his stand and Top Motor Mount: median slope 2.5-6 at the shipped design,
    // peaks in the hundreds). With the switch on the re-fit runs one iteration
    // EARLIER, at the end of iteration 4, 9, 14 ..., so the design every margin
    // probe certifies (iteration 10, 20 ...) -- the one that ships -- is a freshly
    // re-normalised function (Wei 2018; research 3a candidate 3).
    bool careful_backstop = false;
    if (careful_rescale) {  // ★ A CAREFUL STEP, THE CALM SURFACE OFF: the slope held by rescaling (see above)
      double s10 = 0.0, s50 = 0.0, s90 = 0.0;
      if (skin_slope(phi, &s10, &s50, &s90) > 0 && s50 > 0.0) {
        const double n10 = s10 / s50, n90 = s90 / s50;  // the spread, the median taken as one
        const double k = plsm.careful_spread;
        if (!(careful_ref90 > 0.0)) {
          careful_ref10 = n10;
          careful_ref90 = n90;
          std::fprintf(stderr,
                       "[settle] it %d: the spread the fit left on this skin: %.3f / 1 / %.3f (10th pct / median / "
                       "90th pct over the median); a re-fit once it leaves [%.3f, %.3f]\n",
                       it, n10, n90, n10 / k, n90 * k);
        }
        const double c = 1.0 / s50;
        double amax = 0.0;
        for (double a : alpha) amax = std::max(amax, std::fabs(a));
        const bool past_box = c > 1.0 && amax * c > alpha_bound;  // only a growing rescale can carry one past it
        if (!past_box) {
          for (double& a : alpha) a *= c;
          for (double& x : mma_state.xold1) x *= c;
          for (double& x : mma_state.xold2) x *= c;
          for (double& x : mma_state.low) x *= c;
          for (double& x : mma_state.upp) x *= c;
          sync();
          ++out.rescales;
        }
        const bool spread_out = n10 < careful_ref10 / k || n90 > careful_ref90 * k;
        const bool want_fit = past_box || spread_out;
        careful_backstop = want_fit && plsm.refit_every > 0 && it - careful_last_fit >= plsm.refit_every;
        if (careful_backstop) careful_ref90 = -1.0;  // the round after the fit measures its spread
        if (want_fit || it % 10 == 0)
          std::fprintf(stderr,
                       "[settle] it %d: the skin's slope %.3f / %.3f / %.3f (10th pct / median / 90th pct)%s; "
                       "its spread %.3f / 1 / %.3f%s\n",
                       it, s10, s50, s90,
                       past_box ? ", a rescale would carry a coefficient past the box"
                                : ", every coefficient rescaled to median one (the skin does not move)",
                       n10, n90,
                       !want_fit          ? ""
                       : careful_backstop ? "; a re-fit (the backstop)"
                                          : "; held (the last fit is too recent for a re-fit)");
      }
    }
    const bool refit_now =
        careful_backstop ||
        (plsm.refit_every > 0 && !calm_no_refit && !careful_rescale &&
         (surf.on ? (it + 1) % plsm.refit_every == 0 : it % plsm.refit_every == 0));
    if (refit_now) {
      settle_refit_it = it;  // 10c's quiet count (the soft floor's; settle_skip_refit): the two moves after it
      careful_last_fit = it;
      std::vector<double> ext = phi;  // phi carried across the drawn faces
      if (extend_layers > 0) extend_into_empty(grid, ext, extend_layers);
      std::vector<double> pr = ext;
      plsm_reinitialise(nx, ny, nz, pr, h, plsm.reinit_sweeps, false);
      std::vector<double> tgt(n, 0.0);
      std::vector<double> w(n, 1.0);
      for (std::size_t v = 0; v < n; ++v)
        tgt[v] = std::max(-plsm.clamp_voxels * h,
                          std::min(plsm.clamp_voxels * h, pr[v]));
      // Stage 3: only the band near the surface carries geometry, so the fit may
      // spend its accuracy there (plsm_solve_normal's W) -- and in that band the
      // target is phi RE-NORMALISED, phi / |grad phi| (Wei 2018), not the grid
      // re-distance: the same zero set exactly, slope one. The re-distance, whose
      // grid crossing moves the surface by a fraction of a voxel, is kept only away
      // from the surface, where it sets the slope.
      if (surf.fit_band_voxels > 0.0)
        for (int kz = 0; kz < nz; ++kz)
          for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
              const std::size_t v = plsm_at(nx, ny, i, j, kz);
              if (std::fabs(pr[v]) > surf.fit_band_voxels * h) {
                w[v] = plsm_band_far_weight();
                continue;
              }
              const double g = plsm_grad_mag(nx, ny, nz, ext, i, j, kz, h);
              if (g > 0.1) tgt[v] = ext[v] / g;
            }
      const double t_rf0 = steady_s();
      // Stage 3 (TOReview 11-28 (b)): the band-weighted re-fit by IC(0)-preconditioned
      // CG; the Jacobi CG ran Top Motor Mount's every re-fit to the 2,000 cap.
      // ★ EVERY KNOT IS SOLVED FOR (TOReview 11-29 05:31Z, the loose specks). The
      // re-fit used to solve only the knots whose reach touched the surface band
      // (188f7705: the far ones stalled the Jacobi CG at its cap): the knots a
      // retreating surface left behind kept stale values, nothing held phi's sign
      // there, and it crossed zero 2-12 voxels behind the surface -- 31 of the 55
      // loose pieces on the stand at 64 appeared on the iteration right after a
      // re-fit, every one out of empty voxels. Solved for, the far knots fit the
      // clamped distance at their 0.01 weight, which holds the sign; the shifted
      // IC does not stall on them. Warm-started from the current coefficients.
      const PlsmFitResult rf =
          surf.on && surf.fit_band_voxels > 0.0
              ? plsm_solve_normal_ic(Psi, PsiT, tgt, w, plsm.ridge, plsm.fit_cg_iterations,
                                     1e-10, threads, L, &alpha)
              : plsm_solve_normal(Psi, PsiT, tgt, w, plsm.ridge, plsm.fit_cg_iterations, 1e-10,
                                  threads, surf.on ? &alpha : nullptr);
      refit_wall_s += steady_s() - t_rf0;
      ++out.refits;
      refit_cg_iters_max = std::max(refit_cg_iters_max, rf.cg_iters);
      refit_rel_resid_max = std::max(refit_rel_resid_max, rf.rel_resid);
      // ★ NOT SILENT (ledger P-11): how far the re-fit moved the surface, at the
      // centre of every ACTIVE cell the surface passes near, |dphi| / |grad phi|.
      // Measured only with the stage 3 switch on: its one reader is the [plsm] line
      // printed under that switch, and off it cost a whole-grid spmv, two gradients
      // per band voxel and a sort on every re-fit (TOReview's pre-review, 11-27).
      if (surf.on) {
        std::vector<double> after(n, 0.0);
        plsm_spmv(Psi, rf.alpha, after, threads);
        double mx = 0.0, s2 = 0.0;
        long long cnt = 0;
        std::vector<double> moves;
        for (int kz = 0; kz < nz; ++kz)
          for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
              const std::size_t v = plsm_at(nx, ny, i, j, kz);
              if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active) continue;
              if (std::fabs(phi[v]) > h) continue;
              // Only where phi has a slope worth the name: on a nearly flat phi the
              // quotient below reads any small change as a huge move.
              // The surface's own move: the distance to it before (phi / |grad phi|)
              // against after. The fit re-normalises phi on purpose, so comparing the
              // values themselves would read that rescaling as a move.
              const double g = plsm_grad_mag(nx, ny, nz, phi, i, j, kz, h);
              const double ga = plsm_grad_mag(nx, ny, nz, after, i, j, kz, h);
              if (!(g > 0.5) || !(ga > 0.5)) continue;
              const double d = std::fabs(after[v] / ga - phi[v] / g);
              moves.push_back(d);
              mx = std::max(mx, d);
              s2 += d * d;
              ++cnt;
            }
        if (!moves.empty()) {
          std::sort(moves.begin(), moves.end());
          out.refit_move_p90_mm =
              std::max(out.refit_move_p90_mm, moves[static_cast<std::size_t>(0.9 * (moves.size() - 1))]);
        }
        out.refit_move_max_mm = std::max(out.refit_move_max_mm, mx);
        if (cnt > 0) out.refit_move_rms_mm = std::max(out.refit_move_rms_mm, std::sqrt(s2 / cnt));
      }
      alpha = rf.alpha;
      sync();
    }

    done_iters = it;
    // ── ★ THE APP'S TWO READ-ONLY FEEDS, WHICH A NEW OPTIMISER SILENTLY LOSES ─
    //
    // Found by wiring this path into the front-end: `run_minimize_plastic` in
    // the app bridge sets `keyframe_count = 12` and the driver turns that into a
    // `keyframe` callback plus a stride, so the app can play the shape back as it
    // evolves. `simp_optimize` calls it (simp.cpp:2444); an optimiser that did
    // not would hand the app an EMPTY playback and nothing would say why.
    // `density_observer` is the same story for the CLI's `--snapshots`.
    //
    // Both are READ-ONLY — they take the field by const reference and cannot
    // change the design — and both fire on the SAME schedule the SIMP loop uses:
    // the keyframe on iteration 1 and every `keyframe_stride` after it, the
    // observer every iteration. `occ` is the analysis field at this point (the
    // ersatz the certificate will read), which is what both consumers want.
    if (options.keyframe && options.keyframe_stride > 0 &&
        (it == 1 || it % options.keyframe_stride == 0))
      options.keyframe(rho);
    if (options.density_observer) options.density_observer(it, rho);
    // ── OBSERVABILITY: the SAME hook the SIMP loop fills ────────────────────
    //
    // ★ A RUN THAT REPORTS NOTHING IS NOT A PRODUCTION PATH. `iterations.csv` is
    // written from `options.observe`, so a PLSM rung that skipped it would ship a
    // CSV with a header and no rows — and this repository has been bitten before
    // by a run whose only record of why it did something was gone. The fields
    // that have no analogue here are left at their defaults rather than filled
    // with a lookalike: there is no filter, so `change` is the largest ersatz
    // move this step made rather than a design-variable move, and it is named as
    // such in the handoff. Read-only, exactly as on the SIMP path.
    if (options.observe) {
      SimpIterationObservation ob;
      ob.iteration = it;
      ob.compliance = sc.compliance;
      ob.volume_fraction = achieved;
      ob.change = 0.0;
      ob.cg_iterations = sc.cg.iterations;
      ob.cg_used_multigrid = sc.cg.used_multigrid;
      ob.cg_mg_levels = sc.cg.mg_levels;
      ob.cg_hier_built = sc.cg.hier_built;
      ob.cg_mg_cycles_attempted = sc.cg.mg_cycles_attempted;
      ob.cg_recycle_dim = sc.cg.recycle_dim;
      ob.cg_recycle_setup_matvecs = sc.cg.recycle_setup_matvecs;
      // ★ THE GENEO DECISION, WHICH THIS SITE USED TO DROP (task
      // solver-speed-arm-and-diagnose). `iterations.csv` has carried
      // geneo_dim/action/burn/threshold since the engagement gate shipped, and
      // the SIMP loop fills them (simp.cpp, the two `obs.cg_geneo_*` blocks) —
      // but this loop did not, so on the PLSM path, which is the path the CLI
      // now runs EXCLUSIVELY (main.cpp: `run` has no SIMP route), every row of
      // every production run reported `geneo_action 0, geneo_threshold 0`. The
      // per-solve gate decision was therefore unreadable on the only path that
      // ships, and the arm/decline diagnosis had to fall back on
      // `run_info.geneo_decisions`, which by design records TRANSITIONS ONLY
      // (geneo.hpp) and so cannot give a distribution.
      //
      // This is the THIRD occurrence of exactly this drift; geneo.hpp's
      // `geneo_fill_cg_info` comment documents the second ("the multigrid site
      // kept reporting geneo_trigger_burn while silently dropping
      // geneo_threshold, so a real production run wrote geneo_threshold = 0 on
      // every row while the unit test — which uses the other entry point — read
      // it correctly"). Read-only observability: `sc.cg` is already filled by
      // the solve, and copying four ints out of it cannot move a design byte.
      ob.cg_geneo_dim = sc.cg.geneo_dim;
      ob.cg_geneo_action = sc.cg.geneo_action;
      ob.cg_geneo_burn = sc.cg.geneo_trigger_burn;
      ob.cg_geneo_threshold = sc.cg.geneo_threshold;
      // ★ AND THE HONEST WORK UNIT, for the same reason and in the same breath.
      // `matvecs` exists because the CG iteration count is NOT cost when an
      // accelerator is armed: a coarse-operator refresh is N_t operator applies
      // and moves no iteration counter at all (simp.hpp, IterationPhaseTimes:
      // "the apply count is the honest work unit when the CG iteration count is
      // not"). Without it a GenEO arm that engages reports FEWER CG iterations
      // while doing MORE work, and the table would read as a win. The two
      // GenEO timing splits come with it because they are what price the
      // refresh against the deflation in wall terms.
      ob.phases.fea_solves = simp_compliance_call_count() - solves0;
      ob.phases.matvecs = fea_matvec_count() - matvecs0;
      ob.phases.solver_geneo_setup_ms = sc.cg.t_geneo_setup_ms;
      ob.phases.solver_geneo_apply_ms = sc.cg.t_geneo_apply_ms;
      // ── ★★ AND THE WALL ITSELF, WHICH THIS PATH LEFT BLANK FROM PR 325 UNTIL
      //    2026-08-13 ─────────────────────────────────────────────────────────
      //
      // ★ THE FOUR LINES ABOVE AND THE FOUR BELOW WERE ADDED BY TWO DIFFERENT
      // TASKS, AND THE MERGE IS WHERE THEIR REASONING HAD TO BE RECONCILED. The
      // work-counter block arrived with the sentence "the rest of
      // IterationPhaseTimes is left at its defaults: the PLSM loop has no
      // filter, no projection and no OC/MMA density update, so filling those
      // columns would be inventing phases that did not run." ★ THAT IS RIGHT
      // ABOUT `filter_ms`, `project_ms` AND `update_ms` AND WRONG ABOUT
      // `total_ms`. The iteration's own wall is not a phase that did not run —
      // it is the phase that ran, unrecorded. `iterations.csv` carried 0.000 in
      // `total_ms`, `solve_ms` and `fea_ms` on every row of every parametric run
      // while the SIMP path filled them (94,613.450 on his rung 0.68's first
      // iteration), which reads as "measured, and it was zero" rather than
      // "never measured".
      //
      // ★ FOUND BY NEEDING THE NUMBER, NOT BY READING THE CODE: this task's own
      // cost table divided by `total_ms` and got a zero.
      //
      // ★ `residual_ms` IS THE POINT OF THE PARTITION AND IS FILLED HONESTLY.
      // The named phases are subtracted from the iteration's wall and whatever
      // is left is REPORTED, so time going somewhere unnamed is visible in the
      // CSV instead of inferred. Here the unnamed part is the offset bisection,
      // the sub-cell sampling, the MMA step and the re-fit — real work with no
      // SIMP analogue. The two GenEO splits above are a SUB-split of `solve_ms`
      // and not extra terms (simp.hpp), so subtracting `solve_ms` alone does not
      // double-count them. `filter_ms` and `project_ms` stay 0 because this path
      // genuinely has neither, which is a true statement rather than a gap.
      ob.phases.total_ms = (steady_s() - t_it0) * 1000.0;
      ob.phases.solve_ms = sc.t_solve_ms;
      ob.phases.fea_ms = sc.t_solve_ms;
      ob.phases.residual_ms = ob.phases.total_ms - ob.phases.solve_ms;
      options.observe(ob);
    }
    // `SimpOptimizeResult::history` is part of the contract — "history has
    // `iterations` entries" — and a consumer that found it empty would read a
    // parametric rung as a rung that never ran. `change` has no analogue here
    // (there is no per-voxel design variable to difference) and is left at 0
    // rather than filled with a lookalike; the handoff says so.
    {
      SimpIteration h;
      h.compliance = sc.compliance;
      h.change = 0.0;
      h.volume_fraction = achieved;
      r.history.push_back(h);
    }
    out.history_compliance.push_back(sc.compliance);
    out.history_volume_fraction.push_back(achieved);
    out.history_cg_iterations.push_back(sc.cg.iterations);
    out.history_wall_s.push_back(steady_s() - t_it0);
    if (options.progress) options.progress(it, sc.compliance, 0.0);

    // ── ★★ THE STOPPING RULE ────────────────────────────────────────────────
    //
    // The margin plateau, when a probe is attached. It fires here rather than at
    // the probe so this iteration's observability, history and keyframe are all
    // emitted first — a stopped run must not be missing its last row.
    // SHAPE SETTLED (TRIAL): with it on, the margin plateau does not end the run; the settled
    // shape does.
    if (margin_stop_now && !settle_on) {
      out.optimization.converged = true;
      out.stop_reason = "margin-plateau";
      break;
    }
    if (settle_stop_now) {
      out.optimization.converged = true;
      out.stop_reason = "settled";
      break;
    }
    // Stage 6: the hook said this level has converged; left as the plateau leaves.
    if (hook_stop_now) {
      out.optimization.converged = true;
      out.stop_reason = hook_out.stop_reason;
      break;
    }

    // The compliance plateau, on the window and tolerance the shipped MMA
    // termination uses (window 10, tol 1e-3).
    //
    // ★ IT IS DISARMED WHEN A MARGIN PROBE IS ATTACHED, AND THAT IS THE POINT OF
    // THE ITEM. PR 326 measured one arm's margin DOUBLE between iterations 40
    // and 60 while its compliance moved 2%; another task's control arm was
    // halted by this rule at iteration 56 while its margin was still climbing
    // 3195 -> 3395. Compliance is not a convergence proxy for the margin, so
    // where the margin is being watched this rule may not pre-empt it.
    // Stage 6 (TOReview 11-28 21:43Z): off under a volume-minimising hook (the
    // objective is not compliance; the hook's own stop decides).
    if (!margin_rule && !settle_on && !(hooked && hook_out.minimise_volume) &&
        out.history_compliance.size() >= 10) {
      const std::size_t m = out.history_compliance.size();
      double lo = out.history_compliance[m - 10], hi = lo;
      for (std::size_t q = m - 10; q < m; ++q) {
        lo = std::min(lo, out.history_compliance[q]);
        hi = std::max(hi, out.history_compliance[q]);
      }
      if (hi > 0.0 && (hi - lo) / hi < 1e-3) {
        out.optimization.converged = true;
        out.stop_reason = "compliance-plateau";
        break;
      }
    }
  }
  if (map_keeper) {  // stage 7 step 10b: the step's record; the kept map goes before the step's last solves
    const MgMapKeeper::Counts mc = map_keeper->counts();
    std::fprintf(stderr,
                 "[map] step vf %.4g: %d rounds, %d on a fresh coarse map (the first round, %d as the shape "
                 "moved, %d every %d rounds, %d after it was set aside for another solver (%d times in all), %d as "
                 "the kept map could not serve); state solves: %d on a kept "
                 "map (%d made again for new stiffness, %.0f cubes changed and %.0f of %d level-1 columns summed "
                 "again each on average; %.0f ms a solve), %d built one (%.0f ms a solve); kept maps that did not "
                 "carry their solve (made again) %d; not usable %d\n",
                 options.volume_fraction, map_rounds, map_built_rounds, map_moved, map_every_n, plsm.map_every,
                 map_after_aside, mc.set_aside, map_fresh, mc.kept, mc.updated,
                 mc.updated > 0 ? static_cast<double>(mc.elements_updated) / mc.updated : 0.0,
                 mc.updated > 0 ? static_cast<double>(mc.columns_updated) / mc.updated : 0.0, mc.columns,
                 mc.kept > 0 ? mc.ms_kept / mc.kept : 0.0, mc.built, mc.built > 0 ? mc.ms_built / mc.built : 0.0,
                 mc.redone, mc.unusable);
    map_aside.reset();  // before the keeper it points at
    map_keeper.reset();
  }

  out.total_wall_s = steady_s() - t_run0;
  if (ro_on) {  // REMOVE ONLY: the limit carried to the next rung, and the rung's summary
    PlsmRemoveOnly& st = *plsm.remove_only;
    st.last_samples = ro_lim;
    st.last_cells = fcache.cell;
    st.last_grid = ro_lim_grid;
    st.k = fcache.k;
    std::fprintf(stderr,
                 "[remove-only] rung vf %.4g: %d iterations; the target was more than the previous map "
                 "held on %d of them; solid added where the previous map had none: %zu samples in all; "
                 "the largest fill rise from the smoothing width in one iteration %.4f mm^3\n",
                 options.volume_fraction, done_iters, ro_out_of_reach, ro_added_all, ro_soft_rise_max);
  }
  if (surf.on)
    std::fprintf(stderr,
                 "[plsm] basis %s reach %.1f knots %.2f vox: %d iterations, %d re-fits, "
                 "re-fit moved the surface (worst re-fit, where |grad phi| > 0.5): rms %.3f, "
                 "90th pct %.3f, max %.3f mm; fit CG up to %d iterations, residual up to %.1e, "
                 "re-fits took %.1f s of %.1f s\n",
                 plsm_basis_name(basis), support, knots.dx, done_iters, out.refits,
                 out.refit_move_rms_mm, out.refit_move_p90_mm, out.refit_move_max_mm,
                 refit_cg_iters_max, refit_rel_resid_max, refit_wall_s,
                 steady_s() - t_run0);
  // ★ THE SKIN'S SLOPE AT A CAREFUL STEP'S END (TOSurface's mark, 12-12), logged and recorded only: |grad phi|
  // on the shape the step ships (the settled one, its coefficients settle_alpha), over the design cubes the skin
  // passes through (skin_slope). One is a true distance, which each re-fit restores and each rescale (a careful
  // step with the calm surface off) restores on the median; between them the moves bend it. Nothing here changes
  // the design.
  if (careful_step && settle_last_iter > 0 && settle_alpha.size() == alpha.size()) {
    std::vector<double> phs(n, 0.0);
    plsm_spmv(Psi, settle_alpha, phs, threads);
    const int cubes = skin_slope(phs, &out.skin_slope_p10, &out.skin_slope_median, &out.skin_slope_p90);
    if (cubes > 0) {
      out.skin_slope_cubes = cubes;
      std::fprintf(stderr,
                   "[settle] the slope |grad phi| at the skin of the shape this careful step ships (iteration "
                   "%d; %d design cubes the skin passes through): 10th pct %.3f, median %.3f, 90th pct %.3f "
                   "(1 = a true distance); %d rescales, %d re-fits in the step\n",
                   settle_last_iter, out.skin_slope_cubes, out.skin_slope_p10, out.skin_slope_median,
                   out.skin_slope_p90, out.rescales, out.refits);
    }
  }
  if (ramp_steps > 0 && fb.n_active > 0)
    std::fprintf(stderr,
                 "[ramp] the seed filled %.1f %% of the space; over the first %d steps the "
                 "volume was held up at its floor on %d of them; target %.1f %%\n",
                 100.0 * ramp_v0 / static_cast<double>(fb.n_active), ramp_steps, ramp_held,
                 100.0 * target_volume / static_cast<double>(fb.n_active));
  // Log only (TOSurface's review, 12-03): a run that ended before the floor reached the target
  // (a long ramp or an early stop) never restarted the choice, so the stiffest HELD iterate
  // ships, above the target weight. Said, as the calm term says "NOT REACHED".
  if (ramp_steps > 0 && !ramp_ship_reset)
    std::fprintf(stderr, "[ramp] the floor never reached the target: the shipped shape is above "
                         "the target weight\n");
  // ── CALM SURFACE, THE END-OF-RUN CHECK (calm-auto-research.md 6), logged only ──
  // On the SHIPPED iterate's phi (the same choice as WHICH ITERATE SHIPS below), over the optimised surface (Active voxels with |phi/|grad phi||
  // under half a voxel, more than 2 voxels from a load, support or frozen voxel):
  //  - the mean curvature H = div(grad phi / |grad phi|) (central differences; H < 0 on
  //    an inside corner or dip, whose rounding radius is -1/H for a cylindrical fillet);
  //  - the tightest inside rounding: the 1st and 5th percentiles of -1/H where H < 0;
  //  - the knot-scale ripple: RMS(H - its mean over a box of 1.5 knots) x k^2 / pi^2, in
  //    mm, the height of a ripple one knot wavelength long that bends that much.
  if (calm_log) {
    const bool ck_peak = peak_iter > 0 && !peak_rho.empty();
    const bool ck_light_rule = hooked && hook_out.minimise_volume && last_iter > 0;
    const std::vector<double>& ck_pick =
        ck_light_rule ? (light_iter > 0 ? light_phi : last_phi) : ck_peak ? peak_phi : best_phi;
    const std::vector<double>& phi_c = ck_pick.size() == n ? ck_pick : phi;
    const std::size_t sx = 1, sy = static_cast<std::size_t>(nx),
                      sz = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    std::vector<unsigned char> prot(n, 0);
    for (std::size_t v = 0; v < n; ++v)
      prot[v] = (grid.tags[v] == VoxelTag::Load || grid.tags[v] == VoxelTag::Fixture ||
                 (grid.tags[v] != VoxelTag::Empty && eff[v] != MaskValue::Active))
                    ? 1
                    : 0;
    const int r2[3] = {2, 2, 2};
    const std::vector<unsigned char> near2 = calm_box_dilate(nx, ny, nz, std::move(prot), r2);
    std::vector<double> ux(n, 0.0), uy(n, 0.0), uz(n, 0.0), dist(n, 1e30);
    for (int z = 1; z + 1 < nz; ++z)
      for (int y = 1; y + 1 < ny; ++y)
        for (int x = 1; x + 1 < nx; ++x) {
          const std::size_t v = static_cast<std::size_t>(x) + sy * static_cast<std::size_t>(y) +
                                sz * static_cast<std::size_t>(z);
          const double gx = (phi_c[v + sx] - phi_c[v - sx]) / (2.0 * h);
          const double gy = (phi_c[v + sy] - phi_c[v - sy]) / (2.0 * h);
          const double gz = (phi_c[v + sz] - phi_c[v - sz]) / (2.0 * h);
          const double g = std::sqrt(gx * gx + gy * gy + gz * gz);
          if (!(g > 1e-12)) continue;
          ux[v] = gx / g;
          uy[v] = gy / g;
          uz[v] = gz / g;
          dist[v] = phi_c[v] / g;
        }
    std::vector<double> H(n, 0.0), band(n, 0.0);
    std::vector<double> inside;
    std::size_t nb = 0;
    for (int z = 2; z + 2 < nz; ++z)
      for (int y = 2; y + 2 < ny; ++y)
        for (int x = 2; x + 2 < nx; ++x) {
          const std::size_t v = static_cast<std::size_t>(x) + sy * static_cast<std::size_t>(y) +
                                sz * static_cast<std::size_t>(z);
          if (grid.tags[v] == VoxelTag::Empty || eff[v] != MaskValue::Active || near2[v]) continue;
          if (!(std::fabs(dist[v]) < 0.5 * h)) continue;
          H[v] = ((ux[v + sx] - ux[v - sx]) + (uy[v + sy] - uy[v - sy]) +
                  (uz[v + sz] - uz[v - sz])) / (2.0 * h);
          band[v] = 1.0;
          ++nb;
          if (H[v] < 0.0) inside.push_back(-1.0 / H[v]);
        }
    if (nb > 20) {
      // the box mean of H over band voxels (separable sums of H and of the band)
      const int rb = std::max(1, static_cast<int>(std::lround(1.5 * calm_k_mm / h)));
      auto box_sum = [&](std::vector<double> f) {
        const int dims[3] = {nx, ny, nz};
        const std::size_t st[3] = {sx, sy, sz};
        for (int ax = 0; ax < 3; ++ax) {
          const int len = dims[ax];
          const std::size_t s3 = st[ax];
          std::vector<double> g2(f.size(), 0.0), pre(static_cast<std::size_t>(len) + 1, 0.0);
          for (std::size_t v0 = 0; v0 < f.size(); ++v0) {
            if ((v0 / s3) % static_cast<std::size_t>(len) != 0) continue;
            for (int i = 0; i < len; ++i)
              pre[static_cast<std::size_t>(i) + 1] = pre[static_cast<std::size_t>(i)] + f[v0 + i * s3];
            for (int i = 0; i < len; ++i) {
              const int lo = std::max(0, i - rb), hi = std::min(len - 1, i + rb);
              g2[v0 + i * s3] = pre[static_cast<std::size_t>(hi) + 1] - pre[static_cast<std::size_t>(lo)];
            }
          }
          f.swap(g2);
        }
        return f;
      };
      const std::vector<double> sH = box_sum(H), sB = box_sum(band);
      double ss = 0.0;
      for (std::size_t v = 0; v < n; ++v)
        if (band[v] > 0.0) {
          const double dH = H[v] - (sB[v] > 0.0 ? sH[v] / sB[v] : 0.0);
          ss += dH * dH;
        }
      const double ripple = std::sqrt(ss / static_cast<double>(nb)) * calm_k_mm * calm_k_mm /
                            (kCalmPi * kCalmPi);
      double p1 = 0.0, p5 = 0.0;
      if (inside.size() > 20) {
        std::sort(inside.begin(), inside.end());
        p1 = inside[inside.size() / 100];
        p5 = inside[inside.size() / 20];
      }
      out.calm_check_inside_p1_mm = p1;
      out.calm_check_inside_p5_mm = p5;
      out.calm_check_ripple_mm = ripple;
      std::fprintf(stderr,
                   "[calm] the surface at the end: tightest inside rounding %.2f mm (1st "
                   "percentile), %.2f mm (5th); knot-scale ripple %.3f mm; %zu surface voxels, "
                   "knot %.2f mm\n",
                   p1, p5, ripple, nb, calm_k_mm);
    }
  }
  if (calm_auto) {
    out.calm_auto_rstar_mm = calm_rstar;
    out.calm_auto_rmin_mm = calm_rmin;
    out.calm_auto_beta = calm_beta_ema;
    out.calm_auto_eta = calm_eta_ema;
    out.calm_auto_resolution_limited = calm_res_limited;
    std::fprintf(stderr,
                 "[calm] Auto (experimental): strength %.1f %% (w %.4g), bump size r* %.2f mm "
                 "(thinnest members %.2f mm), from beta %.3f, eta %.3f, knot %.2f mm, line "
                 "width %.2f mm%s; started at iteration %d; skin %.4f -> %.4f of the target "
                 "volume\n",
                 100.0 * calm_auto_w, calm_auto_w, calm_rstar, calm_rmin, calm_beta_ema,
                 calm_eta_ema, calm_k_mm, 2.0 * calm_atol,
                 calm_res_limited ? "; RESOLUTION-LIMITED (smaller bumps need a finer grid)" : "",
                 calm_auto_start, out.calm_skin_first, out.calm_skin_last);
  } else if (calm_w > 0.0) {
    std::fprintf(stderr,
                 "[calm] weight %.4g, length %.2f mm (%s): skin %.4f -> %.4f of the target "
                 "volume\n",
                 calm_w, calm_l, plsm.calm_length_mm > 0.0 ? "set" : "the knot spacing",
                 out.calm_skin_first, out.calm_skin_last);
  }
  out.best_iteration = best_iter;
  out.margin_peak_iteration = peak_iter > 0 ? peak_iter : 0;
  if (calm_on) {
    // the shipped iterate (the same choice as WHICH ITERATE SHIPS below)
    const bool ck_light_rule = hooked && hook_out.minimise_volume && last_iter > 0;
    const int ship_it = ck_light_rule ? (light_iter > 0 ? light_iter : last_iter)
                        : (peak_iter > 0 && !peak_rho.empty()) ? peak_iter : best_iter;
    const bool reached = out.calm_ship_from > 0 && ship_it >= out.calm_ship_from;
    std::fprintf(stderr, "[calm] shipped iteration %d; iterates qualify from %d%s\n", ship_it,
                 out.calm_ship_from,
                 reached ? "" : " (NOT REACHED: the shipped shape is from before the full calm term)");
  }
  out.margin_peak = peak_iter > 0 ? peak_margin : 0.0;
  if (cancelled) out.stop_reason = "cancelled";
  else if (non_convergent) out.stop_reason = "non-convergent";

  r.iterations = done_iters;
  r.cancelled = cancelled;
  r.non_convergent = non_convergent;
  r.stop_cause_load_unheld = stop_cause_load_unheld;
  r.non_convergent_iteration = non_convergent_iteration;
  r.non_convergent_residual = non_convergent_residual;
  r.non_convergent_tolerance = non_convergent_tolerance;
  if (best_iter < 0) {
    // Not one state solve completed. There is no design to ship, and saying so
    // through the same flags `simp_optimize` uses is what lets the ladder driver
    // reject this rung and keep the run.
    r.converged = false;
    r.physical_density.assign(n, 0.0);
    r.design = r.physical_density;
    return out;
  }

  // ── ★★ WHICH ITERATE SHIPS ────────────────────────────────────────────────
  //
  // WITHOUT a margin probe: the BEST-COMPLIANCE iterate, not whatever the loop
  // stopped on — an MMA step can overshoot, and shipping an overshoot would
  // report the scheme's worst moment as its result. That is the historical rule
  // and it is unchanged on that path.
  //
  // ★ WITH a margin probe: THE PEAK-MARGIN ITERATE. Returning the last design,
  // or the best-compliance one, is what the whole item is about: the endpoint
  // understates the run's own best margin by 16-19% on every curve measured, and
  // compliance does not find the peak because it is flat across it. If no probe
  // was ever accepted — every one severed or non-convergent — this falls back to
  // best-compliance and the stop reason says so, rather than shipping a design
  // no certificate stands behind.
  const bool ship_peak = peak_iter > 0 && !peak_rho.empty();
  // Stage 6 (TOReview 11-28): under a volume-minimising hook, the lightest iterate the
  // hook marked feasible; if none was, the last evaluated one, and the stop reason
  // says so. This takes precedence over the peak and the best compliance.
  const bool light_rule = hooked && hook_out.minimise_volume && last_iter > 0;
  const bool ship_light = light_rule && light_iter > 0;
  if (light_rule && !ship_light) out.stop_reason += "+no-feasible-iterate";
  // SHAPE SETTLED (TRIAL): the LAST analysed shape ships (settled, or the last one before the
  // ceiling); the margin peak stays recorded beside it (margin_peak_iteration, margin_peak).
  const bool ship_settled = settle_on && settle_last_iter > 0 && !settle_rho.empty();
  if (margin_rule && !ship_peak && !light_rule && !ship_settled) out.stop_reason += "+no-accepted-probe";
  const std::vector<double>& ship_rho =
      ship_settled ? settle_rho
      : light_rule ? (ship_light ? light_rho : last_rho) : ship_peak ? peak_rho : best_rho;
  const std::vector<double>& ship_occ =
      ship_settled ? settle_occ
      : light_rule ? (ship_light ? light_occ : last_occ) : ship_peak ? peak_occ : best_occ;
  r.physical_density = ship_rho;
  if (ro_on) {  // REMOVE ONLY: the shipped iterate's own limited map, for the surface (level_surface.cpp)
    out.limit_samples = ship_settled ? ro_settle_lim : ship_peak ? ro_peak_lim : ro_best_lim;
    out.limit_slot = fcache.slot;
    out.limit_k = fcache.k;
  }
  // An RBF coefficient has no voxel, so there is no honest per-voxel "design
  // variable" to report; `design` is a copy of the physical field, and the actual
  // design — the coefficients — is `out.alpha` beside it.
  r.design = ship_rho;
  out.alpha = ship_settled ? settle_alpha
              : light_rule ? (ship_light ? light_alpha : last_alpha)
                           : ship_peak ? peak_alpha : best_alpha;
  out.best_iteration = ship_settled ? settle_last_iter
                       : light_rule ? (ship_light ? light_iter : last_iter)
                                    : ship_peak ? peak_iter : best_iter;
  if (calm_on && !(out.calm_ship_from > 0 && out.best_iteration >= out.calm_ship_from))
    out.stop_reason += "+calm-not-reached";

  double active_sum = 0.0;
  for (std::size_t v = 0; v < n; ++v)
    if (grid.tags[v] != VoxelTag::Empty && eff[v] == MaskValue::Active)
      active_sum += ship_occ[v];
  r.volume_fraction =
      fb.n_active > 0 ? active_sum / static_cast<double>(fb.n_active) : 0.0;

  // ── ★ THE TOPOLOGY COUNTERS, ON THE DESIGN THAT SHIPS ────────────────────
  // Milliseconds, on the same printed set the certificate and the export read.
  // The CONSTRAINT that produced these does not ship (it bought 1.7% of the
  // internal surface where a change of seed bought 9.4%); the counters do,
  // because they are what made the finding legible in the first place.
  {
    std::vector<char> in_part(n, 0);
    for (std::size_t v = 0; v < n; ++v)
      in_part[v] = grid.tags[v] != VoxelTag::Empty ? 1 : 0;
    out.topology = plsm_void_topology(nx, ny, nz, h, ship_occ, 0.5, in_part);
  }

  // ── THE FINAL COMPLIANCE, TIGHT AND COLD ────────────────────────────────
  //
  // `simp_optimize`'s contract is that `compliance == compliance(physical_density)`
  // — a final solve on the converged field at the TIGHT tolerance, not the last
  // trajectory value. It is honoured here for the same reason it exists there:
  // the number a caller reads must belong to the field it reads beside it. It is
  // also the only compliance a loosened trajectory may be compared against, which
  // is what makes the S3 accuracy table meaningful.
  long long final_unheld0 = 0;
  try {
    // CERTIFIED (the compliance reported beside the shipped field): the
    // solver's floating-speck drop (multigrid safe retry, arm G) is forbidden.
    FeaIslandDropForbid no_island_drop;
    final_unheld0 = connection_rule ? fea_matfree_load_unheld_count() : 0;
    const SimpCompliance fc =
        !options.scenarios.empty()
            ? simp_scenarios_compliance(grid, params, r.physical_density, options.scenarios,
                                        tol_tight, options.cg_max_iterations, options.solver,
                                        scenario_state, false)
            : simp_compliance(grid, params, r.physical_density, live_bcs, loads, tol_tight,
                        options.cg_max_iterations, nullptr, nullptr,
                        options.solver);
    r.compliance = fc.compliance;
  } catch (const SolverNonConvergence& e) {
    r.non_convergent = true;
    if (connection_rule)
      r.stop_cause_load_unheld = fea_matfree_load_unheld_count() > final_unheld0 ? 1 : 0;
    r.non_convergent_iteration = e.iterations;
    r.non_convergent_residual = e.residual;
    r.non_convergent_tolerance = tol_tight;
    r.compliance = best_compliance;
  }
  r.initial_compliance =
      out.history_compliance.empty() ? 0.0 : out.history_compliance.front();
  // The FINAL converged state, as `simp_optimize` emits it (simp.cpp:2631): the
  // playback's last frame is the design that is actually shipped, not whatever
  // iteration the stride last landed on.
  if (options.keyframe && options.keyframe_stride > 0)
    options.keyframe(r.physical_density);
  return out;
}


// ── THE STEP-END STATE (stage 7 step 15): the remove-only limit, saved and loaded ──
namespace {
const char kRoMagic[12] = {'T', 'O', 'P', 'O', 'P', 'T', '-', 'R', 'O', ' ', '1', '\n'};
}  // namespace

bool plsm_remove_only_save(const PlsmRemoveOnly& state, const std::string& path, std::string* error) {
  std::ofstream f(path, std::ios::binary);
  if (!f) {
    if (error != nullptr) *error = "cannot write " + path;
    return false;
  }
  const std::int32_t k = state.k;
  const std::uint64_t ns = state.last_samples.size(), nc = state.last_cells.size(), ng = state.last_grid.size();
  f.write(kRoMagic, sizeof(kRoMagic));
  f.write(reinterpret_cast<const char*>(&k), sizeof(k));
  f.write(reinterpret_cast<const char*>(&ns), sizeof(ns));
  f.write(reinterpret_cast<const char*>(&nc), sizeof(nc));
  f.write(reinterpret_cast<const char*>(&ng), sizeof(ng));
  std::vector<std::int32_t> cells(state.last_cells.begin(), state.last_cells.end());
  f.write(reinterpret_cast<const char*>(state.last_samples.data()), static_cast<std::streamsize>(ns * sizeof(double)));
  f.write(reinterpret_cast<const char*>(cells.data()), static_cast<std::streamsize>(nc * sizeof(std::int32_t)));
  f.write(reinterpret_cast<const char*>(state.last_grid.data()), static_cast<std::streamsize>(ng * sizeof(double)));
  if (!f) {
    if (error != nullptr) *error = "writing " + path + " failed";
    return false;
  }
  return true;
}

bool plsm_remove_only_load(PlsmRemoveOnly* state, const std::string& path, std::string* error) {
  auto fail = [&](const std::string& why) {
    if (error != nullptr) *error = path + ": " + why;
    return false;
  };
  if (state == nullptr) return fail("no state to load into");
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) return fail("cannot read it");
  const std::uint64_t size = static_cast<std::uint64_t>(f.tellg());
  f.seekg(0);
  char magic[sizeof(kRoMagic)] = {};
  std::int32_t k = 0;
  std::uint64_t ns = 0, nc = 0, ng = 0;
  f.read(magic, sizeof(magic));
  f.read(reinterpret_cast<char*>(&k), sizeof(k));
  f.read(reinterpret_cast<char*>(&ns), sizeof(ns));
  f.read(reinterpret_cast<char*>(&nc), sizeof(nc));
  f.read(reinterpret_cast<char*>(&ng), sizeof(ng));
  if (!f || std::memcmp(magic, kRoMagic, sizeof(kRoMagic)) != 0) return fail("not a remove-only state file");
  const std::uint64_t head = sizeof(kRoMagic) + sizeof(k) + 3 * sizeof(std::uint64_t);
  const std::uint64_t limit = std::uint64_t{1} << 40;
  if (ns > limit || nc > limit || ng > limit ||
      size != head + ns * sizeof(double) + nc * sizeof(std::int32_t) + ng * sizeof(double))
    return fail("its length does not match its header");
  PlsmRemoveOnly st;
  st.k = k;
  st.last_samples.resize(ns);
  std::vector<std::int32_t> cells(nc);
  st.last_grid.resize(ng);
  f.read(reinterpret_cast<char*>(st.last_samples.data()), static_cast<std::streamsize>(ns * sizeof(double)));
  f.read(reinterpret_cast<char*>(cells.data()), static_cast<std::streamsize>(nc * sizeof(std::int32_t)));
  f.read(reinterpret_cast<char*>(st.last_grid.data()), static_cast<std::streamsize>(ng * sizeof(double)));
  if (!f) return fail("reading it failed");
  st.last_cells.assign(cells.begin(), cells.end());
  *state = std::move(st);
  return true;
}

}  // namespace topopt
