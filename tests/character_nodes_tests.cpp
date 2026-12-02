// M12: the character blocks as graph nodes and DSL calls (graph/character_nodes.hpp, dsl/character.hpp).
// Each call renders; settings reach the right kernel setter (DSL output equals the kernel run by hand);
// latency is reported; graph swaps carry the blocks' running state.
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "tonic/dsl/character.hpp"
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

using Chain = std::function<dsl::Signal(dsl::Signal)>;

void build(dsl::Patch& p, const Chain& chain) { p.output(chain(p.saw(110.f) * 0.5f)); }

std::vector<std::vector<float>> render(const Chain& chain, int frames, int* latency = nullptr, std::string* err = nullptr) {
  dsl::Patch p;
  build(p, chain);
  auto c = p.compile(kSr, kMax);
  if (!c.graph) { if (err) *err = c.error; return {}; }
  if (latency) *latency = c.graph->latency();
  engine::Engine e;
  e.prepare(kSr, kMax, c.layout);
  e.setGraph(std::move(c.graph));
  return render::renderOffline(e, 2, frames, {});
}

void testEveryCallRenders() {
  using SC = dsl::SaturationCurve;
  const std::vector<std::pair<std::string, Chain>> calls = {
      {"saturate tanh", [](dsl::Signal s) { return s >> dsl::saturate(SC::Tanh, 4.f); }},
      {"saturate diode 2x", [](dsl::Signal s) { return s >> dsl::saturate(SC::Diode, 3.f, 1.5f, 2); }},
      {"transformer", [](dsl::Signal s) { return s >> dsl::transformer(4.f, 40.f); }},
      {"tape", [](dsl::Signal s) { return s >> dsl::tape(3.f); }},
      {"diodeLadder", [](dsl::Signal s) { return s >> dsl::diodeLadder(800.f, 0.7f); }},
      {"sallenKey", [](dsl::Signal s) { return s >> dsl::sallenKey(800.f, 0.8f); }},
      {"passiveEq", [](dsl::Signal s) { return s >> dsl::passiveEq(60.f, 8.f, 4.f, 8000.f, 5.f); }},
      {"vcaComp", [](dsl::Signal s) { return s >> dsl::vcaComp(-24.f, 4.f); }},
      {"optoComp", [](dsl::Signal s) { return s >> dsl::optoComp(-24.f, 2.f); }},
      {"fetComp", [](dsl::Signal s) { return s >> dsl::fetComp(-24.f); }},
      {"variMu", [](dsl::Signal s) { return s >> dsl::variMu(-24.f); }},
      {"bbdChorus", [](dsl::Signal s) { return s >> dsl::bbdChorus(1.f); }},
      {"bbdEcho", [](dsl::Signal s) { return s >> dsl::bbdEcho(0.2f, 0.4f, 0.5f); }},
      {"tapeEcho", [](dsl::Signal s) { return s >> dsl::tapeEcho(0.2f, 0.4f, 0.5f); }},
      {"spring", [](dsl::Signal s) { return s >> dsl::spring(2.f, 0.5f); }},
  };
  for (const auto& [name, chain] : calls) {
    std::string err;
    const auto out = render(chain, 24000, nullptr, &err);
    bool finite = !out.empty();
    double s = 0;
    if (finite)
      for (float v : out[0]) { finite &= std::isfinite(v); s += double(v) * v; }
    const double rms = finite ? std::sqrt(s / 24000.0) : 0.0;
    check(finite && rms > 1e-3, "dsl::" + name + " compiles and renders", err.empty() ? "rms " + fmt(rms) : err);
  }
}

// DSL output against the kernel run by hand on the same (graph-rendered) saw: proves each setting port
// reaches the intended setter.
template <class Run>
void sameAsKernel(const std::string& name, const Chain& chain, Run run) {
  const auto raw = render([](dsl::Signal s) { return s; }, 12000)[0];
  const auto viaDsl = render(chain, 12000)[0];
  double worst = 0;
  for (size_t i = 0; i < raw.size(); ++i) worst = std::max(worst, std::fabs(double(viaDsl[i]) - run(raw[i])));
  check(worst < 1e-6, "dsl::" + name + " = the kernel with the same settings", "max diff " + fmt(worst));
}

