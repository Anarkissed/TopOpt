// test_to_stage6_state -- TO rebuild stage 6, "continue from a finished design":
// a saved design reads back bit for bit (awkward doubles included), the same
// state writes the same bytes, and a damaged, cut short or foreign file is
// refused with a plain reason. Milliseconds; two small files in the temp folder,
// removed at the end.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "topopt/design_state.hpp"

using namespace topopt;

static int g_fail = 0;
static void check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what.c_str());
  if (!ok) ++g_fail;
}

static bool same_bits(const std::vector<double>& a, const std::vector<double>& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * 8) == 0);
}

static std::string slurp(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main() {
  DesignState s;
  s.shape_id = 2;
  s.level_index = 1;
  s.target_margin = 1.75;
  s.recipe_json = "{\"id\":2,\"kind\":\"holes\"}";
  s.nx = 8;
  s.ny = 6;
  s.nz = 4;
  s.spacing_mm = 0.45;
  s.origin = {-3.25, 0.0, 12.5};
  s.basis = "wendland";
  s.lattice = {4.0, 4.0, 4.0, 5, 4, 3, 1, 1, 1, 8.0, 8.0, 8.0};
  s.alpha.resize(60);
  for (std::size_t i = 0; i < s.alpha.size(); ++i) s.alpha[i] = std::sin(0.37 * i) * 1e3;
  s.alpha[0] = -0.0;
  s.alpha[1] = std::numeric_limits<double>::denorm_min();
  s.alpha[2] = 1.0 / 3.0;
  s.fill.resize(8 * 6 * 4);
  for (std::size_t i = 0; i < s.fill.size(); ++i) s.fill[i] = (i % 7) / 6.0;
  s.normalisation = {1.2345678901234567, 0.987654321};

  const std::filesystem::path dir = std::filesystem::temp_directory_path();
  const std::string p1 = (dir / "to_stage6_state_a.togds").string();
  const std::string p2 = (dir / "to_stage6_state_b.togds").string();
  std::string err;
  check(design_state_save(p1, s, &err) && design_state_save(p2, s, &err), "save twice: " + (err.empty() ? std::string("ok") : err));
  const std::string bytes = slurp(p1);
  check(!bytes.empty() && bytes == slurp(p2), "the same state writes the same " + std::to_string(bytes.size()) + " bytes");

  DesignState r;
  const bool loaded = design_state_load(p1, &r, &err);
  check(loaded && r.shape_id == 2 && r.level_index == 1 && r.target_margin == 1.75 &&
            r.recipe_json == s.recipe_json && r.nx == 8 && r.ny == 6 && r.nz == 4 &&
            r.spacing_mm == 0.45 && r.origin.x == -3.25 && r.origin.z == 12.5 &&
            r.basis == "wendland" && r.lattice.mx == 5 && r.lattice.mz == 3 &&
            r.lattice.rx == 8.0 && same_bits(r.alpha, s.alpha) && same_bits(r.fill, s.fill) &&
            same_bits(r.normalisation, s.normalisation) && std::signbit(r.alpha[0]),
        "round trip: every field back bit for bit (-0, a denormal and 1/3 included)");

  // Refusals: one byte flipped; cut short; another file.
  auto refused = [&](const std::string& content, const char* what) {
    std::ofstream(p2, std::ios::binary | std::ios::trunc).write(content.data(), static_cast<std::streamsize>(content.size()));
    DesignState x;
    x.shape_id = 99;
    std::string why;
    const bool ok = design_state_load(p2, &x, &why);
    check(!ok && x.shape_id == 99 && !why.empty(), std::string(what) + ": refused (" + why + ")");
  };
  std::string flipped = bytes;
  flipped[bytes.size() / 2] = static_cast<char>(flipped[bytes.size() / 2] ^ 0x10);
  refused(flipped, "one byte flipped");
  refused(bytes.substr(0, bytes.size() - 20), "cut short");
  refused(std::string("PK\x03\x04 not a design at all, just some bytes"), "another kind of file");

  // A state whose coefficient count disagrees with its lattice is refused too.
  DesignState bad = s;
  bad.alpha.pop_back();
  design_state_save(p2, bad, &err);
  DesignState y;
  std::string why;
  check(!design_state_load(p2, &y, &why), "coefficients that do not fit the lattice: refused (" + why + ")");

  std::filesystem::remove(p1);
  std::filesystem::remove(p2);
  std::printf("%s (%d failed)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
  return g_fail == 0 ? 0 : 1;
}
