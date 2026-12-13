// to_carve_start.inc -- THE STARTS (carve.hpp, CarveOptions::start_seed; stage 7 step 2 "Starts in the
// engine", docs/design/to-rebuild/stages/stage-7-app-plan.md, section B row 2 and B2 "Seeds"). Included by
// run_job.cpp just before to_carve.inc, inside `namespace topopt`. Nothing in `run` calls it, and a carve
// started from a file (--fill) never reaches it.
//
// SEED 0, THE MAIN BLOB (the plan's start 1; the Python reference is s7/liquid_blob_any.py, "generous"): the
// convex hull of every kept part (all voxel corners), every face pushed out 1 cube (still straight), clipped
// to the allowed space, floating liquid dropped, then 3 light settle steps (volume-preserving mean-curvature
// flow) so the creases round and the faces stay straight. Made on the job's own grid, as the Python makes it
// on the layout dump's grid.
//   If the clipping leaves the kept parts in more than one body, THE "JOINED" RULE instead (liquid_blob_any.py
//   "joined"): each kept part's distance in mm measured THROUGH the allowed space (26 neighbours), melted
//   together by a smooth minimum with blend k; for each k the smallest offset r whose body is one face-joined
//   piece holding every kept cube and joined through its 2-cube core (bisection), then 8 settle steps and r
//   raised until the settled body still passes; the lightest k that passes is the start.
//
// SEEDS 1 AND UP, RANDOM LIQUID STARTS (his recipe 12-05 and 12-12: "it should grow to find the pieces. Once it
// has, we thicken everything up like we did with the 'generous' version ... Don't make the slime try to reach a
// weight"; his ruling 12-12 "Random start should thicken up by A"; his choice 12-13 "Go with C", then "less of an
// expansion" and "Go ahead with D"): a start spot on the skin of the kept parts (seed 1 anywhere; each next seed
// among the 10 % of skin farthest from the earlier seeds' spots); a network of routes that grows ONLY from its own
// body to every piece of the kept parts, in a seeded random order, each through a random waypoint on a seeded
// random terrain, spurs cut; and seeded random routes from the LOAD to the ANCHORS through the open space, even
// when both sit on one kept piece (the first from the far end of the load; each next one ends among the half of
// the load or anchor cubes farthest from the earlier ends). Every route swells into a tube: 0.2 x the mean
// load-to-anchor distance, varied by a seeded smooth random field (x0.35 to x2.5), measured through the open space
// and only as far as the route can see past his parts (his parts cast shadows).
// THE SKIN is pulled taut over the tubes, like shrink-wrap: their convex hull, then BITTEN (his ask 12-13: "less of
// an expansion ... some areas with less mass"): pulled in by a seeded smooth random depth, by rank inside the hull:
// a third keeps its full depth, a third is bitten as deep as the hull (down to the tubes and their webs), a third
// part way; so every seed is thin in its own places. THE WEBS: every route keeps a web, within the hull, straight to
// the nearest point of his parts, half as thick as its tube, so a tube is only ever the edge of a wall that runs
// into his parts, never a bare bar or arch standing free (his 12-05 words: "a single blob in different shapes. Not
// these branches").
// His parts keep a flat coat one job-grid cube thick (the job grid's own, so the coat is one surface on both
// grids), and the skin and his coated parts are joined as one liquid: a round fillet of 2 job-grid cubes, then
// closed by a ball that size, so no slot is left between them. Settled like a liquid (150 steps, stopping before a
// step would break the checks; his coated faces only ever fill inside corners), whole, as if the box walls and
// keep-outs were not there; then cut flat by them (a keep-out the cut would seal gets the way out that crosses the
// least liquid) and floating liquid dropped. No weight target: the routes, their swell and the bites, different for
// every seed, give each seed its own shape.
//   MADE IN MILLIMETRES (the reviewer, 12-08: "a random start is made in millimetres from its seed and then
//   put on the grid"): the whole start is made once on THE START GRID -- the job's own setup at
//   kCarveStartGrid (64, the Fast grid), whatever grid the job itself runs on -- as a distance field in
//   millimetres. Only then is it put on the job's grid: sampled there (trilinear), with that grid's own kept
//   cubes made solid, its keep-outs emptied and floating liquid dropped. So seed k's routes and skin are the
//   same on the preview grid and on the final grid, and at any Quality; only his parts' coat and the fillet,
//   lengths of one and two job-grid cubes, follow the job's grid. Every number of the recipe is a count of
//   cubes (a length tied to the part), a share or a count; nothing is tuned to one part.
//   THE FILE: a random start's fill is written with a ramp two cubes wide (clamp(0.5 - f / (2 h), 0, 1); the main
//   blob keeps its one-cube ramp), so the surface drawn through the file lies where the field puts it at any
//   slope (a one-cube ramp drew ridges along slanted faces).
//   The randomness is this file's own generator (splitmix64, Box-Muller): the same seed gives the same bytes
//   on any machine, and no standard-library distribution (whose output differs between libraries) is used.
//
// Every start is checked on the job's grid: ONE face-joined body at fill >= 0.5 holding every kept cube
// (every kept cube the allowed space can join face to face; see CarveSpace::kept_j), and the carve's own
// joined rule (faces, edges and corners). A random start whose sampling left the kept cubes in more than one
// body is grown evenly, a quarter of a cube at a time (at most 4 cubes), until they are joined; the record
// says by how much (on both test parts, on both grids, it never had to).
//
// ★ The main blob's arithmetic follows liquid_blob_any.py expression by expression, with fused multiply-adds
// off (`#pragma clang fp contract(off)` in each function that computes a field), so the engine's blob and the
// Python's agree to the last cube or so. The random starts are the engine's own (a new generator), checked by
// their rule, not against the Python's numbers.

namespace {

// THE WEIGHT MEASURE the carve's steps and frames are shares of: the mean fill of the Active design voxels
// (solid, mask Active). Moved here unchanged from the old Generative search's generative.cpp (active_fraction,
// called as generative_active_fraction) when stage 7 step 10 removed that search: the same sum in the same
// order, so every carve number is the same bytes.
double carve_active_fraction(const VoxelGrid& g, const DesignMask& m, const std::vector<double>& fill) {
  double s = 0.0, n = 0.0;
  for (std::size_t e = 0; e < fill.size(); ++e)
    if (g.tags[e] != VoxelTag::Empty && m[e] == MaskValue::Active) {
      s += fill[e];
      n += 1.0;
    }
  return n > 0.0 ? s / n : 0.0;
}

constexpr int kCarveStartGrid = 64;  // the start grid: random starts are made on the job's setup at this resolution

// ── THE SPACE: where liquid may be, the kept cubes and the kept parts, on one grid ────────────────────────
// The trial's kept-part set, as `grow --dump-layout` wrote it (to_grow.inc grow_job on local/s7-path, the
// layout_input.json the Python reads): allowed = solid and not FrozenVoid; kept = allowed and (FrozenSolid,
// Load or Fixture); the kept parts = 26-connected islands of kept cubes, numbered and listed in grow_islands'
// order (the first cube in index order, then breadth first). The grower's outline option (--outline-keepout,
// "wall drawn out") and split roots (--roots-each) only ever changed the grower's own drawing; no layout dump
// the Python starts were made from used them, and they are not part of this set.
struct CarveSpace {
  const VoxelGrid* g = nullptr;
  int nx = 0, ny = 0, nz = 0;
  std::size_t n = 0;
  double h = 0.0;
  std::vector<char> P;     // where liquid may be (the Python's P / Pl): allowed, kept parts included
  std::vector<char> kept;  // the kept cubes
  std::vector<std::vector<std::size_t>> islands;
  std::vector<char> island_anchor, island_load;
  std::vector<int> part;  // the island of a kept cube, -1 elsewhere
  // The kept cubes a body inside the allowed space can join FACE TO FACE: those in the face-joined piece of
  // the allowed space that holds the most kept cubes. On a coarse grid a few kept cubes can sit in a pocket
  // that touches the rest only along an edge or at a corner (the stand at resolution 45: 10 cubes of its load
  // plate); no shape joins them by faces, so the face-joined checks ask for the others, and those cubes are
  // counted apart (`n_cut`). On every grid the Python references were made on, n_cut is 0.
  std::vector<char> kept_j;
  std::size_t n_allowed = 0;
  std::size_t n_kept = 0;
  std::size_t n_cut = 0;

  std::size_t at(int i, int j, int k) const {
    return (static_cast<std::size_t>(k) * static_cast<std::size_t>(ny) + static_cast<std::size_t>(j)) *
               static_cast<std::size_t>(nx) +
           static_cast<std::size_t>(i);
  }
  void ijk(std::size_t v, int& i, int& j, int& k) const {
    i = static_cast<int>(v % static_cast<std::size_t>(nx));
    j = static_cast<int>((v / static_cast<std::size_t>(nx)) % static_cast<std::size_t>(ny));
    k = static_cast<int>(v / (static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)));
  }
  // The cube's centre, the Python's `cen` (origin + (i, j, k + 0.5) h).
  Vec3 cen(std::size_t v) const {
    int i, j, k;
    ijk(v, i, j, k);
    return Vec3{g->origin.x + (i + 0.5) * h, g->origin.y + (j + 0.5) * h, g->origin.z + (k + 0.5) * h};
  }
};

CarveSpace carve_space(const VoxelGrid& g, const DesignMask& mask) {
  CarveSpace S;
  S.g = &g;
  S.nx = g.nx;
  S.ny = g.ny;
  S.nz = g.nz;
  S.n = g.voxel_count();
  S.h = g.spacing;
  S.P.assign(S.n, 0);
  S.kept.assign(S.n, 0);
  S.part.assign(S.n, -1);
  for (std::size_t v = 0; v < S.n; ++v) {
    const bool solid = g.tags[v] != VoxelTag::Empty;
    const MaskValue mv = mask.size() == S.n ? mask[v] : MaskValue::Active;
    S.P[v] = solid && mv != MaskValue::FrozenVoid;
    S.kept[v] = S.P[v] && (mv == MaskValue::FrozenSolid || g.tags[v] == VoxelTag::Load || g.tags[v] == VoxelTag::Fixture);
    S.n_allowed += S.P[v] ? 1 : 0;
    S.n_kept += S.kept[v] ? 1 : 0;
  }
  // grow_islands (to_grow.inc), the order and the voxel order as written.
  for (std::size_t s = 0; s < S.n; ++s) {
    if (!S.kept[s] || S.part[s] >= 0) continue;
    const int id = static_cast<int>(S.islands.size());
    std::vector<std::size_t> isl;
    std::deque<std::size_t> q{s};
    S.part[s] = id;
    bool anchor = false, load = false;
    while (!q.empty()) {
      const std::size_t v = q.front();
      q.pop_front();
      isl.push_back(v);
      int i, j, k;
      S.ijk(v, i, j, k);
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int a = i + di, b = j + dj, c = k + dk;
            if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
            const std::size_t w = S.at(a, b, c);
            if (!S.kept[w] || S.part[w] >= 0) continue;
            S.part[w] = id;
            q.push_back(w);
          }
    }
    for (std::size_t v : isl) {
      anchor = anchor || g.tags[v] == VoxelTag::Fixture;
      load = load || g.tags[v] == VoxelTag::Load;
    }
    S.islands.push_back(std::move(isl));
    S.island_anchor.push_back(anchor ? 1 : 0);
    S.island_load.push_back(load ? 1 : 0);
  }
  // The face-joined pieces of the allowed space; the one holding the most kept cubes (the first on a tie).
  std::vector<int> comp(S.n, -1);
  std::vector<std::size_t> kept_in;
  int nc = 0;
  for (std::size_t s0 = 0; s0 < S.n; ++s0) {
    if (!S.P[s0] || comp[s0] >= 0) continue;
    std::size_t kc = 0;
    std::vector<std::size_t> st{s0};
    comp[s0] = nc;
    while (!st.empty()) {
      const std::size_t v = st.back();
      st.pop_back();
      kc += S.kept[v] ? 1 : 0;
      int i, j, k;
      S.ijk(v, i, j, k);
      const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
      for (const auto& d : nb) {
        const int a = i + d[0], b = j + d[1], c = k + d[2];
        if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
        const std::size_t w = S.at(a, b, c);
        if (S.P[w] && comp[w] < 0) {
          comp[w] = nc;
          st.push_back(w);
        }
      }
    }
    kept_in.push_back(kc);
    ++nc;
  }
  int main_c = 0;
  for (int c = 1; c < nc; ++c)
    if (kept_in[c] > kept_in[main_c]) main_c = c;
  S.kept_j.assign(S.n, 0);
  for (std::size_t v = 0; v < S.n; ++v) {
    S.kept_j[v] = S.kept[v] && comp[v] == main_c;
    S.n_cut += (S.kept[v] && !S.kept_j[v]) ? 1 : 0;
  }
  return S;
}

// The trial's layout dump (`grow --dump-layout`, to_grow.inc), byte for byte: the grid, the allowed cubes
// and every kept part (kind and cubes), the file the Python references read.
void carve_write_layout(const CarveSpace& S, const std::string& path) {
  std::FILE* fp = std::fopen(path.c_str(), "w");
  if (!fp) throw JobError("carve: cannot write " + path);
  const VoxelGrid& g = *S.g;
  std::fprintf(fp, "{\"origin\": [%.6f, %.6f, %.6f], \"h\": %.6f, \"n\": [%d, %d, %d],\n \"allowed\": [", g.origin.x,
               g.origin.y, g.origin.z, S.h, g.nx, g.ny, g.nz);
  bool first = true;
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.P[v]) {
      std::fprintf(fp, first ? "%zu" : ",%zu", v);
      first = false;
    }
  std::fprintf(fp, "],\n \"islands\": [");
  for (std::size_t t = 0; t < S.islands.size(); ++t) {
    std::fprintf(fp, "%s\n  {\"anchor\": %s, \"load\": %s, \"voxels\": [", t ? "," : "",
                 S.island_anchor[t] ? "true" : "false", S.island_load[t] ? "true" : "false");
    for (std::size_t q = 0; q < S.islands[t].size(); ++q) std::fprintf(fp, q ? ",%zu" : "%zu", S.islands[t][q]);
    std::fprintf(fp, "]}");
  }
  std::fprintf(fp, "\n ]}\n");
  std::fclose(fp);
}

// ── FIELDS: the Python's fill_of / body / finish / one_body / passes ───────────────────────────────────────
// A field f in mm (negative inside); the written fill is clamp(0.5 - f/h, 0, 1), kept cubes 1, outside the
// allowed space 0; the BODY is the half-full cubes (fill >= 0.5).
std::vector<double> carve_fill_of(const CarveSpace& S, const std::vector<double>& f) {
#pragma clang fp contract(off)
  std::vector<double> fl(S.n, 0.0);
  for (std::size_t v = 0; v < S.n; ++v) {
    fl[v] = std::clamp(0.5 - f[v] / S.h, 0.0, 1.0);
    if (S.kept[v]) fl[v] = 1.0;
    if (!S.P[v]) fl[v] = 0.0;
  }
  return fl;
}

std::vector<char> carve_body(const CarveSpace& S, const std::vector<double>& f) {
  const std::vector<double> fl = carve_fill_of(S, f);
  std::vector<char> B(S.n, 0);
  for (std::size_t v = 0; v < S.n; ++v) B[v] = fl[v] >= 0.5;
  return B;
}

// The cubes of B reached from `seeds` (those in B) through faces.
std::vector<char> carve_flood6(const CarveSpace& S, const std::vector<char>& B, const std::vector<std::size_t>& seeds) {
  std::vector<char> R(S.n, 0);
  std::vector<std::size_t> st;
  for (std::size_t s : seeds)
    if (B[s] && !R[s]) {
      R[s] = 1;
      st.push_back(s);
    }
  while (!st.empty()) {
    const std::size_t v = st.back();
    st.pop_back();
    int i, j, k;
    S.ijk(v, i, j, k);
    const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
    for (const auto& d : nb) {
      const int a = i + d[0], b = j + d[1], c = k + d[2];
      if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
      const std::size_t w = S.at(a, b, c);
      if (B[w] && !R[w]) {
        R[w] = 1;
        st.push_back(w);
      }
    }
  }
  return R;
}

