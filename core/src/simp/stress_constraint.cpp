// stress_constraint.cpp -- TO rebuild stage 6a.1: the strength check the optimiser
// holds, and its sensitivity. See topopt/stress_constraint.hpp for the reading,
// the aggregate and what is not included. The stress matrix, the von Mises form
// and the adjoint follow the old SIMP copy (simp.cpp, stress_aggregate_from_solution,
// ledger S-01), ported here because that copy goes with SIMP in stage 10.

#include "topopt/stress_constraint.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace topopt {
namespace {

// sigma^T Vm sigma = von Mises^2 (Voigt [xx,yy,zz,xy,yz,zx], true shear).
constexpr double kVm[6][6] = {
    {1.0, -0.5, -0.5, 0.0, 0.0, 0.0}, {-0.5, 1.0, -0.5, 0.0, 0.0, 0.0},
    {-0.5, -0.5, 1.0, 0.0, 0.0, 0.0}, {0.0, 0.0, 0.0, 3.0, 0.0, 0.0},
    {0.0, 0.0, 0.0, 0.0, 3.0, 0.0},   {0.0, 0.0, 0.0, 0.0, 0.0, 3.0}};

// Centroid DB = D0 B (6 x 24) of the solid isotropic material on a cube of edge h,
// the same construction as hex8_stress at natural coordinates (0, 0, 0).
std::array<double, 6 * 24> centroid_db(double E, double nu, double h) {
  static constexpr double kXi[8] = {-1, 1, 1, -1, -1, 1, 1, -1};
  static constexpr double kEta[8] = {-1, -1, 1, 1, -1, -1, 1, 1};
  static constexpr double kZeta[8] = {-1, -1, -1, -1, 1, 1, 1, 1};
  double B[6][24] = {};
  for (int a = 0; a < 8; ++a) {
    const double dx = 0.25 * kXi[a] / h, dy = 0.25 * kEta[a] / h, dz = 0.25 * kZeta[a] / h;
    const int cx = 3 * a, cy = 3 * a + 1, cz = 3 * a + 2;
    B[0][cx] = dx;
    B[1][cy] = dy;
    B[2][cz] = dz;
    B[3][cx] = dy;
    B[3][cy] = dx;
    B[4][cy] = dz;
    B[4][cz] = dy;
    B[5][cx] = dz;
    B[5][cz] = dx;
  }
  const double c = E / ((1.0 + nu) * (1.0 - 2.0 * nu));
  double D[6][6] = {};
  D[0][0] = D[1][1] = D[2][2] = c * (1.0 - nu);
  D[0][1] = D[0][2] = D[1][0] = D[1][2] = D[2][0] = D[2][1] = c * nu;
  D[3][3] = D[4][4] = D[5][5] = c * (1.0 - 2.0 * nu) / 2.0;
  std::array<double, 6 * 24> db{};
  for (int r = 0; r < 6; ++r)
    for (int col = 0; col < 24; ++col) {
      double s = 0.0;
      for (int m = 0; m < 6; ++m) s += D[r][m] * B[m][col];
      db[static_cast<std::size_t>(r) * 24 + col] = s;
    }
  return db;
}

std::array<double, 24> gather(const VoxelGrid& g, const std::vector<double>& u, int i, int j,
                              int k) {
  const std::array<int, 8> en = fea_element_nodes(g, i, j, k);
  std::array<double, 24> ue{};
  for (int a = 0; a < 8; ++a)
    for (int comp = 0; comp < 3; ++comp)
      ue[static_cast<std::size_t>(3 * a + comp)] = u[static_cast<std::size_t>(3 * en[a] + comp)];
  return ue;
}

double clamp_fill(const SimpParams& p, double f) {
  return std::min(1.0, std::max(p.density_min, f));
}

// u_e^T K0 v_e for one element.
double element_energy(const Hex8Stiffness& K0, const std::array<double, 24>& a,
                      const std::array<double, 24>& b) {
  double s = 0.0;
  for (int r = 0; r < 24; ++r) {
    double kr = 0.0;
    for (int c = 0; c < 24; ++c) kr += K0(r, c) * b[static_cast<std::size_t>(c)];
    s += a[static_cast<std::size_t>(r)] * kr;
  }
  return s;
}

}  // namespace

std::vector<double> stress_constraint_moduli(const VoxelGrid& grid, const SimpParams& params,
                                             const std::vector<double>& fill) {
  if (fill.size() != grid.voxel_count())
    throw std::invalid_argument("stress_constraint_moduli: fill size != voxel_count");
  std::vector<double> ey(grid.voxel_count(), 0.0);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        if (!grid.solid(i, j, k)) continue;
        const std::size_t e = grid.index(i, j, k);
        ey[e] = std::pow(clamp_fill(params, fill[e]), params.penalty) * params.youngs_modulus;
      }
  return ey;
}

