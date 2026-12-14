// to_carve_grid.inc -- THE PREVIEW'S GRID (carve.hpp; stage 7 step 12b, "The preview on a coarser grid; Preview /
// Final", his 12-07 ruling; docs/design/to-rebuild/stages/stage-7-app-plan.md, row 12b and B2's `carve.role`,
// `carve.resolution_fallback` and `carve_redo` rows). Included by run_job.cpp just before to_carve.inc, inside
// `namespace topopt`. Nothing in `run` calls it, and a carve without the new keys never reaches it.
//
// THE FALLBACK (carve_walk_resolution): the preview runs at the chosen Quality's resolution / 1.42 (45 for Fast's
// 64). On a coarse grid a load, anchor or kept region can fall under the job's 16-cube floor (the motor mount's split
// plate region holds 14 cubes at 43 and 13 at 44: those are refused, 45 passes). With `carve.resolution_fallback`
// (the chosen Quality's own resolution) the setup is tried one step finer at a time and the carve runs at the first
// that passes, says so, and records the resolution it used. Only the region floor moves it: every other refusal is
// refused as today.
//
// THE MOVE ACROSS GRIDS (carve_fill_to_grid): the Python's resample_fill.py, which the coarse study used for its
// start (H1's blob onto the coarse grid), for Arefine (a coarse step's design onto the normal grid) and for "Finish
// it" (up_res.py). A design is a fill; it becomes a signed distance in mm (the fill's own skin where it has one, the
// exact distance between cube centres elsewhere), is read at the target's cube centres, becomes the target's fill
// at the target's own cube size, and then THAT grid's own kept cubes are made solid and its cubes outside the
// allowed space empty, so every kept cube of the target is held. Nothing in it knows the part.

bool carve_role_from_name(const std::string& name, CarveRole* out) {
  CarveRole r;
  if (name == "final") r = CarveRole::Final;
  else if (name == "preview") r = CarveRole::Preview;
  else return false;
  if (out != nullptr) *out = r;
  return true;
}

const char* carve_role_name(CarveRole role) { return role == CarveRole::Preview ? "preview" : "final"; }

std::string carve_grid_keys_refusal(CarveRole role, int resolution, int resolution_fallback) {
  if (resolution_fallback == 0) return std::string();
  if (role != CarveRole::Preview)
    return "\"carve.resolution_fallback\" applies to a preview only (carve.role \"preview\"): a final runs at the "
           "chosen Quality's resolution";
  if (resolution_fallback <= resolution)
    return "\"carve.resolution_fallback\" " + std::to_string(resolution_fallback) +
           " must be greater than the preview's resolution " + std::to_string(resolution);
  if (resolution_fallback > 512)
    return "\"carve.resolution_fallback\" " + std::to_string(resolution_fallback) + " is over 512";
  return std::string();
}

bool carve_grid_refusal(const std::string& what, std::string* region) {
  auto digits_end = [&](std::size_t e) {
    while (e < what.size() && what[e] >= '0' && what[e] <= '9') ++e;
    return e;
  };
  // (1) A split region under the sliver floor (loadcase.cpp, kRegionSliverFloorVoxels): "region 200 "<name>" holds
  // 14 voxels at resolution 43 — under the floor of 16. ..."
  const std::string kFloor = "under the floor of ", kHolds = " voxels at resolution ";
  const std::size_t floor_at = what.find(kFloor), holds = what.find(kHolds);
  if (floor_at != std::string::npos && holds != std::string::npos && holds < floor_at) {
    if (region != nullptr) {
      std::size_t b = what.rfind("region ", holds);
      if (b == std::string::npos) b = 0;
      std::string r = what.substr(b, digits_end(floor_at + kFloor.size()) - b);
      const std::string dash = " \xE2\x80\x94 ";  // the message's " — "
      for (std::size_t p = r.find(dash); p != std::string::npos; p = r.find(dash)) r.replace(p, dash.size(), ", ");
      for (std::size_t p = r.find(" voxels"); p != std::string::npos; p = r.find(" voxels", p + 6))
        r.replace(p, 7, " cubes");
      *region = r;
    }
    return true;
  }
  // (2) A load whose faces tag no cube at this resolution (no_external_load_message, a group ZeroTagged): "group 0
  // (face 12, |F|=10 N): its faces tagged no voxels at resolution 43 — ..."; zero cubes is under the floor too.
  const std::string kNone = "tagged no voxels at resolution ";
  const std::size_t none = what.find(kNone);
  if (none != std::string::npos) {
    if (region != nullptr) {
      std::size_t b = what.rfind("group ", none);
      if (b == std::string::npos) b = none;
      std::string r = what.substr(b, digits_end(none + kNone.size()) - b);
      for (std::size_t p = r.find(" voxels"); p != std::string::npos; p = r.find(" voxels", p + 6))
        r.replace(p, 7, " cubes");
      *region = r;
    }
    return true;
  }
  // (3) The anchors of a job without a load block (to_setup.inc): "fixture faces tagged no voxels (resolution too
  // coarse ...)".
  if (what.find("fixture faces tagged no voxels") != std::string::npos) {
    if (region != nullptr) *region = "the anchor faces tagged no cube";
    return true;
  }
  return false;
}

