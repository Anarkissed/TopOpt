#include "topopt/job.hpp"

#include "topopt/grading.hpp"

#include "topopt/lattice.hpp"
#include "topopt/lattice_gen.hpp"  // lattice_gen_topology_names: the LIVE set
#include "topopt/lattice_types.hpp"  // R4: the per-type cell-mode verdicts

#include "topopt/cell_plan.hpp"  // cell_size_mode_from_name (the ONE mode vocabulary)
#include "topopt/lattice_algorithm.hpp"  // the ONE algorithm vocabulary (§4)
#include "topopt/flexible/job_block.hpp"  // the Flexible stage block

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace topopt {
namespace {

// --- Minimal JSON parser ----------------------------------------------------
//
// job.json is small and read-only to the CLI, and ARCHITECTURE §4 locks the
// dependency set (no JSON library), so this mirrors the module-local parser
// the materials loader and settings engine use: a purpose-built recursive-
// descent parser over objects/arrays/strings/numbers/booleans/null. It rejects
// malformed input rather than repairing it, and is kept internal to this
// module (no speculative shared "json" API).

struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type = Type::Null;
  double num = 0.0;
  std::string str;
  std::vector<JsonValue> arr;
  std::vector<std::pair<std::string, JsonValue>> obj;  // insertion order
};

class JsonParser {
 public:
  explicit JsonParser(const std::string& s) : s_(s) {}

  JsonValue parse() {
    skip_ws();
    JsonValue v = parse_value();
    skip_ws();
    if (pos_ != s_.size()) fail("trailing characters after JSON value");
    return v;
  }

 private:
  const std::string& s_;
  std::size_t pos_ = 0;

  [[noreturn]] void fail(const std::string& msg) {
    throw JobError("job.json parse error at offset " + std::to_string(pos_) +
                   ": " + msg);
  }

  char peek() {
    if (pos_ >= s_.size()) fail("unexpected end of input");
    return s_[pos_];
  }

  void skip_ws() {
    while (pos_ < s_.size()) {
      char c = s_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  JsonValue parse_value() {
    skip_ws();
    char c = peek();
    switch (c) {
      case '{':
        return parse_object();
      case '[':
        return parse_array();
      case '"': {
        JsonValue v;
        v.type = JsonValue::Type::String;
        v.str = parse_string();
        return v;
      }
      case 't':
      case 'f':
        return parse_bool();
      case 'n':
        return parse_null();
      default:
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        fail(std::string("unexpected character '") + c + "'");
    }
  }

  JsonValue parse_object() {
    JsonValue v;
    v.type = JsonValue::Type::Object;
    ++pos_;  // consume '{'
    skip_ws();
    if (peek() == '}') {
      ++pos_;
      return v;
    }
    while (true) {
      skip_ws();
      if (peek() != '"') fail("expected string key in object");
      std::string key = parse_string();
      skip_ws();
      if (peek() != ':') fail("expected ':' after object key");
      ++pos_;  // consume ':'
      JsonValue val = parse_value();
      v.obj.emplace_back(std::move(key), std::move(val));
      skip_ws();
      char n = peek();
      ++pos_;
      if (n == ',') continue;
      if (n == '}') break;
      fail("expected ',' or '}' in object");
    }
    return v;
  }

  JsonValue parse_array() {
    JsonValue v;
    v.type = JsonValue::Type::Array;
    ++pos_;  // consume '['
    skip_ws();
    if (peek() == ']') {
      ++pos_;
      return v;
    }
    while (true) {
      v.arr.push_back(parse_value());
      skip_ws();
      char n = peek();
      ++pos_;
      if (n == ',') continue;
      if (n == ']') break;
      fail("expected ',' or ']' in array");
    }
    return v;
  }

  JsonValue parse_bool() {
    if (s_.compare(pos_, 4, "true") == 0) {
      pos_ += 4;
      JsonValue v;
      v.type = JsonValue::Type::Bool;
      v.num = 1.0;
      return v;
    }
    if (s_.compare(pos_, 5, "false") == 0) {
      pos_ += 5;
      JsonValue v;
      v.type = JsonValue::Type::Bool;
      v.num = 0.0;
      return v;
    }
    fail("invalid literal");
  }

  JsonValue parse_null() {
    if (s_.compare(pos_, 4, "null") == 0) {
      pos_ += 4;
      return JsonValue{};  // Type::Null
    }
    fail("invalid literal");
  }

  JsonValue parse_number() {
    std::size_t start = pos_;
    if (peek() == '-') ++pos_;
    if (pos_ >= s_.size()) fail("invalid number");
    if (s_[pos_] == '0') {
      ++pos_;
    } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
      while (pos_ < s_.size() && std::isdigit((unsigned char)s_[pos_])) ++pos_;
    } else {
      fail("invalid number");
    }
    if (pos_ < s_.size() && s_[pos_] == '.') {
      ++pos_;
      if (pos_ >= s_.size() || !std::isdigit((unsigned char)s_[pos_]))
        fail("invalid number: expected digit after '.'");
      while (pos_ < s_.size() && std::isdigit((unsigned char)s_[pos_])) ++pos_;
    }
    if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
      if (pos_ >= s_.size() || !std::isdigit((unsigned char)s_[pos_]))
        fail("invalid number: expected digit in exponent");
      while (pos_ < s_.size() && std::isdigit((unsigned char)s_[pos_])) ++pos_;
    }
    JsonValue v;
    v.type = JsonValue::Type::Number;
    // std::stod throws on a number a double cannot hold (1e999 overflows; a
    // tiny one such as 1e-999 underflows and is reported the same way). The
    // grammar above has already checked the text, so invalid_argument is not
    // expected, but both become the parser's own JobError rather than escaping
    // as a crash (the reviewer's ruling (3), 2026-12-09).
    const std::string text = s_.substr(start, pos_ - start);
    try {
      v.num = std::stod(text);
    } catch (const std::out_of_range&) {
      pos_ = start;
      fail("number out of range: " + text);
    } catch (const std::invalid_argument&) {
      pos_ = start;
      fail("invalid number: " + text);
    }
    return v;
  }

  std::string parse_string() {
    ++pos_;  // consume opening quote
    std::string out;
    while (true) {
      if (pos_ >= s_.size()) fail("unterminated string");
      char c = s_[pos_++];
      if (c == '"') break;
      if (c == '\\') {
        if (pos_ >= s_.size()) fail("unterminated escape");
        char e = s_[pos_++];
        switch (e) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          default: fail("unsupported string escape");
        }
      } else {
        out.push_back(c);
      }
    }
    return out;
  }
};

// --- Schema helpers -----------------------------------------------------------

[[noreturn]] void schema_fail(const std::string& msg) {
  throw JobError("job.json: " + msg);
}

// ── ★ ONE GATE FOR A TOPOLOGY ID (task 2026-09-28-lattice-types-core) ───────
// Both `lattice.topology` and `grading.topology` came through a literal
// `!= "octet"` test. That was correct while octet was the only type and it is the
// wrong SHAPE for a round that adds eight: it conflates "I have never heard of this
// id" with "I know this id and it is not ready", and it would have to be edited in
// two places for every go-live.
//
// ★ AND "READY" IS BOTH SETS, NOT ONE (M6, reviewer 2026-09-30). DECISIONS
// 2026-09-28 item 2: a type is offered only when core reports it both GENERATABLE and
// CERTIFIABLE. An earlier draft of this gate asked only about the generatable set,
// which would have refused FCC with the wrong reason -- FCC's tensor rows are landed,
// so what it lacks is a generator, and a user told "not certifiable" would go looking
// for the wrong thing. `lattice_type_readiness` asks both and names which is missing.
//
// Today no type is live, so this refuses exactly what the literal test refused: which
// jobs core accepts is UNCHANGED. Only the message changes.
void require_live_topology(const std::string& id, const char* where) {
  const std::vector<std::string> gen = topopt::lattice_gen_topology_names();
  const std::vector<std::string> cert = topopt::lattice_certifiable_topology_names();
  const topopt::LatticeTypeReadiness r =
      topopt::lattice_type_readiness(id, gen, cert);
  if (r == topopt::LatticeTypeReadiness::Live) return;

  std::string live;
  for (const std::string& n : gen) {
    bool both = false;
    for (const std::string& c : cert) if (c == n) { both = true; break; }
    if (both) live += (live.empty() ? "" : ", ") + ("\"" + n + "\"");
  }
  if (live.empty()) live = "(none)";

  const std::string head = std::string(where) + " \"topology\": \"" + id + "\" ";
  const std::string tail = " Types available now: " + live + ".";
  switch (r) {
    case topopt::LatticeTypeReadiness::UnknownId:
      schema_fail(head + "is not a lattice topology core knows." + tail);
    case topopt::LatticeTypeReadiness::NotGeneratable:
      schema_fail(head +
                  "is CERTIFIABLE -- its tensor rows are landed -- but core has no "
                  "GENERATOR for it yet, so it cannot be built "
                  "(docs/design/lattice-types, R1)." + tail);
    case topopt::LatticeTypeReadiness::NotCertifiable:
      schema_fail(head +
                  "can be GENERATED but core has no validated cubic tensor rows for "
                  "it, so it cannot be certified -- and every user-facing result is "
                  "certified (M6)." + tail);
    case topopt::LatticeTypeReadiness::NotEither:
      schema_fail(head +
                  "is a topology core knows but can neither generate nor certify "
                  "yet." + tail);
    case topopt::LatticeTypeReadiness::Live:
      break;   // returned above
  }
}

// A maintainer-comment key: ignored everywhere (the demo fixture's _comment /
// _fixture_note / _gravity_note / _output_note).
bool is_comment_key(const std::string& key) {
  return !key.empty() && key[0] == '_';
}

// Reject any non-comment key of `v` that is not in `allowed`. `where` names the
// object in the diagnostic.
void reject_unknown_keys(const JsonValue& v,
                         const std::vector<std::string>& allowed,
                         const std::string& where) {
  for (const auto& kv : v.obj) {
    if (is_comment_key(kv.first)) continue;
    bool known = false;
    for (const std::string& a : allowed) {
      if (kv.first == a) {
        known = true;
        break;
      }
    }
    if (!known) schema_fail("unknown key \"" + kv.first + "\" in " + where);
  }
}

// Find required/optional key. Returns nullptr when absent.
const JsonValue* find_key(const JsonValue& v, const std::string& key) {
  for (const auto& kv : v.obj) {
    if (kv.first == key) return &kv.second;
  }
  return nullptr;
}

const JsonValue& require_key(const JsonValue& v, const std::string& key,
                             const std::string& where) {
  const JsonValue* found = find_key(v, key);
  if (found == nullptr)
    schema_fail("missing required key \"" + key + "\" in " + where);
  return *found;
}

// Short %g text for a number inside a schema diagnostic.
std::string fmt_g(double v) {
  char b[32];
  std::snprintf(b, sizeof(b), "%.4g", v);
  return std::string(b);
}

std::string require_string(const JsonValue& v, const std::string& name) {
  if (v.type != JsonValue::Type::String)
    schema_fail("\"" + name + "\" must be a string");
  return v.str;
}

std::string require_nonempty_string(const JsonValue& v,
                                    const std::string& name) {
  std::string s = require_string(v, name);
  if (s.empty()) schema_fail("\"" + name + "\" must be a non-empty string");
  return s;
}

double require_number(const JsonValue& v, const std::string& name) {
  if (v.type != JsonValue::Type::Number)
    schema_fail("\"" + name + "\" must be a number");
  if (!std::isfinite(v.num)) schema_fail("\"" + name + "\" must be finite");
  return v.num;
}

int require_positive_int(const JsonValue& v, const std::string& name) {
  const double d = require_number(v, name);
  if (d < 1.0 || d != std::floor(d))
    schema_fail("\"" + name + "\" must be an integer >= 1");
  return static_cast<int>(d);
}

const JsonValue& require_object(const JsonValue& v, const std::string& name) {
  if (v.type != JsonValue::Type::Object)
    schema_fail("\"" + name + "\" must be an object");
  return v;
}

// One geometric face selector ({"kind":"cylindrical","radius_mm":r}) — the same
// locked GEOMETRIC selection fixture_faces uses (never a raw OCCT face index).
// Shared by fixture_faces, loadcase anchors, and load-group faces so all three
// enforce identical selector semantics.
JobFaceSelector parse_face_selector(const JsonValue& sel, const std::string& where) {
  if (sel.type != JsonValue::Type::Object)
    schema_fail("every " + where + " entry must be a selector object");
  reject_unknown_keys(sel, {"kind", "radius_mm"}, "a " + where + " selector");
  JobFaceSelector s;
  s.kind = require_nonempty_string(
      require_key(sel, "kind", "a " + where + " selector"), "kind");
  if (s.kind != "cylindrical")
    schema_fail("selector \"kind\" must be \"cylindrical\" (got \"" + s.kind +
                "\")");
  s.radius_mm = require_number(
      require_key(sel, "radius_mm", "a " + where + " selector"), "radius_mm");
  if (!(s.radius_mm > 0.0)) schema_fail("selector \"radius_mm\" must be > 0");
  return s;
}

// A non-empty array of face selectors.
std::vector<JobFaceSelector> parse_selector_array(const JsonValue& v,
                                                  const std::string& where) {
  if (v.type != JsonValue::Type::Array)
    schema_fail("\"" + where + "\" must be an array");
  if (v.arr.empty())
    schema_fail("\"" + where + "\" must contain at least one selector");
  std::vector<JobFaceSelector> out;
  for (const JsonValue& sel : v.arr) out.push_back(parse_face_selector(sel, where));
  return out;
}

// A non-empty array of non-negative integers (raw B-rep face ids).
std::vector<int> parse_int_array(const JsonValue& v, const std::string& name) {
  if (v.type != JsonValue::Type::Array)
    schema_fail("\"" + name + "\" must be an array");
  if (v.arr.empty())
    schema_fail("\"" + name + "\" must contain at least one id");
  std::vector<int> out;
  for (const JsonValue& e : v.arr) {
    const double d = require_number(e, name + " entry");
    if (d < 0.0 || d != std::floor(d))
      schema_fail("every \"" + name + "\" entry must be a non-negative integer");
    out.push_back(static_cast<int>(d));
  }
  return out;
}

// A 3-number array -> Vec3.
Vec3 parse_vec3(const JsonValue& v, const std::string& name) {
  if (v.type != JsonValue::Type::Array || v.arr.size() != 3)
    schema_fail("\"" + name + "\" must be an array of 3 numbers");
  double d[3];
  for (int i = 0; i < 3; ++i)
    d[i] = require_number(v.arr[static_cast<std::size_t>(i)], name + " component");
  return Vec3{d[0], d[1], d[2]};
}

// An axis-aligned box {"min":[x,y,z],"max":[x,y,z]}, min <= max componentwise.
JobBox parse_box(const JsonValue& v, const std::string& name) {
  require_object(v, name);
  reject_unknown_keys(v, {"min", "max"}, name);
  JobBox b;
  b.min = parse_vec3(require_key(v, "min", name), name + ".min");
  b.max = parse_vec3(require_key(v, "max", name), name + ".max");
  if (b.max.x < b.min.x || b.max.y < b.min.y || b.max.z < b.min.z)
    schema_fail("\"" + name + "\" max must be >= min componentwise");
  return b;
}

// An ORIENTED keep region (ruling 2026-10-26 23:48), keys as in parse_job. The frame
// is stored right-handed and exactly orthonormal: a box's axes are checked to 1e-4
// and then re-orthonormalized (a box is symmetric, so flipping the third axis to make
// the frame right-handed is the same region); a cylinder's frame is built about its
// unit axis. min/max become the bounding box.
KeepRegion parse_oriented_keep_region(const JsonValue& kv, bool cylinder) {
  const std::string where = cylinder ? "an oriented cylinder keep region"
                                     : "an oriented box keep region";
  auto dot3 = [](const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
  auto unit = [&](const Vec3& a) {
    const double n = std::sqrt(dot3(a, a));
    return Vec3{a.x / n, a.y / n, a.z / n};
  };
  auto cross3 = [](const Vec3& a, const Vec3& b) {
    return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
  };
  KeepRegion k;
  k.cylinder = cylinder;
  k.oriented = true;
  if (cylinder) {
    reject_unknown_keys(kv, {"shape", "axis_point", "axis_dir", "radius_mm", "half_length_mm"},
                        where);
    k.center = parse_vec3(require_key(kv, "axis_point", where), "keep region axis_point");
    const Vec3 d = parse_vec3(require_key(kv, "axis_dir", where), "keep region axis_dir");
    if (!(std::sqrt(dot3(d, d)) > 1e-9))
      schema_fail("a keep region \"axis_dir\" must not be zero");
    const double r = require_number(require_key(kv, "radius_mm", where), "keep region radius_mm");
    const double hl =
        require_number(require_key(kv, "half_length_mm", where), "keep region half_length_mm");
    if (!(r > 0.0) || !(hl > 0.0))
      schema_fail("a keep region \"radius_mm\" and \"half_length_mm\" must be > 0");
    const Vec3 w = unit(d);
    const Vec3 e = std::fabs(w.x) < 0.9 ? Vec3{1.0, 0.0, 0.0} : Vec3{0.0, 1.0, 0.0};
    const double ew = dot3(e, w);
    const Vec3 u = unit(Vec3{e.x - ew * w.x, e.y - ew * w.y, e.z - ew * w.z});
    k.axes[0] = u;
    k.axes[1] = cross3(w, u);
    k.axes[2] = w;
    k.half = Vec3{r, r, hl};
  } else {
    reject_unknown_keys(kv, {"shape", "center", "axes", "half_extents_mm"}, where);
    k.center = parse_vec3(require_key(kv, "center", where), "keep region center");
    const JsonValue& av = require_key(kv, "axes", where);
    if (av.type != JsonValue::Type::Array || av.arr.size() != 3)
      schema_fail("a keep region \"axes\" must be an array of 3 vectors");
    Vec3 a[3];
    for (int i = 0; i < 3; ++i)
      a[i] = parse_vec3(av.arr[static_cast<std::size_t>(i)], "keep region axes");
    constexpr double kTol = 1e-4;
    for (int i = 0; i < 3; ++i) {
      if (std::fabs(std::sqrt(dot3(a[i], a[i])) - 1.0) > kTol)
        schema_fail("a keep region's \"axes\" must be unit vectors");
      for (int j = i + 1; j < 3; ++j)
        if (std::fabs(dot3(a[i], a[j])) > kTol)
          schema_fail("a keep region's \"axes\" must be at right angles to each other");
    }
    const Vec3 u = unit(a[0]);
    const double vu = dot3(a[1], u);
    const Vec3 v = unit(Vec3{a[1].x - vu * u.x, a[1].y - vu * u.y, a[1].z - vu * u.z});
    k.axes[0] = u;
    k.axes[1] = v;
    k.axes[2] = cross3(u, v);
    k.half = parse_vec3(require_key(kv, "half_extents_mm", where), "keep region half_extents_mm");
    if (!(k.half.x > 0.0 && k.half.y > 0.0 && k.half.z > 0.0))
      schema_fail("a keep region's \"half_extents_mm\" must all be > 0");
  }
  const double c[3] = {k.center.x, k.center.y, k.center.z};
  double ext[3];
  for (int i = 0; i < 3; ++i) {
    auto comp = [i](const Vec3& p) { return i == 0 ? p.x : i == 1 ? p.y : p.z; };
    if (cylinder) {
      const double wi = comp(k.axes[2]);
      ext[i] = std::fabs(wi) * k.half.z + k.half.x * std::sqrt(std::max(0.0, 1.0 - wi * wi));
    } else {
      ext[i] = std::fabs(comp(k.axes[0])) * k.half.x + std::fabs(comp(k.axes[1])) * k.half.y +
               std::fabs(comp(k.axes[2])) * k.half.z;
    }
  }
  k.min = Vec3{c[0] - ext[0], c[1] - ext[1], c[2] - ext[2]};
  k.max = Vec3{c[0] + ext[0], c[1] + ext[1], c[2] + ext[2]};
  return k;
}

// ── THE CARVE'S KEYS (stage 7 step 9; stage-7-app-plan.md section B2) ───────────────────────────────────────
//
// Read in two passes. carve_refuse_root_keys runs right after the mode is read: the root keys a carve job does
// not take, and the carve blocks on a job of another mode, are refused before any other block is read, so the
// message names the real reason. parse_carve_keys runs at the end of the parse (it needs the resolution and the
// design box): the carve, input and finish blocks, then the keys whose engine step is not on this branch yet,
// refused last ("not in this build") so a wrong value is still told as wrong.

bool is_carve_mode(const std::string& mode) {
  return mode == "carve_path" || mode == "carve_redo" || mode == "carve_finish";
}

const char* const kTO = "topology_optimization";
const char* const kGD = "generative_design";

bool require_bool(const JsonValue& v, const std::string& name) {
  if (v.type != JsonValue::Type::Bool) schema_fail("\"" + name + "\" must be a boolean");
  return v.num != 0.0;
}

// A whole number in [lo, hi].
int require_int_in(const JsonValue& v, const std::string& name, long lo, long hi) {
  const double d = require_number(v, name);
  if (d != std::floor(d) || d < static_cast<double>(lo) || d > static_cast<double>(hi))
    schema_fail("\"" + name + "\" must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
  return static_cast<int>(d);
}

// One of `allowed` (a string).
std::string require_one_of(const JsonValue& v, const std::string& name, const std::vector<std::string>& allowed) {
  const std::string s = require_string(v, name);
  std::string list;
  for (std::size_t i = 0; i < allowed.size(); ++i) {
    if (s == allowed[i]) return s;
    list += (i == 0 ? "" : i + 1 == allowed.size() ? " or " : ", ") + ("\"" + allowed[i] + "\"");
  }
  schema_fail("\"" + name + "\" must be " + list + " (got \"" + s + "\")");
}

// A run id (B2: carve.run, carve.preview_run, input.run): 1-64 of A-Z a-z 0-9 _ -, so it is a folder name on
// every system and never a path.
std::string require_run_id(const JsonValue& v, const std::string& name) {
  const std::string s = require_string(v, name);
  bool ok = !s.empty() && s.size() <= 64;
  for (const char ch : s)
    if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) ok = false;
  if (!ok) schema_fail("\"" + name + "\" must be 1-64 of A-Z a-z 0-9 _ - (got \"" + s + "\")");
  return s;
}

// The root keys a carve job does not take, with why. Every other root key minimize_plastic takes keeps its
// meaning (B2: model, material, resolution, loads, design_box, keep_outs, keep_regions, build_direction, plsm,
// output, strength_settings; and the provenance and export keys source_format, build_orientation_report,
// bake_build_orientation).
void carve_refuse_root_keys(const JsonValue& root, const std::string& mode) {
  const bool carve = is_carve_mode(mode);
  if (!carve) {
    for (const char* k : {"carve", "input", "finish"})
      if (find_key(root, k) != nullptr)
        schema_fail(std::string("\"") + k +
                    "\" applies to the carve modes (carve_path, carve_redo, carve_finish) only (got mode \"" + mode +
                    "\")");
    return;
  }
  static const char* const kWhy[][2] = {
      {"fixture_faces", "a carve job is a load case: its anchors are in \"loads\""},
      {"gravity", "a carve job is a load case: its loads are in \"loads\""},
      {"ladder", "the carve's weight steps are \"carve.rungs\""},
      {"margin_stop", "the carve's pass mark is \"loads.safety_margin\""},
      {"simp", "the carve runs the level set (\"plsm\") and stops each step by its own rule (\"carve.step_end\")"},
      {"draft", "the carve's quick path is the preview (\"carve.role\": \"preview\")"},
      {"warm_start", "each carve step starts from the design the step before ended on"},
      {"semdot", "the carve runs the level set (\"plsm\")"},
      {"lattice", "a carve result is latticed from its finished pick (stage 7 step 14), not by the carve"},
      {"grading", "a carve result is latticed from its finished pick (stage 7 step 14), not by the carve"},
      {"flexible", "Flexible is its own stage (topopt-cli flexible)"},
      {"variant", "\"variant\" names a finished design for \"lattice_variant\""},
      {"orientation_recheck", "\"orientation_recheck\" is an analyze job's"}};
  for (const auto& kw : kWhy)
    if (find_key(root, kw[0]) != nullptr)
      schema_fail(std::string("\"") + kw[0] + "\" does not apply to " + mode + ": " + kw[1]);
  const JsonValue* lv = find_key(root, "loads");
  if (lv == nullptr)
    schema_fail("a " + mode + " job takes a \"loads\" block: its anchors, its loads and its pass mark "
                "(\"loads.safety_margin\")");
  if (lv->type == JsonValue::Type::Object) {
    if (find_key(*lv, "redesign") != nullptr)
      schema_fail("\"loads.redesign\" does not apply to " + mode +
                  ": the carve's process is \"carve.process\" (Strengthen is out, stage 7 section C)");
    if (find_key(*lv, "generative") != nullptr)
      schema_fail("\"loads.generative\" does not apply to " + mode +
                  ": the carve's process is \"carve.process\" (the old Generative search is gone, stage 7 step 10)");
  }
  if (mode == "carve_path" && find_key(root, "input") != nullptr)
    schema_fail("\"input\" applies to carve_redo and carve_finish only: a carve_path makes its own starts");
  if (mode != "carve_finish" && find_key(root, "finish") != nullptr)
    schema_fail("\"finish\" applies to carve_finish only: the Finish section changes only how a picked frame is "
                "finished, never the run");
}

// THE SETUP TEXT (B2's fingerprint): canonical JSON, every object's keys in byte order, comment keys left out,
// numbers as %.17g (exact), strings escaped as written.
void canonical_json(const JsonValue& v, std::string& out) {
  switch (v.type) {
    case JsonValue::Type::Null:
      out += "null";
      return;
    case JsonValue::Type::Bool:
      out += v.num != 0.0 ? "true" : "false";
      return;
    case JsonValue::Type::Number: {
      char b[40];
      std::snprintf(b, sizeof(b), "%.17g", v.num);
      out += b;
      return;
    }
    case JsonValue::Type::String:
      out += '"';
      for (const char ch : v.str) {
        if (ch == '"' || ch == '\\') {
          out += '\\';
          out += ch;
        } else if (static_cast<unsigned char>(ch) < 0x20) {
          char b[8];
          std::snprintf(b, sizeof(b), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(ch)));
          out += b;
        } else {
          out += ch;
        }
      }
      out += '"';
      return;
    case JsonValue::Type::Array:
      out += '[';
      for (std::size_t i = 0; i < v.arr.size(); ++i) {
        if (i) out += ',';
        canonical_json(v.arr[i], out);
      }
      out += ']';
      return;
    case JsonValue::Type::Object: {
      std::vector<const std::pair<std::string, JsonValue>*> kv;
      for (const auto& p : v.obj)
        if (!is_comment_key(p.first)) kv.push_back(&p);
      std::stable_sort(kv.begin(), kv.end(), [](const auto* a, const auto* b) { return a->first < b->first; });
      out += '{';
      for (std::size_t i = 0; i < kv.size(); ++i) {
        if (i) out += ',';
        JsonValue key;
        key.type = JsonValue::Type::String;
        key.str = kv[i]->first;
        canonical_json(key, out);
        out += ':';
        canonical_json(kv[i]->second, out);
      }
      out += '}';
      return;
    }
  }
}

