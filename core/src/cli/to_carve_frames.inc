// to_carve_frames.inc -- THE PATH'S FRAMES AND HIS DRAWN PARTS (carve.hpp; stage 7 step 3 "Path end,
// frames as they are made, drawn parts", docs/design/to-rebuild/stages/stage-7-app-plan.md, section B row 3).
// Included by run_job.cpp just before to_carve.inc, inside `namespace topopt`. Nothing in `run` calls it.
//
// FRAMES AS THEY ARE MADE (speed idea 1). Each frame is the design the optimiser holds at that round (its
// physical density, the field the trial's snapshot meshes were drawn from at 0.5), written to frames.bin the
// moment it is made: 8 bits a cube, compressed (zlib deflate; stored as it is where the build has no zlib,
// and the header says which). THE CODE is finer near 0.5, where the surface is: a value x is written as
// q = round(255 g), g = 0.5 + 0.5 s sqrt|d| (d = 2x - 1, s its sign), and read back as x = 0.5 + 0.5 s e^2
// (e = 2q/255 - 1, s its sign). Every value keeps its side of 0.5, and next to 0.5 one step is about 1e-5
// (plain q/255 steps are 0.004 everywhere: at a shallow crossing, two cubes near 0.5, that moved the surface
// up to 0.07 mm; this code keeps it within 0.05 mm). Each frame carries two layers:
//   THE DESIGN, every cube, exactly as made (the redo and the finish start from it; it decodes to the trial's
//     snapshot mesh);
//   THE FRAME AS SHOWN, trimmed under his drawn faces as it is saved (the plan: "the engine ... trims each frame
//     as it saves it"; the trial's v3d/cadparts.py rule, in the design's own 0..1 values): only the cubes of the
//     run's TRIM ZONE (the kept cubes, the cubes beside them outside his drawn part, and the cubes in or by a
//     keep region), each written as shown. A reader shows a frame as: the design, with the trim zone's cubes
//     replaced by the shown values, at 0.5, and his drawn parts (drawn_parts.stl) with it.
//   The rule, per trim-zone cube (ramp(x mm) = clamp(0.5 + x / 2h, 0, 1), so a 0.5 surface between two cubes
//   lands where the distances say): a kept cube keeps at most ramp(max(dP - 0.3 mm, -dKZ)) (only what is inside
//   his drawn part by 0.3 mm, so a kept cube poking past a drawn face, into a drawn hole or past a drawn edge is
//   not shown and his face is the one seen); an EMPTY cube beside a kept cube and outside his part keeps at most
//   ramp(dP - 0.3 mm) (the skin between them lies under his face); inside a keep region the body is taken out
//   (at most ramp(-dK): the export draws his part exactly there); and a kept cube the carved body joins through
//   (a solid non-kept face neighbour), outside the keep regions, stays solid (at least 0.65), so no frame shows a
//   gap at a join. dP, dKZ, dK: signed distances in mm (+ inside) to his part, the kept zone and the keep regions.
//
// frames.bin, little-endian:
//   file header (72 bytes): "TOFRAME1", u32 72 (header bytes), u32 encoding (1 = deflate, 0 = stored),
//     i32 nx, ny, nz, f64 origin x, y, z (the grid's minimum corner, mm), f64 h (mm), u32 trim-zone cubes,
//     u32 trim-zone stored bytes, u32 0; then the trim zone: its cube numbers, u32 each, ascending, stored as
//     the frames are;
//   each frame: a 72-byte record header -- "FRM1", u32 72, u32 step, u32 round, u32 flags (CarveFrameFlag),
//     i32 pieces, f64 share (of the start's weight), f64 grams (printed; -1 = none), f64 margin (x the load;
//     -1 = none), u32 cubes (nx ny nz), u32 design stored bytes, f64 seconds since the carve began, u32 shown
//     stored bytes, u32 0 -- then the design (one byte a cube, cube order i + nx (j + ny k), the solve grid's
//     own), then the shown values (one byte per trim-zone cube, in the zone's order).
//
// HIS DRAWN PARTS, ONE MESH PER RUN (the trial's v3d/cadparts.py, rewritten): his drawn part P (the model the
// job read) inside the kept zone KZ (the kept cubes: protected faces, anchors and the load faces; and the
// job's keep regions), P n KZ, on a grid 3 times finer than the solve grid. P's signed distance there: the
// exact distance to his surface (MeshDistance), signed by the voxeliser's own inside test; KZ's and the keep
// regions' by the distance transform; the surface is where min(P, KZ - 0.1 mm) crosses 0 (the caps where KZ
// cuts P sit 0.1 mm inside KZ's face, so the carved body's own face is the one seen there). Any imported part:
// nothing in it is placed by hand.

