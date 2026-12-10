#include "topopt/printed_mass.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>

#include "topopt/analyze.hpp"  // wall_area_fraction

namespace topopt {

PrintedMass printed_mass(const VoxelGrid& grid, const std::vector<double>& density,
                         double iso, const std::vector<double>& member_width_mm,
                         double wall_thickness_mm, double infill_percent,
                         double material_density_g_cm3) {
  const std::size_t n = grid.voxel_count();
  if (density.size() != n || member_width_mm.size() != n)
    throw std::invalid_argument("printed_mass: field size != voxel_count");
  const double infill = std::min(std::max(infill_percent, 0.0), 100.0) / 100.0;
  const double voxel_cm3 = grid.spacing * grid.spacing * grid.spacing * 1e-3;
  double solid = 0.0, printed = 0.0, wall = 0.0;
  for (std::size_t i = 0; i < n; ++i) {
    if (!(density[i] >= iso)) continue;
    const double v = std::min(density[i], 1.0);
    const double fw = wall_area_fraction(member_width_mm[i], wall_thickness_mm);
    solid += v;
    wall += v * fw;
    printed += v * (fw + (1.0 - fw) * infill);
  }
  PrintedMass out;
  out.solid_grams = solid * voxel_cm3 * material_density_g_cm3;
  out.grams = printed * voxel_cm3 * material_density_g_cm3;
  out.wall_share = solid > 0.0 ? wall / solid : 0.0;
  return out;
}

PrintedMass printed_mass_shell(const VoxelGrid& grid, const std::vector<double>& density,
                               double iso, double wall_mm, double top_mm, double bottom_mm,
                               double infill_percent, double material_density_g_cm3) {
  const std::size_t n = grid.voxel_count();
  if (density.size() != n) throw std::invalid_argument("printed_mass_shell: field size != voxel_count");
  const double h = grid.spacing;
  const double infill = std::min(std::max(infill_percent, 0.0), 100.0) / 100.0;
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  auto printed = [&](int i, int j, int k) {
    if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) return false;
    return density[(static_cast<std::size_t>(k) * ny + j) * nx + i] >= iso;
  };
  // A voxel's centre is within d of the surface when a non-printed voxel's centre
  // is within d + h/2 of it (the surface lies half a voxel short of that centre).
  const double wall_reach = wall_mm > 0.0 ? wall_mm + 0.5 * h : 0.0;
  const int rw = wall_reach > 0.0 ? static_cast<int>(std::ceil(wall_reach / h)) : 0;
  const int rt = top_mm > 0.0 ? static_cast<int>(std::ceil((top_mm + 0.5 * h) / h)) : 0;
  const int rb = bottom_mm > 0.0 ? static_cast<int>(std::ceil((bottom_mm + 0.5 * h) / h)) : 0;
  double solid = 0.0, shell = 0.0, out_printed = 0.0;
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        if (!printed(i, j, k)) continue;
        const double v = std::min(density[(static_cast<std::size_t>(k) * ny + j) * nx + i], 1.0);
        bool is_shell = false;
        for (int dj = -rw; dj <= rw && !is_shell; ++dj)
          for (int di = -rw; di <= rw && !is_shell; ++di) {
            if (di == 0 && dj == 0) continue;
            if (h * std::sqrt(static_cast<double>(di * di + dj * dj)) > wall_reach) continue;
            if (!printed(i + di, j + dj, k)) is_shell = true;
          }
        for (int dk = 1; dk <= rt && !is_shell; ++dk)
          if (h * dk <= top_mm + 0.5 * h && !printed(i, j, k + dk)) is_shell = true;
        for (int dk = 1; dk <= rb && !is_shell; ++dk)
          if (h * dk <= bottom_mm + 0.5 * h && !printed(i, j, k - dk)) is_shell = true;
        solid += v;
        if (is_shell) shell += v;
        out_printed += is_shell ? v : v * infill;
      }
  const double voxel_cm3 = h * h * h * 1e-3;
  PrintedMass out;
  out.solid_grams = solid * voxel_cm3 * material_density_g_cm3;
  out.grams = out_printed * voxel_cm3 * material_density_g_cm3;
  out.wall_share = solid > 0.0 ? shell / solid : 0.0;
  return out;
}