CarveGridWalk carve_walk_resolution(int asked, int fallback, const std::function<std::string(int)>& try_at) {
  CarveGridWalk w;
  w.asked = asked;
  for (int r = asked;; ++r) {
    const std::string why = try_at(r);
    if (why.empty()) {
      w.used = r;
      return w;
    }
    std::string region;
    if (fallback <= 0 || !carve_grid_refusal(why, &region)) throw JobError(why);
    w.refused.push_back(CarveGridWalk::Refused{r, region});
    if (r >= fallback)
      throw JobError("the preview's grid: refused at every resolution from " + std::to_string(asked) + " to " +
                     std::to_string(fallback) + " (at " + std::to_string(r) + ": " + why + ")");
  }
}

namespace {

// THE EXACT SQUARED DISTANCE TRANSFORM (Felzenszwalb & Huttenlocher 2012), in cube units between cube centres: for
// every cube, the squared distance to the nearest cube where `site` is set (0 on the sites). Only the grid's own
// cubes are sites (nothing past the grid), as scipy's distance_transform_edt counts them; no site anywhere: kCarveFar.
constexpr double kCarveFar = 1e12;  // far above any squared distance on a grid of 512 cubes; q^2 stays exact beside it

void carve_dt1(const double* f, int n, double* d, int* v, double* z) {
  int k = 0;
  v[0] = 0;
  z[0] = -std::numeric_limits<double>::infinity();
  z[1] = std::numeric_limits<double>::infinity();
  for (int q = 1; q < n; ++q) {
    double s;
    for (;;) {  // z[0] is -infinity and every value is finite, so k never goes under 0
      const int p = v[k];
      s = ((f[q] + static_cast<double>(q) * q) - (f[p] + static_cast<double>(p) * p)) / (2.0 * q - 2.0 * p);
      if (s <= z[k]) {
        --k;
        continue;
      }
      break;
    }
    ++k;
    v[k] = q;
    z[k] = s;
    z[k + 1] = std::numeric_limits<double>::infinity();
  }
  k = 0;
  for (int q = 0; q < n; ++q) {
    while (z[k + 1] < q) ++k;
    const double dq = static_cast<double>(q - v[k]);
    d[q] = dq * dq + f[v[k]];
  }
}

std::vector<double> carve_edt_sq(const std::vector<char>& site, int nx, int ny, int nz) {
  const std::size_t n = static_cast<std::size_t>(nx) * ny * nz;
  std::vector<double> D(n);
  for (std::size_t c = 0; c < n; ++c) D[c] = site[c] ? 0.0 : kCarveFar;
  const int nmax = std::max(nx, std::max(ny, nz));
  std::vector<double> f(nmax), d(nmax), z(nmax + 1);
  std::vector<int> v(nmax);
  auto at = [&](int i, int j, int k) { return (static_cast<std::size_t>(k) * ny + j) * nx + i; };
  auto line = [&](int len, const std::function<std::size_t(int)>& idx) {
    for (int q = 0; q < len; ++q) f[q] = D[idx(q)];
    carve_dt1(f.data(), len, d.data(), v.data(), z.data());
    for (int q = 0; q < len; ++q) D[idx(q)] = std::min(d[q], kCarveFar);
  };
  for (int k = 0; k < nz; ++k)
    for (int j = 0; j < ny; ++j) line(nx, [&](int q) { return at(q, j, k); });
  for (int k = 0; k < nz; ++k)
    for (int i = 0; i < nx; ++i) line(ny, [&](int q) { return at(i, q, k); });
  for (int j = 0; j < ny; ++j)
    for (int i = 0; i < nx; ++i) line(nz, [&](int q) { return at(i, j, q); });
  return D;
}

}  // namespace