// Every kept cube (that the allowed space can join by faces: kept_j) in ONE face-joined piece of B (the
// Python's one_body).
bool carve_one_body(const CarveSpace& S, const std::vector<char>& B) {
  std::size_t first = S.n;
  for (std::size_t v = 0; v < S.n && first == S.n; ++v)
    if (S.kept_j[v]) first = v;
  if (first == S.n) return false;
  if (!B[first]) return false;
  const std::vector<char> R = carve_flood6(S, B, {first});
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.kept_j[v] && !R[v]) return false;
  return true;
}

// The kept parts reached: every one of the part's face-joinable cubes is in the body piece of the first one.
std::size_t carve_parts_reached(const CarveSpace& S, const std::vector<char>& B) {
  std::size_t first = S.n;
  for (std::size_t v = 0; v < S.n && first == S.n; ++v)
    if (S.kept_j[v]) first = v;
  if (first == S.n || !B[first]) return 0;
  const std::vector<char> R = carve_flood6(S, B, {first});
  std::size_t got = 0;
  for (const auto& isl : S.islands) {
    bool all = true, any = false;
    for (std::size_t v : isl)
      if (S.kept_j[v]) {
        any = true;
        all = all && R[v];
      }
    got += (any && all) ? 1 : 0;
  }
  return got;
}

// The carve's own joined rule (to_carve.inc, printed_bodies): every kept cube in ONE body of cubes joined by a
// face, an edge or a corner.
bool carve_one_body26(const CarveSpace& S, const std::vector<char>& B) {
  std::size_t first = S.n;
  for (std::size_t v = 0; v < S.n && first == S.n; ++v)
    if (S.kept[v]) first = v;
  if (first == S.n || !B[first]) return false;
  std::vector<char> R(S.n, 0);
  std::vector<std::size_t> st{first};
  R[first] = 1;
  while (!st.empty()) {
    const std::size_t v = st.back();
    st.pop_back();
    int i, j, k;
    S.ijk(v, i, j, k);
    for (int dk = -1; dk <= 1; ++dk)
      for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
          const int a = i + di, b = j + dj, c = k + dk;
          if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
          const std::size_t w = S.at(a, b, c);
          if (B[w] && !R[w]) {
            R[w] = 1;
            st.push_back(w);
          }
        }
  }
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.kept[v] && !R[v]) return false;
  return true;
}

// The opening of B by a b x b x b block: every b^3 block of cubes that fits inside B (inside the grid).
std::vector<char> carve_open(const CarveSpace& S, const std::vector<char>& B, int b) {
  std::vector<char> E = B, T(S.n, 0);
  // Erosion, one axis at a time: E[x] = every cube x .. x + b - 1 along the axis in B.
  auto erode = [&](int axis) {
    for (int k = 0; k < S.nz; ++k)
      for (int j = 0; j < S.ny; ++j)
        for (int i = 0; i < S.nx; ++i) {
          bool all = true;
          for (int t = 0; t < b && all; ++t) {
            const int a = i + (axis == 0 ? t : 0), bb = j + (axis == 1 ? t : 0), c = k + (axis == 2 ? t : 0);
            all = a < S.nx && bb < S.ny && c < S.nz && E[S.at(a, bb, c)];
          }
          T[S.at(i, j, k)] = all;
        }
    E.swap(T);
  };
  auto dilate = [&](int axis) {
    for (int k = 0; k < S.nz; ++k)
      for (int j = 0; j < S.ny; ++j)
        for (int i = 0; i < S.nx; ++i) {
          bool any = false;
          for (int t = 0; t < b && !any; ++t) {
            const int a = i - (axis == 0 ? t : 0), bb = j - (axis == 1 ? t : 0), c = k - (axis == 2 ? t : 0);
            any = a >= 0 && bb >= 0 && c >= 0 && E[S.at(a, bb, c)];
          }
          T[S.at(i, j, k)] = any;
        }
    E.swap(T);
  };
  erode(0);
  erode(1);
  erode(2);
  dilate(0);
  dilate(1);
  dilate(2);
  return E;
}

// One face-joined body holding every kept cube, and joined through its `thick`-cube core.
bool carve_passes(const CarveSpace& S, const std::vector<double>& f, int thick) {
  const std::vector<char> B = carve_body(S, f);
  if (!carve_one_body(S, B)) return false;
  std::vector<char> C = carve_open(S, B, thick);
  for (std::size_t v = 0; v < S.n; ++v) C[v] = C[v] || S.kept[v];
  return carve_one_body(S, C);
}

// Floating liquid dropped: body cubes in pieces that hold no kept cube are emptied (the Python's finish).
std::size_t carve_drop_floating(const CarveSpace& S, std::vector<double>& f) {
  const std::vector<char> B = carve_body(S, f);
  std::vector<std::size_t> seeds;
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.kept[v] && B[v]) seeds.push_back(v);
  const std::vector<char> R = carve_flood6(S, B, seeds);
  std::size_t dropped = 0;
  for (std::size_t v = 0; v < S.n; ++v)
    if (B[v] && !R[v] && !S.kept[v]) {
      f[v] = std::max(f[v], 0.5 * S.h + 1e-6);
      ++dropped;
    }
  return dropped;
}

// The share of the allowed space the fill fills (kept cubes count, at 1): the Python's `share`.
double carve_share_allowed(const CarveSpace& S, const std::vector<double>& fl) {
  double s = 0.0;
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.P[v]) s += fl[v];
  return S.n_allowed ? s / static_cast<double>(S.n_allowed) : 0.0;
}

// The share of the free design space (allowed, not kept): wander_start.py's `share`.
double carve_share_free(const CarveSpace& S, const std::vector<double>& fl) {
  double s = 0.0;
  std::size_t m = 0;
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.P[v] && !S.kept[v]) {
      s += fl[v];
      ++m;
    }
  return m ? s / static_cast<double>(m) : 0.0;
}

// ── KEEP-OUTS STAY REACHABLE (random starts) ─────────────────────────────────────────────────────────────
// A keep-out is space that must stay empty AND reachable (for a screw, a tool or a part). A random start fills the
// open space round a keep-out that opens into it and can close its mouth: a sealed cavity, which a remove-only
// carve may never open again and which the finished file's check refuses ("a Keep clear closed in on every side").
// Every empty piece (6-joined) that holds a keep-out cube and does not reach the grid's edge is opened: the way out
// that crosses the least liquid (0-1 breadth first through every cube but his own), cut as wide as the keep-out
// itself (every open cube within its inscribed radius of the way, at least one cube). Returns the pieces opened;
// `cut` counts the liquid cubes emptied, `stuck` the pieces his own part closes in (left as they are).
std::size_t carve_open_keepouts(const CarveSpace& S, std::vector<double>& f, std::size_t* cut, std::size_t* stuck) {
  const int nx = S.nx, ny = S.ny, nz = S.nz;
  const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
  std::size_t opened = 0;
  std::vector<char> given_up(S.n, 0);
  for (int round = 0; round < 256; ++round) {
    const std::vector<char> B = carve_body(S, f);  // his part included (fill 1)
    // the empty pieces; the one(s) touching the grid's edge are the outside
    std::vector<int> lab(S.n, -1);
    std::vector<char> outer;
    std::vector<std::size_t> pend;
    int np = 0;
    for (std::size_t s0 = 0; s0 < S.n; ++s0) {
      if (B[s0] || lab[s0] >= 0) continue;
      bool edge = false;
      lab[s0] = np;
      pend.assign(1, s0);
      while (!pend.empty()) {
        const std::size_t v = pend.back();
        pend.pop_back();
        int i, j, k;
        S.ijk(v, i, j, k);
        if (i == 0 || j == 0 || k == 0 || i == nx - 1 || j == ny - 1 || k == nz - 1) edge = true;
        for (const auto& d : nb) {
          const int a = i + d[0], bb = j + d[1], c = k + d[2];
          if (a < 0 || bb < 0 || c < 0 || a >= nx || bb >= ny || c >= nz) continue;
          const std::size_t u = S.at(a, bb, c);
          if (!B[u] && lab[u] < 0) {
            lab[u] = np;
            pend.push_back(u);
          }
        }
      }
      outer.push_back(edge ? 1 : 0);
      ++np;
    }
    int sealed = -1;
    for (std::size_t v = 0; v < S.n && sealed < 0; ++v)
      if (lab[v] >= 0 && !outer[lab[v]] && !S.P[v] && !S.kept[v] && !given_up[v]) sealed = lab[v];
    if (sealed < 0) break;
    // the keep-out's own width: its inscribed radius in cubes (the deepest cube from its rim), at least one
    std::vector<char> q(S.n, 0);
    for (std::size_t v = 0; v < S.n; ++v) q[v] = lab[v] == sealed && !S.P[v] && !S.kept[v];
    int depth = 0;
    {
      std::vector<int> dd(S.n, -1);
      std::vector<std::size_t> cur, nxt;
      for (std::size_t v = 0; v < S.n; ++v) {
        if (!q[v]) continue;
        int i, j, k;
        S.ijk(v, i, j, k);
        for (const auto& d : nb) {
          const int a = i + d[0], bb = j + d[1], c = k + d[2];
          if (a < 0 || bb < 0 || c < 0 || a >= nx || bb >= ny || c >= nz || !q[S.at(a, bb, c)]) {
            dd[v] = 1;
            cur.push_back(v);
            break;
          }
        }
      }
      while (!cur.empty()) {
        nxt.clear();
        for (std::size_t v : cur) {
          int i, j, k;
          S.ijk(v, i, j, k);
          for (const auto& d : nb) {
            const int a = i + d[0], bb = j + d[1], c = k + d[2];
            if (a < 0 || bb < 0 || c < 0 || a >= nx || bb >= ny || c >= nz) continue;
            const std::size_t u = S.at(a, bb, c);
            if (q[u] && dd[u] < 0) {
              dd[u] = dd[v] + 1;
              depth = std::max(depth, dd[u]);
              nxt.push_back(u);
            }
          }
        }
        cur.swap(nxt);
      }
      depth = std::max(depth, 1);
    }
    const int r = std::max(1, depth - 1);
    // 0-1 breadth first from the sealed piece to the outside, through every cube but his own
    std::vector<int> cost(S.n, std::numeric_limits<int>::max());
    std::vector<std::size_t> from(S.n, S.n);
    std::deque<std::size_t> dq;
    for (std::size_t v = 0; v < S.n; ++v)
      if (lab[v] == sealed) {
        cost[v] = 0;
        dq.push_back(v);
      }
    std::size_t goal = S.n;
    while (!dq.empty()) {
      const std::size_t v = dq.front();
      dq.pop_front();
      if (lab[v] >= 0 && outer[lab[v]]) {
        goal = v;
        break;
      }
      int i, j, k;
      S.ijk(v, i, j, k);
      for (const auto& d : nb) {
        const int a = i + d[0], bb = j + d[1], c = k + d[2];
        if (a < 0 || bb < 0 || c < 0 || a >= nx || bb >= ny || c >= nz) continue;
        const std::size_t u = S.at(a, bb, c);
        if (S.kept[u]) continue;
        const int w = B[u] ? 1 : 0;
        if (cost[v] + w < cost[u]) {
          cost[u] = cost[v] + w;
          from[u] = v;
          if (w) dq.push_back(u); else dq.push_front(u);
        }
      }
    }
    if (goal == S.n) {  // his own part closes it in: left as it is
      for (std::size_t v = 0; v < S.n; ++v)
        if (q[v]) given_up[v] = 1;
      if (stuck) ++*stuck;
      continue;
    }
    // cut the way, as wide as the keep-out
    std::vector<char> way(S.n, 0);
    for (std::size_t v = goal; v < S.n && lab[v] != sealed; v = from[v]) way[v] = 1;
    for (std::size_t v = 0; v < S.n; ++v) {
      if (!way[v]) continue;
      int i, j, k;
      S.ijk(v, i, j, k);
      for (int dk = -r; dk <= r; ++dk)
        for (int dj = -r; dj <= r; ++dj)
          for (int di = -r; di <= r; ++di) {
            if (di * di + dj * dj + dk * dk > r * r) continue;
            const int a = i + di, bb = j + dj, c = k + dk;
            if (a < 0 || bb < 0 || c < 0 || a >= nx || bb >= ny || c >= nz) continue;
            const std::size_t u = S.at(a, bb, c);
            if (S.kept[u] || !S.P[u]) continue;
            if (B[u] && cut) ++*cut;
            f[u] = std::max(f[u], S.h);
          }
    }
    ++opened;
  }
  return opened;
}

// ── THE SETTLE: volume-preserving mean-curvature flow of the level sets of f ──────────────────────────────
// f_t = |grad f| (kappa - mean kappa on the surface), dt = `dt_h2` h^2 a step; kept cubes stay inside, cubes
// outside the allowed space stay outside (the Python's settle, expression by expression; edges replicated).
// `keep_going(f)` (may be empty) is asked after each step: false stops BEFORE that step (the step is undone).
// `moving` (may be null: every open cube moves): only those open cubes move; the rest keep their values.
// `cut_after` (random starts only): the liquid does not feel the box walls and keep-outs while it settles; cubes
// outside the allowed space settle as liquid too (the caller cuts them away after). Held half a cube out at every step,
// the walls read as a convex edge to every face that meets them (about +0.3 per cube of curvature): the settle wore the
// liquid away from the walls (thin slivers beside keep-outs, the walls of a keep-out channel worn open) and that false
// curvature, in the volume term, pushed every flat face out.
// `fill_only` (may be null; random starts only): those cubes only ever gain liquid, and only by their own curvature
// (an inside corner fills; no volume term, never thinned): his coated faces, which the liquid wets but never moves.
struct CarveSettle {
  int steps_asked = 0, steps_done = 0;
  double share_before = 0.0, share_after = 0.0;
  std::string stopped = "all steps run";
};