StrengthAggregate stress_aggregate(const VoxelGrid& grid, const SimpParams& params,
                                 const std::vector<double>& fill, const FeaSolution& u,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<char>& watched,
                                 const StressConstraintOptions& o, bool with_sensitivity) {
  const std::size_t N = grid.voxel_count();
  const std::size_t ndof = static_cast<std::size_t>(3 * fea_node_count(grid));
  if (fill.size() != N || watched.size() != N || u.u.size() != ndof)
    throw std::invalid_argument("stress_aggregate: size mismatch");
  if (!(o.p > 0.0)) throw std::invalid_argument("stress_aggregate: P must be > 0");
  if (!(o.q > 0.0 && o.q < params.penalty))
    throw std::invalid_argument("stress_aggregate: q must be in (0, penalty)");
  if (o.scale != nullptr && o.scale->size() != N)
    throw std::invalid_argument("stress_aggregate: scale size != voxel_count");
  const VoxelAverage* A = o.average;
  if (A != nullptr && A->row_start.size() != N + 1)
    throw std::invalid_argument("stress_aggregate: average rows != voxel_count + 1");

  const std::array<double, 6 * 24> db =
      centroid_db(params.youngs_modulus, params.poisson, grid.spacing);
  const double w = grid.spacing * grid.spacing * grid.spacing;

  // Pass 1: v_e, r_e = fill^q v_e, and the centroid stress (kept for the adjoint).
  std::vector<double> v(N, 0.0), r(N, 0.0);
  std::vector<std::array<double, 6>> sig(N);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        if (!grid.solid(i, j, k)) continue;
        const std::size_t e = grid.index(i, j, k);
        const std::array<double, 24> ue = gather(grid, u.u, i, j, k);
        std::array<double, 6> s{};
        for (int row = 0; row < 6; ++row) {
          double acc = 0.0;
          for (int d = 0; d < 24; ++d)
            acc += db[static_cast<std::size_t>(row) * 24 + d] * ue[static_cast<std::size_t>(d)];
          s[static_cast<std::size_t>(row)] = acc;
        }
        double vsq = 0.0;
        for (int a = 0; a < 6; ++a)
          for (int b = 0; b < 6; ++b)
            vsq += s[static_cast<std::size_t>(a)] * kVm[a][b] * s[static_cast<std::size_t>(b)];
        v[e] = vsq > 0.0 ? std::sqrt(vsq) : 0.0;
        r[e] = std::pow(clamp_fill(params, fill[e]), o.q) * v[e];
        sig[e] = s;
      }

  // The reading s_e on the watched set, and the two sums.
  std::vector<double> s(N, 0.0);
  double num = 0.0, den = 0.0;
  StrengthAggregate out;
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        const std::size_t e = grid.index(i, j, k);
        if (!grid.solid(i, j, k) || watched[e] == 0) continue;
        if (o.read_min_fill > 0.0 && fill[e] < o.read_min_fill) continue;
        double a = r[e];
        if (A != nullptr) {
          a = 0.0;
          for (std::size_t t = A->row_start[e]; t < A->row_start[e + 1]; ++t)
            a += A->weight[t] * r[A->col[t]];
        }
        const double se = (o.scale != nullptr ? (*o.scale)[e] : 1.0) * a;
        s[e] = se;
        if (!(se > 0.0)) continue;
        const double sp = std::pow(se, o.p);
        num += w * sp * se;
        den += w * sp;
        out.max_reading = std::max(out.max_reading, se);
        ++out.watched;
      }
  out.value = den > 0.0 ? num / den : 0.0;
  out.reading = s;
  if (!with_sensitivity) return out;
  out.d_value.assign(N, 0.0);
  if (!(den > 0.0)) {
    out.adjoint_cg.converged = true;  // a stress-free field: dG = 0
    return out;
  }

  // dG/ds_e = w s^(P-1) ((P+1) s - P G) / den on the watched set; then through the
  // scale and the average to dG/dr_j.
  std::vector<double> dr(N, 0.0);
  for (std::size_t e = 0; e < N; ++e) {
    const double se = s[e];
    if (!(se > 0.0)) continue;
    const double dGds = w * std::pow(se, o.p - 1.0) * ((o.p + 1.0) * se - o.p * out.value) / den;
    const double dGda = dGds * (o.scale != nullptr ? (*o.scale)[e] : 1.0);
    if (A == nullptr) {
      dr[e] += dGda;
    } else {
      for (std::size_t t = A->row_start[e]; t < A->row_start[e + 1]; ++t)
        dr[A->col[t]] += dGda * A->weight[t];
    }
  }

  // Adjoint right-hand side dG/du = sum_j dr_j fill_j^q (Vm sigma_j)^T DB / v_j.
  std::vector<double> beta(ndof, 0.0);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        const std::size_t e = grid.index(i, j, k);
        if (!grid.solid(i, j, k) || dr[e] == 0.0 || !(v[e] > 0.0)) continue;
        const double coef = dr[e] * std::pow(clamp_fill(params, fill[e]), o.q) / v[e];
        std::array<double, 6> vs{};
        for (int a = 0; a < 6; ++a) {
          double acc = 0.0;
          for (int b = 0; b < 6; ++b) acc += kVm[a][b] * sig[e][static_cast<std::size_t>(b)];
          vs[static_cast<std::size_t>(a)] = acc;
        }
        const std::array<int, 8> en = fea_element_nodes(grid, i, j, k);
        for (int a = 0; a < 8; ++a)
          for (int comp = 0; comp < 3; ++comp) {
            const int d = 3 * a + comp;
            double t = 0.0;
            for (int row = 0; row < 6; ++row)
              t += db[static_cast<std::size_t>(row) * 24 + d] * vs[static_cast<std::size_t>(row)];
            beta[static_cast<std::size_t>(3 * en[a] + comp)] += coef * t;
          }
      }
  std::vector<NodalLoad> beta_loads;
  for (std::size_t d = 0; d < ndof; ++d)
    if (beta[d] != 0.0)
      beta_loads.push_back({static_cast<int>(d / 3), static_cast<int>(d % 3), beta[d]});
  const std::vector<double> ey = stress_constraint_moduli(grid, params, fill);
  const FeaSolution lambda = fea_solve_cg(grid, ey, params.poisson, bcs, beta_loads,
                                          o.cg_tolerance, o.cg_max_iterations, &out.adjoint_cg);

  // dG/dfill_e = explicit (fill^q) + adjoint (through u).
  const Hex8Stiffness K0 = hex8_stiffness(1.0, params.poisson, grid.spacing);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        if (!grid.solid(i, j, k)) continue;
        const std::size_t e = grid.index(i, j, k);
        const double f = clamp_fill(params, fill[e]);
        const double explicit_term = dr[e] * o.q * std::pow(f, o.q - 1.0) * v[e];
        const double quad =
            element_energy(K0, gather(grid, lambda.u, i, j, k), gather(grid, u.u, i, j, k));
        const double adjoint_term =
            -params.penalty * std::pow(f, params.penalty - 1.0) * params.youngs_modulus * quad;
        out.d_value[e] = explicit_term + adjoint_term;
      }
  return out;
}