std::vector<double> carve_fill_to_grid(const VoxelGrid& from, const std::vector<double>& fill, const VoxelGrid& to,
                                       const std::vector<char>& allowed, const std::vector<char>& kept,
                                       CarveMoveInfo* info) {
#pragma clang fp contract(off)
  const std::size_t na = static_cast<std::size_t>(from.nx) * from.ny * from.nz;
  const std::size_t nb = static_cast<std::size_t>(to.nx) * to.ny * to.nz;
  if (fill.size() != na || allowed.size() != nb || kept.size() != nb || na == 0 || nb == 0 || !(from.spacing > 0.0) ||
      !(to.spacing > 0.0))
    throw JobError("carve: moving a design across grids: the fill, the allowed cubes or the kept cubes are not the "
                   "size of their grids");
  const double sh = from.spacing, th = to.spacing;
  // 1. The fill to a signed distance f (mm, negative inside) on `from`.
  std::vector<char> body(na), outside(na);
  for (std::size_t v = 0; v < na; ++v) {
    body[v] = fill[v] >= 0.5 ? 1 : 0;
    outside[v] = body[v] ? 0 : 1;
  }
  const std::vector<double> din2 = carve_edt_sq(outside, from.nx, from.ny, from.nz);  // a body cube to the outside
  const std::vector<double> dout2 = carve_edt_sq(body, from.nx, from.ny, from.nz);    // an outside cube to the body
  std::vector<double> f(na);
  for (std::size_t v = 0; v < na; ++v) {
    if (body[v]) {
      const double din = std::sqrt(din2[v]) * sh;
      f[v] = -(din - 0.5 * sh);
    } else {
      const double dout = std::sqrt(dout2[v]) * sh;
      f[v] = dout - 0.5 * sh;
    }
    if (fill[v] > 0.0 && fill[v] < 1.0) f[v] = (0.5 - fill[v]) * sh;  // the fill's own skin, where it has one
  }
  // 2-4. Read at `to`'s cube centres (trilinear, edges held), the fill at `to`'s cube size, its own kept zone.
  auto axis = [](double u, int m, int& i0, int& i1, double& t) {
    if (u <= 0.0) { i0 = i1 = 0; t = 0.0; return; }
    if (u >= m - 1) { i0 = i1 = m - 1; t = 0.0; return; }
    i0 = static_cast<int>(std::floor(u));
    i1 = std::min(i0 + 1, m - 1);
    t = u - i0;
  };
  auto A = [&](int i, int j, int k) { return f[(static_cast<std::size_t>(k) * from.ny + j) * from.nx + i]; };
  std::vector<double> out(nb);
  CarveMoveInfo mi;
  for (int k = 0; k < to.nz; ++k)
    for (int j = 0; j < to.ny; ++j)
      for (int i = 0; i < to.nx; ++i) {
        const std::size_t v = (static_cast<std::size_t>(k) * to.ny + j) * to.nx + i;
        const double px = to.origin.x + (i + 0.5) * th, py = to.origin.y + (j + 0.5) * th,
                     pz = to.origin.z + (k + 0.5) * th;
        int x0, x1, y0, y1, z0, z1;
        double tx, ty, tz;
        axis((px - from.origin.x) / sh - 0.5, from.nx, x0, x1, tx);
        axis((py - from.origin.y) / sh - 0.5, from.ny, y0, y1, ty);
        axis((pz - from.origin.z) / sh - 0.5, from.nz, z0, z1, tz);
        const double c00 = A(x0, y0, z0) * (1 - tx) + A(x1, y0, z0) * tx;
        const double c10 = A(x0, y1, z0) * (1 - tx) + A(x1, y1, z0) * tx;
        const double c01 = A(x0, y0, z1) * (1 - tx) + A(x1, y0, z1) * tx;
        const double c11 = A(x0, y1, z1) * (1 - tx) + A(x1, y1, z1) * tx;
        const double fv = (c00 * (1 - ty) + c10 * ty) * (1 - tz) + (c01 * (1 - ty) + c11 * ty) * tz;
        double o = std::clamp(0.5 - fv / th, 0.0, 1.0);
        if (!allowed[v]) o = 0.0;
        if (kept[v]) o = 1.0;
        out[v] = o;
      }
  if (info != nullptr) {
    double vs = 0.0, vt = 0.0;
    for (std::size_t v = 0; v < na; ++v) vs += fill[v];
    for (std::size_t v = 0; v < nb; ++v) {
      vt += out[v];
      mi.body_cubes += out[v] >= 0.5 ? 1 : 0;
      mi.kept_cubes += kept[v] ? 1 : 0;
    }
    mi.volume_from_mm3 = vs * sh * sh * sh;
    mi.volume_to_mm3 = vt * th * th * th;
    *info = mi;
  }
  return out;
}

