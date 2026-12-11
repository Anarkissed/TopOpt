// M5.2 job report: data model -> single JSON document + schema validation
// (topopt/report.hpp). Pure C++/std (no OCCT, no Eigen), so it builds in every
// configuration and its test runs in the dependency-light CI path too.
//
// Like materials.cpp and settings.cpp (ARCHITECTURE §4: no JSON library), this
// TU carries a module-local minimal JSON parser for the schema validator plus a
// small hand-rolled serializer for the emitter. The validator is the concrete
// definition of the report schema.

#include "topopt/report.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace topopt {
static std::string scenarios_json(const std::vector<ScenarioReport>& ss);  // LOAD SCENARIOS
namespace {

// --- Serialization --------------------------------------------------------

// A finite double as a JSON number; a non-finite value (e.g. an unbounded
// margin term when a stress is 0) as JSON null.
std::string num_json(double v) {
  if (!std::isfinite(v)) return "null";
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.10g", v);
  return std::string(buf);
}

// A JSON string literal with the mandatory escapes (RFC 8259): the quote,
// the backslash, and all control characters (< 0x20).
std::string str_json(const std::string& s) {
  std::string out = "\"";
  for (char ch : s) {
    unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(ch);
        }
    }
  }
  out.push_back('"');
  return out;
}

// E1 — report.json "finish" (the BuildGroup contract of 2026-11-03), one line.
std::string finish_json(const FinishBlock& f) {
  auto place = [](const FinishPlace& p, bool left) {
    std::string o = "{\"centre_mm\": [" + num_json(p.centre_mm.x) + ", " + num_json(p.centre_mm.y) +
                    ", " + num_json(p.centre_mm.z) + "], ";
    if (left) return o + "\"thickness_mm\": " + num_json(p.before_mm) + ", \"reason\": " +
                     str_json(p.reason) + "}";
    return o + "\"before_mm\": " + num_json(p.before_mm) + ", \"after_mm\": " +
           num_json(p.after_mm) + "}";
  };
  std::string o = "{\"min_thickness_mm\": " + num_json(f.min_thickness_mm) +
                  ", \"min_thickness_source\": " + str_json(f.min_thickness_source) +
                  ", \"thin_spots_fixed\": [";
  for (std::size_t q = 0; q < f.fixed.size(); ++q) o += (q ? ", " : "") + place(f.fixed[q], false);
  o += "], \"thin_spots_left\": [";
  for (std::size_t q = 0; q < f.left.size(); ++q) o += (q ? ", " : "") + place(f.left[q], true);
  o += "], \"surface_finish\": {\"applied\": " + std::string(f.surface_applied ? "true" : "false") +
       ", \"stair_step_removed_pct\": " + num_json(f.stair_step_removed_pct) +
       ", \"style\": " + str_json(f.slim ? "slim" : "safe") + "}";
  o += ", \"finish_fallback\": " + std::string(f.finish_fallback ? "true" : "false");
  if (f.finish_fallback) o += ", \"finish_fallback_reason\": " + str_json(f.finish_fallback_reason);
  if (f.recheck_ran)
    o += ", \"recheck\": {\"margin\": " + num_json(f.margin) + ", \"margin_before\": " +
         num_json(f.margin_before) + ", \"keep_clear_voxels\": " +
         std::to_string(f.keep_clear_voxels) + ", \"pieces\": " + std::to_string(f.pieces) +
         ", \"loose_pieces\": " + std::to_string(f.loose_pieces) + ", \"thin_joints\": " +
         std::to_string(f.thin_joints) + ", \"thin_spots_left\": " +
         std::to_string(f.left.size()) + ", \"mass_grams\": " + num_json(f.mass_grams) +
         ", \"mass_before_grams\": " + num_json(f.mass_before_grams) + "}";
  o += ", \"verdict_changed\": " + std::string(f.verdict_changed ? "true" : "false") +
       ", \"verdict_reason\": " + str_json(f.verdict_reason) + "}";
  // No "seconds": report.json is byte-identical on a rerun; the finishing time is in
  // the [finish] log line.
  return o;
}

void emit_settings(std::string& out, const SlicerSettings& s,
                   const std::string& indent) {
  const std::string in2 = indent + "  ";
  out += "{\n";
  out += in2 + "\"family\": " + str_json(s.family) + ",\n";
  out += in2 + "\"walls\": " + std::to_string(s.walls) + ",\n";
  out += in2 + "\"top_layers\": " + std::to_string(s.top_layers) + ",\n";
  out += in2 + "\"bottom_layers\": " + std::to_string(s.bottom_layers) + ",\n";
  out += in2 + "\"infill_percent\": " + std::to_string(s.infill_percent) + ",\n";
  out += in2 + "\"infill_pattern\": " + str_json(s.infill_pattern) + ",\n";
  out += in2 + "\"print_mode\": " + str_json(s.print_mode) + ",\n";
  out += in2 + "\"warning\": " + str_json(s.warning) + "\n";
  out += indent + "}";
}