namespace {

// ── HIS DRAWN PARTS AND THE TRIM ZONE ──────────────────────────────────────────────────────────────────
struct CarveTrim {
  std::vector<std::uint32_t> zone;   // solve-grid cubes whose shown value may differ from the design, ascending
  std::vector<unsigned char> role;   // per zone cube: 1 kept; 2 a non-kept cube beside a kept one, outside his part
  std::vector<double> cap_kept;      // role 1: ramp(max(dP - 0.3, -dKZ))
  std::vector<double> cap_out;       // role 2: ramp(dP - 0.3)
  std::vector<double> cap_keep;      // ramp(-dK) (1 with no keep region near)
  std::vector<char> in_keep;         // the cube's centre is inside a keep region (no join rule there)
};

struct CarveDrawn {
  TriangleMesh mesh;             // his drawn parts (P n KZ); empty when not asked for
  CarveTrim trim;
  double sample_mm = 0.0;        // the fine grid's spacing (a third of a cube)
  long long samples = 0;         // fine samples in the block around the kept zone
  long long measured = 0;        // of them, measured to his surface for the mesh
  double seconds = 0.0;
};

CarveDrawn carve_drawn(const VoxelGrid& G, const std::vector<char>& keptm, const TriangleMesh& part,
                       const std::vector<KeepRegion>& keeps, bool want_mesh) {
  const auto t0 = std::chrono::steady_clock::now();
  CarveDrawn out;
  constexpr int kSub = 3;               // fine samples a cube
  constexpr int kMargin = 3;            // fine samples beyond the outer cube centres (one cube)
  constexpr double kCapMm = 0.1;        // the caps sit this far inside the kept zone's face
  constexpr double kUnderMm = 0.3;      // the shown body stays this far under his drawn faces
  const double h = G.spacing, s = h / kSub;
  out.sample_mm = s;
  if (part.triangles.empty()) return out;
  // The block: the kept cubes and the keep regions, 2 cubes around, inside the grid.
  int lo[3] = {G.nx, G.ny, G.nz}, hi[3] = {-1, -1, -1};
  auto grow_block = [&](int i, int j, int k) {
    const int c[3] = {i, j, k};
    for (int a = 0; a < 3; ++a) {
      lo[a] = std::min(lo[a], c[a]);
      hi[a] = std::max(hi[a], c[a]);
    }
  };
  for (int k = 0; k < G.nz; ++k)
    for (int j = 0; j < G.ny; ++j)
      for (int i = 0; i < G.nx; ++i)
        if (keptm[G.index(i, j, k)] != 0) grow_block(i, j, k);
  const int dims[3] = {G.nx, G.ny, G.nz};
  const double org[3] = {G.origin.x, G.origin.y, G.origin.z};
  for (const KeepRegion& r : keeps) {
    const double mn[3] = {r.min.x, r.min.y, r.min.z}, mx[3] = {r.max.x, r.max.y, r.max.z};
    int a0[3], a1[3];
    bool inside = true;
    for (int a = 0; a < 3; ++a) {
      a0[a] = std::max(0, static_cast<int>(std::floor((mn[a] - org[a]) / h)));
      a1[a] = std::min(dims[a] - 1, static_cast<int>(std::floor((mx[a] - org[a]) / h)));
      if (a0[a] > a1[a]) inside = false;
    }
    if (!inside) continue;
    grow_block(a0[0], a0[1], a0[2]);
    grow_block(a1[0], a1[1], a1[2]);
  }
  if (hi[0] < 0) return out;
  for (int a = 0; a < 3; ++a) {
    lo[a] = std::max(0, lo[a] - 2);
    hi[a] = std::min(dims[a] - 1, hi[a] + 2);
  }
  // The fine grid: sample m (0-based) sits at cube lo's centre + (m - kMargin) s, so every cube centre in the
  // block is a sample; its minimum corner is half a sample below the first.
  VoxelGrid F;
  F.nx = kSub * (hi[0] - lo[0]) + 1 + 2 * kMargin;
  F.ny = kSub * (hi[1] - lo[1]) + 1 + 2 * kMargin;
  F.nz = kSub * (hi[2] - lo[2]) + 1 + 2 * kMargin;
  F.spacing = s;
  F.origin = Vec3{G.origin.x + (lo[0] + 0.5) * h - (kMargin + 0.5) * s,
                  G.origin.y + (lo[1] + 0.5) * h - (kMargin + 0.5) * s,
                  G.origin.z + (lo[2] + 0.5) * h - (kMargin + 0.5) * s};
  F.tags.assign(static_cast<std::size_t>(F.nx) * F.ny * F.nz, VoxelTag::Empty);
  const std::size_t fn = F.voxel_count();
  out.samples = static_cast<long long>(fn);
  // P's inside test: the voxeliser's own (+Z winding through each sample).
  const VoxelGrid inP = voxelize_onto_grid(part, F);
  // The kept zone on the fine grid: the sample's cube is kept, or a keep region holds the sample.
  auto cube_of = [&](int m, int lo_a, int n_a) {
    const int mm = kSub * lo_a - kMargin + m;  // samples from cube 0's centre
    return std::clamp(static_cast<int>(std::floor(mm / static_cast<double>(kSub) + 0.5)), 0, n_a - 1);
  };
  std::vector<char> kz(fn, 0), ink(fn, 0);
  bool any_kz = false, any_out = false, any_k = false, any_notk = false;
  for (int c = 0; c < F.nz; ++c) {
    const int ck = cube_of(c, lo[2], G.nz);
    for (int b = 0; b < F.ny; ++b) {
      const int cj = cube_of(b, lo[1], G.ny);
      for (int a = 0; a < F.nx; ++a) {
        const std::size_t e = F.index(a, b, c);
        bool in_k = false;
        if (!keeps.empty()) {
          const Vec3 p{F.origin.x + (a + 0.5) * s, F.origin.y + (b + 0.5) * s, F.origin.z + (c + 0.5) * s};
          for (const KeepRegion& r : keeps)
            if (r.contains(p)) {
              in_k = true;
              break;
            }
        }
        const bool in = in_k || keptm[G.index(cube_of(a, lo[0], G.nx), cj, ck)] != 0;
        kz[e] = in ? 1 : 0;
        ink[e] = in_k ? 1 : 0;
        (in ? any_kz : any_out) = true;
        (in_k ? any_k : any_notk) = true;
      }
    }
  }
  if (!any_kz || !any_out) return out;
  const std::vector<double> dkz_neg = voxel_signed_distance_mm(F, kz);  // negative inside
  std::vector<double> dk_neg;
  if (any_k && any_notk) dk_neg = voxel_signed_distance_mm(F, ink);
  const MeshDistance md(part);
  auto fine_of_cube = [&](int i, int j, int k) {
    return F.index(kMargin + kSub * (i - lo[0]), kMargin + kSub * (j - lo[1]), kMargin + kSub * (k - lo[2]));
  };
  auto dP_at = [&](std::size_t e, const Vec3& p) {
    const double ud = md.unsigned_distance(p);
    return inP.tags[e] != VoxelTag::Empty ? ud : -ud;
  };
  // THE TRIM ZONE, on the solve grid (every cube of it lies inside the block).
  auto ramp = [&](double x) { return std::clamp(0.5 + x / (2.0 * h), 0.0, 1.0); };
  CarveTrim& T = out.trim;
  for (int k = lo[2]; k <= hi[2]; ++k)
    for (int j = lo[1]; j <= hi[1]; ++j)
      for (int i = lo[0]; i <= hi[0]; ++i) {
        const std::size_t v = G.index(i, j, k);
        const std::size_t e = fine_of_cube(i, j, k);
        const bool kept = keptm[v] != 0;
        bool beside = false;
        if (!kept)
          for (int dk = -1; dk <= 1 && !beside; ++dk)
            for (int dj = -1; dj <= 1 && !beside; ++dj)
              for (int di = -1; di <= 1 && !beside; ++di) {
                const int a = i + di, b = j + dj, c = k + dk;
                if (a < 0 || b < 0 || c < 0 || a >= G.nx || b >= G.ny || c >= G.nz) continue;
                if (keptm[G.index(a, b, c)] != 0) beside = true;
              }
        const double dk = dk_neg.empty() ? (any_k ? 1e9 : -1e9) : -dk_neg[e];
        const bool near_keep = dk > -h;
        if (!kept && !beside && !near_keep) continue;
        const Vec3 p{G.origin.x + (i + 0.5) * h, G.origin.y + (j + 0.5) * h, G.origin.z + (k + 0.5) * h};
        const double dp = (kept || beside) ? dP_at(e, p) : 0.0;
        unsigned char role = 0;
        if (kept) role = 1;
        else if (beside && dp < 0.0) role = 2;
        if (role == 0 && !near_keep) continue;
        T.zone.push_back(static_cast<std::uint32_t>(v));
        T.role.push_back(role);
        T.cap_kept.push_back(role == 1 ? ramp(std::max(dp - kUnderMm, dkz_neg[e])) : 1.0);
        T.cap_out.push_back(role == 2 ? ramp(dp - kUnderMm) : 1.0);
        T.cap_keep.push_back(near_keep ? ramp(-dk) : 1.0);
        T.in_keep.push_back(dk > 0.0 ? 1 : 0);
      }
  // HIS DRAWN PARTS (asked once per run).
  if (want_mesh) {
    std::vector<double> f(fn, 0.0);
    for (std::size_t e = 0; e < fn; ++e) {
      const double dkz = -dkz_neg[e];
      if (!(dkz > -2.0 * s)) {
        f[e] = dkz - kCapMm;  // far outside the kept zone: outside, whatever P is
        continue;
      }
      const int a = static_cast<int>(e % static_cast<std::size_t>(F.nx));
      const int b = static_cast<int>((e / static_cast<std::size_t>(F.nx)) % static_cast<std::size_t>(F.ny));
      const int c = static_cast<int>(e / (static_cast<std::size_t>(F.nx) * static_cast<std::size_t>(F.ny)));
      const Vec3 p{F.origin.x + (a + 0.5) * s, F.origin.y + (b + 0.5) * s, F.origin.z + (c + 0.5) * s};
      f[e] = std::min(dP_at(e, p), dkz - kCapMm);
      ++out.measured;
    }
    out.mesh = marching_cubes(F.nx, F.ny, F.nz, s, F.origin, f, 0.0);
  }
  out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return out;
}

// THE CODE (8 bits, finer near 0.5; the head of this file).
unsigned char carve_code(double x) {
  const double d = 2.0 * std::clamp(x, 0.0, 1.0) - 1.0;
  const double g = 0.5 + 0.5 * (d < 0.0 ? -std::sqrt(-d) : std::sqrt(d));
  return static_cast<unsigned char>(std::lround(g * 255.0));
}
double carve_uncode(unsigned char q) {
  const double e = 2.0 * q / 255.0 - 1.0;
  return 0.5 + 0.5 * (e < 0.0 ? -e * e : e * e);
}

// The frame as shown: the trim zone's values (to_carve_frames.inc's head), from the design `d`.
void carve_shown(const VoxelGrid& G, const std::vector<char>& keptm, const CarveTrim& T, const std::vector<double>& d,
                 std::vector<unsigned char>& shown) {
  shown.resize(T.zone.size());
  for (std::size_t z = 0; z < T.zone.size(); ++z) {
    const std::size_t v = T.zone[z];
    const double rho = std::clamp(d[v], 0.0, 1.0);
    double x = rho;
    if (T.role[z] == 1) x = std::min(x, T.cap_kept[z]);
    if (T.role[z] == 2 && rho < 0.5) x = std::min(x, T.cap_out[z]);
    x = std::min(x, T.cap_keep[z]);
    if (T.role[z] == 1 && T.in_keep[z] == 0 && rho > 0.5) {
      const int i = static_cast<int>(v % static_cast<std::size_t>(G.nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(G.nx)) % static_cast<std::size_t>(G.ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(G.nx) * static_cast<std::size_t>(G.ny)));
      const int nb[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
      bool join = false;
      for (const auto& o : nb) {
        const int a = i + o[0], b = j + o[1], c = k + o[2];
        if (a < 0 || b < 0 || c < 0 || a >= G.nx || b >= G.ny || c >= G.nz) continue;
        const std::size_t u = G.index(a, b, c);
        if (keptm[u] == 0 && d[u] > 0.5) join = true;
      }
      if (join) x = std::max(x, std::min(rho, 0.65));
    }
    shown[z] = carve_code(x);
  }
}

// ── THE FRAMES FILE ─────────────────────────────────────────────────────────────────────────────────────
enum CarveFrameFlag : std::uint32_t {
  kFrameStepEnd = 1u,         // the step's last frame (its design, after the rejoin)
  kFrameGramsChecked = 2u,    // grams from the full check (else about, or none when grams < 0)
  kFrameMarginChecked = 4u,   // margin from the full check
  kFrameMarginAbout = 8u,     // margin = the run's own probe (the run's estimate); neither bit: none yet
  kFrameFirstSplit = 16u,     // the first step whose last round is in 2 or more pieces (before the rejoin)
  kFramePathEnd = 32u,        // the path ends here (fails, breaks or the ladder's last step)
  kFrameFails = 64u,          // this step's check is under the pass mark
  kFrameBreaks = 128u,        // after the rejoin a kept part is loose or a kept cube unprinted
};

struct CarveFrame {
  int step = 0, round = 0;
  std::uint32_t flags = 0;
  int pieces = 0;          // bodies of (printed OR kept cubes) holding kept cubes, 26-joined (before the rejoin)
  double share = 0.0;      // the frame's weight, a share of the start's (the reference's)
  double grams = -1.0;     // printed grams: checked at a step's end, about in between (-1 = none)
  double margin = -1.0;    // strength, x the load: checked at a step's end, the run's estimate in between
  double estimate = -1.0;  // step 8b: the run's own estimate at this frame (its latest probe this step, read as the
                           // full check reads it), whatever the check mode; -1 = none yet this step
  double t = 0.0;          // seconds since the carve began
  int joined = -1;         // every kept cube in ONE printed body (1) or not (0); -1 = not measured (a frame between
                           // step ends with check_frames "step_ends")
  double check_s = -1.0;   // check_frames "every_frame": its own full check's seconds (-1 = none ran on it)
  std::string check_refused;  // ... and why it gave no reading (empty: it read, or none ran)
  // ... and that why as the finish's machine code (finish_check_code, carve_words.hpp section 3; empty: it read, or
  // none ran), for a step's end check too. In memory only (not in carve.json's frames, not in resume.json): the
  // redo's pick reads it (to_carve.inc), and a redo is never carried on.
  std::string check_code;
  std::uint64_t offset = 0;  // where its record starts in frames.bin
  std::uint32_t bytes = 0;   // its record, header included
};

void carve_put_u32(std::vector<unsigned char>& b, std::uint32_t v) {
  unsigned char c[4];
  std::memcpy(c, &v, 4);
  b.insert(b.end(), c, c + 4);
}
void carve_put_f64(std::vector<unsigned char>& b, double v) {
  unsigned char c[8];
  std::memcpy(c, &v, 8);
  b.insert(b.end(), c, c + 8);
}

class CarveFrameFile {
 public:
  // `resume_at` > 0 (stage 7 step 15, a stopped start carried on): the file is the stopped run's; its head must be the
  // one this run would write (the same grid and trim zone), it is cut back to `resume_at` (the end of the last step
  // end frame the stopped run recorded) and the frames carry on from there.
  CarveFrameFile(const std::string& path, const VoxelGrid& G, const std::vector<char>& keptm, const CarveTrim& trim,
                 std::uint64_t resume_at = 0)
      : path_(path), n_(G.voxel_count()), G_(G), keptm_(keptm), trim_(trim) {
    const std::vector<unsigned char> b = head(G, trim);
    if (resume_at > 0) {
      std::vector<unsigned char> had(b.size());
      {
        std::ifstream in(path, std::ios::binary);
        in.read(reinterpret_cast<char*>(had.data()), static_cast<std::streamsize>(had.size()));
        if (!in || had != b)
          throw JobError("carve: resume: the stopped run's frames file " + path + " is not this run's (its head differs)");
      }
      std::error_code ec;
      const std::uint64_t size = std::filesystem::file_size(path, ec);
      if (ec || size < resume_at || resume_at < b.size())
        throw JobError("carve: resume: the stopped run's frames file " + path + " is shorter than its record");
      std::filesystem::resize_file(path, resume_at, ec);
      if (ec) throw JobError("carve: resume: cannot cut the frames file " + path + " back: " + ec.message());
      out_.open(path, std::ios::binary | std::ios::in | std::ios::out);
      if (!out_)  // on screen: "Free space, then run again" (carve_words.hpp)
        throw CarveScreenError(kCarveFreeSpace, "carve: cannot write the frames file " + path);
      out_.seekp(static_cast<std::streamoff>(resume_at));
      at_ = resume_at;
      return;
    }
    out_.open(path, std::ios::binary | std::ios::trunc);
    if (!out_)  // on screen: "Free space, then run again" (carve_words.hpp)
      throw CarveScreenError(kCarveFreeSpace, "carve: cannot write the frames file " + path);
    errno = 0;
    out_.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    out_.flush();
    if (!out_) fail_write("its head");
    at_ = b.size();
  }
  static std::vector<unsigned char> head(const VoxelGrid& G, const CarveTrim& trim) {
    std::vector<unsigned char> zb(trim.zone.size() * 4);
    if (!zb.empty()) std::memcpy(zb.data(), trim.zone.data(), zb.size());
    std::vector<unsigned char> zs;
    pack(zb, zs);
    std::vector<unsigned char> b;
    const char magic[8] = {'T', 'O', 'F', 'R', 'A', 'M', 'E', '1'};
    b.insert(b.end(), magic, magic + 8);
    carve_put_u32(b, kHead);
    carve_put_u32(b, compressed() ? 1u : 0u);
    carve_put_u32(b, static_cast<std::uint32_t>(G.nx));
    carve_put_u32(b, static_cast<std::uint32_t>(G.ny));
    carve_put_u32(b, static_cast<std::uint32_t>(G.nz));
    carve_put_f64(b, G.origin.x);
    carve_put_f64(b, G.origin.y);
    carve_put_f64(b, G.origin.z);
    carve_put_f64(b, G.spacing);
    carve_put_u32(b, static_cast<std::uint32_t>(trim.zone.size()));
    carve_put_u32(b, static_cast<std::uint32_t>(zs.size()));
    carve_put_u32(b, 0);
    b.insert(b.end(), zs.begin(), zs.end());
    return b;
  }
  static bool compressed() {
#ifdef TOPOPT_HAVE_ZLIB
    return true;
#else
    return false;
#endif
  }
  std::uint64_t size() const { return at_; }
  const std::string& path() const { return path_; }

  // Appends the frame (the design and the frame as shown, 8 bits a cube) and fills in where it went.
  void add(CarveFrame& f, const std::vector<double>& density) {
    if (density.size() != n_) throw JobError("carve: a frame is not on the solve grid");
    raw_.resize(n_);
    for (std::size_t v = 0; v < n_; ++v) raw_[v] = carve_code(density[v]);
    pack(raw_, packed_);
    carve_shown(G_, keptm_, trim_, density, shown_);
    pack(shown_, packed_shown_);
    std::vector<unsigned char> b;
    const char magic[4] = {'F', 'R', 'M', '1'};
    b.insert(b.end(), magic, magic + 4);
    carve_put_u32(b, kHead);
    carve_put_u32(b, static_cast<std::uint32_t>(f.step));
    carve_put_u32(b, static_cast<std::uint32_t>(f.round));
    carve_put_u32(b, f.flags);
    carve_put_u32(b, static_cast<std::uint32_t>(f.pieces));
    carve_put_f64(b, f.share);
    carve_put_f64(b, f.grams);
    carve_put_f64(b, f.margin);
    carve_put_u32(b, static_cast<std::uint32_t>(n_));
    carve_put_u32(b, static_cast<std::uint32_t>(packed_.size()));
    carve_put_f64(b, f.t);
    carve_put_u32(b, static_cast<std::uint32_t>(packed_shown_.size()));
    carve_put_u32(b, 0);
    errno = 0;
    out_.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    out_.write(reinterpret_cast<const char*>(packed_.data()), static_cast<std::streamsize>(packed_.size()));
    out_.write(reinterpret_cast<const char*>(packed_shown_.data()), static_cast<std::streamsize>(packed_shown_.size()));
    out_.flush();
    if (!out_) fail_write("frame " + std::to_string(f.round) + " of step " + std::to_string(f.step));
    f.offset = at_;
    f.bytes = static_cast<std::uint32_t>(b.size() + packed_.size() + packed_shown_.size());
    at_ += f.bytes;
  }

  // TEST (--frames-stl): the frame as a reader gets it, read back from the file on disk and decoded: the
  // design, or (shown) the design with the trim zone's shown values.
  std::vector<double> read_back(const CarveFrame& f, bool shown) const {
    std::ifstream in(path_, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(f.offset));
    std::vector<unsigned char> head(kHead);
    in.read(reinterpret_cast<char*>(head.data()), kHead);
    std::uint32_t cubes = 0, stored = 0, stored_shown = 0;
    std::memcpy(&cubes, head.data() + 48, 4);
    std::memcpy(&stored, head.data() + 52, 4);
    std::memcpy(&stored_shown, head.data() + 64, 4);
    if (!in || std::memcmp(head.data(), "FRM1", 4) != 0 || cubes != n_)
      throw JobError("carve: a frame did not read back");
    std::vector<unsigned char> s(stored), r, ss(stored_shown), rs;
    in.read(reinterpret_cast<char*>(s.data()), stored);
    in.read(reinterpret_cast<char*>(ss.data()), stored_shown);
    unpack(s, n_, r);
    std::vector<double> d(n_);
    for (std::size_t v = 0; v < n_; ++v) d[v] = carve_uncode(r[v]);
    if (shown) {
      unpack(ss, trim_.zone.size(), rs);
      for (std::size_t z = 0; z < trim_.zone.size(); ++z) d[trim_.zone[z]] = carve_uncode(rs[z]);
    }
    return d;
  }

 private:
  static constexpr std::uint32_t kHead = 72;
  static void pack(const std::vector<unsigned char>& in, std::vector<unsigned char>& out) {
#ifdef TOPOPT_HAVE_ZLIB
    uLongf len = compressBound(static_cast<uLong>(in.size()));
    out.resize(len);
    if (compress2(out.data(), &len, in.data(), static_cast<uLong>(in.size()), 6) != Z_OK)
      throw JobError("carve: a frame did not compress");
    out.resize(len);
#else
    out = in;
#endif
  }
  static void unpack(const std::vector<unsigned char>& in, std::size_t n, std::vector<unsigned char>& out) {
    out.resize(n);
#ifdef TOPOPT_HAVE_ZLIB
    uLongf len = static_cast<uLongf>(n);
    if (n > 0 && (uncompress(out.data(), &len, in.data(), static_cast<uLong>(in.size())) != Z_OK || len != n))
      throw JobError("carve: a frame did not decompress");
#else
    out = in;
#endif
  }
  // A WRITE THAT FAILS (release 30; a full disk or any other write error): the carve stops with "Free space, then
  // run again" (carve_words.hpp) and leaves no half-written frames file: it is closed and removed. It is written in
  // place, not under another name, because it is read while the run goes (the FRAME lines' offsets). Nothing carries
  // on from it: the start ends "failed", and only a stopped run carries on (carve_run_state).
  [[noreturn]] void fail_write(const std::string& what) {
    const int err = errno;
    out_.close();
    std::error_code ec;
    std::filesystem::remove(path_, ec);
    throw CarveScreenError(kCarveFreeSpace, "carve: cannot write the frames file " + path_ + " (" + what +
                                                (err != 0 ? ": " + std::string(std::strerror(err)) : std::string()) +
                                                "): " + (ec ? "it could not be removed: " + ec.message()
                                                            : std::string("the part written was removed")));
  }
  std::string path_;
  std::size_t n_ = 0;
  const VoxelGrid& G_;
  const std::vector<char>& keptm_;
  const CarveTrim& trim_;
  std::ofstream out_;
  std::uint64_t at_ = 0;
  std::vector<unsigned char> raw_, packed_, shown_, packed_shown_;
};

// JOINED (the step end's rule, carve_job): every kept cube in ONE printed body (26-connected cubes over 0.5, the
// engine's own bodies) and none unprinted.
bool carve_joined(const VoxelGrid& G, const std::vector<double>& d, const std::vector<std::size_t>& kept_voxels) {
  if (d.size() != G.voxel_count()) return false;
  const PrintedBodies pb = printed_bodies(G, d, 0.5);
  int body = -1;
  for (const std::size_t v : kept_voxels) {
    const int b = v < pb.body_of_voxel.size() ? pb.body_of_voxel[v] : -1;
    if (b < 0 || (body >= 0 && b != body)) return false;
    body = b;
  }
  return true;
}

// THE PIECES of a design before the rejoin (the coordinator's 12-05 split test, path_split.py): the bodies
// of (printed cubes, density over 0.5, OR kept cubes), 26-joined, that hold a kept cube. 2 or more = split.
int carve_pieces(const VoxelGrid& G, const std::vector<double>& d, const std::vector<char>& keptm,
                 const std::vector<std::size_t>& kept_voxels, std::vector<int>& lab) {
  const std::size_t n = G.voxel_count();
  if (d.size() != n || keptm.size() != n) return 0;
  lab.assign(n, 0);
  auto in = [&](std::size_t v) { return keptm[v] != 0 || d[v] > 0.5; };
  int pieces = 0;
  std::vector<std::size_t> stack;
  for (const std::size_t s : kept_voxels) {
    if (lab[s] != 0) continue;
    ++pieces;
    lab[s] = pieces;
    stack.assign(1, s);
    while (!stack.empty()) {
      const std::size_t v = stack.back();
      stack.pop_back();
      const int i = static_cast<int>(v % static_cast<std::size_t>(G.nx));
      const int j = static_cast<int>((v / static_cast<std::size_t>(G.nx)) % static_cast<std::size_t>(G.ny));
      const int k = static_cast<int>(v / (static_cast<std::size_t>(G.nx) * static_cast<std::size_t>(G.ny)));
      for (int dk = -1; dk <= 1; ++dk)
        for (int dj = -1; dj <= 1; ++dj)
          for (int di = -1; di <= 1; ++di) {
            const int a = i + di, b = j + dj, c = k + dk;
            if (a < 0 || b < 0 || c < 0 || a >= G.nx || b >= G.ny || c >= G.nz) continue;
            const std::size_t u = G.index(a, b, c);
            if (lab[u] != 0 || !in(u)) continue;
            lab[u] = pieces;
            stack.push_back(u);
          }
    }
  }
  return pieces;
}

}  // namespace
