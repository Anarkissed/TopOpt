// to_grow.inc -- GROWN BRANCHES, the look-first sample (grow.hpp; his request 12-01).
// Included at the end of run_job.cpp, inside `namespace topopt`, after to_run.inc: it
// uses the same job setup the run uses (build_job_setup, resolve_design_domain,
// design_domain_mask), so the kept bodies, keep-outs and keep-clears are the run's own.

namespace {

struct GrowIsland {
  std::vector<std::size_t> voxels;
  bool anchor = false, load = false;
  Vec3 centroid;
  std::vector<Vec3> points;  // a spread of its voxel centres (farthest-point sample)
};

struct GrowNode {
  Vec3 p;
  int parent = -1;
  int island = -1;  // >= 0: a point of that kept island (a root, or joined)
  bool hit = false;  // this node reached a target island
  int origin = -1;   // the anchor island this branch grew from
};

struct GrowAttractor {
  Vec3 p;
  int island = -1;  // -1: a corridor point; >= 0: a point of that target island
  bool alive = true;
  int best = -1;
  double best_d2 = std::numeric_limits<double>::infinity();
  int origin = -1;  // a corridor point: the anchor island whose branches it draws
};

inline double grow_d2(const Vec3& a, const Vec3& b) {
  const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
  return dx * dx + dy * dy + dz * dz;
}

Vec3 grow_center(const VoxelGrid& g, std::size_t v) {
  const int nx = g.nx, ny = g.ny;
  const int i = static_cast<int>(v % static_cast<std::size_t>(nx));
  const int j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
  const int k = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
  return g.voxel_center(i, j, k);
}

// The voxel a point lies in, or -1 outside the grid.
long long grow_voxel_at(const VoxelGrid& g, const Vec3& p) {
  const int i = static_cast<int>(std::floor((p.x - g.origin.x) / g.spacing));
  const int j = static_cast<int>(std::floor((p.y - g.origin.y) / g.spacing));
  const int k = static_cast<int>(std::floor((p.z - g.origin.z) / g.spacing));
  if (i < 0 || j < 0 || k < 0 || i >= g.nx || j >= g.ny || k >= g.nz) return -1;
  return static_cast<long long>(g.index(i, j, k));
}

// The 26-connected pieces of `kept`, each with its centroid and a spread of points.
std::vector<GrowIsland> grow_islands(const VoxelGrid& g, const std::vector<char>& kept, int npoints) {
  const std::size_t n = g.voxel_count();
  std::vector<int> label(n, -1);
  std::vector<GrowIsland> out;
  for (std::size_t s = 0; s < n; ++s) {
    if (!kept[s] || label[s] >= 0) continue;
    GrowIsland isl;
    std::deque<std::size_t> q{s};
    label[s] = static_cast<int>(out.size());
    while (!q.empty()) {
      const std::size_t v = q.front();
      q.pop_front();
      isl.voxels.push_back(v);
      const int i = static_cast<int>(v % static_cast<std::size_t>(g.nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(g.nx)) % static_cast<std::size_t>(g.ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(g.nx) * static_cast<std::size_t>(g.ny)));
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int a = i + di, b = j + dj, c = k + dk;
            if (a < 0 || b < 0 || c < 0 || a >= g.nx || b >= g.ny || c >= g.nz) continue;
            const std::size_t w = g.index(a, b, c);
            if (!kept[w] || label[w] >= 0) continue;
            label[w] = label[s];
            q.push_back(w);
          }
    }
    double sx = 0, sy = 0, sz = 0;
    for (std::size_t v : isl.voxels) {
      const Vec3 c = grow_center(g, v);
      sx += c.x; sy += c.y; sz += c.z;
      if (g.tags[v] == VoxelTag::Fixture) isl.anchor = true;
      if (g.tags[v] == VoxelTag::Load) isl.load = true;
    }
    const double m = static_cast<double>(isl.voxels.size());
    isl.centroid = Vec3{sx / m, sy / m, sz / m};
    // Farthest-point sample: up to `npoints` points, over at most ~4,000 of its voxels.
    const std::size_t stride = std::max<std::size_t>(1, isl.voxels.size() / 4000);
    std::vector<Vec3> cand;
    for (std::size_t t = 0; t < isl.voxels.size(); t += stride) cand.push_back(grow_center(g, isl.voxels[t]));
    std::size_t first = 0;
    for (std::size_t t = 1; t < cand.size(); ++t)
      if (grow_d2(cand[t], isl.centroid) < grow_d2(cand[first], isl.centroid)) first = t;
    std::vector<double> dmin(cand.size(), std::numeric_limits<double>::infinity());
    std::size_t pick = first;
    const std::size_t want = std::min<std::size_t>(static_cast<std::size_t>(std::max(1, npoints)), cand.size());
    for (std::size_t t = 0; t < want; ++t) {
      isl.points.push_back(cand[pick]);
      std::size_t far = pick;
      double fd = -1.0;
      for (std::size_t u = 0; u < cand.size(); ++u) {
        dmin[u] = std::min(dmin[u], grow_d2(cand[u], cand[pick]));
        if (dmin[u] > fd) { fd = dmin[u]; far = u; }
      }
      if (fd <= 0.0) break;
      pick = far;
    }
    out.push_back(std::move(isl));
  }
  return out;
}

double grow_mesh_volume(const TriangleMesh& m) {
  double v = 0.0;
  for (const auto& t : m.triangles) {
    const Vec3& a = m.vertices[static_cast<std::size_t>(t[0])];
    const Vec3& b = m.vertices[static_cast<std::size_t>(t[1])];
    const Vec3& c = m.vertices[static_cast<std::size_t>(t[2])];
    v += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x);
  }
  return std::fabs(v) / 6.0;
}

// exp-smooth minimum: order-independent, blends within about k.
inline double grow_smin(double a, double b, double k) {
  const double m = std::min(a, b);
  return m - k * std::log1p(std::exp(-std::fabs(a - b) / k));
}


