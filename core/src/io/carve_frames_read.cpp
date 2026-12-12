// carve_frames_read.cpp -- a run's frames.bin read back for the app (carve_frames_read.hpp; stage 7 step 20).
#include "topopt/carve_frames_read.hpp"

#include <cstring>
#include <fstream>
#include <stdexcept>

#ifdef TOPOPT_HAVE_ZLIB
#include <zlib.h>
#endif

namespace topopt {

namespace {

constexpr std::uint32_t kHead = 72;

std::uint32_t get_u32(const unsigned char* p) {
  std::uint32_t v = 0;
  std::memcpy(&v, p, 4);
  return v;
}
std::int32_t get_i32(const unsigned char* p) {
  std::int32_t v = 0;
  std::memcpy(&v, p, 4);
  return v;
}
double get_f64(const unsigned char* p) {
  double v = 0.0;
  std::memcpy(&v, p, 8);
  return v;
}

std::uint64_t file_size(std::ifstream& in) {
  in.clear();
  in.seekg(0, std::ios::end);
  const std::streamoff end = in.tellg();
  return end < 0 ? 0 : static_cast<std::uint64_t>(end);
}

// The writer's unpack: n bytes back out of the stored ones (inflated, or as they are).
void unpack(const std::vector<unsigned char>& in, std::size_t n, std::uint32_t encoding, const std::string& path,
            std::vector<unsigned char>& out) {
  out.resize(n);
  if (n == 0) return;
  if (encoding == 1u) {
#ifdef TOPOPT_HAVE_ZLIB
    uLongf len = static_cast<uLongf>(n);
    if (uncompress(out.data(), &len, in.data(), static_cast<uLong>(in.size())) != Z_OK || len != n)
      throw std::runtime_error("frames: a frame in " + path + " did not decompress");
#else
    throw std::runtime_error("frames: " + path + " is compressed and this build reads no compressed frames");
#endif
  } else {
    if (in.size() != n) throw std::runtime_error("frames: a frame in " + path + " did not read back");
    out = in;
  }
}

}  // namespace

double carve_frame_uncode(unsigned char q) {
  const double e = 2.0 * q / 255.0 - 1.0;
  return 0.5 + 0.5 * (e < 0.0 ? -e * e : e * e);
}

CarveFramesReader::CarveFramesReader(const std::string& path) : path_(path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("frames: cannot open " + path);
  unsigned char fh[kHead];
  in.read(reinterpret_cast<char*>(fh), kHead);
  if (!in || std::memcmp(fh, "TOFRAME1", 8) != 0 || get_u32(fh + 8) != kHead)
    throw std::runtime_error("frames: " + path + " is not a frames file");
  encoding_ = get_u32(fh + 12);
  if (encoding_ > 1u) throw std::runtime_error("frames: " + path + " has an unknown encoding");
#ifndef TOPOPT_HAVE_ZLIB
  if (encoding_ == 1u)
    throw std::runtime_error("frames: " + path + " is compressed and this build reads no compressed frames");
#endif
  nx_ = get_i32(fh + 16);
  ny_ = get_i32(fh + 20);
  nz_ = get_i32(fh + 24);
  origin_ = {get_f64(fh + 28), get_f64(fh + 36), get_f64(fh + 44)};
  h_ = get_f64(fh + 52);
  if (nx_ < 1 || ny_ < 1 || nz_ < 1 || !(h_ > 0.0))
    throw std::runtime_error("frames: " + path + " has no grid");
  const std::uint32_t zone_n = get_u32(fh + 60);
  const std::uint32_t zone_stored = get_u32(fh + 64);
  std::vector<unsigned char> zs(zone_stored), zb;
  if (zone_stored > 0) in.read(reinterpret_cast<char*>(zs.data()), zone_stored);
  if (!in) throw std::runtime_error("frames: the trim zone in " + path + " did not read back");
  unpack(zs, static_cast<std::size_t>(zone_n) * 4u, encoding_, path_, zb);
  zone_.resize(zone_n);
  if (zone_n > 0) std::memcpy(zone_.data(), zb.data(), zb.size());
  const std::size_t n = static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_) * static_cast<std::size_t>(nz_);
  for (std::uint32_t z : zone_)
    if (z >= n) throw std::runtime_error("frames: the trim zone in " + path + " is off the grid");
  next_ = kHead + static_cast<std::uint64_t>(zone_stored);
  refresh();
}

std::size_t CarveFramesReader::refresh() {
  std::ifstream in(path_, std::ios::binary);
  if (!in) return 0;
  const std::uint64_t size = file_size(in);
  const std::uint32_t cubes =
      static_cast<std::uint32_t>(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_) * static_cast<std::size_t>(nz_));
  std::size_t added = 0;
  while (next_ + kHead <= size) {
    unsigned char rh[kHead];
    in.clear();
    in.seekg(static_cast<std::streamoff>(next_));
    in.read(reinterpret_cast<char*>(rh), kHead);
    if (!in) break;
    if (std::memcmp(rh, "FRM1", 4) != 0 || get_u32(rh + 4) != kHead || get_u32(rh + 48) != cubes)
      throw std::runtime_error("frames: a frame record in " + path_ + " did not read back");
    CarveFrameInfo f;
    f.step = get_u32(rh + 8);
    f.round = get_u32(rh + 12);
    f.flags = get_u32(rh + 16);
    f.pieces = get_i32(rh + 20);
    f.share = get_f64(rh + 24);
    f.grams = get_f64(rh + 32);
    f.margin = get_f64(rh + 40);
    f.design_bytes = get_u32(rh + 52);
    f.seconds = get_f64(rh + 56);
    f.shown_bytes = get_u32(rh + 64);
    f.offset = next_;
    const std::uint64_t end = next_ + kHead + f.design_bytes + f.shown_bytes;
    if (end > size) break;  // still being written: the next refresh takes it
    frames_.push_back(f);
    next_ = end;
    ++added;
  }
  return added;
}

std::vector<double> CarveFramesReader::values(std::size_t k, bool shown) const {
  if (k >= frames_.size()) throw std::out_of_range("frames: no frame " + std::to_string(k) + " in " + path_);
  const CarveFrameInfo& f = frames_[k];
  const std::size_t n = static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_) * static_cast<std::size_t>(nz_);
  std::ifstream in(path_, std::ios::binary);
  in.seekg(static_cast<std::streamoff>(f.offset + kHead));
  std::vector<unsigned char> s(f.design_bytes), r;
  if (f.design_bytes > 0) in.read(reinterpret_cast<char*>(s.data()), f.design_bytes);
  if (!in) throw std::runtime_error("frames: frame " + std::to_string(k) + " in " + path_ + " did not read back");
  unpack(s, n, encoding_, path_, r);
  std::vector<double> d(n);
  for (std::size_t v = 0; v < n; ++v) d[v] = carve_frame_uncode(r[v]);
  if (shown) {
    std::vector<unsigned char> ss(f.shown_bytes), rs;
    if (f.shown_bytes > 0) in.read(reinterpret_cast<char*>(ss.data()), f.shown_bytes);
    if (!in) throw std::runtime_error("frames: frame " + std::to_string(k) + " in " + path_ + " did not read back");
    unpack(ss, zone_.size(), encoding_, path_, rs);
    for (std::size_t z = 0; z < zone_.size(); ++z) d[zone_[z]] = carve_frame_uncode(rs[z]);
  }
  return d;
}

TriangleMesh CarveFramesReader::mesh(std::size_t k, bool shown) const {
  return marching_cubes(nx_, ny_, nz_, h_, origin_, values(k, shown), 0.5);
}

}  // namespace topopt