CarveSettle carve_settle(const CarveSpace& S, std::vector<double>& f, int steps, double dt_h2, bool free_share,
                         const std::function<const char*(const std::vector<double>&)>& keep_going,
                         const std::vector<char>* moving = nullptr, bool cut_after = false,
                         const std::vector<char>* fill_only = nullptr) {
#pragma clang fp contract(off)
  CarveSettle out;
  out.steps_asked = steps;
  const double h = S.h;
  const double dt = dt_h2 * h * h;
  auto share = [&](const std::vector<double>& ff) {
    const std::vector<double> fl = carve_fill_of(S, ff);
    return free_share ? carve_share_free(S, fl) : carve_share_allowed(S, fl);
  };
  out.share_before = share(f);
  std::vector<char> fr(S.n, 0);
  for (std::size_t v = 0; v < S.n; ++v)
    fr[v] = !S.kept[v] && (S.P[v] || cut_after) && (moving == nullptr || (*moving)[v]);
  std::vector<double> nf(S.n), kap(S.n), gm(S.n);
  const int nx = S.nx, ny = S.ny, nz = S.nz;
  for (int step = 0; step < steps; ++step) {
    auto F = [&](int i, int j, int k) {
      i = std::clamp(i, 0, nx - 1);
      j = std::clamp(j, 0, ny - 1);
      k = std::clamp(k, 0, nz - 1);
      return f[S.at(i, j, k)];
    };
    double num = 0.0, den = 0.0;
    for (int k = 0; k < nz; ++k)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
          const std::size_t v = S.at(i, j, k);
          const double c = f[v];
          const double xp = F(i + 1, j, k), xm = F(i - 1, j, k);
          const double yp = F(i, j + 1, k), ym = F(i, j - 1, k);
          const double zp = F(i, j, k + 1), zm = F(i, j, k - 1);
          const double fx = (xp - xm) / (2 * h);
          const double fy = (yp - ym) / (2 * h);
          const double fz = (zp - zm) / (2 * h);
          const double h2 = h * h;
          const double fxx = (xp - 2 * c + xm) / h2;
          const double fyy = (yp - 2 * c + ym) / h2;
          const double fzz = (zp - 2 * c + zm) / h2;
          const double q4 = 4 * h * h;
          const double fxy = (F(i + 1, j + 1, k) - F(i + 1, j - 1, k) - F(i - 1, j + 1, k) + F(i - 1, j - 1, k)) / q4;
          const double fxz = (F(i + 1, j, k + 1) - F(i + 1, j, k - 1) - F(i - 1, j, k + 1) + F(i - 1, j, k - 1)) / q4;
          const double fyz = (F(i, j + 1, k + 1) - F(i, j + 1, k - 1) - F(i, j - 1, k + 1) + F(i, j - 1, k - 1)) / q4;
          const double g2 = fx * fx + fy * fy + fz * fz + 1e-12;
          const double gmv = std::sqrt(g2);
          double kv = ((fyy + fzz) * fx * fx + (fxx + fzz) * fy * fy + (fxx + fyy) * fz * fz - 2 * fx * fy * fxy -
                       2 * fx * fz * fxz - 2 * fy * fz * fyz) /
                      (g2 * gmv);
          kv = std::clamp(kv, -2.0 / h, 2.0 / h);
          kap[v] = kv;
          gm[v] = gmv;
          if (fr[v] && std::fabs(c) < 0.5 * h) {
            num += kv * gmv;
            den += gmv;
          }
        }
    const double kbar = num / std::max(den, 1e-12);
    for (std::size_t v = 0; v < S.n; ++v) {
      double x = f[v] + dt * gm[v] * (kap[v] - kbar) * (fr[v] ? 1.0 : 0.0);
      if (fill_only != nullptr && (*fill_only)[v] && !S.kept[v]) x = f[v] + dt * gm[v] * std::min(kap[v], 0.0);
      if (S.kept[v]) x = std::min(x, -0.5 * h);
      if (!S.P[v] && !cut_after) x = std::max(x, h);
      nf[v] = x;
    }
    if (keep_going) {
      const char* why = keep_going(nf);
      if (why != nullptr) {
        out.stopped = why;
        break;
      }
    }
    f.swap(nf);
    ++out.steps_done;
  }
  out.share_after = share(f);
  return out;
}

// ── DIJKSTRA on the 26-neighbour graph of the cubes `in` ──────────────────────────────────────────────────
// Edge (a, b): length L = h sqrt(di^2 + dj^2 + dk^2), times the mean of the two ends' costs when `cost` is
// given (the Python's graph(): L * 0.5 (c_a + c_b)). Sources start at their own distance. Cubes farther than
// `limit` are left at infinity. With `stop`, the search ends at the first `stop` cube it settles (the
// nearest); that cube is returned (-1: none reached).
std::int64_t carve_dijkstra(const CarveSpace& S, const std::vector<char>& in, const std::vector<double>* cost,
                            const std::vector<std::pair<std::size_t, double>>& src, double limit,
                            const std::vector<char>* stop, std::vector<double>& dist,
                            std::vector<std::int64_t>* pred) {
#pragma clang fp contract(off)
  const double inf = std::numeric_limits<double>::infinity();
  dist.assign(S.n, inf);
  if (pred) pred->assign(S.n, -1);
  double L[4] = {0.0, S.h * std::sqrt(1.0), S.h * std::sqrt(2.0), S.h * std::sqrt(3.0)};
  using QE = std::pair<double, std::size_t>;
  std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
  for (const auto& s : src)
    if (in[s.first] && s.second < dist[s.first] && s.second <= limit) {
      dist[s.first] = s.second;
      pq.push({s.second, s.first});
    }
  std::vector<char> done(S.n, 0);
  while (!pq.empty()) {
    const auto [d, v] = pq.top();
    pq.pop();
    if (done[v] || d > dist[v]) continue;
    done[v] = 1;
    if (stop && (*stop)[v]) return static_cast<std::int64_t>(v);
    int i, j, k;
    S.ijk(v, i, j, k);
    for (int dk = -1; dk <= 1; ++dk)
      for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
          if (!di && !dj && !dk) continue;
          const int a = i + di, b = j + dj, c = k + dk;
          if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
          const std::size_t w = S.at(a, b, c);
          if (!in[w] || done[w]) continue;
          const double len = L[(di != 0) + (dj != 0) + (dk != 0)];
          const double wt = cost ? len * 0.5 * ((*cost)[v] + (*cost)[w]) : len;
          const double nd = d + wt;
          if (nd < dist[w] && nd <= limit) {
            dist[w] = nd;
            if (pred) (*pred)[w] = static_cast<std::int64_t>(v);
            pq.push({nd, w});
          }
        }
  }
  return -1;
}

// The same search from many sources, keeping each reached cube's SOURCE (the index into `src` whose way reached it
// first); no limit on the cubes it may pass, only on the distance.
void carve_dijkstra_root(const CarveSpace& S, const std::vector<char>& in,
                         const std::vector<std::pair<std::size_t, double>>& src, double limit, std::vector<double>& dist,
                         std::vector<std::int32_t>& root) {
#pragma clang fp contract(off)
  const double inf = std::numeric_limits<double>::infinity();
  dist.assign(S.n, inf);
  root.assign(S.n, -1);
  double L[4] = {0.0, S.h * std::sqrt(1.0), S.h * std::sqrt(2.0), S.h * std::sqrt(3.0)};
  using QE = std::pair<double, std::size_t>;
  std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
  for (std::size_t q = 0; q < src.size(); ++q) {
    const auto& s = src[q];
    if (in[s.first] && s.second < dist[s.first] && s.second <= limit) {
      dist[s.first] = s.second;
      root[s.first] = static_cast<std::int32_t>(q);
      pq.push({s.second, s.first});
    }
  }
  std::vector<char> done(S.n, 0);
  while (!pq.empty()) {
    const auto [d, v] = pq.top();
    pq.pop();
    if (done[v] || d > dist[v]) continue;
    done[v] = 1;
    int i, j, k;
    S.ijk(v, i, j, k);
    for (int dk = -1; dk <= 1; ++dk)
      for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
          if (!di && !dj && !dk) continue;
          const int a = i + di, b = j + dj, c = k + dk;
          if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
          const std::size_t w = S.at(a, b, c);
          if (!in[w] || done[w]) continue;
          const double nd = d + L[(di != 0) + (dj != 0) + (dk != 0)];
          if (nd < dist[w] && nd <= limit) {
            dist[w] = nd;
            root[w] = root[v];
            pq.push({nd, w});
          }
        }
  }
}

// Does the straight line from cube u's centre to cube v's centre pass through a kept cube (sampled every half cube,
// the two end cubes left out)? His parts cast shadows: the swell reaches only what a route cube can see.
bool carve_hidden(const CarveSpace& S, std::size_t u, std::size_t v) {
  const Vec3 a = S.cen(u), b = S.cen(v);
  const double len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
  const int m = static_cast<int>(std::ceil(2.0 * len / S.h));
  const VoxelGrid& g = *S.g;
  for (int t = 1; t < m; ++t) {
    const double s = static_cast<double>(t) / m;
    const int i = static_cast<int>(std::floor((a.x + s * (b.x - a.x) - g.origin.x) / S.h));
    const int j = static_cast<int>(std::floor((a.y + s * (b.y - a.y) - g.origin.y) / S.h));
    const int k = static_cast<int>(std::floor((a.z + s * (b.z - a.z) - g.origin.z) / S.h));
    if (i < 0 || j < 0 || k < 0 || i >= S.nx || j >= S.ny || k >= S.nz) continue;
    const std::size_t w = S.at(i, j, k);
    if (w != u && w != v && S.kept[w]) return true;
  }
  return false;
}

// ── THE GENERATOR: splitmix64 per (seed, stream); uniforms in [0, 1); Box-Muller normals ─────────────────
struct CarveRng {
  std::uint64_t s;
  CarveRng(std::uint64_t seed, std::uint64_t stream) : s(seed * 0x9E3779B97F4A7C15ull ^ (stream + 0x632BE59BD9B4E019ull)) {
    for (int q = 0; q < 4; ++q) next();
  }
  std::uint64_t next() {
    std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  double uniform() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }
  std::size_t below(std::size_t m) {  // 0 .. m - 1
    const std::size_t r = static_cast<std::size_t>(uniform() * static_cast<double>(m));
    return std::min(r, m - 1);
  }
  double normal() {
    const double u1 = 1.0 - uniform(), u2 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
  }
};
enum : std::uint64_t { kStreamSpot = 1, kStreamTerrain = 2, kStreamOrder = 3, kStreamSwell = 4, kStreamLoad = 5,
                        kStreamBite = 6 };

