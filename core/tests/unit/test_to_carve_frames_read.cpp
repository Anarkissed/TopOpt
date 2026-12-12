// Stage 7 step 20: the app's frames.bin reader (carve_frames_read.hpp) on hand-made files laid out exactly as
// to_carve_frames.inc writes them, stored and (with zlib) deflated: the header and the trim zone, every frame's
// numbers, the design and the shown values, a frame still being written (not listed until it is whole), and the
// mesh (the engine's marching cubes on the same values). The real files of both parts are held to the engine's own
// read-back meshes (--frames-stl) by the step's mark, outside this test.
#include "topopt/carve_frames_read.hpp"
#include "topopt/stl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef TOPOPT_HAVE_ZLIB
#include <zlib.h>
#endif

using namespace topopt;

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
  if (!ok) ++failures;
}

void put_u32(std::vector<unsigned char>& b, std::uint32_t v) {
  unsigned char c[4];
  std::memcpy(c, &v, 4);
  b.insert(b.end(), c, c + 4);
}
void put_f64(std::vector<unsigned char>& b, double v) {
  unsigned char c[8];
  std::memcpy(c, &v, 8);
  b.insert(b.end(), c, c + 8);
}

std::vector<unsigned char> pack(const std::vector<unsigned char>& in, bool deflate) {
  if (!deflate) return in;
#ifdef TOPOPT_HAVE_ZLIB
  uLongf len = compressBound(static_cast<uLong>(in.size()));
  std::vector<unsigned char> out(len);
  compress2(out.data(), &len, in.data(), static_cast<uLong>(in.size()), 6);
  out.resize(len);
  return out;
#else
  return in;
#endif
}

// The writer's code (to_carve_frames.inc carve_code), for the test's own values.
unsigned char code(double x) {
  const double d = 2.0 * std::fmin(std::fmax(x, 0.0), 1.0) - 1.0;
  const double g = 0.5 + 0.5 * (d < 0.0 ? -std::sqrt(-d) : std::sqrt(d));
  return static_cast<unsigned char>(std::lround(g * 255.0));
}

struct Made {
  int step, round;
  std::uint32_t flags;
  int pieces;
  double share, grams, margin, t;
  std::vector<unsigned char> design, shown;
};

const int NX = 6, NY = 5, NZ = 4;
const std::vector<std::uint32_t> ZONE = {3, 17, 44, 90, 119};

std::vector<unsigned char> file_head(bool deflate) {
  std::vector<unsigned char> zb(ZONE.size() * 4);
  std::memcpy(zb.data(), ZONE.data(), zb.size());
  const std::vector<unsigned char> zs = pack(zb, deflate);
  std::vector<unsigned char> b;
  const char magic[8] = {'T', 'O', 'F', 'R', 'A', 'M', 'E', '1'};
  b.insert(b.end(), magic, magic + 8);
  put_u32(b, 72);
  put_u32(b, deflate ? 1u : 0u);
  put_u32(b, NX), put_u32(b, NY), put_u32(b, NZ);
  put_f64(b, -12.5), put_f64(b, 3.25), put_f64(b, 0.0);
  put_f64(b, 2.1);
  put_u32(b, static_cast<std::uint32_t>(ZONE.size()));
  put_u32(b, static_cast<std::uint32_t>(zs.size()));
  put_u32(b, 0);
  b.insert(b.end(), zs.begin(), zs.end());
  return b;
}

std::vector<unsigned char> record(const Made& m, bool deflate) {
  const std::vector<unsigned char> p = pack(m.design, deflate), ps = pack(m.shown, deflate);
  std::vector<unsigned char> b;
  const char magic[4] = {'F', 'R', 'M', '1'};
  b.insert(b.end(), magic, magic + 4);
  put_u32(b, 72);
  put_u32(b, static_cast<std::uint32_t>(m.step));
  put_u32(b, static_cast<std::uint32_t>(m.round));
  put_u32(b, m.flags);
  put_u32(b, static_cast<std::uint32_t>(m.pieces));
  put_f64(b, m.share), put_f64(b, m.grams), put_f64(b, m.margin);
  put_u32(b, NX * NY * NZ);
  put_u32(b, static_cast<std::uint32_t>(p.size()));
  put_f64(b, m.t);
  put_u32(b, static_cast<std::uint32_t>(ps.size()));
  put_u32(b, 0);
  b.insert(b.end(), p.begin(), p.end());
  b.insert(b.end(), ps.begin(), ps.end());
  return b;
}

