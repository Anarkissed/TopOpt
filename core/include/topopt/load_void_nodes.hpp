// load_void_nodes.hpp -- TO rebuild stage 1 (face loads): a load on a node with
// no material around it, in the re-check of a finished file.
//
// The drawn-face loader spreads a load over all 8 corners of each voxel the face
// lies on. A finished file can lose one of those voxels at an edge (the finish
// rounds it, the re-voxelisation's centre test drops it), and its outer corner
// then has no element at all: the solver refuses the whole system ("load applied
// to a void DOF"). move_loads_off_void_nodes moves such a node's force to the
// nearest loaded node of the same group that has material, when it is a small
// share of the group (at most `max_share`), and says to refuse otherwise.
// A load list with no such node comes back unchanged.
#pragma once

#include <cmath>
#include <cstddef>
#include <map>
#include <vector>

#include "topopt/fea.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

// The analysis's rejection reason when a group's loaded nodes without material
// carry more than the share allowed.
inline constexpr const char* kNoMaterialUnderLoadReason =
    "the file has no material under part of a load";
inline constexpr double kVoidLoadMaxShare = 0.05;

struct VoidLoadGroup {
  std::size_t group = 0;       // the caller's group number
  std::size_t void_nodes = 0;  // loaded nodes with no material around them
  double share = 0.0;          // their force, as a share of the group's
};

// STAGE 7 STEP 8 FIX (2): the voxels of `grid` (not Empty) whose FACE-connected
// (6-connected) piece reaches a support: a node of one of its voxels carries a BC
// that is not released. In a hex8 model a voxel shares 2 nodes along an edge and 1
// at a corner, so a piece joined to the rest only there is a hinge, free to turn,
// and the system holding it is singular. Empty when every voxel is held, or none is
// (no support on this grid: nothing to tell apart).
inline std::vector<char> voxels_held_by_faces(const VoxelGrid& grid, const std::vector<DirichletBC>& bcs) {
  const std::size_t nv = grid.voxel_count();
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  const long long nnodes = static_cast<long long>(nx + 1) * (ny + 1) * (nz + 1);
  std::vector<char> support(static_cast<std::size_t>(nnodes), 0);
  for (const DirichletBC& b : bcs)
    if (!b.released && b.node >= 0 && b.node < nnodes) support[static_cast<std::size_t>(b.node)] = 1;
  std::vector<char> held(nv, 0), seen(nv, 0);
  std::vector<int> queue;
  bool all = true, any = false;
  for (std::size_t seed = 0; seed < nv; ++seed) {
    if (grid.tags[seed] == VoxelTag::Empty || seen[seed]) continue;
    queue.clear();
    queue.push_back(static_cast<int>(seed));
    seen[seed] = 1;
    bool reaches = false;
    for (std::size_t q = 0; q < queue.size(); ++q) {
      const int e = queue[q];
      const int i = e % nx, j = (e / nx) % ny, k = e / (nx * ny);
      if (!reaches)
        for (int nd : fea_element_nodes(grid, i, j, k))
          if (support[static_cast<std::size_t>(nd)]) {
            reaches = true;
            break;
          }
      const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
      for (const auto& d : nb) {
        const int a = i + d[0], b = j + d[1], c = k + d[2];
        if (a < 0 || b < 0 || c < 0 || a >= nx || b >= ny || c >= nz) continue;
        const std::size_t f = grid.index(a, b, c);
        if (grid.tags[f] != VoxelTag::Empty && !seen[f]) {
          seen[f] = 1;
          queue.push_back(static_cast<int>(f));
        }
      }
    }
    if (reaches) {
      for (int e : queue) held[static_cast<std::size_t>(e)] = 1;
      any = true;
    } else {
      all = false;
    }
  }
  if (all || !any) held.clear();
  return held;
}

struct VoidLoadResult {
  std::vector<NodalLoad> loads;       // the loads to solve (the input when unchanged)
  std::vector<VoidLoadGroup> groups;  // only the groups that had a void node
  bool changed = false;               // a force was moved
  bool rejected = false;              // a group was over the share: do not solve
};

