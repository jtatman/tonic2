// tonic2_vary: measured preset variations (tonic/analysis/variations.hpp).
//
//   tonic2_vary --demo vintage --preset presets/vintage/velvet_pad.json [--mode vary] [--count 8] [--amount 0.12]
//   tonic2_vary --demo vintage --preset a.json --mode inpaint --lock cutoff,resonance [--count 4]
//   tonic2_vary --demo vintage --preset a.json --with b.json --mode breed|morph [--count 5]
//   common: [--seed S] [--seconds S] [--out DIR] [--wav]   (writes DIR/<name> <mode> N.json, and .wav with --wav)
//
// Prints a Markdown table: each variant's largest parameter move, its sound's distance from the source
// (bounds ratio: <= 1 means inside every bound; morph and breed: inside the hull of both endpoints), and
// its features next to the source's.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "demo_synths.hpp"
#include "tonic/analysis/variations.hpp"
#include "tonic/engine/preset.hpp"
#include "tonic/render/wav.hpp"

using namespace tonic;
using namespace tonic::analysis;

namespace {

std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> out;
  std::stringstream ss(s);
  for (std::string t; std::getline(ss, t, ',');) if (!t.empty()) out.push_back(t);
  return out;
}

bool loadPreset(const std::string& path, const engine::Layout& layout, std::vector<float>& values, std::string& name) {
  std::ifstream f(path, std::ios::binary);
  if (!f) { std::fprintf(stderr, "cannot read %s\n", path.c_str()); return false; }
  std::stringstream ss;
  ss << f.rdbuf();
  const auto p = engine::presetFromJson(ss.str(), layout);
  if (!p.ok()) { std::fprintf(stderr, "%s: %s\n", path.c_str(), p.error.c_str()); return false; }
  values = p.values;
  name = p.name.empty() ? std::filesystem::path(path).stem().string() : p.name;
  return true;
}

std::string featureCell(const AudioFeatures& f) {
  char b[160];
  std::snprintf(b, sizeof b, "%.1f dB, %.0f Hz, flat %.2f, att %.0f ms, sus %.2f", f.rmsDb, f.centroidHz, f.flatness, f.attackMs, f.sustainRatio);
  return b;
}

}  // namespace

int main(int argc, char** argv) {
  std::string demoName = "vintage", presetPath, withPath, mode = "vary", outDir;
  int count = 8;
  double amount = 0.12, seconds = 3.0;
  uint64_t seed = 1;
  bool wav = false;
  std::vector<std::string> lockNames;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--demo") demoName = next();
    else if (a == "--preset") presetPath = next();
    else if (a == "--with") withPath = next();
    else if (a == "--mode") mode = next();
    else if (a == "--count") count = std::atoi(next().c_str());
    else if (a == "--amount") amount = std::atof(next().c_str());
    else if (a == "--seconds") seconds = std::atof(next().c_str());
    else if (a == "--seed") seed = std::strtoull(next().c_str(), nullptr, 10);
    else if (a == "--lock") lockNames = split(next());
    else if (a == "--out") outDir = next();
    else if (a == "--wav") wav = true;
    else { std::fprintf(stderr, "unknown option %s (see the header of tools/vary.cpp)\n", a.c_str()); return 2; }
  }
  const auto demos = demos::all();
  const demos::Demo* demo = nullptr;
  for (const auto& d : demos) if (d.name == demoName) demo = &d;
  if (!demo) { std::fprintf(stderr, "unknown demo %s\n", demoName.c_str()); return 2; }
  const double sr = 48000.0;
  const auto spec = presetSpec(demo->build, demo->script(sr), seconds, sr);
  const auto layout = layoutOf(demo->build, sr);
  std::vector<float> src;
  std::string srcName = "defaults";
  for (const auto& p : layout.params) src.push_back(p.def);
  if (!presetPath.empty() && !loadPreset(presetPath, layout, src, srcName)) return 1;
  std::vector<float> other;
  std::string otherName;
  if ((mode == "breed" || mode == "morph") && (withPath.empty() || !loadPreset(withPath, layout, other, otherName))) {
    std::fprintf(stderr, "--mode %s needs --with other.json\n", mode.c_str());
    return 2;
  }
  auto locked = engine::defaultLocks(layout);
  for (const auto& n : lockNames) {
    if (paramId(layout, n) < 0) { std::fprintf(stderr, "unknown parameter %s\n", n.c_str()); return 2; }
    locked[size_t(paramId(layout, n))] = true;
  }

  const AudioFeatures fs = measurePreset(spec, src);
  AudioFeatures fo;
  if (!other.empty()) fo = measurePreset(spec, other);
  std::vector<Variant> vs;
  if (mode == "vary") {
    VaryOptions o;
    o.count = count; o.amount = amount; o.seed = seed; o.locked = locked;
    o.maxRenders = std::max(40, count * 15);
    vs = vary(spec, layout, src, o);
  } else if (mode == "inpaint") {
    for (int k = 0; k < count; ++k) vs.push_back(inpaint(spec, layout, src, locked, seed * 7919ull + uint64_t(k)));
  } else if (mode == "breed") {
    for (int k = 0; k < count; ++k) vs.push_back(breedMeasured(spec, layout, src, other, seed * 7919ull + uint64_t(k), fs, fo));
  } else if (mode == "morph") {
    for (int k = 0; k < count; ++k) vs.push_back(morphMeasured(spec, layout, src, other, double(k + 1) / (count + 1), fs, fo));
  } else {
    std::fprintf(stderr, "unknown mode %s (vary, inpaint, breed, morph)\n", mode.c_str());
    return 2;
  }

  std::printf("# %s variations of '%s'%s\n\nDemo `%s`, %.1f s render, seed %llu. Source: %s.%s\n\n", mode.c_str(), srcName.c_str(),
              other.empty() ? "" : (" and '" + otherName + "'").c_str(), demoName.c_str(), seconds, (unsigned long long)seed,
              featureCell(fs).c_str(), other.empty() ? "" : (" Other: " + featureCell(fo) + ".").c_str());
  std::printf("| # | how | max param move | bounds ratio | worst feature | features |\n|-|-|-|-|-|-|\n");
  int n = 0, within = 0;
  for (const auto& v : vs) {
    ++n;
    within += v.within;
    std::printf("| %d | %s | %.3f | %.2f%s | %s | %s |\n", n, v.how.c_str(), engine::maxNormalizedChange(layout, src, v.values), v.check.ratio,
                v.within ? "" : " (outside)", v.check.worst.c_str(), featureCell(v.features).c_str());
    if (!outDir.empty()) {
      std::filesystem::create_directories(outDir);
      const std::string base = outDir + "/" + srcName + " " + mode + " " + std::to_string(n);
      std::ofstream(base + ".json") << engine::presetToJson(layout, v.values, srcName + " " + mode + " " + std::to_string(n));
      if (wav) {
        std::vector<int> ids(v.values.size());
        for (size_t i = 0; i < ids.size(); ++i) ids[i] = int(i);
        render::writeWavFloat(base + ".wav", renderStereoWith(spec, ids, v.values), int(sr));
      }
    }
  }
  if (!outDir.empty() && wav) {
    std::vector<int> ids(src.size());
    for (size_t i = 0; i < ids.size(); ++i) ids[i] = int(i);
    render::writeWavFloat(outDir + "/" + srcName + " source.wav", renderStereoWith(spec, ids, src), int(sr));
  }
  std::printf("\n%d of %d within bounds.\n", within, n);
  return 0;
}
