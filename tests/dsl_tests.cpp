// M4 tests: patching syntax builds the same graphs as hand-built ones, arithmetic and modulation work,
// errors are reported at compile time, and the demo synths render cleanly without audio-thread allocations.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "alloc_tracker.hpp"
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
std::string fmt(double v) { char b[64]; std::snprintf(b, sizeof b, "%.6g", v); return b; }

constexpr double kSr = 48000.0;
constexpr int kMax = 256;

std::vector<std::vector<float>> renderPatch(dsl::Patch& p, int channels, int frames, std::vector<Event> ev = {},
                                            std::string* err = nullptr) {
  auto c = p.compile(kSr, kMax);
  if (!c.graph) { if (err) *err = c.error; return {}; }
  engine::Engine e;
  e.prepare(kSr, kMax, c.layout);
  e.setGraph(std::move(c.graph));
  return render::renderOffline(e, channels, frames, ev);
}

void testArithmetic() {
  dsl::Patch p;
  auto two = p.constant(2.f);
  p.output((two * 3.f + 1.f) / 2.f - 0.5f + (10.f - two) * 0.f + 1.f / two);  // 3.5 - 0.5 + 0 + 0.5 = 3.5
  auto out = renderPatch(p, 1, 64);
  check(!out.empty() && out[0][0] == 3.5f && out[0][63] == 3.5f, "arithmetic on signals and floats",
        out.empty() ? "compile failed" : fmt(out[0][0]));
}

void testMatchesHandBuiltGraph() {
  dsl::Patch p;
  p.output(p.saw(110.f) >> dsl::ladder(900.f, 0.5f, 1.5));
  auto viaDsl = renderPatch(p, 1, 8000);

  graph::GraphBuilder b;
  auto k = [&](float v) { return b.add<graph::ConstantNode>(v); };
  auto o = b.add<graph::OscillatorNode>(dsp::Waveform::Saw);
  b.connect(k(110.f), 0, o, 0); b.connect(k(0.5f), 0, o, 1);
  auto l = b.add<graph::LadderNode>(1, 1.5);
  b.connect(o, 0, l, 0); b.connect(k(900.f), 0, l, 1); b.connect(k(0.5f), 0, l, 2);
  b.setOutput(l);
  engine::Engine e;
  e.prepare(kSr, kMax, {});
  e.setGraph(b.compile(kSr, kMax).graph);
  auto direct = render::renderOffline(e, 1, 8000, {});
  check(!viaDsl.empty() && viaDsl[0] == direct[0], "DSL saw >> ladder == hand-built graph", "bit-exact over 8000 frames");
}

void testFanOutSharesNodes() {
  dsl::Patch p;
  auto s = p.saw(220.f);
  p.output(s + s);
  auto out = renderPatch(p, 1, 2000);
  dsl::Patch q;
  q.output(q.saw(220.f) * 2.f);
  auto ref = renderPatch(q, 1, 2000);
  check(!out.empty() && out[0] == ref[0], "reusing a signal fans out (s + s == 2s)", "bit-exact");
}

void testParamsAndMacrosThroughDsl() {
  dsl::Patch p;
  auto level = p.param("level", 0.f, 1.f, 0.25f, 0.f);
  auto m = p.param("macro", 0.f, 1.f, 0.f, 0.f);
  p.macro(m, {{level, 0.f, 0.5f, 1.f}});
  p.output(level + 0.f);
  auto out = renderPatch(p, 1, 400, {Event::param(100, 0, 0.5f), Event::param(200, 1, 1.f)});
  check(!out.empty() && out[0][99] == 0.25f && out[0][100] == 0.5f && out[0][200] == 1.f,
        "DSL params: events and macro reach the signal", out.empty() ? "?" : fmt(out[0][200]));
}

void testFmDepthZeroIsPlainSine() {
  dsl::Patch p;
  auto depth = p.param("depth", 0.f, 100.f, 0.f, 0.f);
  p.output(p.sine(440.f + p.sine(660.f) * depth));
  auto fm = renderPatch(p, 1, 4000);
  dsl::Patch q;
  q.output(q.sine(440.f));
  auto plain = renderPatch(q, 1, 4000);
  check(!fm.empty() && fm[0] == plain[0], "FM with depth 0 equals a plain sine", "bit-exact");
}