LoadedMovement loaded_movement(const VoxelGrid& grid, const SimpParams& params,
                               const std::vector<double>& fill, const FeaSolution& u,
                               const std::vector<NodalLoad>& loads) {
  const std::size_t N = grid.voxel_count();
  if (fill.size() != N || u.u.size() != static_cast<std::size_t>(3 * fea_node_count(grid)))
    throw std::invalid_argument("loaded_movement: size mismatch");
  double fu = 0.0, R[3] = {0.0, 0.0, 0.0};
  for (const NodalLoad& l : loads) {
    fu += l.value * u.at(l.node, l.component);
    R[l.component] += l.value;
  }
  const double rnorm = std::sqrt(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);
  LoadedMovement out;
  out.d_value.assign(N, 0.0);
  if (!(rnorm > 0.0)) return out;  // no resultant: no direction to move along
  out.value = fu / rnorm;
  const Hex8Stiffness K0 = hex8_stiffness(1.0, params.poisson, grid.spacing);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        if (!grid.solid(i, j, k)) continue;
        const std::size_t e = grid.index(i, j, k);
        const double f = clamp_fill(params, fill[e]);
        const std::array<double, 24> ue = gather(grid, u.u, i, j, k);
        out.d_value[e] = -params.penalty * std::pow(f, params.penalty - 1.0) *
                         params.youngs_modulus * element_energy(K0, ue, ue) / rnorm;
      }
  return out;
}

double stress_normalisation_update(StressNormalisation& n, double max_reading,
                                   double aggregate, double damping) {
  if (!(aggregate > 0.0)) return n.c;
  const double target = max_reading / aggregate;
  const double change = target - n.c;
  const bool oscillating = n.updates >= 2 && change * n.last_change < 0.0;
  const double alpha = n.updates == 0 ? 1.0 : (oscillating ? damping : 1.0);
  const double next = alpha * target + (1.0 - alpha) * n.c;
  n.last_change = next - n.c;
  n.c = next;
  ++n.updates;
  return n.c;
}

double a06_bending_factor(double t) {
  static constexpr double kT[7] = {2, 3, 4, 6, 8, 12, 16};
  static constexpr double kRatio[7] = {0.33, 0.56, 0.68, 0.80, 0.85, 0.91, 0.93};
  if (!(t > kT[0])) return 1.0 / kRatio[0];
  if (t > kT[6]) return 1.0;
  for (int m = 0; m < 6; ++m)
    if (t <= kT[m + 1]) {
      const double x = (t - kT[m]) / (kT[m + 1] - kT[m]);
      return 1.0 / (kRatio[m] + x * (kRatio[m + 1] - kRatio[m]));
    }
  return 1.0;
}

}  // namespace topopt
