// Measurement bench tests, part 2: every effect kernel measured against what its settings promise
// (devices from tonic/analysis/devices.hpp). Known calibration offsets are asserted at their current
// values and tracked as issues, so a fix shows up here as a deliberate test change.
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
constexpr double kSr = 48000.0;

std::vector<BenchDevice> g_devices;
const BenchDevice& dev(const std::string& name) {
  for (const auto& d : g_devices) if (d.name == name) return d;
  std::printf("missing device %s\n", name.c_str());
  std::exit(1);
}
double gainExact(const std::string& name, double hz, double levelDb = -24.0) {
  return frequencyResponse(dev(name).make, kSr, levelDb, hz, hz)[0].gainDb;
}
// -3 dB band edges around a peak, from a fine sweep.
std::pair<double, double> bandEdges(const std::string& name, double lo, double hi) {
  const auto r = frequencyResponse(dev(name).make, kSr, -24.0, lo, hi, 96);
  double peak = -1e9;
  for (const auto& p : r) peak = std::max(peak, p.gainDb);
  double a = 0, b = 0;
  for (size_t i = 1; i < r.size(); ++i) {
    if (!a && r[i - 1].gainDb < peak - 3 && r[i].gainDb >= peak - 3) a = r[i].hz;
    if (a && !b && r[i - 1].gainDb >= peak - 3 && r[i].gainDb < peak - 3) b = r[i - 1].hz;
  }
  return {a, b};
}

void testFilters() {
  const double lp1k = gainExact("svf-lowpass", 1000), hp1k = gainExact("svf-highpass", 1000);
  check(std::fabs(lp1k + 3.0103) < 0.05 && std::fabs(hp1k + 3.0103) < 0.05, "SVF low/high-pass Q 0.707: -3.01 dB at the cutoff",
        fmt(lp1k) + " / " + fmt(hp1k) + " dB");
  const double lpSlope = gainExact("svf-lowpass", 8000) - gainExact("svf-lowpass", 4000);
  const double hpSlope = gainExact("svf-highpass", 125) - gainExact("svf-highpass", 250);
  check(lpSlope < -11.0 && lpSlope > -15.0 && std::fabs(hpSlope + 12.0) < 0.3, "SVF: 12 dB/octave slopes (low-pass steepens near Nyquist)",
        "LP 4->8 kHz " + fmt(lpSlope) + ", HP 250->125 Hz " + fmt(hpSlope) + " dB");
  const double bp = gainExact("svf-bandpass", 1000);
  const auto [lo, hi] = bandEdges("svf-bandpass", 600, 1700);
  const double bw = hi - lo;
  check(std::fabs(bp - 20.0 * std::log10(4.0)) < 0.1 && std::fabs(bw / 250.0 - 1.0) < 0.1,
        "SVF band-pass Q 4: peak gain Q (+12.04 dB), -3 dB bandwidth fc / Q", fmt(bp) + " dB, " + fmt(bw) + " Hz");
  const double notch = gainExact("svf-notch", 1000);
  check(notch < -60.0 && std::fabs(gainExact("svf-notch", 100)) < 0.1, "SVF notch: deep at the centre, flat away from it", fmt(notch) + " dB");

  const double l1k = gainExact("ladder", 1000), lSlope = gainExact("ladder", 8000) - gainExact("ladder", 4000);
  check(std::fabs(l1k + 12.04) < 0.3 && lSlope < -22.0, "ladder: four poles at the cutoff (-12 dB there), >= 24 dB/octave",
        fmt(l1k) + " dB, " + fmt(lSlope) + " dB/oct");
  const auto res = frequencyResponse(dev("ladder-resonant").make, kSr, -24.0, 700, 1400, 48);
  double peak = -1e9, peakHz = 0;
  for (const auto& p : res) if (p.gainDb > peak) { peak = p.gainDb; peakHz = p.hz; }
  const double pass = gainExact("ladder-resonant", 40);
  check(peak - pass > 14.0 && std::fabs(peakHz / 1000.0 - 1.0) < 0.1,
        "ladder resonance 0.8: a resonant peak near the cutoff (passband drops, as in the classic circuit)",
        "peak " + fmt(peak) + " dB at " + fmt(peakHz) + " Hz, passband " + fmt(pass) + " dB");
}

void testSaturation() {
  const auto sweep = thdSweep(dev("ladder-driven").make, kSr, {-36.0, -24.0, -12.0, 0.0});
  bool rising = true;
  for (size_t i = 1; i < sweep.size(); ++i) rising &= sweep[i].thdPercent > sweep[i - 1].thdPercent;
  check(rising && sweep.back().evenOddDb < -40.0 && sweep.back().thdPercent > 10.0,
        "driven ladder: THD rises with level, odd harmonics (symmetric tanh stage)",
        fmt(sweep.front().thdPercent) + " -> " + fmt(sweep.back().thdPercent) + " %, even/odd " + fmt(sweep.back().evenOddDb) + " dB");
  const double a1 = aliasingDb(dev("ladder-driven").make, kSr), a4 = aliasingDb(dev("ladder-driven-4x").make, kSr);
  check(a4 < a1 - 30.0, "driven ladder: 4x oversampling cuts aliasing by more than 30 dB", fmt(a1) + " -> " + fmt(a4) + " dB");
}