void testEnvelopeModulatesCutoff() {
  // Brighter while the envelope is high: compare high-frequency content early vs late in the note.
  dsl::Patch p;
  auto env = p.adsr(0.001, 0.15, 0.0, 0.1);
  p.output(p.saw(110.f) >> dsl::ladder(200.f + env * 6000.f, 0.f));
  auto out = renderPatch(p, 1, 24000, {Event::noteOn(0, 45)});
  auto hfEnergy = [&](int from, int to) {
    double e = 0;
    for (int i = from + 1; i < to; ++i) { double d = out[0][i] - out[0][i - 1]; e += d * d; }
    return e / (to - from);
  };
  const double early = hfEnergy(100, 2500), late = hfEnergy(20000, 23900);
  check(!out.empty() && early > 4 * late, "envelope opens the filter (audio-rate modulation)", fmt(early / late) + "x");
}

void testErrors() {
  {
    dsl::Patch p;
    auto stereo = p.saw(100.f) >> dsl::pan(0.f);
    auto six = p.constant(1.f);  // mono is fine with stereo...
    p.output(stereo * six);
    auto ok = p.compile(kSr, kMax);
    check(ok.graph != nullptr, "mono * stereo broadcasts", ok.error.empty() ? "ok" : ok.error);
  }
  {
    dsl::Patch p;
    auto stereo = p.saw(100.f) >> dsl::pan(0.f);
    p.output(stereo >> dsl::pan(0.f));
    auto r = p.compile(kSr, kMax);
    check(!r.graph && r.error.find("mono") != std::string::npos, "pan of stereo rejected", r.error);
  }
  {
    dsl::Patch a, b;
    a.output(a.saw(100.f) + b.saw(100.f));
    auto r = a.compile(kSr, kMax);
    check(!r.graph && r.error.find("different patch") != std::string::npos, "mixing patches rejected", r.error);
  }
  {
    dsl::Patch p;
    p.saw(100.f);
    auto r = p.compile(kSr, kMax);
    check(!r.graph && r.error == "no output set", "missing output rejected", r.error);
  }
}

void testPortedUnits() {
  // Reverb tail: sound continues after a short burst ends.
  dsl::Patch r;
  auto burst = r.noise(3) * r.adsr(0.001, 0.02, 0.0, 0.0, r.constant(1.f), r.metro(30.f));
  r.output(burst >> dsl::reverb(0.6f, 2.0f, 8000.f, 1.0f));
  auto ro = renderPatch(r, 2, 48000);
  double tail = 0;
  for (int i = 24000; i < 48000; ++i) tail = std::max(tail, double(std::fabs(ro[0][static_cast<size_t>(i)])));
  check(!ro.empty() && tail > 1e-3, "reverb: tail continues after the burst", "peak in tail " + fmt(tail));

  // Ducker: a loud sidechain pulls the music down.
  dsl::Patch d;
  auto kick = d.sine(60.f) * d.adsr(0.001, 0.15, 0.0, 0.0, d.constant(1.f), d.metro(120.f));
  d.output(d.saw(220.f) * 0.3f >> dsl::ducker(kick, -30.f, 8.f));
  auto dO = renderPatch(d, 1, 48000);
  double justAfter = 0, late = 0;
  for (int i = 100; i < 1200; ++i) justAfter = std::max(justAfter, double(std::fabs(dO[0][static_cast<size_t>(i)])));
  for (int i = 20000; i < 23000; ++i) late = std::max(late, double(std::fabs(dO[0][static_cast<size_t>(i)])));
  check(!dO.empty() && justAfter < late * 0.7, "ducker: music dips while the sidechain hits", fmt(justAfter) + " vs " + fmt(late));

  // Metro + stepper drive pitch: the sequence repeats every 4 steps.
  dsl::Patch s;
  s.output(s.stepper(s.metro(120.f, 4.0), {1.f, 2.f, 3.f, 4.f}) + 0.f);
  auto so = renderPatch(s, 1, 48000);
  check(!so.empty() && so[0][0] == 1.f && so[0][6000] == 2.f && so[0][18000] == 4.f && so[0][24000] == 1.f,
        "metro + stepper sequence (sixteenths at 120 bpm)", fmt(so[0][6000]) + ", " + fmt(so[0][24000]));
}