void emit_variant(std::string& out, const VariantReport& v,
                  const std::string& indent) {
  const std::string in2 = indent + "  ";
  out += "{\n";
  // (1) optimizer-achieved fraction, (2) printed/count basis (handoff 104).
  out += in2 + "\"volume_fraction\": " + num_json(v.volume_fraction) + ",\n";
  out += in2 + "\"printed_fraction\": " + num_json(v.printed_fraction) + ",\n";
  // CORE LIST item 40 — the rung's ASK beside what it achieved, on a run where
  // some rung's target clamped to the density floor (report.hpp). Every other
  // document keeps its exact bytes.
  if (v.request_reported) {
    out += in2 + "\"requested_volume_fraction\": " +
           num_json(v.requested_volume_fraction) + ",\n";
    out += in2 + "\"target_saturated\": " +
           std::string(v.target_saturated ? "true" : "false") + ",\n";
  }
  // "Volume saved" is the material removed vs the original solid part, on the
  // PRINTED/count basis (handoff 094/104): savings% and mass then share one voxel
  // count and can never disagree.
  out += in2 + "\"volume_saved_fraction\": " +
         num_json(1.0 - v.printed_fraction) + ",\n";
  out += in2 + "\"max_stress_mpa\": " + num_json(v.max_stress_mpa) + ",\n";
  out += in2 + "\"max_interlayer_tension_mpa\": " +
         num_json(v.max_interlayer_tension_mpa) + ",\n";
  out += in2 + "\"margin\": {\n";
  out += in2 + "  \"in_plane\": " + num_json(v.margin.in_plane) + ",\n";
  out += in2 + "  \"interlayer\": " + num_json(v.margin.interlayer) + ",\n";
  out += in2 + "  \"worst_case\": " + num_json(v.margin.worst_case) + "\n";
  out += in2 + "},\n";
  out += in2 + "\"orientation\": {\n";
  out += in2 + "  \"x\": " + num_json(v.orientation.x) + ",\n";
  out += in2 + "  \"y\": " + num_json(v.orientation.y) + ",\n";
  out += in2 + "  \"z\": " + num_json(v.orientation.z) + "\n";
  out += in2 + "},\n";
  // ── THE FRAME OF `orientation`, when there is more than one frame ───────────
  // (handoff 2026-08-01-bake-build-orientation.) Emitted ONLY on a baked run, so
  // every existing document keeps its exact bytes and every existing reader is
  // unaffected. On a baked run `orientation` is the build direction IN THE
  // EXPORTED FILE — (0,0,1) by construction — and this block carries the same
  // direction in the input model's own coordinates plus a sentence saying which
  // is which, because a vector without a frame is the failure this feature
  // exists to close.
  if (v.export_baked) {
    out += in2 + "\"orientation_frame\": \"export\",\n";
    out += in2 + "\"orientation_model\": {\n";
    out += in2 + "  \"x\": " + num_json(v.orientation_model.x) + ",\n";
    out += in2 + "  \"y\": " + num_json(v.orientation_model.y) + ",\n";
    out += in2 + "  \"z\": " + num_json(v.orientation_model.z) + "\n";
    out += in2 + "},\n";
    out += in2 +
           "\"export_baked_note\": \"the exported mesh was ROTATED so the "
           "certified build direction is +Z in the file; `orientation` is that "
           "direction in the FILE, `orientation_model` is the same direction in "
           "the input model's coordinates. Every other number on this line "
           "(stresses, both margins, min-feature) is a rigid-motion invariant "
           "and reads the same in either frame.\",\n";
  }
  out += in2 + "\"settings\": ";
  emit_settings(out, v.settings, in2);
  out += ",\n";
  // M5.2b — min-feature print warning (report-only).
  out += in2 + "\"min_feature_violations\": " +
         std::to_string(v.min_feature_violations) + ",\n";
  out += in2 + "\"min_feature_warning\": " +
         str_json(v.min_feature_warning) + ",\n";
  // Acceptance-gate verdict + the numbers behind it (a rejected rung's own
  // margin-vs-required, so a rejection is reported not omitted).
  out += in2 + "\"accepted\": " + (v.accepted ? "true" : "false") + ",\n";
  out += in2 + "\"margin_required\": " + num_json(v.margin_required) + ",\n";
  out += in2 + "\"margin_effective\": " + num_json(v.margin_effective) + ",\n";
  // Handoff 131 — why a rung was rejected when the margin gate is not the reason.
  // "" on accepted rungs and on ordinary too-weak rejections; non-empty means the
  // rung never reached the gate (see report.hpp: the analysis fields on such a line
  // are "not measured" placeholders).
  out += in2 + "\"rejection_reason\": " + str_json(v.rejection_reason);
  // TO stage 5, section 7 (the failure notice): a refused version's reason as the
  // one block the app shows (failure_notice.hpp). Never on an accepted version, so
  // a run with no refused version writes the same bytes as before.
  if (!v.accepted && !v.rejection_reason.empty())
    out += ",\n" + in2 + "\"failure\": " +
           failure_json_for_rejection(v.rejection_reason, v.failure_place);
  // Edge / corner-only joints (report.hpp fragile_joints), only when there are
  // any (absent = none): {"count": N, "message": "...", "positions_mm":
  // [[x, y, z], ...]} — at most kFragileJointPositionsMax positions.
  if (v.fragile_joints > 0) {
    out += ",\n" + in2 + "\"fragile_joints\": {\"count\": " +
           std::to_string(v.fragile_joints) + ", \"message\": " +
           str_json(std::to_string(v.fragile_joints) +
                    (v.fragile_joints == 1 ? " place where" : " places where") +
                    " the part holds together only along an edge or at a corner: "
                    "fragile when printed") +
           ", \"positions_mm\": [";
    for (std::size_t q = 0; q < v.fragile_joint_positions_mm.size(); ++q) {
      const Vec3& p = v.fragile_joint_positions_mm[q];
      out += std::string(q ? ", " : "") + "[" + num_json(p.x) + ", " + num_json(p.y) +
             ", " + num_json(p.z) + "]";
    }
    out += "]}";
  }
  // Stage 4 "pocket": a solid part's sealed pockets, only when there are any.
  if (v.sealed_pockets > 0)
    out += ",\n" + in2 + "\"sealed_pockets\": {\"count\": " +
           std::to_string(v.sealed_pockets) + ", \"volume_mm3\": " +
           num_json(v.sealed_pockets_volume_mm3) + ", \"largest_mm3\": " +
           num_json(v.sealed_pockets_largest_mm3) + "}";
  // Stage 4 "member": the thinnest member, only when it is under 8 voxels through.
  if (v.thin_member_reported)
    out += ",\n" + in2 + "\"thin_member\": {\"thinnest_mm\": " +
           num_json(v.thin_member_mm) + ", \"voxels_through\": " +
           num_json(v.thin_member_voxels_through) + ", \"resolved\": false, " +
           "\"resolution_needed\": " + std::to_string(v.thin_member_resolution_needed) + "}";
  if (v.finish.ran) out += ",\n" + in2 + "\"finish\": " + finish_json(v.finish);
  // CORE LIST items 41 + 47 — the rung's bodies (report.hpp), only when there is
  // more than one body, a speck or a lost anchor to report.
  if (v.bodies_reported) {
    auto ids = [](const std::vector<int>& xs) {
      std::string s = "[";
      for (std::size_t i = 0; i < xs.size(); ++i)
        s += (i ? ", " : "") + std::to_string(xs[i]);
      return s + "]";
    };
    out += ",\n" + in2 + "\"bodies\": {\"exported\": " +
           std::to_string(v.bodies_exported) +
           ", \"specks_dropped\": " + std::to_string(v.specks_dropped) +
           ", \"speck_voxels\": " + std::to_string(v.speck_voxels) +
           ", \"speck_volume_mm3\": " + num_json(v.speck_volume_mm3) +
           ", \"anchored_pieces_lost\": " + std::to_string(v.anchored_pieces_lost) +
           ", \"lost_anchor_voxels\": " + std::to_string(v.lost_anchor_voxels) +
           ", \"lost_anchor_face_ids\": " + ids(v.lost_anchor_face_ids) +
           ", \"lost_anchor_region_ids\": " + ids(v.lost_anchor_region_ids) +
           ", \"bridges\": " + std::to_string(v.bridges) +
           ", \"bridge_voxels\": " + std::to_string(v.bridge_voxels);
    if (!v.bridge_holds.empty()) {
      out += ", \"bridge_holds\": [";
      for (std::size_t i = 0; i < v.bridge_holds.size(); ++i) {
        const BridgeHoldReport& h = v.bridge_holds[i];
        out += std::string(i ? ", " : "") + "{\"size_mm\": " + num_json(h.size_mm) +
               ", \"hold_margin\": " + num_json(h.hold_margin) +
               ", \"thickenings\": " + std::to_string(h.thickenings) +
               ", \"held\": " + (h.held ? "true" : "false") + "}";
      }
      out += "]";
    }
    // Release 29 (C, D): written only when something was dropped / joined by a kept part.
    auto v3j = [](const Vec3& p) {
      return "[" + num_json(p.x) + ", " + num_json(p.y) + ", " + num_json(p.z) + "]";
    };
    auto pieces = [&](const std::vector<DroppedPiece>& ps) {
      std::string o = "[";
      for (std::size_t i = 0; i < ps.size(); ++i) {
        const DroppedPiece& d = ps[i];
        o += std::string(i ? ", " : "") + "{\"center_mm\": " + v3j(d.center_mm) +
             ", \"box_min_mm\": " + v3j(d.box_min_mm) + ", \"box_max_mm\": " +
             v3j(d.box_max_mm) + ", \"grams\": " + num_json(d.grams) +
             ", \"share\": " + num_json(d.share) + ", \"touches_kept_part\": " +
             (d.touches_kept_part ? "true" : "false") + "}";
      }
      return o + "]";
    };
    if (!v.dropped_pieces.empty()) out += ", \"dropped_pieces\": " + pieces(v.dropped_pieces);
    if (v.dropped_more_count > 0)
      out += ", \"dropped_pieces_more\": {\"count\": " + std::to_string(v.dropped_more_count) +
             ", \"grams\": " + num_json(v.dropped_more_grams) +
             ", \"share\": " + num_json(v.dropped_more_share) + "}";
    if (!v.joined_by_kept_part.empty())
      out += ", \"joined_by_kept_part\": " + pieces(v.joined_by_kept_part);
    out += "}";
  }
  if (!v.scenarios.empty())  // LOAD SCENARIOS: every scenario's certification
    out += ",\n" + in2 + "\"scenarios\": " + scenarios_json(v.scenarios);
  if (v.contact_rounds > 0)  // REAL BOLTS: the bearing anchors' contact loop
    out += ",\n" + in2 + "\"bearing\": {\"contact_rounds\": " +
           std::to_string(v.contact_rounds) +
           ", \"settled\": " + (v.contact_settled ? "true" : "false") +
           ", \"engaged\": " + std::to_string(v.contact_engaged) +
           ", \"released\": " + std::to_string(v.contact_released) +
           ", \"load_share\": " + num_json(v.contact_load_share) +
           ", \"sliding_share\": " + num_json(v.contact_tangent_share) +
           ", \"held_by_sliding\": " + (v.contact_held_by_sliding ? "true" : "false") +
           ", \"kept_last\": " + (v.contact_kept_last ? "true" : "false") + "}";
  // WHERE THIS VARIANT'S PLASTIC IS (task 2026-08-03-growth-ladder) — the HEADLINE
  // of a growth run, and the licence for the [0,1] fraction bounds to be read on
  // the growth scale (validate_variant_object below). Emitted ONLY when the run
  // actually measured it, i.e. only on a growth ladder, so every reduction
  // document keeps its exact bytes and every existing reader is unaffected.
  if (v.added_material.evaluated) {
    const AddedMaterialReport& a = v.added_material;
    out += ",\n" + in2 + "\"added_material\": {\n";
    out += in2 + "  \"printed_voxels\": " + std::to_string(a.printed_voxels) + ",\n";
    out += in2 + "  \"inside_part\": " + std::to_string(a.inside_part) + ",\n";
    out += in2 + "  \"outside_part\": " + std::to_string(a.outside_part) + ",\n";
    out += in2 + "  \"part_solid_voxels\": " +
           std::to_string(a.part_solid_voxels) + ",\n";
    out += in2 + "  \"outside_fraction\": " + num_json(a.outside_fraction) + ",\n";
    out += in2 + "  \"outside_volume_mm3\": " +
           num_json(a.outside_volume_mm3) + ",\n";
    out += in2 + "  \"net_added_volume_mm3\": " +
           num_json(a.net_added_volume_mm3) + ",\n";
    out += in2 + "  \"outside_mass_grams\": " +
           num_json(a.outside_mass_grams) + ",\n";
    out += in2 + "  \"net_added_mass_grams\": " +
           num_json(a.net_added_mass_grams) + ",\n";
    out += in2 + "  \"growth_target_saturated\": " +
           std::string(v.growth_target_saturated ? "true" : "false") + "\n";
    out += in2 + "}";
  }
  // WHY the verdict is what it is (handoff 2026-08-02-gate-diagnosis-
  // recommendations). Emitted ONLY when a diagnosis was actually run, so every
  // pre-diagnosis document keeps its exact bytes and every existing reader is
  // unaffected. It EXPLAINS the fields above and never contradicts them: the
  // verdict, margin_required and margin_effective on this line are the gate's,
  // and the diagnosis was written from them.
  if (v.diagnosis.evaluated) {
    out += ",\n" + in2 + "\"diagnosis\": ";
    emit_gate_diagnosis(out, v.diagnosis, in2);
    out += "\n";
  } else {
    out += "\n";
  }
  out += indent + "}";
}