void parse_carve_keys(const JsonValue& root, JobDescription& job) {
  if (!is_carve_mode(job.mode)) return;
  const std::string& mode = job.mode;
  JobCarve& c = job.carve;
  c.present = true;

  // ── the carve block (every mode: carve.run names this job's output) ──
  const JsonValue* cvp = find_key(root, "carve");
  if (cvp == nullptr)
    schema_fail("a " + mode + " job takes a \"carve\" block: \"carve.run\" names its output");
  const JsonValue& cv = require_object(*cvp, "carve");
  reject_unknown_keys(cv,
                      {"run", "role", "preview_run", "process", "starts", "start_seeds", "check_frames",
                       "soft_floor", "exact", "step_end", "rungs", "settle", "snap_every", "resolution_fallback"},
                      "carve");
  // B2: carve_redo may set carve.settle and carve.snap_every (and carve.soft_floor, which it takes from its run);
  // carve_finish only carve.run. Every other carve key is refused there, and says why.
  if (mode != "carve_path") {
    const std::vector<std::string> ok = mode == "carve_redo"
                                            ? std::vector<std::string>{"run", "settle", "snap_every", "soft_floor"}
                                            : std::vector<std::string>{"run"};
    for (const auto& kv : cv.obj) {
      if (is_comment_key(kv.first) || std::find(ok.begin(), ok.end(), kv.first) != ok.end()) continue;
      schema_fail("\"carve." + kv.first + "\" does not apply to " + mode +
                  (mode == "carve_redo"
                       ? std::string(": a redo takes its input run's process, starts and recipe; it may set only "
                                     "carve.run, carve.settle and carve.snap_every")
                       : std::string(": a finish takes its input run's setup; it may set only carve.run")));
    }
  }
  c.run = require_run_id(require_key(cv, "run", "carve"), "carve.run");

  if (mode == "carve_path") {
    if (const JsonValue* v = find_key(cv, "role")) c.role = require_one_of(*v, "carve.role", {"preview", "final"});
    if (const JsonValue* v = find_key(cv, "process")) c.process = require_one_of(*v, "carve.process", {kTO, kGD});
    const bool to = c.process == kTO;
    if (const JsonValue* v = find_key(cv, "preview_run")) {
      if (c.role != "final")
        schema_fail("\"carve.preview_run\" applies to a final (carve.role \"final\") only: a preview pairs with no run");
      c.preview_run = require_run_id(*v, "carve.preview_run");
      if (c.preview_run == c.run) schema_fail("\"carve.preview_run\" names this run itself (\"" + c.run + "\")");
    }
    // Starts: Generative Design only (Topology Optimization runs the main blob once).
    const JsonValue* sv = find_key(cv, "starts");
    const JsonValue* ssv = find_key(cv, "start_seeds");
    for (const auto& kv : {std::make_pair("carve.starts", sv), std::make_pair("carve.start_seeds", ssv)})
      if (kv.second != nullptr && to)
        schema_fail(std::string("\"") + kv.first +
                    "\" applies to generative_design only: topology_optimization runs the main blob once");
    c.starts = to ? 1 : 3;
    if (sv != nullptr) c.starts = require_int_in(*sv, "carve.starts", 1, 5);
    c.start_seeds.clear();
    if (ssv != nullptr) {
      if (ssv->type != JsonValue::Type::Array) schema_fail("\"carve.start_seeds\" must be an array of whole numbers");
      for (const JsonValue& e : ssv->arr) {
        const int s = require_int_in(e, "carve.start_seeds entry", 0, 1000000);
        if (std::find(c.start_seeds.begin(), c.start_seeds.end(), s) != c.start_seeds.end())
          schema_fail("\"carve.start_seeds\" names seed " + std::to_string(s) + " twice");
        c.start_seeds.push_back(s);
      }
      if (static_cast<int>(c.start_seeds.size()) != c.starts)
        schema_fail("\"carve.start_seeds\" gives " + std::to_string(c.start_seeds.size()) + " seed(s) for " +
                    std::to_string(c.starts) + " start(s) (\"carve.starts\"" + (sv ? "" : ", 3 when not stated") +
                    "): one seed per start");
    } else {
      for (int s = 0; s < c.starts; ++s) c.start_seeds.push_back(s);
    }
    if (const JsonValue* v = find_key(cv, "check_frames"))
      c.check_frames = require_one_of(*v, "carve.check_frames", {"step_ends", "every_frame"});
    if (const JsonValue* v = find_key(cv, "exact")) {
      if (!to)
        schema_fail("\"carve.exact\" applies to topology_optimization only: a generative_design run is final as "
                    "it goes");
      c.exact = require_one_of(*v, "carve.exact", {"pick", "alongside"});
    }
    // The step rule: B2's spelling (preview10 is the engine's net10). Its default follows the role and process.
    c.step_end = to ? (c.role == "preview" ? "preview10" : "settled10") : "quiet3";
    if (const JsonValue* v = find_key(cv, "step_end")) {
      c.step_end = require_one_of(*v, "carve.step_end", {"preview10", "settled10", "quiet3"});
      c.step_end_stated = true;
      if (to && c.step_end == "quiet3")
        schema_fail("\"carve.step_end\" \"quiet3\" applies to generative_design only (topology_optimization: "
                    "\"preview10\" or \"settled10\")");
      if (!to && c.step_end == "preview10")
        schema_fail("\"carve.step_end\" \"preview10\" applies to topology_optimization only (generative_design: "
                    "\"quiet3\" or \"settled10\")");
    }
    c.rungs = carve_default_rungs();
    if (const JsonValue* v = find_key(cv, "rungs")) {
      if (v->type != JsonValue::Type::Array || v->arr.empty())
        schema_fail("\"carve.rungs\" must be a non-empty array of numbers");
      c.rungs.clear();
      for (const JsonValue& e : v->arr) {
        const double r = require_number(e, "carve.rungs entry");
        if (!(r > 0.0) || r > 1.0) schema_fail("every \"carve.rungs\" entry must be in (0, 1]");
        if (!c.rungs.empty() && !(r < c.rungs.back())) schema_fail("\"carve.rungs\" must be strictly falling");
        c.rungs.push_back(r);
      }
      c.rungs_stated = true;
    }
    if (const JsonValue* v = find_key(cv, "resolution_fallback")) {
      if (c.role != "preview")
        schema_fail("\"carve.resolution_fallback\" applies to a preview (carve.role \"preview\") only: a final runs "
                    "at its own resolution");
      c.resolution_fallback = require_int_in(*v, "carve.resolution_fallback", 1, 512);
      if (c.resolution_fallback <= job.resolution)
        schema_fail("\"carve.resolution_fallback\" (" + std::to_string(c.resolution_fallback) +
                    ") must be greater than the preview's \"resolution\" (" + std::to_string(job.resolution) + ")");
    }
  }
  // carve_path and carve_redo: the soft floor, the settle limit, the frame spacing.
  if (const JsonValue* v = find_key(cv, "soft_floor")) {
    if (mode == "carve_path" && c.process != kTO)
      schema_fail("\"carve.soft_floor\" applies to topology_optimization only (refused with generative_design)");
    c.soft_floor = require_bool(*v, "carve.soft_floor");
    c.soft_floor_stated = true;
    if (c.soft_floor && !job.has_design_box)
      schema_fail("\"carve.soft_floor\": true needs a \"design_box\": the soft floor is measured from the design "
                  "box's faces");
  }
  if (const JsonValue* v = find_key(cv, "settle")) {
    require_object(*v, "carve.settle");
    reject_unknown_keys(*v, {"cubes", "rounds", "cap"}, "carve.settle");
    c.settle_cubes = require_number(require_key(*v, "cubes", "carve.settle"), "carve.settle.cubes");
    // B2 writes (0, 1]; the engine takes a share of a cube under 1 (carve_job), so 1 is refused here, not mid-run.
    if (!(c.settle_cubes > 0.0) || !(c.settle_cubes < 1.0))
      schema_fail("\"carve.settle.cubes\" is a share of one cube, above 0 and under 1");
    c.settle_rounds = require_int_in(require_key(*v, "rounds", "carve.settle"), "carve.settle.rounds", 1, 100000);
    c.settle_cap = require_int_in(require_key(*v, "cap", "carve.settle"), "carve.settle.cap", 1, 100000);
    if (c.settle_cap < c.settle_rounds)
      schema_fail("\"carve.settle.cap\" (" + std::to_string(c.settle_cap) + ") must be at least \"carve.settle.rounds\" (" +
                  std::to_string(c.settle_rounds) + ")");
    c.settle_stated = true;
  }
  if (const JsonValue* v = find_key(cv, "snap_every")) {
    c.snap_every = require_int_in(*v, "carve.snap_every", 1, 50);
    c.snap_every_stated = true;
  }

  // ── the input block (carve_redo, carve_finish): never a file path ──
  if (mode != "carve_path") {
    const JsonValue* ivp = find_key(root, "input");
    if (ivp == nullptr)
      schema_fail("a " + mode + " job takes an \"input\" block: the frame, named by run, start, step and round");
    const JsonValue& iv = require_object(*ivp, "input");
    reject_unknown_keys(iv, {"run", "start", "step", "round"}, "input");
    c.input_run = require_run_id(require_key(iv, "run", "input"), "input.run");
    if (c.input_run == c.run)
      schema_fail("\"input.run\" and \"carve.run\" are both \"" + c.run + "\": a " + mode +
                  " writes a new run beside its input");
    if (const JsonValue* v = find_key(iv, "start")) c.input_start = require_int_in(*v, "input.start", 0, 1000000);
    c.input_step = require_int_in(require_key(iv, "step", "input"), "input.step", 0, 1000000);
    if (const JsonValue* v = find_key(iv, "round")) {
      if (v->type == JsonValue::Type::String) {
        if (v->str != "end") schema_fail("\"input.round\" must be a round (1 and up) or \"end\" (got \"" + v->str + "\")");
        c.input_round = -1;
      } else {
        c.input_round = require_int_in(*v, "input.round", 1, 100000000);
      }
    }
  }

  // ── the finish block (carve_finish) ──
  if (mode == "carve_finish") {
    if (const JsonValue* fvp = find_key(root, "finish")) {
      const JsonValue& fv = require_object(*fvp, "finish");
      reject_unknown_keys(fv, {"keep_as_is", "grid_resolution", "tubes", "round_box", "mirror"}, "finish");
      if (const JsonValue* v = find_key(fv, "keep_as_is")) c.keep_as_is = require_bool(*v, "finish.keep_as_is");
      if (c.keep_as_is)
        for (const char* k : {"grid_resolution", "tubes", "round_box"})
          if (find_key(fv, k) != nullptr)
            schema_fail(std::string("\"finish.") + k +
                        "\" does not apply with \"finish.keep_as_is\": true (\"Keep it as it is\": no finer grid, "
                        "smoothing, tubes or rounded edges)");
      if (const JsonValue* v = find_key(fv, "grid_resolution"))
        c.grid_resolution = require_int_in(*v, "finish.grid_resolution", 1, 512);
      if (const JsonValue* v = find_key(fv, "tubes")) c.tubes = require_bool(*v, "finish.tubes");
      if (const JsonValue* v = find_key(fv, "round_box"))
        c.round_box = require_one_of(*v, "finish.round_box", {"floor", "walls", "off"});
      if (const JsonValue* mv = find_key(fv, "mirror")) {
        require_object(*mv, "finish.mirror");
        reject_unknown_keys(*mv, {"plane", "keep"}, "finish.mirror");
        c.mirror_plane = require_one_of(require_key(*mv, "plane", "finish.mirror"), "finish.mirror.plane", {"x", "y", "z"});
        c.mirror_keep = require_one_of(require_key(*mv, "keep", "finish.mirror"), "finish.mirror.keep", {"low", "high"});
        c.has_mirror = true;
      }
    }
  }

  // ── NOT IN THIS BUILD: the keys parse (every value above is checked), and the job is then refused, because the
  // engine step that runs them is not on this branch yet. One place, so each line goes when its step lands. ──
  auto not_in_build = [](const std::string& what, const std::string& step) {
    schema_fail(what + " is not in this build: " + step + " is not on this branch yet");
  };
  if (c.soft_floor) not_in_build("\"carve.soft_floor\": true", "the soft floor (stage 7 step 10c)");
  if (c.resolution_fallback > 0)
    not_in_build("\"carve.resolution_fallback\"", "the preview's grid fallback (stage 7 step 12b)");
  if (c.keep_as_is) not_in_build("\"finish.keep_as_is\": true", "\"Keep it as it is\" (stage 7 step 12b)");
  if (c.grid_resolution > 0 && c.grid_resolution != job.resolution)
    not_in_build("\"finish.grid_resolution\" other than the job's \"resolution\" (" + std::to_string(job.resolution) + ")",
                 "moving a frame to another grid (\"Finish it\", stage 7 step 12b)");
  if (c.has_mirror) not_in_build("\"finish.mirror\"", "Mirror (stage 7 step 13)");

  // ── THE SETUP TEXT (B2): the root without mode, resolution, the carve block, input, finish and model ──
  // (Reviewer's ruling on step 9: the carve part of the fingerprint is carve.process and the effective
  // carve.rungs, fed by job_setup_hash; every other carve key is out.) "output" goes in without its per-run file
  // names: report, mesh_prefix and mesh_format (the file's name, prefix and type; the carve reads none of them).
  // Its smooth_factor and project_cad_faces stay in: they shape the file each step's full check reads
  // (to_carve.inc, variant_export_model_mesh). No job key only changes speed (threads is a CLI flag, not a key).
  JsonValue setup;
  setup.type = JsonValue::Type::Object;
  for (const auto& kv : root.obj) {
    if (kv.first == "mode" || kv.first == "resolution" || kv.first == "carve" || kv.first == "input" ||
        kv.first == "finish" || kv.first == "model")
      continue;
    if (kv.first == "output" && kv.second.type == JsonValue::Type::Object) {
      JsonValue out;
      out.type = JsonValue::Type::Object;
      for (const auto& o : kv.second.obj)
        if (o.first != "report" && o.first != "mesh_prefix" && o.first != "mesh_format") out.obj.push_back(o);
      setup.obj.emplace_back(kv.first, out);
      continue;
    }
    setup.obj.push_back(kv);
  }
  c.setup_text.clear();
  canonical_json(setup, c.setup_text);
}

}  // namespace

const std::vector<double>& carve_default_rungs() {
  static const std::vector<double> kRungs = {1.0,  0.9,  0.8,  0.7,  0.6,  0.5,  0.45, 0.4,  0.35, 0.3,
                                             0.25, 0.2,  0.15, 0.1,  0.05, 0.04, 0.03, 0.02, 0.01};
  return kRungs;
}

std::string job_setup_hash(const JobDescription& job, const std::string& job_dir, bool soft_floor) {
  // FNV-1a, 64 bits (design_store.hpp's fingerprint), over named fields, each ended by a newline: the setup text,
  // the model's bytes, its face sidecar, the soft floor, and the carve part (reviewer's ruling on step 9):
  // carve.process and the EFFECTIVE carve.rungs (the default list when none is given, so an absent key and the
  // default list hash the same). Every other carve key is out: role, step_end (it follows the role, so a final
  // always differs from its preview there), run, preview_run, starts, start_seeds (a final's seeds are their own
  // check), check_frames, exact, settle, snap_every, resolution_fallback; and input and finish. A redo or a finish
  // states neither process nor rungs: carve_mode_job hands this its input run's.
  std::uint64_t h = 1469598103934665603ULL;
  auto feed = [&h](const std::string& s) {
    for (const char ch : s) {
      h ^= static_cast<unsigned char>(ch);
      h *= 1099511628211ULL;
    }
  };
  auto file_digest = [](const std::string& path, bool* found) {
    std::ifstream in(path, std::ios::binary);
    *found = static_cast<bool>(in);
    std::uint64_t f = 1469598103934665603ULL;
    char buf[65536];
    while (in) {
      in.read(buf, sizeof(buf));
      for (std::streamsize i = 0; i < in.gcount(); ++i) {
        f ^= static_cast<unsigned char>(buf[i]);
        f *= 1099511628211ULL;
      }
    }
    char b[24];
    std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(f));
    return std::string(b);
  };
  const std::string model_path =
      job.model.empty() || job.model[0] == '/' || job_dir.empty() ? job.model : job_dir + "/" + job.model;
  bool have_model = false, have_faces = false;
  const std::string model_digest = file_digest(model_path, &have_model);
  if (!have_model) throw JobError("the setup fingerprint: cannot read the model \"" + model_path + "\"");
  const std::string faces_digest = file_digest(model_path + ".faces", &have_faces);
  feed("setup " + job.carve.setup_text + "\n");
  feed("model " + model_digest + "\n");
  feed("faces " + (have_faces ? faces_digest : std::string("none")) + "\n");
  feed(std::string("carve.soft_floor ") + (soft_floor ? "true" : "false") + "\n");
  feed("carve.process " + job.carve.process + "\n");
  std::string rungs;
  for (const double r : job.carve.rungs.empty() ? carve_default_rungs() : job.carve.rungs) {
    char t[40];
    std::snprintf(t, sizeof(t), "%.17g ", r);  // exact: two lists hash the same only when every double is equal
    rungs += t;
  }
  feed("carve.rungs " + rungs + "\n");
  char b[24];
  std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(h));
  return std::string(b);
}