// A spread pick: the first a random cube of `cand`; each next a random cube among the `share` of `cand` farthest
// from the earlier picks `prev` (numpy's linear quantile), so the picks spread over the cubes without always
// landing on the same far corners.
std::size_t carve_spread_pick(const CarveSpace& S, const std::vector<std::size_t>& cand, std::vector<Vec3>& prev,
                              CarveRng& rng, double share) {
  std::size_t pick = cand[0];
  if (prev.empty()) {
    pick = cand[rng.below(cand.size())];
  } else {
    std::vector<double> dmin(cand.size());
    for (std::size_t q = 0; q < cand.size(); ++q) {
      const Vec3 c = S.cen(cand[q]);
      double m = std::numeric_limits<double>::infinity();
      for (const Vec3& p : prev)
        m = std::min(m, std::sqrt((c.x - p.x) * (c.x - p.x) + (c.y - p.y) * (c.y - p.y) + (c.z - p.z) * (c.z - p.z)));
      dmin[q] = m;
    }
    std::vector<double> srt = dmin;
    std::sort(srt.begin(), srt.end());
    const double pos = (1.0 - share) * static_cast<double>(srt.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = std::min(lo + 1, srt.size() - 1);
    const double thr = srt[lo] + (pos - static_cast<double>(lo)) * (srt[hi] - srt[lo]);
    std::vector<std::size_t> far;
    for (std::size_t q = 0; q < cand.size(); ++q)
      if (dmin[q] >= thr) far.push_back(cand[q]);
    pick = far[rng.below(far.size())];
  }
  prev.push_back(S.cen(pick));
  return pick;
}

// White noise on the grid, smoothed by a Gaussian of `sigma` cubes (scipy's gaussian_filter: truncate 4,
// mirror edges), then to zero mean and unit spread.
std::vector<double> carve_smooth_noise(const CarveSpace& S, CarveRng& rng, double sigma) {
  std::vector<double> a(S.n);
  for (std::size_t v = 0; v < S.n; ++v) a[v] = rng.normal();
  const int rad = static_cast<int>(4.0 * sigma + 0.5);
  std::vector<double> w(2 * rad + 1);
  double ws = 0.0;
  for (int t = -rad; t <= rad; ++t) ws += (w[t + rad] = std::exp(-0.5 / (sigma * sigma) * t * t));
  for (double& x : w) x /= ws;
  auto reflect = [](int x, int m) {
    while (x < 0 || x >= m) x = x < 0 ? -x - 1 : 2 * m - x - 1;
    return x;
  };
  std::vector<double> b(S.n);
  const int dims[3] = {S.nx, S.ny, S.nz};
  for (int axis = 2; axis >= 0; --axis) {  // z, then y, then x (scipy's axis order on the (z, y, x) array)
    for (int k = 0; k < S.nz; ++k)
      for (int j = 0; j < S.ny; ++j)
        for (int i = 0; i < S.nx; ++i) {
          double s = 0.0;
          const int p0 = axis == 0 ? i : axis == 1 ? j : k;
          for (int t = -rad; t <= rad; ++t) {
            const int p = reflect(p0 + t, dims[axis]);
            const std::size_t u = axis == 0 ? S.at(p, j, k) : axis == 1 ? S.at(i, p, k) : S.at(i, j, p);
            s += w[t + rad] * a[u];
          }
          b[S.at(i, j, k)] = s;
        }
    a.swap(b);
  }
  double mean = 0.0;
  for (double x : a) mean += x;
  mean /= static_cast<double>(S.n);
  double var = 0.0;
  for (double x : a) var += (x - mean) * (x - mean);
  const double sd = std::sqrt(var / static_cast<double>(S.n));
  for (double& x : a) x = (x - mean) / (sd > 0.0 ? sd : 1.0);
  return a;
}

// The straight (Euclidean) distance, in cubes, from every cell of an nx x ny x nz box to the nearest cell of `set`
// (0 on the set; +inf if the set is empty): exact, by three passes of the lower envelope of parabolas (Felzenszwalb
// and Huttenlocher), so a distance never depends on its direction on the grid.
std::vector<double> carve_edt_box(int nx, int ny, int nz, const std::vector<char>& set) {
#pragma clang fp contract(off)
  const double big = 1e30;
  const std::size_t n = static_cast<std::size_t>(nx) * ny * nz;
  std::vector<double> g(n);
  for (std::size_t v = 0; v < n; ++v) g[v] = set[v] ? 0.0 : big;
  const int dims[3] = {nx, ny, nz};
  const int m = std::max(nx, std::max(ny, nz));
  std::vector<double> f(m), d(m), z(m + 1);
  std::vector<int> vv(m);
  for (int axis = 0; axis < 3; ++axis) {
    const int len = dims[axis];
    const int na = axis == 0 ? ny : nx, nb = axis == 2 ? ny : nz;
    for (int b2 = 0; b2 < nb; ++b2)
      for (int a2 = 0; a2 < na; ++a2) {
        auto at = [&](int t) -> std::size_t {
          const int i = axis == 0 ? t : a2, j = axis == 0 ? a2 : axis == 1 ? t : b2, k = axis == 2 ? t : b2;
          return (static_cast<std::size_t>(k) * ny + j) * nx + i;
        };
        for (int t = 0; t < len; ++t) f[t] = g[at(t)];
        int k = 0;
        vv[0] = -1;
        for (int q = 0; q < len; ++q) {
          if (f[q] >= big) continue;
          if (vv[0] < 0) { vv[0] = q; z[0] = -big; z[1] = big; k = 0; continue; }
          double sx = ((f[q] + double(q) * q) - (f[vv[k]] + double(vv[k]) * vv[k])) / (2.0 * q - 2.0 * vv[k]);
          while (sx <= z[k]) {
            --k;
            sx = ((f[q] + double(q) * q) - (f[vv[k]] + double(vv[k]) * vv[k])) / (2.0 * q - 2.0 * vv[k]);
          }
          ++k;
          vv[k] = q;
          z[k] = sx;
          z[k + 1] = big;
        }
        if (vv[0] < 0) continue;  // nothing on this line yet
        k = 0;
        for (int q = 0; q < len; ++q) {
          while (z[k + 1] < q) ++k;
          d[q] = (double(q) - vv[k]) * (double(q) - vv[k]) + f[vv[k]];
        }
        for (int t = 0; t < len; ++t) g[at(t)] = d[t];
      }
  }
  for (double& x : g) x = x >= big ? std::numeric_limits<double>::infinity() : std::sqrt(x);
  return g;
}

// The same on the grid itself, in mm.
std::vector<double> carve_edt(const CarveSpace& S, const std::vector<char>& set) {
  std::vector<double> g = carve_edt_box(S.nx, S.ny, S.nz, set);
  for (double& x : g) x *= S.h;
  return g;
}

// ── THE CONVEX HULL of integer points (voxel corners), exactly (64-bit integer orientation tests) ─────────
struct CarveIP {
  long long x, y, z;
};
long long carve_orient(const CarveIP& a, const CarveIP& b, const CarveIP& c, const CarveIP& d) {
  const long long ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
  const long long vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
  const long long wx = d.x - a.x, wy = d.y - a.y, wz = d.z - a.z;
  return (uy * vz - uz * vy) * wx + (uz * vx - ux * vz) * wy + (ux * vy - uy * vx) * wz;
}

// The hull's faces (outward, as point-index triangles). Points on a face's plane are not "beyond" it, so
// coplanar points never add a face. Empty when the points do not span a solid.
std::vector<std::array<int, 3>> carve_hull(const std::vector<CarveIP>& p) {
  const int np = static_cast<int>(p.size());
  std::vector<std::array<int, 3>> out;
  if (np < 4) return out;
  // A first tetrahedron: the lowest point, the farthest from it, the widest triangle, the tallest apex.
  int a = 0;
  for (int q = 1; q < np; ++q)
    if (std::tie(p[q].x, p[q].y, p[q].z) < std::tie(p[a].x, p[a].y, p[a].z)) a = q;
  auto d2 = [&](int u, int v) {
    const long long dx = p[u].x - p[v].x, dy = p[u].y - p[v].y, dz = p[u].z - p[v].z;
    return dx * dx + dy * dy + dz * dz;
  };
  int b = a;
  for (int q = 0; q < np; ++q)
    if (d2(q, a) > d2(b, a)) b = q;
  int c = a;
  long long best = 0;
  for (int q = 0; q < np; ++q) {
    const long long ux = p[b].x - p[a].x, uy = p[b].y - p[a].y, uz = p[b].z - p[a].z;
    const long long vx = p[q].x - p[a].x, vy = p[q].y - p[a].y, vz = p[q].z - p[a].z;
    const long long cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
    const long long ar = cx * cx + cy * cy + cz * cz;
    if (ar > best) { best = ar; c = q; }
  }
  if (best == 0) return out;
  int d = a;
  long long bo = 0;
  for (int q = 0; q < np; ++q) {
    const long long o = std::llabs(carve_orient(p[a], p[b], p[c], p[q]));
    if (o > bo) { bo = o; d = q; }
  }
  if (bo == 0) return out;
  struct Face { int v[3]; bool alive; };
  std::vector<Face> faces;
  auto add = [&](int u, int v, int w) { faces.push_back({{u, v, w}, true}); };
  // Outward: the fourth point lies on the inner side (orient < 0) of each face.
  if (carve_orient(p[a], p[b], p[c], p[d]) > 0) std::swap(b, c);
  add(a, b, c);
  add(a, d, b);
  add(b, d, c);
  add(c, d, a);
  int alive = 4;
  std::vector<char> used(np, 0);
  used[a] = used[b] = used[c] = used[d] = 1;
  std::vector<int> vis;
  std::map<std::pair<int, int>, int> edges;
  for (int q = 0; q < np; ++q) {
    if (used[q]) continue;
    vis.clear();
    for (int f = 0; f < static_cast<int>(faces.size()); ++f)
      if (faces[f].alive && carve_orient(p[faces[f].v[0]], p[faces[f].v[1]], p[faces[f].v[2]], p[q]) > 0)
        vis.push_back(f);
    if (vis.empty()) continue;
    edges.clear();
    for (int f : vis) {
      faces[f].alive = false;
      for (int e = 0; e < 3; ++e) ++edges[{faces[f].v[e], faces[f].v[(e + 1) % 3]}];
    }
    for (const auto& kv : edges) {
      const auto& e = kv.first;
      if (edges.count({e.second, e.first})) continue;  // shared by two visible faces: inside the hole
      add(e.first, e.second, q);
      ++alive;
    }
    alive -= static_cast<int>(vis.size());
    used[q] = 1;
    if (static_cast<int>(faces.size()) > 2 * alive + 64) {  // drop the dead faces now and then
      std::vector<Face> keep;
      for (const Face& f : faces)
        if (f.alive) keep.push_back(f);
      faces.swap(keep);
    }
  }
  for (const Face& f : faces)
    if (f.alive) out.push_back({f.v[0], f.v[1], f.v[2]});
  return out;
}

// ── SEED 0: THE MAIN BLOB ────────────────────────────────────────────────────────────────────────────────
struct CarveStartMade {
  std::vector<double> f;  // the field in mm on the job's grid (the fill is clamp(0.5 - f/h, 0, 1))
  std::string json;       // the start's record (inside start.json's object, after the common fields)
};

// liquid_blob_any.py "joined", for the blend values `ks` (mm), offset step `r_step` (mm): the lightest k that
// passes. Writes the record into `json`; false when no k gives a body (the caller keeps what it had).
bool carve_joined(const CarveSpace& S, const std::vector<double>& ks, double r_step, double r_hi_step, int thick,
                  int settle_steps, std::vector<double>& f_out, std::string& json) {
#pragma clang fp contract(off)
  const double h = S.h;
  const double inf = std::numeric_limits<double>::infinity();
  const int NP = static_cast<int>(S.islands.size());
  // Pass 1: m = the nearest kept part's distance through the allowed space; pass 2: sum_i exp(-(d_i - m)/k)
  // for every k, in part order (the Python's sum over parts).
  std::vector<double> m(S.n, inf), d;
  for (int pass = 0; pass < 2; ++pass) {
    std::vector<std::vector<double>> sums(pass ? ks.size() : 0, std::vector<double>(S.n, 0.0));
    for (int q = 0; q < NP; ++q) {
      std::vector<std::pair<std::size_t, double>> src;
      for (std::size_t v : S.islands[q]) src.push_back({v, 0.0});
      carve_dijkstra(S, S.P, nullptr, src, inf, nullptr, d, nullptr);
      for (std::size_t v = 0; v < S.n; ++v) {
        if (pass == 0) {
          m[v] = std::min(m[v], d[v]);
        } else if (std::isfinite(m[v])) {
          for (std::size_t t = 0; t < ks.size(); ++t) sums[t][v] += std::exp(-(d[v] - m[v]) / ks[t]);
        }
      }
    }
    if (pass == 1) {
      // The rows, one per k.
      struct Row { double k, r_bare, r, share, drift; bool pass; std::vector<double> f; };
      std::vector<Row> rows;
      for (std::size_t t = 0; t < ks.size(); ++t) {
        const double k = ks[t];
        std::vector<double> Sk(S.n, inf);
        double smax = -inf;
        for (std::size_t v = 0; v < S.n; ++v)
          if (std::isfinite(m[v])) {
            Sk[v] = m[v] - k * std::log(sums[t][v]);
            if (S.P[v]) smax = std::max(smax, Sk[v]);
          }
        auto f_of = [&](double r) {
          std::vector<double> f(S.n);
          for (std::size_t v = 0; v < S.n; ++v) {
            double x = Sk[v] - r;
            if (!S.P[v]) x = h;
            if (!std::isfinite(x)) x = h;
            if (S.kept[v]) x = std::min(x, -0.5 * h);
            f[v] = x;
          }
          return f;
        };
        auto bare_passes = [&](double r) {
          std::vector<double> f = f_of(r);
          carve_drop_floating(S, f);
          return carve_passes(S, f, thick);
        };
        // lightest_r: raise r until the bare body passes (never past the farthest reachable cube: then no r
        // passes for this k), then bisect down to the smallest r that passes.
        double r_hi = 0.0;
        bool found = true;
        while (!bare_passes(r_hi)) {
          r_hi += r_hi_step;
          if (r_hi > smax + 2 * h) { found = false; break; }
        }
        if (!found) {
          std::fprintf(stderr, "[carve] start: joined, k %.3f mm: no offset joins every kept part through a %d-cube core\n", k, thick);
          continue;
        }
        double lo = inf;
        for (std::size_t v = 0; v < S.n; ++v)
          if (S.P[v] && !S.kept[v] && std::isfinite(Sk[v])) lo = std::min(lo, Sk[v]);
        double hi = r_hi;
        for (int it = 0; it < 40; ++it) {
          const double mid = 0.5 * (lo + hi);
          if (bare_passes(mid)) hi = mid; else lo = mid;
        }
        const double r0 = hi;
        double r = r0;
        std::vector<double> f;
        CarveSettle info;
        bool ok = false;
        for (int tries = 0; tries < 60; ++tries) {
          f = f_of(r);
          carve_drop_floating(S, f);
          info = carve_settle(S, f, settle_steps, 0.1, false, nullptr);
          carve_drop_floating(S, f);
          if ((ok = carve_passes(S, f, thick))) break;
          r += r_step;
        }
        const double sh = carve_share_allowed(S, carve_fill_of(S, f));
        std::fprintf(stderr,
                     "[carve] start: joined, k %.3f mm: smallest passing r %.3f mm bare, %.3f mm after %d settle steps: "
                     "fill %.4f of the allowed space; passes %s\n",
                     k, r0, r, settle_steps, sh, ok ? "yes" : "no");
        rows.push_back({k, r0, r, sh, (info.share_after - info.share_before) / info.share_before, ok, std::move(f)});
      }
      if (rows.empty()) return false;
      int best = -1;
      for (int t = 0; t < static_cast<int>(rows.size()); ++t)
        if (rows[t].pass && (best < 0 || rows[t].share < rows[best].share)) best = t;
      if (best < 0)
        for (int t = 0; t < static_cast<int>(rows.size()); ++t)
          if (best < 0 || rows[t].share < rows[best].share) best = t;
      f_out = rows[best].f;
      char b[256];
      json += ", \"joined\": {\"k_mm\": " + std::to_string(rows[best].k) + ", \"r_mm\": " + std::to_string(rows[best].r) +
              ", \"r_bare_mm\": " + std::to_string(rows[best].r_bare) + ", \"passes\": " +
              (rows[best].pass ? "true" : "false") + ", \"per_k\": [";
      for (std::size_t t = 0; t < rows.size(); ++t) {
        std::snprintf(b, sizeof(b), "%s{\"k_mm\": %.6f, \"r_bare_mm\": %.6f, \"r_mm\": %.6f, \"share\": %.6f, \"drift\": %.6f, \"passes\": %s}",
                      t ? ", " : "", rows[t].k, rows[t].r_bare, rows[t].r, rows[t].share, rows[t].drift,
                      rows[t].pass ? "true" : "false");
        json += b;
      }
      json += "]}";
    }
  }
  return true;
}

// `push_mm`: how far every hull face is pushed out. One cube of this grid (h), except a preview on a coarser grid
// (stage 7 step 12b, TOSolver's 12-10 ruling): one cube of the FINAL grid (the chosen Quality's), a length, so the
// preview's start, and so each of its steps, weighs what the final's does.
CarveStartMade carve_main_blob(const CarveSpace& S, bool force_joined, double push_mm) {
#pragma clang fp contract(off)
  CarveStartMade out;
  const double h = S.h;
  const bool own_cube = push_mm == h;
  const VoxelGrid& g = *S.g;
  // The hull's points: every corner of every kept cube (integer corner indices). A hull corner is an end
  // of its line of corners along x, along y and along z, so only those corners are kept.
  const int cx_ = S.nx + 1, cy_ = S.ny + 1, cz_ = S.nz + 1;
  const int kBig = std::numeric_limits<int>::max(), kSmall = std::numeric_limits<int>::min();
  std::vector<int> xl_lo(static_cast<std::size_t>(cy_) * cz_, kBig), xl_hi(static_cast<std::size_t>(cy_) * cz_, kSmall);
  std::vector<int> yl_lo(static_cast<std::size_t>(cx_) * cz_, kBig), yl_hi(static_cast<std::size_t>(cx_) * cz_, kSmall);
  std::vector<int> zl_lo(static_cast<std::size_t>(cx_) * cy_, kBig), zl_hi(static_cast<std::size_t>(cx_) * cy_, kSmall);
  for (std::size_t v = 0; v < S.n; ++v) {
    if (!S.kept[v]) continue;
    int i, j, k;
    S.ijk(v, i, j, k);
    for (int d0 = 0; d0 <= 1; ++d0)
      for (int d1 = 0; d1 <= 1; ++d1) {
        const std::size_t X = static_cast<std::size_t>(k + d1) * cy_ + static_cast<std::size_t>(j + d0);
        xl_lo[X] = std::min(xl_lo[X], i);
        xl_hi[X] = std::max(xl_hi[X], i + 1);
        const std::size_t Y = static_cast<std::size_t>(k + d1) * cx_ + static_cast<std::size_t>(i + d0);
        yl_lo[Y] = std::min(yl_lo[Y], j);
        yl_hi[Y] = std::max(yl_hi[Y], j + 1);
        const std::size_t Z = static_cast<std::size_t>(j + d1) * cx_ + static_cast<std::size_t>(i + d0);
        zl_lo[Z] = std::min(zl_lo[Z], k);
        zl_hi[Z] = std::max(zl_hi[Z], k + 1);
      }
  }
  std::vector<CarveIP> pts;
  auto end_of_yz = [&](int i, int j, int k) {
    const std::size_t Y = static_cast<std::size_t>(k) * cx_ + static_cast<std::size_t>(i);
    const std::size_t Z = static_cast<std::size_t>(j) * cx_ + static_cast<std::size_t>(i);
    return (j == yl_lo[Y] || j == yl_hi[Y]) && (k == zl_lo[Z] || k == zl_hi[Z]);
  };
  for (int k = 0; k < cz_; ++k)
    for (int j = 0; j < cy_; ++j) {
      const std::size_t X = static_cast<std::size_t>(k) * cy_ + static_cast<std::size_t>(j);
      if (xl_lo[X] > xl_hi[X]) continue;
      if (end_of_yz(xl_lo[X], j, k)) pts.push_back({xl_lo[X], j, k});
      if (xl_hi[X] != xl_lo[X] && end_of_yz(xl_hi[X], j, k)) pts.push_back({xl_hi[X], j, k});
    }
  const std::vector<std::array<int, 3>> tri = carve_hull(pts);
  if (tri.empty()) throw JobError("carve: the main blob: the kept parts do not span a solid (no hull)");
  // Each face's plane in mm: unit outward normal nn, offset bb (nn . x + bb <= 0 inside).
  struct Plane { double nx, ny, nz, b; };
  std::vector<Plane> pl;
  for (const auto& t : tri) {
    const CarveIP& A = pts[t[0]];
    const CarveIP& B = pts[t[1]];
    const CarveIP& C = pts[t[2]];
    const long long ux = B.x - A.x, uy = B.y - A.y, uz = B.z - A.z, vx = C.x - A.x, vy = C.y - A.y, vz = C.z - A.z;
    const double cx = static_cast<double>(uy * vz - uz * vy), cy = static_cast<double>(uz * vx - ux * vz),
                 cz = static_cast<double>(ux * vy - uy * vx);
    const double len = std::sqrt(cx * cx + cy * cy + cz * cz);
    Plane P{cx / len, cy / len, cz / len, 0.0};
    const double ax = g.origin.x + static_cast<double>(A.x) * h, ay = g.origin.y + static_cast<double>(A.y) * h,
                 az = g.origin.z + static_cast<double>(A.z) * h;
    P.b = -(P.nx * ax + P.ny * ay + P.nz * az);
    pl.push_back(P);
  }
  // fh = minus the distance to the nearest face inside (straight faces); every face pushed out 1 cube.
  std::vector<double> fh(S.n), f(S.n);
  std::size_t in_hull = 0, in_hull_allowed = 0;
  for (std::size_t v = 0; v < S.n; ++v) {
    const Vec3 c = S.cen(v);
    double mx = -std::numeric_limits<double>::infinity();
    for (const Plane& P : pl) mx = std::max(mx, c.x * P.nx + c.y * P.ny + c.z * P.nz + P.b);
    fh[v] = mx;
    in_hull += mx <= 0.0 ? 1 : 0;
    in_hull_allowed += (mx <= 0.0 && S.P[v]) ? 1 : 0;
    double x = own_cube ? mx - 1.0 * h : mx - push_mm;
    if (!S.P[v]) x = h;
    if (S.kept[v]) x = std::min(x, -0.5 * h);
    f[v] = x;
  }
  std::size_t dropped = carve_drop_floating(S, f);
  const double share_raw = carve_share_allowed(S, carve_fill_of(S, f));
  const CarveSettle st = carve_settle(S, f, 3, 0.1, false, nullptr);
  dropped += carve_drop_floating(S, f);
  const std::vector<char> B = carve_body(S, f);
  const bool one = carve_one_body(S, B);
  char b[512];
  std::snprintf(b, sizeof(b),
                ", \"rule\": \"generous\", \"hull_faces\": %zu, \"hull_points\": %zu, \"hull_voxels\": %zu, "
                "\"hull_voxels_allowed\": %zu, \"grow_cubes\": 1, \"share_before_settle\": %.6f, \"settle_steps\": %d, "
                "\"settle_drift\": %.6f, \"floating_voxels_dropped\": %zu, \"hull_one_body\": %s",
                pl.size(), pts.size(), in_hull, in_hull_allowed, share_raw, st.steps_done,
                (st.share_after - st.share_before) / st.share_before, dropped, one ? "true" : "false");
  out.json = b;
  if (!own_cube) {
    std::snprintf(b, sizeof(b), ", \"grow_mm\": %.9f, \"grow_is\": \"one cube of the final grid\"", push_mm);
    out.json += b;
  }
  char push_words[96] = "1 cube";
  if (!own_cube) std::snprintf(push_words, sizeof(push_words), "%.3f mm (one cube of the final grid)", push_mm);
  std::snprintf(b, sizeof(b),
                "[carve] start: the main blob: the convex hull of all %zu kept parts (%zu flat faces from %zu corner "
                "points), faces pushed out %s, clipped to the allowed space; 3 light settle steps (drift %+.3f %%); "
                "%s\n",
                S.islands.size(), pl.size(), pts.size(), push_words,
                100.0 * (st.share_after - st.share_before) / st.share_before,
                one ? "every kept cube in one body" : "the kept parts are in MORE THAN ONE body");
  std::fprintf(stderr, "%s", b);
  out.f = std::move(f);
  if (one && !force_joined) return out;
  // THE FALLBACK: the "joined" rule. Blends 3 to 8 cubes (liquid_blob_any.py's 6 to 16 mm at the motor
  // mount's 2.1 mm cube), the offset raised an eighth of a cube at a time after the settle (its 0.25 mm).
  std::fprintf(stderr, "[carve] start: the main blob by the joined rule (%s)\n",
               force_joined ? "asked for by the test switch" : "the hull left the kept parts in more than one body");
  std::vector<double> ks;
  for (int c = 3; c <= 8; ++c) ks.push_back(c * h);
  std::vector<double> fj;
  std::string jj;
  if (carve_joined(S, ks, h / 8.0, h, 2, 8, fj, jj)) {
    out.f = std::move(fj);
    out.json += ", \"fallback\": \"joined\", \"fallback_why\": \"" +
                std::string(force_joined ? "test switch" : "the hull left the kept parts in more than one body") + "\"" + jj;
  } else {
    out.json += ", \"fallback\": \"none: no blend joins every kept part; the hull's blob is kept\"";
  }
  return out;
}

// The convex hull of a set of cubes (all their corners), as a field in mm: the largest of the hull faces' signed
// distances (<= 0 inside, minus the distance to the nearest face; flat faces). Used by the random starts' skin (the
// main blob keeps its own copy of this arithmetic). Empty when the cubes do not span a solid.
std::vector<double> carve_hull_field(const CarveSpace& S, const std::vector<char>& set, std::size_t* n_faces) {
#pragma clang fp contract(off)
  const double h = S.h;
  const VoxelGrid& g = *S.g;
  const int cx_ = S.nx + 1, cy_ = S.ny + 1, cz_ = S.nz + 1;
  const int kBig = std::numeric_limits<int>::max(), kSmall = std::numeric_limits<int>::min();
  std::vector<int> xl_lo(static_cast<std::size_t>(cy_) * cz_, kBig), xl_hi(static_cast<std::size_t>(cy_) * cz_, kSmall);
  std::vector<int> yl_lo(static_cast<std::size_t>(cx_) * cz_, kBig), yl_hi(static_cast<std::size_t>(cx_) * cz_, kSmall);
  std::vector<int> zl_lo(static_cast<std::size_t>(cx_) * cy_, kBig), zl_hi(static_cast<std::size_t>(cx_) * cy_, kSmall);
  for (std::size_t v = 0; v < S.n; ++v) {
    if (!set[v]) continue;
    int i, j, k;
    S.ijk(v, i, j, k);
    for (int d0 = 0; d0 <= 1; ++d0)
      for (int d1 = 0; d1 <= 1; ++d1) {
        const std::size_t X = static_cast<std::size_t>(k + d1) * cy_ + static_cast<std::size_t>(j + d0);
        xl_lo[X] = std::min(xl_lo[X], i);
        xl_hi[X] = std::max(xl_hi[X], i + 1);
        const std::size_t Y = static_cast<std::size_t>(k + d1) * cx_ + static_cast<std::size_t>(i + d0);
        yl_lo[Y] = std::min(yl_lo[Y], j);
        yl_hi[Y] = std::max(yl_hi[Y], j + 1);
        const std::size_t Z = static_cast<std::size_t>(j + d1) * cx_ + static_cast<std::size_t>(i + d0);
        zl_lo[Z] = std::min(zl_lo[Z], k);
        zl_hi[Z] = std::max(zl_hi[Z], k + 1);
      }
  }
  std::vector<CarveIP> pts;
  auto end_of_yz = [&](int i, int j, int k) {
    const std::size_t Y = static_cast<std::size_t>(k) * cx_ + static_cast<std::size_t>(i);
    const std::size_t Z = static_cast<std::size_t>(j) * cx_ + static_cast<std::size_t>(i);
    return (j == yl_lo[Y] || j == yl_hi[Y]) && (k == zl_lo[Z] || k == zl_hi[Z]);
  };
  for (int k = 0; k < cz_; ++k)
    for (int j = 0; j < cy_; ++j) {
      const std::size_t X = static_cast<std::size_t>(k) * cy_ + static_cast<std::size_t>(j);
      if (xl_lo[X] > xl_hi[X]) continue;
      if (end_of_yz(xl_lo[X], j, k)) pts.push_back({xl_lo[X], j, k});
      if (xl_hi[X] != xl_lo[X] && end_of_yz(xl_hi[X], j, k)) pts.push_back({xl_hi[X], j, k});
    }
  const std::vector<std::array<int, 3>> tri = carve_hull(pts);
  if (n_faces) *n_faces = tri.size();
  std::vector<double> fh;
  if (tri.empty()) return fh;
  struct Plane { double nx, ny, nz, b; };
  std::vector<Plane> pl;
  for (const auto& t : tri) {
    const CarveIP& A = pts[t[0]];
    const CarveIP& B = pts[t[1]];
    const CarveIP& C = pts[t[2]];
    const long long ux = B.x - A.x, uy = B.y - A.y, uz = B.z - A.z, vx = C.x - A.x, vy = C.y - A.y, vz = C.z - A.z;
    const double cx = static_cast<double>(uy * vz - uz * vy), cy = static_cast<double>(uz * vx - ux * vz),
                 cz = static_cast<double>(ux * vy - uy * vx);
    const double len = std::sqrt(cx * cx + cy * cy + cz * cz);
    Plane P{cx / len, cy / len, cz / len, 0.0};
    const double ax = g.origin.x + static_cast<double>(A.x) * h, ay = g.origin.y + static_cast<double>(A.y) * h,
                 az = g.origin.z + static_cast<double>(A.z) * h;
    P.b = -(P.nx * ax + P.ny * ay + P.nz * az);
    pl.push_back(P);
  }
  fh.assign(S.n, 0.0);
  for (std::size_t v = 0; v < S.n; ++v) {
    const Vec3 c = S.cen(v);
    double mx = -std::numeric_limits<double>::infinity();
    for (const Plane& P : pl) mx = std::max(mx, c.x * P.nx + c.y * P.ny + c.z * P.nz + P.b);
    fh[v] = mx;
  }
  return fh;
}

// ── SEEDS 1 AND UP: A RANDOM LIQUID START (set Wb), made on the start grid ────────────────────────────────
struct CarveWb {
  std::vector<double> f;  // the field in mm on the start grid
  std::string json;
};
constexpr double kCarveBlobClip = 3.0;  // the blob's field is kept distance-like within this many cubes of its skin
constexpr double kCarveFilletCubes = 2.0;  // the fillet joining the skin to his coated parts, in job-grid cubes
constexpr double kCarveRampCubes = 2.0;    // a random start's written fill: the ramp's width, in cubes (see below)

// The skin: kept cubes with a face on open liquid space (allowed, not kept), in index order.
std::vector<std::size_t> carve_skin(const CarveSpace& S) {
  std::vector<std::size_t> skin;
  for (std::size_t v = 0; v < S.n; ++v) {
    if (!S.kept[v]) continue;
    int i, j, k;
    S.ijk(v, i, j, k);
    const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
    bool open = false;
    for (const auto& d : nb) {
      const int a = i + d[0], b = j + d[1], c = k + d[2];
      if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
      const std::size_t w = S.at(a, b, c);
      open = open || (S.P[w] && !S.kept[w]);
    }
    if (open) skin.push_back(v);
  }
  return skin;
}

// Seed s's start spot (a skin cube): seed 1 a random skin cube; each next seed a random skin cube among the
// 10 % farthest from the earlier seeds' spots (numpy's linear quantile). The spots of seeds 1 .. s - 1 are
// replayed (each draws from its own stream), so any seed can be made on its own.
std::size_t carve_spot(const CarveSpace& S, const std::vector<std::size_t>& skin, int seed) {
  std::vector<Vec3> prev;
  std::size_t spot = 0;
  for (int s = 1; s <= seed; ++s) {
    CarveRng rng(static_cast<std::uint64_t>(s), kStreamSpot);
    std::vector<std::size_t> cand;
    if (prev.empty()) {
      cand = skin;
    } else {
      std::vector<double> dmin(skin.size());
      for (std::size_t q = 0; q < skin.size(); ++q) {
        const Vec3 c = S.cen(skin[q]);
        double m = std::numeric_limits<double>::infinity();
        for (const Vec3& p : prev)
          m = std::min(m, std::sqrt((c.x - p.x) * (c.x - p.x) + (c.y - p.y) * (c.y - p.y) + (c.z - p.z) * (c.z - p.z)));
        dmin[q] = m;
      }
      std::vector<double> srt = dmin;
      std::sort(srt.begin(), srt.end());
      const double pos = 0.9 * static_cast<double>(srt.size() - 1);
      const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
      const std::size_t hi = std::min(lo + 1, srt.size() - 1);
      const double thr = srt[lo] + (pos - static_cast<double>(lo)) * (srt[hi] - srt[lo]);
      for (std::size_t q = 0; q < skin.size(); ++q)
        if (dmin[q] >= thr) cand.push_back(skin[q]);
    }
    spot = cand[rng.below(cand.size())];
    prev.push_back(S.cen(spot));
  }
  return spot;
}

// A random start on the start grid S. coat_mm: his parts' coat, one cube of the JOB grid. coat_field: when the job
// runs on another grid, his parts' coat as the job grid draws it (the job's own distance to its kept cubes less
// half a cube and the coat, sampled at S's cube centres), so the start's coat and the job's are one surface; null
// when S is the job's grid.
CarveWb carve_wb(const CarveSpace& S, int seed, double coat_mm, const std::vector<double>* coat_field) {
#pragma clang fp contract(off)
  const auto t0 = std::chrono::steady_clock::now();
  const double h = S.h;
  const double inf = std::numeric_limits<double>::infinity();
  CarveWb out;
  // The recipe (wander_start.py), in the start grid's cubes.
  const double kTerrainSigma = 3.0, kContrast = 1.5, kWiden = 0.25, kDt = 0.1;
  // 1. THE START SPOT.
  const std::vector<std::size_t> skin = carve_skin(S);
  if (skin.empty()) throw JobError("carve: a random start: the kept parts have no face on open space");
  const std::size_t s0 = carve_spot(S, skin, seed);
  // 2. THE NETWORK, grown only from its own body, on a seeded random terrain.
  CarveRng rt(static_cast<std::uint64_t>(seed), kStreamTerrain);
  const std::vector<double> z = carve_smooth_noise(S, rt, kTerrainSigma);
  std::vector<double> cost(S.n);
  for (std::size_t v = 0; v < S.n; ++v) cost[v] = std::exp(kContrast * z[v]);
  std::vector<char> Pf(S.n, 0);  // where routes crawl: open space, and the start spot
  for (std::size_t v = 0; v < S.n; ++v) Pf[v] = S.P[v] && !S.kept[v];
  Pf[s0] = 1;
  // The pieces: every face-joined piece of every kept part, in raster order within each part.
  std::vector<std::vector<std::size_t>> pieces;
  {
    std::vector<char> seen(S.n, 0);
    for (const auto& isl : S.islands) {
      std::vector<std::size_t> sorted = isl;
      std::sort(sorted.begin(), sorted.end());
      std::vector<char> inisl(S.n, 0);
      for (std::size_t v : isl) inisl[v] = 1;
      for (std::size_t v : sorted) {
        if (seen[v]) continue;
        std::vector<char> R = carve_flood6(S, inisl, {v});
        std::vector<std::size_t> pc;
        for (std::size_t w : sorted)
          if (R[w]) { pc.push_back(w); seen[w] = 1; }
        pieces.push_back(std::move(pc));
      }
    }
  }
  const int NQ = static_cast<int>(pieces.size());
  // Each piece is fed on from the route cubes touching it (face, edge or corner).
  std::vector<std::vector<std::size_t>> pcs(NQ);
  std::vector<int> piece_of(S.n, -1);
  for (int q = 0; q < NQ; ++q)
    for (std::size_t v : pieces[q]) piece_of[v] = q;
  for (int q = 0; q < NQ; ++q) {
    std::vector<char> mark(S.n, 0);
    for (std::size_t v : pieces[q]) {
      int i, j, k;
      S.ijk(v, i, j, k);
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int a = i + di, b = j + dj, c = k + dk;
            if (a < 0 || b < 0 || c < 0 || a >= S.nx || b >= S.ny || c >= S.nz) continue;
            const std::size_t w = S.at(a, b, c);
            if (Pf[w] && piece_of[w] != q) mark[w] = 1;
          }
    }
    for (std::size_t v = 0; v < S.n; ++v)
      if (mark[v]) pcs[q].push_back(v);
  }
  const int q0 = piece_of[s0];
  CarveRng ro(static_cast<std::uint64_t>(seed), kStreamOrder);
  std::vector<int> perm(NQ);
  for (int q = 0; q < NQ; ++q) perm[q] = q;
  for (int q = NQ - 1; q > 0; --q) std::swap(perm[q], perm[ro.below(static_cast<std::size_t>(q) + 1)]);
  std::vector<char> reached(NQ, 0), in_body(S.n, 0);
  reached[q0] = 1;
  std::vector<std::size_t> body{s0};
  in_body[s0] = 1;
  std::vector<char> route_cubes(S.n, 0);
  std::vector<std::vector<std::size_t>> routes;
  int unreached = 0, enclosed = 0;
  std::vector<double> d;
  std::vector<std::int64_t> pr;
  for (int q : perm) {
    if (q == q0 || reached[q]) continue;
    if (pcs[q].empty()) { reached[q] = 1; ++enclosed; continue; }  // no open cube touches it
    // The waypoint: a random open cube in the box spanned by the piece's feed cubes and the body cube
    // nearest their centre, widened by a quarter of its size and one cube; one the body can reach.
    Vec3 c{0, 0, 0};
    Vec3 lo{inf, inf, inf}, hi{-inf, -inf, -inf};
    for (std::size_t v : pcs[q]) {
      const Vec3 p = S.cen(v);
      c.x += p.x; c.y += p.y; c.z += p.z;
      lo = Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
      hi = Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const double cm = static_cast<double>(pcs[q].size());
    c = Vec3{c.x / cm, c.y / cm, c.z / cm};
    std::size_t near = body.front();
    double nd = inf;
    for (std::size_t v : body) {
      const Vec3 p = S.cen(v);
      const double dd = (p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y) + (p.z - c.z) * (p.z - c.z);
      if (dd < nd) { nd = dd; near = v; }
    }
    const Vec3 pn = S.cen(near);
    lo = Vec3{std::min(lo.x, pn.x), std::min(lo.y, pn.y), std::min(lo.z, pn.z)};
    hi = Vec3{std::max(hi.x, pn.x), std::max(hi.y, pn.y), std::max(hi.z, pn.z)};
    const Vec3 pad{kWiden * (hi.x - lo.x) + h, kWiden * (hi.y - lo.y) + h, kWiden * (hi.z - lo.z) + h};
    // Where the body can reach (once per piece, from every body cube).
    std::vector<std::pair<std::size_t, double>> src;
    for (std::size_t v : body) src.push_back({v, 0.0});
    std::vector<double> dbody;
    std::vector<std::int64_t> pbody;
    carve_dijkstra(S, Pf, &cost, src, inf, nullptr, dbody, &pbody);
    std::vector<std::size_t> inbox;
    for (std::size_t v = 0; v < S.n; ++v) {
      if (!Pf[v] || !std::isfinite(dbody[v])) continue;
      const Vec3 p = S.cen(v);
      if (p.x >= lo.x - pad.x && p.x <= hi.x + pad.x && p.y >= lo.y - pad.y && p.y <= hi.y + pad.y &&
          p.z >= lo.z - pad.z && p.z <= hi.z + pad.z)
        inbox.push_back(v);
    }
    bool fed = false;
    for (std::size_t v : pcs[q]) fed = fed || std::isfinite(dbody[v]);
    if (inbox.empty() || !fed) { ++unreached; continue; }  // the body cannot reach it through open space
    const std::size_t wp = inbox[ro.below(inbox.size())];
    // p1: body -> waypoint; p2: waypoint -> the piece; then the cheapest way from the body to the piece
    // through those cubes only (a spur out and back is dropped).
    std::vector<char> ns(S.n, 0), feed(S.n, 0);
    for (std::size_t v : body) ns[v] = 1;
    for (std::size_t v : pcs[q]) { ns[v] = 1; feed[v] = 1; }
    for (std::int64_t u = static_cast<std::int64_t>(wp); u >= 0; u = pbody[static_cast<std::size_t>(u)]) ns[u] = 1;
    {
      std::vector<char> stop = feed;
      const std::int64_t t = carve_dijkstra(S, Pf, &cost, {{wp, 0.0}}, inf, &stop, d, &pr);
      if (t < 0) { ++unreached; continue; }
      for (std::int64_t u = t; u >= 0; u = pr[static_cast<std::size_t>(u)]) ns[u] = 1;
    }
    const std::int64_t t = carve_dijkstra(S, ns, &cost, src, inf, &feed, d, &pr);
    if (t < 0) { ++unreached; continue; }
    std::vector<std::size_t> seg;
    for (std::int64_t u = t; u >= 0; u = pr[static_cast<std::size_t>(u)]) seg.push_back(static_cast<std::size_t>(u));
    std::vector<std::size_t> segk;
    std::vector<char> inseg(S.n, 0);
    for (std::size_t v : seg) {
      inseg[v] = 1;
      if (!S.kept[v]) segk.push_back(v);
    }
    for (std::size_t v : segk) {
      route_cubes[v] = 1;
      if (!in_body[v]) { in_body[v] = 1; body.push_back(v); }
    }
    routes.push_back(segk);
    for (int zq = 0; zq < NQ; ++zq) {
      if (reached[zq]) continue;
      bool touch = zq == q;
      for (std::size_t v : pcs[zq]) touch = touch || inseg[v];
      if (touch) reached[zq] = 1;
    }
  }
  // 2b. THE LOAD ROUTES (his 12-12 recipe): seeded random routes from the LOAD to the ANCHORS through the open
  // space, even when both sit on one kept part (the joining routes above only join SEPARATE pieces). Each route
  // runs from a load cube to an anchor cube (spread picks): its anchor end is the open cube by the anchor's part
  // nearest the anchor cube; its load end is an open cube by the load where the load leaves toward that anchor end
  // (the least straight distance from the load cube plus distance through the open space to the anchor end);
  // between them, through a random waypoint on the same random terrain.
  const int kLoadRoutes = 4;
  const double kSpreadShare = 0.5;
  const double kLoadWiden = 0.25;
  std::vector<char> Po(S.n, 0);  // the open space: allowed, not kept
  for (std::size_t v = 0; v < S.n; ++v) Po[v] = S.P[v] && !S.kept[v];
  std::vector<std::size_t> load_c, anch_c;
  for (std::size_t v = 0; v < S.n; ++v) {
    if (!S.kept[v]) continue;
    if (S.g->tags[v] == VoxelTag::Load) load_c.push_back(v);
    if (S.g->tags[v] == VoxelTag::Fixture) anch_c.push_back(v);
  }
  std::map<int, std::vector<std::size_t>> feeds;  // a kept part's feed: the open cubes touching it (26 neighbours)
  auto feed_of = [&](int t) -> const std::vector<std::size_t>& {
    auto it = feeds.find(t);
    if (it != feeds.end()) return it->second;
    std::vector<char> mark(S.n, 0);
    for (std::size_t v : S.islands[t]) {
      int i, j, k;
      S.ijk(v, i, j, k);
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int a = i + di, bb = j + dj, c = k + dk;
            if (a < 0 || bb < 0 || c < 0 || a >= S.nx || bb >= S.ny || c >= S.nz) continue;
            const std::size_t w = S.at(a, bb, c);
            if (Po[w]) mark[w] = 1;
          }
    }
    std::vector<std::size_t> fv;
    for (std::size_t v = 0; v < S.n; ++v)
      if (mark[v]) fv.push_back(v);
    return feeds.emplace(t, std::move(fv)).first->second;
  };
  auto dist3 = [&](std::size_t u, std::size_t v) {
    const Vec3 p = S.cen(u), q = S.cen(v);
    return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z));
  };
  CarveRng rl(static_cast<std::uint64_t>(seed), kStreamLoad);
  std::vector<Vec3> prev_l, prev_a;
  int load_routes = 0, load_skipped = 0;
  double span_sum = 0.0;
  // The first route leaves from the far end of the load (a random load cube among the 10 % farthest from the
  // anchors), so the load path always reaches the whole load; the next ones spread from it.
  std::vector<double> d_anch;
  if (!load_c.empty() && !anch_c.empty()) {
    std::vector<char> am(S.n, 0);
    for (std::size_t v : anch_c) am[v] = 1;
    d_anch = carve_edt(S, am);
  }
  for (int r = 0; r < kLoadRoutes && !load_c.empty() && !anch_c.empty(); ++r) {
    std::size_t lc = 0;
    if (r == 0) {
      std::vector<double> dd;
      for (std::size_t v : load_c) dd.push_back(d_anch[v]);
      std::vector<double> srt = dd;
      std::sort(srt.begin(), srt.end());
      const double thr = srt[static_cast<std::size_t>(std::floor(0.9 * static_cast<double>(srt.size() - 1)))];
      std::vector<std::size_t> far;
      for (std::size_t q = 0; q < load_c.size(); ++q)
        if (dd[q] >= thr) far.push_back(load_c[q]);
      lc = far[rl.below(far.size())];
      prev_l.push_back(S.cen(lc));
    } else {
      lc = carve_spread_pick(S, load_c, prev_l, rl, kSpreadShare);
    }
    const std::size_t ac = carve_spread_pick(S, anch_c, prev_a, rl, kSpreadShare);
    const std::vector<std::size_t>& fa = feed_of(S.part[ac]);
    const std::vector<std::size_t>& fl = feed_of(S.part[lc]);
    if (fa.empty() || fl.empty()) { ++load_skipped; continue; }
    std::size_t ea = fa[0];
    double best = inf;
    for (std::size_t e : fa) {
      const double dd = dist3(ac, e);
      if (dd < best) { best = dd; ea = e; }
    }
    std::vector<double> dA;
    carve_dijkstra(S, Po, nullptr, {{ea, 0.0}}, inf, nullptr, dA, nullptr);
    // The load end: an open cube right by the load cube (within its own depth in its part plus one cube; a load end
    // anywhere on the part would always be the anchor end itself on a one-piece part, and one farther off would
    // leave the far end of the load bare), and of those the one leading toward the anchor end.
    double dl = inf;
    for (std::size_t e : fl) dl = std::min(dl, dist3(lc, e));
    std::size_t el = S.n;
    best = inf;
    for (std::size_t e : fl) {
      if (!std::isfinite(dA[e]) || dist3(lc, e) > dl + h) continue;
      const double dd = dA[e];
      if (dd < best) { best = dd; el = e; }
    }
    if (el == S.n || el == ea) { ++load_skipped; continue; }
    // The waypoint: a random open cube the anchor end reaches, in the box spanned by the two ends widened by a
    // share of its size and one cube.
    const Vec3 pl = S.cen(el), pa = S.cen(ea);
    const Vec3 lo{std::min(pl.x, pa.x), std::min(pl.y, pa.y), std::min(pl.z, pa.z)};
    const Vec3 hi{std::max(pl.x, pa.x), std::max(pl.y, pa.y), std::max(pl.z, pa.z)};
    const Vec3 pad{kLoadWiden * (hi.x - lo.x) + h, kLoadWiden * (hi.y - lo.y) + h, kLoadWiden * (hi.z - lo.z) + h};
    std::vector<std::size_t> inbox;
    for (std::size_t v = 0; v < S.n; ++v) {
      if (!Po[v] || !std::isfinite(dA[v])) continue;
      const Vec3 p = S.cen(v);
      if (p.x >= lo.x - pad.x && p.x <= hi.x + pad.x && p.y >= lo.y - pad.y && p.y <= hi.y + pad.y &&
          p.z >= lo.z - pad.z && p.z <= hi.z + pad.z)
        inbox.push_back(v);
    }
    if (inbox.empty()) { ++load_skipped; continue; }
    const std::size_t wp = inbox[rl.below(inbox.size())];
    std::vector<char> ns(S.n, 0), stop(S.n, 0);
    ns[el] = ns[ea] = ns[wp] = 1;
    stop[wp] = 1;
    std::int64_t t = carve_dijkstra(S, Po, &cost, {{el, 0.0}}, inf, &stop, d, &pr);
    if (t < 0) { ++load_skipped; continue; }
    for (std::int64_t u = t; u >= 0; u = pr[static_cast<std::size_t>(u)]) ns[u] = 1;
    stop[wp] = 0;
    stop[ea] = 1;
    t = carve_dijkstra(S, Po, &cost, {{wp, 0.0}}, inf, &stop, d, &pr);
    if (t < 0) { ++load_skipped; continue; }
    for (std::int64_t u = t; u >= 0; u = pr[static_cast<std::size_t>(u)]) ns[u] = 1;
    t = carve_dijkstra(S, ns, &cost, {{el, 0.0}}, inf, &stop, d, &pr);  // a spur out and back is dropped
    if (t < 0) { ++load_skipped; continue; }
    std::vector<std::size_t> seg;
    for (std::int64_t u = t; u >= 0; u = pr[static_cast<std::size_t>(u)]) {
      seg.push_back(static_cast<std::size_t>(u));
      route_cubes[static_cast<std::size_t>(u)] = 1;
    }
    routes.push_back(std::move(seg));
    ++load_routes;
    span_sum += dist3(el, ea);
  }
  std::size_t n_route = 0;
  for (char x : route_cubes) n_route += x ? 1 : 0;
  // 3. THE WRAP (his ruling 12-12: "Random start should thicken up by A" = shrink-wrap, with the flat coat; no
  // weight target). THE FRAME: every route swollen into a tube (a share of the load path's span, times a seeded
  // low-frequency field, so each seed is its own shape; measured through the open space only, and only as far as the
  // route can see past his parts) and his parts themselves. THE SKIN: pulled taut over the frame (step 3b), with his
  // parts' flat coat one job-grid cube thick (their faces pushed out one cube, still straight, as the main blob's).
  const double kSwellShare = 0.2;  // his 12-13 ask "less of an expansion": 0.3 before the bites
  const double kVar = 0.3, kVarSigma = 0.3;
  const int kSettleSteps = 150;
  double span = load_routes > 0 ? span_sum / load_routes : 0.0;
  Vec3 klo{inf, inf, inf}, khi{-inf, -inf, -inf};
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.kept[v]) {
      const Vec3 p = S.cen(v);
      klo = Vec3{std::min(klo.x, p.x), std::min(klo.y, p.y), std::min(klo.z, p.z)};
      khi = Vec3{std::max(khi.x, p.x), std::max(khi.y, p.y), std::max(khi.z, p.z)};
    }
  const double half_diag = 0.5 * std::sqrt((khi.x - klo.x) * (khi.x - klo.x) + (khi.y - klo.y) * (khi.y - klo.y) +
                                           (khi.z - klo.z) * (khi.z - klo.z));
  if (!(span > 0.0)) span = half_diag;  // no load route: half his parts' bounding-box diagonal
  const double R0 = kSwellShare * span;
  const double sig_cubes = std::max(1.0, kVarSigma * span / h);
  CarveRng rs(static_cast<std::uint64_t>(seed), kStreamSwell);
  const std::vector<double> zs = carve_smooth_noise(S, rs, sig_cubes);
  std::vector<double> swell(S.n);
  double RM = 0.0, sw_min = inf, sw_max = 0.0;
  for (std::size_t v = 0; v < S.n; ++v) {
    swell[v] = R0 * std::clamp(std::exp(kVar * zs[v]), 0.35, 2.5);
    RM = std::max(RM, swell[v]);
  }
  // The tubes: m1 = each cube's distance to the nearest route minus that route's swell (through the open space; in
  // his parts' shadow, seen from the route cube whose swell reached it, a cube stays dry).
  std::vector<const std::vector<std::size_t>*> drops;
  for (const auto& r : routes)
    if (!r.empty()) drops.push_back(&r);
  const double lim = 2 * RM + 4 * h;
  std::vector<double> m1(S.n, inf);
  std::vector<std::int32_t> droot;
  std::vector<char> dry(S.n, 0);
  for (const auto* dv : drops) {
    std::vector<std::pair<std::size_t, double>> src;
    for (std::size_t v : *dv)
      if (S.P[v]) {
        src.push_back({v, RM - swell[v] + 1e-9});
        sw_min = std::min(sw_min, swell[v]);
        sw_max = std::max(sw_max, swell[v]);
      }
    carve_dijkstra_root(S, Po, src, lim, d, droot);
    for (std::size_t v = 0; v < S.n; ++v) {
      if (!std::isfinite(d[v])) continue;
      const double gl = d[v] - RM;
      if (gl >= m1[v]) continue;
      if (gl < 4 * h && carve_hidden(S, src[static_cast<std::size_t>(droot[v])].first, v)) {
        dry[v] = 1;
        continue;
      }
      m1[v] = gl;
    }
  }
  std::size_t n_hidden = 0;
  for (std::size_t v = 0; v < S.n; ++v) n_hidden += (dry[v] && !(m1[v] < 4 * h)) ? 1 : 0;
  // The coat: his parts' own distance (through the allowed space, from the kept cubes' faces) less one job-grid cube;
  // the job grid's own when the job runs on another grid (coat_field). Measured far enough out for the fillet below.
  const double fillet_mm = kCarveFilletCubes * coat_mm;
  std::vector<double> fk(S.n);
  if (coat_field) {
    fk = *coat_field;
  } else {
    std::vector<std::pair<std::size_t, double>> ksrc;
    for (std::size_t v = 0; v < S.n; ++v)
      if (S.kept[v]) ksrc.push_back({v, 0.0});
    std::vector<double> dk;
    const std::vector<char> every(S.n, 1);  // the coat is measured through keep-outs too: they cut it afterwards
    carve_dijkstra(S, every, nullptr, ksrc, coat_mm + fillet_mm + (kCarveBlobClip + 2) * h, nullptr, dk, nullptr);
    for (std::size_t v = 0; v < S.n; ++v) fk[v] = std::isfinite(dk[v]) ? dk[v] - 0.5 * h - coat_mm : inf;
  }
  // 3b. THE SKIN (his choice 12-13, "Go with C", bitten below: "Go ahead with D"): taut, like shrink-wrap pulled
  // over the routes: the convex hull of every route's tube. A taut skin has no pockets, no lone arms and no holes,
  // and it reaches the far end of every route; the routes and their swell, different for every seed, give each seed
  // its own shape.
  // 3c. ONE LIQUID: the skin and his parts with their flat coat (one job-grid cube) are joined as one liquid, by
  // a round fillet of kCarveFilletCubes job-grid cubes (the rolling-ball union of the two distance fields: it rounds
  // every inside corner where they meet), and then closed by a ball of the same size: every gap between them that
  // the ball cannot enter is filled. The skin meets his parts only where a route does; elsewhere its flat face runs
  // past them at a shallow angle or alongside them, and a plain union left long thin slots there. Cut by the
  // allowed space: the box walls and the keep-outs cut it flat.
  std::vector<char> frame(S.n, 0);
  for (std::size_t v = 0; v < S.n; ++v) frame[v] = S.P[v] && m1[v] <= 0.0;
  std::size_t hull_faces = 0;
  std::vector<double> fh = carve_hull_field(S, frame, &hull_faces);
  if (fh.empty()) fh.assign(S.n, inf);
  // 3b'. THE BITES (his ask 12-13: "less of an expansion. There should be some areas with less mass ... if all the
  // shapes are similar, or have enough mass in every spot, then it removes the purpose"): the hull is pulled in by
  // a seeded smooth random depth. Where the seed's field is low the hull stays full; where it is high the hull is
  // pulled in all the way (as deep as the hull is: only the tubes are left there); in between, part way. The
  // field's grain is the swell's (a share of the load-to-anchor span), so each seed thins its own few regions. By
  // rank inside the hull, so every seed is bitten alike in amount and differs in where: the kBiteKeep share of the
  // hull's open cubes where the field is lowest keeps its full depth, the kBiteAll share where it is highest is
  // bitten as deep as the hull is (down to the tubes), and the rest part way, in proportion.
  const double kBiteKeep = 1.0 / 3.0, kBiteAll = 1.0 / 3.0;
  double hull_depth = 0.0;
  for (std::size_t v = 0; v < S.n; ++v)
    if (S.P[v] && std::isfinite(fh[v])) hull_depth = std::max(hull_depth, -fh[v]);
  std::vector<double> bite(S.n, 0.0);
  double q_keep = 0.0, q_all = 0.0;
  {
    CarveRng rb(static_cast<std::uint64_t>(seed), kStreamBite);
    const std::vector<double> zb = carve_smooth_noise(S, rb, sig_cubes);
    std::vector<double> in;
    for (std::size_t v = 0; v < S.n; ++v)
      if (S.P[v] && !S.kept[v] && fh[v] < 0.0) in.push_back(zb[v]);
    if (in.size() >= 8) {
      const auto at = [&](double share) {
        const std::size_t r = std::min(in.size() - 1, static_cast<std::size_t>(share * static_cast<double>(in.size())));
        std::nth_element(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(r), in.end());
        return in[r];
      };
      q_keep = at(kBiteKeep);
      q_all = at(1.0 - kBiteAll);
      const double span_q = std::max(q_all - q_keep, 1e-9);
      for (std::size_t v = 0; v < S.n; ++v) bite[v] = hull_depth * std::clamp((zb[v] - q_keep) / span_q, 0.0, 1.0);
    }
  }
  // 3b''. THE WEBS (his 12-05 words: "It should be a single blob in different shapes. Not these branches that look
  // like it's about to crawl away!"). The bites know nothing of the tubes: where one was bitten as deep as the hull,
  // a tube running through it was left bare, standing free (a route's waypoint near the box's top arched it over
  // the body: a bare arm once the hull round it was bitten; two routes across an open corner: two bare bars). So
  // every route cube keeps a web: the straight line from it to the nearest cube of his parts, swollen by kWebShare
  // x that route cube's swell (half its tube's width); within the hull only, so a web never adds outside what the
  // hull holds. A tube is then only ever the edge of a wall that runs into his parts.
  const double kWebShare = 0.5;
  std::vector<double> web(S.n, inf);
  std::size_t n_web = 0;
  {
    std::vector<std::pair<std::size_t, double>> ksrc;
    for (std::size_t v = 0; v < S.n; ++v)
      if (S.kept[v]) ksrc.push_back({v, 0.0});
    if (!ksrc.empty()) {
      const std::vector<char> every(S.n, 1);
      std::vector<double> dkk;
      std::vector<std::int32_t> kroot;
      carve_dijkstra_root(S, every, ksrc, inf, dkk, kroot);  // each cube's nearest kept cube
      std::vector<double> wr(S.n, -1.0);  // the web's radius on its axis cubes (the largest asked there)
      for (const auto* dv : drops)
        for (std::size_t v : *dv) {
          if (!S.P[v] || kroot[v] < 0) continue;
          const double rw = kWebShare * swell[v];
          int i0, j0, k0, i1, j1, k1;
          S.ijk(v, i0, j0, k0);
          S.ijk(ksrc[static_cast<std::size_t>(kroot[v])].first, i1, j1, k1);
          const int m = 2 * std::max({std::abs(i1 - i0), std::abs(j1 - j0), std::abs(k1 - k0)});
          for (int t = 0; t <= m; ++t) {
            const double sh = m > 0 ? static_cast<double>(t) / m : 0.0;
            const std::size_t w = S.at(static_cast<int>(std::lround(i0 + sh * (i1 - i0))),
                                       static_cast<int>(std::lround(j0 + sh * (j1 - j0))),
                                       static_cast<int>(std::lround(k0 + sh * (k1 - k0))));
            wr[w] = std::max(wr[w], rw);
          }
        }
      const double RW = kWebShare * RM;
      std::vector<std::pair<std::size_t, double>> wsrc;
      for (std::size_t v = 0; v < S.n; ++v)
        if (wr[v] >= 0.0) wsrc.push_back({v, RW - wr[v] + 1e-9});
      std::vector<double> dw;
      carve_dijkstra(S, every, nullptr, wsrc, 2 * RW + 4 * h, nullptr, dw, nullptr);
      for (std::size_t v = 0; v < S.n; ++v)
        if (std::isfinite(dw[v])) web[v] = std::max(dw[v] - RW, fh[v]);  // within the hull only
    }
  }
  const double kClip = kCarveBlobClip;
  std::vector<double> fb(S.n), fj(S.n), f(S.n);  // fb: the skin alone; fj: joined
  std::size_t n_fillet = 0, n_closed = 0;
  for (std::size_t v = 0; v < S.n; ++v) {
    const double a = std::min({fh[v] + bite[v], m1[v], web[v]});  // the skin: the bitten hull, the tubes, the webs
    if (S.P[v] && !S.kept[v] && web[v] <= 0.0 && std::min(fh[v] + bite[v], m1[v]) > 0.0) ++n_web;
    const double c = std::isfinite(fk[v]) ? fk[v] : inf;  // his parts with their coat
    const double u = std::max(fillet_mm - a, 0.0), w = std::max(fillet_mm - c, 0.0);
    fb[v] = a;
    fj[v] = std::max(fillet_mm, std::min(a, c)) - std::sqrt(u * u + w * w);
    if (S.P[v] && !S.kept[v] && fj[v] <= 0.0 && a > 0.0 && c > 0.0) ++n_fillet;
  }
  {
    // The closing, on the cubes: the body grown by the ball (fj <= Rc), then shrunk by it again (Rc less the
    // distance to the nearest cube the growth did not reach; the box's outside is never reached). A cube's distance
    // to the nearest unreached cube CENTRE overstates the distance to the grown body's surface by up to one cube,
    // so one cube is given back (+h) and the ball made one cube larger (Rc = fillet + h): the closing then only
    // ever fills, and on a flat or bulging face it changes nothing (the value it offers is never below fj there).
    const double Rc = fillet_mm + h;
    const int pad = 2;
    const int px = S.nx + 2 * pad, py = S.ny + 2 * pad, pz = S.nz + 2 * pad;
    std::vector<char> out(static_cast<std::size_t>(px) * py * pz, 1);
    for (int k = 0; k < S.nz; ++k)
      for (int j = 0; j < S.ny; ++j)
        for (int i = 0; i < S.nx; ++i)
          out[(static_cast<std::size_t>(k + pad) * py + (j + pad)) * px + (i + pad)] = !(fj[S.at(i, j, k)] <= Rc);
    const std::vector<double> d_out = carve_edt_box(px, py, pz, out);
    for (int k = 0; k < S.nz; ++k)
      for (int j = 0; j < S.ny; ++j)
        for (int i = 0; i < S.nx; ++i) {
          const std::size_t v = S.at(i, j, k);
          if (S.kept[v]) continue;
          const double fc = Rc - d_out[(static_cast<std::size_t>(k + pad) * py + (j + pad)) * px + (i + pad)] * h + h;
          if (fc < fj[v]) {
            n_closed += (fc <= 0.0 && fj[v] > 0.0) ? 1 : 0;
            fj[v] = fc;
          }
        }
  }
  // THE CUT comes after the settle: the liquid settles whole, as if the box walls and keep-outs were not there,
  // and is then cut flat by them. Held half a cube out while it settled, a wall read as a convex edge to every face
  // meeting it: the liquid wore away from the walls (slivers beside keep-outs, a keep-out channel's walls worn open)
  // and that curvature, in the settle's volume term, pushed every face out (stripes along a slanted face, where the
  // walls were held at exactly half a cube). The checks, the share and the floating drop all read the cut fill.
  for (std::size_t v = 0; v < S.n; ++v) {
    double x = std::clamp(fj[v], -kClip * h, kClip * h);
    if (S.kept[v]) x = std::min(x, -0.5 * h);
    f[v] = x;
  }
  std::size_t dropped = carve_drop_floating(S, f);
  const double share_melt = carve_share_free(S, carve_fill_of(S, f));
  const bool pass_melt = carve_passes(S, f, 2);
  // 4. SURFACE TENSION: the settle (liquid at rest); it stops before a step that would break a check. The cubes
  // where his flat coat alone is the surface (the coat nearer than the skin, and the skin beyond the fillet's reach)
  // are his parts' coated faces: the liquid wets them but never moves them: they only ever gain liquid, and only in
  // an inside corner (fill_only). Frozen, they pinched the fillet as the skin's face moved (a tight crease the job
  // grid drew as steps); free, his coat's convex edges rounded off down to his part. Every other cube but his own
  // moves: the skin and the fillet, inside the allowed space and out.
  std::vector<char> moving(S.n, 0), coat_face(S.n, 0);
  for (std::size_t v = 0; v < S.n; ++v) {
    coat_face[v] = !S.kept[v] && std::isfinite(fk[v]) && fk[v] <= fb[v] && fb[v] >= fillet_mm;
    moving[v] = !S.kept[v] && !coat_face[v];
  }
  const CarveSettle st = carve_settle(S, f, kSettleSteps, kDt, true, [&](const std::vector<double>& nf) -> const char* {
    if (!carve_passes(S, nf, 2)) return "a step would break a check";
    return nullptr;
  }, &moving, true, &coat_face);
  for (std::size_t v = 0; v < S.n; ++v)
    if (!S.P[v]) f[v] = std::max(f[v], h);  // the cut: flat at the box walls and keep-outs
  std::size_t ko_cut = 0, ko_stuck = 0;
  const std::size_t ko_opened = carve_open_keepouts(S, f, &ko_cut, &ko_stuck);  // keep-outs stay reachable
  dropped += carve_drop_floating(S, f);
  const std::vector<char> B = carve_body(S, f);
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  const Vec3 sp = S.cen(s0);
  char b[2900];
  std::snprintf(b, sizeof(b),
                ", \"rule\": \"routes_blob\", \"start_cube\": %zu, \"start_point_mm\": [%.3f, %.3f, %.3f], \"start_part\": %d, "
                "\"skin_cubes\": %zu, \"pieces\": %d, \"pieces_unreached_by_routes\": %d, \"pieces_enclosed\": %d, "
                "\"load_routes\": %d, \"load_routes_skipped\": %d, \"load_span_mm\": %.3f, "
                "\"routes\": %zu, \"route_cubes\": %zu, \"route_mm\": %.1f, \"drops\": %zu, "
                "\"swell_mm\": %.3f, \"swell_mm_on_drops\": [%.3f, %.3f], \"swell_field_sigma_mm\": %.3f, "
                "\"skin\": \"the convex hull of the routes' tubes, bitten by a seeded depth\", \"hull_depth_mm\": %.3f, \"bite_keep_share\": %.3f, \"bite_all_share\": %.3f, \"web_share\": %.3f, \"web_cubes\": %zu, \"hull_faces\": %zu, \"coat_mm\": %.3f, \"fillet_mm\": %.3f, \"fillet_cubes\": %zu, \"closed_cubes\": %zu, \"cubes_left_dry_in_shadow\": %zu, \"share_after_melt\": %.6f, \"passes_after_melt\": %s, "
                "\"settle_steps_asked\": %d, \"settle_steps_done\": %d, \"settle_stopped\": \"%s\", \"settle_drift\": %.6f, "
                "\"keepouts_opened\": %zu, \"keepout_way_cubes\": %zu, \"keepouts_closed_in_by_his_part\": %zu, "
                "\"floating_voxels_dropped\": %zu, \"start_grid_one_body\": %s, \"start_grid_seconds\": %.2f",
                s0, sp.x, sp.y, sp.z, S.part[s0], skin.size(), NQ, unreached, enclosed, load_routes, load_skipped, span,
                routes.size(), n_route, static_cast<double>(n_route) * h, drops.size(), R0,
                sw_min, sw_max, sig_cubes * h, hull_depth, kBiteKeep, kBiteAll, kWebShare, n_web, hull_faces, coat_mm, fillet_mm, n_fillet, n_closed, n_hidden, share_melt, pass_melt ? "true" : "false", st.steps_asked,
                st.steps_done, st.stopped.c_str(), (st.share_after - st.share_before) / st.share_before, ko_opened,
                ko_cut, ko_stuck, dropped,
                carve_one_body(S, B) ? "true" : "false", secs);
  out.json = b;
  std::fprintf(stderr,
               "[carve] start: random seed %d on the start grid: starts at (%.1f, %.1f, %.1f) mm on kept part %d; "
               "%zu routes (%.0f mm; %d from the load to the anchors, span %.1f mm) to %d pieces (%d unreached by a "
               "route); swell %.1f mm (%.1f-%.1f on the drops), skin: the routes' hull (%zu faces), coat %.2f mm, fillet %.2f mm "
               "(%zu cubes; %zu closed); settle %d of %d steps (%s); %.1f s\n",
               seed, sp.x, sp.y, sp.z, S.part[s0], routes.size(), static_cast<double>(n_route) * h, load_routes, span,
               NQ, unreached, R0, sw_min, sw_max, hull_faces, coat_mm, fillet_mm, n_fillet, n_closed, st.steps_done, st.steps_asked, st.stopped.c_str(), secs);
  out.f = std::move(f);
  return out;
}