// ── THE SPREADING KNIFE (TOSurface's recipe 12-01, agent-scratch/tosurface/knife.py; his ask:
// "add this to help evenly space out the lumps"). Each free vertex moves along its normal onto
// the weighted quadric that best fits its own sheet of surface (normals within 35 deg, within a
// slab of its tangent plane, Gaussian weights): bumps are shaved, dips filled; the moves are
// capped, averaged over near neighbours on the same side (the grain step), tapered to zero at
// pinned vertices, and the volume is put back by one even normal offset at the end. Ported:
// the fit uses the mesh's OWN vertices weighted by their area (not a random cloud), so the
// output is the same on every run. Sizes scale by `s` (1 = the v4 settings: patch 10 mm,
// Gaussian 5 mm, slab 4 mm, cap 1.5 mm, grain 2.5 mm, taper 3 mm).
struct GrowHash {
  double cell = 1.0;
  Vec3 lo;
  int nx = 1, ny = 1, nz = 1;
  std::vector<int> start, items;
  void build(const std::vector<Vec3>& P, const std::vector<char>* use, double c) {
    cell = c;
    Vec3 mn{1e300, 1e300, 1e300}, mx{-1e300, -1e300, -1e300};
    for (std::size_t i = 0; i < P.size(); ++i) {
      if (use && !(*use)[i]) continue;
      mn = Vec3{std::min(mn.x, P[i].x), std::min(mn.y, P[i].y), std::min(mn.z, P[i].z)};
      mx = Vec3{std::max(mx.x, P[i].x), std::max(mx.y, P[i].y), std::max(mx.z, P[i].z)};
    }
    if (mn.x > mx.x) { mn = mx = Vec3{0, 0, 0}; }
    lo = mn;
    nx = static_cast<int>((mx.x - mn.x) / c) + 1;
    ny = static_cast<int>((mx.y - mn.y) / c) + 1;
    nz = static_cast<int>((mx.z - mn.z) / c) + 1;
    std::vector<int> cnt(static_cast<std::size_t>(nx) * ny * nz + 1, 0);
    auto key = [&](const Vec3& p) {
      const int i = std::min(nx - 1, std::max(0, static_cast<int>((p.x - lo.x) / cell)));
      const int j = std::min(ny - 1, std::max(0, static_cast<int>((p.y - lo.y) / cell)));
      const int k = std::min(nz - 1, std::max(0, static_cast<int>((p.z - lo.z) / cell)));
      return (static_cast<std::size_t>(k) * ny + j) * nx + i;
    };
    for (std::size_t i = 0; i < P.size(); ++i)
      if (!use || (*use)[i]) ++cnt[key(P[i]) + 1];
    for (std::size_t q = 1; q < cnt.size(); ++q) cnt[q] += cnt[q - 1];
    start = cnt;
    items.assign(static_cast<std::size_t>(cnt.back()), 0);
    std::vector<int> fill(cnt.begin(), cnt.end() - 1);
    for (std::size_t i = 0; i < P.size(); ++i)
      if (!use || (*use)[i]) items[static_cast<std::size_t>(fill[key(P[i])]++)] = static_cast<int>(i);
  }
  template <class Fn>
  void visit(const Vec3& p, double r, Fn fn) const {
    const int i0 = std::max(0, static_cast<int>(std::floor((p.x - r - lo.x) / cell)));
    const int i1 = std::min(nx - 1, static_cast<int>(std::floor((p.x + r - lo.x) / cell)));
    const int j0 = std::max(0, static_cast<int>(std::floor((p.y - r - lo.y) / cell)));
    const int j1 = std::min(ny - 1, static_cast<int>(std::floor((p.y + r - lo.y) / cell)));
    const int k0 = std::max(0, static_cast<int>(std::floor((p.z - r - lo.z) / cell)));
    const int k1 = std::min(nz - 1, static_cast<int>(std::floor((p.z + r - lo.z) / cell)));
    for (int k = k0; k <= k1; ++k)
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
          const std::size_t c = (static_cast<std::size_t>(k) * ny + j) * nx + i;
          for (int q = start[c]; q < start[c + 1]; ++q) fn(items[static_cast<std::size_t>(q)]);
        }
  }
};

struct KnifeStats {
  std::size_t vertices = 0, free_vertices = 0;
  double move_median = 0.0, move_p90 = 0.0, move_max = 0.0;
  double volume_before = 0.0, volume_after = 0.0, restore_mm = 0.0;
};

double grow_signed_volume(const std::vector<Vec3>& V, const std::vector<std::array<int, 3>>& F) {
  double v = 0.0;
  for (const auto& t : F) {
    const Vec3& a = V[static_cast<std::size_t>(t[0])];
    const Vec3& b = V[static_cast<std::size_t>(t[1])];
    const Vec3& c = V[static_cast<std::size_t>(t[2])];
    v += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x);
  }
  return v / 6.0;
}

// Area-weighted vertex normals (unit) and vertex areas (a third of each adjacent triangle).
void grow_normals(const std::vector<Vec3>& V, const std::vector<std::array<int, 3>>& F,
                  std::vector<Vec3>& N, std::vector<double>& A) {
  N.assign(V.size(), Vec3{0, 0, 0});
  A.assign(V.size(), 0.0);
  for (const auto& t : F) {
    const Vec3& a = V[static_cast<std::size_t>(t[0])];
    const Vec3& b = V[static_cast<std::size_t>(t[1])];
    const Vec3& c = V[static_cast<std::size_t>(t[2])];
    const Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z}, e2{c.x - a.x, c.y - a.y, c.z - a.z};
    const Vec3 fn{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
    const double ar = 0.5 * std::sqrt(fn.x * fn.x + fn.y * fn.y + fn.z * fn.z);
    for (int q = 0; q < 3; ++q) {
      Vec3& n = N[static_cast<std::size_t>(t[static_cast<std::size_t>(q)])];
      n.x += fn.x; n.y += fn.y; n.z += fn.z;
      A[static_cast<std::size_t>(t[static_cast<std::size_t>(q)])] += ar / 3.0;
    }
  }
  for (Vec3& n : N) {
    const double l = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    if (l > 1e-12) n = Vec3{n.x / l, n.y / l, n.z / l};
  }
}

// Solve the 6x6 M c = r (Gaussian elimination, partial pivoting); false when singular.
bool grow_solve6(double M[6][6], double r[6], double c[6]) {
  for (int col = 0; col < 6; ++col) {
    int piv = col;
    for (int row = col + 1; row < 6; ++row)
      if (std::fabs(M[row][col]) > std::fabs(M[piv][col])) piv = row;
    if (std::fabs(M[piv][col]) < 1e-300) return false;
    if (piv != col) {
      for (int q = 0; q < 6; ++q) std::swap(M[col][q], M[piv][q]);
      std::swap(r[col], r[piv]);
    }
    for (int row = col + 1; row < 6; ++row) {
      const double f = M[row][col] / M[col][col];
      for (int q = col; q < 6; ++q) M[row][q] -= f * M[col][q];
      r[row] -= f * r[col];
    }
  }
  for (int row = 5; row >= 0; --row) {
    double x = r[row];
    for (int q = row + 1; q < 6; ++q) x -= M[row][q] * c[q];
    c[row] = x / M[row][row];
  }
  return true;
}

