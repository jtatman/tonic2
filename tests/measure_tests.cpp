// Measurement bench tests, part 1: the measurements themselves, checked on systems with known answers.
#include <cmath>
#include <cstdio>
#include <complex>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tonic/analysis/measure.hpp"
#include "tonic/dsp/oversampling.hpp"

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
constexpr double kPi = 3.14159265358979323846;

DeviceFactory identity() { return [] { return Processor([](float x) { return x; }); }; }
DeviceFactory gain(float g) { return [g] { return Processor([g](float x) { return x * g; }); }; }
DeviceFactory onePole(double fc) {
  return [fc] {
    const double a = 1.0 - std::exp(-2.0 * kPi * fc / kSr);
    auto y = std::make_shared<double>(0.0);
    return Processor([a, y](float x) { *y += a * (x - *y); return static_cast<float>(*y); });
  };
}
DeviceFactory delayBy(int n) {
  return [n] {
    auto buf = std::make_shared<std::vector<float>>(static_cast<size_t>(n), 0.f);
    auto pos = std::make_shared<size_t>(0);
    return Processor([buf, pos](float x) {
      const float y = (*buf)[*pos];
      (*buf)[*pos] = x;
      *pos = (*pos + 1) % buf->size();
      return y;
    });
  };
}
DeviceFactory shaper(std::function<float(float)> f) { return [f] { return Processor(f); }; }

void testResponseAndPhase() {
  const auto flat = frequencyResponse(identity(), kSr);
  double worst = 0, worstPh = 0;
  for (const auto& p : flat) { worst = std::max(worst, std::fabs(p.gainDb)); worstPh = std::max(worstPh, std::fabs(p.phaseDeg)); }
  check(worst < 0.001 && worstPh < 0.01 && flat.size() > 50, "identity: flat response, zero phase, 20 Hz - 20 kHz",
        std::to_string(flat.size()) + " points, max " + fmt(worst) + " dB, " + fmt(worstPh) + " deg");
  const auto half = frequencyResponse(gain(0.5f), kSr);
  check(std::fabs(gainAt(half, 1000) + 6.0206) < 0.001, "gain 0.5 reads -6.02 dB", fmt(gainAt(half, 1000)));

  // One-pole y += a (x - y): H(z) = a / (1 - (1 - a) z^-1). Compare with the exact response at each point.
  const auto lp = frequencyResponse(onePole(1000.0), kSr, -12.0, 20.0, 20000.0, 24);
  const double a = 1.0 - std::exp(-2.0 * kPi * 1000.0 / kSr);
  double worstLp = 0;
  for (const auto& p : lp) {
    const double w = 2.0 * kPi * p.hz / kSr;
    const double mag = a / std::abs(std::complex<double>(1.0, 0.0) - (1.0 - a) * std::polar(1.0, -w));
    worstLp = std::max(worstLp, std::fabs(p.gainDb - ampToDb(mag)));
  }
  const double fc = cornerAbove(lp, 50.0, 3.0);
  check(worstLp < 0.001 && std::fabs(fc / 1000.0 - 1.0) < 0.05, "one-pole lowpass matches its exact response; -3 dB near 1 kHz",
        "max error " + fmt(worstLp) + " dB, corner " + fmt(fc) + " Hz");

  const auto d = frequencyResponse(delayBy(12), kSr, -12.0, 1000.0, 1000.0);
  const double expected = std::remainder(-360.0 * 1000.0 * 12.0 / kSr, 360.0);
  check(std::fabs(d[0].phaseDeg - expected) < 0.01 && std::fabs(d[0].gainDb) < 0.001, "12-frame delay: phase -90 deg at 1 kHz",
        fmt(d[0].phaseDeg) + " vs " + fmt(expected));
}

void testHarmonicsAndImd() {
  const auto clean = harmonics(identity(), kSr, 1000.0, -6.0);
  check(clean.thdPercent < 1e-4 && clean.thdnPercent < 1e-3 && std::fabs(clean.fundamentalDb + 6.0) < 0.001,
        "identity: no distortion", "THD " + fmt(clean.thdPercent) + " %, THD+N " + fmt(clean.thdnPercent) + " %");

  // x + 0.3 x^2 with A = 0.5: second harmonic = 0.3 * A / 2 = 0.075 of the fundamental (-22.50 dB), no odd.
  const auto asym = harmonics(shaper([](float x) { return x + 0.3f * x * x; }), kSr, 1000.0, ampToDb(0.5));
  check(!asym.harmonicDb.empty() && std::fabs(asym.harmonicDb[0] - ampToDb(0.075)) < 0.05 && asym.evenOddDb > 60.0,
        "x + 0.3x^2: 2nd harmonic -22.50 dB, even-only", "H2 " + fmt(asym.harmonicDb[0]) + " dB, even/odd " + fmt(asym.evenOddDb) + " dB");

  const auto sym = harmonics(shaper([](float x) { return std::tanh(4.f * x); }), kSr, 1000.0, 0.0);
  check(sym.evenOddDb < -60.0 && sym.thdPercent > 10.0, "tanh(4x) at 0 dBFS: odd-only, heavy THD",
        "THD " + fmt(sym.thdPercent) + " %, even/odd " + fmt(sym.evenOddDb) + " dB");

  const auto sweep = thdSweep(shaper([](float x) { return std::tanh(2.f * x) / 2.f; }), kSr, {-30.0, -12.0, 0.0});
  check(sweep.size() == 3 && sweep[0].thdPercent < sweep[1].thdPercent && sweep[1].thdPercent < sweep[2].thdPercent,
        "THD rises with level through a soft clipper", fmt(sweep[0].thdPercent) + " < " + fmt(sweep[1].thdPercent) + " < " + fmt(sweep[2].thdPercent) + " %");

  const double imdClean = smpteImd(identity(), kSr), imdQuad = smpteImd(shaper([](float x) { return x + 0.2f * x * x; }), kSr);
  check(imdClean < 1e-3 && imdQuad > 1.0, "SMPTE IMD: ~0 for identity, clear for a quadratic", fmt(imdClean) + " % / " + fmt(imdQuad) + " %");
}

