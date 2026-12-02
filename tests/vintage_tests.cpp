// M11 vintage dynamics and time effects against their stated maths (tonic/dsp/vintage_dynamics.hpp,
// tonic/dsp/vintage_time.hpp), plus the BBD chorus A/B against the mausynth-rebuild chorus.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "tonic/analysis/devices.hpp"

using namespace tonic::analysis;

namespace {

int failures = 0;
void check(bool ok, const std::string& name, const std::string& detail) {
  std::printf("[%s] %s  (%s)\n", ok ? "PASS" : "FAIL", name.c_str(), detail.c_str());
  if (!ok) ++failures;
}
std::string fmt(double v) { char b[64]; std::snprintf(b, sizeof b, "%.4g", v); return b; }
constexpr double kSr = 48000.0, kPi = 3.14159265358979323846;

std::vector<BenchDevice> g_devices;
const BenchDevice& dev(const std::string& name) {
  for (const auto& d : g_devices) if (d.name == name) return d;
  std::printf("missing device %s\n", name.c_str());
  std::exit(1);
}

// Gain-reduction trajectory of a kernel for a 1 kHz tone stepping -40 -> -6 dBFS for `hold` s, then back.
// Returns ms from the step (up or down) to `fraction` of the change, read from the kernel's own reduction.
template <class K>
double stepTime(K k, double hold, bool release, double fraction) {
  const size_t pre = size_t(0.3 * kSr), up = size_t(hold * kSr), total = pre + up + size_t(5.0 * kSr);
  std::vector<double> r(total);
  for (size_t i = 0; i < total; ++i) {
    const double a = (i >= pre && i < pre + up) ? 0.5 : 0.01;
    k.process(static_cast<float>(a * std::sin(2.0 * kPi * 1000.0 * double(i) / kSr)));
    r[i] = k.gainReductionDb();
  }
  const size_t from = release ? pre + up : pre;
  const double start = r[from - 1], end = release ? r.back() : r[pre + up - 1];
  const double level = start + fraction * (end - start);
  for (size_t i = from; i < total; ++i)
    if (release ? r[i] <= level : r[i] >= level) return double(i - from) * 1000.0 / kSr;
  return -1.0;
}

void testCompressors() {
  // VCA: RMS detection, so a sine of peak P is at P - 3.01 dB.
  {
    const std::vector<double> lv = {-30.0, -12.0, -6.0, 0.0};
    const auto c = staticCurve(dev("vca-comp").make, kSr, lv);
    double worst = 0;
    for (size_t i = 0; i < lv.size(); ++i) {
      const double pred = lv[i] - tonic::dsp::overToReduction(lv[i] - 3.0103 + 20.0, 4.0, 0.0);
      worst = std::max(worst, std::fabs(c[i].outDb - pred));
    }
    check(worst < 0.3, "VCA: reduction (L_rms - T)(1 - 1/R) with L_rms = peak - 3.01 dB", "max error " + fmt(worst) + " dB");
  }
  // Opto: feedback static slope 1 / (1 + S).
  {
    const auto c = staticCurve(dev("opto-comp").make, kSr, {-6.0, 0.0}, 1000.0, 3.0);
    const double slope = (c[1].outDb - c[0].outDb) / 6.0;
    check(std::fabs(slope - 1.0 / 3.0) < 0.03, "opto (feedback): static slope 1 / (1 + S) = 1/3", fmt(slope));
    tonic::dsp::OptoCompressor o;
    o.prepare(kSr);
    o.setThreshold(-20);
    o.setPeakReduction(2);
    const double s90 = stepTime(o, 0.05, true, 0.9), l50 = stepTime(o, 3.0, true, 0.5), l90 = stepTime(o, 3.0, true, 0.9);
    check(s90 < 250.0 && l50 < 250.0 && l90 > 1000.0,
          "opto: program-dependent release (a 50 ms burst releases fast; a 3 s hold releases in two stages)",
          "90 %: " + fmt(s90) + " ms after 50 ms; after 3 s: 50 % in " + fmt(l50) + " ms, 90 % in " + fmt(l90) + " ms");
  }
  // FET: fast attack; H2 / H1 = d (1 - g) g A / 2 at a held gain reduction.
  {
    tonic::dsp::FetCompressor f;
    f.prepare(kSr);
    f.setThreshold(-20); f.setRatio(4); f.setAttack(200e-6); f.setRelease(0.1);
    const double att = stepTime(f, 0.5, false, 0.632), rel = stepTime(f, 0.5, true, 0.632);
    check(att > 0.2 && att < 0.2 + 0.25 && std::fabs(rel / 100.2 - 1.0) < 0.05,
          "FET ballistics: attack 63 % at 200 us after the tone's first peak (<= 0.25 ms in), release at tau_R + tau_A",
          fmt(att) + " ms, " + fmt(rel) + " ms");
    const double A = 0.5, R = tonic::dsp::overToReduction(-6.0 + 20.0, 4.0, 6.0), g = std::pow(10.0, -R / 20.0);
    const double pred = 20.0 * std::log10(0.5 * (1.0 - g) * g * A / 2.0);
    const auto h = harmonics(dev("fet-comp").make, kSr, 1000.0, -6.0, 5, 0.5);
    const auto quiet = harmonics(dev("fet-comp").make, kSr, 1000.0, -40.0, 5, 0.5);
    check(std::fabs(h.harmonicDb[0] - pred) < 1.0 && quiet.thdPercent < 0.001,
          "FET colour: H2 / H1 = d (1 - g) g A / 2 at 10.5 dB reduction; clean without reduction",
          fmt(h.harmonicDb[0]) + " dB vs " + fmt(pred) + "; THD at -40 dBFS " + fmt(quiet.thdPercent) + " %");
  }
  // Vari-mu: reduction K (a - a_T); the ratio keeps rising with level.
  {
    const std::vector<double> lv = {-12.0, -6.0, 0.0};
    const auto c = staticCurve(dev("varimu-comp").make, kSr, lv);
    double worst = 0;
    for (size_t i = 0; i < lv.size(); ++i) {
      const double pred = lv[i] - 20.0 * (std::pow(10.0, lv[i] / 20.0) - 0.1);
      worst = std::max(worst, std::fabs(c[i].outDb - pred));
    }
    const double s1 = (c[1].outDb - c[0].outDb) / 6.0, s2 = (c[2].outDb - c[1].outDb) / 6.0;
    check(worst < 0.3 && s2 < s1, "vari-mu: reduction = K (a - 10^(T/20)); slope falls as level rises",
          "max error " + fmt(worst) + " dB; slopes " + fmt(s1) + " -> " + fmt(s2));
  }
}

// Delay (ms) at which `out` best matches `in` around sample `at`, searched over [loMs, hiMs].
double delayAt(const std::vector<float>& in, const std::vector<float>& out, size_t at, double loMs, double hiMs) {
  const int win = 960, lo = int(loMs * kSr / 1000), hi = int(hiMs * kSr / 1000);
  std::vector<double> c(size_t(hi - lo + 1));
  for (int L = lo; L <= hi; ++L) {
    double s = 0;
    for (int i = 0; i < win; ++i) s += double(out[at + size_t(i)]) * in[at + size_t(i) - size_t(L)];
    c[size_t(L - lo)] = s;
  }
  size_t k = 1;
  for (size_t i = 1; i + 1 < c.size(); ++i) if (c[i] > c[k]) k = i;
  const double a = c[k - 1], b = c[k], d = c[k + 1], den = a - 2 * b + d;
  const double frac = den != 0 ? 0.5 * (a - d) / den : 0.0;
  return (lo + double(k) + frac) * 1000.0 / kSr;
}

// The mausynth-rebuild chorus (src/MauEngine.hpp), left channel, for the A/B.
struct MauChorus {
  std::vector<float> bl;
  int size = 1, w = 0;
  double fs = 48000, phase = 0, inc = 0, z = 0, a = 0, b = 0;
  void prepare(double sr) {
    fs = sr; size = int(sr * 0.03) + 4; bl.assign(size_t(size), 0.f); inc = 0.45 / sr;
    b = std::exp(-6.28318530718 * 7000.0 / sr); a = 1.0 - b;
  }
  float process(float l) {
    bl[size_t(w)] = l;
    const double tri = phase < 0.5 ? phase * 4.0 - 1.0 : 3.0 - phase * 4.0;
    double rp = w - (7.0 + 2.5 * tri) * fs / 1000.0;
    while (rp < 0) rp += size;
    const int i0 = int(rp), i1 = (i0 + 1) % size;
    const float fr = float(rp - i0);
    const float tap = bl[size_t(i0)] + (bl[size_t(i1)] - bl[size_t(i0)]) * fr;
    z = tap * a + z * b;
    const float out = float(l * 0.65 + z * 0.7);
    phase += inc; if (phase >= 1.0) phase -= 1.0;
    w = (w + 1) % size;
    return out;
  }
};

void testBbd() {
  // Echo: delay N / (2 fc), response |LP|^2 sinc(f / fc), ZOH image at fc - f.
  const BenchDevice d = dev("bbd-delay");
  const int lat = impulseLatency(d.make, kSr);
  check(std::abs(lat - d.reportedLatency) <= 15, "BBD 4096 stages at 250 ms: delay N / (2 fc) (+ filter group delay)",
        std::to_string(lat) + " vs " + std::to_string(d.reportedLatency) + " samples");
  const double fc = 4096.0 / (2.0 * 0.25), cut = 0.4 * fc;
  double worst = 0;
  for (double f : {250.0, 1000.0, 2000.0}) {
    const double g = frequencyResponse(d.make, kSr, -12, f, f, 6, 0.4)[0].gainDb;
    const double x = kPi * f / fc;
    const double pred = 2.0 * -10.0 * std::log10(1.0 + std::pow(f / cut, 4.0)) + 20.0 * std::log10(std::sin(x) / x);
    worst = std::max(worst, std::fabs(g - pred));
  }
  check(worst < 0.2, "BBD echo response = Butterworth^2 at 0.4 fc x sinc(f / fc)", "max error " + fmt(worst) + " dB");
  {
    const auto in = sine(1000.0, kSr, 1.5, 0.25);
    const auto out = runDevice(d.make, in);
    const size_t skip = size_t(0.5 * kSr), win = size_t(kSr);
    const double f0 = fitSine(out.data() + skip, win, 1000.0, kSr).amplitude, im = fitSine(out.data() + skip, win, fc - 1000.0, kSr).amplitude;
    const double x = kPi * (fc - 1000.0) / fc, x0 = kPi * 1000.0 / fc;
    const double pred = (-10.0 * std::log10(1.0 + std::pow((fc - 1000.0) / cut, 4.0)) + 20.0 * std::log10(std::sin(x) / x)) -
                        (-10.0 * std::log10(1.0 + std::pow(1000.0 / cut, 4.0)) + 20.0 * std::log10(std::sin(x0) / x0));
    const double got = 20.0 * std::log10(im / f0);
    check(std::fabs(got - pred) < 2.0, "BBD clock image at fc - f (7.19 kHz) at the stated level", fmt(got) + " dB vs " + fmt(pred));
  }

  // Chorus A/B: delay tracks of the BBD chorus and the mausynth chorus on the same noise.
  std::mt19937 rng(7);
  std::normal_distribution<float> nd(0.f, 0.2f);
  std::vector<float> in(size_t(2.4 * kSr));
  for (auto& v : in) v = nd(rng);
  const auto bbd = runDevice(dev("bbd-chorus").make, in);
  MauChorus mau;
  mau.prepare(kSr);
  std::vector<float> ref(in.size());
  for (size_t i = 0; i < in.size(); ++i) ref[i] = mau.process(in[i]);
  double worstGap = 0, lo = 99, hi = 0;
  for (size_t at = size_t(0.05 * kSr); at + 1000 < in.size(); at += size_t(0.1 * kSr)) {
    const double a = delayAt(in, bbd, at, 3.0, 12.0), b = delayAt(in, ref, at, 3.0, 12.0);
    worstGap = std::max(worstGap, std::fabs(a - b));
    lo = std::min(lo, a);
    hi = std::max(hi, a);
  }
  check(worstGap < 0.1 && lo > 4.3 && lo < 4.9 && hi > 9.1 && hi < 9.7,
        "BBD chorus A/B vs mausynth chorus: same delay sweep (7 +/- 2.5 ms) within 0.1 ms",
        "worst gap " + fmt(worstGap) + " ms, BBD sweep " + fmt(lo) + " .. " + fmt(hi) + " ms");
  // Where they differ: the BBD line's 9 kHz Butterworth pair against mausynth's 7 kHz one-pole on the wet.
  const double hfB = frequencyResponse(dev("bbd-chorus").make, kSr, -12, 12000, 12000, 6, 0.3)[0].gainDb;
  std::printf("       A/B note: chorus output at 12 kHz %s dB (BBD); the mausynth wet path has a 7 kHz one-pole instead.\n",
              fmt(hfB).c_str());
}

void testTapeAndSpring() {
  // Tape delay FM: peak deviation f0 2 pi D w fw.
  {
    tonic::dsp::TapeDelay t;
    t.prepare(kSr);
    t.setTime(0.3);
    t.setWow(0.002, 0.6);
    t.setFlutter(0.0, 7.0);
    t.setDrive(1.0);
    const auto in = sine(1000.0, kSr, 4.0, 0.1);
    std::vector<double> zc;
    float prev = 0;
    for (size_t i = 0; i < in.size(); ++i) {
      const float y = t.process(in[i]);
      if (i > size_t(0.5 * kSr) && prev < 0 && y >= 0) zc.push_back(double(i - 1) + prev / (prev - y));
      prev = y;
    }
    double worst = 0;
    for (size_t k = 10; k < zc.size(); ++k) worst = std::max(worst, std::fabs(10.0 * kSr / (zc[k] - zc[k - 10]) / 1000.0 - 1.0));
    const double pred = 2.0 * kPi * 0.3 * 0.002 * 0.6;
    check(std::fabs(worst / pred - 1.0) < 0.1, "tape delay wow: peak frequency deviation 2 pi D w fw",
          fmt(worst * 100) + " % vs " + fmt(pred * 100) + " %");
  }
  {
    DeviceFactory still = [] {
      auto t = std::make_shared<tonic::dsp::TapeDelay>();
      t->prepare(kSr);
      t->setTime(0.3);
      t->setWow(0, 1);
      t->setFlutter(0, 1);
      return Processor([t](float x) { return t->process(x); });
    };
    const double g1 = frequencyResponse(still, kSr, -24, 1000, 1000, 6, 0.4)[0].gainDb;
    const double g40 = frequencyResponse(still, kSr, -24, 30, 30, 6, 0.4)[0].gainDb;
    check(std::fabs(g1) < 0.1 && std::fabs(g40 + 10.0 * std::log10(1.0 + std::pow(60.0 / 30.0, 4.0))) < 0.3,
          "tape delay playback: unity in the band, head high-pass (2-pole 60 Hz) below",
          fmt(g1) + " dB at 1 kHz, " + fmt(g40) + " dB at 30 Hz");
  }
  // Spring dispersion: the all-pass chain's group delay against K (1 - a^2) / (1 + 2a cos w + a^2).
  {
    DeviceFactory chain = [] {
      auto c = std::make_shared<tonic::dsp::AllpassChain>();
      c->prepare(kSr);
      c->set(100, -0.65);
      return Processor([c](float x) { return static_cast<float>(c->process(x)); });
    };
    tonic::dsp::AllpassChain ref;
    ref.prepare(kSr);
    ref.set(100, -0.65);
    double worst = 0;
    std::string detail;
    for (double f : {200.0, 1000.0, 3000.0}) {
      const auto r0 = frequencyResponse(chain, kSr, -12, f, f, 6, 0.2)[0], r1 = frequencyResponse(chain, kSr, -12, f + 1.0, f + 1.0, 6, 0.2)[0];
      double dph = r1.phaseDeg - r0.phaseDeg;
      while (dph > 180) dph -= 360;
      while (dph <= -180) dph += 360;
      const double tau = -dph / 360.0 * kSr;  // samples (1 Hz step)
      worst = std::max(worst, std::fabs(tau - ref.groupDelay(f)));
      detail += fmt(f) + " Hz " + fmt(tau) + " (" + fmt(ref.groupDelay(f)) + ") ";
    }
    check(worst < 1.0, "spring dispersion: all-pass chain group delay matches the formula (lows arrive later)", detail + "samples");
    const double t1k = rt60(dev("spring").make, kSr, 8.0, 1000.0);
    check(std::fabs(t1k / 2.0 - 1.0) < 0.05, "spring: 1 kHz octave RT60 equals the decay setting (2 s)", fmt(t1k) + " s");
  }
}

}  // namespace

int main() {
  g_devices = standardDevices(kSr);
  testCompressors();
  testBbd();
  testTapeAndSpring();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