KnifeStats grow_knife(TriangleMesh& mesh, const std::vector<char>& free, double s, int passes) {
  const double R = 10.0 * s, SIG = 5.0 * s, SLAB = 4.0 * s, CAP = 1.5 * s, GRAIN = 2.5 * s, BELT = 3.0 * s;
  const double cosc = std::cos(35.0 * 3.14159265358979323846 / 180.0);
  std::vector<Vec3>& V = mesh.vertices;
  const auto& F = mesh.triangles;
  KnifeStats st;
  st.vertices = V.size();
  // The taper: 0 at a pinned vertex, 1 at BELT mm from the nearest one.
  std::vector<char> pinned(V.size(), 0);
  for (std::size_t i = 0; i < V.size(); ++i) pinned[i] = free[i] ? 0 : 1;
  GrowHash ph;
  ph.build(V, &pinned, BELT);
  std::vector<double> w(V.size(), 0.0);
  for (std::size_t i = 0; i < V.size(); ++i) {
    if (!free[i]) continue;
    double best = BELT * BELT;
    ph.visit(V[i], BELT, [&](int j) { best = std::min(best, grow_d2(V[i], V[static_cast<std::size_t>(j)])); });
    w[i] = std::min(1.0, std::sqrt(best) / BELT);
    ++st.free_vertices;
  }
  st.volume_before = grow_signed_volume(V, F);
  const std::vector<Vec3> V0 = V;
  std::vector<Vec3> N;
  std::vector<double> A;
  for (int pass = 0; pass < passes; ++pass) {
    grow_normals(V, F, N, A);
    double mean_area = 0.0;
    for (double a : A) mean_area += a;
    mean_area /= std::max<std::size_t>(1, A.size());
    // As many neighbours as cover the patch (the recipe's K = 160 at 1.2 mm cloud spacing).
    const std::size_t K = static_cast<std::size_t>(std::min(4000.0, 1.3 * 3.14159265358979 * R * R / std::max(mean_area, 1e-6)));
    GrowHash vh;
    vh.build(V, nullptr, R);
    std::vector<double> disp(V.size(), 0.0);
    std::vector<std::pair<double, int>> cand;
    for (std::size_t i = 0; i < V.size(); ++i) {
      if (!(w[i] > 0.0)) continue;
      const Vec3 n0 = N[i];
      cand.clear();
      vh.visit(V[i], R, [&](int j) {
        const double d2 = grow_d2(V[i], V[static_cast<std::size_t>(j)]);
        if (d2 <= R * R) cand.emplace_back(d2, j);
      });
      if (cand.size() > K) {
        std::nth_element(cand.begin(), cand.begin() + static_cast<long>(K), cand.end());
        cand.resize(K);
      }
      Vec3 a = std::fabs(n0.x) < 0.9 ? Vec3{0.0, n0.z, -n0.y} : Vec3{-n0.z, 0.0, n0.x};  // n0 x e
      const double al = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
      a = Vec3{a.x / al, a.y / al, a.z / al};
      const Vec3 b{n0.y * a.z - n0.z * a.y, n0.z * a.x - n0.x * a.z, n0.x * a.y - n0.y * a.x};
      double M[6][6] = {}, r[6] = {}, sw = 0.0, sx = 0.0, sy = 0.0;
      int okc = 0;
      for (const auto& c : cand) {
        const std::size_t j = static_cast<std::size_t>(c.second);
        const Vec3 Nj = N[j];
        if (Nj.x * n0.x + Nj.y * n0.y + Nj.z * n0.z <= cosc) continue;
        const Vec3 q{V[j].x - V[i].x, V[j].y - V[i].y, V[j].z - V[i].z};
        const double x = q.x * a.x + q.y * a.y + q.z * a.z;
        const double y = q.x * b.x + q.y * b.y + q.z * b.z;
        const double z = q.x * n0.x + q.y * n0.y + q.z * n0.z;
        if (std::fabs(z) >= SLAB) continue;
        const double wt = A[j] * std::exp(-(x * x + y * y) / (2.0 * SIG * SIG));
        const double ph6[6] = {1.0, x, y, x * x, x * y, y * y};
        for (int u = 0; u < 6; ++u) {
          r[u] += wt * ph6[u] * z;
          for (int v2 = 0; v2 < 6; ++v2) M[u][v2] += wt * ph6[u] * ph6[v2];
        }
        sw += wt; sx += wt * x; sy += wt * y;
        ++okc;
      }
      if (okc < 30 || !(sw > 0.0)) continue;
      if (std::hypot(sx / sw, sy / sw) > 0.3 * R) continue;  // the edge of a sheet
      const double tr = M[0][0] + M[1][1] + M[2][2] + M[3][3] + M[4][4] + M[5][5];
      for (int u = 0; u < 6; ++u) M[u][u] += 1e-9 * (tr + 1e-12);
      double coef[6];
      if (!grow_solve6(M, r, coef)) continue;
      disp[i] = std::max(-CAP, std::min(CAP, coef[0]));
    }
    // The grain step: each move averaged over its neighbours within GRAIN on the same side.
    if (GRAIN > 0.0) {
      GrowHash gh;
      gh.build(V, nullptr, GRAIN);
      std::vector<double> avg(V.size(), 0.0);
      std::vector<std::pair<double, int>> nb;
      for (std::size_t i = 0; i < V.size(); ++i) {
        if (!(w[i] > 0.0)) continue;
        nb.clear();
        gh.visit(V[i], GRAIN, [&](int j) {
          const double d2 = grow_d2(V[i], V[static_cast<std::size_t>(j)]);
          if (d2 <= GRAIN * GRAIN) nb.emplace_back(d2, j);
        });
        if (nb.size() > 24) {
          std::nth_element(nb.begin(), nb.begin() + 24, nb.end());
          nb.resize(24);
        }
        double sum = 0.0;
        int cntn = 0;
        for (const auto& c : nb) {
          const std::size_t j = static_cast<std::size_t>(c.second);
          if (N[j].x * N[i].x + N[j].y * N[i].y + N[j].z * N[i].z <= 0.5) continue;
          sum += disp[j];
          ++cntn;
        }
        avg[i] = cntn > 0 ? sum / cntn : 0.0;
      }
      for (std::size_t i = 0; i < V.size(); ++i)
        if (w[i] > 0.0) disp[i] = avg[i];
    }
    for (std::size_t i = 0; i < V.size(); ++i) {
      const double m = w[i] * disp[i];
      V[i] = Vec3{V[i].x + m * N[i].x, V[i].y + m * N[i].y, V[i].z + m * N[i].z};
    }
  }
  // Put the volume back: one even normal offset of the free surface, weighted by w.
  grow_normals(V, F, N, A);
  const double dv = grow_signed_volume(V, F) - st.volume_before;
  double wa = 0.0;
  for (std::size_t i = 0; i < V.size(); ++i) wa += w[i] * A[i];
  // The signed volume's sign says which way the normals face: outward when positive.
  const double sgn = st.volume_before >= 0.0 ? 1.0 : -1.0;
  st.restore_mm = wa > 0.0 ? -sgn * dv / wa : 0.0;
  for (std::size_t i = 0; i < V.size(); ++i) {
    const double m = w[i] * st.restore_mm;
    V[i] = Vec3{V[i].x + m * N[i].x, V[i].y + m * N[i].y, V[i].z + m * N[i].z};
  }
  st.volume_after = grow_signed_volume(V, F);
  std::vector<double> mv;
  for (std::size_t i = 0; i < V.size(); ++i)
    if (w[i] > 0.0) mv.push_back(std::sqrt(grow_d2(V[i], V0[i])));
  if (!mv.empty()) {
    std::sort(mv.begin(), mv.end());
    st.move_median = mv[mv.size() / 2];
    st.move_p90 = mv[static_cast<std::size_t>(0.9 * (mv.size() - 1))];
    st.move_max = mv.back();
  }
  return st;
}

}  // namespace