// --- Minimal JSON parser (for the schema validator) -----------------------

struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type = Type::Null;
  bool boolean = false;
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
    throw ReportError("job report JSON: " + msg);
  }

  void skip_ws() {
    while (pos_ < s_.size()) {
      char c = s_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        ++pos_;
      else
        break;
    }
  }

  char peek() {
    if (pos_ >= s_.size()) fail("unexpected end of input");
    return s_[pos_];
  }

  JsonValue parse_value() {
    skip_ws();
    char c = peek();
    switch (c) {
      case '{': return parse_object();
      case '[': return parse_array();
      case '"': {
        JsonValue v;
        v.type = JsonValue::Type::String;
        v.str = parse_string();
        return v;
      }
      case 't':
      case 'f': return parse_bool();
      case 'n': return parse_null();
      default:
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        fail("unexpected character");
    }
  }

  JsonValue parse_object() {
    JsonValue v;
    v.type = JsonValue::Type::Object;
    ++pos_;  // consume '{'
    skip_ws();
    if (pos_ < s_.size() && s_[pos_] == '}') {
      ++pos_;
      return v;
    }
    while (true) {
      skip_ws();
      if (peek() != '"') fail("expected string key");
      std::string key = parse_string();
      skip_ws();
      if (peek() != ':') fail("expected ':' after key");
      ++pos_;
      JsonValue val = parse_value();
      v.obj.emplace_back(std::move(key), std::move(val));
      skip_ws();
      char c = peek();
      if (c == ',') {
        ++pos_;
        continue;
      }
      if (c == '}') {
        ++pos_;
        break;
      }
      fail("expected ',' or '}' in object");
    }
    return v;
  }

  JsonValue parse_array() {
    JsonValue v;
    v.type = JsonValue::Type::Array;
    ++pos_;  // consume '['
    skip_ws();
    if (pos_ < s_.size() && s_[pos_] == ']') {
      ++pos_;
      return v;
    }
    while (true) {
      v.arr.push_back(parse_value());
      skip_ws();
      char c = peek();
      if (c == ',') {
        ++pos_;
        continue;
      }
      if (c == ']') {
        ++pos_;
        break;
      }
      fail("expected ',' or ']' in array");
    }
    return v;
  }

  JsonValue parse_bool() {
    if (s_.compare(pos_, 4, "true") == 0) {
      pos_ += 4;
      JsonValue v;
      v.type = JsonValue::Type::Bool;
      v.boolean = true;
      return v;
    }
    if (s_.compare(pos_, 5, "false") == 0) {
      pos_ += 5;
      JsonValue v;
      v.type = JsonValue::Type::Bool;
      v.boolean = false;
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
    v.num = std::stod(s_.substr(start, pos_ - start));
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
          default: fail("invalid escape sequence");
        }
      } else if ((unsigned char)c < 0x20) {
        fail("control character in string");
      } else {
        out.push_back(c);
      }
    }
    return out;
  }
};

