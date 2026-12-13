// THE FINISH ON THE PICK (stage 7 step 12; carve.hpp carve_finish_job, the job mode `carve_finish`, B2). Included
// in run_job.cpp after to_carve.inc (it uses its setup, its check and its kept parts). The geometry is
// fine_finish.hpp's; this file finds the input, runs the passes in order, welds his drawn parts back (E1's chain),
// checks every kept part IN THE FILE, runs the full check and matches the grams.

namespace {

// ── THE FILE CHECK ON EVERY KEPT PART (his save fix, 12-03; the reviewer's ruling of 12-08) ─────────────────────
// The FILE is read, not the field: every kept part (a 26-joined island of kept cubes, carve_space's numbering)
// is PRESENT when at least half of its cube centres lie inside the file (filewhole.py's rule: a boss with its
// bolt clearance cut out reads 70-90 %, a lost one 0-10 %), and JOINED when those centres lie inside the file's
// one body that holds the most kept cubes. A body holding no kept cube falls off; it is shown, never refused by
// its share.
struct FinishPart {
  int id = 0;
  const char* kind = "kept";  // "anchor" (holds a screw / anchor area), "load", "kept" (a drawn face or keep region)
  std::size_t cubes = 0;
  Vec3 centre{}, lo{}, hi{};
  double share = 0.0;   // of its cube centres inside the file
  int body = -1;        // the file's body holding most of them (-1: none)
  bool present = false, joined = false;
  std::string put_back;  // the rejoin's note (empty: the step's file had it)
};
struct FinishLoose {
  double mm3 = 0.0;
  Vec3 centre{};
};
struct FinishFileCheck {
  std::vector<FinishPart> parts;
  std::vector<FinishLoose> loose;  // bodies holding no kept cube: what falls off
  int bodies = 0, shells = 0;
  long long anchors = 0, anchors_held = 0, loads = 0, loads_held = 0;  // the check's own "held" count, by the file
  WrittenAudit audit;
  bool all_present() const {
    for (const FinishPart& p : parts)
      if (!p.present) return false;
    return true;
  }
  bool all_joined() const {
    for (const FinishPart& p : parts)
      if (!p.joined) return false;
    return true;
  }
};

// The file's shells: triangles joined by shared vertices (the file as written: welded first).
std::vector<int> finish_shells(const TriangleMesh& m, int* count) {
  std::vector<int> par(m.vertices.size());
  std::iota(par.begin(), par.end(), 0);
  std::function<int(int)> find = [&](int x) {
    while (par[static_cast<std::size_t>(x)] != x) x = par[static_cast<std::size_t>(x)] = par[static_cast<std::size_t>(par[static_cast<std::size_t>(x)])];
    return x;
  };
  for (const auto& t : m.triangles) {
    const int a = find(t[0]), b = find(t[1]), c = find(t[2]);
    par[static_cast<std::size_t>(b)] = a;
    par[static_cast<std::size_t>(find(c))] = find(a);
  }
  std::vector<int> id(m.vertices.size(), -1), tri(m.triangles.size());
  int n = 0;
  for (std::size_t q = 0; q < m.triangles.size(); ++q) {
    const int r = find(m.triangles[q][0]);
    if (id[static_cast<std::size_t>(r)] < 0) id[static_cast<std::size_t>(r)] = n++;
    tri[q] = id[static_cast<std::size_t>(r)];
  }
  if (count) *count = n;
  return tri;
}

FinishFileCheck finish_file_check(const TriangleMesh& file_in, const VoxelGrid& G, const CarveSpace& CS) {
  FinishFileCheck fc;
  const TriangleMesh file = weld_as_written(file_in);
  fc.audit = audit_as_written(file);
  const std::size_t n = G.voxel_count();
  int ns = 0;
  const std::vector<int> shell = finish_shells(file, &ns);
  fc.shells = ns;
  // each shell's signed volume; the bodies are the shells with positive volume
  std::vector<double> vol(static_cast<std::size_t>(ns), 0.0);
  std::vector<Vec3> cen(static_cast<std::size_t>(ns), Vec3{0, 0, 0});
  for (std::size_t q = 0; q < file.triangles.size(); ++q) {
    const Vec3& a = file.vertices[static_cast<std::size_t>(file.triangles[q][0])];
    const Vec3& b = file.vertices[static_cast<std::size_t>(file.triangles[q][1])];
    const Vec3& c = file.vertices[static_cast<std::size_t>(file.triangles[q][2])];
    const double v = (a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x)) / 6.0;
    vol[static_cast<std::size_t>(shell[q])] += v;
    Vec3& ce = cen[static_cast<std::size_t>(shell[q])];
    ce.x += v * (a.x + b.x + c.x) / 4.0, ce.y += v * (a.y + b.y + c.y) / 4.0, ce.z += v * (a.z + b.z + c.z) / 4.0;
  }
  std::vector<int> body_of_shell(static_cast<std::size_t>(ns), -1);
  std::vector<int> body_shell;
  for (int s = 0; s < ns; ++s)
    if (vol[static_cast<std::size_t>(s)] > 0) body_of_shell[static_cast<std::size_t>(s)] = static_cast<int>(body_shell.size()), body_shell.push_back(s);
  fc.bodies = static_cast<int>(body_shell.size());
  // the file's cubes (centre inside, the check's own voxeliser), and per body
  std::vector<char> in_file(n, 0);
  {
    const VoxelGrid occ = voxelize_onto_grid(file, G);
    for (std::size_t v = 0; v < n; ++v) in_file[v] = occ.tags[v] != VoxelTag::Empty;
  }
  std::vector<int> body_of(n, -1);
  if (fc.bodies == 1) {
    for (std::size_t v = 0; v < n; ++v)
      if (in_file[v]) body_of[v] = 0;
  } else {
    for (int b = 0; b < fc.bodies; ++b) {
      TriangleMesh one;
      one.vertices = file.vertices;
      for (std::size_t q = 0; q < file.triangles.size(); ++q)
        if (shell[q] == body_shell[static_cast<std::size_t>(b)]) one.triangles.push_back(file.triangles[q]);
      const VoxelGrid occ = voxelize_onto_grid(one, G);
      for (std::size_t v = 0; v < n; ++v)
        if (in_file[v] && occ.tags[v] != VoxelTag::Empty && body_of[v] < 0) body_of[v] = b;
    }
  }
  // held, as the check's cube dump counts it: a Fixture / Load cube whose centre the file covers
  for (std::size_t v = 0; v < n; ++v) {
    if (G.tags[v] == VoxelTag::Fixture) fc.anchors += 1, fc.anchors_held += in_file[v] ? 1 : 0;
    if (G.tags[v] == VoxelTag::Load) fc.loads += 1, fc.loads_held += in_file[v] ? 1 : 0;
  }
  // every kept part
  std::vector<long long> kept_in(static_cast<std::size_t>(std::max(fc.bodies, 1)), 0);
  for (std::size_t v = 0; v < n; ++v)
    if (CS.kept[v] && body_of[v] >= 0) kept_in[static_cast<std::size_t>(body_of[v])] += 1;
  int main_body = -1;
  for (int b = 0; b < fc.bodies; ++b)
    if (main_body < 0 || kept_in[static_cast<std::size_t>(b)] > kept_in[static_cast<std::size_t>(main_body)]) main_body = b;
  std::vector<char> holds(static_cast<std::size_t>(std::max(fc.bodies, 1)), 0);
  for (std::size_t q = 0; q < CS.islands.size(); ++q) {
    const std::vector<std::size_t>& isl = CS.islands[q];
    FinishPart p;
    p.id = static_cast<int>(q);
    p.kind = CS.island_anchor[q] ? "anchor" : CS.island_load[q] ? "load" : "kept";
    p.cubes = isl.size();
    p.lo = Vec3{1e300, 1e300, 1e300}, p.hi = Vec3{-1e300, -1e300, -1e300};
    std::vector<long long> per(static_cast<std::size_t>(std::max(fc.bodies, 1)), 0);
    long long inside = 0;
    for (std::size_t v : isl) {
      const Vec3 c = CS.cen(v);
      p.centre.x += c.x, p.centre.y += c.y, p.centre.z += c.z;
      p.lo.x = std::min(p.lo.x, c.x - 0.5 * G.spacing), p.lo.y = std::min(p.lo.y, c.y - 0.5 * G.spacing),
      p.lo.z = std::min(p.lo.z, c.z - 0.5 * G.spacing);
      p.hi.x = std::max(p.hi.x, c.x + 0.5 * G.spacing), p.hi.y = std::max(p.hi.y, c.y + 0.5 * G.spacing),
      p.hi.z = std::max(p.hi.z, c.z + 0.5 * G.spacing);
      if (in_file[v]) ++inside;
      if (body_of[v] >= 0) per[static_cast<std::size_t>(body_of[v])] += 1;
    }
    const double nc = static_cast<double>(isl.size());
    p.centre.x /= nc, p.centre.y /= nc, p.centre.z /= nc;
    p.share = inside / nc;
    for (int b = 0; b < fc.bodies; ++b)
      if (per[static_cast<std::size_t>(b)] > 0 && (p.body < 0 || per[static_cast<std::size_t>(b)] > per[static_cast<std::size_t>(p.body)])) p.body = b;
    p.present = p.share >= 0.5;
    p.joined = p.present && p.body == main_body;
    if (p.body >= 0) holds[static_cast<std::size_t>(p.body)] = 1;
    fc.parts.push_back(p);
  }
  for (int b = 0; b < fc.bodies; ++b)
    if (!holds[static_cast<std::size_t>(b)]) {
      const int s = body_shell[static_cast<std::size_t>(b)];
      const double v = vol[static_cast<std::size_t>(s)];
      FinishLoose l;
      l.mm3 = v;
      l.centre = Vec3{cen[static_cast<std::size_t>(s)].x / v, cen[static_cast<std::size_t>(s)].y / v, cen[static_cast<std::size_t>(s)].z / v};
      fc.loose.push_back(l);
    }
  return fc;
}

