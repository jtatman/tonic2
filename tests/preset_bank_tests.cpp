// M12 preset bank: every preset in presets/vintage loads against the vintage synth's layout (no unknown
// names, values in range) and plays the demo's chord progression cleanly (finite, audible, no clipping).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "demo_synths.hpp"
#include "tonic/engine/preset.hpp"
#include "tonic/render/offline.hpp"

using namespace tonic;

namespace {

int failures = 0;
void check(bool ok, const std::string& name, const std::string& detail) {
  std::printf("[%s] %s  (%s)\n", ok ? "PASS" : "FAIL", name.c_str(), detail.c_str());
  if (!ok) ++failures;
}
std::string fmt(double v) { char b[64]; std::snprintf(b, sizeof b, "%.4g", v); return b; }
constexpr double kSr = 48000.0;
constexpr int kMax = 256;

}  // namespace

int main() {
  demos::Demo vintage;
  for (const auto& d : demos::all()) if (d.name == "vintage") vintage = d;
  std::vector<std::filesystem::path> files;
  for (const auto& e : std::filesystem::directory_iterator(TONIC2_PRESET_DIR "/vintage"))
    if (e.path().extension() == ".json") files.push_back(e.path());
  std::sort(files.begin(), files.end());
  check(files.size() >= 8, "preset bank has at least 8 presets", std::to_string(files.size()));

  for (const auto& f : files) {
    std::ifstream in(f, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    dsl::Patch p;
    vintage.build(p);
    auto c = p.compile(kSr, kMax);
    const auto load = engine::presetFromJson(ss.str(), c.layout);
    bool inRange = load.ok();
    for (size_t i = 0; inRange && i < load.values.size(); ++i)
      inRange = load.values[i] >= c.layout.params[i].min && load.values[i] <= c.layout.params[i].max;
    const std::string label = "preset '" + (load.name.empty() ? f.filename().string() : load.name) + "'";
    check(load.ok() && load.unknown.empty() && inRange, label + " loads: known names, values in range",
          load.ok() ? std::to_string(load.unknown.size()) + " unknown" : load.error);
    if (!load.ok()) continue;

    std::vector<engine::Event> ev;
    for (size_t i = 0; i < load.values.size(); ++i) ev.push_back(engine::Event::param(0, static_cast<int>(i), load.values[i]));
    for (const auto& e : vintage.script(kSr))
      if (e.type != engine::Event::Type::Param) ev.push_back(e);  // the notes, without the demo's cutoff sweep
    std::stable_sort(ev.begin(), ev.end(), [](const engine::Event& a, const engine::Event& b) { return a.frame < b.frame; });
    engine::Engine e;
    e.prepare(kSr, kMax, c.layout);
    e.setGraph(std::move(c.graph));
    const auto out = render::renderOffline(e, 2, static_cast<int>(kSr * vintage.seconds), ev);
    double peak = 0, s = 0;
    bool finite = true;
    for (const auto& ch : out)
      for (float v : ch) { finite &= std::isfinite(v); peak = std::max(peak, double(std::fabs(v))); s += double(v) * v; }
    const double rms = std::sqrt(s / double(out[0].size() * 2));
    check(finite && peak < 1.0 && rms > 0.005, label + " plays cleanly",
          "peak " + fmt(20 * std::log10(peak)) + " dBFS, rms " + fmt(20 * std::log10(rms)) + " dBFS");
  }
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