// --- Schema-validation helpers --------------------------------------------

const JsonValue* find_field(const JsonValue& obj, const std::string& key) {
  for (const auto& kv : obj.obj)
    if (kv.first == key) return &kv.second;
  return nullptr;
}

const JsonValue& require_object(const JsonValue& parent, const std::string& key,
                                const std::string& ctx) {
  const JsonValue* v = find_field(parent, key);
  if (v == nullptr || v->type != JsonValue::Type::Object)
    throw ReportError(ctx + ": missing or non-object '" + key + "'");
  return *v;
}

const JsonValue& require_array(const JsonValue& parent, const std::string& key,
                               const std::string& ctx) {
  const JsonValue* v = find_field(parent, key);
  if (v == nullptr || v->type != JsonValue::Type::Array)
    throw ReportError(ctx + ": missing or non-array '" + key + "'");
  return *v;
}

std::string require_string(const JsonValue& obj, const std::string& key,
                           const std::string& ctx) {
  const JsonValue* v = find_field(obj, key);
  if (v == nullptr || v->type != JsonValue::Type::String)
    throw ReportError(ctx + ": field '" + key + "' must be a string");
  return v->str;
}

double require_number(const JsonValue& obj, const std::string& key,
                      const std::string& ctx) {
  const JsonValue* v = find_field(obj, key);
  if (v == nullptr || v->type != JsonValue::Type::Number)
    throw ReportError(ctx + ": field '" + key + "' must be a number");
  return v->num;
}

// A margin term: a JSON number, or null (an unbounded margin when the matching
// stress is 0). Presence is required; any other type is rejected.
void require_number_or_null(const JsonValue& obj, const std::string& key,
                            const std::string& ctx) {
  const JsonValue* v = find_field(obj, key);
  if (v == nullptr ||
      (v->type != JsonValue::Type::Number && v->type != JsonValue::Type::Null))
    throw ReportError(ctx + ": field '" + key + "' must be a number or null");
}

void require_int(const JsonValue& obj, const std::string& key,
                 const std::string& ctx) {
  const JsonValue* v = find_field(obj, key);
  if (v == nullptr || v->type != JsonValue::Type::Number)
    throw ReportError(ctx + ": field '" + key + "' must be a number");
  if (std::floor(v->num) != v->num)
    throw ReportError(ctx + ": field '" + key + "' must be an integer");
}

}  // namespace

// --- Public API -----------------------------------------------------------

StressMargin compute_stress_margin(double yield_strength_mpa, double z_knockdown,
                                   double max_von_mises_stress,
                                   double max_interlayer_tension) {
  if (!(std::isfinite(yield_strength_mpa) && yield_strength_mpa > 0.0))
    throw ReportError("stress margin: yield_strength_mpa must be finite and > 0");
  if (!(std::isfinite(z_knockdown) && z_knockdown > 0.0 && z_knockdown <= 1.0))
    throw ReportError("stress margin: z_knockdown must be in (0, 1]");
  if (!(std::isfinite(max_von_mises_stress) && max_von_mises_stress >= 0.0))
    throw ReportError(
        "stress margin: max_von_mises_stress must be finite and >= 0");
  if (!(std::isfinite(max_interlayer_tension) && max_interlayer_tension >= 0.0))
    throw ReportError(
        "stress margin: max_interlayer_tension must be finite and >= 0");

  const double inf = std::numeric_limits<double>::infinity();
  StressMargin m;
  // A zero stress in a failure mode carries no load -> unbounded margin.
  m.in_plane = (max_von_mises_stress > 0.0)
                   ? yield_strength_mpa / max_von_mises_stress
                   : inf;
  m.interlayer = (max_interlayer_tension > 0.0)
                     ? (z_knockdown * yield_strength_mpa) / max_interlayer_tension
                     : inf;
  m.worst_case = std::min(m.in_plane, m.interlayer);
  return m;
}

// Emit a named variant array ("<key>": [ ... ]) with a trailing comma when it is
// not the last member of the object.
static void emit_variant_array(std::string& out, const char* key,
                        const std::vector<VariantReport>& vs, bool trailing_comma) {
  out += "  \"";
  out += key;
  out += "\": ";
  if (vs.empty()) {
    out += "[]";
  } else {
    out += "[\n";
    for (std::size_t i = 0; i < vs.size(); ++i) {
      out += "    ";
      emit_variant(out, vs[i], "    ");
      out += (i + 1 < vs.size()) ? ",\n" : "\n";
    }
    out += "  ]";
  }
  out += trailing_comma ? ",\n" : "\n";
}