// `group_sizes`: consecutive runs of `loads`, one per group (their sum must equal
// loads.size(), otherwise the whole list is one group); `group_ids` names them
// (defaults to 0, 1, ...). A node has material when one of the 8 voxels around it
// is not Empty in `grid`. Ties for the nearest node go to the lowest node index.
inline VoidLoadResult move_loads_off_void_nodes(const std::vector<NodalLoad>& loads,
                                                std::vector<std::size_t> group_sizes,
                                                std::vector<std::size_t> group_ids,
                                                const VoxelGrid& grid,
                                                double max_share = kVoidLoadMaxShare) {
  VoidLoadResult out;
  std::size_t total = 0;
  for (std::size_t s : group_sizes) total += s;
  if (total != loads.size()) {
    group_sizes.assign(1, loads.size());
    group_ids.clear();
  }
  if (group_ids.size() != group_sizes.size()) {
    group_ids.resize(group_sizes.size());
    for (std::size_t g = 0; g < group_ids.size(); ++g) group_ids[g] = g;
  }
  const int nnx = grid.nx + 1, nny = grid.ny + 1;
  auto ijk = [&](int n, int& i, int& j, int& k) {
    i = n % nnx;
    j = (n / nnx) % nny;
    k = n / (nnx * nny);
  };
  auto has_material = [&](int n) {
    int ni = 0, nj = 0, nk = 0;
    ijk(n, ni, nj, nk);
    for (int dk = -1; dk <= 0; ++dk)
      for (int dj = -1; dj <= 0; ++dj)
        for (int di = -1; di <= 0; ++di) {
          const int i = ni + di, j = nj + dj, k = nk + dk;
          if (i < 0 || j < 0 || k < 0 || i >= grid.nx || j >= grid.ny || k >= grid.nz) continue;
          if (grid.tag(i, j, k) != VoxelTag::Empty) return true;
        }
    return false;
  };
  struct Vec { double f[3] = {0.0, 0.0, 0.0}; };
  struct Plan { std::size_t begin = 0, end = 0; std::map<int, int> move; };  // void -> target
  std::vector<Plan> plans;
  std::size_t begin = 0;
  for (std::size_t g = 0; g < group_sizes.size(); ++g) {
    const std::size_t end = begin + group_sizes[g];
    std::map<int, Vec> node_force;  // ordered by node index
    for (std::size_t e = begin; e < end; ++e) {
      const NodalLoad& l = loads[e];
      if (l.value != 0.0 && l.component >= 0 && l.component < 3)
        node_force[l.node].f[l.component] += l.value;
    }
    double sum[3] = {0.0, 0.0, 0.0}, mag_all = 0.0, mag_void = 0.0;
    std::vector<int> voids, solids;
    for (const auto& kv : node_force) {
      const double m = std::sqrt(kv.second.f[0] * kv.second.f[0] + kv.second.f[1] * kv.second.f[1] +
                                 kv.second.f[2] * kv.second.f[2]);
      if (!(m > 0.0)) continue;
      for (int c = 0; c < 3; ++c) sum[c] += kv.second.f[c];
      mag_all += m;
      if (has_material(kv.first)) {
        solids.push_back(kv.first);
      } else {
        voids.push_back(kv.first);
        mag_void += m;
      }
    }
    if (!voids.empty()) {
      const double net = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
      const double denom = net > 0.0 ? net : mag_all;
      VoidLoadGroup rep;
      rep.group = group_ids[g];
      rep.void_nodes = voids.size();
      rep.share = denom > 0.0 ? mag_void / denom : 1.0;
      out.groups.push_back(rep);
      if (rep.share > max_share || solids.empty()) {
        out.rejected = true;
      } else {
        Plan p;
        p.begin = begin;
        p.end = end;
        for (int v : voids) {
          int vi = 0, vj = 0, vk = 0;
          ijk(v, vi, vj, vk);
          long long best = -1;
          int target = solids.front();
          for (int s : solids) {  // ascending node index: the first of equals wins
            int si = 0, sj = 0, sk = 0;
            ijk(s, si, sj, sk);
            const long long d = static_cast<long long>(si - vi) * (si - vi) +
                                static_cast<long long>(sj - vj) * (sj - vj) +
                                static_cast<long long>(sk - vk) * (sk - vk);
            if (best < 0 || d < best) {
              best = d;
              target = s;
            }
          }
          p.move[v] = target;
        }
        plans.push_back(std::move(p));
      }
    }
    begin = end;
  }
  if (out.rejected || plans.empty()) {
    out.loads = loads;
    return out;
  }
  // Rebuild: every entry kept in order except a moved node's; its force is added
  // to the target's entry of the same component (appended when there is none).
  out.changed = true;
  std::vector<NodalLoad> res;
  res.reserve(loads.size());
  std::size_t pi = 0;
  for (std::size_t g = 0, b = 0; g < group_sizes.size(); ++g) {
    const std::size_t e_end = b + group_sizes[g];
    const Plan* p = (pi < plans.size() && plans[pi].begin == b) ? &plans[pi++] : nullptr;
    if (p == nullptr) {
      for (std::size_t e = b; e < e_end; ++e) res.push_back(loads[e]);
    } else {
      std::map<std::pair<int, int>, double> moved;  // (target, component) -> force
      for (std::size_t e = b; e < e_end; ++e) {
        const auto it = p->move.find(loads[e].node);
        if (it != p->move.end()) moved[{it->second, loads[e].component}] += loads[e].value;
      }
      for (std::size_t e = b; e < e_end; ++e) {
        if (p->move.count(loads[e].node)) continue;
        NodalLoad l = loads[e];
        const auto mv = moved.find({l.node, l.component});
        if (mv != moved.end()) {
          l.value += mv->second;
          moved.erase(mv);
        }
        res.push_back(l);
      }
      for (const auto& kv : moved) res.push_back({kv.first.first, kv.first.second, kv.second});
    }
    b = e_end;
  }
  out.loads = std::move(res);
  return out;
}

}  // namespace topopt