GrowJobResult grow_job(const JobDescription& job, const std::string& job_dir,
                       const std::string& out_dir, const MaterialLibrary& materials,
                       const GrowOptions& opt) {
  refuse_flexible_job(job, "grow_job");
  if (job.mode != "minimize_plastic") throw JobError("grow: unsupported mode: " + job.mode);
  if (materials.find(job.material) == materials.end())
    throw JobError("material \"" + job.material + "\" is not in the material library");
  const bool model_is_mesh = part_format_for_path(job.model) != PartFormat::Step;
  StepModel model;
  try {
    model = import_part_file_resolved(join_path(job_dir, job.model));
  } catch (const PartError& e) {
    throw JobError(std::string("cannot import model \"") + job.model + "\": " + e.what());
  }
  // THE run's own setup: the kept bodies, keep-outs and keep-clears are the run's.
  JobSetup setup = build_job_setup(job, model, model_is_mesh, materials);
  const SolvedDesignDomain domain = resolve_design_domain(setup.grid, setup.bcs, setup.options);
  const DesignMask mask = design_domain_mask(domain, setup.options);
  const VoxelGrid& g = domain.grid;
  const std::size_t n = g.voxel_count();
  const double h = g.spacing;
  std::vector<char> kept(n, 0), allowed(n, 0), forbid(n, 0);
  for (std::size_t v = 0; v < n; ++v) {
    const bool solid = g.tags[v] != VoxelTag::Empty;
    const MaskValue mv = mask.size() == n ? mask[v] : MaskValue::Active;
    allowed[v] = solid && mv != MaskValue::FrozenVoid;
    forbid[v] = !allowed[v];
    kept[v] = allowed[v] && (mv == MaskValue::FrozenSolid || g.tags[v] == VoxelTag::Load ||
                             g.tags[v] == VoxelTag::Fixture);
  }
  std::vector<GrowIsland> islands = grow_islands(g, kept, opt.points_per_island);
  // THE OUTLINE OF THE EXTRUSION (his ask 12-01: "at the top in the back flat wall ...
  // the branches to make the outline of the extrusion with a few loops going back and
  // forth to the walls"). With --outline-keepout K, a kept body that HUGS keep_outs[K]
  // (a wall the object rests on: 200+ voxels, most of them within one voxel of the box)
  // is no longer drawn as a solid plate. In its place: a thin FRAME along the box edges
  // that wall touches (the object's outline), which is a food source both anchors'
  // trees must reach; the wall's own points stay food sources, so branches cross the
  // wall and close loops with the frame. Its voxels stay space branches may use.
  std::vector<std::pair<Vec3, Vec3>> frame_segs;
  std::vector<char> wall_drawn_out(islands.size(), 0);
  if (opt.outline_keepout >= 0) {
    if (opt.outline_keepout >= static_cast<int>(job.keep_out_boxes.size()))
      throw JobError("grow: --outline-keepout " + std::to_string(opt.outline_keepout) +
                     ": the job has " + std::to_string(job.keep_out_boxes.size()) + " keep_outs boxes");
    const JobBox& bx = job.keep_out_boxes[static_cast<std::size_t>(opt.outline_keepout)];
    auto box_d = [&](const Vec3& p) {  // distance from a point outside to the box (0 inside)
      const double dx = std::max({bx.min.x - p.x, 0.0, p.x - bx.max.x});
      const double dy = std::max({bx.min.y - p.y, 0.0, p.y - bx.max.y});
      const double dz = std::max({bx.min.z - p.z, 0.0, p.z - bx.max.z});
      return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    std::vector<int> walls;
    for (std::size_t t = 0; t < islands.size(); ++t) {
      if (islands[t].anchor || islands[t].voxels.size() < 200) continue;
      std::size_t near = 0;
      for (std::size_t v : islands[t].voxels) near += box_d(grow_center(g, v)) <= 1.0 * h ? 1 : 0;
      if (2 * near >= islands[t].voxels.size()) {
        walls.push_back(static_cast<int>(t));
        wall_drawn_out[t] = 1;
        for (std::size_t v : islands[t].voxels) kept[v] = 0;  // not drawn solid
      }
    }
    // The box's 12 edges; an edge is part of the outline when a wall voxel lies within
    // two voxels of it. Its tube runs just outside the box, along the two faces' bisector.
    const double lo[3] = {bx.min.x, bx.min.y, bx.min.z}, hi[3] = {bx.max.x, bx.max.y, bx.max.z};
    const double rf = std::max(0.25 * h, opt.min_radius_voxels * h) * (opt.thickness > 0.0 ? opt.thickness : 1.0);
    GrowIsland frame;
    for (int ax = 0; ax < 3; ++ax)
      for (int sa = 0; sa < 2; ++sa)
        for (int sb = 0; sb < 2; ++sb) {
          const int a1 = (ax + 1) % 3, a2 = (ax + 2) % 3;
          double P[3], Q[3], off[3] = {0, 0, 0};
          P[ax] = lo[ax]; Q[ax] = hi[ax];
          P[a1] = Q[a1] = sa ? hi[a1] : lo[a1];
          P[a2] = Q[a2] = sb ? hi[a2] : lo[a2];
          off[a1] = sa ? 1.0 : -1.0;
          off[a2] = sb ? 1.0 : -1.0;
          const double ol = std::sqrt(2.0);
          const Vec3 A{P[0] + rf * off[0] / ol, P[1] + rf * off[1] / ol, P[2] + rf * off[2] / ol};
          const Vec3 B{Q[0] + rf * off[0] / ol, Q[1] + rf * off[1] / ol, Q[2] + rf * off[2] / ol};
          bool touches = false;
          for (int q = 0; q <= 10 && !touches; ++q) {
            const double t = q / 10.0;
            // On the box edge itself: the tube's offset grows with the thickness.
            const Vec3 E{P[0] + t * (Q[0] - P[0]), P[1] + t * (Q[1] - P[1]), P[2] + t * (Q[2] - P[2])};
            for (int w : walls) {
              for (std::size_t v : islands[static_cast<std::size_t>(w)].voxels)
                if (grow_d2(grow_center(g, v), E) <= (2.0 * h) * (2.0 * h)) { touches = true; break; }
              if (touches) break;
            }
          }
          if (!touches) continue;
          frame_segs.emplace_back(A, B);
          const double len = std::sqrt(grow_d2(A, B));
          const int np = std::max(1, static_cast<int>(len / std::max(4.0 * h, opt.outline_spacing_mm)));
          for (int q = 0; q <= np; ++q) {
            const double t = static_cast<double>(q) / np;
            frame.points.push_back(Vec3{A.x + t * (B.x - A.x), A.y + t * (B.y - A.y), A.z + t * (B.z - A.z)});
          }
        }
    if (!frame_segs.empty()) {
      double sx = 0, sy = 0, sz = 0;
      for (const Vec3& q : frame.points) { sx += q.x; sy += q.y; sz += q.z; }
      const double m = static_cast<double>(frame.points.size());
      frame.centroid = Vec3{sx / m, sy / m, sz / m};
      islands.push_back(frame);
      wall_drawn_out.push_back(1);
    }
    std::fprintf(stderr, "[grow] outline of keep_outs[%d]: %zu wall bodies drawn as outline, %zu frame edges, %zu frame food points\n",
                 opt.outline_keepout, walls.size(), frame_segs.size(), frame.points.size());
  }
  const int ni = static_cast<int>(islands.size());
  GrowJobResult res;
  {
    std::size_t kv = 0;
    for (char c : kept) kv += c ? 1 : 0;
    res.kept_volume_mm3 = static_cast<double>(kv) * h * h * h;
  }
  int n_anchor = 0, n_load = 0, largest = 0;
  for (int t = 0; t < ni; ++t) {
    n_anchor += islands[t].anchor ? 1 : 0;
    n_load += islands[t].load ? 1 : 0;
    if (islands[t].voxels.size() > islands[largest].voxels.size()) largest = t;
  }
  std::fprintf(stderr,
               "[grow] grid %dx%dx%d at %.3f mm; %d kept islands (%d with anchors, %d with "
               "loads), kept volume %.0f mm^3; %zu voxels may hold material\n",
               g.nx, g.ny, g.nz, h, ni, n_anchor, n_load, res.kept_volume_mm3,
               static_cast<std::size_t>(std::count(allowed.begin(), allowed.end(), 1)));
  for (int t = 0; t < ni; ++t)
    std::fprintf(stderr, "[grow] island %d: %s%s, %zu voxels, centre (%.1f %.1f %.1f) mm\n", t,
                 islands[t].anchor ? "anchor" : "kept", islands[t].load ? " + load" : "",
                 islands[t].voxels.size(), islands[t].centroid.x, islands[t].centroid.y,
                 islands[t].centroid.z);
  if (ni < 2)
    throw JobError("grow: the job keeps fewer than two separate bodies, so there is nothing to connect");
  std::vector<char> is_root(static_cast<std::size_t>(ni), 0);
  for (int t = 0; t < ni; ++t) is_root[static_cast<std::size_t>(t)] = islands[t].anchor ? 1 : 0;
  if (n_anchor == 0) is_root[static_cast<std::size_t>(largest)] = 1;
  // ANCHORS, NOT ANCHOR ISLANDS: anchor islands within `anchor_group_mm` of each other
  // (one flange's bolt bosses) are ONE anchor; every anchor starts its own tree, and
  // each load point is reached once from each anchor. group[t] = the anchor's id (its
  // lowest island index); gcent[id] = its centre.
  std::vector<int> group(static_cast<std::size_t>(ni), -1);
  for (int t = 0; t < ni; ++t)
    if (is_root[static_cast<std::size_t>(t)]) group[static_cast<std::size_t>(t)] = t;
  for (bool changed = true; changed;) {
    changed = false;
    for (int a = 0; a < ni; ++a)
      for (int b = 0; b < ni; ++b) {
        if (a == b || group[static_cast<std::size_t>(a)] < 0 || group[static_cast<std::size_t>(b)] < 0) continue;
        if (group[static_cast<std::size_t>(a)] == group[static_cast<std::size_t>(b)]) continue;
        if (grow_d2(islands[a].centroid, islands[b].centroid) > opt.anchor_group_mm * opt.anchor_group_mm) continue;
        const int lo2 = std::min(group[static_cast<std::size_t>(a)], group[static_cast<std::size_t>(b)]);
        const int hi2 = std::max(group[static_cast<std::size_t>(a)], group[static_cast<std::size_t>(b)]);
        for (int& gg : group) if (gg == hi2) gg = lo2;
        changed = true;
      }
  }
  std::vector<Vec3> gcent(static_cast<std::size_t>(ni), Vec3{0, 0, 0});
  {
    std::vector<double> gw(static_cast<std::size_t>(ni), 0.0);
    for (int t = 0; t < ni; ++t) {
      const int gid = group[static_cast<std::size_t>(t)];
      if (gid < 0) continue;
      const double w = static_cast<double>(islands[t].voxels.size());
      gcent[static_cast<std::size_t>(gid)].x += w * islands[t].centroid.x;
      gcent[static_cast<std::size_t>(gid)].y += w * islands[t].centroid.y;
      gcent[static_cast<std::size_t>(gid)].z += w * islands[t].centroid.z;
      gw[static_cast<std::size_t>(gid)] += w;
    }
    for (int t = 0; t < ni; ++t)
      if (gw[static_cast<std::size_t>(t)] > 0.0) {
        gcent[static_cast<std::size_t>(t)].x /= gw[static_cast<std::size_t>(t)];
        gcent[static_cast<std::size_t>(t)].y /= gw[static_cast<std::size_t>(t)];
        gcent[static_cast<std::size_t>(t)].z /= gw[static_cast<std::size_t>(t)];
      }
  }
  // Each anchor's tree STARTS at its island nearest the loads; its other islands (the
  // flange's other bolt bosses) are targets that tree must reach, so none is left alone.
  Vec3 load_c{0, 0, 0};
  {
    int nl = 0;
    for (int t = 0; t < ni; ++t)
      if (!is_root[static_cast<std::size_t>(t)]) {
        load_c.x += islands[t].centroid.x; load_c.y += islands[t].centroid.y; load_c.z += islands[t].centroid.z;
        ++nl;
      }
    if (nl > 0) load_c = Vec3{load_c.x / nl, load_c.y / nl, load_c.z / nl};
  }
  std::vector<char> is_start(static_cast<std::size_t>(ni), 0);
  for (int t = 0; t < ni; ++t) {
    if (group[static_cast<std::size_t>(t)] != t) continue;
    int best = t;
    for (int u = 0; u < ni; ++u)
      if (group[static_cast<std::size_t>(u)] == t &&
          grow_d2(islands[u].centroid, load_c) < grow_d2(islands[best].centroid, load_c))
        best = u;
    is_start[static_cast<std::size_t>(best)] = 1;
  }
  {
    int ng = 0;
    for (int t = 0; t < ni; ++t)
      if (group[static_cast<std::size_t>(t)] == t) {
        ++ng;
        std::fprintf(stderr, "[grow] anchor %d: islands", ng);
        for (int u = 0; u < ni; ++u)
          if (group[static_cast<std::size_t>(u)] == t)
            std::fprintf(stderr, " %d%s", u, is_start[static_cast<std::size_t>(u)] ? " (start)" : "");
        std::fprintf(stderr, ", centre (%.1f %.1f %.1f) mm\n", gcent[static_cast<std::size_t>(t)].x,
                     gcent[static_cast<std::size_t>(t)].y, gcent[static_cast<std::size_t>(t)].z);
      }
  }
  auto allowed_at = [&](const Vec3& p) {
    const long long v = grow_voxel_at(g, p);
    return v >= 0 && allowed[static_cast<std::size_t>(v)];
  };

  // The fine raster the surface is made from: a third of a solve voxel.
  VoxelGrid fg;
  fg.nx = g.nx * 3; fg.ny = g.ny * 3; fg.nz = g.nz * 3;
  fg.spacing = h / 3.0;
  fg.origin = g.origin;
  fg.tags.assign(static_cast<std::size_t>(fg.nx) * fg.ny * fg.nz, VoxelTag::Interior);
  const double hf = fg.spacing;
  const std::vector<double> kept_sd = voxel_signed_distance_mm(g, kept);
  const std::vector<double> forbid_sd = voxel_signed_distance_mm(g, forbid);
  std::vector<double> kept_f(fg.voxel_count()), forbid_f(fg.voxel_count());
  for (int k = 0; k < fg.nz; ++k)
    for (int j = 0; j < fg.ny; ++j)
      for (int i = 0; i < fg.nx; ++i) {
        const std::size_t v = fg.index(i, j, k);
        const Vec3 c = fg.voxel_center(i, j, k);
        kept_f[v] = voxel_field_sample(g, kept_sd, c);
        forbid_f[v] = voxel_field_sample(g, forbid_sd, c);
      }
  const double kb = std::max(0.2, opt.blend_mm);
  const double rmin = std::max(0.25 * h, opt.min_radius_voxels * h);

  std::error_code mk;
  std::filesystem::create_directories(out_dir, mk);
  std::string json = "{\n  \"islands\": " + std::to_string(ni) + ", \"anchor_islands\": " +
                     std::to_string(n_anchor) + ", \"load_islands\": " + std::to_string(n_load) +
                     ",\n  \"kept_volume_mm3\": " + std::to_string(res.kept_volume_mm3) +
                     ", \"target_volume_mm3\": " + std::to_string(opt.match_volume_mm3) +
                     ",\n  \"samples\": [\n";
  for (int s = 0; s < opt.seeds; ++s) {
    const int seed = opt.first_seed + s;
    std::mt19937 rng(static_cast<std::uint32_t>(seed) * 2654435761u + 12345u);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<GrowNode> nodes;
    // LINKS: every target island must be reached by a branch grown from each of its
    // `links` nearest anchor islands (0 = from every anchor island) -- a slime mould
    // reaching every food source from every start. Branches merge where paths meet.
    std::vector<int> roots;  // one per ANCHOR (its group id)
    for (int t = 0; t < ni; ++t)
      if (group[static_cast<std::size_t>(t)] == t) roots.push_back(t);
    const int nr = static_cast<int>(roots.size());
    const auto L = [&](int t, int r) { return static_cast<std::size_t>(t) * static_cast<std::size_t>(ni) + static_cast<std::size_t>(r); };
    std::vector<char> need(static_cast<std::size_t>(ni) * static_cast<std::size_t>(ni), 0);  // island level
    int n_targets = 0;
    for (int t = 0; t < ni; ++t) {
      if (is_start[static_cast<std::size_t>(t)]) continue;
      ++n_targets;
      if (is_root[static_cast<std::size_t>(t)]) {  // a flange's other boss: its own anchor's tree
        need[L(t, group[static_cast<std::size_t>(t)])] = 1;
        continue;
      }
      std::vector<std::pair<double, int>> byd;
      for (int r : roots) byd.push_back({grow_d2(islands[t].centroid, gcent[static_cast<std::size_t>(r)]), r});
      std::sort(byd.begin(), byd.end());
      const int k = opt.links > 0 ? std::min(opt.links, nr) : nr;
      for (int q = 0; q < k; ++q) need[L(t, byd[static_cast<std::size_t>(q)].second)] = 1;
    }
    // Every POINT of a target island (its spread of 12) is its own food source: each
    // needs a branch from each anchor its island needs, so the branches spread over
    // the face like veins instead of meeting it at one spot.
    std::vector<char> plinked;  // [attractor * ni + anchor], target attractors only
    std::vector<char> joined_by(static_cast<std::size_t>(ni) * static_cast<std::size_t>(ni), 0);
    int left = 0, n_links = 0;
    for (int t = 0; t < ni; ++t)  // each anchor's starting island starts its tree
      if (is_start[static_cast<std::size_t>(t)])
        for (const Vec3& q : islands[t].points) {
          GrowNode nd;
          nd.p = q; nd.island = t; nd.origin = group[static_cast<std::size_t>(t)];
          nodes.push_back(nd);
        }
    std::vector<GrowAttractor> att;
    for (int t = 0; t < ni; ++t)
      if (!is_start[static_cast<std::size_t>(t)])
        for (const Vec3& q : islands[t].points) {
          GrowAttractor A;
          A.p = q; A.island = t;
          att.push_back(A);
          for (int r : roots) left += need[L(t, r)] ? 1 : 0;
        }
    n_links = left;
    const std::size_t n_target_att = att.size();
    plinked.assign(n_target_att * static_cast<std::size_t>(ni), 0);
    const auto P = [&](std::size_t a, int r) { return a * static_cast<std::size_t>(ni) + static_cast<std::size_t>(r); };
    // Corridor points: around the line from each target island to each anchor it needs.
    int n_island_links = 0;
    for (char c : need) n_island_links += c ? 1 : 0;
    const int per = std::max(1, opt.attractors / std::max(1, n_island_links));
    for (int t = 0; t < ni; ++t)
      for (int r : roots) {
        if (!need[L(t, r)]) continue;
        const Vec3 a = islands[t].centroid, b = gcent[static_cast<std::size_t>(r)];
        for (int c = 0; c < per; ++c)
          for (int tries = 0; tries < 20; ++tries) {
            const double u = U(rng);
            Vec3 off{0, 0, 0};
            do {
              off = Vec3{2 * U(rng) - 1, 2 * U(rng) - 1, 2 * U(rng) - 1};
            } while (off.x * off.x + off.y * off.y + off.z * off.z > 1.0);
            const Vec3 p{a.x + u * (b.x - a.x) + opt.corridor_mm * off.x,
                         a.y + u * (b.y - a.y) + opt.corridor_mm * off.y,
                         a.z + u * (b.z - a.z) + opt.corridor_mm * off.z};
            if (allowed_at(p)) {
              GrowAttractor A;
              A.p = p; A.island = -1; A.origin = r;
              att.push_back(A);
              break;
            }
          }
      }
    const double step = h;
    const double kill2 = (2.0 * h) * (2.0 * h);
    const double infl2 = (2.0 * opt.corridor_mm) * (2.0 * opt.corridor_mm);
    // A node may serve an attractor when it grew from the right anchor: a corridor
    // point its own anchor; a target island any anchor it still needs a link from.
    auto eligible = [&](std::size_t ai, const GrowNode& nd) {
      const GrowAttractor& A = att[ai];
      if (nd.origin < 0) return false;
      if (A.island < 0) return nd.origin == A.origin;
      return need[L(A.island, nd.origin)] && !plinked[P(ai, nd.origin)];
    };
    auto refresh_corridor = [&](std::size_t from) {
      for (std::size_t ai = 0; ai < att.size(); ++ai) {
        GrowAttractor& A = att[ai];
        if (!A.alive || A.island >= 0) continue;
        for (std::size_t m = from; m < nodes.size(); ++m) {
          if (!eligible(ai, nodes[m])) continue;
          const double d2 = grow_d2(A.p, nodes[m].p);
          if (d2 < A.best_d2) { A.best_d2 = d2; A.best = static_cast<int>(m); }
        }
      }
    };
    auto refresh_targets = [&]() {  // eligibility changes as links are made: recomputed
      for (std::size_t ai = 0; ai < n_target_att; ++ai) {
        GrowAttractor& A = att[ai];
        if (!A.alive) continue;
        A.best = -1;
        A.best_d2 = std::numeric_limits<double>::infinity();
        for (std::size_t m = 0; m < nodes.size(); ++m) {
          if (!eligible(ai, nodes[m])) continue;
          const double d2 = grow_d2(A.p, nodes[m].p);
          if (d2 < A.best_d2) { A.best_d2 = d2; A.best = static_cast<int>(m); }
        }
      }
    };
    refresh_corridor(0);
    std::unordered_set<long long> occupied;  // half-voxel cells already holding a grown node
    auto cell_key = [&](const Vec3& p) {
      const long long i = static_cast<long long>(std::floor((p.x - g.origin.x) / (0.5 * h)));
      const long long j = static_cast<long long>(std::floor((p.y - g.origin.y) / (0.5 * h)));
      const long long k = static_cast<long long>(std::floor((p.z - g.origin.z) / (0.5 * h)));
      return ((k * 1000003LL + j) * 1000003LL + i) * 64LL;  // per origin below
    };
    for (const GrowNode& nd : nodes) occupied.insert(cell_key(nd.p) + nd.origin);
    int steps = 0;
    for (; steps < opt.max_steps && left > 0; ++steps) {
      refresh_targets();
      std::vector<Vec3> dir(nodes.size(), Vec3{0, 0, 0});
      std::vector<char> pulled(nodes.size(), 0);
      for (const GrowAttractor& A : att) {
        if (!A.alive || A.best < 0) continue;
        if (A.island < 0 && A.best_d2 > infl2) continue;  // a corridor point out of reach
        const Vec3& q = nodes[static_cast<std::size_t>(A.best)].p;
        const double d = std::sqrt(std::max(A.best_d2, 1e-12));
        const double w = A.island >= 0 ? 3.0 : 1.0;  // a target pulls harder than one corridor point
        Vec3& D = dir[static_cast<std::size_t>(A.best)];
        D.x += w * (A.p.x - q.x) / d;
        D.y += w * (A.p.y - q.y) / d;
        D.z += w * (A.p.z - q.z) / d;
        pulled[static_cast<std::size_t>(A.best)] = 1;
      }
      const std::size_t before = nodes.size();
      for (std::size_t m = 0; m < before; ++m) {
        if (!pulled[m]) continue;
        Vec3 d = dir[m];
        const double len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (len < 1e-9) continue;
        d = Vec3{d.x / len, d.y / len, d.z / len};
        bool placed = false;
        for (int tries = 0; tries < 6 && !placed; ++tries) {
          const double jit = tries == 0 ? 0.15 : 0.6;  // a little wander; more when blocked
          Vec3 e{d.x + jit * (2 * U(rng) - 1), d.y + jit * (2 * U(rng) - 1), d.z + jit * (2 * U(rng) - 1)};
          const double el = std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z);
          e = Vec3{e.x / el, e.y / el, e.z / el};
          const Vec3 p{nodes[m].p.x + step * e.x, nodes[m].p.y + step * e.y, nodes[m].p.z + step * e.z};
          if (!allowed_at(p)) continue;
          const long long key = cell_key(p) + nodes[m].origin;
          if (occupied.count(key)) continue;
          occupied.insert(key);
          GrowNode nd;
          nd.p = p; nd.parent = static_cast<int>(m); nd.origin = nodes[m].origin;
          nodes.push_back(nd);
          placed = true;
        }
      }
      if (nodes.size() == before) break;  // stuck: nothing could grow
      refresh_corridor(before);
      refresh_targets();
      for (std::size_t ai = 0; ai < att.size(); ++ai) {
        GrowAttractor& A = att[ai];
        if (!A.alive || A.best < 0 || A.best_d2 > kill2) continue;
        if (A.island < 0) { A.alive = false; continue; }  // a corridor point is used up
        const int t = A.island;
        const int o = nodes[static_cast<std::size_t>(A.best)].origin;
        if (!need[L(t, o)] || plinked[P(ai, o)]) continue;
        plinked[P(ai, o)] = 1;  // anchor o now reaches this point of island t
        --left;
        nodes[static_cast<std::size_t>(A.best)].hit = true;
        const int hitter = A.best;
        const std::size_t at = nodes.size();
        if (!joined_by[L(t, o)]) {  // the island joins anchor o's branches, once
          joined_by[L(t, o)] = 1;
          for (const Vec3& q : islands[t].points) {
            GrowNode nd;
            nd.p = q; nd.parent = hitter; nd.island = t; nd.origin = o;
            nodes.push_back(nd);
            occupied.insert(cell_key(q) + o);
          }
        }
        bool done = true;
        for (int r : roots)
          if (need[L(t, r)] && !plinked[P(ai, r)]) done = false;
        if (done) A.alive = false;
        if (nodes.size() > at) refresh_corridor(at);
        refresh_targets();
      }
    }
    std::vector<char> joined(static_cast<std::size_t>(ni), 0);
    for (int t = 0; t < ni; ++t) {
      if (is_start[static_cast<std::size_t>(t)]) { joined[static_cast<std::size_t>(t)] = 1; continue; }
      for (int r : roots)
        if (joined_by[L(t, r)]) joined[static_cast<std::size_t>(t)] = 1;
    }
    std::fprintf(stderr, "[grow] seed %d: %d of %d links made (each point of each load island from %s anchor island)\n",
                 seed, n_links - left, n_links, opt.links > 0 ? "its nearest" : "every");
    // Trim: keep only the nodes on a path from an anchor to a reached island.
    std::vector<char> useful(nodes.size(), 0);
    for (std::size_t m = 0; m < nodes.size(); ++m) {
      if (!nodes[m].hit) continue;
      for (int c = static_cast<int>(m); c >= 0 && !useful[static_cast<std::size_t>(c)];
           c = nodes[static_cast<std::size_t>(c)].parent)
        useful[static_cast<std::size_t>(c)] = 1;
    }
    // Pipe rule: a branch's r^e is the sum of its children's.
    std::vector<double> rp(nodes.size(), 0.0);
    std::vector<double> acc(nodes.size(), 0.0);
    const double e = std::max(1.5, opt.pipe_exponent);
    for (std::size_t m = nodes.size(); m-- > 0;) {
      if (!useful[m]) continue;
      rp[m] = (opt.taper && acc[m] > 0.0) ? std::pow(acc[m], 1.0 / e) : 1.0;  // no taper: all at the floor
      const int pa = nodes[m].parent;
      if (pa >= 0) acc[static_cast<std::size_t>(pa)] += std::pow(rp[m], e);
    }
    std::size_t kept_nodes = 0;
    for (char c : useful) kept_nodes += c ? 1 : 0;
    // LOOPS (his ask 12-01, "Are you allowing loops? I think you should"): where two
    // kept branch points come within `loop_join_mm` of each other but are far apart
    // along the branches (another anchor's tree, or `loop_min_steps` or more steps
    // round on the same tree), a short bridge joins them, as slime-mould veins fuse.
    // Bridges run through allowed space only and are kept apart from each other.
    std::vector<std::pair<int, int>> bridges;
    if (opt.loops) {
      std::vector<int> depth(nodes.size(), 0);
      for (std::size_t m = 0; m < nodes.size(); ++m)
        depth[m] = nodes[m].parent >= 0 ? depth[static_cast<std::size_t>(nodes[m].parent)] + 1 : 0;
      auto steps_apart = [&](int a, int b) {  // along the tree; huge across trees
        if (nodes[static_cast<std::size_t>(a)].origin != nodes[static_cast<std::size_t>(b)].origin) return 1 << 20;
        int x = a, y = b, n = 0;
        while (x != y && x >= 0 && y >= 0) {
          if (depth[static_cast<std::size_t>(x)] >= depth[static_cast<std::size_t>(y)]) x = nodes[static_cast<std::size_t>(x)].parent;
          else y = nodes[static_cast<std::size_t>(y)].parent;
          ++n;
        }
        return x == y ? n : (1 << 20);
      };
      const double join = opt.loop_join_mm > 0.0 ? opt.loop_join_mm : 3.0 * h;
      std::vector<std::tuple<double, int, int>> cand;
      for (std::size_t a = 0; a < nodes.size(); ++a) {
        if (!useful[a] || nodes[a].island >= 0) continue;
        for (std::size_t b = a + 1; b < nodes.size(); ++b) {
          if (!useful[b] || nodes[b].island >= 0) continue;
          const double d2 = grow_d2(nodes[a].p, nodes[b].p);
          if (d2 > join * join || d2 < (0.75 * h) * (0.75 * h)) continue;
          if (steps_apart(static_cast<int>(a), static_cast<int>(b)) < opt.loop_min_steps) continue;
          cand.emplace_back(d2, static_cast<int>(a), static_cast<int>(b));
        }
      }
      std::sort(cand.begin(), cand.end());
      const double space2 = (4.0 * h) * (4.0 * h);
      for (const auto& c : cand) {
        const Vec3 A = nodes[static_cast<std::size_t>(std::get<1>(c))].p, B = nodes[static_cast<std::size_t>(std::get<2>(c))].p;
        bool ok = true;
        for (int q = 1; q < 8 && ok; ++q) {
          const double t = q / 8.0;
          ok = allowed_at(Vec3{A.x + t * (B.x - A.x), A.y + t * (B.y - A.y), A.z + t * (B.z - A.z)});
        }
        for (const auto& br : bridges) {
          if (!ok) break;
          const Vec3 P = nodes[static_cast<std::size_t>(br.first)].p, Q = nodes[static_cast<std::size_t>(br.second)].p;
          if (grow_d2(A, P) < space2 || grow_d2(A, Q) < space2 || grow_d2(B, P) < space2 || grow_d2(B, Q) < space2) ok = false;
        }
        if (ok) bridges.emplace_back(std::get<1>(c), std::get<2>(c));
      }
    }
    // The chosen thickness scales every radius, the floor included (no volume matching).
    const double tk = opt.match_volume_mm3 > 0.0 ? 1.0 : (opt.thickness > 0.0 ? opt.thickness : 1.0);
    // The part as a field on the fine raster, for a radius scale `sc`.
    std::vector<double> field(fg.voxel_count());
    auto raster = [&](double sc) {
      std::vector<double> S(fg.voxel_count(), 0.0);
      const std::size_t nseg = nodes.size() + bridges.size() + frame_segs.size();
      for (std::size_t m2 = 0; m2 < nseg; ++m2) {
        Vec3 A, B;
        double ra, rb;
        if (m2 < nodes.size()) {
          const std::size_t m = m2;
          const int pa = nodes[m].parent;
          if (!useful[m] || pa < 0 || !useful[static_cast<std::size_t>(pa)]) continue;
          const std::size_t pa_u = static_cast<std::size_t>(pa);
          A = nodes[pa_u].p; B = nodes[m].p;
          ra = tk * std::max(rmin, sc * rp[pa_u]);
          rb = tk * std::max(rmin, sc * rp[m]);
        } else if (m2 < nodes.size() + bridges.size()) {  // a loop's bridge
          const auto& br = bridges[m2 - nodes.size()];
          A = nodes[static_cast<std::size_t>(br.first)].p; B = nodes[static_cast<std::size_t>(br.second)].p;
          ra = tk * std::max(rmin, sc * rp[static_cast<std::size_t>(br.first)]);
          rb = tk * std::max(rmin, sc * rp[static_cast<std::size_t>(br.second)]);
        } else {  // the extrusion's outline frame, at the floor
          const auto& fs = frame_segs[m2 - nodes.size() - bridges.size()];
          A = fs.first; B = fs.second;
          ra = rb = tk * rmin;
        }
        const double reach = std::max(ra, rb) + 6.0 * kb;
        const int i0 = std::max(0, static_cast<int>(std::floor((std::min(A.x, B.x) - reach - fg.origin.x) / hf)));
        const int i1 = std::min(fg.nx - 1, static_cast<int>(std::floor((std::max(A.x, B.x) + reach - fg.origin.x) / hf)));
        const int j0 = std::max(0, static_cast<int>(std::floor((std::min(A.y, B.y) - reach - fg.origin.y) / hf)));
        const int j1 = std::min(fg.ny - 1, static_cast<int>(std::floor((std::max(A.y, B.y) + reach - fg.origin.y) / hf)));
        const int k0 = std::max(0, static_cast<int>(std::floor((std::min(A.z, B.z) - reach - fg.origin.z) / hf)));
        const int k1 = std::min(fg.nz - 1, static_cast<int>(std::floor((std::max(A.z, B.z) + reach - fg.origin.z) / hf)));
        const Vec3 ab{B.x - A.x, B.y - A.y, B.z - A.z};
        const double ab2 = std::max(ab.x * ab.x + ab.y * ab.y + ab.z * ab.z, 1e-12);
        for (int k = k0; k <= k1; ++k)
          for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
              const Vec3 p = fg.voxel_center(i, j, k);
              double t = ((p.x - A.x) * ab.x + (p.y - A.y) * ab.y + (p.z - A.z) * ab.z) / ab2;
              t = std::max(0.0, std::min(1.0, t));
              const Vec3 c{A.x + t * ab.x, A.y + t * ab.y, A.z + t * ab.z};
              const double d = std::sqrt(grow_d2(p, c)) - (ra + t * (rb - ra));
              if (d > 6.0 * kb) continue;
              S[fg.index(i, j, k)] += std::exp(-d / kb);
            }
      }
      double vol = 0.0;
      for (std::size_t v = 0; v < field.size(); ++v) {
        const double tube = S[v] > 0.0 ? -kb * std::log(S[v]) : 1e9;
        double f = grow_smin(tube, kept_f[v], kb);
        f = std::max(f, -forbid_f[v]);
        field[v] = f;
        if (f < 0.0) vol += hf * hf * hf;
      }
      return vol;
    };
    double sc = 1.0;  // the radius scale volume matching chooses (1 without it)
    if (opt.match_volume_mm3 > 0.0) {
      double lo = 0.0, hi = 1.0;
      if (raster(0.0) < opt.match_volume_mm3) {
        while (raster(hi) < opt.match_volume_mm3 && hi < 1e4) hi *= 2.0;
        for (int it = 0; it < 18; ++it) {
          const double mid = 0.5 * (lo + hi);
          if (raster(mid) < opt.match_volume_mm3) lo = mid; else hi = mid;
        }
        sc = 0.5 * (lo + hi);
      } else {
        sc = 0.0;  // the radius floor alone already holds the volume
      }
    }
    raster(sc);
    const Vec3 lo{g.origin.x, g.origin.y, g.origin.z};
    const Vec3 hi{g.origin.x + g.nx * h, g.origin.y + g.ny * h, g.origin.z + g.nz * h};
    LevelSurfaceStats st;
    TriangleMesh mesh = mesh_level_surface(
        [&](const Vec3& p) { return voxel_field_sample(fg, field, p); }, lo, hi, hf, hf / 10.0, &st);
    if (opt.knife_passes > 0 && !mesh.empty()) {
      // Pins (the recipe): vertices within 2 voxels of anything that is not free design
      // space (kept bodies and drawn faces, keep-outs, keep-clears, outside the box, the
      // grid's edges and so the build plate) do not move.
      // A kept wall drawn as an outline (--outline-keepout) is design space now: its
      // voxels are free unless they are a load or anchor face.
      std::vector<char> freevox(n, 0);
      for (std::size_t v = 0; v < n; ++v)
        freevox[v] = allowed[v] && !kept[v] && g.tags[v] != VoxelTag::Load &&
                     g.tags[v] != VoxelTag::Fixture;
      for (int it = 0; it < 2; ++it) {  // erode the free space by 2 voxels (6-neighbours)
        std::vector<char> nf = freevox;
        for (int k = 0; k < g.nz; ++k)
          for (int j = 0; j < g.ny; ++j)
            for (int i = 0; i < g.nx; ++i) {
              const std::size_t v = g.index(i, j, k);
              if (!freevox[v]) continue;
              const int nb6[6][3] = {{i - 1, j, k}, {i + 1, j, k}, {i, j - 1, k}, {i, j + 1, k}, {i, j, k - 1}, {i, j, k + 1}};
              for (const auto& q : nb6)
                if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[0] >= g.nx || q[1] >= g.ny || q[2] >= g.nz ||
                    !freevox[g.index(q[0], q[1], q[2])]) {
                  nf[v] = 0;
                  break;
                }
            }
        freevox.swap(nf);
      }
      std::vector<char> vfree(mesh.vertices.size(), 0);
      for (std::size_t q = 0; q < mesh.vertices.size(); ++q) {
        const long long v = grow_voxel_at(g, mesh.vertices[q]);
        vfree[q] = v >= 0 && freevox[static_cast<std::size_t>(v)];
      }
      // Sizes: the v4 settings, scaled to the thinnest branch (radius / 4 mm, at most 1).
      const double ks = opt.knife_scale > 0.0 ? opt.knife_scale : std::min(1.0, tk * rmin / 4.0);
      const KnifeStats ksst = grow_knife(mesh, vfree, ks, opt.knife_passes);
      std::fprintf(stderr,
                   "[knife] seed %d: %d passes at scale %.2f (patch %.1f mm); %zu of %zu vertices free; "
                   "moves median %.3f, p90 %.3f, max %.3f mm; volume restore %+.3f mm, change %+.3f %%\n",
                   seed, opt.knife_passes, ks, 10.0 * ks, ksst.free_vertices, ksst.vertices,
                   ksst.move_median, ksst.move_p90, ksst.move_max, ksst.restore_mm,
                   100.0 * (ksst.volume_after - ksst.volume_before) / std::max(1e-9, std::fabs(ksst.volume_before)));
    }
    GrowSample out;
    out.seed = seed;
    out.islands = ni;
    out.joined = static_cast<int>(std::count(joined.begin(), joined.end(), 1));
    out.all_joined = left == 0;
    out.nodes = kept_nodes;
    out.steps = steps;
    out.scale = sc;
    out.volume_mm3 = mesh.empty() ? 0.0 : grow_mesh_volume(mesh);
    out.stl = join_path(out_dir, "grown_seed" + std::to_string(seed) + ".stl");
    if (!mesh.empty()) write_stl_file(out.stl, mesh);
    std::fprintf(stderr,
                 "[grow] seed %d: joined %d of %d islands in %d steps (%s); %zu skeleton nodes "
                 "kept of %zu grown, %zu loop bridges; radius scale %.3f (floor %.2f mm); part volume %.0f mm^3 "
                 "(target %.0f); %lld triangles, %.1f s -> %s\n",
                 seed, out.joined, ni, steps, out.all_joined ? "all joined" : "NOT ALL JOINED",
                 kept_nodes, nodes.size(), bridges.size(), sc, rmin, out.volume_mm3, opt.match_volume_mm3,
                 st.triangles, st.seconds, mesh.empty() ? "(no Manifold: no mesh)" : out.stl.c_str());
    json += std::string(s ? ",\n" : "") + "    {\"seed\": " + std::to_string(seed) +
            ", \"joined\": " + std::to_string(out.joined) + ", \"all_joined\": " +
            (out.all_joined ? "true" : "false") + ", \"steps\": " + std::to_string(steps) +
            ", \"nodes\": " + std::to_string(kept_nodes) + ", \"scale\": " + std::to_string(sc) +
            ", \"volume_mm3\": " + std::to_string(out.volume_mm3) + ", \"stl\": \"grown_seed" +
            std::to_string(seed) + ".stl\"}";
    res.samples.push_back(out);
  }
  json += "\n  ]\n}\n";
  res.summary_path = join_path(out_dir, "grow.json");
  std::ofstream(res.summary_path) << json;
  return res;
}
