// Presets as data: parameter values by name, as JSON.
//
//   {"name": "Warm pad", "params": {"cutoff": 900, "resonance": 1.2, "level": -6}}
//
// The same shape tonic2_match and the patch agent write, so their output loads directly; other keys are
// ignored. Values are matched to a Layout by parameter name, clamped to the parameter's range, and
// parameters the preset leaves out keep their defaults. Names the layout does not know are reported,
// not fatal, so a preset survives a patch gaining or losing parameters.
// Control thread only: these functions allocate.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "params.hpp"

namespace tonic::engine {

struct PresetLoad {
  std::string name;
  std::vector<float> values;         // one per layout parameter, in layout order
  std::vector<std::string> unknown;  // names in the preset that the layout does not have
  std::string error;                 // empty on success
  bool ok() const { return error.empty(); }
};

namespace detail {

inline std::string jsonQuote(std::string_view s) {
  std::string o = "\"";
  for (char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\t': o += "\\t"; break;
      case '\r': o += "\\r"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += c;
        }
    }
  }
  return o + "\"";
}

// Minimal JSON reader: enough for presets (objects, arrays, strings, numbers, true/false/null).
class JsonReader {
 public:
  explicit JsonReader(std::string_view s) : s_(s) {}
  std::string error;

  void ws() { while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) ++i_; }
  bool peek(char c) { ws(); return i_ < s_.size() && s_[i_] == c; }
  bool eat(char c) {
    if (!peek(c)) return fail(std::string("expected '") + c + "'");
    ++i_;
    return true;
  }
  bool fail(const std::string& what) {
    if (error.empty()) error = what + " at offset " + std::to_string(i_);
    return false;
  }
  bool atEnd() { ws(); return i_ >= s_.size(); }
  bool peekNumber() {
    ws();
    if (i_ >= s_.size()) return false;
    const char c = s_[i_];
    return c == '-' || c == '.' || (c >= '0' && c <= '9');
  }

  bool string(std::string& out) {
    if (!eat('"')) return false;
    out.clear();
    while (i_ < s_.size() && s_[i_] != '"') {
      char c = s_[i_++];
      if (c == '\\') {
        if (i_ >= s_.size()) return fail("unterminated escape");
        const char e = s_[i_++];
        switch (e) {
          case 'n': c = '\n'; break;
          case 't': c = '\t'; break;
          case 'r': c = '\r'; break;
          case 'b': c = '\b'; break;
          case 'f': c = '\f'; break;
          case 'u': {  // keep ASCII, replace the rest with '?' (names are ASCII in practice)
            if (i_ + 4 > s_.size()) return fail("short \\u escape");
            const long cp = std::strtol(std::string(s_.substr(i_, 4)).c_str(), nullptr, 16);
            i_ += 4;
            c = cp < 0x80 ? static_cast<char>(cp) : '?';
            break;
          }
          default: c = e;  // \" \\ \/
        }
      }
      out += c;
    }
    if (i_ >= s_.size()) return fail("unterminated string");
    ++i_;
    return true;
  }

  bool number(double& out) {
    ws();
    const std::string rest(s_.substr(i_, std::min<size_t>(64, s_.size() - i_)));
    char* end = nullptr;
    out = std::strtod(rest.c_str(), &end);
    if (end == rest.c_str()) return fail("expected a number");
    i_ += static_cast<size_t>(end - rest.c_str());
    if (!std::isfinite(out)) return fail("number out of range");
    return true;
  }

  // Skips any value.
  bool skip(int depth = 0) {
    if (depth > 64) return fail("nested too deeply");
    ws();
    if (i_ >= s_.size()) return fail("unexpected end");
    const char c = s_[i_];
    if (c == '"') { std::string t; return string(t); }
    if (c == '{' || c == '[') {
      const char close = c == '{' ? '}' : ']';
      ++i_;
      if (peek(close)) { ++i_; return true; }
      for (;;) {
        if (c == '{') { std::string k; if (!string(k) || !eat(':')) return false; }
        if (!skip(depth + 1)) return false;
        if (peek(',')) { ++i_; continue; }
        return eat(close);
      }
    }
    for (std::string_view lit : {"true", "false", "null"})
      if (s_.substr(i_, lit.size()) == lit) { i_ += lit.size(); return true; }
    double d;
    return number(d);
  }

 private:
  std::string_view s_;
  size_t i_ = 0;
};

}  // namespace detail

// JSON for the given values (one per layout parameter). Values print with enough digits to round-trip.
inline std::string presetToJson(const Layout& layout, const std::vector<float>& values, const std::string& name = "") {
  std::string o = "{\n";
  if (!name.empty()) o += "  \"name\": " + detail::jsonQuote(name) + ",\n";
  o += "  \"params\": {";
  for (size_t i = 0; i < layout.params.size(); ++i) {
    const float v = i < values.size() ? values[i] : layout.params[i].def;
    char b[32];
    std::snprintf(b, sizeof b, "%.9g", v);
    o += (i ? ",\n    " : "\n    ") + detail::jsonQuote(layout.params[i].name) + ": " + b;
  }
  o += layout.params.empty() ? "}\n}\n" : "\n  }\n}\n";
  return o;
}

// Reads a preset against a layout. On error, `values` still holds the defaults.
inline PresetLoad presetFromJson(std::string_view json, const Layout& layout) {
  PresetLoad r;
  for (const auto& p : layout.params) r.values.push_back(p.def);
  detail::JsonReader in(json);
  bool sawParams = false;
  auto parse = [&]() -> bool {
    if (!in.eat('{')) return false;
    if (in.peek('}')) return in.eat('}');
    for (;;) {
      std::string key;
      if (!in.string(key) || !in.eat(':')) return false;
      if (key == "name" && in.peek('"')) {
        if (!in.string(r.name)) return false;
      } else if (key == "params") {
        sawParams = true;
        if (!in.eat('{')) return false;
        if (!in.peek('}')) {
          for (;;) {
            std::string pname;
            if (!in.string(pname) || !in.eat(':')) return false;
            if (!in.peekNumber()) {
              if (!in.skip()) return false;  // a non-numeric value: ignore it like an unknown name
              r.unknown.push_back(pname);
            } else {
              double v;
              if (!in.number(v)) return false;
              bool found = false;
              for (size_t i = 0; i < layout.params.size(); ++i) {
                const auto& p = layout.params[i];
                if (p.name != pname) continue;
                r.values[i] = static_cast<float>(std::fmin(std::fmax(v, double(p.min)), double(p.max)));
                found = true;
                break;
              }
              if (!found) r.unknown.push_back(pname);
            }
            if (in.peek(',')) { in.eat(','); continue; }
            break;
          }
        }
        if (!in.eat('}')) return false;
      } else if (!in.skip()) {
        return false;
      }
      if (in.peek(',')) { in.eat(','); continue; }
      return in.eat('}');
    }
  };
  if (!parse() || !in.atEnd()) {
    r.error = in.error.empty() ? "trailing characters after the preset" : in.error;
  } else if (!sawParams) {
    r.error = "no \"params\" object";
  }
  if (!r.ok()) for (size_t i = 0; i < layout.params.size(); ++i) r.values[i] = layout.params[i].def;
  return r;
}

}  // namespace tonic::engine
