// TO rebuild stage 1: move_loads_off_void_nodes (load_void_nodes.hpp).
// A 4 x 1 x 1 grid, the last voxel empty: the nodes at x = 4 have no material.
//   1. a small share on void nodes moves to the nearest loaded node with material;
//      each group's force is kept to 1e-12, no force is left on a void node, a group
//      with no void node is passed through as it was, a tie goes to the lowest node;
//   2. a share over 5 % says to refuse and hands back the input;
//   3. no void node: the loads come back exactly as given.
// Pure C++/std.
#include <cmath>
#include <cstdio>
#include <vector>

#include "topopt/load_void_nodes.hpp"

using namespace topopt;

static int failures = 0;
static void check(bool ok, const char* what) {
  std::printf("  %s: %s\n", ok ? "pass" : "FAIL", what);
  if (!ok) ++failures;
}

static int node(int i, int j, int k) { return i + 5 * (j + 2 * k); }  // nx = 4, ny = 1

static void sums(const std::vector<NodalLoad>& l, std::size_t b, std::size_t e, double s[3]) {
  s[0] = s[1] = s[2] = 0.0;
  for (std::size_t x = b; x < e; ++x) s[l[x].component] += l[x].value;
}

int main() {
  VoxelGrid g;
  g.nx = 4;
  g.ny = 1;
  g.nz = 1;
  g.spacing = 1.0;
  g.tags = {VoxelTag::Load, VoxelTag::Interior, VoxelTag::Interior, VoxelTag::Empty};

  // Group 7: four top nodes with material (10 N in y each), two void nodes at x = 4.
  std::vector<NodalLoad> a;
  for (int i = 0; i < 4; ++i) a.push_back({node(i, 1, 1), 1, 10.0});
  a.push_back({node(4, 1, 1), 1, 1.0});
  a.push_back({node(4, 1, 1), 0, 0.5});
  a.push_back({node(4, 0, 0), 2, 0.2});
  // Group 9: all on material, must pass through untouched.
  std::vector<NodalLoad> b = {{node(0, 0, 0), 2, -3.0}, {node(1, 0, 1), 0, 2.0}};
  std::vector<NodalLoad> in = a;
  in.insert(in.end(), b.begin(), b.end());

  std::printf("1. small share moves\n");
  VoidLoadResult r = move_loads_off_void_nodes(in, {a.size(), b.size()}, {7, 9}, g);
  check(!r.rejected && r.changed, "not refused, changed");
  check(r.groups.size() == 1 && r.groups[0].group == 7 && r.groups[0].void_nodes == 2,
        "one group reported: group 7, 2 void nodes");
  std::printf("     share %.4f %%\n", 100.0 * r.groups[0].share);
  // The output keeps group 7's entries first (6 in all: 4 + one appended for x and z),
  // then group 9's as given.
  const std::size_t na = r.loads.size() - b.size();
  double s0[3], s1[3];
  sums(in, 0, a.size(), s0);
  sums(r.loads, 0, na, s1);
  check(std::fabs(s0[0] - s1[0]) <= 1e-12 && std::fabs(s0[1] - s1[1]) <= 1e-12 &&
            std::fabs(s0[2] - s1[2]) <= 1e-12,
        "group 7's force vector kept to 1e-12");
  bool none_on_void = true;
  for (const NodalLoad& l : r.loads)
    if ((l.node == node(4, 1, 1) || l.node == node(4, 0, 0)) && l.value != 0.0) none_on_void = false;
  check(none_on_void, "no force left on a void node");
  bool b_same = true;
  for (std::size_t x = 0; x < b.size(); ++x) {
    const NodalLoad& l = r.loads[na + x];
    b_same = b_same && l.node == b[x].node && l.component == b[x].component && l.value == b[x].value;
  }
  check(b_same, "group 9 passed through as given");
  // Both void nodes go to node (3,1,1): (4,1,1) at distance 1; (4,0,0) at distance 3.
  double on3[3] = {0.0, 0.0, 0.0};
  for (std::size_t x = 0; x < na; ++x)
    if (r.loads[x].node == node(3, 1, 1)) on3[r.loads[x].component] += r.loads[x].value;
  check(std::fabs(on3[0] - 0.5) <= 1e-12 && std::fabs(on3[1] - 11.0) <= 1e-12 &&
            std::fabs(on3[2] - 0.2) <= 1e-12,
        "moved to the nearest loaded node with material");

  std::printf("1b. a tie goes to the lowest node index\n");
  // Void node (4,0,1); loaded nodes with material (3,0,0) and (3,1,1): both at distance 2.
  std::vector<NodalLoad> t = {{node(3, 1, 1), 1, 50.0}, {node(3, 0, 0), 1, 50.0},
                              {node(4, 0, 1), 1, 1.0}};
  VoidLoadResult rt = move_loads_off_void_nodes(t, {}, {}, g);
  double lo = 0.0;
  for (const NodalLoad& l : rt.loads)
    if (l.node == node(3, 0, 0)) lo += l.value;
  check(!rt.rejected && std::fabs(lo - 51.0) <= 1e-12, "tie to node (3,0,0), the lower index");

  std::printf("2. over 5 %% refuses\n");
  std::vector<NodalLoad> big = {{node(0, 1, 1), 1, 10.0}, {node(4, 1, 1), 1, 1.0}};
  VoidLoadResult rb = move_loads_off_void_nodes(big, {}, {}, g);
  check(rb.rejected && !rb.changed, "refused");
  check(rb.groups.size() == 1 && rb.groups[0].share > 0.05, "share over 5 % reported");
  bool same = rb.loads.size() == big.size();
  for (std::size_t x = 0; same && x < big.size(); ++x)
    same = rb.loads[x].node == big[x].node && rb.loads[x].value == big[x].value;
  check(same, "input handed back");

  std::printf("3. no void node: unchanged\n");
  VoidLoadResult rz = move_loads_off_void_nodes(b, {b.size()}, {0}, g);
  bool eq = !rz.changed && !rz.rejected && rz.groups.empty() && rz.loads.size() == b.size();
  for (std::size_t x = 0; eq && x < b.size(); ++x)
    eq = rz.loads[x].node == b[x].node && rz.loads[x].component == b[x].component &&
         rz.loads[x].value == b[x].value;
  check(eq, "the loads come back exactly as given");

  std::printf(failures == 0 ? "to_load_void_nodes: PASS\n" : "to_load_void_nodes: FAIL (%d)\n",
              failures);
  return failures == 0 ? 0 : 1;
}
