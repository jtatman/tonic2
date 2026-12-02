// Audio-input patches (Patch::audioIn) and the console strip effect (examples/demo_synths.hpp consoleStrip).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "demo_synths.hpp"
#include "tonic/render/offline.hpp"

using namespace tonic;
using engine::Event;

namespace {

int failures = 0;
void check(bool ok, const std::string& name, const std::string& detail) {
  std::printf("[%s] %s  (%s)\n", ok ? "PASS" : "FAIL", name.c_str(), detail.c_str());
  if (!ok) ++failures;
}
std::string fmt(double v) { char b[64]; std::snprintf(b, sizeof b, "%.4g", v); return b; }
constexpr double kSr = 48000.0;
constexpr int kMax = 256;

std::vector<std::vector<float>> tone(int frames, double hz, float amp, float rightScale = 1.f) {
  std::vector<std::vector<float>> in(2, std::vector<float>(static_cast<size_t>(frames)));
  for (int i = 0; i < frames; ++i) {
    in[0][size_t(i)] = amp * static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz * i / kSr));
    in[1][size_t(i)] = rightScale * in[0][size_t(i)];
  }
  return in;
}

std::vector<std::vector<float>> run(dsl::Patch& p, const std::vector<std::vector<float>>& in, std::vector<Event> ev = {},
                                    int* latency = nullptr, std::string* err = nullptr) {
  auto c = p.compile(kSr, kMax);
  if (!c.graph) { if (err) *err = c.error; return {}; }
  if (latency) *latency = c.graph->latency();
  engine::Engine e;
  e.prepare(kSr, kMax, c.layout);
  e.setGraph(std::move(c.graph));
  return render::renderOffline(e, 2, static_cast<int>(in[0].size()), ev, 256, &in);
}

double rms(const std::vector<float>& x, size_t from) {
  double s = 0;
  for (size_t i = from; i < x.size(); ++i) s += double(x[i]) * x[i];
  return std::sqrt(s / double(x.size() - from));
}

int paramId(const char* name) {
  dsl::Patch p;
  demos::consoleStrip(p);
  const auto c = p.compile(kSr, kMax);
  for (size_t i = 0; i < c.layout.params.size(); ++i)
    if (c.layout.params[i].name == name) return static_cast<int>(i);
  return -1;
}

void testAudioIn() {
  const auto in = tone(3000, 440.0, 0.5f, -0.25f);
  {
    dsl::Patch p;
    p.output(p.audioIn(2));
    const auto out = run(p, in);
    bool same = !out.empty();
    for (int c = 0; same && c < 2; ++c) same = out[size_t(c)] == in[size_t(c)];
    check(same, "audioIn(2) passed to the output is the input, bit for bit", "2 channels, 3000 frames");
  }
  {
    dsl::Patch p;
    auto left = p.audioIn(1), right = p.audioIn(1);  // consecutive buses take consecutive host channels
    p.output((right * 2.f) >> dsl::pan(0.f));
    const auto out = run(p, in);
    // pan(0) is equal-power: centre gain 1/sqrt 2 per side.
    const double expect = 2.0 * 0.25 * 0.5 / std::sqrt(2.0);
    (void)left;
    check(!out.empty() && std::fabs(rms(out[0], 0) * std::sqrt(2.0) - expect) < 1e-3,
          "a second audioIn(1) reads the next host channel (the right one)", "peak-equivalent " + fmt(rms(out[0], 0) * std::sqrt(2.0)));
  }
  {
    dsl::Patch p;
    std::string err;
    p.output(p.voices({2, dsl::VoiceMode::Poly, 1, 0.f}, [](dsl::Patch& v) { v.output(v.audioIn(1)); }));
    run(p, in, {}, nullptr, &err);
    check(err.find("audioIn") != std::string::npos, "audioIn inside voices is a compile error", err);
  }
}

void testStrip() {
  const int frames = int(kSr * 1.5);
  const auto in = tone(frames, 220.0, 0.25f);
  int lat = -1;
  dsl::Patch p;
  demos::consoleStrip(p);
  const auto out = run(p, in, {}, &lat);
  bool finite = !out.empty();
  for (const auto& ch : out) for (float v : ch) finite &= std::isfinite(v);
  const double gainDb = 20.0 * std::log10(rms(out[0], size_t(kSr * 0.5)) / rms(in[0], size_t(kSr * 0.5)));
  check(finite && std::fabs(gainDb) < 6.0 && lat == 31, "strip at its defaults: finite, level within 6 dB, latency 31 (tape at 2x)",
        "gain " + fmt(gainDb) + " dB, latency " + std::to_string(lat));

  {
    dsl::Patch s;
    demos::consoleStrip(s);
    const auto silent = run(s, tone(4800, 220.0, 0.f));
    double peak = 0;
    for (float v : silent[0]) peak = std::max(peak, double(std::fabs(v)));
    check(peak == 0.0, "silence in, silence out", "peak " + fmt(peak));
  }

  // Threshold and character reach the compressors; mix 0 bypasses them.
  const int thr = paramId("threshold"), mix = paramId("mix"), character = paramId("character");
  auto level = [&](float threshold, float mixV, float characterV) {
    dsl::Patch s;
    demos::consoleStrip(s);
    const auto o = run(s, in, {Event::param(0, thr, threshold), Event::param(0, mix, mixV), Event::param(0, character, characterV)});
    return 20.0 * std::log10(rms(o[0], size_t(kSr * 0.7)));
  };
  std::string detail;
  bool deeper = true;
  for (float ch : {0.f, 1.f, 2.f, 3.f}) {
    const double light = level(0.f, 1.f, ch), heavy = level(-40.f, 1.f, ch);
    deeper &= heavy < light - 3.0;
    detail += "char " + fmt(ch) + ": " + fmt(light - heavy) + " dB; ";
  }
  check(deeper, "each compressor (opto, FET, VCA, vari-mu) reduces more at a lower threshold", detail);
  const double dry0 = level(0.f, 0.f, 1.f), dry40 = level(-40.f, 0.f, 1.f);
  check(std::fabs(dry0 - dry40) < 1e-6, "mix 0 bypasses the compressor", fmt(dry0) + " / " + fmt(dry40) + " dBFS");
}

}  // namespace

int main() {
  testAudioIn();
  testStrip();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