void testWiring() {
  {
    dsp::DiodeLadder k; k.prepare(kSr); k.setCutoff(800); k.setResonance(0.7);
    sameAsKernel("diodeLadder", [](dsl::Signal s) { return s >> dsl::diodeLadder(800.f, 0.7f); }, [&](float x) { return k.process(x); });
  }
  {
    dsp::PassiveEq k; k.prepare(kSr); k.setLow(70, 8, 4); k.setHighBoost(9000, 5, 1.5); k.setHighAtten(15000, 3);
    sameAsKernel("passiveEq", [](dsl::Signal s) { return s >> dsl::passiveEq(70.f, 8.f, 4.f, 9000.f, 5.f, 1.5f, 15000.f, 3.f); },
                 [&](float x) { return k.process(x); });
  }
  {
    dsp::FetCompressor k; k.prepare(kSr); k.setThreshold(-26); k.setRatio(8); k.setAttack(0.0005); k.setRelease(0.2); k.setMakeup(3); k.setColour(0.8);
    sameAsKernel("fetComp", [](dsl::Signal s) { return s >> dsl::fetComp(-26.f, 8.f, 0.0005f, 0.2f, 3.f, 0.8f); },
                 [&](float x) { return k.process(x); });
  }
  {
    dsp::TapeDelay k; k.prepare(kSr, 2.0); k.setTime(0.25f); k.setFeedback(0.5f); k.setDrive(2.0f); k.setWow(0.002f, 0.6); k.setFlutter(0.0005f, 7.0);
    sameAsKernel("tapeEcho", [](dsl::Signal s) { return s >> dsl::tapeEcho(0.25f, 0.5f, 1.f, 2.f, 0.002f); },
                 [&](float x) { return k.process(x); });
  }
}

void testLatency() {
  int lat = -1;
  render([](dsl::Signal s) { return s >> dsl::saturate(dsl::SaturationCurve::Tanh, 2.f, 0.f, 2); }, 256, &lat);
  dsp::Saturator k; k.prepare(kSr); k.setOversampling(2);
  int latTape = -1;
  render([](dsl::Signal s) { return s >> dsl::tape(2.f); }, 256, &latTape);
  dsp::TapeStage t; t.prepare(kSr);
  check(lat == int(std::lround(k.latency())) && latTape == int(std::lround(t.latency())) && lat > 0,
        "oversampled saturation and the tape stage report their latency", std::to_string(lat) + " / " + std::to_string(latTape) + " frames");
}

void testSwapCarries() {
  const Chain chain = [](dsl::Signal s) {
    return s >> dsl::sallenKey(900.f, 0.6f) >> dsl::bbdChorus(1.f) >> dsl::tapeEcho(0.1f, 0.5f, 0.5f) >> dsl::spring(2.f, 0.4f) >>
           dsl::optoComp(-24.f, 2.f);
  };
  const int n1 = 8192, n2 = 8192;
  dsl::Patch pa;
  build(pa, chain);
  auto ca = pa.compile(kSr, kMax);
  engine::Engine e;
  e.prepare(kSr, kMax, ca.layout);
  e.setGraph(std::move(ca.graph));
  auto first = render::renderOffline(e, 2, n1, {});
  dsl::Patch pb;
  build(pb, chain);
  e.setGraph(pb.compile(kSr, kMax).graph);
  auto second = render::renderOffline(e, 2, n2, {});
  const auto straight = render(chain, n1 + n2);
  double worst = 0;
  for (int i = 0; i < n2; ++i) worst = std::max(worst, std::fabs(double(second[0][size_t(i)]) - straight[0][size_t(n1 + i)]));
  check(worst < 1e-6, "a swap to the same patch continues filters, chorus, tape, spring and compressor exactly",
        "max diff " + fmt(worst));
}

}  // namespace

int main() {
  testEveryCallRenders();
  testWiring();
  testLatency();
  testSwapCarries();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