void testUtilities() {
  // Attack time set by a parameter (event before the note).
  dsl::Patch a;
  auto att = a.param("attack", 0.001f, 2.f, 0.5f, 0.f);
  a.output(a.adsr(att, 0.1, 1.0, 0.1) + 0.f);
  auto ao = renderPatch(a, 1, 48000, {Event::param(0, att.id, 0.1f), Event::noteOn(10, 60)});
  int peakAt = 0;
  while (peakAt < 48000 && ao[0][static_cast<size_t>(peakAt)] < 1.0f) ++peakAt;  // attack ends exactly at 1.0
  check(!ao.empty() && std::abs(peakAt - 10 - 4800) <= 3, "modulated attack time (0.5 s -> 0.1 s)", std::to_string(peakAt - 10) + " samples");

  // Changing sustain while a note is held glides instead of jumping.
  dsl::Patch s;
  auto sus = s.param("sustain", 0.f, 1.f, 0.2f, 0.f);
  s.output(s.adsr(0.005, 0.05, sus, 0.1) + 0.f);
  auto so = renderPatch(s, 1, 48000, {Event::noteOn(0, 60), Event::param(24000, sus.id, 0.8f)});
  float maxStep = 0.f;
  for (int i = 24000; i < 30000; ++i) maxStep = std::max(maxStep, std::fabs(so[0][static_cast<size_t>(i)] - so[0][static_cast<size_t>(i) - 1]));
  check(!so.empty() && maxStep < 0.01f && std::fabs(so[0][47999] - 0.8f) < 1e-3f, "sustain change while held glides (no click)",
        "max step " + fmt(maxStep) + ", final " + fmt(so[0][47999]));

  // Smoother: 63% after one time constant.
  dsl::Patch m;
  auto x = m.param("x", 0.f, 1.f, 0.f, 0.f);
  m.output(x >> dsl::smooth(0.01f));
  auto mo = renderPatch(m, 1, 2000, {Event::param(100, x.id, 1.f)});
  check(!mo.empty() && std::fabs(mo[0][100 + 479] - 0.632f) < 0.01f, "smooth(): 63% after one time constant", fmt(mo[0][579]));

  // Snap to scale (minor pentatonic 0,3,5,7,10): nearest note, ties go down.
  const float in[4] = {61.f, 62.f, 66.f, 68.6f}, want[4] = {60.f, 63.f, 65.f, 70.f};
  bool snapOk = true;
  std::string got;
  for (int k = 0; k < 4; ++k) {
    dsl::Patch q;
    q.output(q.snapToScale(q.constant(in[k]), {0, 3, 5, 7, 10}));
    auto qo = renderPatch(q, 1, 16);
    snapOk &= !qo.empty() && qo[0][5] == want[k];
    got += (qo.empty() ? std::string("?") : fmt(qo[0][5])) + " ";
  }
  check(snapOk, "snapToScale: 61->60, 62->63, 66->65 (tie down), 68.6->70", got);

  // Select by index (clamped).
  dsl::Patch c;
  auto idx = c.param("i", -5.f, 10.f, 0.f, 0.f);
  c.output(c.select(idx, {10.f, 20.f, 30.f}));
  auto co = renderPatch(c, 1, 400, {Event::param(100, idx.id, 2.f), Event::param(200, idx.id, 9.f), Event::param(300, idx.id, -3.f)});
  check(!co.empty() && co[0][50] == 10.f && co[0][150] == 30.f && co[0][250] == 30.f && co[0][350] == 10.f,
        "select: index picks inputs, clamped", fmt(co[0][150]) + ", " + fmt(co[0][350]));
}