// ---- Release 29 (C, D, E) ----------------------------------------------------------

std::vector<char> keep_voxel_mask(const VoxelGrid& grid, const std::vector<KeepRegion>& keeps,
                                  const std::vector<char>& part) {
  std::vector<char> m;
  if (keeps.empty()) return m;
  m.assign(grid.voxel_count(), 0);
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        const std::size_t idx = grid.index(i, j, k);
        if (idx >= part.size() || !part[idx]) continue;
        const Vec3 c = grid.voxel_center(i, j, k);
        for (const KeepRegion& r : keeps)
          if (r.contains(c)) {
            m[idx] = 1;
            break;
          }
      }
  return m;
}

std::vector<char> dropped_bodies(const PrintedBodies& bodies) {
  const std::size_t nb = bodies.bodies.size();
  std::vector<char> dropped(nb, 0);
  if (nb == 0) return dropped;
  const bool none_held = printed_bodies_none_held(bodies);
  const bool anchored_without_loads = !bodies.any_load && bodies.any_anchor && !none_held;
  bool any_carries = false;
  for (const PrintedBody& b : bodies.bodies) any_carries = any_carries || b.carries();
  if ((bodies.decidable || anchored_without_loads) && any_carries) {
    for (std::size_t b = 0; b < nb; ++b) dropped[b] = bodies.bodies[b].carries() ? 0 : 1;
    return dropped;
  }
  std::size_t largest = 0;
  for (std::size_t b = 1; b < nb; ++b)
    if (bodies.bodies[b].voxels > bodies.bodies[largest].voxels) largest = b;
  for (std::size_t b = 0; b < nb; ++b) dropped[b] = b == largest ? 0 : 1;
  return dropped;
}

void piece_to_build_frame(DroppedPiece& d, const BuildFrameRotation& r) {
  const Vec3 lo = d.box_min_mm, hi = d.box_max_mm;
  d.center_mm = to_build_frame(r, d.center_mm);
  for (int c = 0; c < 8; ++c) {
    const Vec3 q = to_build_frame(r, Vec3{(c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y,
                                          (c & 4) ? hi.z : lo.z});
    if (c == 0) {
      d.box_min_mm = q;
      d.box_max_mm = q;
      continue;
    }
    d.box_min_mm = Vec3{std::min(d.box_min_mm.x, q.x), std::min(d.box_min_mm.y, q.y),
                        std::min(d.box_min_mm.z, q.z)};
    d.box_max_mm = Vec3{std::max(d.box_max_mm.x, q.x), std::max(d.box_max_mm.y, q.y),
                        std::max(d.box_max_mm.z, q.z)};
  }
}

namespace {

// THE SHELL MODEL, per piece: printed_mass_shell's rule (a voxel is shell within the wall
// reach of a non-printed voxel in its layer, or within the skins of an up/down-facing
// surface; core voxels print at the infill), with "printed" = a voxel of a piece `want`
// marks. Its own loop, so printed_mass_shell's arithmetic stays as written. Adds each
// piece's printed grams to `grams` (indexed by piece).
void shell_grams_by_piece(const VoxelGrid& grid, const std::vector<int>& label,
                          const std::vector<char>& want, const PieceGramsBasis& b,
                          std::vector<double>& grams) {
  const double h = grid.spacing;
  const double infill = std::min(std::max(b.infill_percent, 0.0), 100.0) / 100.0;
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  auto printed = [&](int i, int j, int k) {
    if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) return false;
    const int p = label[(static_cast<std::size_t>(k) * ny + j) * nx + i];
    return p >= 0 && want[static_cast<std::size_t>(p)] != 0;
  };
  const double wall_reach = b.wall_mm > 0.0 ? b.wall_mm + 0.5 * h : 0.0;
  const int rw = wall_reach > 0.0 ? static_cast<int>(std::ceil(wall_reach / h)) : 0;
  const int rt = b.top_mm > 0.0 ? static_cast<int>(std::ceil((b.top_mm + 0.5 * h) / h)) : 0;
  const int rb = b.bottom_mm > 0.0 ? static_cast<int>(std::ceil((b.bottom_mm + 0.5 * h) / h)) : 0;
  std::vector<double> share(grams.size(), 0.0);
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j)
      for (int i = 0; i < nx; ++i) {
        if (!printed(i, j, k)) continue;
        bool is_shell = false;
        for (int dj = -rw; dj <= rw && !is_shell; ++dj)
          for (int di = -rw; di <= rw && !is_shell; ++di) {
            if (di == 0 && dj == 0) continue;
            if (h * std::sqrt(static_cast<double>(di * di + dj * dj)) > wall_reach) continue;
            if (!printed(i + di, j + dj, k)) is_shell = true;
          }
        for (int dk = 1; dk <= rt && !is_shell; ++dk)
          if (h * dk <= b.top_mm + 0.5 * h && !printed(i, j, k + dk)) is_shell = true;
        for (int dk = 1; dk <= rb && !is_shell; ++dk)
          if (h * dk <= b.bottom_mm + 0.5 * h && !printed(i, j, k - dk)) is_shell = true;
        share[static_cast<std::size_t>(label[(static_cast<std::size_t>(k) * ny + j) * nx + i])] +=
            is_shell ? 1.0 : infill;
      }
  const double voxel_cm3 = h * h * h * 1e-3;
  for (std::size_t p = 0; p < grams.size(); ++p)
    grams[p] = share[p] * voxel_cm3 * b.material_density_g_cm3;
}