// CORE LIST item 40 — the "frozen_share" member (report.hpp FrozenShareReport).
static void emit_frozen_share(std::string& out, const FrozenShareReport& fs,
                              bool trailing_comma) {
  out += "  \"frozen_share\": {\n";
  out += "    \"part_solid_voxels\": " + std::to_string(fs.part_solid_voxels) + ",\n";
  out += "    \"frozen_voxels\": " + std::to_string(fs.frozen_voxels) + ",\n";
  out += "    \"frozen_material_voxels\": " + num_json(fs.frozen_material_voxels) +
         ",\n";
  out += "    \"active_voxels\": " + std::to_string(fs.active_voxels) + ",\n";
  out += "    \"share\": " + num_json(fs.share) + ",\n";
  out += "    \"smallest_honoured_fraction\": " +
         num_json(fs.smallest_honoured_fraction) + ",\n";
  // The variant files keep the name of the rung's REQUEST (variant_068 is the 0.68
  // rung whatever it printed): the requested fraction is the app's join key.
  out += "    \"files_named_by\": \"requested_volume_fraction\",\n";
  out += "    \"sources\": [";
  for (std::size_t i = 0; i < fs.sources.size(); ++i) {
    const FrozenSourceCount& s = fs.sources[i];
    out += (i == 0 ? "\n" : ",\n");
    out += "      {\"source\": " + str_json(s.source);
    if (s.face_id >= 0) out += ", \"face_id\": " + std::to_string(s.face_id);
    if (s.region_id >= 0) out += ", \"region_id\": " + std::to_string(s.region_id);
    out += ", \"voxels\": " + std::to_string(s.voxels) + "}";
  }
  out += fs.sources.empty() ? "],\n" : "\n    ],\n";
  out += "    \"skipped_rungs\": [";
  for (std::size_t i = 0; i < fs.skipped_rungs.size(); ++i) {
    const SkippedRungReport& s = fs.skipped_rungs[i];
    out += (i == 0 ? "\n" : ",\n");
    out += "      {\"requested_volume_fraction\": " +
           num_json(s.requested_volume_fraction) +
           ", \"same_design_as\": " + num_json(s.same_design_as) +
           ", \"reason\": " + str_json(s.reason) + "}";
  }
  out += fs.skipped_rungs.empty() ? "]\n" : "\n    ]\n";
  out += trailing_comma ? "  },\n" : "  }\n";
}

// CORE LIST item 50 — the "strengthen" member (report.hpp StrengthenReport).
static void emit_strengthen(std::string& out, const StrengthenReport& sr) {
  out += "  \"strengthen\": {\n";
  out += "    \"as_drawn_margin\": " + num_json(sr.as_drawn_margin) + ",\n";
  if (!sr.as_drawn_unheld.empty())  // LOAD SCENARIOS
    out += "    \"as_drawn_unheld\": " + str_json(sr.as_drawn_unheld) + ",\n";
  if (!sr.ceiling_unheld.empty())
    out += "    \"ceiling_unheld\": " + str_json(sr.ceiling_unheld) + ",\n";
  out += "    \"margin_required\": " + num_json(sr.margin_required) + ",\n";
  // The user's safety margin (his decision of 2026-10-26): the margin version 1 is
  // built to, as a multiple of the load (1.5 = 150 %).
  out += "    \"safety_margin\": " + num_json(sr.margin_required) + ",\n";
  out += "    \"reference_margin\": " + num_json(sr.reference_margin) + ",\n";
  out += "    \"ceiling_margin\": " + num_json(sr.ceiling_margin) + ",\n";
  out += "    \"original_mass_grams\": " + num_json(sr.original_mass_grams) + ",\n";
  out += "    \"frozen_outside_box_voxels\": " +
         std::to_string(sr.frozen_outside_box_voxels) + ",\n";
  out += "    \"coarse_resolution\": " + std::to_string(sr.coarse_resolution) + ",\n";
  out += "    \"rule\": {\"delta\": " + num_json(sr.delta) + ", \"gamma\": " +
         num_json(sr.gamma) + ", \"vf_step\": " + num_json(sr.vf_step) + "},\n";
  out += "    \"cap\": {\"face_id\": " + std::to_string(sr.cap_face_id) +
         ", \"point\": [" + num_json(sr.cap_point.x) + ", " + num_json(sr.cap_point.y) +
         ", " + num_json(sr.cap_point.z) + "], \"at_anchor_face\": " +
         (sr.cap_at_anchor_face ? "true" : "false") + ", \"at_load_face\": " +
         (sr.cap_at_load_face ? "true" : "false") + ", \"note\": " +
         str_json(sr.cap_note) + "},\n";
  out += "    \"versions\": [";
  for (std::size_t i = 0; i < sr.versions.size(); ++i) {
    const StrengthenVersionReport& v = sr.versions[i];
    out += (i == 0 ? "\n" : ",\n");
    out += "      {\"version\": " + std::to_string(v.version) +
           ", \"stress_cut\": " + num_json(v.stress_cut) +
           ", \"target_margin\": " + num_json(v.target_margin) +
           ", \"status\": " + str_json(v.status) +
           ", \"volume_fraction\": " + num_json(v.volume_fraction) +
           ", \"in_loop_margin\": " + num_json(v.in_loop_margin) +
           ", \"verified_margin\": " + num_json(v.verified_margin) +
           ", \"mass_grams\": " + num_json(v.mass_grams) +
           ", \"mass_fraction_of_original\": " + num_json(v.mass_fraction_of_original) +
           ", \"max_deflection_mm\": " + num_json(v.max_deflection_mm) +
           ", \"iou_with_original\": " + num_json(v.iou_with_original) +
           ", \"essentially_original\": " + (v.essentially_original ? "true" : "false") +
           ", \"anchors_attached\": " + (v.anchors_attached ? "true" : "false") +
           ", \"specks\": " + std::to_string(v.specks) +
           ", \"keep_clear_voxels\": " + std::to_string(v.keep_clear_voxels) +
           ", \"coarse_runs\": " + std::to_string(v.coarse_runs) +
           ", \"coarse_seeded_runs\": " + std::to_string(v.coarse_seeded) +
           ", \"repairs\": " + std::to_string(v.repairs) +
           ", \"seconds\": " + num_json(v.seconds) +
           ", \"note\": " + str_json(v.note) +
           ", \"target_rule\": " + str_json(v.target_rule) +
           (v.scenarios.empty() ? std::string() : ", \"scenarios\": " + scenarios_json(v.scenarios)) +
           ", \"attempts\": [" +
           [&v]() {
             std::string a;
             for (std::size_t q = 0; q < v.attempts.size(); ++q) {
               const StrengthenAttemptReport& t = v.attempts[q];
               a += std::string(q ? ", " : "") + "{\"attempt\": " +
                    std::to_string(t.attempt) +
                    ", \"verified_margin\": " + num_json(t.verified_margin) +
                    ", \"specks\": " + std::to_string(t.specks) +
                    ", \"speck_volume_mm3\": " + num_json(t.speck_volume_mm3) +
                    ", \"keep_clear_voxels\": " + std::to_string(t.keep_clear_voxels) +
                    ", \"anchors_attached\": " + (t.anchors_attached ? "true" : "false") +
                    ", \"rejection_reason\": " + str_json(t.rejection_reason) + "}";
             }
             return a;
           }() +
           "]" +
           ", \"fine_start\": {\"from\": " + str_json(v.fine_start) +
           ", \"loose_pieces\": " + std::to_string(v.fine_start_loose) +
           ", \"loose_voxels_removed\": " +
           std::to_string(v.fine_start_loose_voxels_removed) +
           ", \"loose_voxels_left\": " + std::to_string(v.fine_start_loose_left) +
           ", \"frozen_loose_pieces\": " + std::to_string(v.fine_start_frozen_loose) +
           "}" + (v.finish.ran ? ", \"finish\": " + finish_json(v.finish) : std::string()) + "}";
  }
  out += sr.versions.empty() ? "]\n" : "\n    ]\n";
  out += "  }\n";
}