void testDemoSynths() {
  for (const auto& d : demos::all()) {
    dsl::Patch p;
    d.build(p);
    auto c = p.compile(kSr, kMax);
    if (!c.graph) { check(false, "demo " + d.name, c.error); continue; }
    engine::Engine e;
    e.prepare(kSr, kMax, c.layout);
    e.setGraph(std::move(c.graph));
    auto ev = d.script(kSr);
    std::stable_sort(ev.begin(), ev.end(), [](const Event& a, const Event& b) { return a.frame < b.frame; });
    const int frames = static_cast<int>(kSr * d.seconds);
    std::vector<std::vector<float>> out(2, std::vector<float>(static_cast<size_t>(frames)));
    std::vector<Event> blockEvents;
    blockEvents.reserve(ev.size());
    size_t next = 0;
    g_audioAllocs = 0;  // buffers above are allocated up front; count only inside process()
    tl_audio = true;
    for (int off = 0; off < frames; off += kMax) {
      const int n = std::min(kMax, frames - off);
      blockEvents.clear();
      while (next < ev.size() && ev[next].frame < off + n) { Event x = ev[next++]; x.frame -= off; blockEvents.push_back(x); }
      float* ptrs[2] = {out[0].data() + off, out[1].data() + off};
      e.process(nullptr, 0, ptrs, 2, n, blockEvents.data(), static_cast<int>(blockEvents.size()));
    }
    tl_audio = false;
    double peak = 0, sum = 0;
    bool finite = true;
    for (const auto& ch : out)
      for (float v : ch) { finite &= std::isfinite(v); peak = std::max(peak, double(std::fabs(v))); sum += double(v) * v; }
    const double rms = std::sqrt(sum / (2.0 * frames));
    check(finite && peak < 1.0 && rms > 1e-3 && g_audioAllocs == 0, "demo " + d.name + " renders cleanly",
          "peak " + fmt(peak) + ", rms " + fmt(rms) + ", " + std::to_string(g_audioAllocs.load()) + " allocs");
  }
}

// ---- graph swaps carry running state --------------------------------------------------------------

using Build = std::function<void(dsl::Patch&)>;

// Left channel of: `a` for n1 frames (with `ev`), then a hot swap to `b` and n2 more frames.
std::vector<float> renderWithSwap(const Build& a, const Build& b, int n1, int n2, std::vector<Event> ev, bool carry) {
  dsl::Patch pa;
  a(pa);
  auto ca = pa.compile(kSr, kMax);
  engine::Engine e;
  e.prepare(kSr, kMax, ca.layout);
  e.setCarryState(carry);
  e.setGraph(std::move(ca.graph));
  auto first = render::renderOffline(e, 2, n1, ev);
  dsl::Patch pb;
  b(pb);
  e.setGraph(pb.compile(kSr, kMax).graph);  // adopted at the start of the next block, i.e. frame n1
  auto second = render::renderOffline(e, 2, n2, {});
  std::vector<float> out = first[0];
  out.insert(out.end(), second[0].begin(), second[0].end());
  return out;
}

std::vector<float> renderStraight(const Build& a, int frames, std::vector<Event> ev) {
  dsl::Patch p;
  a(p);
  return renderPatch(p, 2, frames, std::move(ev))[0];
}

double rmsOf(const std::vector<float>& x, size_t from, size_t to) {
  double s = 0;
  for (size_t i = from; i < to; ++i) s += double(x[i]) * x[i];
  return std::sqrt(s / double(to - from));
}

float maxStep(const std::vector<float>& x, size_t from, size_t to) {
  float m = 0.f;
  for (size_t i = from + 1; i < to; ++i) m = std::max(m, std::fabs(x[i] - x[i - 1]));
  return m;
}