// ── THE REJOIN (his save fix): a kept part the step's file lost or left apart, put back ─────────────────────────
// On the fine grid, each kept part's cells (its kept cubes) are looked for in the file's own pieces (the mesher's
// neighbours). A part under half there, or not in the piece holding the most kept cells, gets (a) his drawn part
// inside its own kept cubes, then, if it is still apart, (b) the step's own design (its saved fill, 0.5 level,
// on the fine grid) within 2, 4, 8, then 16 cubes of it, until it joins, then, if it is still apart, (c) the
// design's own edge and corner joins: the engine's printed bodies are cubes over 0.5 joined face, edge or corner
// (the carve's "kept parts all joined"), the file's 0.5 level only face to face; each edge or corner contact on the
// way from the part to the body becomes a rod one cube thick (half a cube's radius, between the two cubes'
// centres). Nothing is done to a part the file holds.
struct RejoinNote {
  int part = 0;
  std::string what;
};

std::vector<RejoinNote> finish_rejoin(fine::Field& p0, const fine::Space& S, const CarveSpace& CS,
                                      const TriangleMesh& drawn, const std::vector<double>& design) {
  const fine::Grid& Gf = S.G;
  const std::size_t N = Gf.size();
  std::vector<RejoinNote> notes;
  // the island of each fine cell (-1: not kept), and its kept cube (cube_f: worked out from the cell when it is read,
  // never stored: a whole-grid list of 8 bytes a cell was 0.27 GiB on the motor mount at 96; TOSurface 12-13, 362's
  // ruling on step 12b's memory)
  std::vector<int> isl_f(N, -1);
  auto cube_f = [&Gf, &CS](std::size_t c) {  // read only where isl_f >= 0: a cube on the solve grid
    const std::size_t nx = static_cast<std::size_t>(Gf.nx), ny = static_cast<std::size_t>(Gf.ny);
    const int i = static_cast<int>(c % nx), j = static_cast<int>((c / nx) % ny), k = static_cast<int>(c / (nx * ny));
    return CS.at(Gf.c0[0] + i / fine::kUp, Gf.c0[1] + j / fine::kUp, Gf.c0[2] + k / fine::kUp);
  };
  {
    std::vector<int> isl_c(CS.n, -1);
    for (std::size_t q = 0; q < CS.islands.size(); ++q)
      for (std::size_t v : CS.islands[q]) isl_c[v] = static_cast<int>(q);
    for (int k = 0; k < Gf.nz; ++k)
      for (int j = 0; j < Gf.ny; ++j)
        for (int i = 0; i < Gf.nx; ++i) {
          const int ci = Gf.c0[0] + i / fine::kUp, cj = Gf.c0[1] + j / fine::kUp, ck = Gf.c0[2] + k / fine::kUp;
          if (ci < 0 || cj < 0 || ck < 0 || ci >= CS.nx || cj >= CS.ny || ck >= CS.nz) continue;
          isl_f[Gf.at(i, j, k)] = isl_c[CS.at(ci, cj, ck)];
        }
  }
  const int NI = static_cast<int>(CS.islands.size());
  // STEP 12B: a part joined as a whole can still hold kept cubes whose material is apart from the body (a frame
  // moved from a coarser grid: a kept cube the coarse design did not reach is set solid on its own, a speck the wall
  // cut's hygiene then drops, and with it the anchor or load cube it held). Such a part is not joined either.
  std::vector<long long> stray(static_cast<std::size_t>(NI), 0);
  auto state = [&](std::vector<char>& ok, std::vector<char>& present) {
    fine::Mask in(N);
    for (std::size_t c = 0; c < N; ++c) in[c] = p0[c] < 0;
    int nl = 0;
    const std::vector<int> lab = fine::label_kuhn(in, Gf.nx, Gf.ny, Gf.nz, &nl);
    std::vector<long long> kept_in(static_cast<std::size_t>(nl) + 1, 0);
    std::vector<std::vector<long long>> per(static_cast<std::size_t>(NI), std::vector<long long>(static_cast<std::size_t>(nl) + 1, 0));
    std::vector<long long> tot(static_cast<std::size_t>(NI), 0);
    for (std::size_t c = 0; c < N; ++c) {
      if (isl_f[c] < 0) continue;
      tot[static_cast<std::size_t>(isl_f[c])] += 1;
      per[static_cast<std::size_t>(isl_f[c])][static_cast<std::size_t>(lab[c])] += 1;
      if (lab[c] > 0) kept_in[static_cast<std::size_t>(lab[c])] += 1;
    }
    int mainl = 0;
    for (int q = 1; q <= nl; ++q)
      if (mainl == 0 || kept_in[static_cast<std::size_t>(q)] > kept_in[static_cast<std::size_t>(mainl)]) mainl = q;
    std::vector<char> cube_mat(CS.n, 0), cube_main(CS.n, 0);
    for (std::size_t c = 0; c < N; ++c) {
      if (isl_f[c] < 0 || lab[c] == 0) continue;
      cube_mat[cube_f(c)] = 1;
      if (lab[c] == mainl) cube_main[cube_f(c)] = 1;
    }
    ok.assign(static_cast<std::size_t>(NI), 0);
    present.assign(static_cast<std::size_t>(NI), 0);
    for (int q = 0; q < NI; ++q) {
      stray[static_cast<std::size_t>(q)] = 0;
      for (std::size_t v : CS.islands[static_cast<std::size_t>(q)])
        if (cube_mat[v] && !cube_main[v]) stray[static_cast<std::size_t>(q)] += 1;
      long long inside = 0;
      int best = 0;
      for (int l = 1; l <= nl; ++l) {
        inside += per[static_cast<std::size_t>(q)][static_cast<std::size_t>(l)];
        if (best == 0 || per[static_cast<std::size_t>(q)][static_cast<std::size_t>(l)] > per[static_cast<std::size_t>(q)][static_cast<std::size_t>(best)]) best = l;
      }
      const bool pr = tot[static_cast<std::size_t>(q)] > 0 && 2 * inside >= tot[static_cast<std::size_t>(q)];
      present[static_cast<std::size_t>(q)] = pr;
      ok[static_cast<std::size_t>(q)] = pr && best == mainl && stray[static_cast<std::size_t>(q)] == 0;
    }
  };
  std::vector<char> ok, present;
  state(ok, present);
  bool all = true;
  for (char o : ok) all = all && o;
  if (all) return notes;
  // (a) his drawn part inside the lost parts' own kept cubes
  {
    const fine::Field dP = fine::mesh_sdf(drawn, Gf);
    for (int q = 0; q < NI; ++q) {
      if (ok[static_cast<std::size_t>(q)]) continue;
      long long added = 0;
      fine::Mask m(N);
      for (std::size_t c = 0; c < N; ++c) m[c] = isl_f[c] == q;
      const fine::Field dI = fine::mask_sdf(m, Gf);
      for (std::size_t c = 0; c < N; ++c) {
        const float v = std::max(dP[c], dI[c]);
        if (v < p0[c]) {
          added += (v < 0 && p0[c] >= 0) ? 1 : 0;
          p0[c] = v;
        }
      }
      char buf[256], what[96];
      if (!present[static_cast<std::size_t>(q)]) std::snprintf(what, sizeof what, "lost");
      else if (stray[static_cast<std::size_t>(q)] > 0)
        std::snprintf(what, sizeof what, "joined, but %lld of its kept cubes apart from the body",
                      stray[static_cast<std::size_t>(q)]);
      else std::snprintf(what, sizeof what, "apart from the body");
      std::snprintf(buf, sizeof buf, "%s in the step's file; his drawn part put back in its kept cubes (%.2f cm3)", what,
                    added * Gf.s * Gf.s * Gf.s / 1000.0);
      notes.push_back({q, buf});
    }
  }
  state(ok, present);
  // (b) the step's own design around a part still apart, nearer first
  if (design.size() == CS.n) {
    const double h = Gf.h;
    fine::Field rho(N);
    for (int k = 0; k < Gf.nz; ++k)
      for (int j = 0; j < Gf.ny; ++j)
        for (int i = 0; i < Gf.nx; ++i) {
          // cube-centred values, trilinear, edges repeated
          const double fx = (Gf.x(i) - Gf.co.x) / h - 0.5, fy = (Gf.y(j) - Gf.co.y) / h - 0.5, fz = (Gf.z(k) - Gf.co.z) / h - 0.5;
          auto cl = [](double v, int n) { return std::min(std::max(v, 0.0), n - 1.0); };
          const double X = cl(fx, CS.nx), Y = cl(fy, CS.ny), Z = cl(fz, CS.nz);
          const int a = std::min(static_cast<int>(X), CS.nx - 2), b = std::min(static_cast<int>(Y), CS.ny - 2), c = std::min(static_cast<int>(Z), CS.nz - 2);
          const double tx = X - a, ty = Y - b, tz = Z - c;
          auto d = [&](int u, int v, int w) { return design[CS.at(a + u, b + v, c + w)]; };
          const double v = ((d(0, 0, 0) * (1 - tx) + d(1, 0, 0) * tx) * (1 - ty) + (d(0, 1, 0) * (1 - tx) + d(1, 1, 0) * tx) * ty) * (1 - tz) +
                           ((d(0, 0, 1) * (1 - tx) + d(1, 0, 1) * tx) * (1 - ty) + (d(0, 1, 1) * (1 - tx) + d(1, 1, 1) * tx) * ty) * tz;
          rho[Gf.at(i, j, k)] = static_cast<float>(v);
        }
    fine::Mask body(N);
    for (std::size_t c = 0; c < N; ++c) body[c] = rho[c] >= 0.5f;
    const fine::Field phiF = fine::mask_sdf(body, Gf);
    for (int q = 0; q < NI; ++q) {
      if (ok[static_cast<std::size_t>(q)]) continue;
      fine::Mask notI(N);
      for (std::size_t c = 0; c < N; ++c) notI[c] = isl_f[c] != q;
      const std::vector<float> dI = fine::edt(notI, Gf);
      double used = -1.0;
      for (double r : {2.0, 4.0, 8.0, 16.0}) {
        const float lim = static_cast<float>(r * h / Gf.s);
        for (std::size_t c = 0; c < N; ++c)
          if (dI[c] <= lim && phiF[c] < p0[c]) p0[c] = phiF[c];
        state(ok, present);
        if (ok[static_cast<std::size_t>(q)]) {
          used = r;
          break;
        }
      }
      char buf[256];
      if (used > 0)
        std::snprintf(buf, sizeof buf, "joined by the step's own design within %.0f cubes (%.1f mm) of it", used, used * h);
      else
        std::snprintf(buf, sizeof buf, "the step's own design does not join it face to face within 16 cubes");
      notes.push_back({q, buf});
    }
  }
  // (c) the design's own edge and corner joins
  bool apart = false;
  for (char o : ok) apart = apart || !o;
  if (apart && design.size() == CS.n) {
    const std::size_t n = CS.n;
    const double h = CS.h;
    std::vector<char> solid(n, 0);
    for (std::size_t v = 0; v < n; ++v) solid[v] = design[v] > 0.5 || CS.kept[v];
    // the face-joined bodies over 0.5
    std::vector<int> lab(n, -1);
    int nb = 0;
    for (std::size_t v0 = 0; v0 < n; ++v0) {
      if (!solid[v0] || lab[v0] >= 0) continue;
      std::vector<std::size_t> st{v0};
      lab[v0] = nb;
      while (!st.empty()) {
        const std::size_t v = st.back();
        st.pop_back();
        int i, j, k;
        CS.ijk(v, i, j, k);
        const int d6[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& d : d6) {
          const int a = i + d[0], b = j + d[1], c = k + d[2];
          if (a < 0 || b < 0 || c < 0 || a >= CS.nx || b >= CS.ny || c >= CS.nz) continue;
          const std::size_t u = CS.at(a, b, c);
          if (solid[u] && lab[u] < 0) lab[u] = nb, st.push_back(u);
        }
      }
      ++nb;
    }
    // the body: the face-joined body holding the most kept cubes of the parts the file already holds
    std::vector<long long> held(static_cast<std::size_t>(nb), 0), allk(static_cast<std::size_t>(nb), 0);
    for (int q = 0; q < NI; ++q)
      for (std::size_t v : CS.islands[static_cast<std::size_t>(q)])
        if (lab[v] >= 0) {
          allk[static_cast<std::size_t>(lab[v])] += 1;
          if (ok[static_cast<std::size_t>(q)]) held[static_cast<std::size_t>(lab[v])] += 1;
        }
    int mainb = -1;
    for (int b = 0; b < nb; ++b) {
      const auto key = [&](int x) { return std::make_pair(held[static_cast<std::size_t>(x)], allk[static_cast<std::size_t>(x)]); };
      if (mainb < 0 || key(b) > key(mainb)) mainb = b;
    }
    // the edge and corner contacts between bodies (two cubes over 0.5 in different face-joined bodies)
    struct Contact { int a, b; std::size_t va, vb; };
    std::vector<Contact> contacts;
    std::vector<std::vector<std::pair<int, std::size_t>>> touch(static_cast<std::size_t>(nb));
    for (std::size_t v = 0; v < n; ++v) {
      if (lab[v] < 0) continue;
      int i, j, k;
      CS.ijk(v, i, j, k);
      for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int a = i + dx, b = j + dy, c = k + dz;
            if (a < 0 || b < 0 || c < 0 || a >= CS.nx || b >= CS.ny || c >= CS.nz) continue;
            const std::size_t u = CS.at(a, b, c);
            if (u <= v || lab[u] < 0 || lab[u] == lab[v]) continue;
            touch[static_cast<std::size_t>(lab[v])].push_back({lab[u], contacts.size()});
            touch[static_cast<std::size_t>(lab[u])].push_back({lab[v], contacts.size()});
            contacts.push_back({lab[v], lab[u], v, u});
          }
    }
    auto rod = [&](const Vec3& A, const Vec3& B, double r) {
      const double lo[3] = {std::min(A.x, B.x) - r - Gf.s, std::min(A.y, B.y) - r - Gf.s, std::min(A.z, B.z) - r - Gf.s};
      const double hi[3] = {std::max(A.x, B.x) + r + Gf.s, std::max(A.y, B.y) + r + Gf.s, std::max(A.z, B.z) + r + Gf.s};
      const int i0 = std::max(0, static_cast<int>(std::floor((lo[0] - Gf.o.x) / Gf.s))), i1 = std::min(Gf.nx - 1, static_cast<int>(std::ceil((hi[0] - Gf.o.x) / Gf.s)));
      const int j0 = std::max(0, static_cast<int>(std::floor((lo[1] - Gf.o.y) / Gf.s))), j1 = std::min(Gf.ny - 1, static_cast<int>(std::ceil((hi[1] - Gf.o.y) / Gf.s)));
      const int k0 = std::max(0, static_cast<int>(std::floor((lo[2] - Gf.o.z) / Gf.s))), k1 = std::min(Gf.nz - 1, static_cast<int>(std::ceil((hi[2] - Gf.o.z) / Gf.s)));
      const Vec3 e{B.x - A.x, B.y - A.y, B.z - A.z};
      const double ee = e.x * e.x + e.y * e.y + e.z * e.z;
      for (int k = k0; k <= k1; ++k)
        for (int j = j0; j <= j1; ++j)
          for (int i = i0; i <= i1; ++i) {
            const Vec3 p{Gf.x(i) - A.x, Gf.y(j) - A.y, Gf.z(k) - A.z};
            const double t = ee > 0 ? std::min(1.0, std::max(0.0, (p.x * e.x + p.y * e.y + p.z * e.z) / ee)) : 0.0;
            const double dx = p.x - t * e.x, dy = p.y - t * e.y, dz = p.z - t * e.z;
            const float d = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz) - r);
            float& f = p0[Gf.at(i, j, k)];
            if (d < f) f = d;
          }
    };
    const std::vector<char> before_c = ok;
    std::vector<char> noted_c(static_cast<std::size_t>(NI), 0);
    for (int q = 0; q < NI; ++q) {
      if (ok[static_cast<std::size_t>(q)] || mainb < 0) continue;
      noted_c[static_cast<std::size_t>(q)] = 1;
      // the shortest chain of bodies, by their contacts, from the part's own to the body
      std::vector<int> from(static_cast<std::size_t>(nb), -2), via(static_cast<std::size_t>(nb), -1);
      std::deque<int> fifo;
      for (std::size_t v : CS.islands[static_cast<std::size_t>(q)])
        if (lab[v] >= 0 && from[static_cast<std::size_t>(lab[v])] == -2) from[static_cast<std::size_t>(lab[v])] = -1, fifo.push_back(lab[v]);
      while (!fifo.empty() && from[static_cast<std::size_t>(mainb)] == -2) {
        const int b = fifo.front();
        fifo.pop_front();
        for (const auto& tc : touch[static_cast<std::size_t>(b)])
          if (from[static_cast<std::size_t>(tc.first)] == -2) from[static_cast<std::size_t>(tc.first)] = b, fifo.push_back(tc.first);
      }
      char buf[256];
      if (from[static_cast<std::size_t>(mainb)] == -2 || from[static_cast<std::size_t>(mainb)] == -1) {
        std::snprintf(buf, sizeof buf, "still apart: the step's own design does not hold it to the body (face, edge or corner)");
        notes.push_back({q, buf});
        continue;
      }
      int rods = 0;
      for (int b = mainb; from[static_cast<std::size_t>(b)] >= 0; b = from[static_cast<std::size_t>(b)]) {
        const int a = from[static_cast<std::size_t>(b)];
        for (const Contact& c : contacts)
          if ((c.a == a && c.b == b) || (c.a == b && c.b == a)) rod(CS.cen(c.va), CS.cen(c.vb), 0.5 * h), ++rods;
      }
      state(ok, present);
      std::snprintf(buf, sizeof buf, "%s by the step's own design through %d edge or corner contact%s (rods one cube thick, %.1f mm)",
                    ok[static_cast<std::size_t>(q)] ? "joined" : "still apart after joining", rods, rods == 1 ? "" : "s", h);
      notes.push_back({q, buf});
    }
    for (int q = 0; q < NI; ++q)
      if (!before_c[static_cast<std::size_t>(q)] && !noted_c[static_cast<std::size_t>(q)] && ok[static_cast<std::size_t>(q)])
        notes.push_back({q, "joined by the step's own design through the contacts drawn for the part before it"});
  }
  return notes;
}