// The six fields of each piece `label` names (voxel -> piece id, -1 none) that `want`
// marks, largest first (then the lower id).
struct PieceStats {
  long long voxels = 0;
  double sx = 0.0, sy = 0.0, sz = 0.0;
  int lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
  double grams = 0.0;
  bool touches = false;
};

std::vector<std::pair<int, PieceStats>> piece_stats(const VoxelGrid& grid,
                                                    const std::vector<int>& label, int npieces,
                                                    const std::vector<char>& want,
                                                    const std::vector<char>& keep_mask,
                                                    const PieceGramsBasis& basis) {
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  const std::size_t n = grid.voxel_count();
  std::vector<PieceStats> st(static_cast<std::size_t>(npieces));
  for (std::size_t idx = 0; idx < n; ++idx) {
    const int p = label[idx];
    if (p < 0 || !want[static_cast<std::size_t>(p)]) continue;
    PieceStats& s = st[static_cast<std::size_t>(p)];
    const int i = static_cast<int>(idx % static_cast<std::size_t>(nx));
    const int j = static_cast<int>((idx / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
    const int k = static_cast<int>(idx / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
    if (s.voxels == 0) {
      s.lo[0] = s.hi[0] = i;
      s.lo[1] = s.hi[1] = j;
      s.lo[2] = s.hi[2] = k;
    }
    ++s.voxels;
    const Vec3 c = grid.voxel_center(i, j, k);
    s.sx += c.x;
    s.sy += c.y;
    s.sz += c.z;
    const int q[3] = {i, j, k};
    for (int a = 0; a < 3; ++a) {
      s.lo[a] = std::min(s.lo[a], q[a]);
      s.hi[a] = std::max(s.hi[a], q[a]);
    }
    if (!keep_mask.empty() && !s.touches)
      for (int dk = -1; dk <= 1 && !s.touches; ++dk)
        for (int dj = -1; dj <= 1 && !s.touches; ++dj)
          for (int di = -1; di <= 1 && !s.touches; ++di) {
            const int a = i + di, b = j + dj, c2 = k + dk;
            if (a < 0 || b < 0 || c2 < 0 || a >= nx || b >= ny || c2 >= nz) continue;
            if (keep_mask[grid.index(a, b, c2)]) s.touches = true;
          }
  }
  if (basis.shell) {
    std::vector<double> g(static_cast<std::size_t>(npieces), 0.0);
    shell_grams_by_piece(grid, label, want, basis, g);
    for (int p = 0; p < npieces; ++p) st[static_cast<std::size_t>(p)].grams = g[static_cast<std::size_t>(p)];
  } else {
    const double voxel_cm3 = grid.spacing * grid.spacing * grid.spacing * 1e-3;
    for (PieceStats& s : st)
      s.grams = static_cast<double>(s.voxels) * voxel_cm3 * basis.material_density_g_cm3;
  }
  std::vector<std::pair<int, PieceStats>> out;
  for (int p = 0; p < npieces; ++p)
    if (want[static_cast<std::size_t>(p)] && st[static_cast<std::size_t>(p)].voxels > 0)
      out.emplace_back(p, st[static_cast<std::size_t>(p)]);
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    return a.second.voxels > b.second.voxels;
  });
  return out;
}

DroppedPiece as_piece(const VoxelGrid& grid, const PieceStats& s, long long total_printed) {
  DroppedPiece d;
  const double v = static_cast<double>(s.voxels), h = 0.5 * grid.spacing;
  d.center_mm = Vec3{s.sx / v, s.sy / v, s.sz / v};
  const Vec3 lo = grid.voxel_center(s.lo[0], s.lo[1], s.lo[2]);
  const Vec3 hi = grid.voxel_center(s.hi[0], s.hi[1], s.hi[2]);
  d.box_min_mm = Vec3{lo.x - h, lo.y - h, lo.z - h};
  d.box_max_mm = Vec3{hi.x + h, hi.y + h, hi.z + h};
  d.grams = s.grams;
  d.share = total_printed > 0 ? v / static_cast<double>(total_printed) : 0.0;
  d.touches_kept_part = s.touches;
  return d;
}

long long printed_total(const PrintedBodies& bodies) {
  long long t = 0;
  for (const PrintedBody& b : bodies.bodies) t += b.voxels;
  return t;
}

// 26-connected flood of the voxels `inside` accepts. `visit(idx, id)` is called once per
// voxel with its piece id; returns the piece count. The stack holds `Index` (uint32 where
// the grid allows, as not_held_flood does).
template <class Index, class Inside, class Visit>
int flood(const VoxelGrid& grid, std::vector<char>& seen, Inside inside, Visit visit) {
  const int nx = grid.nx, ny = grid.ny, nz = grid.nz;
  std::vector<Index> stack;
  int count = 0;
  for (std::size_t seed = 0; seed < seen.size(); ++seed) {
    if (seen[seed] || !inside(seed)) continue;
    const int id = count++;
    seen[seed] = 1;
    stack.assign(1, static_cast<Index>(seed));
    while (!stack.empty()) {
      const std::size_t idx = stack.back();
      stack.pop_back();
      visit(idx, id);
      const int i = static_cast<int>(idx % static_cast<std::size_t>(nx));
      const int j = static_cast<int>((idx / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
      const int k = static_cast<int>(idx / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int a = i + di, b = j + dj, c = k + dk;
            if (a < 0 || b < 0 || c < 0 || a >= nx || b >= ny || c >= nz) continue;
            const std::size_t nidx = grid.index(a, b, c);
            if (seen[nidx] || !inside(nidx)) continue;
            seen[nidx] = 1;
            stack.push_back(static_cast<Index>(nidx));
          }
    }
  }
  return count;
}
template <class Inside, class Visit>
int flood_any(const VoxelGrid& grid, std::vector<char>& seen, Inside inside, Visit visit) {
  return grid.voxel_count() <= 0xFFFFFFFFull
             ? flood<std::uint32_t>(grid, seen, inside, visit)
             : flood<std::size_t>(grid, seen, inside, visit);
}

}  // namespace

PieceList dropped_piece_list(const VoxelGrid& grid, const PrintedBodies& bodies,
                             const std::vector<char>& dropped, const std::vector<char>& keep_mask,
                             const PieceGramsBasis& basis, std::size_t max_listed) {
  PieceList out;
  bool any = false;
  for (const char d : dropped) any = any || d;
  if (!any) return out;
  const long long total = printed_total(bodies);
  const auto stats = piece_stats(grid, bodies.body_of_voxel,
                                 static_cast<int>(bodies.bodies.size()), dropped, keep_mask, basis);
  for (std::size_t r = 0; r < stats.size(); ++r) {
    if (r < max_listed) {
      out.listed.push_back(as_piece(grid, stats[r].second, total));
      continue;
    }
    ++out.more_count;
    out.more_grams += stats[r].second.grams;
    out.more_share += total > 0 ? static_cast<double>(stats[r].second.voxels) /
                                      static_cast<double>(total)
                                : 0.0;
  }
  return out;
}

bool kept_part_loose(const PrintedBodies& bodies, const std::vector<char>& keep_mask) {
  if (keep_mask.empty() || !bodies.any_anchor) return false;
  for (std::size_t idx = 0; idx < keep_mask.size(); ++idx) {
    if (!keep_mask[idx]) continue;
    const int b = bodies.body_of_voxel[idx];
    if (b >= 0 && bodies.bodies[static_cast<std::size_t>(b)].anchor_voxels == 0) return true;
  }
  return false;
}

std::vector<DroppedPiece> joined_by_kept_part(const VoxelGrid& grid, const PrintedBodies& bodies,
                                              const std::vector<char>& dropped,
                                              const std::vector<char>& keep_mask,
                                              const std::vector<char>& drawn,
                                              const PieceGramsBasis& basis,
                                              std::size_t max_listed) {
  std::vector<DroppedPiece> out;
  if (keep_mask.empty()) return out;
  const std::size_t n = grid.voxel_count();
  // 1. The version's pieces: its kept bodies with the keep voxels left out.
  std::vector<int> version(n, -1);
  std::vector<int> body_of_piece;
  std::vector<char> seen(n, 0);
  const int version_count = flood_any(
      grid, seen,
      [&](std::size_t idx) {
        const int b = bodies.body_of_voxel[idx];
        return b >= 0 && !dropped[static_cast<std::size_t>(b)] && !keep_mask[idx];
      },
      [&](std::size_t idx, int id) {
        version[idx] = id;
        if (static_cast<std::size_t>(id) == body_of_piece.size())
          body_of_piece.push_back(bodies.body_of_voxel[idx]);
      });
  if (version_count < 2) return out;
  // 2. The drawn part's pieces (keep voxels left out): each version piece's home is the
  //    first drawn piece the flood meets it in. Only a mark per voxel is kept.
  std::fill(seen.begin(), seen.end(), 0);
  std::vector<int> home(static_cast<std::size_t>(version_count), -1);
  (void)flood_any(
      grid, seen, [&](std::size_t idx) { return drawn[idx] && !keep_mask[idx]; },
      [&](std::size_t idx, int id) {
        const int v = version[idx];
        if (v >= 0 && home[static_cast<std::size_t>(v)] < 0) home[static_cast<std::size_t>(v)] = id;
      });
  seen.clear();
  seen.shrink_to_fit();
  // 3. A group = (drawn piece, full printed body, keep voxels included). Two pieces of
  //    one group are one body only through kept voxels: the kept part is the join.
  std::map<std::pair<int, int>, int> group_size;
  for (int v = 0; v < version_count; ++v)
    if (home[static_cast<std::size_t>(v)] >= 0)
      ++group_size[{home[static_cast<std::size_t>(v)], body_of_piece[static_cast<std::size_t>(v)]}];
  std::vector<char> in_split(static_cast<std::size_t>(version_count), 0);
  bool any = false;
  for (int v = 0; v < version_count; ++v) {
    const int d = home[static_cast<std::size_t>(v)];
    in_split[static_cast<std::size_t>(v)] =
        d >= 0 && group_size[{d, body_of_piece[static_cast<std::size_t>(v)]}] >= 2;
    any = any || in_split[static_cast<std::size_t>(v)];
  }
  if (!any) return out;
  const auto stats = piece_stats(grid, version, version_count, in_split, keep_mask, basis);
  // Largest first already: in each group the first one met is its largest.
  std::map<std::pair<int, int>, char> largest_seen;
  const long long total = printed_total(bodies);
  for (const auto& ps : stats) {
    const std::pair<int, int> g{home[static_cast<std::size_t>(ps.first)],
                                body_of_piece[static_cast<std::size_t>(ps.first)]};
    if (!largest_seen[g]) {
      largest_seen[g] = 1;
      continue;
    }
    if (out.size() < max_listed) out.push_back(as_piece(grid, ps.second, total));
  }
  return out;
}

}  // namespace topopt
