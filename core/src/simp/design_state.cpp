// design_state.cpp -- TO rebuild stage 6: save and load a finished design ("TOGDS"
// version 1). See topopt/design_state.hpp for the format.

#include "topopt/design_state.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace topopt {
namespace {

constexpr char kMagic[8] = {'T', 'O', 'G', 'D', 'S', 'v', '0', '1'};

std::uint64_t fnv1a(const std::string& bytes) {
  std::uint64_t h = 1469598103934665603ULL;
  for (unsigned char c : bytes) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

struct Writer {
  std::string b;
  void raw(const void* p, std::size_t n) { b.append(static_cast<const char*>(p), n); }
  void u64(std::uint64_t v) {
    unsigned char t[8];
    for (int i = 0; i < 8; ++i) t[i] = static_cast<unsigned char>(v >> (8 * i));
    raw(t, 8);
  }
  void u32(std::uint32_t v) {
    unsigned char t[4];
    for (int i = 0; i < 4; ++i) t[i] = static_cast<unsigned char>(v >> (8 * i));
    raw(t, 4);
  }
  void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
  void f64(double v) {
    std::uint64_t u;
    std::memcpy(&u, &v, 8);
    u64(u);
  }
  void str(const std::string& s) {
    u32(static_cast<std::uint32_t>(s.size()));
    raw(s.data(), s.size());
  }
  void arr(const std::vector<double>& v) {
    u64(v.size());
    for (double x : v) f64(x);
  }
};

struct Reader {
  const std::string& b;
  std::size_t p = 0, end = 0;
  bool ok = true;
  bool need(std::size_t n) {
    if (!ok || end - p < n) ok = false;
    return ok;
  }
  std::uint64_t u64() {
    if (!need(8)) return 0;
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(static_cast<unsigned char>(b[p + i])) << (8 * i);
    p += 8;
    return v;
  }
  std::uint32_t u32() {
    if (!need(4)) return 0;
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(b[p + i])) << (8 * i);
    p += 4;
    return v;
  }
  std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
  double f64() {
    const std::uint64_t u = u64();
    double v;
    std::memcpy(&v, &u, 8);
    return v;
  }
  std::string str() {
    const std::uint32_t n = u32();
    if (!need(n)) return {};
    std::string s = b.substr(p, n);
    p += n;
    return s;
  }
  std::vector<double> arr() {
    const std::uint64_t n = u64();
    if (!ok || n > (end - p) / 8) {
      ok = false;
      return {};
    }
    std::vector<double> v(static_cast<std::size_t>(n));
    for (double& x : v) x = f64();
    return v;
  }
};

bool fail(std::string* error, const std::string& why) {
  if (error != nullptr) *error = why;
  return false;
}

}  // namespace

bool design_state_save(const std::string& path, const DesignState& s, std::string* error) {
  Writer w;
  w.raw(kMagic, 8);
  w.i32(s.shape_id);
  w.i32(s.level_index);
  w.f64(s.target_margin);
  w.str(s.recipe_json);
  w.i32(s.nx);
  w.i32(s.ny);
  w.i32(s.nz);
  w.f64(s.spacing_mm);
  w.f64(s.origin.x);
  w.f64(s.origin.y);
  w.f64(s.origin.z);
  w.str(s.basis);
  const DesignStateLattice& L = s.lattice;
  w.f64(L.dx);
  w.f64(L.dy);
  w.f64(L.dz);
  w.i32(L.mx);
  w.i32(L.my);
  w.i32(L.mz);
  w.i32(L.padx);
  w.i32(L.pady);
  w.i32(L.padz);
  w.f64(L.rx);
  w.f64(L.ry);
  w.f64(L.rz);
  w.arr(s.alpha);
  w.arr(s.fill);
  w.arr(s.normalisation);
  w.u64(fnv1a(w.b));

  const std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return fail(error, "cannot open " + tmp + " for writing");
    f.write(w.b.data(), static_cast<std::streamsize>(w.b.size()));
    if (!f) return fail(error, "could not write all of " + tmp);
  }
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  if (ec) return fail(error, "could not move " + tmp + " into place: " + ec.message());
  return true;
}

bool design_state_load(const std::string& path, DesignState* out, std::string* error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return fail(error, "cannot open " + path);
  const std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (b.size() < 16) return fail(error, "too short to be a saved design");
  if (std::memcmp(b.data(), kMagic, 5) != 0) return fail(error, "not a saved design (wrong magic)");
  if (std::memcmp(b.data(), kMagic, 8) != 0) return fail(error, "a saved design of another version");
  Reader tail{b, b.size() - 8, b.size()};
  const std::uint64_t stored = tail.u64();
  if (stored != fnv1a(b.substr(0, b.size() - 8)))
    return fail(error, "damaged: the check hash does not match");

  Reader r{b, 8, b.size() - 8};
  DesignState s;
  s.shape_id = r.i32();
  s.level_index = r.i32();
  s.target_margin = r.f64();
  s.recipe_json = r.str();
  s.nx = r.i32();
  s.ny = r.i32();
  s.nz = r.i32();
  s.spacing_mm = r.f64();
  s.origin.x = r.f64();
  s.origin.y = r.f64();
  s.origin.z = r.f64();
  s.basis = r.str();
  DesignStateLattice& L = s.lattice;
  L.dx = r.f64();
  L.dy = r.f64();
  L.dz = r.f64();
  L.mx = r.i32();
  L.my = r.i32();
  L.mz = r.i32();
  L.padx = r.i32();
  L.pady = r.i32();
  L.padz = r.i32();
  L.rx = r.f64();
  L.ry = r.f64();
  L.rz = r.f64();
  s.alpha = r.arr();
  s.fill = r.arr();
  s.normalisation = r.arr();
  if (!r.ok) return fail(error, "damaged: a field runs past the end");
  if (r.p != r.end) return fail(error, "damaged: bytes left over after the last field");
  const long long knots = static_cast<long long>(L.mx) * L.my * L.mz;
  if (knots < 0 || static_cast<unsigned long long>(knots) != s.alpha.size())
    return fail(error, "inconsistent: coefficient count differs from the knot lattice");
  const long long voxels = static_cast<long long>(s.nx) * s.ny * s.nz;
  if (!s.fill.empty() && (voxels < 0 || static_cast<unsigned long long>(voxels) != s.fill.size()))
    return fail(error, "inconsistent: fill size differs from the grid");
  *out = std::move(s);
  return true;
}

}  // namespace topopt