JobDescription parse_job(const std::string& json_text, double safety_margin_floor) {
  // ★ TWO KEYS, ONE TYPE (reviewer, 2026-09-30). `lattice.topology` and
  // `grading.topology` describe the same physical lattice, and the blocks are parsed
  // far apart, so statedness is recorded here and reconciled once below -- after both
  // blocks, because either may be absent.
  bool lattice_topology_stated = false;
  bool grading_topology_stated = false;
  JsonParser parser(json_text);
  const JsonValue root = parser.parse();
  if (root.type != JsonValue::Type::Object)
    schema_fail("top level must be an object");

  reject_unknown_keys(root,
                      {"model", "source_format", "material", "mode",
                       "resolution", "fixture_faces", "gravity", "ladder",
                       "margin_stop", "simp", "draft", "warm_start", "output",
                       "lattice", "grading", "loads", "design_box", "keep_outs",
                       "keep_regions",
                       "build_direction", "build_orientation_report",
                       "bake_build_orientation", "variant", "semdot",
                       "plsm", "flexible", "orientation_recheck",
                       "strength_settings", "carve", "input", "finish"},
                      "the job");

  JobDescription job;
  job.model =
      require_nonempty_string(require_key(root, "model", "the job"), "model");
  // Optional provenance override (handoff 2026-07-26-3mf-optimize-path): the true
  // source format when `model` is a working copy in another format. A plain string;
  // empty/absent => run_info derives it from the model extension.
  if (const JsonValue* sf = find_key(root, "source_format"))
    job.source_format = require_string(*sf, "source_format");
  job.material = require_nonempty_string(
      require_key(root, "material", "the job"), "material");
  job.mode =
      require_nonempty_string(require_key(root, "mode", "the job"), "mode");
  // Exactly three modes (task lattice-page-core-hookup stage 3 added "analyze"
  // so the LAN worker can route a fixed-design analysis; task
  // 2026-08-02-lattice-a-variant added "lattice_variant", which lattices a
  // FINISHED variant of a completed run with NO optimization). The validation
  // stays STRICT: anything else is refused here, before any work.
  // Stage 7 step 9 adds the carve's three (B2): "carve_path", "carve_redo" and "carve_finish".
  if (job.mode != "minimize_plastic" && job.mode != "analyze" &&
      job.mode != "lattice_variant" && job.mode != "lattice_part" && !is_carve_mode(job.mode))
    schema_fail(
        "\"mode\" must be \"minimize_plastic\", \"analyze\", "
        "\"lattice_variant\", \"lattice_part\", \"carve_path\", \"carve_redo\" or "
        "\"carve_finish\" (got \"" +
        job.mode + "\")");
  job.resolution = require_positive_int(
      require_key(root, "resolution", "the job"), "resolution");
  // The carve's blocks only in its modes, and the root keys a carve job does not take (B2).
  carve_refuse_root_keys(root, job.mode);

  // The run is in LOADCASE mode iff a "loads" block is present. In that mode the
  // anchors are the fixtures, the groups are the design load, and the production
  // ladder / fixed self-weight magnitude / default margin apply (exactly the app
  // path) — so the self-weight keys are MEANINGLESS and rejected rather than
  // silently ignored. In SELF-WEIGHT mode (no "loads") they are required as before.
  // ── build_direction / build_orientation_report (handoff
  // 2026-08-01-build-direction-separation) ────────────────────────────────────
  // Parsed BEFORE the mode branch because both are mode-independent: the plate
  // orientation is a property of the print, not of how the load was declared.
  // Both optional; absent means the pre-separation behaviour to the byte.
  if (const JsonValue* bd = find_key(root, "build_direction")) {
    job.build_direction = parse_vec3(*bd, "build_direction");
    const Vec3& b = job.build_direction;
    if (b.x * b.x + b.y * b.y + b.z * b.z <= 0.0)
      schema_fail("\"build_direction\" must be non-zero");
    job.has_build_direction = true;
  }
  // E1 (f) — "Print it this way": an analyze job re-checks a version's exported file
  // printed along a new build direction. {"mesh": "<the version's file, beside the
  // job>", "build_dir": [x, y, z]}; analyze mode only.
  if (const JsonValue* orc = find_key(root, "orientation_recheck")) {
    require_object(*orc, "\"orientation_recheck\"");
    reject_unknown_keys(*orc, {"mesh", "build_dir"}, "\"orientation_recheck\"");
    job.orientation_recheck_mesh = require_nonempty_string(
        require_key(*orc, "mesh", "\"orientation_recheck\""), "orientation_recheck mesh");
    const Vec3 d = parse_vec3(require_key(*orc, "build_dir", "\"orientation_recheck\""),
                              "orientation_recheck build_dir");
    const double n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (!(n > 0.0)) schema_fail("\"orientation_recheck\" build_dir must be non-zero");
    job.orientation_recheck_dir = Vec3{d.x / n, d.y / n, d.z / n};
    job.has_orientation_recheck = true;
    if (job.mode != "analyze")
      schema_fail("\"orientation_recheck\" is for an analyze job (mode \"analyze\")");
  }
  if (const JsonValue* br = find_key(root, "build_orientation_report")) {
    if (br->type != JsonValue::Type::Bool)
      schema_fail("\"build_orientation_report\" must be a boolean");
    job.build_orientation_report = (br->num != 0.0);
  }
  // "bake_build_orientation" (handoff 2026-08-01-bake-build-orientation) — three
  // spellings, validated STRICTLY here so a typo is refused before any work
  // rather than silently falling back to the default and exporting an
  // unreoriented file the report claims is reoriented.
  if (const JsonValue* bb = find_key(root, "bake_build_orientation")) {
    job.bake_build_orientation = require_string(*bb, "bake_build_orientation");
    if (job.bake_build_orientation != "auto" &&
        job.bake_build_orientation != "always" &&
        job.bake_build_orientation != "off")
      schema_fail(
          "\"bake_build_orientation\" must be \"auto\", \"always\" or \"off\" "
          "(got \"" +
          job.bake_build_orientation + "\")");
  }

  const JsonValue* loads_v = find_key(root, "loads");
  const bool loadcase = loads_v != nullptr;

  if (loadcase) {
    for (const char* k : {"fixture_faces", "gravity", "ladder", "margin_stop"})
      if (find_key(root, k))
        schema_fail(std::string("\"") + k +
                    "\" is not allowed with \"loads\": in loadcase mode the "
                    "anchors are the fixtures, the groups are the design load, "
                    "and the production ladder + margin apply");

    const JsonValue& lv = require_object(*loads_v, "loads");
    reject_unknown_keys(
        lv, {"anchors", "anchor_face_ids", "face_regions", "anchor_region_ids",
             "groups", "clearances",
             "face_protections", "face_protection_depth_mm", "build_dir",
             "infill_percent", "minimize_plastic", "redesign", "generative", "anchor_model", "scenarios",
             "safety_margin",
             "wall_loops",
             "layer_height_mm",
             "wall_line_width_mm", "wall_line_width_outer_mm",
             "top_solid_layers", "bottom_solid_layers", "top_solid_mm", "bottom_solid_mm",
             "pad_mm"},
        "loads");
    job.loads.present = true;

    // ── THE REGION LAYER (task 2026-08-14-face-regions §1) ─────────────────
    //
    // A region is declared ONCE here and referred to by id from the anchors,
    // the groups and the protections, so a union that feeds three consumers is
    // written once and cannot drift between them.
    //
    // ★ A UNION IS NOT A LIST OF FACE IDS ON THE WIRE (§3c). What is stored is
    // the defining FILTER plus an explicit add/remove list, re-evaluated on
    // every import — a re-import after a CAD edit renumbers B-rep faces, and a
    // stored id list would then point at whatever inherited the number.
    // "filter_matched_at_author" records what the filter matched when the union
    // was made, so the run REPORTS a change instead of absorbing it.
    //
    // ★ A SPLIT IS STORED AS GEOMETRY (§4e): "cuts" are model-space half-spaces
    // (a point and a normal), never "region 24, half A".
    if (const JsonValue* rs = find_key(lv, "face_regions")) {
      if (rs->type != JsonValue::Type::Array)
        schema_fail("\"loads.face_regions\" must be an array");
      for (const JsonValue& rv : rs->arr) {
        require_object(rv, "a face region");
        reject_unknown_keys(rv,
                            {"id", "name", "filter", "filter_matched_at_author",
                             "add", "remove", "cuts", "parent_id"},
                            "a face region");
        FaceRegionSpec spec;
        const double id =
            require_number(require_key(rv, "id", "a face region"), "face region id");
        if (id < 0.0 || id != std::floor(id))
          schema_fail("a face region \"id\" must be a non-negative integer");
        spec.id = static_cast<int>(id);
        if (const JsonValue* nv = find_key(rv, "name"))
          spec.name = require_string(*nv, "a face region name");
        if (const JsonValue* av = find_key(rv, "add"))
          spec.add = parse_int_array(*av, "a face region \"add\"");
        if (const JsonValue* rmv = find_key(rv, "remove"))
          spec.remove = parse_int_array(*rmv, "a face region \"remove\"");
        if (const JsonValue* pv = find_key(rv, "parent_id"))
          spec.parent_id =
              static_cast<int>(require_number(*pv, "a face region parent_id"));
        if (const JsonValue* mv = find_key(rv, "filter_matched_at_author"))
          spec.filter_matched_at_author = static_cast<int>(
              require_number(*mv, "face region filter_matched_at_author"));
        if (const JsonValue* fv = find_key(rv, "filter")) {
          const JsonValue& f = require_object(*fv, "a face region filter");
          reject_unknown_keys(f,
                              {"max_area_mm2", "min_area_mm2",
                               "min_larger_neighbours", "larger_ratio", "kind",
                               "cylinder_radius_mm", "cylinder_radius_tol_mm"},
                              "a face region filter");
          RegionFilter& rf = spec.filter;
          if (const JsonValue* v = find_key(f, "max_area_mm2"))
            rf.max_area_mm2 = require_number(*v, "filter max_area_mm2");
          if (const JsonValue* v = find_key(f, "min_area_mm2"))
            rf.min_area_mm2 = require_number(*v, "filter min_area_mm2");
          if (const JsonValue* v = find_key(f, "min_larger_neighbours"))
            rf.min_larger_neighbours =
                static_cast<int>(require_number(*v, "filter min_larger_neighbours"));
          if (const JsonValue* v = find_key(f, "larger_ratio"))
            rf.larger_ratio = require_number(*v, "filter larger_ratio");
          if (const JsonValue* v = find_key(f, "kind")) {
            rf.kind = require_string(*v, "filter kind");
            if (rf.kind != "plane" && rf.kind != "cylinder" && rf.kind != "other")
              schema_fail(
                  "a face region filter \"kind\" must be \"plane\", "
                  "\"cylinder\" or \"other\" (got \"" + rf.kind + "\")");
          }
          if (const JsonValue* v = find_key(f, "cylinder_radius_mm"))
            rf.cylinder_radius_mm = require_number(*v, "filter cylinder_radius_mm");
          if (const JsonValue* v = find_key(f, "cylinder_radius_tol_mm"))
            rf.cylinder_radius_tol_mm =
                require_number(*v, "filter cylinder_radius_tol_mm");
          if (rf.min_larger_neighbours > 0 && !(rf.larger_ratio > 1.0))
            schema_fail(
                "a face region filter's \"larger_ratio\" must be > 1 — a "
                "neighbour the same size is not a LARGER neighbour, and the "
                "blend signal is that the face sits between two bigger ones");
        }
        if (const JsonValue* cs = find_key(rv, "cuts")) {
          if (cs->type != JsonValue::Type::Array)
            schema_fail("a face region \"cuts\" must be an array");
          for (const JsonValue& cv : cs->arr) {
            require_object(cv, "a face region cut");
            reject_unknown_keys(cv, {"point", "normal", "strict"},
                                "a face region cut");
            RegionCut cut;
            cut.point = parse_vec3(require_key(cv, "point", "a face region cut"),
                                   "a cut point");
            cut.normal = parse_vec3(require_key(cv, "normal", "a face region cut"),
                                    "a cut normal");
            if (cut.normal.x == 0.0 && cut.normal.y == 0.0 && cut.normal.z == 0.0)
              schema_fail("a face region cut \"normal\" must be non-zero");
            if (const JsonValue* sv = find_key(cv, "strict"))
              {
                if (sv->type != JsonValue::Type::Bool)
                  schema_fail("a face region cut \"strict\" must be a boolean");
                cut.strict = sv->num != 0.0;
              }
            spec.cuts.push_back(cut);
          }
        }
        if (!spec.filter.any() && spec.add.empty())
          schema_fail(
              "face region " + std::to_string(spec.id) +
              " declares neither a filter nor any \"add\" faces — it would "
              "resolve to nothing and tag nothing");
        job.loads.face_regions.push_back(std::move(spec));
      }
    }
    if (const JsonValue* arid = find_key(lv, "anchor_region_ids"))
      job.loads.anchor_region_ids =
          parse_int_array(*arid, "anchor_region_ids");
    // anchors: optional, given as geometric selectors ("anchors") OR raw B-rep
    // face ids ("anchor_face_ids", the id form the app produces). Empty => min-x
    // clamp fallback, like the app. The two forms compose.
    if (const JsonValue* a = find_key(lv, "anchors"))
      job.loads.anchors = parse_selector_array(*a, "anchors");
    if (const JsonValue* aid = find_key(lv, "anchor_face_ids"))
      job.loads.anchor_face_ids = parse_int_array(*aid, "anchor_face_ids");
    // groups: optional (empty => self-weight fallback). Each group's faces are
    // {"faces":[selectors]} OR {"face_ids":[ids]}, plus a "force":[fx,fy,fz].
    // One "groups" array (loads.groups, or a LOAD SCENARIO's own) into `into`.
    // `path` is the array's place in the job ("loads.groups" or
    // "loads.scenarios[k].groups"), for the messages that name one group.
    auto parse_groups = [&](const JsonValue& gs, const char* what,
                            const std::string& path,
                            std::vector<JobLoadGroup>& into) {
      if (gs.type != JsonValue::Type::Array)
        schema_fail(std::string("\"") + what + "\" must be an array");
      std::size_t gi = 0;
      for (const JsonValue& gv : gs.arr) {
        const std::size_t index = gi++;
        require_object(gv, "a loads group");
        reject_unknown_keys(gv,
                            {"faces", "face_ids", "region_ids", "force",
                             "point_offset_mm"},
                            "a loads group");
        JobLoadGroup grp;
        if (const JsonValue* fs = find_key(gv, "faces"))
          grp.faces = parse_selector_array(*fs, "faces");
        if (const JsonValue* fid = find_key(gv, "face_ids"))
          grp.face_ids = parse_int_array(*fid, "face_ids");
        // ★ A group may name REGIONS instead of (or as well as) faces. That is
        // what turns his 23-face load group into one row.
        if (const JsonValue* rid = find_key(gv, "region_ids"))
          grp.region_ids = parse_int_array(*rid, "region_ids");
        if (grp.faces.empty() && grp.face_ids.empty() && grp.region_ids.empty())
          schema_fail(
              "a loads group must give \"faces\", \"face_ids\" or "
              "\"region_ids\"");
        grp.force = parse_vec3(require_key(gv, "force", "a loads group"),
                               "a loads group force");
        // A LOAD AT A POINT (release 29; stage-5-load-point.md, "Spec for #362"):
        // his move in mm from the area centre of the group's faces. Absent = the
        // group as before. Exactly 3 finite numbers; no range check (a far point
        // is allowed, and it is a lever).
        if (const JsonValue* pv = find_key(gv, "point_offset_mm")) {
          const std::string bad = path + "[" + std::to_string(index) +
                                  "].point_offset_mm: give three numbers in mm";
          if (pv->type != JsonValue::Type::Array || pv->arr.size() != 3)
            schema_fail(bad);
          double d[3];
          for (std::size_t c = 0; c < 3; ++c) {
            const JsonValue& e = pv->arr[c];
            if (e.type != JsonValue::Type::Number || !std::isfinite(e.num))
              schema_fail(bad);
            d[c] = e.num;
          }
          grp.has_point_offset = true;
          grp.point_offset = Vec3{d[0], d[1], d[2]};
        }
        into.push_back(std::move(grp));
      }
    };
    if (const JsonValue* gs = find_key(lv, "groups"))
      parse_groups(*gs, "loads.groups", "loads.groups", job.loads.groups);
    // LOAD SCENARIOS (the reviewer's overnight ruling of 2026-10-26 03:45; the shared
    // key): [{"name", "groups": [as loads.groups], "anchor_face_ids": [its ON
    // anchors]}], sent only with two or more (then loads.groups / anchor_face_ids
    // mirror scenario 1 for older readers). One scenario is today's job: ignored.
    // A scenario may also name its ON REGION anchors, "anchor_region_ids": [ids into
    // loads.face_regions] (a cut piece as an anchor; UI-Notes 2026-11-03, the
    // reviewer's routing 04:16); with it, "anchor_face_ids" may be left out.
    if (const JsonValue* ss = find_key(lv, "scenarios")) {
      if (ss->type != JsonValue::Type::Array)
        schema_fail("\"loads.scenarios\" must be an array");
      std::vector<JobScenario> scenarios;
      std::size_t si = 0;
      for (const JsonValue& sv : ss->arr) {
        const std::string scenario_path =
            "loads.scenarios[" + std::to_string(si++) + "].groups";
        require_object(sv, "a load scenario");
        reject_unknown_keys(sv, {"name", "groups", "anchor_face_ids", "anchor_region_ids"},
                            "a load scenario");
        JobScenario sc;
        sc.name = require_nonempty_string(require_key(sv, "name", "a load scenario"),
                                          "a load scenario's name");
        // His words, read verbatim in the failure sheet (the integrator's wording of
        // 2026-10-26): plain lines, the scenario named in curly quotes.
        const std::string named = "Scenario \u201C" + sc.name + "\u201D";
        parse_groups(require_key(sv, "groups", "a load scenario"), "a scenario's groups",
                     scenario_path, sc.groups);
        if (sc.groups.empty()) schema_fail(named + " has no load");
        // Either list may be empty (that kind of anchor is OFF in it); not both.
        auto ids_or_none = [](const JsonValue& v, const char* what) {
          return v.type == JsonValue::Type::Array && v.arr.empty() ? std::vector<int>{}
                                                                    : parse_int_array(v, what);
        };
        const JsonValue* rv = find_key(sv, "anchor_region_ids");
        if (rv != nullptr) {
          sc.anchor_region_ids = ids_or_none(*rv, "a load scenario's anchor_region_ids");
          sc.has_anchor_region_ids = true;
        }
        const JsonValue* av = rv != nullptr ? find_key(sv, "anchor_face_ids")
                                            : &require_key(sv, "anchor_face_ids", "a load scenario");
        if (av != nullptr) sc.anchor_face_ids = ids_or_none(*av, "anchor_face_ids");
        if (sc.anchor_face_ids.empty() && sc.anchor_region_ids.empty())
          schema_fail(named + " has no anchor switched on");
        scenarios.push_back(std::move(sc));
      }
      if (scenarios.size() >= 2) {
        // The lightest scenario (his decision, 2026-10-28): under 3 % of the heaviest
        // one's load it cannot shape the part, so it is refused with a plain line.
        std::vector<std::pair<std::string, double>> sizes;
        for (const JobScenario& sc : scenarios) {
          double n = 0.0;
          for (const JobLoadGroup& g : sc.groups)
            n += std::sqrt(g.force.x * g.force.x + g.force.y * g.force.y +
                           g.force.z * g.force.z);
          sizes.push_back({sc.name, n});
        }
        const std::string light = scenario_too_light_reason(sizes);
        if (!light.empty()) schema_fail(light);
        job.loads.scenarios = std::move(scenarios);
      }
    }
    // clearances: optional "Keep clear" keep-out regions (handoff 100). Each is a
    // raw B-rep face id + a kind ("bolt"/"face") + the editable mm distances (the
    // relevant ones; the others default to the same spec suggestions the app
    // prefills). Empty/absent => no clearance => byte-identical to the pre-100 run.
    if (const JsonValue* cs = find_key(lv, "clearances")) {
      if (cs->type != JsonValue::Type::Array)
        schema_fail("\"loads.clearances\" must be an array");
      for (const JsonValue& cv : cs->arr) {
        require_object(cv, "a clearance");
        reject_unknown_keys(cv,
                            {"face_id", "geometry", "region_id", "kind",
                             "concentric_margin_mm", "axial_clearance_mm",
                             "slab_depth_mm"},
                            "a clearance");
        JobClearance cl;
        cl.kind = require_nonempty_string(
            require_key(cv, "kind", "a clearance"), "clearance kind");
        if (cl.kind != "bolt" && cl.kind != "face")
          schema_fail("a clearance \"kind\" must be \"bolt\" or \"face\" (got \"" +
                      cl.kind + "\")");
        // A clearance is EITHER an auto face (a "face_id") OR a manual primitive
        // (a "geometry" object) — exactly one (handoff group-editing). The manual
        // primitive supplies the axis/radius/normal/extent the auto path would
        // otherwise derive from the B-rep, so a hand-placed keep-out survives the
        // bridge and job schema intact.
        // ★ E4 (j): OR a cut piece -- a "region_id" naming one of loads.face_regions,
        // whose Keep clear is each member face's own, clipped by the piece's cuts.
        const JsonValue* fid_v = find_key(cv, "face_id");
        const JsonValue* geom_v = find_key(cv, "geometry");
        const JsonValue* rid_v = find_key(cv, "region_id");
        if ((fid_v != nullptr) + (geom_v != nullptr) + (rid_v != nullptr) != 1)
          schema_fail(
              "a clearance must have exactly one of \"face_id\", \"geometry\" or "
              "\"region_id\"");
        if (rid_v != nullptr) {
          const double rid = require_number(*rid_v, "clearance region_id");
          if (rid < 0.0 || rid != std::floor(rid))
            schema_fail("a clearance \"region_id\" must be a non-negative integer");
          cl.region_id = static_cast<int>(rid);
          bool declared = false;
          for (const FaceRegionSpec& fr : job.loads.face_regions)
            if (fr.id == cl.region_id) declared = true;
          if (!declared)
            schema_fail(
                "a Keep clear names a cut piece that is not one of this job's face "
                "regions (\"loads.face_regions\"). A piece must be declared once and "
                "referred to by its id.");
        } else if (fid_v != nullptr) {
          const double fid = require_number(*fid_v, "clearance face_id");
          if (fid < 0.0 || fid != std::floor(fid))
            schema_fail("a clearance \"face_id\" must be a non-negative integer");
          cl.face_id = static_cast<int>(fid);
        } else {
          cl.manual = true;
          const JsonValue& gv = require_object(*geom_v, "clearance geometry");
          if (cl.kind == "bolt") {
            reject_unknown_keys(
                gv, {"axis_point", "axis_dir", "radius_mm", "half_length_mm"},
                "a bolt clearance geometry");
            cl.axis_point = parse_vec3(
                require_key(gv, "axis_point", "a bolt clearance geometry"),
                "clearance axis_point");
            cl.axis_dir = parse_vec3(
                require_key(gv, "axis_dir", "a bolt clearance geometry"),
                "clearance axis_dir");
            cl.radius_mm = require_number(
                require_key(gv, "radius_mm", "a bolt clearance geometry"),
                "clearance radius_mm");
            cl.half_length_mm = require_number(
                require_key(gv, "half_length_mm", "a bolt clearance geometry"),
                "clearance half_length_mm");
            if (cl.radius_mm < 0.0 || cl.half_length_mm < 0.0)
              schema_fail(
                  "a bolt clearance geometry radius_mm/half_length_mm must be "
                  ">= 0");
          } else {  // face
            reject_unknown_keys(
                gv, {"origin", "normal", "half_u_mm", "half_w_mm"},
                "a face clearance geometry");
            cl.origin =
                parse_vec3(require_key(gv, "origin", "a face clearance geometry"),
                           "clearance origin");
            cl.normal =
                parse_vec3(require_key(gv, "normal", "a face clearance geometry"),
                           "clearance normal");
            cl.half_u_mm = require_number(
                require_key(gv, "half_u_mm", "a face clearance geometry"),
                "clearance half_u_mm");
            cl.half_w_mm = require_number(
                require_key(gv, "half_w_mm", "a face clearance geometry"),
                "clearance half_w_mm");
            if (cl.half_u_mm < 0.0 || cl.half_w_mm < 0.0)
              schema_fail(
                  "a face clearance geometry half_u_mm/half_w_mm must be >= 0");
          }
        }
        if (const JsonValue* m = find_key(cv, "concentric_margin_mm")) {
          cl.concentric_margin_mm = require_number(*m, "concentric_margin_mm");
          if (cl.concentric_margin_mm < 0.0)
            schema_fail("\"concentric_margin_mm\" must be >= 0");
        }
        if (const JsonValue* a = find_key(cv, "axial_clearance_mm")) {
          cl.axial_clearance_mm = require_number(*a, "axial_clearance_mm");
          if (cl.axial_clearance_mm < 0.0)
            schema_fail("\"axial_clearance_mm\" must be >= 0");
        }
        if (const JsonValue* d = find_key(cv, "slab_depth_mm")) {
          cl.slab_depth_mm = require_number(*d, "slab_depth_mm");
          if (cl.slab_depth_mm < 0.0)
            schema_fail("\"slab_depth_mm\" must be >= 0");
        }
        job.loads.clearances.push_back(std::move(cl));
      }
    }
    // Face protections (handoff 124): raw B-rep face ids whose own material must
    // not be touched, plus ONE global depth (mm). A protection freezes the part-
    // solid skin behind the face FrozenSolid. Omitted / empty => no protection =>
    // byte-identical. A depth <= 0 (or omitted) means "use the core default".
    //
    // TWO FORMS (task 2026-08-12 §0a). The legacy array of ids —
    //     "face_protections": [16]
    // — every protection at the global depth. Or an array of objects carrying a
    // PER-FACE depth, which is what a face marked protect AND "lattice here"
    // emits so its protection is exactly as deep as its lattice region:
    //     "face_protections": [{"face_id": 16, "depth_mm": 7}]
    // Mixing the two forms in one array is REFUSED, never guessed at.
    if (const JsonValue* fp = find_key(lv, "face_protections")) {
      if (fp->type != JsonValue::Type::Array)
        schema_fail("\"face_protections\" must be an array");
      if (fp->arr.empty())
        schema_fail("\"face_protections\" must contain at least one id");
      const bool object_form = fp->arr.front().type == JsonValue::Type::Object;
      for (const JsonValue& e : fp->arr)
        if ((e.type == JsonValue::Type::Object) != object_form)
          schema_fail("\"face_protections\" must be ALL bare face ids or ALL "
                      "{\"face_id\", \"depth_mm\"} objects, never a mix");
      if (!object_form) {
        job.loads.face_protection_face_ids =
            parse_int_array(*fp, "face_protections");
      } else {
        // The object form names EITHER a face_id (handoff 124) OR a region_id
        // (task 2026-08-14-face-regions) — never both, because they are two
        // different things and a protection that claimed to be both would leave
        // the receipt unable to say which one it froze.
        for (const JsonValue& e : fp->arr) {
          reject_unknown_keys(e, {"face_id", "region_id", "depth_mm"},
                              "a face protection");
          const JsonValue* fv = find_key(e, "face_id");
          const JsonValue* rv = find_key(e, "region_id");
          if ((fv == nullptr) == (rv == nullptr))
            schema_fail(
                "a \"face_protections\" entry must give exactly one of "
                "\"face_id\" or \"region_id\"");
          const double id = require_number(
              fv != nullptr ? *fv : *rv,
              fv != nullptr ? "face_protections face_id"
                            : "face_protections region_id");
          if (id < 0.0 || id != std::floor(id))
            schema_fail("every \"face_protections\" id must be a "
                        "non-negative integer");
          double depth = -1.0;  // absent => the global depth
          if (const JsonValue* dv = find_key(e, "depth_mm")) {
            depth = require_number(*dv, "face_protections depth_mm");
            if (!(depth > 0.0))
              schema_fail("a \"face_protections\" depth_mm must be > 0");
          }
          if (fv != nullptr) {
            job.loads.face_protection_face_ids.push_back(static_cast<int>(id));
            job.loads.face_protection_depths_mm.push_back(depth);
          } else {
            job.loads.face_protection_region_ids.push_back(static_cast<int>(id));
            job.loads.face_protection_region_depths_mm.push_back(depth);
          }
        }
      }
    }
    if (const JsonValue* fpd = find_key(lv, "face_protection_depth_mm")) {
      job.loads.face_protection_depth_mm =
          require_number(*fpd, "loads.face_protection_depth_mm");
      if (!(job.loads.face_protection_depth_mm > 0.0))
        schema_fail("\"loads.face_protection_depth_mm\" must be > 0");
    }
    if (const JsonValue* bd = find_key(lv, "build_dir")) {
      job.loads.build_dir = parse_vec3(*bd, "loads.build_dir");
      if (job.loads.build_dir.x == 0.0 && job.loads.build_dir.y == 0.0 &&
          job.loads.build_dir.z == 0.0)
        schema_fail("\"loads.build_dir\" must be non-zero");
    }
    if (const JsonValue* ip = find_key(lv, "infill_percent")) {
      job.loads.infill_percent = require_number(*ip, "loads.infill_percent");
      if (job.loads.infill_percent < 0.0 || job.loads.infill_percent > 100.0)
        schema_fail("\"loads.infill_percent\" must be in [0, 100]");
    }
    if (const JsonValue* lh = find_key(lv, "layer_height_mm")) {
      job.loads.layer_height_mm = require_number(*lh, "loads.layer_height_mm");
      if (!(job.loads.layer_height_mm > 0.0))
        schema_fail("\"loads.layer_height_mm\" must be > 0");
    }
    if (const JsonValue* mp = find_key(lv, "minimize_plastic")) {
      if (mp->type != JsonValue::Type::Bool)
        schema_fail("\"loads.minimize_plastic\" must be a boolean");
      job.loads.minimize_plastic = (mp->num != 0.0);
    }
    // CORE LIST item 50 — the only value is "strengthen" (validated with the box
    // at the end of the parse). Absent => the growth ladder, byte for byte.
    if (const JsonValue* rd = find_key(lv, "redesign")) {
      job.loads.redesign = require_string(*rd, "loads.redesign");
      if (job.loads.redesign != "strengthen")
        schema_fail("\"loads.redesign\" must be \"strengthen\" (got \"" +
                    job.loads.redesign + "\")");
    }
    // Release 26: stage 6's Generative search, asked per job (checked with redesign
    // at the end of the parse). Absent => false, byte for byte.
    if (const JsonValue* gv = find_key(lv, "generative")) {
      if (gv->type != JsonValue::Type::Bool)
        schema_fail("\"loads.generative\" must be a boolean");
      job.loads.generative = (gv->num != 0.0);
    }
    // REAL BOLTS — how anchors hold: "glued" (clamped, the default) or "bearing"
    // (compression-only, frictionless springs). Absent => glued, byte for byte.
    if (const JsonValue* am = find_key(lv, "anchor_model")) {
      job.loads.anchor_model = require_string(*am, "loads.anchor_model");
      if (job.loads.anchor_model != "glued" && job.loads.anchor_model != "bearing")
        schema_fail("\"loads.anchor_model\" must be \"glued\" or \"bearing\" (got \"" +
                    job.loads.anchor_model + "\")");
    }
    // THE SAFETY MARGIN (his decision of 2026-10-26): a multiple of the load, 1.5 at the
    // least. His words for a lower one, read verbatim.
    if (const JsonValue* sm = find_key(lv, "safety_margin")) {
      const double v = require_number(*sm, "loads.safety_margin");
      if (!std::isfinite(v) || v < safety_margin_floor)
        schema_fail(safety_margin_floor == 1.5
                        ? std::string("The safety margin can't be below 150% of the load")
                        : "The safety margin can't be below " +
                              std::to_string(static_cast<int>(std::lround(safety_margin_floor * 100.0))) +
                              "% of the load");
      job.loads.safety_margin = v;
    }
    // Width-aware knockdown slicer metadata (handoff 2026-07-26-width-aware-knockdown).
    if (const JsonValue* wl = find_key(lv, "wall_loops")) {
      const double n = require_number(*wl, "loads.wall_loops");
      if (n < 0.0 || n != std::floor(n) || n > 1000.0)
        schema_fail("\"loads.wall_loops\" must be a non-negative integer <= 1000");
      job.loads.wall_loops = static_cast<int>(n);
    }
    if (const JsonValue* ww = find_key(lv, "wall_line_width_mm")) {
      job.loads.wall_line_width_mm =
          require_number(*ww, "loads.wall_line_width_mm");
      if (!(job.loads.wall_line_width_mm > 0.0) ||
          job.loads.wall_line_width_mm > 100.0)
        schema_fail("\"loads.wall_line_width_mm\" must be in (0, 100]");
    }
    // The OUTER-wall line width (handoff line-width-plumbing). Same (0, 100] bound as
    // the inner width; omitted → the JobLoads default -1 (mirror inner), so a job that
    // supplies only wall_line_width_mm is byte-identical to before.
    if (const JsonValue* wwo = find_key(lv, "wall_line_width_outer_mm")) {
      job.loads.wall_line_width_outer_mm =
          require_number(*wwo, "loads.wall_line_width_outer_mm");
      if (!(job.loads.wall_line_width_outer_mm > 0.0) ||
          job.loads.wall_line_width_outer_mm > 100.0)
        schema_fail("\"loads.wall_line_width_outer_mm\" must be in (0, 100]");
    }
    // ★ notes30: the solid top and bottom skins the user set (JobLoads::top_solid_layers ...). Absent => -1 (not stated).
    for (const auto& [key, out] : {std::pair<const char*, int*>{"top_solid_layers", &job.loads.top_solid_layers},
                                   std::pair<const char*, int*>{"bottom_solid_layers", &job.loads.bottom_solid_layers}}) {
      if (const JsonValue* v = find_key(lv, key)) {
        const double n = require_number(*v, std::string("loads.") + key);
        if (n < 0.0 || n != std::floor(n) || n > 1000.0)
          schema_fail(std::string("\"loads.") + key + "\" must be a non-negative integer <= 1000");
        *out = static_cast<int>(n);
      }
    }
    for (const auto& [key, out] : {std::pair<const char*, double*>{"top_solid_mm", &job.loads.top_solid_mm},
                                   std::pair<const char*, double*>{"bottom_solid_mm", &job.loads.bottom_solid_mm}}) {
      if (const JsonValue* v = find_key(lv, key)) {
        const double mm = require_number(*v, std::string("loads.") + key);
        if (!(mm >= 0.0) || mm > 1000.0)
          schema_fail(std::string("\"loads.") + key + "\" must be in [0, 1000] mm");
        *out = mm;
      }
    }
    // ★ TO rebuild stage 1: the Manual pad (JobLoadCase::pad_mm). Absent or negative =
    // the automatic pad; > 0 = the typed depth in mm. Zero is no pad at all: refused.
    if (const JsonValue* v = find_key(lv, "pad_mm")) {
      const double mm = require_number(*v, "loads.pad_mm");
      if (!std::isfinite(mm) || mm == 0.0 || mm > 1000.0)
        schema_fail("\"loads.pad_mm\" must be in (0, 1000] mm (a typed pad) or negative (automatic)");
      job.loads.pad_mm = mm;
    }
  } else {
    // Self-weight mode: fixture_faces (required, non-empty geometric selectors).
    job.fixture_faces =
        parse_selector_array(require_key(root, "fixture_faces", "the job"),
                             "fixture_faces");

    // gravity: direction (3 finite numbers, non-zero) + magnitude.
    {
      const JsonValue& g =
          require_object(require_key(root, "gravity", "the job"), "gravity");
      reject_unknown_keys(g, {"direction", "magnitude_mm_s2"}, "gravity");
      job.gravity.direction =
          parse_vec3(require_key(g, "direction", "gravity"), "gravity.direction");
      const Vec3& d = job.gravity.direction;
      if (d.x * d.x + d.y * d.y + d.z * d.z <= 0.0)
        schema_fail("gravity \"direction\" must be non-zero");
      job.gravity.magnitude_mm_s2 = require_number(
          require_key(g, "magnitude_mm_s2", "gravity"), "magnitude_mm_s2");
      if (!(job.gravity.magnitude_mm_s2 > 0.0))
        schema_fail("gravity \"magnitude_mm_s2\" must be > 0");
    }

    // ladder: non-empty, entries in (0,1], strictly descending (the same rules
    // minimize_plastic enforces — validated here so the diagnostic points at the
    // job file, before any import/solve work).
    {
      const JsonValue& ladder = require_key(root, "ladder", "the job");
      if (ladder.type != JsonValue::Type::Array || ladder.arr.empty())
        schema_fail("\"ladder\" must be a non-empty array of numbers");
      for (const JsonValue& r : ladder.arr) {
        const double f = require_number(r, "ladder entry");
        if (!(f > 0.0) || f > 1.0)
          schema_fail("every \"ladder\" entry must be in (0, 1]");
        if (!job.ladder.empty() && f >= job.ladder.back())
          schema_fail("\"ladder\" must be strictly descending");
        job.ladder.push_back(f);
      }
    }

    job.margin_stop = require_number(
        require_key(root, "margin_stop", "the job"), "margin_stop");
    if (job.margin_stop < 0.0) schema_fail("\"margin_stop\" must be >= 0");
  }

  // keep_regions (CORE LIST item KEEP): [{"shape": "box" | "cylinder", "min", "max",
  // "axis" (cylinder only: 0 | 1 | 2)}]. A cylinder's cross-section must be square.
  // Or ORIENTED (ruling 2026-10-26 23:48), in the clearances' vocabulary:
  //   {"shape": "cylinder", "axis_point", "axis_dir", "radius_mm", "half_length_mm"}
  //     (axis_point is the middle: axis_point + t*axis_dir, |t| <= half_length_mm);
  //   {"shape": "box", "center", "axes": [3 orthonormal vectors], "half_extents_mm"}.
  // A region is oriented when it carries any of those keys, and then only those.
  if (const JsonValue* krs = find_key(root, "keep_regions")) {
    if (krs->type != JsonValue::Type::Array)
      schema_fail("\"keep_regions\" must be an array");
    for (const JsonValue& kv : krs->arr) {
      require_object(kv, "a keep region");
      bool oriented = false;
      for (const char* key : {"axis_point", "axis_dir", "radius_mm", "half_length_mm",
                              "center", "axes", "half_extents_mm"})
        oriented = oriented || find_key(kv, key) != nullptr;
      if (!oriented) reject_unknown_keys(kv, {"shape", "min", "max", "axis"}, "a keep region");
      KeepRegion k;
      const std::string shape =
          require_string(require_key(kv, "shape", "a keep region"), "keep region shape");
      if (shape != "box" && shape != "cylinder")
        schema_fail("a keep region \"shape\" must be \"box\" or \"cylinder\"");
      k.cylinder = shape == "cylinder";
      if (oriented) {
        job.keep_regions.push_back(parse_oriented_keep_region(kv, k.cylinder));
        continue;
      }
      k.min = parse_vec3(require_key(kv, "min", "a keep region"), "keep region min");
      k.max = parse_vec3(require_key(kv, "max", "a keep region"), "keep region max");
      if (!(k.max.x > k.min.x && k.max.y > k.min.y && k.max.z > k.min.z))
        schema_fail("a keep region's \"max\" must exceed its \"min\" on every axis");
      if (const JsonValue* av = find_key(kv, "axis")) {
        if (!k.cylinder) schema_fail("a keep region \"axis\" is for a cylinder only");
        const double a = require_number(*av, "keep region axis");
        if (a != 0.0 && a != 1.0 && a != 2.0)
          schema_fail("a keep region \"axis\" must be 0, 1 or 2");
        k.axis = static_cast<int>(a);
      } else if (k.cylinder) {
        schema_fail("a cylinder keep region needs an \"axis\" (0, 1 or 2)");
      }
      if (k.cylinder) {
        const double ext[3] = {k.max.x - k.min.x, k.max.y - k.min.y, k.max.z - k.min.z};
        const double a = ext[(k.axis + 1) % 3], b = ext[(k.axis + 2) % 3];
        if (std::fabs(a - b) > 1e-6 * std::max(a, b))
          schema_fail("a cylinder keep region's cross-section must be square");
      }
      job.keep_regions.push_back(k);
    }
  }

  // design_box + keep_outs: optional in BOTH modes (the "add material" feature).
  if (const JsonValue* db = find_key(root, "design_box")) {
    job.has_design_box = true;
    job.design_box = parse_box(*db, "design_box");
  }
  if (const JsonValue* kos = find_key(root, "keep_outs")) {
    if (kos->type != JsonValue::Type::Array)
      schema_fail("\"keep_outs\" must be an array");
    if (!job.has_design_box && !kos->arr.empty())
      schema_fail("\"keep_outs\" requires a \"design_box\"");
    for (const JsonValue& kv : kos->arr)
      job.keep_out_boxes.push_back(parse_box(kv, "a keep_outs box"));
  }

  // simp: optional; the only key the schema defines is max_iterations.
  if (const JsonValue* simp = find_key(root, "simp")) {
    require_object(*simp, "simp");
    reject_unknown_keys(*simp, {"max_iterations"}, "simp");
    if (const JsonValue* iters = find_key(*simp, "max_iterations"))
      job.simp_max_iterations =
          require_positive_int(*iters, "simp.max_iterations");
  }

  // draft: optional (handoff 2026-07-25-draft-quality). The approximate-trajectory
  // / exact-certification posture. Absent => OFF (byte-identical). `quality` is
  // required inside the block (an empty draft block is a config mistake, not a
  // silent no-op); the two tolerances are optional and default to the option
  // defaults. loose_tol / escalation_c_gap must be finite and >= 0.
  if (const JsonValue* draft = find_key(root, "draft")) {
    require_object(*draft, "draft");
    reject_unknown_keys(*draft,
                        {"quality", "loose_tol", "escalation_c_gap",
                         "use_design_trigger", "escalation_design_flip",
                         "probe_iters"},
                        "draft");
    job.has_draft = true;
    const JsonValue& q = require_key(*draft, "quality", "draft");
    if (q.type != JsonValue::Type::Bool)
      schema_fail("\"draft.quality\" must be a boolean");
    job.draft_quality = (q.num != 0.0);
    if (const JsonValue* lt = find_key(*draft, "loose_tol")) {
      const double v = require_number(*lt, "draft.loose_tol");
      if (v < 0.0) schema_fail("\"draft.loose_tol\" must be >= 0");
      job.draft_loose_tol = v;
    }
    if (const JsonValue* eg = find_key(*draft, "escalation_c_gap")) {
      // A negative value is meaningful (escalate every rung), so only reject
      // non-finite; require_number already rejects NaN/inf.
      job.draft_escalation_c_gap = require_number(*eg, "draft.escalation_c_gap");
    }
    // Handoff 2026-07-26-draft-quality-phase2 — the design-space trigger.
    // use_design_trigger arms it and REPLACES the compliance-gap decision;
    // escalation_design_flip is the threshold (0 = the negative-control floor);
    // probe_iters is the per-reseed OC budget (>= 1).
    if (const JsonValue* ut = find_key(*draft, "use_design_trigger")) {
      if (ut->type != JsonValue::Type::Bool)
        schema_fail("\"draft.use_design_trigger\" must be a boolean");
      job.draft_use_design_trigger = (ut->num != 0.0);
    }
    if (const JsonValue* df = find_key(*draft, "escalation_design_flip")) {
      const double v = require_number(*df, "draft.escalation_design_flip");
      if (v < 0.0) schema_fail("\"draft.escalation_design_flip\" must be >= 0");
      job.draft_escalation_design_flip = v;
    }
    if (const JsonValue* pi = find_key(*draft, "probe_iters")) {
      const double v = require_number(*pi, "draft.probe_iters");
      if (v < 1.0) schema_fail("\"draft.probe_iters\" must be >= 1");
      job.draft_probe_iters = static_cast<int>(v);
    }
  }

  // Optional "warm_start" block (handoff 110 Part B; measured by handoff
  // 2026-08-02-warm-start-coarse-experiment). ABSENT (has_warm_start == false,
  // the DEFAULT) => the driver keeps its OFF default and the run is
  // byte-identical. The block exists so the res/2 coarse pre-solve — built by
  // 110 but never reachable from any production entry point, which is WHY it
  // had never been measured at production scale — can be armed per run without
  // changing any default.
  if (const JsonValue* ws = find_key(root, "warm_start")) {
    require_object(*ws, "warm_start");
    reject_unknown_keys(*ws, {"coarse", "matfree"}, "warm_start");
    job.has_warm_start = true;
    const JsonValue& c = require_key(*ws, "coarse", "warm_start");
    if (c.type != JsonValue::Type::Bool)
      schema_fail("\"warm_start.coarse\" must be a boolean");
    job.warm_start_coarse = (c.num != 0.0);
    // ── THE MATRIX-FREE TRAJECTORY WARM START (task 2026-08-10-plsm-production).
    // Optional inside the block; absent => OFF, the byte-identical default. It
    // arms SimpOptions::matfree_warm_start, which lets the loop's ALREADY-HELD
    // previous displacement field reach the matrix-free solver — the one branch
    // that dropped it until this task. Trajectory-only: the certification solve
    // passes nullptr unconditionally, so no verdict can move.
    if (const JsonValue* mf = find_key(*ws, "matfree")) {
      if (mf->type != JsonValue::Type::Bool)
        schema_fail("\"warm_start.matfree\" must be a boolean");
      job.warm_start_matfree = (mf->num != 0.0);
    }
  }

  // Optional "semdot" block (task 2026-08-08-semdot-does-it-come-out-smoother):
  // the SECOND MODE. ABSENT (has_semdot == false, the DEFAULT) => the driver
  // keeps its OFF default and the run is byte-identical. `enabled` is REQUIRED
  // inside the block (an empty semdot block is a config mistake, not a silent
  // no-op — the same rule "draft" carries); `grid_points` is optional and
  // defaults to kSemdotDefaultGridPoints.
  if (const JsonValue* sd = find_key(root, "semdot")) {
    require_object(*sd, "semdot");
    reject_unknown_keys(*sd, {"enabled", "grid_points"}, "semdot");
    job.has_semdot = true;
    const JsonValue& en = require_key(*sd, "enabled", "semdot");
    if (en.type != JsonValue::Type::Bool)
      schema_fail("\"semdot.enabled\" must be a boolean");
    job.semdot = (en.num != 0.0);
    if (const JsonValue* gp = find_key(*sd, "grid_points")) {
      const double v = require_number(*gp, "semdot.grid_points");
      if (v < 1.0) schema_fail("\"semdot.grid_points\" must be >= 1");
      job.semdot_grid_points = static_cast<int>(v);
    }
  }

  // ── Optional "plsm" block (task 2026-08-10-plsm-production) ───────────────
  //
  // ★ ABSENT (has_plsm == false, THE DEFAULT) => the driver keeps PlsmMode::Off
  // and the run is BYTE-IDENTICAL — R1 of that task is a stash-rebuild checksum
  // of exactly that. `enabled` is REQUIRED inside the block (an empty plsm block
  // is a config mistake, not a silent no-op — the rule "draft" and "semdot"
  // carry).
  //
  // Every other key is OPTIONAL and defaults to the production posture in
  // PlsmOptions. `knots` is the one to read twice: it is THREE numbers, PER AXIS,
  // in VOXELS, and OMITTING it is the right thing — the run then derives the
  // spacing from the grid with `plsm_knots_for_grid`, which is the rule the S2
  // frontier chose and the only thing that follows a change of resolution. A job
  // that names one number for all three axes is refused: there is no scalar knot
  // spacing in this schema, because a scalar is how PR 323 lost a day to
  // `minimum(el_size)` on a 4:1 slab.
  if (const JsonValue* pl = find_key(root, "plsm")) {
    require_object(*pl, "plsm");
    reject_unknown_keys(*pl,
                        {"enabled", "basis", "knots", "support", "eta_voxels",
                         "max_iterations", "seed", "refit_every", "move",
                         "cg_tolerance_loose", "warm_start", "ersatz", "sens_weight",
                         "calm", "frac_samples", "frac_eps_mult", "frac_mollified",
                         "frac_sens_exact", "frac_eps_l1",
                         "margin_probe_every", "margin_plateau_probes",
                         "margin_plateau_tol", "mma_asymptote_boxes",
                         "weight_ramp_steps", "push_smooth_mm"},
                        "plsm");
    job.has_plsm = true;
    const JsonValue& en = require_key(*pl, "enabled", "plsm");
    if (en.type != JsonValue::Type::Bool)
      schema_fail("\"plsm.enabled\" must be a boolean");
    job.plsm_enabled = (en.num != 0.0);
    if (const JsonValue* b = find_key(*pl, "basis")) {
      job.plsm_basis = require_nonempty_string(*b, "plsm.basis");
      if (job.plsm_basis != "gaussian" && job.plsm_basis != "wendland")
        schema_fail("\"plsm.basis\" must be \"gaussian\" or \"wendland\"");
    }
    if (const JsonValue* k = find_key(*pl, "knots")) {
      if (k->type != JsonValue::Type::Array || k->arr.size() != 3)
        schema_fail(
            "\"plsm.knots\" must be an array of exactly 3 numbers — the knot "
            "spacing in VOXELS, PER AXIS. There is no scalar form: one number "
            "for three axes is the slab trap this schema refuses to offer. Omit "
            "the key to let the run derive the spacing from the grid.");
      double* dst[3] = {&job.plsm_knots[0], &job.plsm_knots[1], &job.plsm_knots[2]};
      for (std::size_t i = 0; i < 3; ++i) {
        const double v = require_number(k->arr[i], "plsm.knots");
        if (!(v > 0.0)) schema_fail("\"plsm.knots\" entries must be > 0");
        *dst[i] = v;
      }
    }
    if (const JsonValue* v = find_key(*pl, "support")) {
      const double x = require_number(*v, "plsm.support");
      if (!(x >= 1.0)) schema_fail("\"plsm.support\" must be >= 1");
      job.plsm_support = x;
    }
    if (const JsonValue* v = find_key(*pl, "eta_voxels")) {
      const double x = require_number(*v, "plsm.eta_voxels");
      if (!(x > 0.0)) schema_fail("\"plsm.eta_voxels\" must be > 0");
      job.plsm_eta_voxels = x;
    }
    if (const JsonValue* v = find_key(*pl, "max_iterations")) {
      const double x = require_number(*v, "plsm.max_iterations");
      if (x < 1.0) schema_fail("\"plsm.max_iterations\" must be >= 1");
      job.plsm_max_iterations = static_cast<int>(x);
    }
    if (const JsonValue* v = find_key(*pl, "seed")) {
      job.plsm_seed = require_nonempty_string(*v, "plsm.seed");
      if (job.plsm_seed != "inherit" && job.plsm_seed != "holes")
        schema_fail("\"plsm.seed\" must be \"inherit\" or \"holes\"");
    }
    if (const JsonValue* v = find_key(*pl, "refit_every")) {
      const double x = require_number(*v, "plsm.refit_every");
      if (x < 0.0) schema_fail("\"plsm.refit_every\" must be >= 0");
      job.plsm_refit_every = static_cast<int>(x);
    }
    if (const JsonValue* v = find_key(*pl, "move")) {
      const double x = require_number(*v, "plsm.move");
      if (!(x > 0.0)) schema_fail("\"plsm.move\" must be > 0");
      job.plsm_move = x;
    }
    if (const JsonValue* v = find_key(*pl, "cg_tolerance_loose")) {
      const double x = require_number(*v, "plsm.cg_tolerance_loose");
      if (!(x >= 0.0)) schema_fail("\"plsm.cg_tolerance_loose\" must be >= 0");
      job.plsm_cg_tolerance_loose = x;
    }
    if (const JsonValue* v = find_key(*pl, "warm_start")) {
      if (v->type != JsonValue::Type::Bool)
        schema_fail("\"plsm.warm_start\" must be a boolean");
      job.plsm_warm_start = (v->num != 0.0);
    }
    // THE GENTLE STEP AND THE SLOW WEIGHT RAMP (stage 7, the smooth carve, stage 1). Absent =
    // the PlsmOptions defaults (both 0 today: the same bytes).
    if (const JsonValue* v = find_key(*pl, "mma_asymptote_boxes")) {
      const double x = require_number(*v, "plsm.mma_asymptote_boxes");
      if (!(x >= 0.0 && x <= 100.0))
        schema_fail("\"plsm.mma_asymptote_boxes\" goes from 0 (today's step) to 100 move boxes");
      job.plsm_mma_asymptote_boxes = x;
    }
    if (const JsonValue* v = find_key(*pl, "weight_ramp_steps")) {
      const double x = require_number(*v, "plsm.weight_ramp_steps");
      if (!(x >= 0.0 && x <= 1000.0) || x != std::floor(x))
        schema_fail("\"plsm.weight_ramp_steps\" is a whole number of steps from 0 (off) to 1000");
      job.plsm_weight_ramp_steps = static_cast<int>(x);
    }
    // SMOOTH THE PUSH (stage 7, stage 4). Absent = the PlsmOptions default (0: the same bytes).
    if (const JsonValue* v = find_key(*pl, "push_smooth_mm")) {
      const double x = require_number(*v, "plsm.push_smooth_mm");
      if (!(x >= 0.0 && x <= 50.0))
        schema_fail("\"plsm.push_smooth_mm\" goes from 0 (off) to 50 mm");
      job.plsm_push_smooth_mm = x;
    }
    // CALM SURFACE (stages/calm-surface.md). Release 27 (TOReview 11-30 12:37Z): the
    // job key takes "off" or "manual" only; "auto" waits for the pool of test parts
    // (the maintainer 11-29: never run Auto to make a model).
    if (const JsonValue* c = find_key(*pl, "calm")) {
      require_object(*c, "plsm.calm");
      reject_unknown_keys(*c, {"mode", "strength_pct", "bump_mm"}, "plsm.calm");
      const std::string mode =
          require_nonempty_string(require_key(*c, "mode", "plsm.calm"), "plsm.calm.mode");
      const JsonValue* st = find_key(*c, "strength_pct");
      const JsonValue* bm = find_key(*c, "bump_mm");
      if (mode == "manual") {
        if (st == nullptr) schema_fail("\"plsm.calm\" mode \"manual\" takes \"strength_pct\"");
        const double x = require_number(*st, "plsm.calm.strength_pct");
        // 0-200 (TOReview 11-30 12:37Z): the range the maintainer has run (the v4
        // stand at 96: 100, 150 and 200 %); the measured table in the (i) says what
        // each value removes.
        if (!(x >= 0.0 && x <= 200.0))
          schema_fail("\"plsm.calm.strength_pct\" goes from 0 to 200");
        job.plsm_calm_weight = x / 100.0;
        if (bm != nullptr) {
          const double b = require_number(*bm, "plsm.calm.bump_mm");
          if (!(b > 0.0 && b <= 50.0))
            schema_fail("\"plsm.calm.bump_mm\" goes from above 0 to 50");
          job.plsm_calm_length_mm = b;
        }
      } else if (mode == "off") {
        if (st != nullptr || bm != nullptr)
          schema_fail("\"plsm.calm\": \"strength_pct\" and \"bump_mm\" go with mode "
                      "\"manual\" only");
      } else {
        schema_fail("\"plsm.calm.mode\" is \"off\" or \"manual\"");
      }
      job.plsm_calm_mode = mode;
    }
    // ── the volume-fraction ersatz (task 2026-08-13, item 2) ────────────────
    if (const JsonValue* v = find_key(*pl, "ersatz")) {
      job.plsm_ersatz = require_nonempty_string(*v, "plsm.ersatz");
      if (job.plsm_ersatz != "fraction" && job.plsm_ersatz != "heaviside")
        schema_fail(
            "\"plsm.ersatz\" must be \"fraction\" (the exact cell volume "
            "fraction inside {phi < 0}, the production default) or "
            "\"heaviside\" (the centre-sampled smoothed step it replaces)");
    }
    if (const JsonValue* v = find_key(*pl, "sens_weight")) {
      job.plsm_sens_weight = require_nonempty_string(*v, "plsm.sens_weight");
      if (job.plsm_sens_weight != "discrete" &&
          job.plsm_sens_weight != "continuum")
        schema_fail(
            "\"plsm.sens_weight\" must be \"discrete\" (the derivative of the "
            "stiffness law production actually runs, the default) or "
            "\"continuum\" (the classical shape derivative's strain-energy "
            "density, which is correct only for a LINEAR law and which R2 "
            "measured 45-56% off on this path)");
    }
    if (const JsonValue* v = find_key(*pl, "frac_samples")) {
      const double x = require_number(*v, "plsm.frac_samples");
      if (x < 2.0 || x > 16.0)
        schema_fail(
            "\"plsm.frac_samples\" must be in [2, 16] — 1 would put the only "
            "sample back at the cell centre, which is the approximation the "
            "volume fraction replaces");
      job.plsm_frac_samples = static_cast<int>(x);
    }
    if (const JsonValue* v = find_key(*pl, "frac_eps_mult")) {
      const double x = require_number(*v, "plsm.frac_eps_mult");
      if (!(x > 0.0)) schema_fail("\"plsm.frac_eps_mult\" must be > 0");
      job.plsm_frac_eps_mult = x;
    }
    if (const JsonValue* v = find_key(*pl, "frac_mollified")) {
      if (v->type != JsonValue::Type::Bool)
        schema_fail("\"plsm.frac_mollified\" must be a boolean");
      job.plsm_frac_mollified = (v->num != 0.0);
    }
    if (const JsonValue* v = find_key(*pl, "frac_sens_exact")) {
      if (v->type != JsonValue::Type::Bool)
        schema_fail("\"plsm.frac_sens_exact\" must be a boolean");
      job.plsm_frac_sens_exact = (v->num != 0.0);
    }
    if (const JsonValue* v = find_key(*pl, "frac_eps_l1")) {
      if (v->type != JsonValue::Type::Bool)
        schema_fail("\"plsm.frac_eps_l1\" must be a boolean");
      job.plsm_frac_eps_l1 = (v->num != 0.0);
    }
    // ── the margin-plateau stop (task 2026-08-13, item 3) ───────────────────
    if (const JsonValue* v = find_key(*pl, "margin_probe_every")) {
      const double x = require_number(*v, "plsm.margin_probe_every");
      if (x < 0.0) schema_fail("\"plsm.margin_probe_every\" must be >= 0 (0 = off)");
      job.plsm_margin_probe_every = static_cast<int>(x);
    }
    if (const JsonValue* v = find_key(*pl, "margin_plateau_probes")) {
      const double x = require_number(*v, "plsm.margin_plateau_probes");
      if (x < 1.0) schema_fail("\"plsm.margin_plateau_probes\" must be >= 1");
      job.plsm_margin_plateau_probes = static_cast<int>(x);
    }
    if (const JsonValue* v = find_key(*pl, "margin_plateau_tol")) {
      const double x = require_number(*v, "plsm.margin_plateau_tol");
      if (!(x >= 0.0)) schema_fail("\"plsm.margin_plateau_tol\" must be >= 0");
      job.plsm_margin_plateau_tol = x;
    }
  }

  // output block.
  {
    const JsonValue& out =
        require_object(require_key(root, "output", "the job"), "output");
    reject_unknown_keys(
        out,
        {"report", "mesh_format", "mesh_prefix", "smooth_factor",
         "project_cad_faces"},
        "output");
    job.output.report = require_nonempty_string(
        require_key(out, "report", "output"), "output.report");
    job.output.mesh_format = require_nonempty_string(
        require_key(out, "mesh_format", "output"), "output.mesh_format");
    if (job.output.mesh_format != "3mf" && job.output.mesh_format != "stl")
      schema_fail("output \"mesh_format\" must be \"3mf\" or \"stl\" (got \"" +
                  job.output.mesh_format + "\")");
    job.output.mesh_prefix = require_nonempty_string(
        require_key(out, "mesh_prefix", "output"), "output.mesh_prefix");
    // Optional smooth-export factor (handoff 086); absent => 1 (native export).
    if (const JsonValue* sf = find_key(out, "smooth_factor")) {
      job.output.smooth_factor =
          require_positive_int(*sf, "output.smooth_factor");
      if (job.output.smooth_factor < 1 || job.output.smooth_factor > 4)
        schema_fail("output \"smooth_factor\" must be in [1, 4] (got " +
                    std::to_string(job.output.smooth_factor) + ")");
    }
    // Optional CAD-face projection (task 2026-08-06-cad-face-projection);
    // absent => false, and the exported bytes are unchanged.
    if (const JsonValue* p = find_key(out, "project_cad_faces")) {
      if (p->type != JsonValue::Type::Bool)
        schema_fail("output \"project_cad_faces\" must be a boolean");
      job.output.project_cad_faces = (p->num != 0.0);
    }
  }

  // Optional "lattice" block (handoff 2026-07-28-lattice-generation-production).
  // Absent => present stays false and the run is byte-identical (the P1 bar).
  // A "grading" block changes what the lattice block may carry (see below), so
  // its presence is looked up first.
  const bool has_grading_block = find_key(root, "grading") != nullptr;
  if (const JsonValue* latv = find_key(root, "lattice")) {
    const JsonValue& lat = require_object(*latv, "lattice");
    reject_unknown_keys(lat,
                        {"topology", "cell_mm", "strut_radius_mm", "emit_stl",
                         "emit_3mf", "skin", "min_extrudable_width_mm",
                         "outer_finish", "emit_welded_stl", "welded_pitch_mm", "emit_organic_spans",
                         "emit_plan_laid",
                         "regions", "multiscale",
                         "stepped_cells", "scenarios", "whole_part",
                         "forecast_only", "organic_probe_cells_mm", "organic_probe_grades_mm",
                         "organic_recommend", "organic_look_cells_across",
                         "organic_recommend_margin", "organic_recommend_steps",
                         "require_lattice_void_reaches_exterior",
                         "require_no_midair_start"},
                        "lattice");
    job.lattice.present = true;
    if (const JsonValue* t = find_key(lat, "topology")) {
      job.lattice.topology = require_nonempty_string(*t, "lattice.topology");
      lattice_topology_stated = true;
      require_live_topology(job.lattice.topology, "lattice");
    }
    // Uniform geometry (cell_mm + strut_radius_mm): REQUIRED without a "grading"
    // block, REJECTED with one — a graded run derives the cell from
    // grading.cell_mm (raised to the printability floor) and the strut radii
    // from the run's own graded densities, so a uniform cell/radius here would
    // conflict and is refused rather than silently ignored (stage 4).
    if (has_grading_block) {
      for (const char* k : {"cell_mm", "strut_radius_mm"})
        if (find_key(lat, k))
          schema_fail(std::string("lattice \"") + k +
                      "\" is not allowed with a \"grading\" block: a graded run "
                      "derives the cell size from grading.cell_mm (raised to the "
                      "printability floor) and the strut radii from the run's own "
                      "graded densities");
    } else {
      job.lattice.cell_mm = require_number(
          require_key(lat, "cell_mm", "lattice"), "lattice.cell_mm");
      if (!(job.lattice.cell_mm > 0.0))
        schema_fail("lattice \"cell_mm\" must be > 0");
      job.lattice.strut_radius_mm =
          require_number(require_key(lat, "strut_radius_mm", "lattice"),
                         "lattice.strut_radius_mm");
      if (!(job.lattice.strut_radius_mm > 0.0))
        schema_fail("lattice \"strut_radius_mm\" must be > 0");
    }
    // Lattice ROLE regions (task lattice-page-core-hookup stage 1) — the
    // lattice.regions schema PR 254 proposed. Absent/empty => whole-part
    // lattice, byte-identical. Each entry is {role, kind, geometry} with the
    // SAME manual-primitive geometry a manual clearance carries; a malformed
    // role/kind is REFUSED, never defaulted (H1e).
    // ── ★ ANY-STEP STEPPED: the cells the app placed ───────────────────────────
    // (maintainer, 2026-09-18: "Send the cell list to core".) The app sends the exact
    // arrangement approved on screen and core lays down those cells; it runs no packer of
    // its own. `region_id` is 1-based in the job's own include-region order and
    // `origin_mm` is the cell's minimum corner in MODEL space, so the frame is derived
    // from the region named -- there is no second array to keep in step with this one.
    // What this stage refuses is malformed JSON and the wrong algorithm; what the RUN
    // refuses is a cell that breaks the menu rule, named.
    if (const JsonValue* sc = find_key(lat, "stepped_cells")) {
      if (sc->type != JsonValue::Type::Array)
        schema_fail("lattice \"stepped_cells\" must be an array");
      job.lattice.stepped_cells.reserve(sc->arr.size());
      for (const JsonValue& cv : sc->arr) {
        require_object(cv, "a lattice.stepped_cells entry");
        reject_unknown_keys(cv, {"region_id", "origin_mm", "size_mm", "rho"},
                            "a lattice.stepped_cells entry");
        SteppedCell c;
        const double id = require_number(
            require_key(cv, "region_id", "a lattice.stepped_cells entry"),
            "lattice.stepped_cells region_id");
        if (id < 1.0 || id != std::floor(id))
          schema_fail(
              "lattice.stepped_cells \"region_id\" must be a positive integer -- it is "
              "1-based in the job's own include-region order");
        c.region_id = static_cast<int>(id);
        c.origin = parse_vec3(require_key(cv, "origin_mm", "a lattice.stepped_cells entry"),
                              "lattice.stepped_cells origin_mm");
        c.size_mm = require_number(
            require_key(cv, "size_mm", "a lattice.stepped_cells entry"),
            "lattice.stepped_cells size_mm");
        if (!(c.size_mm > 0.0) || !std::isfinite(c.size_mm))
          schema_fail("lattice.stepped_cells \"size_mm\" must be finite and > 0");
        // ★ RULING C: the cell's own density, optional. Absent = core derives it.
        if (const JsonValue* rv2 = find_key(cv, "rho")) {
          c.rho = require_number(*rv2, "lattice.stepped_cells rho");
          if (!(c.rho > 0.0) || !(c.rho <= 1.0) || !std::isfinite(c.rho))
            schema_fail(
                "lattice.stepped_cells \"rho\" must be finite and in (0, 1] -- it is a "
                "RELATIVE density, the fraction of the cell that is material, not a "
                "strut width");
        }
        job.lattice.stepped_cells.push_back(c);
      }
    }
    // ★ E2.1: the scenarios this lattice is graded and certified on (job.hpp). The
    // names are checked against loads.scenarios after both blocks have parsed.
    if (const JsonValue* sv = find_key(lat, "scenarios")) {
      if (sv->type != JsonValue::Type::Array)
        schema_fail("\"lattice.scenarios\" must be an array of scenario names");
      if (sv->arr.empty())
        schema_fail(
            "\"lattice.scenarios\" is empty: a lattice graded on no scenario has no "
            "stress to follow and nothing to be certified against. Name at least one "
            "of the job's load scenarios, or leave the key out to use all of them.");
      for (const JsonValue& nv : sv->arr) {
        const std::string name = require_nonempty_string(nv, "a lattice.scenarios name");
        for (const std::string& seen : job.lattice.scenarios)
          if (seen == name)
            schema_fail("\"lattice.scenarios\" names \"" + name + "\" twice");
        job.lattice.scenarios.push_back(name);
      }
      job.lattice.scenarios_stated = true;
    }
    if (const JsonValue* regs = find_key(lat, "regions")) {
      if (regs->type != JsonValue::Type::Array)
        schema_fail("\"lattice.regions\" must be an array");
      for (const JsonValue& rv : regs->arr) {
        require_object(rv, "a lattice region");
        reject_unknown_keys(rv, {"role", "kind", "geometry", "face_id",
                                 "region_id", "relative_density",
                                 "synthetic_stress", "synthetic_foci",
                                 "synthetic_soft_mm", "label", "rho_min", "rho_max",
                                 "demand_exponent", "grading", "shape_grade",
                                 "shape_grade_band_mm", "cell_min_mm", "cell_max_mm",
                                 "shape_grade_strength", "outer_finish", "skin"},
                            "a lattice region");
        JobLatticeRegion reg;
        // ★ E2.6 + E3: the region's name and its own grading (job.hpp). The band is
        // checked against the TYPE's certifiable band once the type is resolved.
        if (const JsonValue* lv2 = find_key(rv, "label"))
          reg.label = require_nonempty_string(*lv2, "a lattice region label");
        const std::string named =
            reg.label.empty() ? "lattice region " + std::to_string(job.lattice.regions.size() + 1)
                              : "lattice region \"" + reg.label + "\"";
        auto own_grading = [&](const char* key) -> const JsonValue* {
          const JsonValue* v = find_key(rv, key);
          if (v != nullptr && find_key(rv, "role") != nullptr &&
              find_key(rv, "role")->type == JsonValue::Type::String &&
              find_key(rv, "role")->str != "include")
            schema_fail(named + ": \"" + key + "\" is an include region's own grading; "
                        "an exclude region is kept SOLID and has no lattice to grade");
          return v;
        };
        {
          const JsonValue* lo = own_grading("rho_min");
          const JsonValue* hi = own_grading("rho_max");
          if ((lo != nullptr) != (hi != nullptr))
            schema_fail(named + ": \"rho_min\" and \"rho_max\" are the region's density "
                        "band and come together");
          if (lo && hi) {
            reg.rho_min = require_number(*lo, "lattice region rho_min");
            reg.rho_max = require_number(*hi, "lattice region rho_max");
            if (!(reg.rho_min > 0.0) || !(reg.rho_max > reg.rho_min) || !(reg.rho_max <= 1.0))
              schema_fail(named + ": its band needs 0 < rho_min < rho_max <= 1 (got " +
                          fmt_g(reg.rho_min) + ", " + fmt_g(reg.rho_max) + ")");
            if (find_key(rv, "relative_density"))
              schema_fail(named + ": states both a \"relative_density\" and a band "
                          "(\"rho_min\", \"rho_max\"). One density or one band, not both.");
          }
        }
        if (const JsonValue* ge = own_grading("demand_exponent")) {
          reg.demand_exponent = require_number(*ge, "lattice region demand_exponent");
          if (!(reg.demand_exponent > 0.0) || !std::isfinite(reg.demand_exponent))
            schema_fail(named + ": \"demand_exponent\" must be finite and > 0");
        }
        if (const JsonValue* gm = own_grading("grading")) {
          reg.grading = require_nonempty_string(*gm, "lattice region grading");
          if (reg.grading != "off" && reg.grading != "stress" && reg.grading != "shape" &&
              reg.grading != "stress_shape")
            schema_fail(named + ": \"grading\" must be \"off\", \"stress\", \"shape\" "
                        "or \"stress_shape\" (got \"" + reg.grading + "\")");
        }
        if (const JsonValue* sg = own_grading("shape_grade")) {
          if (sg->type != JsonValue::Type::Bool)
            schema_fail(named + ": \"shape_grade\" must be a boolean");
          reg.shape_grade = sg->num != 0.0 ? 1 : 0;
          if (!reg.grading.empty() &&
              (reg.grading == "shape" || reg.grading == "stress_shape") != (reg.shape_grade == 1))
            schema_fail(named + ": \"grading\": \"" + reg.grading + "\" already sets the "
                        "shape grade " + (reg.shape_grade == 1 ? "off" : "on") +
                        ", and \"shape_grade\" says the opposite");
        }
        if (const JsonValue* sb = own_grading("shape_grade_band_mm")) {
          reg.shape_grade_band_mm = require_number(*sb, "lattice region shape_grade_band_mm");
          if (!(reg.shape_grade_band_mm >= 0.0) || !std::isfinite(reg.shape_grade_band_mm))
            schema_fail(named + ": \"shape_grade_band_mm\" must be finite and >= 0");
        }
        // ★ E3: the region's own cell window (swept only; checked once the grading
        // block is read, below).
        for (const char* key : {"cell_min_mm", "cell_max_mm"})
          if (const JsonValue* cv = own_grading(key)) {
            const double mm = require_number(*cv, (std::string("lattice region ") + key).c_str());
            if (!(mm > 0.0) || !std::isfinite(mm))
              schema_fail(named + ": \"" + key + "\" must be finite and > 0");
            (std::string(key) == "cell_min_mm" ? reg.cell_min_mm : reg.cell_max_mm) = mm;
          }
        if (reg.cell_min_mm > 0.0 && reg.cell_max_mm > 0.0 && reg.cell_max_mm < reg.cell_min_mm)
          schema_fail(named + ": its cell window needs cell_min_mm <= cell_max_mm (got " +
                      fmt_g(reg.cell_min_mm) + ", " + fmt_g(reg.cell_max_mm) + ")");
        if (const JsonValue* of = own_grading("outer_finish")) {
          reg.outer_finish = require_nonempty_string(*of, "lattice region outer_finish");
          if (reg.outer_finish != "none" && reg.outer_finish != "shell")
            schema_fail(named + ": \"outer_finish\" must be \"none\" (open) or \"shell\" "
                        "(covered) (got \"" + reg.outer_finish + "\")");
        }
        // ★ Skin per zone (ruling 11-08 (1)), and Rim per zone (ruling 11-08 (A): the rim
        // rides the shipped surface's sharp edges, a chain taken by its midpoint's zone).
        if (const JsonValue* sk = own_grading("skin")) {
          reg.skin = require_nonempty_string(*sk, "lattice region skin");
          if (reg.skin != "diagrid" && reg.skin != "rim" && reg.skin != "none")
            schema_fail(named + ": \"skin\" must be \"diagrid\" (Skin), \"rim\" (Rim) or "
                        "\"none\" (got \"" + reg.skin + "\")");
        }
        if (const JsonValue* ss = own_grading("shape_grade_strength")) {
          reg.shape_grade_strength = require_number(*ss, "lattice region shape_grade_strength");
          if (!(reg.shape_grade_strength >= -1.0 && reg.shape_grade_strength <= 1.0))
            schema_fail(named + ": \"shape_grade_strength\" must be in [-1, 1]");
        }
        if (!reg.grading.empty())
          reg.shape_grade = (reg.grading == "shape" || reg.grading == "stress_shape") ? 1 : 0;
        if (const JsonValue* sv = find_key(rv, "synthetic_stress")) {
          if (sv->type != JsonValue::Type::Bool)
            schema_fail("lattice region \"synthetic_stress\" must be a boolean");
          reg.synthetic_stress = (sv->num != 0.0);
        }
        if (const JsonValue* fv = find_key(rv, "synthetic_foci")) {
          if (fv->type != JsonValue::Type::Number || fv->num != std::floor(fv->num) ||
              fv->num < 1.0 || fv->num > 5.0)
            schema_fail("lattice region \"synthetic_foci\" must be an integer 1..5");
          reg.synthetic_foci = static_cast<int>(fv->num);
        }
        if (const JsonValue* sm = find_key(rv, "synthetic_soft_mm")) {
          if (sm->type != JsonValue::Type::Number || !(sm->num >= 0.0) ||
              !std::isfinite(sm->num))
            schema_fail("lattice region \"synthetic_soft_mm\" must be a finite number >= 0");
          reg.synthetic_soft_mm = sm->num;
        }
        // Optional provenance: the B-rep face this region was spawned from, so
        // the depth tie below can be CHECKED (task 2026-08-12 §0a).
        if (const JsonValue* fv = find_key(rv, "face_id")) {
          const double d = require_number(*fv, "lattice region face_id");
          if (d < 0.0 || d != std::floor(d))
            schema_fail("a lattice region \"face_id\" must be a non-negative "
                        "integer");
          reg.face_id = static_cast<int>(d);
        }
        reg.role = require_nonempty_string(
            require_key(rv, "role", "a lattice region"), "lattice region role");
        if (reg.role != "include" && reg.role != "exclude")
          schema_fail("a lattice region \"role\" must be \"include\" or "
                      "\"exclude\" (got \"" + reg.role + "\")");
        reg.kind = require_nonempty_string(
            require_key(rv, "kind", "a lattice region"), "lattice region kind");
        if (reg.kind != "bolt" && reg.kind != "face" && reg.kind != "region")
          schema_fail("a lattice region \"kind\" must be \"bolt\", \"face\" or "
                      "\"region\" (got \"" + reg.kind + "\")");
        // ★ A REGION-BACKED LATTICE REGION (task 2026-08-15-lattice-regions).
        // It names a face region and a depth; there is no analytic geometry to
        // give, and offering one would be a second source of truth for the same
        // volume. `region_id` is REQUIRED here and REFUSED on the other two
        // kinds — a bolt that also named a region would leave the run unable to
        // say which volume it latticed.
        if (const JsonValue* rid = find_key(rv, "region_id")) {
          if (reg.kind != "region")
            schema_fail("only a \"region\" lattice region may give a "
                        "\"region_id\" (this one is \"" + reg.kind + "\")");
          const double d = require_number(*rid, "lattice region region_id");
          if (d < 0.0 || d != std::floor(d))
            schema_fail("a lattice region \"region_id\" must be a non-negative "
                        "integer");
          reg.region_id = static_cast<int>(d);
        } else if (reg.kind == "region") {
          schema_fail("a \"region\" lattice region must give a \"region_id\" "
                      "naming one of \"loads.face_regions\"");
        }
        // ★ THE STATED DENSITY (task 2026-08-16-per-sector-density-override).
        // Optional; absent means DERIVED. Validated against the library band
        // HERE, because a density outside it has no measured tensor and the
        // grading law would silently clamp it — turning the user's instruction
        // into a different part, which §2(c) forbids.
        if (const JsonValue* dv = find_key(rv, "relative_density")) {
          if (reg.role != "include")
            schema_fail(
                "only an \"include\" lattice region may state a "
                "\"relative_density\" — an exclude region is kept SOLID and has "
                "no lattice to set a density for");
          reg.relative_density =
              require_number(*dv, "lattice region relative_density");
          const double lo = lattice_rho_min(LatticeTopology::Octet);
          const double hi = lattice_rho_max(LatticeTopology::Octet);
          if (!(reg.relative_density >= lo && reg.relative_density <= hi))
            schema_fail(
                "a lattice region \"relative_density\" must lie in the "
                "certifiable band [" + fmt_g(lo) + ", " +
                fmt_g(hi) + "] (got " +
                fmt_g(reg.relative_density) +
                "). Outside it the homogenized tensor has no measurement behind "
                "it, so the density cannot be certified at any cell.");
        }
        const JsonValue& gv = require_object(
            require_key(rv, "geometry", "a lattice region"),
            "lattice region geometry");
        if (reg.kind == "bolt") {
          reject_unknown_keys(
              gv, {"axis_point", "axis_dir", "radius_mm", "half_length_mm"},
              "a bolt lattice region geometry");
          reg.axis_point = parse_vec3(
              require_key(gv, "axis_point", "a bolt lattice region geometry"),
              "lattice region axis_point");
          reg.axis_dir = parse_vec3(
              require_key(gv, "axis_dir", "a bolt lattice region geometry"),
              "lattice region axis_dir");
          reg.radius_mm = require_number(
              require_key(gv, "radius_mm", "a bolt lattice region geometry"),
              "lattice region radius_mm");
          reg.half_length_mm = require_number(
              require_key(gv, "half_length_mm", "a bolt lattice region geometry"),
              "lattice region half_length_mm");
          if (!(reg.radius_mm > 0.0) || !(reg.half_length_mm > 0.0))
            schema_fail("a bolt lattice region radius_mm/half_length_mm must be "
                        "> 0 (a zero-extent region marks nothing)");
          const Vec3& ad = reg.axis_dir;
          if (ad.x * ad.x + ad.y * ad.y + ad.z * ad.z <= 0.0)
            schema_fail("a bolt lattice region \"axis_dir\" must be non-zero");
        } else if (reg.kind == "region") {
          // ★ ONE NUMBER: the depth. The volume is the face region's own voxel
          // set walked this far into the part solid — nothing else to declare,
          // and nothing else accepted.
          reject_unknown_keys(gv, {"depth_mm"}, "a region lattice geometry");
          reg.depth_mm = require_number(
              require_key(gv, "depth_mm", "a region lattice geometry"),
              "lattice region depth_mm");
          if (!(reg.depth_mm > 0.0))
            schema_fail("a region lattice region \"depth_mm\" must be > 0 (a "
                        "zero-depth region marks nothing)");
        } else {  // face
          reject_unknown_keys(
              gv, {"origin", "normal", "half_u_mm", "half_w_mm", "depth_mm", "outline_uv",
                   "frame_u", "frame_w", "slot_origin_mm", "plan_base_cell_mm"},
              "a face lattice region geometry");
          // ── ★ WHICH WALL (reviewer, 2026-09-30) ──────────────────────────
          // The run-time refusal these checks replace named the region -- "lattice
          // region N (face F)" -- and a parse-time refusal that names neither sends
          // the user to hunt through a list. The declared position is the region's
          // 1-based place in `lattice.regions`, which is what `regions.size() + 1` is
          // here because the region is pushed at the end of this iteration; the face
          // id is included when the job states one.
          const std::string which =
              "lattice region " +
              std::to_string(job.lattice.regions.size() + 1) +
              (reg.face_id >= 0 ? " (face " + std::to_string(reg.face_id) + ")" : "");
          // ── ★ origin AND normal ARE PARSED FIRST, BECAUSE THE FRAME CHECK READS
          // THE NORMAL (#354, 2026-09-30) ────────────────────────────────────
          // These two used to be parsed BELOW the frame block, so the "frame axes must
          // lie IN the face plane" test ran against `reg.normal`'s default Vec3{0,0,0}
          // and both dot products were 0 for every job ever submitted. The check could
          // not fire: an out-of-plane frame parsed clean and was caught only at run
          // time, by clearance.cpp's `frame_conflict`, after a solve. Order is the
          // whole fix -- and a zero normal is refused HERE, before anything divides by
          // its length.
          reg.origin = parse_vec3(
              require_key(gv, "origin", "a face lattice region geometry"),
              "lattice region origin");
          reg.normal = parse_vec3(
              require_key(gv, "normal", "a face lattice region geometry"),
              "lattice region normal");
          {
            const Vec3& nn = reg.normal;
            if (nn.x * nn.x + nn.y * nn.y + nn.z * nn.z <= 0.0)
              schema_fail(which + ": a face lattice region \"normal\" must be non-zero");
          }
          // ── ★ THE FRAME outline_uv IS IN, WHEN THE JOB STATES IT (app, 2026-09-22)
          // Both axes or neither: one alone cannot define a frame, and guessing the
          // other from the normal would silently reinstate the fitted convention this
          // key exists to retire. Unit length and mutual perpendicularity are checked
          // here because a frame that is neither is not a frame, and the failure
          // downstream would be a quietly skewed outline rather than an error.
          {
            const JsonValue* fu = find_key(gv, "frame_u");
            const JsonValue* fw = find_key(gv, "frame_w");
            if ((fu != nullptr) != (fw != nullptr))
              schema_fail(
                  which + ": a face lattice region geometry states one of \"frame_u\" / "
                  "\"frame_w\" without the other -- a frame needs both axes, and "
                  "deriving the missing one would put the outline back on the "
                  "convention these keys exist to replace");
            if (fu && fw) {
              reg.frame_u = parse_vec3(*fu, "a face lattice region \"frame_u\"");
              reg.frame_w = parse_vec3(*fw, "a face lattice region \"frame_w\"");
              auto len = [](const Vec3& v) {
                return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
              const double lu = len(reg.frame_u), lw = len(reg.frame_w);
              if (!(std::fabs(lu - 1.0) < 1e-6) || !(std::fabs(lw - 1.0) < 1e-6))
                schema_fail(
                    which + ": a face lattice region's \"frame_u\" / \"frame_w\" must be UNIT "
                    "vectors (got lengths " + std::to_string(lu) + " and " +
                    std::to_string(lw) + ")");
              const double uw = reg.frame_u.x * reg.frame_w.x +
                                reg.frame_u.y * reg.frame_w.y +
                                reg.frame_u.z * reg.frame_w.z;
              if (!(std::fabs(uw) < 1e-6))
                schema_fail(
                    which + ": a face lattice region's \"frame_u\" and \"frame_w\" must be "
                    "PERPENDICULAR (u . w = " + std::to_string(uw) + ")");
              // ★ AGAINST THE UNIT normal, AND THE DIRECTION OF THE EFFECT IS THIS
              // WAY ROUND (reviewer, 2026-09-30 -- the first version of this comment
              // had it backwards). u . n = |n| (u . n_hat), so the raw test
              // |u . n| < 1e-6 accepts |u . n_hat| < 1e-6 / |n|: a LONG normal makes
              // it STRICTER (on [0,0,3], 3.3e-7 rad) and a SHORT one makes it LOOSER
              // (on [0,0,1e-3] it admits a 1e-3 rad tilt, a thousand times the
              // intended bound). The loose case is the dangerous one and it is a short
              // normal, not a long one. Lying in the plane is a property of the
              // DIRECTION, so the tolerance must be too. (|n| > 0 is refused above.)
              const double ln = len(reg.normal);
              const Vec3 un{reg.normal.x / ln, reg.normal.y / ln, reg.normal.z / ln};
              const double nu = reg.frame_u.x * un.x + reg.frame_u.y * un.y +
                                reg.frame_u.z * un.z;
              const double nw = reg.frame_w.x * un.x + reg.frame_w.y * un.y +
                                reg.frame_w.z * un.z;
              if (!(std::fabs(nu) < 1e-6) || !(std::fabs(nw) < 1e-6))
                schema_fail(
                    which + ": a face lattice region's frame axes must lie IN the face plane "
                    "(u . n = " + std::to_string(nu) + ", w . n = " +
                    std::to_string(nw) + ") -- an axis out of plane means the frame "
                    "and the normal describe different faces");
            }
          }
          // ── ★ R1 / K2: THE IN-PLANE SLOT ORIGIN, AS A GRID PHASE ───────────────
          // This used to refuse a slot origin that did not lie in the face plane, on the
          // ruling of 2026-10-05. The reviewer corrected that on 2026-10-08: it is wrong
          // for a TILTED facet, whose grid in the app is world-aligned, so the point it
          // packed from legitimately stands off the plane. Core takes the point as the
          // grid PHASE and measures depth from the region's own plane instead
          // (SteppedPlanRegion::plane_origin), so a component along the normal changes the
          // phase and cannot move the prism. There is therefore nothing left to check
          // here: any point of the region's slot lattice is a valid phase, and core cannot
          // know that lattice independently of this point.
          if (const JsonValue* sv = find_key(gv, "slot_origin_mm")) {
            reg.slot_origin_mm =
                parse_vec3(*sv, "a face lattice region \"slot_origin_mm\"");
            reg.slot_origin_stated = true;
          }
          // ── ★ K1: THE PLAN'S BASE CELL, SENT ──────────────────────────────────
          // The slot size the app's ladder was built on. Not inferable from the plan: a
          // region need not contain a base-size cell. Validated here as a positive,
          // finite length; whether the plan's cells are steps of it is the validator's
          // question, and whether the region needs one at all is the run's (only a region
          // the plan places cells in does).
          if (const JsonValue* pb = find_key(gv, "plan_base_cell_mm")) {
            reg.plan_base_cell_mm =
                require_number(*pb, "lattice region plan_base_cell_mm");
            if (!(std::isfinite(reg.plan_base_cell_mm) && reg.plan_base_cell_mm > 0.0))
              schema_fail(which + ": a face lattice region \"plan_base_cell_mm\" must be "
                                  "finite and > 0 (got " +
                          std::to_string(reg.plan_base_cell_mm) + ")");
          }
          if (const JsonValue* ov = find_key(gv, "outline_uv")) {
            if (ov->type != JsonValue::Type::Array)
              schema_fail("a face lattice region \"outline_uv\" must be an array of loops");
            for (const JsonValue& loop : ov->arr) {
              if (loop.type != JsonValue::Type::Array || loop.arr.size() < 3)
                schema_fail("a face lattice region \"outline_uv\" loop must hold at least 3 [u, w] points");
              std::vector<std::array<double, 2>> pts;
              for (const JsonValue& pt : loop.arr) {
                if (pt.type != JsonValue::Type::Array || pt.arr.size() != 2 ||
                    pt.arr[0].type != JsonValue::Type::Number || pt.arr[1].type != JsonValue::Type::Number ||
                    !std::isfinite(pt.arr[0].num) || !std::isfinite(pt.arr[1].num))
                  schema_fail("a face lattice region \"outline_uv\" point must be [u, w] finite numbers");
                pts.push_back({pt.arr[0].num, pt.arr[1].num});
              }
              reg.outline_uv.push_back(std::move(pts));
            }
          }
          reg.half_u_mm = require_number(
              require_key(gv, "half_u_mm", "a face lattice region geometry"),
              "lattice region half_u_mm");
          reg.half_w_mm = require_number(
              require_key(gv, "half_w_mm", "a face lattice region geometry"),
              "lattice region half_w_mm");
          reg.depth_mm = require_number(
              require_key(gv, "depth_mm", "a face lattice region geometry"),
              "lattice region depth_mm");
          if (!(reg.half_u_mm > 0.0) || !(reg.half_w_mm > 0.0) ||
              !(reg.depth_mm > 0.0))
            schema_fail("a face lattice region half_u_mm/half_w_mm/depth_mm "
                        "must be > 0 (a zero-extent region marks nothing)");
        }
        job.lattice.regions.push_back(std::move(reg));
      }
    }
    // ★ E2.2: THE "- LATTICE FACES" MODE (job.hpp). The include regions stop limiting
    // the lattice: they leave `regions` for `whole_part_includes`, so every reader of
    // `regions` sees the whole part minus the excludes.
    if (const JsonValue* wp = find_key(lat, "whole_part")) {
      if (wp->type != JsonValue::Type::Bool)
        schema_fail("lattice \"whole_part\" must be a boolean");
      job.lattice.whole_part = (wp->num != 0.0);
    }
    if (job.lattice.whole_part) {
      std::vector<JobLatticeRegion> kept;
      for (JobLatticeRegion& r : job.lattice.regions) {
        if (r.role != "include") {
          kept.push_back(std::move(r));
          continue;
        }
        if (r.relative_density > 0.0 || r.synthetic_stress)
          schema_fail(
              "lattice \"whole_part\" latticed the whole part, so an include region "
              "there only carries its own grading: rho_min / rho_max, demand_exponent, "
              "grading and the shape grade. This include "
              "states \"" + std::string(r.relative_density > 0.0 ? "relative_density"
                                                                 : "synthetic_stress") +
              "\", which is not carried in that mode yet; it is refused rather than dropped.");
        job.lattice.whole_part_includes.push_back(std::move(r));
      }
      job.lattice.regions = std::move(kept);
    }
    // MULTISCALE (task multiscale-lattice-to). Absent => false => the two-step
    // pipeline, byte-identical. It needs a "grading" block: a multiscale design is
    // graded by construction (every latticed voxel carries its OWN density), so
    // asking for it without one is a contradiction, refused here rather than
    // silently ignored.
    if (const JsonValue* m = find_key(lat, "multiscale")) {
      if (m->type != JsonValue::Type::Bool)
        schema_fail("lattice \"multiscale\" must be a boolean");
      job.lattice.multiscale = (m->num != 0.0);
      if (job.lattice.multiscale && !has_grading_block)
        schema_fail(
            "lattice \"multiscale\" requires a \"grading\" block: a multiscale "
            "design is graded by construction (every latticed voxel carries its "
            "own relative density)");
    }
    if (const JsonValue* s = find_key(lat, "emit_stl")) {
      if (s->type != JsonValue::Type::Bool)
        schema_fail("lattice \"emit_stl\" must be a boolean");
      job.lattice.emit_stl = (s->num != 0.0);
    }
    if (const JsonValue* m = find_key(lat, "emit_3mf")) {
      if (m->type != JsonValue::Type::Bool)
        schema_fail("lattice \"emit_3mf\" must be a boolean");
      job.lattice.emit_3mf = (m->num != 0.0);
    }
    if (!job.lattice.emit_stl && !job.lattice.emit_3mf)
      schema_fail("lattice block requests neither STL nor 3MF output");
    // Boundary finish (handoff 2026-07-29-lattice-boundary-finish). "skin"
    // picks the finish; the clip to part + clearance keep-outs is not optional.
    if (const JsonValue* s = find_key(lat, "skin")) {
      job.lattice.skin = require_nonempty_string(*s, "lattice.skin");
      if (job.lattice.skin != "none" && job.lattice.skin != "rim" &&
          job.lattice.skin != "diagrid")
        schema_fail("lattice \"skin\" must be \"none\", \"rim\" or \"diagrid\" "
                    "(got \"" + job.lattice.skin + "\")");
    }
    if (const JsonValue* w = find_key(lat, "min_extrudable_width_mm")) {
      job.lattice.min_extrudable_width_mm =
          require_number(*w, "lattice.min_extrudable_width_mm");
      if (!(job.lattice.min_extrudable_width_mm > 0.0))
        schema_fail("lattice \"min_extrudable_width_mm\" must be > 0");
    }
    // Outer finish (task 2026-07-30-lattice-skin-freeform). Absent => "shell",
    // byte-identical to the boundary-finish behaviour.
    if (const JsonValue* w = find_key(lat, "emit_welded_stl")) {
      if (w->type != JsonValue::Type::Bool)
        schema_fail("lattice \"emit_welded_stl\" must be a boolean");
      job.lattice.emit_welded_stl = (w->num != 0.0);
    }
    // ★ THE EMITTED SPANS, AS A FILE. Post-clip, post-prune, post-finish — exactly
    // the geometry written into the mesh. Two consumers need it and neither can read
    // it out of an STL: comparing core's tracer against the gc2 coupon, and
    // certifying organic structurally through the beam-network solver, which already
    // speaks this format. The app already emits this key on organic jobs.
    if (const JsonValue* os = find_key(lat, "emit_organic_spans")) {
      if (os->type != JsonValue::Type::Bool)
        schema_fail("lattice \"emit_organic_spans\" must be a boolean");
      job.lattice.emit_organic_spans = (os->num != 0.0);
    }
    // ★ K4: the laid-plan ledger (job.hpp). A plain boolean, refused otherwise, and
    // the writer itself does nothing on a run that sent no plan.
    if (const JsonValue* pl = find_key(lat, "emit_plan_laid")) {
      if (pl->type != JsonValue::Type::Bool)
        schema_fail("lattice \"emit_plan_laid\" must be a boolean");
      job.lattice.emit_plan_laid = (pl->num != 0.0);
    }
    if (const JsonValue* wp = find_key(lat, "welded_pitch_mm")) {
      job.lattice.welded_pitch_mm =
          require_number(*wp, "lattice.welded_pitch_mm");
      if (!(job.lattice.welded_pitch_mm > 0.0))
        schema_fail("lattice \"welded_pitch_mm\" must be > 0 (omit it for the "
                    "strut-resolving default)");
    }
    if (const JsonValue* f = find_key(lat, "outer_finish")) {
      job.lattice.outer_finish =
          require_nonempty_string(*f, "lattice.outer_finish");
      if (job.lattice.outer_finish != "shell" &&
          job.lattice.outer_finish != "skin" &&
          job.lattice.outer_finish != "shell+skin" &&
          job.lattice.outer_finish != "none")
        schema_fail("lattice \"outer_finish\" must be \"shell\", \"skin\", "
                    "\"shell+skin\" or \"none\" (got \"" + job.lattice.outer_finish + "\")");
      // ★ E2.4: "none" is the open lattice with whatever skin the job asks for.
      if ((job.lattice.outer_finish == "skin" || job.lattice.outer_finish == "shell+skin") &&
          job.lattice.skin != "diagrid")
        schema_fail("lattice outer_finish \"" + job.lattice.outer_finish +
                    "\" needs skin \"diagrid\" — the diagrid IS the outer "
                    "finish that replaces or dresses the shell");
    }
    // THE PRE-FLIGHT FORECAST (task 2026-08-03-variant-postprocessing-fix, bar
    // F3). Absent => false => every existing job runs exactly as it did.
    if (const JsonValue* fo = find_key(lat, "forecast_only")) {
      if (fo->type != JsonValue::Type::Bool)
        schema_fail("lattice \"forecast_only\" must be a boolean");
      job.lattice.forecast_only = (fo->num != 0.0);
    }
    if (const JsonValue* rc = find_key(lat, "organic_recommend")) {
      if (rc->type != JsonValue::Type::String ||
          (rc->str != "off" && rc->str != "structural" && rc->str != "aesthetic" && rc->str != "auto"))
        schema_fail("lattice \"organic_recommend\" must be \"off\", \"structural\", \"aesthetic\" or \"auto\"");
      job.lattice.organic_recommend = rc->str;
    }
    if (const JsonValue* lk = find_key(lat, "organic_look_cells_across")) {
      if (lk->type != JsonValue::Type::Number || !(lk->num > 0.0) || !std::isfinite(lk->num))
        schema_fail("lattice \"organic_look_cells_across\" must be a finite number > 0");
      job.lattice.organic_look_cells_across = lk->num;
    }
    if (const JsonValue* rm = find_key(lat, "organic_recommend_margin")) {
      if (rm->type != JsonValue::Type::Number || !(rm->num >= 1.0) || !std::isfinite(rm->num))
        schema_fail("lattice \"organic_recommend_margin\" must be a finite number >= 1");
      job.lattice.organic_recommend_margin = rm->num;
    }
    if (const JsonValue* rs = find_key(lat, "organic_recommend_steps")) {
      if (rs->type != JsonValue::Type::Number || rs->num < 2.0 || rs->num > 8.0 ||
          rs->num != std::floor(rs->num))
        schema_fail("lattice \"organic_recommend_steps\" must be an integer in [2, 8]");
      job.lattice.organic_recommend_steps = static_cast<int>(rs->num);
    }
    if (const JsonValue* pc = find_key(lat, "organic_probe_cells_mm")) {
      if (pc->type != JsonValue::Type::Array)
        schema_fail("lattice \"organic_probe_cells_mm\" must be an array of numbers");
      for (const JsonValue& c : pc->arr) {
        if (c.type != JsonValue::Type::Number || !(c.num > 0.0) || !std::isfinite(c.num))
          schema_fail("lattice \"organic_probe_cells_mm\": every entry must be a finite number > 0");
        job.lattice.organic_probe_cells_mm.push_back(c.num);
      }
    }
    if (const JsonValue* pg = find_key(lat, "organic_probe_grades_mm")) {
      if (pg->type != JsonValue::Type::Array)
        schema_fail("lattice \"organic_probe_grades_mm\" must be an array of [lo, hi] pairs");
      for (const JsonValue& g : pg->arr) {
        if (g.type != JsonValue::Type::Array || g.arr.size() != 2 ||
            g.arr[0].type != JsonValue::Type::Number || g.arr[1].type != JsonValue::Type::Number ||
            !(g.arr[0].num > 0.0) || !(g.arr[1].num > g.arr[0].num) ||
            !std::isfinite(g.arr[1].num))
          schema_fail("lattice \"organic_probe_grades_mm\": every entry must be [lo, hi] with 0 < lo < hi");
        job.lattice.organic_probe_grades_mm.push_back({g.arr[0].num, g.arr[1].num});
      }
    }
    // THE ENCLOSED-VOID RULE (task 2026-08-05-lattice-void-reaches-exterior).
    // Absent => false => every existing job runs, and writes, exactly as it did.
    if (const JsonValue* rv =
            find_key(lat, "require_lattice_void_reaches_exterior")) {
      if (rv->type != JsonValue::Type::Bool)
        schema_fail("lattice \"require_lattice_void_reaches_exterior\" must be "
                    "a boolean");
      job.lattice.require_lattice_void_reaches_exterior = (rv->num != 0.0);
    }
    if (const JsonValue* mv = find_key(lat, "require_no_midair_start")) {
      if (mv->type != JsonValue::Type::Bool)
        schema_fail("lattice \"require_no_midair_start\" must be a boolean");
      job.lattice.require_no_midair_start = (mv->num != 0.0);
    }
  }

  // Optional "grading" block (handoff 2026-07-29-lattice-grading-law). Absent =>
  // present stays false and the run is byte-identical (bar L1). The certifiable band
  // and cells-per-member floor are NOT job knobs — the law reads them from core — so
  // they are not accepted here.
  if (const JsonValue* gradv = find_key(root, "grading")) {
    const JsonValue& gr = require_object(*gradv, "grading");
    reject_unknown_keys(
        gr, {"topology", "cell_mm", "min_extrudable_width_mm", "demand_exponent",
             "intent", "aesthetic_percentile", "aesthetic_rho_min",
             "max_relative_density",
             "aesthetic_rho_max", "aesthetic_adaptive_cells_per_member",
             "aesthetic_error_budget",
             "cell_mode", "cell_min_mm", "cell_max_mm",
             "retain_subfloor_in_unloaded_regions", "subfloor_stress_fraction",
             "subfloor_aggregate_cap", "report_region_cells",
             "subfloor_per_region",
             "algorithm", "organic_strut_width_mm",
             "organic_overhang_angle_deg", "organic_boundary_finish",
             "organic_shape_fit", "organic_shape_fit_only",
             "organic_scale", "organic_growth",
             "organic_transfer_ties", "organic_tie_swirl", "organic_solid_rim_mm",
             "shape_grade", "shape_grade_band_mm", "shape_grade_strength",
             "organic_base_mat", "organic_fill_mat", "organic_trim_below_base",
             "organic_strut_embed_mm",
             "organic_dual_contour", "organic_dc_cell_mm", "organic_dc_tolerance_mm",
             "organic_density_union_subdiv", "organic_calibrate_on_shipped",
             "stepped_min_tile_mm",
             "organic_structural_certification", "structural_certification"},
        "grading");
    job.grading.present = true;
    if (const JsonValue* t = find_key(gr, "topology")) {
      job.grading.topology = require_nonempty_string(*t, "grading.topology");
      grading_topology_stated = true;
      require_live_topology(job.grading.topology, "grading");
    }
    // Cell-size mode (handoff 2026-08-01-lattice-cell-size-sweep). Absent => "fixed",
    // which is the pre-sweep schema exactly: cell_mm required, no ladder keys.
    if (const JsonValue* m = find_key(gr, "cell_mode")) {
      job.grading.cell_mode = require_nonempty_string(*m, "grading.cell_mode");
      CellSizeMode parsed;
      if (!cell_size_mode_from_name(job.grading.cell_mode.c_str(), parsed))
        schema_fail(
            "grading \"cell_mode\" must be \"fixed\", \"auto\", \"swept\" or "
            "\"fit\" (got \"" + job.grading.cell_mode + "\")");
    }
    const bool swept = job.grading.cell_mode == "swept";
    const bool auto_cell = job.grading.cell_mode == "auto";
    // FIT (task 2026-08-05-lattice-cell-fit-mode). The cell is DERIVED per declared
    // include region, so like "auto" it takes no target — and unlike any other mode it
    // needs somewhere to derive FROM.
    const bool fit_cell = job.grading.cell_mode == "fit";
    if (swept) {
      // A target cell alongside a ladder is a CONFLICT, not a hint: refuse it rather
      // than silently ignore one of the two.
      if (find_key(gr, "cell_mm"))
        schema_fail(
            "grading \"cell_mm\" is not allowed with \"cell_mode\": \"swept\" — the "
            "swept ladder is set by \"cell_min_mm\" and \"cell_max_mm\"");
      job.grading.cell_min_mm = require_number(
          require_key(gr, "cell_min_mm", "grading"), "grading.cell_min_mm");
      job.grading.cell_max_mm = require_number(
          require_key(gr, "cell_max_mm", "grading"), "grading.cell_max_mm");
      if (!(job.grading.cell_min_mm > 0.0))
        schema_fail("grading \"cell_min_mm\" must be > 0");
      if (!(job.grading.cell_max_mm >= job.grading.cell_min_mm))
        schema_fail("grading \"cell_max_mm\" must be >= \"cell_min_mm\"");
    } else {
      if (find_key(gr, "cell_min_mm") || find_key(gr, "cell_max_mm"))
        schema_fail(
            "grading \"cell_min_mm\" / \"cell_max_mm\" are only allowed with "
            "\"cell_mode\": \"swept\"");
      if (auto_cell || fit_cell) {
        // Core picks the cell; a stated target would be ignored, so refuse it.
        if (find_key(gr, "cell_mm"))
          schema_fail(
              std::string("grading \"cell_mm\" is not allowed with "
                          "\"cell_mode\": \"") +
              (fit_cell ? "fit\" — core derives the cell from each declared include "
                          "region's own extent"
                        : "auto\" — core chooses the cell from the printability "
                          "floor"));
      } else {
        job.grading.cell_mm =
            require_number(require_key(gr, "cell_mm", "grading"), "grading.cell_mm");
        if (!(job.grading.cell_mm > 0.0))
          schema_fail("grading \"cell_mm\" must be > 0");
      }
    }
    job.grading.min_extrudable_width_mm = require_number(
        require_key(gr, "min_extrudable_width_mm", "grading"),
        "grading.min_extrudable_width_mm");
    if (!(job.grading.min_extrudable_width_mm > 0.0))
      schema_fail("grading \"min_extrudable_width_mm\" must be > 0");
    // ★ THE LATTICE ALGORITHM (task 2026-08-21-organic-lattice, §4). Refused rather
    // than defaulted when unknown, exactly as the intent is: an absent key means
    // "doubled" and a MISSPELLED one means nothing at all.
    if (const JsonValue* av = find_key(gr, "algorithm")) {
      job.grading.algorithm = require_nonempty_string(*av, "grading.algorithm");
      LatticeAlgorithm parsed;
      if (!lattice_algorithm_from_name(job.grading.algorithm.c_str(), parsed))
        schema_fail(
            "grading \"algorithm\" must be \"doubled\", \"stepped\" or "
            "\"organic\" (got \"" + job.grading.algorithm + "\")");
    }
    const bool organic_alg = job.grading.algorithm == "organic";
    if (const JsonValue* v = find_key(gr, "organic_strut_width_mm")) {
      if (!organic_alg)
        schema_fail(
            "grading \"organic_strut_width_mm\" is only allowed with "
            "\"algorithm\": \"organic\"");
      job.grading.organic_strut_width_mm =
          require_number(*v, "grading.organic_strut_width_mm");
      if (!(job.grading.organic_strut_width_mm > 0.0))
        schema_fail("grading \"organic_strut_width_mm\" must be > 0");
    }
    if (const JsonValue* v = find_key(gr, "organic_overhang_angle_deg")) {
      if (!organic_alg)
        schema_fail(
            "grading \"organic_overhang_angle_deg\" is only allowed with "
            "\"algorithm\": \"organic\"");
      job.grading.organic_overhang_angle_deg =
          require_number(*v, "grading.organic_overhang_angle_deg");
      if (!(job.grading.organic_overhang_angle_deg >= 0.0 &&
            job.grading.organic_overhang_angle_deg <= 90.0))
        schema_fail(
            "grading \"organic_overhang_angle_deg\" must be in [0, 90] "
            "(0 disarms the clamp)");
    }
    // ★★ THE CAPABILITY SIGNAL FOR ORGANIC UNDER STRUCTURAL INTENT.
    // A schema key, so the app can probe it with gradingSchemaAccepts() — the
    // mechanism it already has — rather than needing a version number.
    //
    // It is REQUIRED when algorithm=organic and intent=structural, and refused
    // otherwise, because it names WHICH instrument certified the lattice. The only
    // accepted value is "beam_network": the emitted spans solved as a welded beam
    // network tied into the solid, which is the one instrument that does not read a
    // density against the octet tensor. A structural organic run certified against
    // that tensor would report a margin for a material this lattice is not.
    // ★ "structural_certification" is the name now that Stepped needs it too; the
    // organic spelling stays as an ALIAS so every job already in flight keeps working.
    // Naming both is refused rather than resolved -- a job that says the instrument twice
    // has an opinion about it, and silently picking one would hide a disagreement.
    if (find_key(gr, "structural_certification") &&
        find_key(gr, "organic_structural_certification"))
      schema_fail(
          "grading names both \"structural_certification\" and its alias "
          "\"organic_structural_certification\"; state one");
    if (const JsonValue* v = find_key(gr, "structural_certification")) {
      job.grading.organic_structural_certification =
          require_nonempty_string(*v, "grading.structural_certification");
      if (job.grading.organic_structural_certification != "beam_network")
        schema_fail(
            "grading \"structural_certification\" must be \"beam_network\" (got \"" +
            job.grading.organic_structural_certification + "\")");
    }
    if (const JsonValue* v = find_key(gr, "organic_structural_certification")) {
      job.grading.organic_structural_certification =
          require_nonempty_string(*v, "grading.organic_structural_certification");
      if (job.grading.organic_structural_certification != "beam_network")
        schema_fail(
            "grading \"organic_structural_certification\" must be \"beam_network\" "
            "(got \"" + job.grading.organic_structural_certification + "\")");
    }
    if (const JsonValue* v = find_key(gr, "organic_boundary_finish")) {
      if (!organic_alg)
        schema_fail(
            "grading \"organic_boundary_finish\" is only allowed with "
            "\"algorithm\": \"organic\"");
      job.grading.organic_boundary_finish =
          require_nonempty_string(*v, "grading.organic_boundary_finish");
      const std::string& bf = job.grading.organic_boundary_finish;
      if (bf != "clean" && bf != "rim" && bf != "skin")
        schema_fail(
            "grading \"organic_boundary_finish\" must be \"clean\", \"rim\" or "
            "\"skin\" (got \"" + bf + "\")");
    }
    // ★ THE INTENT (amendment §1). Refused rather than defaulted when unknown: a
    // job schema never silently falls back to an intent nobody asked for.
    if (const JsonValue* iv = find_key(gr, "intent")) {
      job.grading.intent = require_nonempty_string(*iv, "grading.intent");
      GradingIntent parsed;
      if (!grading_intent_from_name(job.grading.intent.c_str(), parsed))
        schema_fail("grading \"intent\" must be \"structural\" or \"aesthetic\" (got \"" +
                    job.grading.intent + "\")");
    }
    // ★★ THE KEY AND THE INTENT MUST AGREE, and the schema says so rather than the
    // run discovering it later. Organic under STRUCTURAL intent must name its
    // instrument; anything else must not carry the key at all, so a job cannot claim
    // a certification it never asked to run.
    {
      const bool organic_structural =
          job.grading.algorithm == "organic" && job.grading.intent == "structural";
      if (organic_structural && job.grading.organic_structural_certification.empty())
        schema_fail(
            "grading \"organic_structural_certification\": \"beam_network\" is "
            "REQUIRED for an organic lattice under structural intent. The certificate "
            "for organic is the beam network solved over the emitted spans; the "
            "density-against-octet-tensor path does not describe traced geometry.");
      // ★ AND STEPPED MAY NAME IT TOO (brief of 2026-09-17 §3.1). Any-step Stepped is
      // not offered the tensor certificate at all -- cells of different families share no
      // nodes, and the tensor assumes they do -- so the beam network is its structural
      // instrument exactly as it is organic's. The key is therefore meaningful for BOTH
      // algorithms; it stays refused everywhere else, where nothing would consume it.
      // ★ stepped_cells is meaningful for ONE algorithm. Refused elsewhere rather than
      // ignored, so a job that packs a plan and then asks for doubled or organic fails
      // loudly instead of silently shipping a lattice that is not the one on screen.
      // ★ RULING A (maintainer, 2026-09-18): DEFAULT GRADE SENDS ITS CELLS TOO. The
      // app packs the doubled ladder in the same bake that packs any-step, so the list
      // is the picture for both and there is ONE code path that lays cells down. The
      // dyadic planner is not consulted when the list is present. Organic has no cells
      // at all, so it is still refused there.
      if (!job.lattice.stepped_cells.empty() && job.grading.algorithm != "stepped" &&
          job.grading.algorithm != "doubled")
        schema_fail(
            "lattice \"stepped_cells\" is only allowed with \"algorithm\": \"stepped\" "
            "or \"doubled\" (this job says \"" + job.grading.algorithm + "\"). The cell "
            "list IS the plan the preview drew; organic has no cells to send.");
      const bool stepped_may_name =
          job.grading.algorithm == "stepped" && job.grading.intent != "aesthetic";
      if (!organic_structural && !stepped_may_name &&
          !job.grading.organic_structural_certification.empty())
        schema_fail(
            "grading \"structural_certification\" is only meaningful for an organic or "
            "a stepped lattice under structural intent (algorithm is \"" +
            job.grading.algorithm + "\", intent is \"" + job.grading.intent + "\")");
    }
    // ★★ SHAPE-FIT GRADING REQUIRES THE AESTHETIC INTENT, and is REFUSED under any
    // other, rather than being quietly dropped. Shape fit adds a second, GEOMETRIC
    // driver to the cell size — distance to the boundary alongside the stress
    // percentile — so that a cell near a wall is sized to FIT the wall instead of
    // being tessellated and then truncated by the trim.
    //
    // ★ WHY IT CANNOT RIDE ALONG WITH "structural". It only ever SHRINKS cells, so it
    // cannot breach the slenderness or cells-per-member floors — but shrinking cells
    // ADDS MATERIAL, and under a structural intent the density is what the certificate
    // is computed against. A geometric term silently overriding the stress-driven size
    // would move the certified mass and margin for a reason no load case asked for.
    // Under an aesthetic intent the density is explicitly a look, and more plastic is
    // not a defect.
    //
    // ★ ORGANIC NO LONGER REQUIRES THE AESTHETIC INTENT. It once did, and the two
    // organic shape-fit keys below carried their own copies of that requirement so
    // they would not silently inherit a relaxation. The relaxation has now happened
    // DELIBERATELY on all three: refuse_organic_structural admits a structural organic
    // job that names "organic_structural_certification": "beam_network", and both
    // shape-fit keys are admitted with it. Each key states its own reason below.
    if (const JsonValue* tv = find_key(gr, "organic_transfer_ties")) {
      if (tv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_transfer_ties\" must be a boolean");
      if (!organic_alg)
        schema_fail(
            "grading \"organic_transfer_ties\" is only allowed with "
            "algorithm \"organic\"");
      job.grading.organic_transfer_ties = (tv->num != 0.0);
    }
    if (const JsonValue* em = find_key(gr, "organic_strut_embed_mm")) {
      if (em->type != JsonValue::Type::Number || !std::isfinite(em->num) || em->num < 0.0)
        schema_fail(
            "grading \"organic_strut_embed_mm\" must be a finite number >= 0 (0 = off)");
      if (!organic_alg)
        schema_fail(
            "grading \"organic_strut_embed_mm\" is only allowed with "
            "algorithm \"organic\"");
      job.grading.organic_strut_embed_mm = em->num;
    }
    if (const JsonValue* dcv = find_key(gr, "organic_dual_contour")) {
      if (dcv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_dual_contour\" must be a boolean");
      if (!organic_alg)
        schema_fail(
            "grading \"organic_dual_contour\" is only allowed with "
            "algorithm \"organic\"");
      job.grading.organic_dual_contour = (dcv->num != 0.0);
    }
    for (const char* k : {"organic_dc_cell_mm", "organic_dc_tolerance_mm"}) {
      const JsonValue* v = find_key(gr, k);
      if (!v) continue;
      if (v->type != JsonValue::Type::Number || !std::isfinite(v->num) || v->num < 0.0)
        schema_fail(std::string("grading \"") + k +
                    "\" must be a finite number >= 0 (0 = derived)");
      if (!organic_alg)
        schema_fail(std::string("grading \"") + k +
                    "\" is only allowed with algorithm \"organic\"");
      if (std::string(k) == "organic_dc_cell_mm") job.grading.organic_dc_cell_mm = v->num;
      else job.grading.organic_dc_tolerance_mm = v->num;
    }
    if (const JsonValue* mt = find_key(gr, "stepped_min_tile_mm")) {
      if (mt->type != JsonValue::Type::Number || !std::isfinite(mt->num) || mt->num < 0.0)
        schema_fail("grading \"stepped_min_tile_mm\" must be a finite number >= 0");
      if (job.grading.algorithm != "stepped")
        schema_fail(
            "grading \"stepped_min_tile_mm\" is only allowed with \"algorithm\": "
            "\"stepped\" (this job says \"" + job.grading.algorithm +
            "\"). It bounds an any-step TILE; note it is NOT \"cell_min_mm\", which is "
            "the swept window's lower end and a different quantity.");
      job.grading.stepped_min_tile_mm = mt->num;
    }
    if (const JsonValue* cs = find_key(gr, "organic_calibrate_on_shipped")) {
      if (cs->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_calibrate_on_shipped\" must be a boolean");
      if (!organic_alg)
        schema_fail("grading \"organic_calibrate_on_shipped\" is only allowed with "
                    "algorithm \"organic\"");
      job.grading.organic_calibrate_on_shipped = (cs->num != 0.0);
    }
    if (const JsonValue* uv = find_key(gr, "organic_density_union_subdiv")) {
      if (uv->type != JsonValue::Type::Number || !std::isfinite(uv->num) ||
          uv->num < 0.0 || uv->num > 32.0 || uv->num != std::floor(uv->num))
        schema_fail("grading \"organic_density_union_subdiv\" must be an integer 0..32 "
                    "(0 = the deposit)");
      if (!organic_alg)
        schema_fail("grading \"organic_density_union_subdiv\" is only allowed with "
                    "algorithm \"organic\"");
      job.grading.organic_density_union_subdiv = static_cast<int>(uv->num);
    }
    if (const JsonValue* pv = find_key(gr, "organic_base_mat")) {
      if (pv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_base_mat\" must be a boolean");
      if (!organic_alg)
        schema_fail("grading \"organic_base_mat\" is only allowed with algorithm \"organic\"");
      job.grading.organic_base_mat = (pv->num != 0.0);
    }
    if (const JsonValue* pv = find_key(gr, "organic_fill_mat")) {
      if (pv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_fill_mat\" must be a boolean");
      if (!organic_alg)
        schema_fail("grading \"organic_fill_mat\" is only allowed with algorithm \"organic\"");
      job.grading.organic_fill_mat = (pv->num != 0.0);
    }
    if (const JsonValue* pv = find_key(gr, "organic_trim_below_base")) {
      if (pv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_trim_below_base\" must be a boolean");
      if (!organic_alg)
        schema_fail("grading \"organic_trim_below_base\" is only allowed with algorithm \"organic\"");
      job.grading.organic_trim_below_base = (pv->num != 0.0);
    }
    if (const JsonValue* rm = find_key(gr, "organic_solid_rim_mm")) {
      if (rm->type != JsonValue::Type::Number || !(rm->num >= 0.0) || !std::isfinite(rm->num))
        schema_fail("grading \"organic_solid_rim_mm\" must be a finite number >= 0 (0 = off)");
      if (!organic_alg)
        schema_fail("grading \"organic_solid_rim_mm\" is only allowed with algorithm \"organic\"");
      job.grading.organic_solid_rim_mm = rm->num;
    }
    // ★ RULING B: the shape grade, and the band the bleed rule reads. Octet only --
    // organic's counterpart is organic_solid_rim_mm, and a job naming both would be
    // asking two different mechanisms for one outline.
    if (const JsonValue* sg = find_key(gr, "shape_grade")) {
      if (sg->type != JsonValue::Type::Bool)
        schema_fail("grading \"shape_grade\" must be a boolean");
      if (organic_alg)
        schema_fail(
            "grading \"shape_grade\" is the OCTET outline beam (brief §1.5) and is not "
            "allowed with algorithm \"organic\" -- organic grades to solid at the "
            "outline through \"organic_solid_rim_mm\", which is the same requirement "
            "answered by the mechanism that path already has");
      job.grading.shape_grade = (sg->num != 0.0);
    }
    if (const JsonValue* sb = find_key(gr, "shape_grade_band_mm")) {
      if (sb->type != JsonValue::Type::Number || !(sb->num >= 0.0) ||
          !std::isfinite(sb->num))
        schema_fail(
            "grading \"shape_grade_band_mm\" must be a finite number >= 0 (0 = no bleed)");
      if (!job.grading.shape_grade)
        schema_fail(
            "grading \"shape_grade_band_mm\" is the band the outline beam's BLEED rule "
            "reads, so it needs \"shape_grade\": true -- without the shape grade there "
            "is no outline beam to bleed");
      job.grading.shape_grade_band_mm = sb->num;
    }
    // ★ ruling 2: the band's strength (job.hpp)
    if (const JsonValue* ss = find_key(gr, "shape_grade_strength")) {
      if (ss->type != JsonValue::Type::Number || !(ss->num >= -1.0 && ss->num <= 1.0))
        schema_fail("grading \"shape_grade_strength\" must be a number in [-1, 1]");
      if (!job.grading.shape_grade)
        schema_fail("grading \"shape_grade_strength\" scales the shape-grade band, so it "
                    "needs \"shape_grade\": true");
      job.grading.shape_grade_strength = ss->num;
    }
    if (const JsonValue* sw = find_key(gr, "organic_tie_swirl")) {
      if (sw->type != JsonValue::Type::Number || !(sw->num >= 0.0 && sw->num <= 1.0))
        schema_fail("grading \"organic_tie_swirl\" must be a number in [0, 1]");
      if (!organic_alg)
        schema_fail("grading \"organic_tie_swirl\" is only allowed with algorithm \"organic\"");
      job.grading.organic_tie_swirl = sw->num;
    }
    if (const JsonValue* sv = find_key(gr, "organic_shape_fit")) {
      if (sv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_shape_fit\" must be a boolean");
      if (!organic_alg)
        schema_fail(
            "grading \"organic_shape_fit\" is only allowed with "
            "algorithm \"organic\"");
      job.grading.organic_shape_fit = (sv->num != 0.0);
      // ★★ THE AESTHETIC-ONLY REQUIREMENT IS LIFTED (maintainer's call). It read:
      // "shape fit changes the density, which under a structural intent is what the
      // certificate is computed against". That was true of the DENSITY-KEYED
      // certificate, which looks strength up as a function of relative density: change
      // the density after the lookup and the lookup describes other geometry.
      //
      // It is not true of certify_organic_structural, which never reads density at
      // all -- it solves the struts themselves as frame elements, so it certifies
      // whatever geometry shape fit produced. And on the organic path the density-keyed
      // certificate ALREADY reports tensor_out_of_regime, so the rule was guarding a
      // number this path had already marked void.
      //
      // ★ SHAPE FIT CAN ONLY REFINE. Both caps (member width / n*, and twice the
      // distance to the region boundary) are applied ONLY when smaller than the
      // stress-driven cell -- see the `cap < spacing[e]` test in run_job.cpp. It
      // shrinks cells and never enlarges one, and the bead is recomputed to match. So
      // it ADDS material where members are thin or near a boundary, which is the
      // strongest lattice-strength lever this project has measured (2.87 MPa at 6 mm
      // cells vs 87.5 MPa at 3 mm: the coarse lattice stops SHARING load).
    }
    // ★★ SHAPE FIT IS ON FOR ORGANIC UNLESS THE JOB SAYS OTHERWISE. The maintainer's
    // ruling: "I always felt like Shape fit was a requirement." It can only REFINE
    // (both of its caps apply only when smaller than the stress-driven cell), so an
    // absent key defaulting to OFF meant every organic job that did not spell it out
    // ran without the one pass that fits the lattice to the shape -- including every
    // measurement in the 2026-09-04 investigation. Absent now means on; an explicit
    // false is still honoured, and the receipt reports which.
    if (organic_alg && !find_key(gr, "organic_shape_fit"))
      job.grading.organic_shape_fit = true;
    if (!organic_alg && job.lattice.organic_recommend != "off")
      schema_fail("lattice \"organic_recommend\" needs grading.algorithm \"organic\"");
    if (!organic_alg && (!job.lattice.organic_probe_cells_mm.empty() ||
                         !job.lattice.organic_probe_grades_mm.empty()))
      schema_fail("lattice \"organic_probe_cells_mm\" / \"organic_probe_grades_mm\" are only "
                  "allowed with grading algorithm \"organic\"");
    // ★ SYNTHETIC STRESS IS AESTHETIC-ONLY, AND ORGANIC-ONLY. A structural lattice
    // must follow the real load; the synthetic tensor exists so a wall that carries
    // nothing still gets a coherent weave, and nothing certified may read it.
    for (const JobLatticeRegion& rg : job.lattice.regions) {
      if (!rg.synthetic_stress) continue;
      if (!organic_alg)
        schema_fail("lattice region \"synthetic_stress\" is only allowed with "
                    "grading algorithm \"organic\"");
      if (job.grading.intent != "aesthetic")
        schema_fail("lattice region \"synthetic_stress\" is only allowed under "
                    "grading intent \"aesthetic\" -- a structural lattice must "
                    "follow the real load");
    }
    if (const JsonValue* gv = find_key(gr, "organic_growth")) {
      if (gv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_growth\" must be a boolean");
      job.grading.organic_growth = (gv->num != 0.0);
      if (job.grading.organic_growth && !organic_alg)
        schema_fail(
            "grading \"organic_growth\" is only allowed with algorithm \"organic\"");
      // ★★ GROWTH WITHOUT A STATED LAYER HEIGHT IS A SCHEMA ERROR, not a default.
      // The generator asks its support question ONE LAYER AT A TIME, so the layer
      // height is the discretisation the whole printability argument is computed in.
      // Unstated, it fell back to half a voxel: 0.85 mm on the maintainer's 1.705 mm
      // grid — about four times a real layer — and the argument was then made in the
      // wrong units with nothing raised. `layer_height_mm` defaults to 0.0 and is only
      // set when stated, so this tests STATED, not merely positive.
      if (job.grading.organic_growth && !(job.loads.layer_height_mm > 0.0))
        schema_fail(
            "grading \"organic_growth\" requires a stated loads "
            "\"layer_height_mm\": growth asks its support question one layer at a "
            "time, and without a stated layer height it would silently substitute "
            "half a voxel");
    }
    if (const JsonValue* sv = find_key(gr, "organic_scale")) {
      job.grading.organic_scale = require_number(*sv, "grading.organic_scale");
      if (!(job.grading.organic_scale > 0.0) ||
          !std::isfinite(job.grading.organic_scale))
        schema_fail("grading \"organic_scale\" must be finite and > 0");
      if (!organic_alg)
        schema_fail(
            "grading \"organic_scale\" is only allowed with algorithm \"organic\"");
    }
    if (const JsonValue* sv = find_key(gr, "organic_shape_fit_only")) {
      if (sv->type != JsonValue::Type::Bool)
        schema_fail("grading \"organic_shape_fit_only\" must be a boolean");
      job.grading.organic_shape_fit_only = (sv->num != 0.0);
      if (job.grading.organic_shape_fit_only) {
        if (!job.grading.organic_shape_fit)
          schema_fail(
              "grading \"organic_shape_fit_only\" requires "
              "\"organic_shape_fit\": true");
        // ★★ ALSO LIFTED, and this one had a DIFFERENT reason: "a cell size that
        // does not answer to demand makes no structural claim". That was right while
        // nothing measured the result -- the claim could only be inferred from the
        // density, so a cell chosen by shape alone supported no inference. The
        // beam-network certificate MEASURES the finished struts, so the claim is no
        // longer inferred from how the cell was chosen. A shape-driven lattice that
        // is too weak is refused by the certificate, which names the governing strut.
        if (!(job.grading.cell_min_mm > 0.0 &&
              job.grading.cell_max_mm >= job.grading.cell_min_mm))
          schema_fail(
              "grading \"organic_shape_fit_only\" needs a cell window "
              "(cell_min_mm, cell_max_mm): the shape grades BETWEEN them");
      }
    }
    if (const JsonValue* q = find_key(gr, "aesthetic_percentile")) {
      job.grading.aesthetic_percentile =
          require_number(*q, "grading.aesthetic_percentile");
      if (!(job.grading.aesthetic_percentile > 0.0 &&
            job.grading.aesthetic_percentile <= 1.0))
        schema_fail("grading \"aesthetic_percentile\" must be in (0, 1]");
    }
    if (const JsonValue* v = find_key(gr, "aesthetic_rho_min"))
      job.grading.aesthetic_rho_min =
          require_number(*v, "grading.aesthetic_rho_min");
    if (const JsonValue* v = find_key(gr, "aesthetic_adaptive_cells_per_member")) {
      if (v->type != JsonValue::Type::Bool)
        schema_fail("grading \"aesthetic_adaptive_cells_per_member\" must be a boolean");
      job.grading.aesthetic_adaptive_cells_per_member = (v->num != 0.0);
    }
    if (const JsonValue* v = find_key(gr, "aesthetic_error_budget")) {
      job.grading.aesthetic_error_budget =
          require_number(*v, "grading.aesthetic_error_budget");
      if (!(job.grading.aesthetic_error_budget > 0.0))
        schema_fail("grading \"aesthetic_error_budget\" must be > 0");
    }
    if (const JsonValue* v = find_key(gr, "max_relative_density")) {
      job.grading.max_relative_density = require_number(*v, "grading.max_relative_density");
      if (!(job.grading.max_relative_density > 0.0) ||
          !(job.grading.max_relative_density <= 1.0) ||
          !std::isfinite(job.grading.max_relative_density))
        schema_fail(
            "grading \"max_relative_density\" must be finite and in (0, 1] -- it caps "
            "the top of the certifiable density band, under EITHER intent");
    }
    if (const JsonValue* v = find_key(gr, "aesthetic_rho_max"))
      job.grading.aesthetic_rho_max =
          require_number(*v, "grading.aesthetic_rho_max");
    if ((job.grading.aesthetic_rho_min > 0.0) !=
        (job.grading.aesthetic_rho_max > 0.0))
      schema_fail(
          "grading \"aesthetic_rho_min\" and \"aesthetic_rho_max\" must be given "
          "together (omit both for the certifiable band)");
    if (job.grading.aesthetic_rho_min > 0.0 &&
        !(job.grading.aesthetic_rho_max > job.grading.aesthetic_rho_min))
      schema_fail("grading \"aesthetic_rho_max\" must exceed \"aesthetic_rho_min\"");
    if (const JsonValue* e = find_key(gr, "demand_exponent")) {
      job.grading.demand_exponent = require_number(*e, "grading.demand_exponent");
      if (!(job.grading.demand_exponent > 0.0))
        schema_fail("grading \"demand_exponent\" must be > 0");
    }
    // SUB-FLOOR RETENTION (handoff 2026-08-04-subfloor-lattice-unloaded-regions).
    // Absent => false => bit-identical (bar S1).
    if (const JsonValue* r =
            find_key(gr, "retain_subfloor_in_unloaded_regions")) {
      if (r->type != JsonValue::Type::Bool)
        schema_fail(
            "grading \"retain_subfloor_in_unloaded_regions\" must be a boolean");
      job.grading.retain_subfloor_in_unloaded_regions = (r->num != 0.0);
    }
    if (const JsonValue* f = find_key(gr, "subfloor_stress_fraction")) {
      // A threshold stated WITHOUT arming retention is a job that means one thing and
      // says another — refuse it rather than silently ignore the number.
      if (!job.grading.retain_subfloor_in_unloaded_regions)
        schema_fail(
            "grading \"subfloor_stress_fraction\" is only allowed with "
            "\"retain_subfloor_in_unloaded_regions\": true");
      job.grading.subfloor_stress_fraction =
          require_number(*f, "grading.subfloor_stress_fraction");
      if (!(job.grading.subfloor_stress_fraction > 0.0 &&
            job.grading.subfloor_stress_fraction <= 1.0))
        schema_fail(
            "grading \"subfloor_stress_fraction\" must be > 0 and <= 1 (a fraction "
            "of the part's PEAK von Mises, not a percentage)");
    }
    if (const JsonValue* c = find_key(gr, "subfloor_aggregate_cap")) {
      // Same rule as the stress fraction: a cap stated WITHOUT arming retention is
      // a job that means one thing and says another.
      if (!job.grading.retain_subfloor_in_unloaded_regions)
        schema_fail(
            "grading \"subfloor_aggregate_cap\" is only allowed with "
            "\"retain_subfloor_in_unloaded_regions\": true");
      job.grading.subfloor_aggregate_cap =
          require_number(*c, "grading.subfloor_aggregate_cap");
      if (!(job.grading.subfloor_aggregate_cap > 0.0 &&
            job.grading.subfloor_aggregate_cap <= 1.0))
        schema_fail(
            "grading \"subfloor_aggregate_cap\" must be > 0 and <= 1 (a fraction of "
            "the PRINTED set, not a percentage)");
    }
    // ── Stage A/E: the per-region cell derivation REPORT. Additive and decision-
    // free, so unlike the retention keys it carries no companion requirement.
    if (const JsonValue* r = find_key(gr, "report_region_cells")) {
      if (r->type != JsonValue::Type::Bool)
        schema_fail("grading \"report_region_cells\" must be a boolean");
      job.grading.report_region_cells = (r->num != 0.0);
    }
    // ── Stage B: per-region evaluation of the retention predicate. It only means
    // anything with retention armed, and a job that asks for it WITHOUT arming
    // retention means one thing and says another — the same rule the two keys
    // above already apply, for the same reason.
    if (const JsonValue* p = find_key(gr, "subfloor_per_region")) {
      if (p->type != JsonValue::Type::Bool)
        schema_fail("grading \"subfloor_per_region\" must be a boolean");
      if ((p->num != 0.0) && !job.grading.retain_subfloor_in_unloaded_regions)
        schema_fail(
            "grading \"subfloor_per_region\" is only allowed with "
            "\"retain_subfloor_in_unloaded_regions\": true — it changes HOW the "
            "unloaded-region predicate is evaluated, and there is no predicate to "
            "evaluate without retention");
      job.grading.subfloor_per_region = (p->num != 0.0);
    }
  }

  // ── "variant": the finished design to lattice (task
  // 2026-08-02-lattice-a-variant). THE CONTRACT is that a lattice_variant job is
  // the ORIGINAL RUN'S JOB with `mode` changed and `variant` + a lattice/grading
  // block added — the load case is not re-authored, it is re-used. That is what
  // makes bar Z2 ("the load case is the SAME one") a property of the document
  // rather than of a reconstruction: the anchors, the force groups, the
  // clearances, the protections, the resolution and the material are the same
  // bytes that produced the variant. `ladder` keeps its self-weight-mode
  // requirement and is UNUSED here (no ladder runs) — required rather than
  // rejected precisely so the original job can be reused verbatim.
  if (const JsonValue* vv = find_key(root, "variant")) {
    if (job.mode != "lattice_variant")
      schema_fail(
          "\"variant\" is only allowed with \"mode\": \"lattice_variant\" (got "
          "mode \"" +
          job.mode +
          "\"). \"lattice_part\" lattices the IMPORTED PART and selects no "
          "variant, so it takes no \"variant\" block.");
    const JsonValue& v = require_object(*vv, "variant");
    reject_unknown_keys(v,
                        {"design", "index", "volume_fraction", "fingerprint",
                         "achieved_volume_fraction"},
                        "variant");
    job.variant.present = true;
    job.variant.design = require_nonempty_string(
        require_key(v, "design", "variant"), "variant.design");
    const JsonValue* iv = find_key(v, "index");
    const JsonValue* fv = find_key(v, "volume_fraction");
    const JsonValue* pv = find_key(v, "fingerprint");
    const int selectors = (iv != nullptr) + (fv != nullptr) + (pv != nullptr);
    if (selectors != 1)
      schema_fail(
          "a \"variant\" must give EXACTLY ONE of \"index\", "
          "\"volume_fraction\" or \"fingerprint\"");
    if (iv != nullptr) {
      const double d = require_number(*iv, "variant.index");
      if (d < 0.0 || d != std::floor(d))
        schema_fail("\"variant.index\" must be a non-negative integer");
      job.variant.has_index = true;
      job.variant.index = static_cast<int>(d);
    } else if (fv != nullptr) {
      job.variant.volume_fraction =
          require_number(*fv, "variant.volume_fraction");
      if (!(job.variant.volume_fraction > 0.0) ||
          job.variant.volume_fraction > 1.0)
        schema_fail("\"variant.volume_fraction\" must be in (0, 1]");
      job.variant.has_volume_fraction = true;
    } else {
      // The design FINGERPRINT, as a DECIMAL STRING — see JobVariantRef. A u64
      // does not round-trip through a JSON double (the maintainer's 1.10 rung
      // hashes to 2898949975693851963, which a double cannot hold), so the wire
      // form is text and the parse is exact or it fails.
      const std::string s =
          require_nonempty_string(*pv, "variant.fingerprint");
      if (s.find_first_not_of("0123456789") != std::string::npos)
        schema_fail(
            "\"variant.fingerprint\" must be the design fingerprint as a "
            "DECIMAL STRING of digits (got \"" +
            s + "\")");
      try {
        std::size_t used = 0;
        job.variant.fingerprint = std::stoull(s, &used);
        if (used != s.size()) throw std::invalid_argument("trailing");
      } catch (const std::exception&) {
        schema_fail("\"variant.fingerprint\" is not a 64-bit unsigned value (\"" +
                    s + "\")");
      }
      job.variant.has_fingerprint = true;
    }
    // The variant's OWN achieved fraction, carried so the job can be CHECKED
    // against the container rather than trusted. Deliberately un-bounded above:
    // a growth ladder's achieved fraction is part-relative and exceeds 1.
    if (const JsonValue* av = find_key(v, "achieved_volume_fraction")) {
      job.variant.achieved_volume_fraction =
          require_number(*av, "variant.achieved_volume_fraction");
      if (!(job.variant.achieved_volume_fraction > 0.0))
        schema_fail("\"variant.achieved_volume_fraction\" must be > 0");
      job.variant.has_achieved_volume_fraction = true;
    }
  } else if (job.mode == "lattice_variant") {
    schema_fail(
        "\"mode\": \"lattice_variant\" requires a \"variant\" block naming the "
        "finished design to lattice (its run's design.bin + which rung). To "
        "lattice the IMPORTED PART with no optimization, use \"mode\": "
        "\"lattice_part\", which needs no variant.");
  }
  // ★ "lattice_part" — LATTICE THE PART AS IMPORTED, NO OPTIMIZATION (task
  // 2026-08-17-lattice-stage-repair; maintainer: "implement a 'Lattice This'
  // button ... which only lattices the selection and does not optimize").
  //
  // ★ WHY A MODE AND NOT A FLAG. `lattice_variant` is defined by the thing it
  // selects — a finished design in a design.bin, chosen by index, fraction or
  // fingerprint — and it REFUSES without one. There is no design here: the
  // "design" is the part itself, every in-part voxel solid. Spelling that as a
  // variant block with a sentinel would make `variant` mean two different kinds
  // of thing; a mode says which question is being asked.
  //
  // Everything else is shared verbatim: the same load case, the same
  // certification solves, the same grading law, the same mesh emission. Only
  // where the density field comes from differs, which is exactly one branch in
  // `lattice_variant_job`.
  if (job.mode == "lattice_part" && !job.lattice.present)
    schema_fail(
        "\"mode\": \"lattice_part\" requires a \"lattice\" block — it exists to "
        "lattice the imported part, and a job with no lattice work to do is a "
        "mistake rather than a no-op");
  // A lattice_variant job with no lattice work to do is a mistake, not a no-op:
  // refuse it here rather than run three certification solves and write a file
  // identical to one the run already produced.
  if (job.mode == "lattice_variant" && !job.lattice.present)
    schema_fail(
        "\"mode\": \"lattice_variant\" requires a \"lattice\" block — there is "
        "nothing to lattice without one");

  // ── FIT's two cross-field requirements (task 2026-08-05-lattice-cell-fit-mode).
  // Checked here rather than in the grading block because both are about the LATTICE
  // block, which parses after it.
  if (job.grading.present && job.grading.cell_mode == "fit") {
    // (1) FIT DERIVES THE CELL FROM A DECLARED REGION, so there must be one. Without
    // an include region there is no stated requirement to fit — and the design's own
    // measured member width is NOT a substitute: it is what the optimizer produced,
    // not what the user asked to lattice.
    std::size_t includes = 0;
    for (const JobLatticeRegion& r : job.lattice.regions)
      if (r.role == "include") ++includes;
    if (includes == 0)
      schema_fail(
          "grading \"cell_mode\": \"fit\" needs at least one lattice region with "
          "\"role\": \"include\" — fit derives the cell from what each declared "
          "region has to fit into, and a job that declares none states no "
          "requirement to fit. Use \"auto\" or \"fixed\" for a whole-part lattice.");
    // (see also the depth tie below — it applies to every mode, not just fit)
    // (2) Two mechanisms for the same voxel, with two receipts. See grade_lattice.
    if (job.grading.retain_subfloor_in_unloaded_regions)
      schema_fail(
          "grading \"cell_mode\": \"fit\" and "
          "\"retain_subfloor_in_unloaded_regions\" are mutually exclusive — fit "
          "already derives a cell per region and reports the out-of-regime material "
          "it emits");
  }

  // ★ E2.1: every name in lattice.scenarios is one of the job's load scenarios.
  // A name that matches none would grade and certify the lattice on fewer
  // scenarios than the user switched on, silently.
  for (const std::string& name : job.lattice.scenarios) {
    bool found = false;
    for (const JobScenario& sc : job.loads.scenarios)
      if (sc.name == name) found = true;
    if (!found)
      schema_fail(
          job.loads.scenarios.empty()
              ? "\"lattice.scenarios\" names \"" + name +
                    "\", but this job has no load scenarios (\"loads.scenarios\"): "
                    "it has one load case, which the lattice always uses. Leave "
                    "\"lattice.scenarios\" out."
              : "\"lattice.scenarios\" names \"" + name +
                    "\", which is not one of this job's load scenarios. A name must "
                    "match a \"loads.scenarios\" entry exactly.");
  }

  // ★★ THE DEPTH TIE (task 2026-08-12 §0a, bar R2). A face marked protect AND
  // "lattice here" is ONE slab: the depth the user drags is how deep TO may not
  // cut AND how deep the lattice is allowed. When a face-kind lattice region
  // NAMES the protected face it came from, the two must be the SAME NUMBER.
  // They must not differ silently, so a job stating two is refused with both
  // figures rather than run into the failure it encodes — TO removing everything
  // past the shallower one, and the lattice pass then finding material only in
  // the frozen skin (79% of everything latticed, on the maintainer's own run).
  //
  // Checked only when the region carries `face_id`; the app always emits it. A
  // hand-authored job with no id keeps the pre-task freedom, unchecked.
  //
  // ★ E2.5: TWO REGIONS ON ONE FACE each keep their own depth, so it is the DEEPEST
  // region naming a protected face that must equal its protection; a shallower one lies
  // inside that slab. With one region per face this is the same check as before.
  for (const JobLatticeRegion& r : job.lattice.regions) {
    if (r.kind != "face" || r.face_id < 0) continue;
    bool deeper_on_face = false;
    for (const JobLatticeRegion& q : job.lattice.regions)
      if (&q != &r && q.kind == "face" && q.face_id == r.face_id && q.depth_mm > r.depth_mm)
        deeper_on_face = true;
    if (deeper_on_face) continue;
    for (std::size_t i = 0; i < job.loads.face_protection_face_ids.size(); ++i) {
      if (job.loads.face_protection_face_ids[i] != r.face_id) continue;
      double prot = job.loads.face_protection_depth_mm;   // <= 0 => core default
      if (i < job.loads.face_protection_depths_mm.size() &&
          job.loads.face_protection_depths_mm[i] > 0.0)
        prot = job.loads.face_protection_depths_mm[i];
      if (!(prot > 0.0)) prot = kFaceProtectionDepthDefaultMm;
      if (std::abs(prot - r.depth_mm) > 1e-9)
        schema_fail(
            "face " + std::to_string(r.face_id) + " is BOTH protected and a "
            "lattice region, at two different depths: the protection is " +
            std::to_string(prot) + " mm and the lattice region is " +
            std::to_string(r.depth_mm) +
            " mm. They are one slab — the depth the face is held to IS the depth "
            "the lattice is allowed. A protection shallower than its region "
            "leaves the rest of that region as void the optimizer removed, and a "
            "lattice cannot conjure material there.");
    }
  }
  // ★ E4 (k): THE SAME TIE, KEYED BY REGION (ruling 2026-11-07 19:55). A cut piece is a
  // face region, protected by {"region_id"} and latticed by a "region" lattice region:
  // the same one slab as a face's, with the same deepest-region rule. Ids tie within
  // their kind only -- a face protection and a region lattice region are two selections.
  // The refusal names the piece in his words (its name), never its number.
  for (const JobLatticeRegion& r : job.lattice.regions) {
    if (r.kind != "region" || r.region_id < 0) continue;
    bool deeper_on_region = false;
    for (const JobLatticeRegion& q : job.lattice.regions)
      if (&q != &r && q.kind == "region" && q.region_id == r.region_id &&
          q.depth_mm > r.depth_mm)
        deeper_on_region = true;
    if (deeper_on_region) continue;
    for (std::size_t i = 0; i < job.loads.face_protection_region_ids.size(); ++i) {
      if (job.loads.face_protection_region_ids[i] != r.region_id) continue;
      double prot = job.loads.face_protection_depth_mm;   // <= 0 => core default
      if (i < job.loads.face_protection_region_depths_mm.size() &&
          job.loads.face_protection_region_depths_mm[i] > 0.0)
        prot = job.loads.face_protection_region_depths_mm[i];
      if (!(prot > 0.0)) prot = kFaceProtectionDepthDefaultMm;
      if (std::abs(prot - r.depth_mm) <= 1e-9) continue;
      std::string piece = "A cut piece";
      for (const FaceRegionSpec& s : job.loads.face_regions)
        if (s.id == r.region_id && !s.name.empty()) piece = "“" + s.name + "”";
      schema_fail(
          piece + " is BOTH protected and latticed, at two different depths: the "
          "protection is " + std::to_string(prot) + " mm and the lattice region is " +
          std::to_string(r.depth_mm) +
          " mm. They are one slab — the depth the piece is held to IS the depth the "
          "lattice is allowed. A protection shallower than its region leaves the rest "
          "of that region as void the optimizer removed, and a lattice cannot conjure "
          "material there.");
    }
  }

  // ── ★ ONE RESOLVED TOPOLOGY, WRITTEN BACK INTO BOTH BLOCKS ─────────────
  // The decision is `resolve_lattice_topology` (lattice.cpp), where a test can reach
  // it; this is the refusal and the write-back. Both fields carry the resolved value
  // afterwards, so sizing (`grading.topology`) and generation (`lattice.topology`)
  // cannot read different types however a caller reaches them.
  {
    const LatticeTopologyChoice tc = resolve_lattice_topology(
        job.lattice.topology, lattice_topology_stated, job.grading.topology,
        grading_topology_stated);
    if (tc.conflict)
      schema_fail(
          "\"lattice.topology\" is \"" + tc.lattice_id + "\" and "
          "\"grading.topology\" is \"" + tc.grading_id +
          "\". They describe ONE lattice -- the geometry the generator builds is the "
          "geometry the grading law sizes -- so they must name the same type. State "
          "one of them, or state both the same.");
    job.lattice.topology = tc.id;
    job.grading.topology = tc.id;
  }

  // ── ★ WHAT THE RESOLVED TYPE NOW DECIDES (lattice types round 1) ──────────
  // Two checks read the type, so they run once it is known. Both are no-ops for octet.
  {
    const LatticeTopology topo = lattice_topology_from_id(job.lattice.topology);
    // (1) A stated region density is checked against octet's band where the region is
    // parsed (the type is not known yet there). Octet's band contains every live
    // type's, so that check never refuses a density this one admits; this one applies
    // THE TYPE's band, so a density only octet has a tensor for is refused by name.
    if (topo != LatticeTopology::Octet)
      for (std::size_t i = 0; i < job.lattice.regions.size(); ++i) {
        const double rho = job.lattice.regions[i].relative_density;
        if (!(rho > 0.0)) continue;
        const double lo = lattice_rho_min(topo), hi = lattice_rho_max(topo);
        if (!(rho >= lo && rho <= hi))
          schema_fail(
              "lattice region " + std::to_string(i + 1) + " states \"relative_density\" " +
              fmt_g(rho) + ", outside " + job.lattice.topology + "'s certifiable band [" +
              fmt_g(lo) + ", " + fmt_g(hi) + "]. Outside it the type's homogenized "
              "tensor has no measurement behind it, so the density cannot be certified.");
      }
    // (1b) ★ E3: a region's own band, against THE TYPE's certifiable band, for every
    // type (octet included: unlike relative_density nothing checked it at the parse).
    {
      std::vector<const JobLatticeRegion*> all;
      for (const JobLatticeRegion& r : job.lattice.regions) all.push_back(&r);
      for (const JobLatticeRegion& r : job.lattice.whole_part_includes) all.push_back(&r);
      for (std::size_t i = 0; i < all.size(); ++i) {
        const JobLatticeRegion& r = *all[i];
        if (!(r.rho_max > 0.0)) continue;
        const double lo = lattice_rho_min(topo), hi = lattice_rho_max(topo);
        if (!(r.rho_min >= lo && r.rho_max <= hi))
          schema_fail(
              (r.label.empty() ? "lattice region " + std::to_string(i + 1)
                               : "lattice region \"" + r.label + "\"") +
              ": its band [" + fmt_g(r.rho_min) + ", " + fmt_g(r.rho_max) + "] leaves " +
              job.lattice.topology + "'s certifiable band [" + fmt_g(lo) + ", " + fmt_g(hi) +
              "]. Outside it the type's homogenized tensor has no measurement behind it.");
      }
    }
    // (1b2) ★ E2.4: a region's own finish rides on the part's open or covered finish;
    // the freeform skin finishes are part-wide.
    for (const auto* list : {&job.lattice.regions, &job.lattice.whole_part_includes})
     for (const JobLatticeRegion& r : *list)
      if (!r.outer_finish.empty() && job.lattice.outer_finish != "shell" &&
          job.lattice.outer_finish != "none")
        schema_fail((r.label.empty() ? std::string("a lattice region") : "lattice region \"" + r.label + "\"") +
                    ": its own \"outer_finish\" needs the part's lattice.outer_finish \"shell\" "
                    "or \"none\" (got \"" + job.lattice.outer_finish + "\"); the freeform "
                    "skin finishes are part-wide");
    // (1c) ★ E3: a region's own cell window. It holds the region to the part's swept
    // ladder (cell_plan.hpp), so it needs the swept plan, and it must hold at least one
    // of the ladder's cells: base cell_min_mm x 2^L (the base is the part's; a region
    // cannot go finer than it).
    {
      std::vector<const JobLatticeRegion*> all;
      for (const JobLatticeRegion& r : job.lattice.regions) all.push_back(&r);
      for (const JobLatticeRegion& r : job.lattice.whole_part_includes) all.push_back(&r);
      for (std::size_t i = 0; i < all.size(); ++i) {
        const JobLatticeRegion& r = *all[i];
        if (!(r.cell_min_mm > 0.0) && !(r.cell_max_mm > 0.0)) continue;
        const std::string named = r.label.empty() ? "lattice region " + std::to_string(i + 1)
                                                  : "lattice region \"" + r.label + "\"";
        if (!job.grading.present || job.grading.cell_mode != "swept")
          schema_fail(named + ": its own cell window (cell_min_mm, cell_max_mm) needs the "
                      "swept cell plan (grading \"cell_mode\": \"swept\"), where cells of "
                      "more than one size can meet");
        const double S0 = job.grading.cell_min_mm;
        const double lo = r.cell_min_mm > 0.0 ? r.cell_min_mm : S0;
        const double hi = r.cell_max_mm > 0.0 ? r.cell_max_mm : job.grading.cell_max_mm;
        bool holds = false;
        std::string ladder;
        for (int L = 0; L < 12 && S0 * std::ldexp(1.0, L) <= std::max(hi, job.grading.cell_max_mm) * (1.0 + 1e-9); ++L) {
          const double S = S0 * std::ldexp(1.0, L);
          ladder += std::string(L ? ", " : "") + fmt_g(S);
          if (S >= lo * (1.0 - 1e-9) && S <= hi * (1.0 + 1e-9)) holds = true;
        }
        if (!holds)
          schema_fail(named + ": its cell window [" + fmt_g(lo) + ", " + fmt_g(hi) +
                      "] mm holds none of the part's ladder cells (" + ladder +
                      " mm: grading cell_min_mm doubled). Widen it to hold one.");
      }
    }
    // (2) ORGANIC traces its own curves -- it builds no cell of any type -- and its
    // strut law, calibration and beam certificate are octet's. A job naming another
    // type with it is asking for a lattice organic does not make.
    if (topo != LatticeTopology::Octet && job.grading.present &&
        job.grading.algorithm == "organic")
      schema_fail(
          "grading \"algorithm\": \"organic\" traces its own strut curves and builds "
          "no cell type, so it runs only with \"topology\": \"octet\" (this job says \"" +
          job.lattice.topology + "\"). Use \"doubled\" or \"stepped\" to build " +
          job.lattice.topology + ".");
    // (2b) R8: Diagrid anchors where struts meet the surface; a sheet meets it along curves,
    // so there is nothing to anchor. Refused whether stated or the default.
    // ★ Skin per zone: the same two rules, by the zone's name. A sheet has no struts to
    // anchor (R8), and organic replaces the cell passes the zone's skin rides.
    for (const auto* list : {&job.lattice.regions, &job.lattice.whole_part_includes})
      for (std::size_t i = 0; i < list->size(); ++i) {
        const JobLatticeRegion& r = (*list)[i];
        if (r.skin != "diagrid") continue;
        const std::string zone = r.label.empty() ? "lattice region " + std::to_string(i + 1)
                                                 : "lattice region \"" + r.label + "\"";
        if (lattice_topology_is_sheet(topo))
          schema_fail(zone + " asks for Skin (\"diagrid\"), which anchors where struts meet "
                      "the surface, and " + job.lattice.topology + " is a sheet with no struts "
                      "(R8). Give this zone no skin (\"none\").");
        if (job.grading.present && job.grading.algorithm == "organic")
          schema_fail(zone + " asks for Skin (\"diagrid\"), and grading \"algorithm\": "
                      "\"organic\" traces its own curves and lays no cell skin for a zone to "
                      "take. Use \"doubled\" or \"stepped\", or give this zone no skin.");
      }
    if (lattice_topology_is_sheet(topo) && job.lattice.present && job.lattice.skin == "diagrid")
      schema_fail(
          "lattice \"skin\": \"diagrid\" anchors where struts meet the surface, and " +
          job.lattice.topology + " is a sheet with no struts (R8). State \"skin\": \"rim\" "
          "or \"none\".");
    // (3) R4: cells of two sizes are offered for a type only where core has PROVED its
    // struts join across the step (lattice_types.hpp). Octet and every type that
    // passed keep today's behaviour exactly.
    if (job.grading.present) {
      // Swept AND Fit both lay the dyadic ladder (cell_plan.cpp: both set max_level from
      // it, and run_job builds a level per rung whenever max_level > 0).
      const bool doubled_steps =
          (job.grading.algorithm.empty() || job.grading.algorithm == "doubled") &&
          (job.grading.cell_mode == "swept" || job.grading.cell_mode == "fit" ||
           !job.lattice.stepped_cells.empty());
      if (doubled_steps) {
        const LatticeOption ok = lattice_type_doubled(topo);
        if (!ok.allowed) schema_fail(ok.reason);
      }
      if (job.grading.algorithm == "stepped") {
        const LatticeOption ok = lattice_type_stepped(topo);
        if (!ok.allowed) schema_fail(ok.reason);
      }
      // ★ Finding 6: BCC and SC are Structural only.
      if (job.grading.intent == "aesthetic") {
        const LatticeOption ok = lattice_type_aesthetic(topo);
        if (!ok.allowed) schema_fail(ok.reason);
      }
    }
  }

  // ── THE FLEXIBLE STAGE (task 2026-09-28-flexible-squish-maths) ── its own module
  // parses its own block (topopt/flexible/job_block.hpp). It is a different lattice
  // stage, so it cannot share a job with the lattice or grading blocks.
  if (find_key(root, "flexible") != nullptr) {
    if (job.lattice.present || job.grading.present)
      schema_fail("a job may carry \"flexible\" or \"lattice\"/\"grading\", not both: "
                  "Flexible is its own lattice stage with its own recipe");
    try {
      job.flexible = parse_flexible_block(json_text);
    } catch (const flexible::FlexibleError& e) {
      schema_fail(std::string("flexible: ") + e.what());
    }
  }

  // THE CARVE'S BLOCKS (stage 7 step 9; B2): carve, input and finish, with the resolution and the design box read.
  parse_carve_keys(root, job);

  // CORE LIST item 50 — "Redesign to strengthen" rebuilds the part inside its design
  // box, so it needs both: the growth side of the checkbox and a box to build in.
  // LOAD SCENARIOS: what they do not combine with yet. With "Redesign to strengthen"
  // they do (the reviewer's ruling of 2026-10-26 12:46).
  if (!job.loads.scenarios.empty() && job.loads.anchor_model == "bearing")
    schema_fail("Load scenarios can't be combined with bolt bearings yet");
  if (job.loads.redesign == "strengthen") {
    if (job.loads.minimize_plastic)
      schema_fail("\"loads.redesign\": \"strengthen\" needs "
                  "\"loads.minimize_plastic\": false (it is the strengthen side)");
    if (!job.has_design_box)
      schema_fail("\"loads.redesign\": \"strengthen\" needs a \"design_box\": it "
                  "rebuilds the part inside the box");
  }
  if (job.loads.generative && job.loads.redesign != "strengthen")
    schema_fail("\"loads.generative\": true needs \"loads.redesign\": \"strengthen\" "
                "(the Generative search runs in Redesign to strengthen)");
  // The neck floor's wall line (JobOutput::neck_floor_mm): the outer line, else the inner.
  job.output.neck_floor_mm = job.loads.wall_line_width_outer_mm > 0.0 ? job.loads.wall_line_width_outer_mm
                             : job.loads.wall_line_width_mm > 0.0     ? job.loads.wall_line_width_mm
                                                                      : 0.45;
  return job;
}

JobDescription load_job_file(const std::string& path, double safety_margin_floor) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw JobError("cannot open job file: " + path);
  std::ostringstream ss;
  ss << in.rdbuf();
  return parse_job(ss.str(), safety_margin_floor);
}

}  // namespace topopt