Made frame(int step, int round, double centre) {
  Made m{step, round, step == 2 ? kCarveFrameStepEnd | kCarveFrameGramsChecked | kCarveFrameMarginChecked : kCarveFrameMarginAbout,
         1, 1.0 - 0.1 * step, 40.0 + step, 3.5 - 0.2 * step, 10.0 * step + round, {}, {}};
  const int n = NX * NY * NZ;
  m.design.resize(n);
  for (int k = 0; k < NZ; ++k)
    for (int j = 0; j < NY; ++j)
      for (int i = 0; i < NX; ++i) {
        const double r = std::sqrt((i - 2.5) * (i - 2.5) + (j - 2.0) * (j - 2.0) + (k - 1.5) * (k - 1.5));
        m.design[i + NX * (j + NY * k)] = code(1.0 - r / (2.0 * centre));
      }
  for (std::size_t z = 0; z < ZONE.size(); ++z) m.shown.push_back(code(0.1 + 0.2 * static_cast<double>(z)));
  return m;
}

void write(const std::string& p, const std::vector<unsigned char>& b) {
  std::ofstream o(p, std::ios::binary | std::ios::trunc);
  o.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}
void append(const std::string& p, const std::vector<unsigned char>& b, std::size_t upto) {
  std::ofstream o(p, std::ios::binary | std::ios::app);
  o.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(upto));
}

bool same_mesh(const TriangleMesh& a, const TriangleMesh& b) {
  if (a.vertices.size() != b.vertices.size() || a.triangles != b.triangles) return false;
  for (std::size_t v = 0; v < a.vertices.size(); ++v)
    if (std::memcmp(&a.vertices[v], &b.vertices[v], sizeof(Vec3)) != 0) return false;
  return true;
}

void run(bool deflate, const std::string& dir) {
  const std::string tag = deflate ? "deflate: " : "stored: ";
  const std::string p = dir + (deflate ? "/frames_deflate.bin" : "/frames_stored.bin");
  const Made a = frame(1, 5, 1.6), b = frame(2, 10, 2.2);
  const std::vector<unsigned char> ra = record(a, deflate), rb = record(b, deflate);
  std::vector<unsigned char> all = file_head(deflate);
  all.insert(all.end(), ra.begin(), ra.end());
  write(p, all);
  append(p, rb, rb.size() - 7);  // frame b still being written

  CarveFramesReader rd(p);
  check(rd.nx() == NX && rd.ny() == NY && rd.nz() == NZ && rd.spacing() == 2.1 && rd.origin().x == -12.5 &&
            rd.origin().y == 3.25 && rd.trim_zone_size() == ZONE.size() && rd.compressed() == deflate,
        tag + "the header and the trim zone");
  check(rd.frames().size() == 1, tag + "a frame still being written is not listed");
  const CarveFrameInfo& f = rd.frames()[0];
  check(f.step == 1 && f.round == 5 && f.flags == kCarveFrameMarginAbout && f.pieces == 1 && f.share == a.share &&
            f.grams == a.grams && f.margin == a.margin && f.seconds == a.t && f.offset == file_head(deflate).size(),
        tag + "frame 0's numbers");

  const std::vector<double> d = rd.values(0, false), s = rd.values(0, true);
  bool design_ok = d.size() == static_cast<std::size_t>(NX * NY * NZ), shown_ok = design_ok;
  for (std::size_t v = 0; design_ok && v < d.size(); ++v) design_ok = d[v] == carve_frame_uncode(a.design[v]);
  for (std::size_t v = 0; shown_ok && v < s.size(); ++v) {
    double want = carve_frame_uncode(a.design[v]);
    for (std::size_t z = 0; z < ZONE.size(); ++z)
      if (ZONE[z] == v) want = carve_frame_uncode(a.shown[z]);
    shown_ok = s[v] == want;
  }
  check(design_ok, tag + "the design, every cube");
  check(shown_ok, tag + "the frame as shown: the trim zone's values in place, the rest the design");
  check(same_mesh(rd.mesh(0, false), marching_cubes(NX, NY, NZ, 2.1, Vec3{-12.5, 3.25, 0.0}, d, 0.5)) &&
            !rd.mesh(0, false).empty(),
        tag + "the mesh is the engine's marching cubes of the same values");

  {
    std::ofstream o(p, std::ios::binary | std::ios::app);
    o.write(reinterpret_cast<const char*>(rb.data() + rb.size() - 7), 7);
  }
  check(rd.refresh() == 1 && rd.frames().size() == 2 && rd.frames()[1].step == 2 &&
            (rd.frames()[1].flags & kCarveFrameStepEnd) != 0,
        tag + "refresh picks up the frame once it is whole");
  const std::vector<double> d1 = rd.values(1, false);
  bool ok1 = true;
  for (std::size_t v = 0; ok1 && v < d1.size(); ++v) ok1 = d1[v] == carve_frame_uncode(b.design[v]);
  check(ok1, tag + "frame 1's design");
  check(rd.refresh() == 0, tag + "a second refresh adds nothing");

  bool threw = false;
  try {
    (void)rd.values(2, false);
  } catch (const std::out_of_range&) {
    threw = true;
  }
  check(threw, tag + "a frame past the end is refused");
}