namespace {

// THE JOB'S SETUP ON THE PREVIEW'S GRID (carve_job): with `carve.resolution_fallback` the setup one step finer at a
// time (carve_walk_resolution) and `job` set to the resolution used, so the run and every check it makes run there;
// without it, today's one setup, untouched. The log line and, with the key, a GRID line on stdout.
JobSetup carve_setup_on_grid(JobDescription& job, const StepModel& model, bool model_is_mesh,
                             const MaterialLibrary& materials, const CarveOptions& opt, CarveGridWalk* walk) {
  walk->asked = walk->used = job.resolution;
  walk->refused.clear();
  if (opt.resolution_fallback <= 0) return build_job_setup(job, model, model_is_mesh, materials);
  std::optional<JobSetup> setup;
  *walk = carve_walk_resolution(job.resolution, opt.resolution_fallback, [&](int r) -> std::string {
    JobDescription jr = job;
    jr.resolution = r;
    try {
      setup.emplace(build_job_setup(jr, model, model_is_mesh, materials));
      return std::string();
    } catch (const JobError& e) {
      return e.what();
    }
  });
  job.resolution = walk->used;
  std::string line, refused;
  for (const CarveGridWalk::Refused& x : walk->refused) {
    line += "resolution " + std::to_string(x.resolution) + " refused (" + x.region + "); ";
    refused += (refused.empty() ? "" : ",") + std::to_string(x.resolution);
  }
  std::fprintf(stderr, "[carve] preview grid: %sran at %d%s\n", line.c_str(), walk->used,
               walk->refused.empty() ? (" (the fallback up to " + std::to_string(opt.resolution_fallback) +
                                        " was not needed)").c_str()
                                     : "");
  std::printf("GRID asked=%d used=%d refused=%s fallback=%d\n", walk->asked, walk->used,
              refused.empty() ? "none" : refused.c_str(), opt.resolution_fallback);
  std::fflush(stdout);
  return std::move(*setup);
}

// carve.json's record of the grid: the role, the resolution asked and used, the fallback and what it refused.
std::string carve_grid_json(const CarveOptions& opt, const CarveGridWalk& walk) {
  std::string j = ", \"role\": \"" + std::string(carve_role_name(opt.role)) + "\", \"resolution\": " +
                  std::to_string(walk.asked) + ", \"resolution_used\": " + std::to_string(walk.used) +
                  ", \"resolution_fallback\": " +
                  (opt.resolution_fallback > 0 ? std::to_string(opt.resolution_fallback) : std::string("null")) +
                  ", \"check_resolution\": " +
                  std::to_string(opt.role == CarveRole::Preview && opt.resolution_fallback > walk.used
                                     ? opt.resolution_fallback
                                     : walk.used);
  if (opt.resolution_fallback > 0) {
    j += ", \"grid_refused\": [";
    for (std::size_t q = 0; q < walk.refused.size(); ++q)
      j += std::string(q ? ", " : "") + "{\"resolution\": " + std::to_string(walk.refused[q].resolution) +
           ", \"why\": " + json_str(walk.refused[q].region) + "}";
    j += "]";
  }
  return j;
}

// A fill file's own grid (its sidecar, as carve_read_fill finds it) and its values, on any grid: the move's input.
std::vector<double> carve_read_fill_any(const std::string& path, const std::string& flag, VoxelGrid* grid) {
  std::string side = path + ".json";
  for (const char* ext : {".f32", ".fill.f32"}) {
    const std::string e(ext);
    if (!std::filesystem::exists(side) && path.size() > e.size() &&
        path.compare(path.size() - e.size(), e.size(), e) == 0)
      side = path.substr(0, path.size() - e.size()) + ".json";
  }
  std::ifstream sj(side);
  if (!sj) throw JobError("carve " + flag + ": no sidecar for " + path + " (origin, h, n)");
  const std::string text((std::istreambuf_iterator<char>(sj)), std::istreambuf_iterator<char>());
  try {
    const flexible::json::Value doc = flexible::json::parse(text, side);
    const flexible::json::Value& jo = flexible::json::as_array(flexible::json::require(doc, "origin", side), "origin");
    const flexible::json::Value& jn = flexible::json::as_array(flexible::json::require(doc, "n", side), "n");
    if (jo.arr.size() != 3 || jn.arr.size() != 3) throw JobError("origin and n take three numbers");
    grid->spacing = flexible::json::as_number(flexible::json::require(doc, "h", side), "h");
    grid->origin = Vec3{flexible::json::as_number(jo.arr[0], "origin"), flexible::json::as_number(jo.arr[1], "origin"),
                        flexible::json::as_number(jo.arr[2], "origin")};
    grid->nx = flexible::json::as_int(jn.arr[0], "n");
    grid->ny = flexible::json::as_int(jn.arr[1], "n");
    grid->nz = flexible::json::as_int(jn.arr[2], "n");
    if (grid->nx < 1 || grid->ny < 1 || grid->nz < 1 || !(grid->spacing > 0.0)) throw JobError("not a grid");
  } catch (const JobError& e) {
    throw JobError("carve " + flag + ": " + side + ": " + e.what());
  } catch (const std::exception& e) {
    throw JobError("carve " + flag + ": " + side + ": " + e.what());
  }
  const std::size_t n = static_cast<std::size_t>(grid->nx) * grid->ny * grid->nz;
  grid->tags.assign(n, VoxelTag::Interior);  // geometry only: the move reads nx, ny, nz, spacing and origin
  std::ifstream ff(path, std::ios::binary);
  if (!ff) throw JobError("carve " + flag + ": cannot read " + path);
  const bool f64 = path.size() > 4 && path.compare(path.size() - 4, 4, ".f64") == 0;
  std::vector<double> out(n);
  if (f64) {
    ff.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n * sizeof(double)));
    if (static_cast<std::size_t>(ff.gcount()) != n * sizeof(double) || ff.peek() != std::char_traits<char>::eof())
      throw JobError("carve " + flag + ": " + path + " is not " + std::to_string(n) + " float64 values");
  } else {
    std::vector<float> raw(n);
    ff.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(n * sizeof(float)));
    if (static_cast<std::size_t>(ff.gcount()) != n * sizeof(float) || ff.peek() != std::char_traits<char>::eof())
      throw JobError("carve " + flag + ": " + path + " is not " + std::to_string(n) + " float32 values");
    for (std::size_t v = 0; v < n; ++v) out[v] = static_cast<double>(raw[v]);
  }
  for (std::size_t v = 0; v < n; ++v)
    if (!std::isfinite(out[v])) throw JobError("carve " + flag + ": a value is not a number at voxel " + std::to_string(v));
  return out;
}