// LOAD SCENARIOS — the shared key (the reviewer's ruling of 2026-10-26 03:45):
// [{"name", "margin", "peak_mpa", "peak_mm": [x, y, z], "governs", "unheld"}] (+ the
// weak springs' share, "weak_share").
static std::string scenarios_json(const std::vector<ScenarioReport>& ss) {
  std::string out = "[";
  for (std::size_t i = 0; i < ss.size(); ++i) {
    const ScenarioReport& s = ss[i];
    out += std::string(i ? ", " : "") + "{\"name\": " + str_json(s.name) +
           ", \"margin\": " + num_json(s.margin) + ", \"peak_mpa\": " + num_json(s.peak_mpa) +
           ", \"peak_mm\": [" + num_json(s.peak_mm.x) + ", " + num_json(s.peak_mm.y) + ", " +
           num_json(s.peak_mm.z) + "], \"governs\": " + (s.governs ? "true" : "false") +
           ", \"unheld\": " + (s.unheld ? "true" : "false") +
           ", \"weak_share\": " + num_json(s.weak_share) + "}";
  }
  return out + "]";
}

std::string job_report_json(const JobReport& report) {
  std::string out = "{\n";
  out += "  \"material\": " + str_json(report.material) + ",\n";
  emit_variant_array(out, "variants", report.variants, /*trailing_comma=*/true);
  // Evaluated-but-rejected rungs (the honesty rider): always emitted (as [] when
  // the whole ladder was accepted) so a report reader can trust the field's
  // presence and never mistake omission for "nothing was rejected".
  const bool more = report.frozen_share.evaluated || report.strengthen.evaluated;
  emit_variant_array(out, "rejected_variants", report.rejected,
                     /*trailing_comma=*/more);
  if (report.frozen_share.evaluated)
    emit_frozen_share(out, report.frozen_share,
                      /*trailing_comma=*/report.strengthen.evaluated);
  if (report.strengthen.evaluated) emit_strengthen(out, report.strengthen);
  // LOAD SCENARIOS, top level: the scenarios of the LAST accepted line (the lightest
  // that passed), else of the last rejected line. Absent when the job has none.
  const std::vector<ScenarioReport>* top = nullptr;
  for (const VariantReport& v : report.variants)
    if (!v.scenarios.empty()) top = &v.scenarios;
  if (top == nullptr)
    for (const VariantReport& v : report.rejected)
      if (!v.scenarios.empty()) top = &v.scenarios;
  if (top != nullptr) {
    // The block before it ended with "\n": reopen it with a comma.
    out.insert(out.size() - 1, ",");
    out += "  \"scenarios\": " + scenarios_json(*top) + "\n";
  }
  if (report.as_drawn.evaluated) {  // TO rebuild stage 1 (A-05), additive
    out.insert(out.size() - 1, ",");
    out += "  \"as_drawn\": {\"margin\": " + num_json(report.as_drawn.margin) +
           ", \"required\": " + num_json(report.as_drawn.required) + ", \"passes\": " +
           (report.as_drawn.margin >= report.as_drawn.required ? "true" : "false") + "}\n";
  }
  if (!report.pads.empty()) {  // TO rebuild stage 1: the pad each face got, additive
    out.insert(out.size() - 1, ",");
    out += "  \"pads\": [";
    for (std::size_t i = 0; i < report.pads.size(); ++i) {
      const JobReport::Pad& p = report.pads[i];
      out += std::string(i ? ", " : "") + "{" +
             (p.face_id >= 0 ? "\"face_id\": " + std::to_string(p.face_id)
                             : "\"region_id\": " + std::to_string(p.region_id)) +
             ", \"thickness_mm\": " + num_json(p.thickness_mm) + ", \"pad_mm\": " +
             num_json(p.pad_mm) + ", \"automatic\": " + (p.automatic ? "true" : "false") + "}";
    }
    out += "]\n";
  }
  if (report.too_small.evaluated) {  // TO rebuild: too small for the nozzle, additive
    out.insert(out.size() - 1, ",");
    out += "  \"too_small\": {\"thickest_mm\": " + num_json(report.too_small.thickest_mm) +
           ", \"needed_mm\": " + num_json(report.too_small.needed_mm) + ", \"line_width_mm\": " +
           num_json(report.too_small.line_width_mm) + ", \"nozzle_that_fits_mm\": " +
           num_json(report.too_small.nozzle_that_fits_mm) + "}\n";
  }
  if (report.strength_reading.evaluated) {  // TO rebuild stage 2 (ruling item 6), additive
    out.insert(out.size() - 1, ",");
    out += "  \"strength_reading\": {\"size_mm\": " + num_json(report.strength_reading.size_mm) +
           ", \"voxel_mm\": " + num_json(report.strength_reading.voxel_mm) +
           ", \"needs_voxel_mm\": " + num_json(report.strength_reading.needs_voxel_mm) +
           ", \"over_size\": " + (report.strength_reading.over_size ? "true" : "false") + "}\n";
  }
  if (report.drawn_part.evaluated) {  // TO rebuild stage 2 (M-07), additive
    out.insert(out.size() - 1, ",");
    out += "  \"drawn_part\": {\"printed_grams\": " + num_json(report.drawn_part.printed_grams) +
           ", \"solid_grams\": " + num_json(report.drawn_part.solid_grams) + "}\n";
  }
  out += "}\n";
  return out;
}