void testSwapsCarryState() {
  const int n1 = 4096, n2 = 4096;

  // An identical patch swapped in continues exactly where the old one was: oscillator phase and filter memory.
  Build sawLadder = [](dsl::Patch& p) { p.output(p.saw(110.f) >> dsl::ladder(900.f, 0.6f, 1.5) >> dsl::pan(0.f)); };
  const auto straight = renderStraight(sawLadder, n1 + n2, {});
  const auto carried = renderWithSwap(sawLadder, sawLadder, n1, n2, {}, true);
  const auto fresh = renderWithSwap(sawLadder, sawLadder, n1, n2, {}, false);
  check(carried == straight, "swapping in an identical patch is seamless (phase and filter memory carried)", "bit-exact");
  check(fresh != straight, "with carrying off, the new graph starts from scratch", "differs");

  // Changed values take effect at the swap, without a jump.
  Build brighter = [](dsl::Patch& p) { p.output(p.saw(110.f) >> dsl::ladder(1300.f, 0.6f, 1.5) >> dsl::pan(0.f)); };
  const auto changed = renderWithSwap(sawLadder, brighter, n1, n2, {}, true);
  const float typical = maxStep(straight, 0, straight.size());
  const float atSwap = maxStep(changed, n1 - 64, n1 + 64);
  check(changed != straight && atSwap <= 1.05f * typical, "new values apply at the swap without a jump",
        "step at swap " + fmt(atSwap) + " vs largest step anywhere " + fmt(typical));

  // A held note keeps sounding through the swap.
  Build poly = [](dsl::Patch& p) {
    auto v = p.voices({4, dsl::VoiceMode::Poly, 1, 0.f}, [](dsl::Patch& q) {
      q.output(q.saw(q.pitch()) * q.adsr(0.005, 0.1, 0.7, 0.3) * 0.2f >> dsl::lowpass(2000.f, 0.7f));
    });
    p.output(v >> dsl::pan(0.f));
  };
  const std::vector<Event> held = {Event::noteOn(0, 57), Event::noteOn(0, 64)};
  const auto polyStraight = renderStraight(poly, n1 + n2, held);
  const auto polyCarried = renderWithSwap(poly, poly, n1, n2, held, true);
  const auto polyFresh = renderWithSwap(poly, poly, n1, n2, held, false);
  check(polyCarried == polyStraight && rmsOf(polyCarried, n1, n1 + n2) > 0.02,
        "held notes keep sounding through a swap", "rms after swap " + fmt(rmsOf(polyCarried, n1, n1 + n2)));
  check(rmsOf(polyFresh, n1 + 256, n1 + n2) < 1e-6, "without carrying, held notes are dropped at a swap", "silent");

  // A reverb tail keeps ringing after the swap.
  Build pluckVerb = [](dsl::Patch& p) {
    auto v = p.voices({2, dsl::VoiceMode::Poly, 1, 0.f}, [](dsl::Patch& q) {
      q.output(q.saw(q.pitch()) * q.adsr(0.002, 0.05, 0.0, 0.05) * 0.3f);
    });
    p.output(v >> dsl::pan(0.f) >> dsl::reverb(0.6f, 2.0f, 8000.f, 0.5f));
  };
  const std::vector<Event> pluck = {Event::noteOn(0, 60), Event::noteOff(1000, 60)};
  const int t1 = 24000, t2 = 6000;
  const auto verbStraight = renderStraight(pluckVerb, t1 + t2, pluck);
  const auto verbCarried = renderWithSwap(pluckVerb, pluckVerb, t1, t2, pluck, true);
  check(verbCarried == verbStraight && rmsOf(verbCarried, t1, t1 + t2) > 1e-3, "reverb tail rings on through a swap",
        "tail rms " + fmt(rmsOf(verbCarried, t1, t1 + t2)));
}

void testVoiceLatency() {
  dsl::Patch p;
  auto v = p.voices({4, dsl::VoiceMode::Poly, 1, 0.f}, [](dsl::Patch& q) {
    q.output(q.saw(q.pitch()) * q.adsr(0.01, 0.1, 0.7, 0.2) >> dsl::ladder(1500.f, 0.4f, 1.5, /*oversample=*/2));
  });
  p.output(v >> dsl::pan(0.f) >> dsl::brickwall(-1.f));
  auto c = p.compile(kSr, kMax);
  check(c.graph && c.graph->latency() == 31 + 71, "voices report their inner latency (2x ladder) plus a master brickwall",
        std::to_string(c.graph ? c.graph->latency() : -1) + " frames");
}

}  // namespace

int main() {
  testVoiceLatency();
  testSwapsCarryState();
  testArithmetic();
  testMatchesHandBuiltGraph();
  testFanOutSharesNodes();
  testParamsAndMacrosThroughDsl();
  testFmDepthZeroIsPlainSine();
  testEnvelopeModulatesCutoff();
  testErrors();
  testPortedUnits();
  testUtilities();
  testDemoSynths();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
