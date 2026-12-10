#pragma once

// STAGE 7 STEP 8 FIX (2): THE CHECK'S SOLVE AGAIN WITHOUT ITS HINGES.
//
// The voxels of a file whose surface is thinner than a cube can be joined to the rest only along an edge or at a
// corner (load_void_nodes.hpp, voxels_held_by_faces). In the hex8 solve such a piece turns freely, the system is
// singular, and the solve gives no field (the motor mount's 0.45 frame at round 25, the stand's 0.45 step end,
// 12-09: "accepted variant von_mises_field size 0"). Only when the first solve did not converge, and only when the
// file has such material, it is solved again with that material out of the SOLVE (a stress view, analyze.hpp) and
// still in the file (its grams count); a load on it moves to the nearest loaded node with material joined by a face,
// under the stage 1 share rule (more than its share: no reading, as before). A solve that converged is never
// touched, so every reading that exists today is the same.
//
// `solve(view, loads)` is the caller's one analysis solve: `view` null for the first (exactly the caller's own
// solve), the stress view for the second.

#include <algorithm>
#include <cstddef>
#include <vector>

#include "topopt/analyze.hpp"
#include "topopt/load_void_nodes.hpp"

namespace topopt {

struct HingeRetry {
  bool tried = false;        // the first solve did not converge and some material reaches no support by a face
  long long out_cubes = 0;   // that material's cubes, out of the second solve (their grams still count)
  bool moved = false;        // a load on them moved to the nearest loaded node joined by a face
  double moved_share = 0.0;  // the largest share of a load group's force moved
  bool rejected = false;     // more than a group's share on them: no second solve, no reading
};

template <class Solve>
FixedDesignAnalysis certify_with_hinge_retry(const VoxelGrid& grid, const std::vector<double>& density,
                                             const std::vector<DirichletBC>& bcs,
                                             const std::vector<NodalLoad>& loads,
                                             const std::vector<std::size_t>& group_sizes,
                                             const std::vector<std::size_t>& group_ids, Solve&& solve,
                                             HingeRetry* info) {
  HingeRetry local;
  HingeRetry& r = info != nullptr ? *info : local;
  r = HingeRetry{};
  FixedDesignAnalysis fa = solve(static_cast<const StressView*>(nullptr), loads);
  if (!fa.non_convergent) return fa;
  const std::vector<char> held = voxels_held_by_faces(grid, bcs);
  if (held.empty()) return fa;
  r.tried = true;
  StressView view{grid, density};
  for (std::size_t e = 0; e < held.size(); ++e)
    if (view.grid.tags[e] != VoxelTag::Empty && !held[e]) {
      view.grid.tags[e] = VoxelTag::Empty;
      if (e < view.density.size()) view.density[e] = 0.0;
      ++r.out_cubes;
    }
  VoidLoadResult vl = move_loads_off_void_nodes(loads, group_sizes, group_ids, view.grid);
  for (const VoidLoadGroup& g : vl.groups) r.moved_share = std::max(r.moved_share, g.share);
  if (vl.rejected) {
    r.rejected = true;
    return fa;
  }
  r.moved = vl.changed;
  return solve(&view, vl.changed ? vl.loads : loads);
}

}  // namespace topopt