// A frame's design read back from frames.bin (to_carve_frames.inc's layout: the 72-byte file header, then each
// frame's 72-byte record header, its design bytes and its shown bytes), decoded as the writer's reader does.
std::vector<double> finish_read_frame(const std::string& path, std::uint64_t offset, std::uint32_t bytes, const VoxelGrid& G) {
  std::ifstream in(path, std::ios::binary);
  unsigned char fh[72], rh[72];
  in.read(reinterpret_cast<char*>(fh), 72);
  std::int32_t nx = 0, ny = 0, nz = 0;
  std::uint32_t enc = 0;
  std::memcpy(&enc, fh + 12, 4);
  std::memcpy(&nx, fh + 16, 4), std::memcpy(&ny, fh + 20, 4), std::memcpy(&nz, fh + 24, 4);
  if (!in || std::memcmp(fh, "TOFRAME1", 8) != 0) throw JobError("carve finish: " + path + " is not a frames file");
  if (nx != G.nx || ny != G.ny || nz != G.nz)
    throw JobError("carve finish: the run's frames are on another grid (a preview frame's \"Finish it\", step 12b)");
  in.seekg(static_cast<std::streamoff>(offset));
  in.read(reinterpret_cast<char*>(rh), 72);
  std::uint32_t cubes = 0, stored = 0;
  std::memcpy(&cubes, rh + 48, 4);
  std::memcpy(&stored, rh + 52, 4);
  const std::size_t n = G.voxel_count();
  if (!in || std::memcmp(rh, "FRM1", 4) != 0 || cubes != n || stored + 72 > bytes)
    throw JobError("carve finish: the frame did not read back from " + path);
  std::vector<unsigned char> s(stored), r(n);
  in.read(reinterpret_cast<char*>(s.data()), stored);
  if (!in) throw JobError("carve finish: the frame did not read back from " + path);
  if (enc == 1) {
#ifdef TOPOPT_HAVE_ZLIB
    uLongf len = static_cast<uLongf>(n);
    if (uncompress(r.data(), &len, s.data(), static_cast<uLong>(s.size())) != Z_OK || len != n)
      throw JobError("carve finish: the frame did not decompress");
#else
    throw JobError("carve finish: this build reads no compressed frames");
#endif
  } else {
    if (stored != n) throw JobError("carve finish: the frame did not read back from " + path);
    r = s;
  }
  std::vector<double> d(n);
  for (std::size_t v = 0; v < n; ++v) d[v] = carve_uncode(r[v]);
  return d;
}