// A field on grid A sampled at grid B's cube centres (trilinear; beyond A's outer centres, A's edge values).
std::vector<double> carve_resample(const CarveSpace& A, const std::vector<double>& fa, const CarveSpace& B) {
#pragma clang fp contract(off)
  std::vector<double> out(B.n);
  const VoxelGrid& ga = *A.g;
  auto axis = [](double u, int m, int& i0, int& i1, double& t) {
    if (u <= 0.0) { i0 = i1 = 0; t = 0.0; return; }
    if (u >= m - 1) { i0 = i1 = m - 1; t = 0.0; return; }
    i0 = static_cast<int>(std::floor(u));
    i1 = std::min(i0 + 1, m - 1);
    t = u - i0;
  };
  for (std::size_t v = 0; v < B.n; ++v) {
    const Vec3 c = B.cen(v);
    int x0, x1, y0, y1, z0, z1;
    double tx, ty, tz;
    axis((c.x - ga.origin.x) / A.h - 0.5, A.nx, x0, x1, tx);
    axis((c.y - ga.origin.y) / A.h - 0.5, A.ny, y0, y1, ty);
    axis((c.z - ga.origin.z) / A.h - 0.5, A.nz, z0, z1, tz);
    auto F = [&](int i, int j, int k) { return fa[A.at(i, j, k)]; };
    const double c00 = F(x0, y0, z0) * (1 - tx) + F(x1, y0, z0) * tx;
    const double c10 = F(x0, y1, z0) * (1 - tx) + F(x1, y1, z0) * tx;
    const double c01 = F(x0, y0, z1) * (1 - tx) + F(x1, y0, z1) * tx;
    const double c11 = F(x0, y1, z1) * (1 - tx) + F(x1, y1, z1) * tx;
    const double c0 = c00 * (1 - ty) + c10 * ty;
    const double c1 = c01 * (1 - ty) + c11 * ty;
    out[v] = c0 * (1 - tz) + c1 * tz;
  }
  return out;
}