// THE MARK (--compare OUT): a real run's frames (topopt_cli carve ... --frames-stl --out OUT) meshed by this reader
// and written as STL, byte for byte against the engine's own read-back meshes of the same frames
// (OUT/frames_stl/r<step>_i<round>[_end]_q8.stl for the design, ..._shown.stl for the frame as shown).
int compare(const std::string& out) {
  CarveFramesReader rd(out + "/frames.bin");
  const std::string tmp = (std::filesystem::temp_directory_path() / "carve_frames_read_compare.stl").string();
  int same = 0, differ = 0, missing = 0;
  std::vector<double> ms;
  auto bytes = [](const std::string& p) {
    std::ifstream in(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  for (std::size_t k = 0; k < rd.frames().size(); ++k) {
    const CarveFrameInfo& f = rd.frames()[k];
    char nm[64];
    std::snprintf(nm, sizeof(nm), "r%u_i%04u%s", f.step, f.round, (f.flags & kCarveFrameStepEnd) ? "_end" : "");
    for (const bool shown : {false, true}) {
      const std::string ref = out + "/frames_stl/" + nm + (shown ? "_shown.stl" : "_q8.stl");
      if (!std::filesystem::exists(ref)) {
        ++missing;
        continue;
      }
      const auto t0 = std::chrono::steady_clock::now();
      const TriangleMesh m = rd.mesh(k, shown);
      ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      write_stl_file(tmp, m);
      if (bytes(tmp) == bytes(ref)) ++same; else { ++differ; std::printf("DIFF  %s%s\n", nm, shown ? "_shown" : "_q8"); }
    }
  }
  std::filesystem::remove(tmp);
  std::sort(ms.begin(), ms.end());
  std::printf("frames %zu (%dx%dx%d, %s); meshes compared %d: SAME %d, DIFFER %d; no engine mesh %d\n",
              rd.frames().size(), rd.nx(), rd.ny(), rd.nz(), rd.compressed() ? "deflate" : "stored", same + differ,
              same, differ, missing);
  if (!ms.empty())
    std::printf("read + mesh per frame on this Mac, 1 thread: median %.1f ms, slowest %.1f ms\n", ms[ms.size() / 2],
                ms.back());
  const bool ok = differ == 0 && same > 0;
  std::printf("%s\n", ok ? "ALL SAME" : "FAILED");
  return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::string(argv[1]) == "--compare") return compare(argv[2]);

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "test_to_carve_frames_read";
  std::filesystem::create_directories(dir);

  bool code_ok = true;
  for (int q = 0; q < 256; ++q) {
    const double x = carve_frame_uncode(static_cast<unsigned char>(q));
    code_ok = code_ok && x >= 0.0 && x <= 1.0 && code(x) == q && ((q < 128) == (x < 0.5));
  }
  check(code_ok, "the 8-bit code reads back to itself, every value on its own side of 0.5");

  run(false, dir.string());
#ifdef TOPOPT_HAVE_ZLIB
  run(true, dir.string());
#else
  std::printf("SKIP  deflate: this build has no zlib\n");
#endif

  bool threw = false;
  write((dir / "not_frames.bin").string(), std::vector<unsigned char>(80, 7));
  try {
    CarveFramesReader bad((dir / "not_frames.bin").string());
  } catch (const std::runtime_error&) {
    threw = true;
  }
  check(threw, "a file that is not a frames file is refused");

  std::filesystem::remove_all(dir);
  std::printf("%s (%d failed)\n", failures == 0 ? "ALL PASS" : "FAILED", failures);
  return failures == 0 ? 0 : 1;
}