const char* finish_kind_words(const char* k) {
  return std::string(k) == "anchor" ? "screw or anchor area" : std::string(k) == "load" ? "load area" : "kept part";
}

// ── THE CHECK'S CODE (his decision via #362, 12-12; release 30; carve_words.hpp section 3) ─────────────────────────
// Why a refused check gave no reading, from the exception's TYPE (never its words): std::bad_alloc out_of_memory; a
// file or folder the check could not write (JobWriteError: write_text_file, analyze's output folder; FieldsWriteError:
// fields.bin; a file system error; a full disk as a system error) free_space; the part giving the check nothing to
// hold (JobShapeError: fixture faces tagged no voxels) check_shape_unusable; anything else engine_fault. A check that
// returns with no printed grams is check_shape_unusable by its own result (below, in the passes).
const char* finish_check_code(const std::exception& e) {
  if (dynamic_cast<const std::bad_alloc*>(&e) != nullptr) return kCarveCheckOutOfMemory;
  if (dynamic_cast<const JobWriteError*>(&e) != nullptr || dynamic_cast<const FieldsWriteError*>(&e) != nullptr ||
      dynamic_cast<const std::filesystem::filesystem_error*>(&e) != nullptr)
    return kCarveCheckFreeSpace;
  if (const auto* s = dynamic_cast<const std::system_error*>(&e))
    if (s->code() == std::errc::no_space_on_device) return kCarveCheckFreeSpace;
  if (dynamic_cast<const JobShapeError*>(&e) != nullptr) return kCarveCheckShapeUnusable;
  return kCarveCheckEngineFault;
}

}  // namespace