bool carve_same_grid(const VoxelGrid& a, const VoxelGrid& b) {
  return a.nx == b.nx && a.ny == b.ny && a.nz == b.nz && a.spacing == b.spacing && a.origin.x == b.origin.x &&
         a.origin.y == b.origin.y && a.origin.z == b.origin.z;
}

// ── THE START, on the job's grid: seed 0 the main blob, seeds 1 and up a random start ─────────────────────
// Returns the start's fill (one value per solve voxel, already rounded through float32 so a carve from the
// written start.fill.f32 is this carve) and writes start.json / start.fill.f32 (+ sidecar) / start.stl.
struct CarveStartResult {
  std::vector<double> fill;
  std::string json_path;
};

CarveStartResult carve_make_start(const JobDescription& job, const StepModel& model, bool model_is_mesh,
                                  const MaterialLibrary& materials, const VoxelGrid& G, const DesignMask& mask,
                                  const CarveOptions& opt, const std::string& out_dir) {
#pragma clang fp contract(off)
  const auto t0 = std::chrono::steady_clock::now();
  const CarveSpace S = carve_space(G, mask);
  if (!opt.dump_layout.empty()) {
    carve_write_layout(S, opt.dump_layout);
    std::fprintf(stderr, "[carve] layout written: %s (%zu kept parts, %zu allowed cubes)\n", opt.dump_layout.c_str(),
                 S.islands.size(), S.n_allowed);
  }
  if (S.n_kept == 0) throw JobError("carve: the start: the job has no kept cubes (anchors, loads or kept regions)");
  std::vector<double> f;
  std::string rec;
  char b[1024];
  std::snprintf(b, sizeof(b),
                "{\n  \"kind\": \"%s\", \"seed\": %d, \"grid\": {\"n\": [%d, %d, %d], \"h\": %.9f, \"origin\": [%.9f, %.9f, %.9f], "
                "\"resolution\": %d}, \"allowed_voxels\": %zu, \"kept_voxels\": %zu, \"kept_parts\": %zu",
                opt.start_seed == 0 ? "main_blob" : "random", opt.start_seed, G.nx, G.ny, G.nz, G.spacing, G.origin.x,
                G.origin.y, G.origin.z, job.resolution, S.n_allowed, S.n_kept, S.islands.size());
  rec = b;
  int grown_quarters = 0;
  if (opt.start_seed == 0) {
    // a preview on a coarser grid pushes the hull out one cube of the FINAL grid (its resolution_fallback, the chosen
    // Quality's): the cube size follows 1 / resolution (voxelize: the longest extent / resolution)
    const bool coarse_preview = opt.role == CarveRole::Preview && opt.resolution_fallback > job.resolution;
    const double push = coarse_preview ? G.spacing * job.resolution / opt.resolution_fallback : S.h;
    CarveStartMade m = carve_main_blob(S, opt.start_force_joined, push);
    f = std::move(m.f);
    rec += m.json;
  } else {
    // THE START GRID: the job's own setup at kCarveStartGrid. The job's own grid when it runs there.
    JobDescription jc = job;
    jc.resolution = kCarveStartGrid;
    std::optional<JobSetup> setup_c;
    std::optional<SolvedDesignDomain> domain_c;
    DesignMask mask_c;
    const VoxelGrid* gc = &G;
    const DesignMask* mc = &mask;
    std::string start_grid = "the job's own grid";
    if (job.resolution != kCarveStartGrid) {
      try {
        setup_c.emplace(build_job_setup(jc, model, model_is_mesh, materials));
        domain_c.emplace(resolve_design_domain(setup_c->grid, setup_c->bcs, setup_c->options));
        mask_c = design_domain_mask(*domain_c, setup_c->options);
        gc = &domain_c->grid;
        mc = &mask_c;
        start_grid = "the start grid (resolution " + std::to_string(kCarveStartGrid) + ")";
      } catch (const std::exception& e) {
        std::fprintf(stderr,
                     "[carve] start: the start grid (resolution %d) cannot be set up (%s); this start is made on the "
                     "job's own grid, so it is tied to this grid\n",
                     kCarveStartGrid, e.what());
      }
    }
    const CarveSpace SC = carve_space(*gc, *mc);
    if (SC.n_kept == 0) throw JobError("carve: the start grid has no kept cubes");
    // His parts' coat is one cube of THIS grid, drawn by this grid: the start grid voxelises his model again and
    // its kept cubes land up to half a job cube off this grid's, so the start takes this grid's coat (sampled at
    // its cube centres), and the start's coat and the job's are one surface.
    std::vector<double> coat_c;
    if (!carve_same_grid(*gc, G)) {
      const double reach = S.h + kCarveFilletCubes * S.h + (kCarveBlobClip + 2) * S.h;
      std::vector<std::pair<std::size_t, double>> ksrc;
      for (std::size_t v = 0; v < S.n; ++v)
        if (S.kept[v]) ksrc.push_back({v, 0.0});
      std::vector<double> dkj;
      const std::vector<char> every(S.n, 1);  // through keep-outs too, as the start grid's own (cut afterwards)
      carve_dijkstra(S, every, nullptr, ksrc, reach, nullptr, dkj, nullptr);
      std::vector<double> fkj(S.n);
      for (std::size_t v = 0; v < S.n; ++v) fkj[v] = (std::isfinite(dkj[v]) ? dkj[v] : reach + S.h) - 1.5 * S.h;
      coat_c = carve_resample(S, fkj, SC);
    }
    CarveWb w = carve_wb(SC, opt.start_seed, S.h, coat_c.empty() ? nullptr : &coat_c);
    rec += w.json;
    std::snprintf(b, sizeof(b),
                  ", \"made_on\": \"%s\", \"start_grid\": {\"n\": [%d, %d, %d], \"h\": %.9f, \"origin\": [%.9f, %.9f, %.9f], "
                  "\"resolution\": %d}",
                  start_grid.c_str(), gc->nx, gc->ny, gc->nz, gc->spacing, gc->origin.x, gc->origin.y, gc->origin.z,
                  gc == &G ? job.resolution : kCarveStartGrid);
    rec += b;
    // PUT ON THE JOB'S GRID: sampled in mm, then this grid's own kept cubes solid and keep-outs empty.
    std::vector<double> fj;
    if (carve_same_grid(*gc, G)) {
      fj = w.f;
    } else {
      // His parts' coat is already this grid's own (coat_c above). Each kept cube of the start grid takes its open
      // neighbours' values (layer by layer from the open side) before the sampling, so the start grid's kept cubes
      // never pull a value on the job grid (a job cube halfway between a start kept cube, -half a cube, and a bare
      // face cube, +half a cube, would read exactly 0: a skin through the sample point, and a file whose edges meet
      // three faces, which the check refuses).
      std::vector<double> fe = w.f;
      {
        std::vector<char> known(SC.n, 0);
        for (std::size_t v = 0; v < SC.n; ++v) known[v] = !SC.kept[v];
        for (bool grew = true; grew;) {
          grew = false;
          std::vector<std::pair<std::size_t, double>> add;
          for (std::size_t v = 0; v < SC.n; ++v) {
            if (known[v]) continue;
            int i, j, k;
            SC.ijk(v, i, j, k);
            double sum = 0.0;
            int cnt = 0;
            const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
            for (const auto& dd : nb) {
              const int a = i + dd[0], bb = j + dd[1], c = k + dd[2];
              if (a < 0 || bb < 0 || c < 0 || a >= SC.nx || bb >= SC.ny || c >= SC.nz) continue;
              const std::size_t u = SC.at(a, bb, c);
              if (known[u] && SC.P[u]) { sum += fe[u]; ++cnt; }
            }
            if (cnt > 0) add.push_back({v, sum / cnt});
          }
          for (const auto& q : add) { fe[q.first] = q.second; known[q.first] = 1; grew = true; }
        }
      }
      fj = carve_resample(SC, fe, S);
    }
    for (std::size_t v = 0; v < S.n; ++v) {
      if (!S.P[v]) fj[v] = S.h;
      if (S.kept[v]) fj[v] = std::min(fj[v], -0.5 * S.h);
    }
    // If the sampling left the kept cubes in more than one body, grow evenly a quarter cube at a time.
    std::vector<double> ft = fj;
    carve_drop_floating(S, ft);
    while (!carve_one_body(S, carve_body(S, ft)) && grown_quarters < 16) {
      ++grown_quarters;
      ft = fj;
      for (std::size_t v = 0; v < S.n; ++v)
        if (S.P[v] && !S.kept[v]) ft[v] -= 0.25 * S.h * grown_quarters;
      carve_drop_floating(S, ft);
    }
    if (grown_quarters > 0)
      std::fprintf(stderr, "[carve] start: on the job's grid the kept parts were joined only after growing the start by "
                           "%.2f cubes (%.2f mm)\n", 0.25 * grown_quarters, 0.25 * grown_quarters * S.h);
    // Keep-outs stay reachable on the job's own grid too (its keep-outs are its own voxels).
    std::size_t kj_cut = 0, kj_stuck = 0;
    const std::size_t kj_opened = carve_open_keepouts(S, ft, &kj_cut, &kj_stuck);
    if (kj_opened) carve_drop_floating(S, ft);
    {
      char kb[200];
      std::snprintf(kb, sizeof(kb), ", \"keepouts_opened_on_job_grid\": %zu, \"keepout_way_cubes_on_job_grid\": %zu",
                    kj_opened, kj_cut);
      rec += kb;
    }
    f = std::move(ft);
  }
  // THE CHECK on the job's grid, and the files. A random start's fill is written with a ramp kCarveRampCubes wide
  // (clamp(0.5 - f / (2h), 0, 1)): a ramp one cube wide stores the cubes next to a flat face that is slanted to the
  // grid as fully full or fully empty (the field changes by up to a whole cube from one cube to the next), and the
  // surface drawn through the file then wanders up to half a cube in from the face, in ridges along its slope. With
  // two cubes both ends of every cube edge that crosses the surface are inside the ramp, so the drawn surface is
  // where the field puts it, at any slope. The body (fill >= 0.5) is the same either way. The main blob keeps its
  // one-cube ramp (seed 0 is unchanged).
  std::vector<double> fl = carve_fill_of(S, f);
  if (opt.start_seed != 0)
    for (std::size_t v = 0; v < S.n; ++v)
      if (S.P[v] && !S.kept[v]) fl[v] = std::clamp(0.5 - f[v] / (kCarveRampCubes * S.h), 0.0, 1.0);
  const std::vector<char> B = carve_body(S, f);
  const bool one = carve_one_body(S, B);
  const std::size_t reached = carve_parts_reached(S, B);
  bool core2 = false;
  {
    std::vector<char> C = carve_open(S, B, 2);
    for (std::size_t v = 0; v < S.n; ++v) C[v] = C[v] || S.kept[v];
    core2 = one && carve_one_body(S, C);
  }
  const bool one26 = carve_one_body26(S, B);
  std::size_t body_vox = 0, keepout_filled = 0;
  for (std::size_t v = 0; v < S.n; ++v) {
    body_vox += B[v] ? 1 : 0;
    keepout_filled += (B[v] && !S.P[v]) ? 1 : 0;
  }
  CarveStartResult res;
  res.fill.resize(S.n);
  std::vector<float> f32(S.n);
  for (std::size_t v = 0; v < S.n; ++v) {
    f32[v] = static_cast<float>(fl[v]);
    res.fill[v] = static_cast<double>(f32[v]);
  }
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::snprintf(b, sizeof(b),
                ", \"grown_on_job_grid_cubes\": %.2f, \"fill_share_allowed\": %.6f, \"fill_share_free\": %.6f, "
                "\"design_share\": %.6f, \"body_voxels\": %zu, \"one_body\": %s, \"kept_parts_reached\": %zu, "
                "\"kept_voxels_cut_off_by_faces\": %zu, \"one_body_26\": %s, "
                "\"joined_through_2cube_core\": %s, \"keepout_voxels_filled\": %zu, \"seconds\": %.2f,\n"
                "  \"files\": {\"fill\": \"start.fill.f32\", \"stl\": \"start.stl\"}\n}\n",
                0.25 * grown_quarters, carve_share_allowed(S, fl), carve_share_free(S, fl),
                carve_active_fraction(G, mask, res.fill), body_vox, one ? "true" : "false", reached, S.n_cut,
                one26 ? "true" : "false", core2 ? "true" : "false", keepout_filled, secs);
  rec += b;
  std::error_code mk;
  std::filesystem::create_directories(out_dir, mk);
  const std::string fp = join_path(out_dir, "start.fill.f32");
  std::ofstream(fp, std::ios::binary)
      .write(reinterpret_cast<const char*>(f32.data()), static_cast<std::streamsize>(S.n * sizeof(float)));
  char side[256];
  std::snprintf(side, sizeof(side), "{\"origin\": [%.17g, %.17g, %.17g], \"h\": %.17g, \"n\": [%d, %d, %d]}\n", G.origin.x,
                G.origin.y, G.origin.z, G.spacing, G.nx, G.ny, G.nz);
  std::ofstream(fp + ".json") << side;
  write_stl_file(join_path(out_dir, "start.stl"), marching_cubes(G, res.fill, 0.5));
  res.json_path = join_path(out_dir, "start.json");
  std::ofstream(res.json_path) << rec;
  std::fprintf(stderr,
               "[carve] start: %s (seed %d) on the job's grid (%d x %d x %d at %.3f mm): fills %.4f of the allowed "
               "space; %s; %zu of %zu kept parts reached; joined through a 2-cube core %s; the carve's own joined rule "
               "(faces, edges, corners) %s; %.1f s\n",
               opt.start_seed == 0 ? "the main blob" : "a random liquid start", opt.start_seed, G.nx, G.ny, G.nz,
               G.spacing, carve_share_allowed(S, fl), one ? "ONE BODY holding every kept cube" : "NOT ONE BODY", reached,
               S.islands.size(), core2 ? "yes" : "no", one26 ? "joined" : "NOT JOINED", secs);
  if (S.n_cut > 0)
    std::fprintf(stderr,
                 "[carve] start: %zu kept cubes sit in a pocket of the allowed space that touches the rest only along an "
                 "edge or at a corner on this grid; no shape joins them face to face, so the face-joined checks leave "
                 "them out (the carve's own joined rule counts edges and corners)\n",
                 S.n_cut);
  return res;
}

}  // namespace