void testLatencyCurveAndTiming() {
  check(impulseLatency(delayBy(71), kSr) == 71 && impulseLatency(identity(), kSr) == 0, "impulse latency", "71 and 0 frames");

  const auto curve = staticCurve(gain(0.25f), kSr, {-40.0, -20.0, 0.0});
  bool ok = true;
  for (const auto& p : curve) ok &= std::fabs(p.outDb - (p.inDb - 12.0412)) < 0.01;
  check(ok, "static curve of a fixed gain is a -12 dB line", fmt(curve[1].outDb));

  // A gain that, in dB, falls exponentially to -6 dB with tau = 20 ms when the step comes (0.5 s) and
  // returns with tau = 100 ms when it ends (1.5 s): attack63 = 20 ms, release63 = 100 ms.
  DeviceFactory ramp = [] {
    auto n = std::make_shared<long long>(0);
    return Processor([n](float x) {
      const double t = double((*n)++) / kSr;
      double db = 0.0;
      if (t >= 0.5 && t < 1.5) db = -6.0 * (1.0 - std::exp(-(t - 0.5) / 0.020));
      else if (t >= 1.5) db = -6.0 * (1.0 - std::exp(-1.0 / 0.020)) * std::exp(-(t - 1.5) / 0.100);
      return static_cast<float>(x * dbToAmp(db));
    });
  };
  const auto tm = envelopeTimes(ramp, kSr);
  check(std::fabs(tm.attack63Ms - 20.0) < 1.5 && std::fabs(tm.release63Ms - 100.0) < 1.5 && std::fabs(tm.reductionDb - 6.0) < 0.1,
        "attack / release times of a known gain envelope", fmt(tm.attack63Ms) + " / " + fmt(tm.release63Ms) + " ms, " + fmt(tm.reductionDb) + " dB");
}

void testReverbNoiseAliasing() {
  // Impulse response = noise * exp decay with RT60 = 1.2 s (the device assumes an impulse at frame 0).
  DeviceFactory verb = [] {
    auto n = std::make_shared<long long>(0);
    auto s = std::make_shared<uint32_t>(99u);
    auto first = std::make_shared<float>(0.f);
    return Processor([n, s, first](float x) {
      if (*n == 0) *first = x;
      *s = *s * 1664525u + 1013904223u;
      const double noise = (double(*s >> 8) / 16777216.0) * 2.0 - 1.0;
      const double env = std::pow(10.0, -3.0 * double((*n)++) / kSr / 1.2);  // -60 dB at 1.2 s
      return static_cast<float>(*first * noise * env);
    });
  };
  const double t60 = rt60(verb, kSr, 4.0);
  check(std::fabs(t60 / 1.2 - 1.0) < 0.03, "RT60 of an exponential noise decay (1.2 s)", fmt(t60) + " s");

  DeviceFactory hiss = [] {
    auto s = std::make_shared<uint32_t>(7u);
    return Processor([s](float x) {
      *s = *s * 1664525u + 1013904223u;
      const double u = (double(*s >> 8) / 16777216.0) * 2.0 - 1.0;  // uniform: RMS = 1/sqrt(3)
      return static_cast<float>(x + u * dbToAmp(-60.0) * std::sqrt(3.0));
    });
  };
  const double nf = noiseFloorDb(hiss, kSr);
  check(std::fabs(nf + 60.0) < 0.2, "noise floor of -60 dBFS RMS noise", fmt(nf) + " dBFS");

  auto clip = [](float x) { return std::clamp(3.f * x, -1.f, 1.f); };
  const double aClean = aliasingDb(identity(), kSr), aNaive = aliasingDb(shaper(clip), kSr);
  DeviceFactory oversampled = [clip] {
    auto os = std::make_shared<dsp::Oversampler>();
    os->prepare(4);
    return Processor([os, clip](float x) {
      float buf[4];
      os->up(x, buf);
      for (float& v : buf) v = clip(v);
      return os->down(buf);
    });
  };
  const double aOs = aliasingDb(oversampled, kSr);
  check(aClean < -150.0 && aNaive > -40.0 && aOs < aNaive - 10.0, "aliasing: none for identity; hard clip folds back; 4x oversampling cuts it",
        fmt(aClean) + " / " + fmt(aNaive) + " / " + fmt(aOs) + " dB");
}

}  // namespace

int main() {
  testResponseAndPhase();
  testHarmonicsAndImd();
  testLatencyCurveAndTiming();
  testReverbNoiseAliasing();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