CarveJobResult carve_finish_job(const JobDescription& job_asked, const std::string& job_dir, const MaterialLibrary& materials,
                                const SettingsRules& rules, const CarveFinishAsk& ask) {
  namespace fj = flexible::json;
  // STEP 12B: the job as it runs: its resolution is the grid the finish runs and checks on (below)
  JobDescription job = job_asked;
  const auto t_all = std::chrono::steady_clock::now();
  auto since = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t_all).count(); };
  const CarveOptions::Redo& in = ask.input;
  const int k = in.input_step;
  // ── THE ASK (B2: refusals by key) ──
  if (in.input_run.empty() || k < 0 || in.input_start < 0)
    throw JobError("carve finish: name the input by run, start and step (step 0 and up)");
  if (ask.keep_as_is && ask.tubes)
    throw JobError("carve finish: \"finish.tubes\" does not apply with \"finish.keep_as_is\" (\"Keep it as it is\": the "
                   "finish is off)");
  if (ask.keep_as_is && ask.grid_resolution != 0)
    throw JobError("carve finish: \"finish.grid_resolution\" does not apply with \"finish.keep_as_is\" (\"Keep it as it "
                   "is\": the frame stays on the preview's grid)");
  if (ask.round_box != "floor" && ask.round_box != "walls" && ask.round_box != "off")
    throw JobError("carve finish: \"finish.round_box\" is \"floor\", \"walls\" or \"off\", not \"" + ask.round_box + "\"");
  refuse_flexible_job(job, "carve_finish_job");
  if (job.mode != "minimize_plastic") throw JobError("carve finish: unsupported mode: " + job.mode);
  if (materials.find(job.material) == materials.end())
    throw JobError("material \"" + job.material + "\" is not in the material library");
  // ── THE INPUT: the step's file, its design and its checked numbers ──
  const std::string in_dir = join_path(join_path(ask.runs_dir, in.input_run), "start" + std::to_string(in.input_start));
  const std::string cj_path = join_path(in_dir, "carve.json");
  std::ifstream cj(cj_path);
  if (!cj) throw JobError("carve finish: run " + in.input_run + " has no start " + std::to_string(in.input_start) + " (" + cj_path + ")");
  const std::string text((std::istreambuf_iterator<char>(cj)), std::istreambuf_iterator<char>());
  // A step's END: its exported file (rung<k>.stl, the file `run` would ship) and its saved design. A frame BETWEEN a
  // step's ends (input.round a number; a final run's frames are made the careful way): its design from frames.bin,
  // meshed at 0.5 as the run's own frame check meshes it. The grams kept: the step's checked grams, or the frame's
  // (checked, or the run's estimate between checks).
  const bool mid = in.input_round >= 0;
  double target_g = -1.0, step_margin = -1.0;
  std::string raw_name, grams_is = "checked";
  std::uint64_t f_off = 0;
  std::uint32_t f_bytes = 0;
  bool step_made = false, frame_found = false;
  double step_target = 0.0;  // the step's own target and rounds, for the design.bin variant (step 14)
  int step_rounds = 0;
  // STEP 12B: the input run's role and grid (a run from before step 12b records neither: a final on the job's grid)
  std::string in_role = "final";
  int in_res = job_asked.resolution;
  try {
    const fj::Value doc = fj::parse(text, cj_path);
    if (const fj::Value* v = fj::find(doc, "role")) in_role = fj::as_string(*v, "role");
    if (const fj::Value* v = fj::find(doc, "resolution_used")) in_res = fj::as_int(*v, "resolution_used");
    for (const fj::Value& r : fj::as_array(fj::require(doc, "rungs", cj_path), "rungs").arr) {
      if (fj::as_int(fj::require(r, "rung", cj_path), "rung") != k) continue;
      step_made = true;
      step_target = fj::as_number(fj::require(r, "target", cj_path), "target");
      step_rounds = fj::as_int(fj::require(r, "iterations", cj_path), "iterations");
      if (mid) continue;
      target_g = fj::as_number(fj::require(r, "printed_grams", cj_path), "printed_grams");
      step_margin = fj::as_number(fj::require(r, "check_margin", cj_path), "check_margin");
      raw_name = fj::as_string(fj::require(r, "stl", cj_path), "stl");
    }
    if (mid && step_made)
      for (const fj::Value& f : fj::as_array(fj::require(doc, "frames", cj_path), "frames").arr) {
        if (fj::as_int(fj::require(f, "step", cj_path), "step") != k || fj::as_bool(fj::require(f, "end", cj_path), "end") ||
            fj::as_int(fj::require(f, "round", cj_path), "round") != in.input_round)
          continue;
        target_g = fj::as_number(fj::require(f, "grams", cj_path), "grams");
        grams_is = fj::as_string(fj::require(f, "grams_is", cj_path), "grams_is");
        step_margin = fj::as_number(fj::require(f, "margin", cj_path), "margin");
        f_off = static_cast<std::uint64_t>(fj::as_number(fj::require(f, "offset", cj_path), "offset"));
        f_bytes = static_cast<std::uint32_t>(fj::as_number(fj::require(f, "bytes", cj_path), "bytes"));
        frame_found = true;
      }
  } catch (const std::exception& e) {
    throw JobError("carve finish: " + cj_path + ": " + e.what());
  }
  if (!step_made)
    throw JobError("carve finish: run " + in.input_run + " start " + std::to_string(in.input_start) + " made no step " + std::to_string(k));
  if (mid && !frame_found)
    throw JobError("carve finish: run " + in.input_run + " start " + std::to_string(in.input_start) + " step " + std::to_string(k) +
                   " wrote no frame at round " + std::to_string(in.input_round) + " between its ends");
  // STEP 12B: A PREVIEW FRAME ON A COARSER GRID. "Finish it" moves it to the chosen Quality's grid (finish.grid_
  // resolution, the job's root resolution when absent) with that grid's own kept zone, then the step 12 finish;
  // "Keep it as it is" (finish.keep_as_is) keeps the frame's own surface on the preview's grid with the finish off:
  // the wall cut alone, his drawn parts welded, the file check on every kept part and the full check (both on the job's
  // grid, the chosen Quality's: the shape that ships, read as the final's is). A final frame is already on its grid.
  const bool coarse = in_role == "preview" && in_res < job_asked.resolution;
  const int grid_res = ask.grid_resolution != 0 ? ask.grid_resolution : job_asked.resolution;
  if (ask.keep_as_is && !coarse)
    throw JobError("carve finish: \"finish.keep_as_is\" (\"Keep it as it is\") applies to a frame of a preview on a "
                   "coarser grid; run " + in.input_run + " is " +
                   (in_role == "preview" ? "a preview on this job's own grid (resolution " + std::to_string(in_res) + ")"
                                         : std::string("a final")) + ": finish it");
  if (!coarse && grid_res != job_asked.resolution)
    throw JobError("carve finish: \"finish.grid_resolution\" " + std::to_string(grid_res) + " moves a frame to another "
                   "grid, a coarser preview's \"Finish it\" only; run " + in.input_run + "'s frame is on this job's grid "
                   "(resolution " + std::to_string(job_asked.resolution) + ")");
  if (coarse && grid_res < in_res)
    throw JobError("carve finish: \"finish.grid_resolution\" " + std::to_string(grid_res) + " is under the preview's grid "
                   "(resolution " + std::to_string(in_res) + "): a frame moves to the same or a finer grid");
  job.resolution = ask.keep_as_is ? job_asked.resolution : grid_res;
  const bool move = coarse && !ask.keep_as_is && grid_res != in_res;
  // a step whose own check refused its file has no checked grams: the finish keeps the file's own (the passes'
  // proxy keeps them; no grams pass after the first) and says so. A frame moved across grids keeps the grams its
  // moved surface reads on the new grid (below); "Keep it as it is" matches no grams (the frame as it is).
  const double picked_g = target_g, picked_margin = step_margin;
  bool have_target = target_g > 0.0 && !ask.keep_as_is;
  if (!have_target) grams_is = ask.keep_as_is ? "the frame as it is" : "none";
  const std::string raw_path = mid ? join_path(in_dir, "frames.bin") : join_path(in_dir, raw_name);
  const std::string fill_path = join_path(in_dir, "rung" + std::to_string(k) + ".fill.f64");
  std::error_code ec;
  // (a step's end moved across grids is read from its design: its file is not needed)
  if ((mid || !move) && !std::filesystem::exists(raw_path, ec))
    throw JobError(std::string("carve finish: the ") + (mid ? "run's frames are" : "step's file is") + " gone (" + raw_path + ")");
  const std::string out_dir = join_path(join_path(ask.runs_dir, ask.run_id), "start" + std::to_string(in.input_start));
  std::filesystem::create_directories(out_dir, ec);
  fine::set_threads(ask.threads);
  // ── THE JOB'S OWN SETUP (carve_job's) ──
  const bool model_is_mesh = part_format_for_path(job.model) != PartFormat::Step;
  StepModel model;
  try {
    model = import_part_file_resolved(join_path(job_dir, job.model));
  } catch (const PartError& e) {
    throw JobError(std::string("cannot import model \"") + job.model + "\": " + e.what());
  }
  JobSetup setup = build_job_setup(job, model, model_is_mesh, materials);
  const SolvedDesignDomain domain = resolve_design_domain(setup.grid, setup.bcs, setup.options);
  const DesignMask mask = design_domain_mask(domain, setup.options);
  const VoxelGrid& G = domain.grid;
  const std::size_t n = G.voxel_count();
  const double h = G.spacing;
  const MinimizePlasticOptions& o = setup.options;
  const double pass_mark = o.margin_stop > 0.0 ? o.margin_stop : 1.5;
  const CarveSpace CS = carve_space(G, mask);
  std::vector<double> design;
  // STEP 12B: a coarse preview's frame read on its own grid (from the step's design sidecar), then moved onto this
  // grid by signed distance with this grid's own kept zone (carve_fill_to_grid, as the redo moves the step before)
  VoxelGrid Gp;
  std::vector<double> design_p;
  CarveMoveInfo moved_info;
  if (coarse) {
    design_p = carve_read_fill_any(fill_path, "the preview step's design", &Gp);
    if (mid) design_p = finish_read_frame(raw_path, f_off, f_bytes, Gp);
    design = carve_grid_is(Gp, G) ? design_p : carve_fill_to_grid(Gp, design_p, G, CS.P, CS.kept, &moved_info);
    if (move)
      std::fprintf(stderr, "[finish] the preview frame moved across grids: %d x %d x %d at %.4f mm -> %d x %d x %d at %.4f mm "
                           "by signed distance, this grid's own kept zone (%zu kept cubes held); design volume %.1f -> "
                           "%.1f cm^3\n", Gp.nx, Gp.ny, Gp.nz, Gp.spacing, G.nx, G.ny, G.nz, G.spacing,
                   moved_info.kept_cubes, moved_info.volume_from_mm3 / 1000.0, moved_info.volume_to_mm3 / 1000.0);
  } else if (mid) {
    design = finish_read_frame(raw_path, f_off, f_bytes, G);
  } else if (std::filesystem::exists(fill_path, ec)) {
    try {
      design = carve_read_fill(fill_path, "the step's design", G);
    } catch (const JobError& e) {
      // the file is the input; the design only helps the rejoin's second way (b): without it, (a) alone
      std::fprintf(stderr, "[finish] the step's design is not on this job's grid (%s): the rejoin puts back his drawn "
                   "parts only\n", e.what());
    }
  }
  // THE INPUT (one line): a frame between a step's ends, or a frame moved onto this grid, meshed at 0.5 on its grid;
  // else the step's own file ("Keep it as it is": the preview's file, its coarse surface as shipped)
  const bool from_design = mid || move;
  const VoxelGrid& Gin = coarse && !move ? Gp : G;
  const std::vector<double>& din = coarse && !move ? design_p : design;
  const TriangleMesh raw = from_design ? marching_cubes(Gin, din, 0.5) : read_stl_file(raw_path).mesh;
  if (raw.triangles.empty()) throw JobError("carve finish: the " + std::string(mid ? "frame" : "step's file") + " has no surface (" + raw_path + ")");
  // STEP 12B: a frame moved across grids keeps the grams its moved surface reads on this grid (the coarse finish's
  // own target: the moved copy, checked), never the coarse check's
  double moved_margin = -1.0, moved_grams = -1.0;
  if (move) {
    const std::string mp = join_path(out_dir, "moved.stl");
    write_stl_file(mp, raw);
    SolverRunState own;
    const fea_detail::RunStateScope own_scope(&own);
    try {
      const AnalyzeJobResult ar = analyze_job(job, job_dir, join_path(out_dir, "moved_check"), materials, rules, mp, SmoothRequest{});
      moved_margin = ar.analysis.margin_effective;
      moved_grams = ar.voxel_mass_grams;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "[finish] the moved frame's check refused (%s)\n", e.what());
    }
    if (moved_grams > 0.0) {
      target_g = moved_grams, step_margin = moved_margin, have_target = true;
      grams_is = "checked on this grid, the frame moved";
    } else {
      have_target = false, grams_is = "none";
    }
    std::fprintf(stderr, "[finish] the moved frame on this grid: %.3fx, %.2f g printed (the grams kept); the preview's own "
                         "check read %.3fx, %.2f g on its grid\n", moved_margin, moved_grams, picked_margin, picked_g);
  }
  const std::string round_words = mid ? "round " + std::to_string(in.input_round) : std::string("its end");
  char gwords[160];
  if (have_target)
    std::snprintf(gwords, sizeof gwords, "%.3fx (%s), %.2f g printed (%s; the grams kept)", step_margin,
                  mid ? "the frame's" : "the step's check", target_g, grams_is.c_str());
  else
    std::snprintf(gwords, sizeof gwords, "the %s check did not read it: no grams to keep, the file's own printed "
                  "proxy kept", mid ? "frame's" : "step's");
  std::fprintf(stderr,
               "[finish] run %s start %d step %d (%s): %s, %zu triangles; %s; %zu kept parts; tubes %s, rounded edges "
               "%s; into %s\n",
               in.input_run.c_str(), in.input_start, k, round_words.c_str(), raw_path.c_str(), raw.triangles.size(),
               gwords, CS.islands.size(), ask.tubes ? "on" : "off", ask.round_box.c_str(), out_dir.c_str());
  // ── THE SPACE ON THE FINE GRID ──
  fine::SpaceIn si;
  si.sg = &G;
  si.allowed_c = CS.P;
  si.kept_c = CS.kept;
  si.anchor_c.assign(n, 0);
  for (std::size_t v = 0; v < n; ++v) si.anchor_c[v] = G.tags[v] == VoxelTag::Fixture || G.tags[v] == VoxelTag::Load;
  si.fixture_c.assign(n, 0);
  for (std::size_t v = 0; v < n; ++v) si.fixture_c[v] = G.tags[v] == VoxelTag::Fixture;
  if (o.design_box.has_value()) {
    si.has_box = true;
    si.box = *o.design_box;
  }
  si.keep_outs = o.keep_out_boxes;
  {
    // the plate side: the box face whose outward normal is most against the build direction
    const Vec3 up = resolve_build_direction(o);
    const double a[3] = {up.x, up.y, up.z};
    int ax = 2;
    for (int q = 0; q < 3; ++q)
      if (std::fabs(a[q]) > std::fabs(a[ax])) ax = q;
    si.plate_axis = ax;
    si.plate_side = a[ax] >= 0 ? -1 : +1;
  }
  const std::vector<ClearanceGeometry> clears = lattice_keep_outs_from_job(job, model);
  for (const ClearanceGeometry& g : clears)
    if (g.valid && g.kind == ClearanceKind::Bolt && !g.mask && g.clips.empty())
      si.tubes.push_back(fine::Tube{g.axis_point, g.axis_dir, g.radius, g.t_lo, g.t_hi});
  // the printed-grams proxy: the job's own walls and infill
  if (o.wall_loops > 0) {
    const double outer = o.wall_line_width_outer_mm > 0.0 ? o.wall_line_width_outer_mm : o.wall_line_width_mm;
    si.shell_mm = outer + (o.wall_loops - 1) * o.wall_line_width_mm;
  }
  if (o.infill_percent > 0.0 && o.infill_percent <= 100.0) si.infill = o.infill_percent / 100.0;
  // THE FINISH'S MEMORY DIET (12-11): S is not const so that a map is given back once its last reader is done (the
  // passes read S through a const reference and never a map given back; each drop below names its readers)
  fine::Space S = fine::make_space(raw, std::move(si));
  const fine::Grid& Gf = S.G;
  std::fprintf(stderr,
               "[finish] fine grid %d x %d x %d at %.3f mm (a quarter of the %.3f mm cube); exact zone: %d bolt Keep "
               "clears, %d keep-outs; %lld of %lld forbidden cubes in the box explained by them, %lld smoothed; the "
               "grams proxy: %.2f mm of skin printed full, %.0f %% inside; %.1f s\n",
               Gf.nx, Gf.ny, Gf.nz, Gf.s, h, S.zone.tubes, S.zone.keep_outs, S.zone.explained,
               S.zone.forbidden_cubes_in_box, S.zone.smoothed, S.in.shell_mm, 100 * S.in.infill, since());
  // 1 the step's file on the fine grid
  fine::Field p0 = fine::mesh_sdf(raw, Gf);
  // 2 the rejoin (his save fix)
  // ("Keep it as it is": the frame as it is; the file check below says whether it holds every kept part)
  const std::vector<RejoinNote> rejoin =
      ask.keep_as_is ? std::vector<RejoinNote>{} : finish_rejoin(p0, S, CS, model.mesh, design);
  for (const RejoinNote& r : rejoin)
    std::fprintf(stderr, "[finish] rejoin: kept part %d: %s\n", r.part, r.what.c_str());
  if (ask.keep_as_is) std::fprintf(stderr, "[finish] keep it as it is: the frame's own surface, no rejoin, no smoothing\n");
  else if (rejoin.empty()) std::fprintf(stderr, "[finish] rejoin: the step's file holds every kept part, joined\n");
  std::string json = "{\n  \"kind\": \"carve\", \"mode\": \"carve_finish\", \"run\": " + json_str(ask.run_id) +
                     ", \"input\": {\"run\": " + json_str(in.input_run) + ", \"start\": " +
                     std::to_string(in.input_start) + ", \"step\": " + std::to_string(k) +
                     ", \"round\": " + (mid ? std::to_string(in.input_round) : std::string("\"end\"")) +
                     ", \"frame\": " + json_str(in_role) + ", \"resolution_used\": " + std::to_string(in_res) +
                     ", \"picked_margin\": " + json_num(picked_margin) + ", \"picked_grams\": " + json_num(picked_g) +
                     ", \"file\": " + json_str(raw_path) + ", \"grams_is\": " + json_str(grams_is) +
                     ", \"check_margin\": " + json_num(step_margin) + ", \"printed_grams\": " + json_num(target_g) +
                     "},\n  \"finish\": {\"keep_as_is\": " + (ask.keep_as_is ? "true" : "false") + ", \"grid_resolution\": " +
                     std::to_string(ask.keep_as_is ? in_res : job.resolution) + ", \"check_resolution\": " +
                     std::to_string(job.resolution) + ", \"tubes\": " + (ask.tubes ? "true" : "false") + ", \"round_box\": " +
                     json_str(ask.keep_as_is ? std::string("off") : ask.round_box);
  if (move) {
    char mb[400];
    std::snprintf(mb, sizeof mb, ", \"moved\": {\"from\": {\"n\": [%d, %d, %d], \"h\": %.9f}, \"to\": {\"n\": [%d, %d, %d], "
                  "\"h\": %.9f}, \"volume_from_mm3\": %.3f, \"volume_to_mm3\": %.3f, \"kept_cubes\": %zu, \"margin\": %s, "
                  "\"grams\": %s}", Gp.nx, Gp.ny, Gp.nz, Gp.spacing, G.nx, G.ny, G.nz, G.spacing, moved_info.volume_from_mm3,
                  moved_info.volume_to_mm3, moved_info.kept_cubes, json_num(moved_margin).c_str(), json_num(moved_grams).c_str());
    json += mb;
  }
  // 3 the tube re-skin
  std::vector<std::pair<std::string, fine::PassReport>> reps;
  fine::Field p1;
  if (ask.tubes) {
    fine::PassReport r;
    p1 = fine::tube_reskin(S, p0, &r);
    reps.push_back({"tubes", r});
    // the wall cut reads the re-skin's FILE back (its exact distance), as the Python's chain read tube_reskin's file
    const TriangleMesh t1 = fine::mesh_tets(p1, Gf);
    fine::Field().swap(p1);  // the diet: the mesh holds it now
    p1 = fine::mesh_sdf(t1, Gf);
  }
  auto stage_file = [&](const char* name, const fine::Field& f) {  // TEST ONLY (--keep-stages)
    if (ask.keep_stages) write_stl_file(join_path(out_dir, std::string("stage_") + name + ".stl"), fine::mesh_tets(f, Gf));
  };
  stage_file("rejoined", p0);
  if (ask.tubes) stage_file("tubes", p1);
  if (ask.tubes) fine::Field().swap(p0);  // the diet: with the re-skin on, its file is the wall cut's input; p0 is not read again
  const fine::Field& in_cut = ask.tubes ? p1 : p0;
  // 4 L1 and the exact wall cut; 5 Rounded edges. The last pass is the one run again to match the grams.
  auto wall = std::make_unique<const fine::WallCut>(S, in_cut, !ask.keep_as_is);
  std::vector<char>().swap(S.Nf);  // the diet: the forbidden cubes are read by the wall cut's let-in only (its constructor)
  const bool round = !ask.keep_as_is && ask.round_box != "off" && S.in.has_box;
  const double R = S.in.has_box ? fine::round_box_mm(S.in.box) : 0.0;
  json += ", \"round_mm\": " + json_num(round ? R : 0.0) + "}";
  std::unique_ptr<fine::RoundBox> rbox;
  fine::Field p2;
  auto last_pass = [&](double factor, fine::PassReport* r) -> fine::Field {
    if (!round) return wall->run(factor, r);
    return rbox->run(factor, r);
  };
  if (round) {
    fine::PassReport r;
    p2 = wall->run(1.0, &r);
    reps.push_back({"wall_cut", r});
    stage_file("wall_cut", p2);
    // the diet: the wall cut is not run again (Rounded edges is the last pass): its maps, its input and the exact
    // shapes (read by the wall cut's run only; Rounded edges reads the zone, the box, the kept cubes) given back
    wall.reset();
    fine::Field().swap(p0), fine::Field().swap(p1), fine::Field().swap(S.phiX);
    // Rounded edges read the wall cut's FILE back (its exact distance), as the Python's test (a) read the finished
    // file: the pull and the round offset a true distance, so a thin skin does not open
    {
      const TriangleMesh t2 = fine::mesh_tets(p2, Gf);
      fine::Field().swap(p2);  // the diet: the mesh holds it now
      p2 = fine::mesh_sdf(t2, Gf);
    }
    rbox = std::make_unique<fine::RoundBox>(S, p2, ask.round_box == "walls", R);
  }
  // E1's chain: his keep regions as drawn, his Keep clears cut exactly, welded as written; not clean -> the fine grid
  std::shared_ptr<const KeepClearCut> cut_once;
  const RunFinish fin = make_run_finish(job, o, &model, G, &cut_once);
  auto weld = [&](TriangleMesh m, std::string* note) {  // m: the pass's map meshed (fine::mesh_tets)
    const double vox = h * h * h;
    // THE THIN MESH (his 12-11 decisions "Let's do both. Weld locally and a thin mesh", "Gentle"; plan-weld.md): the
    // file thinned first, within 0.007 mm (RMS to its planes) and 0.035 mm both ways, so the weld holds a quarter of
    // it or less. TEST ONLY --finish-no-thin keeps the file as meshed.
    // THE WELD'S ZONE AS MESHED (run_job.cpp WeldZone): within 0.11 mm (kFuse, the joint's slab) plus 0.2 mm and two
    // fine cells of the surfaces his keep regions and Keep clears cut along, the file is not thinned, so the weld's
    // booleans cut the same triangles as before (a thinned surface under his part's kFuse lip moved it 0.05 mm on the
    // motor mount).
    if (!ask.no_thin) {
      ThinStats ts;
      ThinOptions to;
      const WeldZone zone = weld_zone(job.keep_regions, fin.keep_clears,
                                      fin.keep_clear_cut != nullptr && fin.keep_clear_cut->any, 0.31 + 2.0 * Gf.s);
      if (!zone.prims.empty()) to.fixed = [&zone](const Vec3& p) { return zone.near(p); };
      m = thin_mesh(std::move(m), to, &ts);
      std::fprintf(stderr, "[finish] thin mesh: %lld -> %lld triangles (%.1f %%) in %d tile(s), %lld locked, %lld kept near "
                   "the keep regions and Keep clears, %lld crease points; the furthest moved vertex %.4f mm from the old "
                   "surface, the furthest old point %.4f mm from the new; %.1f s\n",
                   ts.triangles_in, ts.triangles_out, ts.triangles_in > 0 ? 100.0 * ts.triangles_out / ts.triangles_in : 0.0,
                   ts.tiles, ts.locked, ts.fixed, ts.crease_points, ts.max_vertex_off_mm, ts.max_original_off_mm, ts.seconds);
    }
    // ONE BODY (12-10): the design let into his kept part where it meets it; a loose skin under a fine cell dropped.
    // THE LOCAL WELD (12-11, plan-weld.md): only near the keep regions and Keep clears (weld_near_keeps), the whole
    // file as before when the stitched file is not clean or has more bodies (said on stderr). TEST ONLY
    // --finish-whole-weld welds the whole file.
    double cut = 0.0;
    std::string how;
    m = finish_weld_file(std::move(m), fin.part, job.keep_regions, fin.keep_clear_cut.get(), fin.keep_clears, vox,
                         h / fine::kUp, fin.ctx.min_thickness_mm, !ask.whole_weld, &cut, &how);
    if (!how.empty()) std::fprintf(stderr, "[finish] weld: %s\n", how.c_str());
    const WrittenAudit w = audit_as_written(m);
    char buf[320];
    if (w.non_manifold_edges || w.non_manifold_vertices || w.boundary_edges) {
      // the cut left edges on more than two triangles: the same file meshed again through the fine grid (one clean
      // skin by construction; the Keep clears to a fine cell)
      const TriangleMesh again = weld_as_written(fine::mesh_tets(fine::mesh_sdf(m, Gf), Gf));
      std::snprintf(buf, sizeof buf, "keep regions as drawn, Keep clears cut (%.1f mm3); the cut left %d edge(s) on more "
                    "than two triangles, %d point contact(s), %d open edge(s): meshed again through the fine grid",
                    cut, w.non_manifold_edges, w.non_manifold_vertices, w.boundary_edges);
      *note = buf;
      return again;
    }
    std::snprintf(buf, sizeof buf, "keep regions as drawn, Keep clears cut (%.1f mm3), welded: clean", cut);
    *note = buf;
    return m;
  };
  // 8 the grams: the last pass at factor 1, then aimed at the check's miss (at most three passes)
  const std::string fin_stl = join_path(out_dir, "finished.stl"), chk_dir = join_path(out_dir, "finished_check");
  double f_prev = 0.0, g_prev = 0.0, factor = 1.0;
  std::vector<double> cf;  // the finished shape's coarse fill (below), taken from each pass's map before it is meshed
  fine::PassReport last_r;
  std::string weld_note;
  CarveCheck chk;
  std::string check_code;  // why the last check gave no reading (empty: it read; finish_check_code)
  TriangleMesh file;
  std::string passes_json;
  int pass_n = 0;
  for (; pass_n < 3; ++pass_n) {
    last_r = fine::PassReport{};
    // THE FINISH'S MEMORY DIET (12-11): the pass's map is read twice, by its coarse fill and by the mesher; it is given
    // back before the weld and the check (neither reads it). So are Rounded edges' own maps (ext, phiR, wround: 12 bytes
    // a fine cell), made again from the same inputs, the same numbers, if the grams want another pass
    TriangleMesh m0;
    {
      if (round && !rbox) rbox = std::make_unique<fine::RoundBox>(S, p2, ask.round_box == "walls", R);
      const fine::Field phi = last_pass(factor, &last_r);
      cf = fine::coarse_fill(phi, Gf);
      m0 = fine::mesh_tets(phi, Gf);
      // TEST ONLY (--keep-stages): each pass's field before the weld (read here, while the diet still holds it)
      if (ask.keep_stages) stage_file(("pass" + std::to_string(pass_n + 1)).c_str(), phi);
    }
    if (round) rbox.reset();
    file = weld(std::move(m0), &weld_note);
    // the check reads the finished file from disk: a file that cannot be written gives it nothing to read (free_space)
    std::string unwritten;
    try {
      write_stl_file(fin_stl, file);
    } catch (const StlError& e) {
      unwritten = e.what();
    }
    if (ask.keep_stages && unwritten.empty())  // TEST ONLY: and its welded file
      write_stl_file(join_path(out_dir, "stage_pass" + std::to_string(pass_n + 1) + "_welded.stl"), file);
    std::filesystem::remove_all(chk_dir, ec);
    {
      const auto t0 = std::chrono::steady_clock::now();
      SolverRunState own;
      const fea_detail::RunStateScope own_scope(&own);
      check_code.clear();
      if (!unwritten.empty()) {
        chk.refused = "the finished file could not be written for the check: " + unwritten;
        chk.margin = -1.0, chk.grams = 0.0;
        check_code = kCarveCheckFreeSpace;
      } else {
        try {
          const AnalyzeJobResult ar = ask.check_stand_in
                                          ? ask.check_stand_in()
                                          : analyze_job(job, job_dir, chk_dir, materials, rules, fin_stl, SmoothRequest{});
          chk.margin = ar.analysis.margin_effective;
          chk.peak = ar.analysis.max_von_mises;
          chk.grams = ar.voxel_mass_grams;
          chk.solid = ar.mesh_mass_grams;
          chk.refused.clear();
          if (!(chk.grams > 0.0)) {
            chk.refused = "the check read no material (the file was refused: the lines above say why)";
            check_code = kCarveCheckShapeUnusable;
          }
        } catch (const std::exception& e) {
          chk.refused = std::string("the check refused: ") + e.what();
          chk.margin = -1.0, chk.grams = 0.0;
          check_code = finish_check_code(e);
        }
      }
      chk.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      if (!check_code.empty())
        std::fprintf(stderr, "[finish] the check gave no reading: check_code %s (%s)\n", check_code.c_str(),
                     chk.refused.c_str());
    }
    const double miss = chk.grams > 0.0 && have_target ? (chk.grams - target_g) / target_g : 0.0;
    char gm[96];
    if (have_target) std::snprintf(gm, sizeof gm, "%+.2f %% of %.2f g", 100 * miss, target_g);
    else std::snprintf(gm, sizeof gm, "no checked grams to match");
    std::fprintf(stderr, "[finish] pass %d (factor %.5f): %s; the check %.3fx (peak %.2f MPa), %.2f g printed (%s); %.0f s "
                         "in all\n",
                 pass_n + 1, factor, weld_note.c_str(), chk.margin, chk.peak, chk.grams, gm, since());
    passes_json += std::string(passes_json.empty() ? "" : ", ") + "{\"factor\": " + json_num(factor) + ", \"margin\": " +
                   json_num(chk.margin) + ", \"grams\": " + json_num(chk.grams) + ", \"miss_pct\": " + json_num(100 * miss) + "}";
    if (!(chk.grams > 0.0) || !have_target || std::fabs(miss) <= 0.005) break;
    double next;
    if (pass_n == 0 || std::fabs(chk.grams - g_prev) < 1e-9) next = factor * (1.0 - miss);
    else next = factor + (target_g - chk.grams) * (factor - f_prev) / (chk.grams - g_prev);
    f_prev = factor, g_prev = chk.grams, factor = next;
  }
  if (pass_n == 3) pass_n = 2;
  reps.push_back({round ? "rounded_edges" : "wall_cut", last_r});
  // the diet: no fine map is read after the passes (the file, its check and design.bin read the file)
  wall.reset(), rbox.reset();
  fine::Field().swap(p0), fine::Field().swap(p1), fine::Field().swap(p2);
  fine::Field().swap(S.dk), fine::Field().swap(S.phiZ), fine::Field().swap(S.phiX), fine::Field().swap(S.phiDB);
  std::vector<char>().swap(S.K);
  S.hold = fine::HoldWeight{};  // step 12b's hold weight (the anchors' tiles): read by the passes' softening only
  // 7 the file check on every kept part
  const FinishFileCheck fc = finish_file_check(file, G, CS);
  const bool clean = fc.audit.non_manifold_edges == 0 && fc.audit.non_manifold_vertices == 0 && fc.audit.boundary_edges == 0;
  // The reason on screen (carve_words.hpp, his words 12-12), joined as sentences: the strength ("Holds 1.6x; it needs
  // 2.0x"), then "Loses a part", then "Print file has open edges". The technical text (each kept part, the check's own
  // words) goes to stderr only (`reason_log`, below). A check with no reading says no strength sentence: its
  // check_code is in the record instead (his decision via #362 12-12: "Its strength check stopped early" goes), and
  // with free_space the reason is "Free space, then run again" alone.
  std::string reason_log;
  std::vector<std::string> said;
  for (const FinishPart& p : fc.parts) {
    if (p.joined) continue;
    char buf[320];
    std::snprintf(buf, sizeof buf, "%sa %s (kept part %d, %zu cubes, at %.1f, %.1f, %.1f mm) is %s the file", reason_log.empty() ? "" : "; ",
                  finish_kind_words(p.kind), p.id, p.cubes, p.centre.x, p.centre.y, p.centre.z,
                  p.present ? "apart from the body in" : "missing from");
    reason_log += buf;
  }
  const bool loses = !reason_log.empty();
  if (!check_code.empty()) {
    reason_log += std::string(reason_log.empty() ? "" : "; ") + chk.refused + " (check_code " + check_code + ")";
  } else if (chk.margin < pass_mark) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%sthe check reads %.2fx, under the job's safety margin %.2fx", reason_log.empty() ? "" : "; ",
                  chk.margin, pass_mark);
    reason_log += buf;
    said.push_back(carve_holds_needs(chk.margin, pass_mark));
  }
  if (loses) said.push_back(kCarveLosesAPart);
  if (!clean) {
    reason_log += std::string(reason_log.empty() ? "" : "; ") + "the file is not one clean solid";
    said.push_back(kCarveOpenEdges);
  }
  if (check_code == kCarveCheckFreeSpace) said.assign(1, kCarveFreeSpace);  // alone: the shape is made again after it
  const std::string reason = carve_join_reasons(said);
  const bool passes = reason.empty() && check_code.empty();
  if (!passes) std::fprintf(stderr, "[finish] does not pass: %s (on screen: \"%s\")\n", reason_log.c_str(), reason.c_str());
  // FREE SPACE FIRST (check_code free_space): the big files are given back and not made (the finished file, the
  // check's folder, the coarse fill, design.bin), so the small records (carve.json, then run.json) have the room
  const bool free_space = check_code == kCarveCheckFreeSpace;
  if (free_space) {
    std::filesystem::remove(fin_stl, ec);
    std::filesystem::remove_all(chk_dir, ec);
    std::fprintf(stderr, "[finish] free space: finished.stl and finished_check/ removed; no finished.fill.f64, no "
                 "design.bin; carve.json written with check_code free_space\n");
  }
  // the coarse fill of the finished shape (the app's own drawing of it, and a later run's start)
  {
    const std::string fp = join_path(out_dir, "finished.fill.f64");
    if (!free_space) {
      std::ofstream(fp, std::ios::binary).write(reinterpret_cast<const char*>(cf.data()), static_cast<std::streamsize>(cf.size() * sizeof(double)));
      char side[256];
      std::snprintf(side, sizeof(side), "{\"origin\": [%.17g, %.17g, %.17g], \"h\": %.17g, \"n\": [%d, %d, %d]}\n", G.origin.x,
                    G.origin.y, G.origin.z, h, G.nx, G.ny, G.nz);
      std::ofstream(fp + ".json") << side;
    }
    // the finished file as a design.bin variant on the solve grid, its own check made as lattice_variant_job remakes
    // it, and that check's fields beside it (step 14, to_carve_design.inc). With a check_code: not made after
    // free_space or out_of_memory (its own check would need the same room); after the other two, a throw of its own
    // is its refusal, so carve.json is still written (the app reads it to act on the code).
    CarveDesignWrite dw;
    if (free_space || check_code == kCarveCheckOutOfMemory) {
      dw.refused = "not made: the finish's check stopped (check_code " + check_code + ")";
    } else if (!check_code.empty()) {
      try {
        dw = carve_write_design(out_dir, setup, domain, materials.at(job.material), file, clean, step_target,
                                step_rounds);
      } catch (const std::exception& e) {
        dw = CarveDesignWrite{};
        dw.refused = std::string("not made: ") + e.what();
      }
    } else {
      dw = carve_write_design(out_dir, setup, domain, materials.at(job.material), file, clean, step_target,
                              step_rounds);
    }
    const char* beside = dw.fields_files.empty()      ? "no fields"
                         : dw.fields_files.size() > 1 ? "fields.bin, scenario_fields.bin"
                                                      : "fields.bin";
    if (dw.written) {
      std::fprintf(stderr, "[finish] design.bin: the finished file on the solve grid (a cube in by its centre) as one "
                   "variant, its own check %.3fx solid (%.3fx gated, %s), printed share %.4f, fingerprint %llu; "
                   "%.1f s\n", dw.margin, dw.margin_effective, dw.accepted ? "accepted" : "not accepted", dw.achieved,
                   static_cast<unsigned long long>(dw.fingerprint), dw.seconds);
      std::fprintf(stderr, "[finish] design.bin's gate: load path %s, the mark %.3fx; anchor cubes held %lld of %lld, "
                   "load cubes held %lld of %lld; beside it: %s\n", dw.load_path_ok ? "joined" : "NOT joined",
                   dw.margin_stop, dw.anchors_in, dw.anchors, dw.loads_in, dw.loads, beside);
    } else {
      std::fprintf(stderr, "[finish] design.bin: not written: %s\n", dw.refused.c_str());
    }
    json += ",\n  \"design\": {\"file\": " + json_str(dw.written ? "design.bin" : "") + ", \"fields\": " +
            json_str(dw.fields_files.empty() ? "" : dw.fields_files[0]) + ", \"scenario_fields\": " +
            json_str(dw.fields_files.size() > 1 ? dw.fields_files[1] : "") + ", \"refused\": " +
            json_str(dw.refused) + ", \"fingerprint\": \"" + std::to_string(dw.fingerprint) + "\", \"margin\": " +
            json_num(dw.margin) + ", \"margin_effective\": " + json_num(dw.margin_effective) + ", \"accepted\": " +
            (dw.accepted ? "true" : "false") + ", \"requested\": " + json_num(dw.requested) + ", \"achieved\": " +
            json_num(dw.achieved) + ", \"peak_mpa\": " + json_num(dw.peak_mpa) + ", \"load_path_ok\": " +
            (dw.load_path_ok ? "true" : "false") + ", \"margin_stop\": " + json_num(dw.margin_stop) +
            ", \"anchor_cubes\": [" + std::to_string(dw.anchors_in) + ", " + std::to_string(dw.anchors) +
            "], \"load_cubes\": [" + std::to_string(dw.loads_in) + ", " + std::to_string(dw.loads) +
            "], \"seconds\": " +
            json_num(dw.seconds) + "}";
  }
  // ── THE RECORD ──
  json += ",\n  \"rejoin\": [";
  for (std::size_t q = 0; q < rejoin.size(); ++q)
    json += std::string(q ? ", " : "") + "{\"part\": " + std::to_string(rejoin[q].part) + ", \"what\": " + json_str(rejoin[q].what) + "}";
  json += "],\n  \"stages\": [";
  for (std::size_t q = 0; q < reps.size(); ++q) {
    const fine::PassReport& r = reps[q].second;
    json += std::string(q ? ",\n    " : "\n    ") + "{\"stage\": " + json_str(reps[q].first) + ", \"shift_mm\": " +
            json_num(r.shift_mm) + ", \"proxy_in_mm3\": " + json_num(r.proxy_in) + ", \"proxy_out_mm3\": " + json_num(r.proxy_out) +
            ", \"specks\": " + std::to_string(r.specks) + ", \"speck_mm3\": " + json_num(r.speck_mm3) +
            ", \"pieces\": " + std::to_string(r.topo_out.pieces) + ", \"sealed_voids\": " + std::to_string(r.topo_out.sealed_voids) +
            ", \"windows\": " + std::to_string(r.topo_out.windows) + ", \"windows_in\": " + std::to_string(r.topo_in.windows) +
            ", \"kept_pieces_rejoined\": " + std::to_string(r.kept_pieces_rejoined) +
            ", \"window_blocks_repaired\": " + std::to_string(r.windows_blocks) + ", \"window_blocks_left\": " + std::to_string(r.windows_blocks_left) +
            ", \"thin_skin_points\": " + std::to_string(r.thin_points) + ", \"voids_filled\": " + std::to_string(r.voids_filled) +
            ", \"members\": " + std::to_string(r.members) + ", \"not_members\": " + std::to_string(r.not_members) +
            ", \"floor_cubes_before\": " + std::to_string(r.floor_cubes_before) + ", \"floor_cubes_after\": " + std::to_string(r.floor_cubes_after) +
            ", \"floor_cm2_before\": " + json_num(r.floor_cm2_before) + ", \"floor_cm2_after\": " + json_num(r.floor_cm2_after) +
            ", \"seconds\": " + json_num(r.seconds) + "}";
  }
  json += "],\n  \"grams_passes\": [" + passes_json + "],\n  \"weld\": " + json_str(weld_note) +
          ",\n  \"file\": {\"stl\": " + json_str(free_space ? "" : "finished.stl") + ", \"triangles\": " +
          std::to_string(file.triangles.size()) +
          ", \"bodies\": " + std::to_string(fc.bodies) + ", \"shells\": " + std::to_string(fc.shells) +
          ", \"clean\": " + (clean ? "true" : "false") + ", \"anchor_cubes\": " + std::to_string(fc.anchors) +
          ", \"anchor_cubes_held\": " + std::to_string(fc.anchors_held) + ", \"load_cubes\": " + std::to_string(fc.loads) +
          ", \"load_cubes_held\": " + std::to_string(fc.loads_held) + ", \"falls_off\": [";
  for (std::size_t q = 0; q < fc.loose.size(); ++q)
    json += std::string(q ? ", " : "") + "{\"mm3\": " + json_num(fc.loose[q].mm3) + ", \"centre\": [" + json_num(fc.loose[q].centre.x) +
            ", " + json_num(fc.loose[q].centre.y) + ", " + json_num(fc.loose[q].centre.z) + "]}";
  json += "]},\n  \"parts\": [";
  for (std::size_t q = 0; q < fc.parts.size(); ++q) {
    const FinishPart& p = fc.parts[q];
    std::string pb;
    for (const RejoinNote& r : rejoin)
      if (r.part == p.id) pb += (pb.empty() ? "" : "; ") + r.what;
    json += std::string(q ? ",\n    " : "\n    ") + "{\"part\": " + std::to_string(p.id) + ", \"kind\": " + json_str(p.kind) +
            ", \"cubes\": " + std::to_string(p.cubes) + ", \"centre\": [" + json_num(p.centre.x) + ", " + json_num(p.centre.y) +
            ", " + json_num(p.centre.z) + "], \"box\": [[" + json_num(p.lo.x) + ", " + json_num(p.lo.y) + ", " + json_num(p.lo.z) +
            "], [" + json_num(p.hi.x) + ", " + json_num(p.hi.y) + ", " + json_num(p.hi.z) + "]], \"in_file\": " + json_num(p.share) +
            ", \"present\": " + (p.present ? "true" : "false") + ", \"joined\": " + (p.joined ? "true" : "false") +
            ", \"put_back\": " + json_str(pb) + "}";
  }
  json += "],\n  \"check\": {\"margin\": " + json_num(chk.margin) + ", \"peak_mpa\": " + json_num(chk.peak) + ", \"printed_grams\": " +
          json_num(chk.grams) + ", \"solid_grams\": " + json_num(chk.solid) + ", \"target_grams\": " + json_num(target_g) +
          ", \"pass_mark\": " + json_num(pass_mark) + ", \"refused\": " + json_str(chk.refused) + ", \"seconds\": " + json_num(chk.seconds) +
          "},\n  \"passes\": " + (passes ? "true" : "false") + ", \"reason\": " + json_str(reason) +
          (check_code.empty() ? std::string() : ", \"check_code\": " + json_str(check_code)) + ", \"seconds\": " +
          json_num(since()) + "\n}\n";
  const std::string summary = join_path(out_dir, "carve.json");
  try {
    write_text_file(summary, json);
  } catch (const JobWriteError& e) {  // on screen: "Free space, then run again" (carve_words.hpp)
    std::error_code rm;
    std::filesystem::remove(summary, rm);  // never a part-written record
    throw CarveScreenError(kCarveFreeSpace, std::string("carve finish: the record could not be written: ") + e.what());
  }
  std::fprintf(stderr,
               "[finish] the file: %d body(ies), %s; anchor cubes %lld of %lld held, load cubes %lld of %lld; %zu kept "
               "parts, %s; %zu loose bod(ies) fall off\n",
               fc.bodies, clean ? "clean" : "NOT CLEAN", fc.anchors_held, fc.anchors, fc.loads_held, fc.loads,
               fc.parts.size(), fc.all_joined() ? "every one present and joined" : "NOT every one present and joined",
               fc.loose.size());
  std::printf("FINISH run %s input %s/%d/%d/%s passes %s margin %.3f grams %.2f (target %.2f) parts %zu joined %s seconds %.0f%s%s\n",
              ask.run_id.c_str(), in.input_run.c_str(), in.input_start, k, mid ? std::to_string(in.input_round).c_str() : "end",
              passes ? "true" : "false", chk.margin, chk.grams,
              target_g, fc.parts.size(), fc.all_joined() ? "all" : "not_all", since(), passes ? "" : " reason ",
              passes ? "" : reason.c_str());
  std::fflush(stdout);
  CarveJobResult res;
  res.summary_path = summary;
  return res;
}