// Validate one variant object (shared by the accepted "variants" and the
// "rejected_variants" arrays). `ctx` names the element in diagnostics.
static void validate_variant_object(const JsonValue& v, const std::string& ctx) {
  if (v.type != JsonValue::Type::Object)
    throw ReportError(ctx + ": must be an object");
  {
    // ── THE SCALE THE FRACTIONS ARE READ ON (task 2026-08-03-growth-ladder) ─────
    // A GROWTH run targets MORE material than the imported part, so its printed /
    // achieved fractions legitimately exceed 1 and its "volume saved" is negative.
    // That is not a relaxation of the pre-growth rule: a growth document is exactly
    // one that carries the `added_material` block (emit_variant writes it only when
    // the run measured it), and EVERY document without that block is validated by
    // the identical [0, 1] rule it always was. The growth scale is still BOUNDED —
    // by kMaxLadderVolumeFraction, the same cap minimize_plastic refuses a ladder
    // above — so an out-of-range number is still caught, on the right scale.
    // The load-bearing consistency check (saved == 1 - printed) is unconditional.
    const bool growth = find_field(v, "added_material") != nullptr;
    const double vf_max = growth ? kMaxLadderVolumeFraction : 1.0;
    const double vsf_min = growth ? 1.0 - kMaxLadderVolumeFraction : 0.0;
    const std::string range =
        growth ? std::string("[0, ") + num_json(vf_max) + "] (growth run)"
               : std::string("[0, 1]");
    const double vf = require_number(v, "volume_fraction", ctx);
    if (!(vf >= 0.0 && vf <= vf_max))
      throw ReportError(ctx + ": volume_fraction must be in " + range);
    const double vsf = require_number(v, "volume_saved_fraction", ctx);
    if (!(vsf >= vsf_min && vsf <= 1.0))
      throw ReportError(ctx + ": volume_saved_fraction must be in [" +
                        num_json(vsf_min) + ", 1]");
    // Savings basis (handoff 104): `volume_saved_fraction` derives from the
    // PRINTED/count basis `printed_fraction` when present (so savings% and mass
    // share one voxel count and can never disagree — handoff 094), else from the
    // legacy `volume_fraction` (backward compatible with pre-104 documents).
    // `printed_fraction` is a NEW optional field; when present it is a number in
    // [0, 1] (matching the [0,1] cap the two savings fractions already carry).
    const JsonValue* pf = find_field(v, "printed_fraction");
    double savings_basis = vf;
    if (pf != nullptr) {
      if (pf->type != JsonValue::Type::Number)
        throw ReportError(ctx + ": printed_fraction must be a number");
      if (!(pf->num >= 0.0 && pf->num <= vf_max))
        throw ReportError(ctx + ": printed_fraction must be in " + range);
      savings_basis = pf->num;
    }
    if (std::fabs(vsf - (1.0 - savings_basis)) > 1e-9)
      throw ReportError(
          ctx + ": volume_saved_fraction must equal 1 - printed_fraction");

    const double ms = require_number(v, "max_stress_mpa", ctx);
    if (!(ms >= 0.0))
      throw ReportError(ctx + ": max_stress_mpa must be >= 0");
    const double it = require_number(v, "max_interlayer_tension_mpa", ctx);
    if (!(it >= 0.0))
      throw ReportError(ctx + ": max_interlayer_tension_mpa must be >= 0");

    const JsonValue& margin = require_object(v, "margin", ctx);
    require_number_or_null(margin, "in_plane", ctx + ".margin");
    require_number_or_null(margin, "interlayer", ctx + ".margin");
    require_number_or_null(margin, "worst_case", ctx + ".margin");

    const JsonValue& orient = require_object(v, "orientation", ctx);
    require_number(orient, "x", ctx + ".orientation");
    require_number(orient, "y", ctx + ".orientation");
    require_number(orient, "z", ctx + ".orientation");

    const JsonValue& settings = require_object(v, "settings", ctx);
    require_string(settings, "family", ctx + ".settings");
    require_int(settings, "walls", ctx + ".settings");
    require_int(settings, "top_layers", ctx + ".settings");
    require_int(settings, "bottom_layers", ctx + ".settings");
    require_int(settings, "infill_percent", ctx + ".settings");
    require_string(settings, "infill_pattern", ctx + ".settings");
    require_string(settings, "print_mode", ctx + ".settings");
    require_string(settings, "warning", ctx + ".settings");

    // M5.2b min-feature warning (report-only). Optional for backward
    // compatibility; when present, min_feature_violations is a non-negative
    // integer, min_feature_warning is a string, and a non-empty warning
    // requires a positive violation count (no warning without violations).
    bool violations_positive = false;
    const JsonValue* mfv = find_field(v, "min_feature_violations");
    if (mfv != nullptr) {
      if (mfv->type != JsonValue::Type::Number)
        throw ReportError(ctx + ": min_feature_violations must be a number");
      if (std::floor(mfv->num) != mfv->num)
        throw ReportError(ctx + ": min_feature_violations must be an integer");
      if (mfv->num < 0.0)
        throw ReportError(ctx + ": min_feature_violations must be >= 0");
      violations_positive = mfv->num > 0.0;
    }
    const JsonValue* mfw = find_field(v, "min_feature_warning");
    if (mfw != nullptr) {
      if (mfw->type != JsonValue::Type::String)
        throw ReportError(ctx + ": min_feature_warning must be a string");
      if (!mfw->str.empty() && !violations_positive)
        throw ReportError(
            ctx +
            ": non-empty min_feature_warning requires min_feature_violations > 0");
    }

    // Acceptance-gate fields (handoff: multigrid-coarsenability-padding). Optional
    // for backward compatibility with pre-existing documents; when present,
    // `accepted` is a bool and the two margins are finite numbers.
    const JsonValue* acc = find_field(v, "accepted");
    if (acc != nullptr && acc->type != JsonValue::Type::Bool)
      throw ReportError(ctx + ": accepted must be a boolean");
    const JsonValue* mreq = find_field(v, "margin_required");
    if (mreq != nullptr && mreq->type != JsonValue::Type::Number)
      throw ReportError(ctx + ": margin_required must be a number");
    const JsonValue* meff = find_field(v, "margin_effective");
    if (meff != nullptr && meff->type != JsonValue::Type::Number)
      throw ReportError(ctx + ": margin_effective must be a number");

    // Handoff 131 — rejection_reason. Optional (older documents omit it); when
    // present it is a string, and a NON-EMPTY reason may appear only on a line that
    // declares accepted=false. A reason on an accepted rung would be a contradiction
    // the reader could not resolve.
    const JsonValue* rr = find_field(v, "rejection_reason");
    if (rr != nullptr) {
      if (rr->type != JsonValue::Type::String)
        throw ReportError(ctx + ": rejection_reason must be a string");
      if (!rr->str.empty() &&
          !(acc != nullptr && acc->type == JsonValue::Type::Bool &&
            !acc->boolean))
        throw ReportError(
            ctx + ": a non-empty rejection_reason requires accepted=false");
    }

    // CORE LIST items 41 + 47 — the optional "bodies" block. A lost anchor is a
    // rejection, so it may appear only on a line that declares accepted=false.
    if (const JsonValue* bd = find_field(v, "bodies")) {
      if (bd->type != JsonValue::Type::Object)
        throw ReportError(ctx + ": bodies must be an object");
      require_int(*bd, "exported", ctx + ".bodies");
      require_int(*bd, "specks_dropped", ctx + ".bodies");
      require_int(*bd, "anchored_pieces_lost", ctx + ".bodies");
      require_array(*bd, "lost_anchor_face_ids", ctx + ".bodies");
      require_array(*bd, "lost_anchor_region_ids", ctx + ".bodies");
      if (require_number(*bd, "anchored_pieces_lost", ctx + ".bodies") > 0.0 &&
          !(acc != nullptr && acc->type == JsonValue::Type::Bool && !acc->boolean))
        throw ReportError(ctx + ": a line that lost an anchored piece must be "
                                "rejected (accepted=false)");
    }

    // CORE LIST item 40 — a rung's request and whether its target clamped to the
    // density floor. Optional (only a run where some rung saturated carries them),
    // and always together: a request with no saturation verdict, or the reverse,
    // would leave the line unreadable.
    const JsonValue* rvf = find_field(v, "requested_volume_fraction");
    const JsonValue* ts = find_field(v, "target_saturated");
    if ((rvf == nullptr) != (ts == nullptr))
      throw ReportError(ctx +
                        ": requested_volume_fraction and target_saturated come "
                        "together");
    if (rvf != nullptr) {
      if (rvf->type != JsonValue::Type::Number ||
          !(rvf->num > 0.0 && rvf->num <= 1.0))
        throw ReportError(ctx + ": requested_volume_fraction must be in (0, 1]");
      if (ts->type != JsonValue::Type::Bool)
        throw ReportError(ctx + ": target_saturated must be a boolean");
    }
  }
}