void testDynamics() {
  const auto c = staticCurve(dev("compressor").make, kSr, {-40.0, -30.0, -12.0, 0.0});
  const double below = c[1].outDb - c[0].outDb, above = (c[3].outDb - c[2].outDb) / 12.0;
  check(std::fabs(below - 10.0) < 0.05 && std::fabs(above - 0.25) < 0.02 && std::fabs(c[3].outDb - (-20.0 + 20.0 / 4.0)) < 0.2,
        "compressor -20 dB 4:1: unity below threshold, slope 1/4 above, 0 dBFS -> -15 dBFS",
        "below " + fmt(below) + " dB/10 dB, above slope " + fmt(above) + ", 0 dBFS -> " + fmt(c[3].outDb));
  const auto hard = envelopeTimes(dev("compressor").make, kSr), soft = envelopeTimes(dev("compressor-soft").make, kSr);
  check(std::fabs(hard.attack63Ms - 5.0) < 1.5 && std::fabs(soft.attack63Ms - 20.0) < 3.0, "compressor attack: 63 % of the gain change at the set time",
        fmt(hard.attack63Ms) + " ms (5 set), " + fmt(soft.attack63Ms) + " ms (20 set)");
  // Smooth decoupled peak detector: release tau_R, then the attack smoother, so 63 % at about tau_R + tau_A.
  check(std::fabs(hard.release63Ms / 105.0 - 1.0) < 0.05 && std::fabs(soft.release63Ms / 270.0 - 1.0) < 0.05,
        "compressor release: 63 % recovery at release + attack (105 / 270 ms)",
        fmt(hard.release63Ms) + " ms (100 set), " + fmt(soft.release63Ms) + " ms (250 set)");

  const BenchDevice bw = dev("brickwall");
  const auto lc = staticCurve(bw.make, kSr, {-6.0, 0.0, 6.0, 12.0});
  bool capped = std::fabs(lc[0].outDb + 6.0) < 0.01;
  for (size_t i = 1; i < lc.size(); ++i) capped &= lc[i].outDb <= -1.0 + 0.01 && lc[i].outDb > -1.5;
  check(capped, "brickwall: transparent below the ceiling, -1 dBFS above it (to +12 dBFS in)", fmt(lc[3].outDb) + " dBFS at +12 in");
  check(impulseLatency(bw.make, kSr) == bw.reportedLatency, "brickwall: measured latency equals the reported latency",
        std::to_string(bw.reportedLatency) + " frames");
  const auto bt = envelopeTimes(bw.make, kSr, -40.0, 6.0, 1.0, 1.5, 1000.0, bw.reportedLatency);
  check(bt.attack63Ms <= 1.0 && bt.release63Ms > 30.0 && bt.release63Ms < 200.0 && std::fabs(bt.reductionDb - 7.0) < 0.2,
        "brickwall: gain reduction is in place before the loud audio arrives; release near the set 100 ms",
        "attack " + fmt(bt.attack63Ms) + " ms, release " + fmt(bt.release63Ms) + " ms, " + fmt(bt.reductionDb) + " dB");
}

void testTimeAndLoFi() {
  const BenchDevice d = dev("delay");
  const double g = frequencyResponse(d.make, kSr, -12.0, 1000, 1000, 6, d.reportedLatency / kSr + 0.1)[0].gainDb;
  check(impulseLatency(d.make, kSr) == d.reportedLatency && std::fabs(g) < 0.01, "delay line: exactly 250 ms, unity gain",
        std::to_string(impulseLatency(d.make, kSr)) + " frames, " + fmt(g) + " dB");

  // Decay is the low/mid-band RT60; damping (and the top octaves of a white impulse) decay faster, so the
  // broadband figure reads short by design.
  const double b250 = rt60(dev("reverb").make, kSr, 8.0, 250.0), b500 = rt60(dev("reverb").make, kSr, 8.0, 500.0),
               b4k = rt60(dev("reverb").make, kSr, 8.0, 4000.0);
  check(std::fabs(b250 / 1.8 - 1.0) < 0.03 && std::fabs(b500 / 1.8 - 1.0) < 0.03 && b4k < 0.8 * b500,
        "reverb decay 1.8 s: 250 / 500 Hz octave RT60 within 3 %, 4 kHz shorter (8 kHz damping)",
        fmt(b250) + " / " + fmt(b500) + " s, 4 kHz " + fmt(b4k) + " s, broadband " + fmt(rt60(dev("reverb").make, kSr)) + " s");

  for (int bits : {8, 12}) {
    const auto h = harmonics(dev("crush-" + std::to_string(bits) + "bit").make, kSr, 1000.0, -0.1);
    const double snr = -20.0 * std::log10(h.thdnPercent / 100.0), theory = 6.02 * bits + 1.76;
    check(std::fabs(snr - theory) < 2.5, "bitcrusher " + std::to_string(bits) + " bit: SNR near 6.02 N + 1.76 dB",
          fmt(snr) + " dB vs " + fmt(theory));
  }

  for (const char* name : {"oversampler-2x", "oversampler-4x"}) {
    const BenchDevice o = dev(name);
    const auto r = frequencyResponse(o.make, kSr, -12.0, 20.0, 18000.0, 6);
    double ripple = 0;
    for (const auto& p : r) ripple = std::max(ripple, std::fabs(p.gainDb));
    const int lat = impulseLatency(o.make, kSr);
    check(ripple < 0.02 && std::abs(lat - o.reportedLatency) <= 1 && aliasingDb(o.make, kSr) < -120.0,
          std::string(name) + ": flat to 18 kHz, latency as reported, no aliasing",
          "ripple " + fmt(ripple) + " dB, latency " + std::to_string(lat) + " vs " + std::to_string(o.reportedLatency));
  }
}

}  // namespace

int main() {
  g_devices = standardDevices(kSr);
  testFilters();
  testSaturation();
  testDynamics();
  testTimeAndLoFi();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
