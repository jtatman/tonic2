// M14 variations: parameter-space operations (engine/variations.hpp) and measured variants that stay within
// bounds of the source's sound (analysis/variations.hpp).
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "demo_synths.hpp"
#include "tonic/analysis/variations.hpp"
#include "tonic/engine/preset.hpp"
#include "tonic/ui/surface.hpp"

using namespace tonic;
using namespace tonic::analysis;

namespace {

int failures = 0;
void check(bool ok, const std::string& name, const std::string& detail) {
  std::printf("[%s] %s  (%s)\n", ok ? "PASS" : "FAIL", name.c_str(), detail.c_str());
  if (!ok) ++failures;
}
std::string fmt(double v) { char b[64]; std::snprintf(b, sizeof b, "%.4g", v); return b; }
constexpr double kSr = 48000.0;

demos::Demo vintageDemo() {
  for (const auto& d : demos::all()) if (d.name == "vintage") return d;
  return {};
}

std::vector<float> preset(const engine::Layout& layout, const char* file) {
  std::ifstream f(std::string(TONIC2_PRESET_DIR) + "/vintage/" + file, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return engine::presetFromJson(ss.str(), layout).values;
}

void testParameterSpace(const engine::Layout& L) {
  bool same = true;
  for (const auto& p : L.params)
    for (float t : {0.f, 0.13f, 0.5f, 0.87f, 1.f}) {
      const float v = ui::fromNormalized(p, t);
      same &= std::fabs(engine::normalized(p, v) - ui::toNormalized(p, v)) < 1e-6f &&
              std::fabs(engine::denormalized(p, t) - v) <= 1e-5f * std::max(1.f, std::fabs(v));
    }
  check(same, "normalised coordinates are the UI knobs' (linear, or log for log parameters)", std::to_string(L.params.size()) + " params");

  std::vector<float> src;
  for (const auto& p : L.params) src.push_back(p.def);
  const auto locks = engine::defaultLocks(L);
  const auto a = engine::mutate(L, src, 0.2, 42, locks), b = engine::mutate(L, src, 0.2, 42, locks), c = engine::mutate(L, src, 0.2, 43, locks);
  const int level = paramId(L, "level");
  check(a == b && a != c && a[size_t(level)] == src[size_t(level)], "mutate: same seed same variant, other seed different, level locked",
        "max move " + fmt(engine::maxNormalizedChange(L, src, a)));

  const auto vb = preset(L, "brass_stab.json"), va = preset(L, "velvet_pad.json");
  const auto m0 = engine::morph(L, va, vb, 0.0), m1 = engine::morph(L, va, vb, 1.0), mh = engine::morph(L, va, vb, 0.5);
  const int cut = paramId(L, "cutoff");
  const double geo = std::sqrt(double(va[size_t(cut)]) * double(vb[size_t(cut)]));
  check(engine::maxNormalizedChange(L, m0, va) < 1e-6 && engine::maxNormalizedChange(L, m1, vb) < 1e-6 &&
            std::fabs(mh[size_t(cut)] / geo - 1.0) < 1e-4,
        "morph: t 0 and 1 are the endpoints; a log parameter (cutoff) meets at the geometric mean",
        fmt(va[size_t(cut)]) + " / " + fmt(vb[size_t(cut)]) + " Hz -> " + fmt(mh[size_t(cut)]) + " Hz");

  const auto child = engine::breed(L, va, vb, 7, 0.0);
  bool fromParents = true;
  int fromB = 0;
  for (size_t i = 0; i < child.size(); ++i) {
    fromParents &= child[i] == va[i] || child[i] == vb[i];
    fromB += child[i] == vb[i] && vb[i] != va[i];
  }
  check(fromParents && fromB > 0, "breed (no mutation): every parameter comes from one parent, some from each", std::to_string(fromB) + " from the second");

  auto lockCut = engine::lockByName(L, {"cutoff", "resonance"});
  const auto r = engine::resampleUnlocked(L, va, lockCut, 9);
  check(r[size_t(cut)] == va[size_t(cut)] && r[size_t(paramId(L, "resonance"))] == va[size_t(paramId(L, "resonance"))] &&
            engine::maxNormalizedChange(L, va, r) > 0.2,
        "inpaint draw keeps locked parameters and moves the rest", "max move " + fmt(engine::maxNormalizedChange(L, va, r)));
}

void testMeasured(const engine::Layout& L) {
  const auto demo = vintageDemo();
  const auto spec = presetSpec(demo.build, demo.script(kSr), 2.0, kSr);
  const auto va = preset(L, "velvet_pad.json"), vb = preset(L, "brass_stab.json");
  const auto f1 = measurePreset(spec, va), f2 = measurePreset(spec, va);
  check(boundsRatio(f1, f2, {}).ratio == 0.0, "rendering is deterministic: the source is 0 from itself", "ok");

  VaryOptions o;
  o.count = 5;
  o.seed = 11;
  const auto vs = vary(spec, L, va, o);
  bool ok = vs.size() == 5;
  double worst = 0, moved = 1;
  for (const auto& v : vs) {
    const double again = boundsRatio(f1, measurePreset(spec, v.values), {}).ratio;  // re-measured independently
    ok &= v.within && again <= 1.0;
    worst = std::max(worst, again);
    moved = std::min(moved, engine::maxNormalizedChange(L, va, v.values));
  }
  check(ok && moved >= o.minChange, "vary: 5 variants, each re-measured inside every bound, each a real change",
        "worst ratio " + fmt(worst) + ", smallest max move " + fmt(moved));

  // The filter means something: a preset pushed to the extremes is far outside the source's bounds.
  std::vector<float> extreme = va;
  for (size_t i = 0; i < extreme.size(); ++i)
    if (L.params[i].name != "level") extreme[i] = engine::denormalized(L.params[i], engine::normalized(L.params[i], va[i]) < 0.5f ? 1.f : 0.f);
  const auto fe = measurePreset(spec, extreme);
  check(boundsRatio(f1, fe, {}).ratio > 2.0, "an extreme variant is rejected by the bounds", "ratio " + fmt(boundsRatio(f1, fe, {}).ratio) + " (" +
                                                                                           boundsRatio(f1, fe, {}).worst + ")");

  const auto locks = engine::lockByName(L, {"cutoff", "resonance", "level"});
  bool inOk = true;
  std::string d;
  for (uint64_t s : {3ull, 4ull}) {
    const auto v = inpaint(spec, L, va, locks, s);
    inOk &= v.within && v.values[size_t(paramId(L, "cutoff"))] == va[size_t(paramId(L, "cutoff"))] &&
            v.values[size_t(paramId(L, "resonance"))] == va[size_t(paramId(L, "resonance"))];
    d += "ratio " + fmt(v.check.ratio) + " move " + fmt(engine::maxNormalizedChange(L, va, v.values)) + " (" + std::to_string(v.renders) + " renders); ";
  }
  check(inOk, "inpaint: locked parameters kept, the redrawn rest repaired back inside the bounds", d);

  const auto fb = measurePreset(spec, vb);
  const auto mid = morphMeasured(spec, L, va, vb, 0.5, f1, fb);
  const auto child = breedMeasured(spec, L, va, vb, 5, f1, fb);
  check(mid.within && child.within, "morph midpoint and a bred child stay inside the hull of both parents",
        "morph " + fmt(mid.check.ratio) + ", breed " + fmt(child.check.ratio));
}

}  // namespace

int main() {
  const auto L = layoutOf(vintageDemo().build, kSr);
  testParameterSpace(L);
  testMeasured(L);
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