// CORE LIST item 40 — the optional "frozen_share" member. When present its sources
// add up to frozen_voxels (each frozen voxel counted once), the share is the
// frozen material over the part, and every skipped rung says why.
static void validate_frozen_share(const JsonValue& fs) {
  const std::string ctx = "report.frozen_share";
  if (fs.type != JsonValue::Type::Object)
    throw ReportError(ctx + ": must be an object");
  require_int(fs, "part_solid_voxels", ctx);
  require_int(fs, "frozen_voxels", ctx);
  require_int(fs, "active_voxels", ctx);
  const double part = require_number(fs, "part_solid_voxels", ctx);
  const double frozen = require_number(fs, "frozen_voxels", ctx);
  const double material = require_number(fs, "frozen_material_voxels", ctx);
  const double share = require_number(fs, "share", ctx);
  require_number(fs, "smallest_honoured_fraction", ctx);
  require_string(fs, "files_named_by", ctx);
  if (!(part > 0.0) || frozen < 0.0 || material < 0.0 || material > frozen + 1e-9)
    throw ReportError(ctx + ": voxel counts out of range");
  if (std::fabs(share - material / part) > 1e-9)
    throw ReportError(ctx + ": share must equal frozen_material_voxels / "
                            "part_solid_voxels");
  const JsonValue& sources = require_array(fs, "sources", ctx);
  double sum = 0.0;
  for (std::size_t i = 0; i < sources.arr.size(); ++i) {
    const std::string sc = ctx + ".sources[" + std::to_string(i) + "]";
    require_string(sources.arr[i], "source", sc);
    require_int(sources.arr[i], "voxels", sc);
    sum += require_number(sources.arr[i], "voxels", sc);
  }
  if (std::fabs(sum - frozen) > 0.5)
    throw ReportError(ctx + ": the sources must add up to frozen_voxels");
  const JsonValue& skipped = require_array(fs, "skipped_rungs", ctx);
  for (std::size_t i = 0; i < skipped.arr.size(); ++i) {
    const std::string sc = ctx + ".skipped_rungs[" + std::to_string(i) + "]";
    require_number(skipped.arr[i], "requested_volume_fraction", sc);
    require_number(skipped.arr[i], "same_design_as", sc);
    if (require_string(skipped.arr[i], "reason", sc).empty())
      throw ReportError(sc + ": a skipped rung must say why");
  }
}

void validate_job_report_json(const std::string& json_text) {
  JsonValue root = JsonParser(json_text).parse();
  if (root.type != JsonValue::Type::Object)
    throw ReportError("report: root must be an object");

  require_string(root, "material", "report");
  const JsonValue& variants = require_array(root, "variants", "report");
  for (std::size_t i = 0; i < variants.arr.size(); ++i)
    validate_variant_object(variants.arr[i],
                            "variant[" + std::to_string(i) + "]");

  // "rejected_variants" is a NEW optional array (same variant schema); older
  // documents omit it entirely. When present it must be an array, and every
  // entry must declare accepted=false (a rejected rung, not an accepted one).
  const JsonValue* rejected = find_field(root, "rejected_variants");
  if (rejected != nullptr) {
    if (rejected->type != JsonValue::Type::Array)
      throw ReportError("report: rejected_variants must be an array");
    for (std::size_t i = 0; i < rejected->arr.size(); ++i) {
      const std::string ctx = "rejected_variant[" + std::to_string(i) + "]";
      validate_variant_object(rejected->arr[i], ctx);
      const JsonValue* acc = find_field(rejected->arr[i], "accepted");
      if (acc != nullptr && !(acc->type == JsonValue::Type::Bool && !acc->boolean))
        throw ReportError(ctx + ": a rejected variant must have accepted=false");
      // REJECTION SPEAKS (handoff 2026-07-23-gate-honesty-connectivity-rejection):
      // a rejected rung must say WHY. The field stays OPTIONAL — pre-131 documents
      // omit it entirely and still validate — but a rejection line that CARRIES the
      // field and leaves it "" is the silence this rule exists to forbid, and every
      // document this module emits carries it. `validate_variant_object` above has
      // already checked the type.
      const JsonValue* rr = find_field(rejected->arr[i], "rejection_reason");
      if (rr != nullptr && rr->str.empty())
        throw ReportError(ctx +
                          ": a rejected variant must carry a non-empty "
                          "rejection_reason");
    }
  }

  if (const JsonValue* fs = find_field(root, "frozen_share"))
    validate_frozen_share(*fs);
}

}  // namespace topopt