// The same grid as carve_read_fill's check reads it (the counts, and the cube size and corner within 1e-4 mm).
bool carve_grid_is(const VoxelGrid& a, const VoxelGrid& g) {
  return a.nx == g.nx && a.ny == g.ny && a.nz == g.nz && std::fabs(a.spacing - g.spacing) <= 1e-4 &&
         std::fabs(a.origin.x - g.origin.x) <= 1e-4 && std::fabs(a.origin.y - g.origin.y) <= 1e-4 &&
         std::fabs(a.origin.z - g.origin.z) <= 1e-4;
}

// A fill file moved onto `G` (carve_fill_to_grid) with G's own kept zone, rounded through float32 and written as
// `<dir>/<name>.fill.f32` (+ sidecar), so a carve started from that file is this one. The log line and the record.
struct CarveMoved {
  bool moved = false;
  std::string file;  // the written file
  std::string json;  // carve.json's record
};
std::vector<double> carve_move_fill_file(const std::string& path, const std::string& flag, const VoxelGrid& from,
                                         const std::vector<double>& values, const VoxelGrid& G,
                                         const std::vector<char>& allowed, const std::vector<char>& kept,
                                         const std::string& dir, const std::string& name, CarveMoved* rec) {
  const auto t0 = std::chrono::steady_clock::now();
  CarveMoveInfo mi;
  std::vector<double> out = carve_fill_to_grid(from, values, G, allowed, kept, &mi);
  std::vector<float> f32(out.size());
  for (std::size_t v = 0; v < out.size(); ++v) {
    f32[v] = static_cast<float>(out[v]);
    out[v] = static_cast<double>(f32[v]);
  }
  std::error_code mk;
  std::filesystem::create_directories(dir, mk);
  const std::string fp = join_path(dir, name + ".fill.f32");
  std::ofstream(fp, std::ios::binary)
      .write(reinterpret_cast<const char*>(f32.data()), static_cast<std::streamsize>(f32.size() * sizeof(float)));
  char side[256];
  std::snprintf(side, sizeof(side), "{\"origin\": [%.17g, %.17g, %.17g], \"h\": %.17g, \"n\": [%d, %d, %d]}\n",
                G.origin.x, G.origin.y, G.origin.z, G.spacing, G.nx, G.ny, G.nz);
  std::ofstream(join_path(dir, name + ".json")) << side;
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::fprintf(stderr,
               "[carve] moved across grids (%s %s): %d x %d x %d at %.4f mm -> %d x %d x %d at %.4f mm by signed "
               "distance, this grid's own kept zone (%zu kept cubes held, cubes outside the allowed space empty); "
               "design volume %.1f -> %.1f cm^3 (%+.1f %%); %zu body cubes; %.1f s -> %s\n",
               flag.c_str(), path.c_str(), from.nx, from.ny, from.nz, from.spacing, G.nx, G.ny, G.nz, G.spacing,
               mi.kept_cubes, mi.volume_from_mm3 / 1000.0, mi.volume_to_mm3 / 1000.0,
               mi.volume_from_mm3 > 0.0 ? 100.0 * (mi.volume_to_mm3 / mi.volume_from_mm3 - 1.0) : 0.0, mi.body_cubes,
               secs, fp.c_str());
  char b[640];
  std::snprintf(b, sizeof(b),
                "{\"input\": %s, \"from\": {\"n\": [%d, %d, %d], \"h\": %.9f}, \"to\": {\"n\": [%d, %d, %d], \"h\": "
                "%.9f}, \"rule\": \"signed distance, this grid's own kept zone (resample_fill.py)\", "
                "\"volume_from_mm3\": %.3f, \"volume_to_mm3\": %.3f, \"body_cubes\": %zu, \"kept_cubes\": %zu, "
                "\"file\": %s}",
                json_str(path).c_str(), from.nx, from.ny, from.nz, from.spacing, G.nx, G.ny, G.nz, G.spacing,
                mi.volume_from_mm3, mi.volume_to_mm3, mi.body_cubes, mi.kept_cubes, json_str(fp).c_str());
  rec->moved = true;
  rec->file = fp;
  rec->json = b;
  return out;
}

}  // namespace
