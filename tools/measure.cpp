// tonic2_measure: runs the measurement bench (tonic/analysis/measure.hpp) on the library's kernels
// (tonic/analysis/devices.hpp) and prints a Markdown report.
//
//   tonic2_measure --list
//   tonic2_measure [--sr 48000] [device ...]        all devices when none is named
//   tonic2_measure > docs/measurements.md           the published report
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

#include "tonic/analysis/devices.hpp"
#include "tonic/version.hpp"

using namespace tonic::analysis;

namespace {

std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
std::string f2(double v) { char b[32]; std::snprintf(b, sizeof b, "%.2f", v); return b; }
std::string g3(double v) { char b[32]; std::snprintf(b, sizeof b, "%.3g", v); return b; }

// Prints the response table; returns the frequency of the highest gain. `settle` must exceed any delay.
double responseTable(const BenchDevice& d, double sr, double levelDb, double settle = 0.1) {
  const auto r = frequencyResponse(d.make, sr, levelDb, 20.0, 20000.0, 12, settle);
  const double points[] = {31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
  std::printf("Gain (dB) at %s dBFS:\n\n|", f1(levelDb).c_str());
  for (double p : points) std::printf(" %s |", p < 1000 ? (f1(p).substr(0, f1(p).size() - (p == std::floor(p) ? 2 : 0)) + " Hz").c_str() : (g3(p / 1000) + " kHz").c_str());
  std::printf("\n|");
  for (size_t i = 0; i < std::size(points); ++i) std::printf("-|");
  std::printf("\n|");
  for (double p : points) std::printf(" %s |", f2(gainAt(r, p)).c_str());
  double peak = -1e9, peakHz = 0;
  for (const auto& p : r) if (p.gainDb > peak) { peak = p.gainDb; peakHz = p.hz; }
  std::printf("\n\nPeak %s dB at %s Hz.", f2(peak).c_str(), f1(peakHz).c_str());
  if (d.kind == DeviceKind::Filter || d.kind == DeviceKind::Utility) {
    const double fc = cornerAbove(r, 20.0, 3.0);
    if (fc > 0) std::printf(" -3 dB (from 20 Hz) at %s Hz.", f1(fc).c_str());
  }
  std::printf(" (Table values between measured points are interpolated in log frequency.)\n\n");
  return peakHz;
}

// Distortion with the test tone at f0 (filters: their passband peak, so the fundamental is not filtered away).
void distortionTable(const BenchDevice& d, double sr, const std::vector<double>& levels, double f0 = 1000.0) {
  std::printf("Distortion, %s Hz tone:\n\n| Level (dBFS) | THD (%%) | THD+N (%%) | H2 (dB) | H3 (dB) | even/odd (dB) |\n|-|-|-|-|-|-|\n",
              f1(f0).c_str());
  for (double l : levels) {
    const auto h = harmonics(d.make, sr, f0, l);
    const double h2 = h.harmonicDb.size() > 0 ? h.harmonicDb[0] : -999, h3 = h.harmonicDb.size() > 1 ? h.harmonicDb[1] : -999;
    std::printf("| %s | %s | %s | %s | %s | %s |\n", f1(l).c_str(), g3(h.thdPercent).c_str(), g3(h.thdnPercent).c_str(),
                f1(h2).c_str(), f1(h3).c_str(), f1(h.evenOddDb).c_str());
  }
  std::printf("\n");
}

void measure(const BenchDevice& d, double sr) {
  std::printf("## %s\n\n%s (%s).\n\n", d.name.c_str(), d.description.c_str(), kindName(d.kind));
  switch (d.kind) {
    case DeviceKind::Filter: {
      const double peakHz = responseTable(d, sr, -24.0);
      distortionTable(d, sr, {-24.0, -6.0}, std::clamp(std::round(peakHz), 50.0, 2000.0));
      break;
    }
    case DeviceKind::Saturation:
      responseTable(d, sr, -24.0);
      distortionTable(d, sr, {-36.0, -24.0, -12.0, -6.0, 0.0});
      std::printf("Aliasing, 5 kHz at 0 dBFS: %s dB. SMPTE IMD at -6 dBFS: %s %%.\n\n", f1(aliasingDb(d.make, sr, 5000.0, 0.0)).c_str(),
                  g3(smpteImd(d.make, sr, -6.0)).c_str());
      break;
    case DeviceKind::Dynamics: {
      std::vector<double> levels;
      for (double l = -60.0; l <= 0.0; l += 6.0) levels.push_back(l);
      const auto c = staticCurve(d.make, sr, levels);
      std::printf("Static curve (1 kHz, settled):\n\n| In (dBFS) |");
      for (const auto& p : c) std::printf(" %s |", f1(p.inDb).c_str());
      std::printf("\n|-|");
      for (size_t i = 0; i < c.size(); ++i) std::printf("-|");
      std::printf("\n| Out (dBFS) |");
      for (const auto& p : c) std::printf(" %s |", f1(p.outDb).c_str());
      const auto t = envelopeTimes(d.make, sr, -40.0, d.stepHighDb, 1.0, 1.5, 1000.0, d.reportedLatency);
      std::printf("\n\nStep -40 -> %s dBFS: %s dB gain reduction; attack 63 %% / 90 %%: %s / %s ms; release 63 %% / 90 %%: %s / %s ms.\n\n",
                  f1(d.stepHighDb).c_str(), f1(t.reductionDb).c_str(), f1(t.attack63Ms).c_str(), f1(t.attack90Ms).c_str(),
                  f1(t.release63Ms).c_str(), f1(t.release90Ms).c_str());
      distortionTable(d, sr, {-30.0, -6.0});
      break;
    }
    case DeviceKind::Delay:
      responseTable(d, sr, -12.0, d.reportedLatency / sr + 0.1);
      break;
    case DeviceKind::Reverb:
      std::printf("RT60 (T30) by octave band:\n\n| 125 Hz | 250 Hz | 500 Hz | 1 kHz | 2 kHz | 4 kHz | broadband |\n|-|-|-|-|-|-|-|\n|");
      for (double b : {125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0}) std::printf(" %s s |", f2(rt60(d.make, sr, 8.0, b)).c_str());
      std::printf(" %s s |\n\n", f2(rt60(d.make, sr)).c_str());
      break;
    case DeviceKind::LoFi: {
      const auto h = harmonics(d.make, sr, 1000.0, -0.1);
      std::printf("Full-scale 1 kHz (-0.1 dBFS): THD+N %s %% (SNR %s dB). Aliasing, 5 kHz at 0 dBFS: %s dB.\n\n",
                  g3(h.thdnPercent).c_str(), f1(-20.0 * std::log10(h.thdnPercent / 100.0)).c_str(),
                  f1(aliasingDb(d.make, sr, 5000.0, 0.0)).c_str());
      break;
    }
    case DeviceKind::Utility:
      responseTable(d, sr, -12.0);
      std::printf("Aliasing, 5 kHz at 0 dBFS: %s dB.\n\n", f1(aliasingDb(d.make, sr, 5000.0, 0.0)).c_str());
      break;
  }
  // Impulse-peak latency only where it means latency (filters and reverbs peak late because of group delay).
  if (d.reportedLatency || d.kind == DeviceKind::Delay || d.kind == DeviceKind::Utility)
    std::printf("Latency (impulse peak): %d frames (kernel reports %d). ", impulseLatency(d.make, sr, 0.5), d.reportedLatency);
  std::printf("Noise floor (silence in): %s dBFS.\n\n", f1(noiseFloorDb(d.make, sr)).c_str());
}

}  // namespace

int main(int argc, char** argv) {
  double sr = 48000.0;
  bool list = false;
  std::vector<std::string> names;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--sr" && i + 1 < argc) sr = std::atof(argv[++i]);
    else if (a == "--list") list = true;
    else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "usage: %s [--list] [--sr HZ] [device ...]\n", argv[0]); return 2; }
    else names.push_back(a);
  }
  const auto devices = standardDevices(sr);
  if (list) {
    for (const auto& d : devices) std::printf("%-18s %-10s %s\n", d.name.c_str(), kindName(d.kind), d.description.c_str());
    return 0;
  }
  for (const auto& n : names) {
    bool found = false;
    for (const auto& d : devices) found |= d.name == n;
    if (!found) { std::fprintf(stderr, "unknown device '%s' (see --list)\n", n.c_str()); return 2; }
  }
  std::printf("# tonic2 measurements\n\nGenerated by `tonic2_measure` (tonic2 %s) at %s Hz. Levels are sine peaks in dBFS; "
              "methods in `include/tonic/analysis/measure.hpp`, devices in `include/tonic/analysis/devices.hpp`.\n\n",
              tonic::kVersionString, f1(sr).substr(0, f1(sr).size() - 2).c_str());
  for (const auto& d : devices)
    if (names.empty() || std::find(names.begin(), names.end(), d.name) != names.end()) measure(d, sr);
  return 0;
}
