// M10 character blocks measured against their stated maths (comments in tonic/dsp/saturation.hpp and
// tonic/dsp/analog_filters.hpp): small-signal responses compared with the analog prototypes on their exact
// bilinear frequency maps, harmonic ratios against the curves' Taylor terms, ADAA's aliasing reduction and
// its stated cost.
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "tonic/analysis/devices.hpp"

using namespace tonic::analysis;
using cd = std::complex<double>;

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
// Normalised bilinear variable of a section prewarped with integrator gain g: S = j tan(pi f / fs) / g.
cd S(double hz, double g) { return cd(0.0, std::tan(kPi * hz / kSr) / g); }
double db(cd h) { return 20.0 * std::log10(std::abs(h)); }

// Largest |measured - model| (dB) over a sweep at a small level.
double maxModelError(const DeviceFactory& make, const std::function<cd(double)>& model, double levelDb, double fmin, double fmax,
                     double* worstHz = nullptr) {
  double worst = 0;
  for (const auto& p : frequencyResponse(make, kSr, levelDb, fmin, fmax, 6, 0.3)) {
    const double e = std::fabs(p.gainDb - db(model(p.hz)));
    if (e > worst) { worst = e; if (worstHz) *worstHz = p.hz; }
  }
  return worst;
}

DeviceFactory saturator(tonic::dsp::SaturationCurve c, double drive, double asym, bool adaa, int os) {
  return [=] {
    auto s = std::make_shared<tonic::dsp::Saturator>();
    s->prepare(kSr);
    s->setCurve(c);
    if (asym != 0.0) s->setAsymmetry(asym);
    s->setDrive(drive);
    s->setAntialias(adaa);
    s->setOversampling(os);
    return Processor([s](float x) { return s->process(x); });
  };
}

void testFilters() {
  // Diode ladder: H(p) = 1 / (p^4 + 7p^3 + 15p^2 + 10p + 1), p = S sqrt(10/7) on the map prewarped at fc.
  const double gDl = std::tan(kPi * 1000.0 / kSr);
  auto diodeModel = [gDl](double r) {
    return [gDl, r](double hz) {
      const cd p = S(hz, gDl) * std::sqrt(10.0 / 7.0);
      const cd h = 1.0 / ((((p + 7.0) * p + 15.0) * p + 10.0) * p + 1.0);
      return h / (1.0 + r * (901.0 / 49.0) * h);
    };
  };
  double wHz = 0;
  const double e0 = maxModelError(dev("diode-ladder").make, diodeModel(0.0), -40, 20, 20000, &wHz);
  const double e9 = maxModelError(dev("diode-ladder-resonant").make, diodeModel(0.9), -50, 20, 20000);
  check(e0 < 0.05 && e9 < 0.05, "diode ladder = bilinear image of 1/(p^4+7p^3+15p^2+10p+1) with feedback (r 0, 0.9)",
        "max error " + fmt(e0) + " / " + fmt(e9) + " dB");
  const double atFc = frequencyResponse(dev("diode-ladder-resonant").make, kSr, -50, 1000, 1000, 6, 0.3)[0].gainDb;
  const double c3 = frequencyResponse(dev("diode-ladder").make, kSr, -40, 1000 * 0.11849037769128060 / 1.1952286093343936,
                                      1000 * 0.11849037769128060 / 1.1952286093343936, 6, 0.3)[0].gainDb;
  check(std::fabs(atFc - db((49.0 / 901.0) / 0.1)) < 0.05 && std::fabs(c3 + 3.0103) < 0.05,
        "diode ladder: gain at the cutoff (49/901)/(1-r), open-loop -3 dB at 0.0991 fc",
        fmt(atFc) + " dB (model " + fmt(db((49.0 / 901.0) / 0.1)) + "), " + fmt(c3) + " dB at 99.1 Hz");

  // Sallen-Key: H(S) = 1 / (S^2 + (2 - k) S + 1), k = 2r.
  const double gSk = std::tan(kPi * 1000.0 / kSr);
  auto skModel = [gSk](double r) {
    return [gSk, r](double hz) { const cd s = S(hz, gSk); return 1.0 / (s * s + (2.0 - 2.0 * r) * s + 1.0); };
  };
  const double s0 = maxModelError(dev("sallen-key").make, skModel(0.0), -40, 20, 20000);
  const double s8 = maxModelError(dev("sallen-key-resonant").make, skModel(0.8), -50, 20, 20000);
  const double skFc = frequencyResponse(dev("sallen-key-resonant").make, kSr, -50, 1000, 1000, 6, 0.3)[0].gainDb;
  check(s0 < 0.05 && s8 < 0.05 && std::fabs(skFc - db(1.0 / 0.4)) < 0.05,
        "Sallen-Key = bilinear image of 1/(S^2+(2-k)S+1); gain at the cutoff Q = 1/(2-k)",
        "max error " + fmt(s0) + " / " + fmt(s8) + " dB; " + fmt(skFc) + " dB at 1 kHz (Q 2.5 = 7.96 dB)");

  // Self-oscillation (r 1.1, k 2.2): bounded by the feedback limiter, pitched near the cutoff.
  {
    tonic::dsp::SallenKey f;
    f.prepare(kSr);
    f.setCutoff(1000);
    f.setResonance(1.1);
    std::vector<float> y(static_cast<size_t>(kSr));
    for (size_t i = 0; i < y.size(); ++i) y[i] = f.process(i == 0 ? 0.01f : 0.f);
    double peak = 0;
    int crossings = 0;
    for (size_t i = y.size() / 2; i < y.size(); ++i) {
      peak = std::max(peak, double(std::fabs(y[i])));
      if (y[i - 1] < 0 && y[i] >= 0) ++crossings;
    }
    const double hz = crossings / 0.5;
    check(peak > 0.1 && peak < 3.0 && std::fabs(hz / 1000.0 - 1.0) < 0.05, "Sallen-Key r 1.1: bounded self-oscillation near the cutoff",
          "peak " + fmt(peak) + ", " + fmt(hz) + " Hz");
  }

  // Passive EQ: product of its four stated sections.
  const double A = std::pow(10.0, 10.0 / 40.0), gLs = std::tan(kPi * 60.0 / kSr) / std::sqrt(A);
  const double gCut = std::tan(kPi * 120.0 / kSr), gBell = std::tan(kPi * 8000.0 / kSr), gHi = std::tan(kPi * 16000.0 / kSr);
  auto eqModel = [&](double hz) {
    const cd a = S(hz, gLs), b = S(hz, gCut), c = S(hz, gBell), d = S(hz, gHi);
    const cd shelf = (a * a + A * a + A * A) / (a * a + a + 1.0);
    const cd cut = 1.0 + (std::pow(10.0, -6.0 / 20.0) - 1.0) / (b + 1.0);
    const cd bell = 1.0 + (std::pow(10.0, 6.0 / 20.0) - 1.0) * c / (c * c + c + 1.0);
    const cd hi = 1.0 + (std::pow(10.0, -4.0 / 20.0) - 1.0) * d / (d + 1.0);
    return shelf * cut * bell * hi;
  };
  const double eEq = maxModelError(dev("passive-eq").make, eqModel, -30, 15, 20000);
  const auto r = frequencyResponse(dev("passive-eq").make, kSr, -30, 15, 400, 24, 0.3);
  double bump = -99, dip = 99, bumpHz = 0, dipHz = 0;
  for (const auto& p : r) {
    if (p.gainDb > bump) { bump = p.gainDb; bumpHz = p.hz; }
    if (p.hz > bumpHz && p.gainDb < dip) { dip = p.gainDb; dipHz = p.hz; }
  }
  check(eEq < 0.05 && bump > 5.0 && dip < -2.5, "passive EQ = product of its stated sections; +10/-6 dB at 60 Hz gives bump and dip",
        "max error " + fmt(eEq) + " dB; bump " + fmt(bump) + " dB at " + fmt(bumpHz) + " Hz, dip " + fmt(dip) + " dB at " + fmt(dipHz) + " Hz");
}

void testSaturation() {
  using SC = tonic::dsp::SaturationCurve;
  // ADAA's stated small-signal cost: (1 + z^-1) / 2, gain cos(pi f / fs).
  double worst = 0;
  for (double hz : {1000.0, 5000.0, 10000.0, 15000.0}) {
    const double g = frequencyResponse(dev("sat-tanh").make, kSr, -70, hz, hz, 6, 0.3)[0].gainDb;
    worst = std::max(worst, std::fabs(g - 20.0 * std::log10(std::cos(kPi * hz / kSr))));
  }
  check(worst < 0.01, "ADAA small-signal response is cos(pi f / fs) (half-sample average)", "max error " + fmt(worst) + " dB");

  // Harmonic ratios from the curves' Taylor terms (drive d, amplitude A, -30 dBFS).
  const double A = std::pow(10.0, -30.0 / 20.0);
  const auto ht = harmonics(saturator(SC::Tanh, 4, 0, false, 1), kSr, 1000, -30);
  const double predT = db(cd((4 * A) * (4 * A) / 12.0));
  check(std::fabs(ht.harmonicDb[1] - predT) < 0.3, "tanh: H3/H1 = (d A)^2 / 12", fmt(ht.harmonicDb[1]) + " dB vs " + fmt(predT));
  const auto hr = harmonics(saturator(SC::Triode, 2, 0.5, false, 1), kSr, 1000, -30);
  const double predR = db(cd(std::tanh(0.5) * 2 * A / 2.0));
  check(std::fabs(hr.harmonicDb[0] - predR) < 0.3, "triode: H2/H1 = tanh(b) d A / 2", fmt(hr.harmonicDb[0]) + " dB vs " + fmt(predR));
  const auto hd = harmonics(saturator(SC::Diode, 2, 2.0, false, 1), kSr, 1000, -30);
  const double predD = db(cd((1.0 - 1.0 / 2.0) * 2 * A / 8.0));
  check(std::fabs(hd.harmonicDb[0] - predD) < 0.3, "diode: H2/H1 = (1 - 1/k) d A / 8", fmt(hd.harmonicDb[0]) + " dB vs " + fmt(predD));

  // Antialiasing: ADAA, and ADAA with 2x oversampling, against the plain curve at 5 kHz, 0 dBFS.
  const double tPlain = aliasingDb(dev("sat-tanh-plain").make, kSr), tAdaa = aliasingDb(dev("sat-tanh").make, kSr),
               t2x = aliasingDb(dev("sat-tanh-2x").make, kSr);
  const double cPlain = aliasingDb(dev("sat-hardclip-plain").make, kSr), cAdaa = aliasingDb(dev("sat-hardclip").make, kSr);
  check(tAdaa < tPlain - 4.0 && t2x < tAdaa - 8.0 && cAdaa < cPlain - 4.0, "ADAA lowers aliasing at 5 kHz, 0 dBFS; with 2x oversampling, further",
        "tanh " + fmt(tPlain) + " -> " + fmt(tAdaa) + " -> " + fmt(t2x) + " dB; hard clip " + fmt(cPlain) + " -> " + fmt(cAdaa) + " dB");
  // Lower in the band (1.78 kHz: not a divisor of fs, so aliases fall between the harmonics) ADAA's 1/f^2 suppression has more room.
  const double lPlain = aliasingDb(dev("sat-hardclip-plain").make, kSr, 1777.0), lAdaa = aliasingDb(dev("sat-hardclip").make, kSr, 1777.0);
  check(lAdaa < lPlain - 6.0, "ADAA on the hard clipper at 1.78 kHz", fmt(lPlain) + " -> " + fmt(lAdaa) + " dB");

  // Transformer: H3/H1 = d^2 A^2 |L(f)|^3 / 12, L a one-pole at 40 Hz (digital, on its map).
  // Levels keep the flux small enough for the cubic term to dominate (the 5th-order term is -phi^2 / 2 of it).
  const double gT = std::tan(kPi * 40.0 / kSr);
  for (double hz : {100.0, 400.0}) {
    const double lvl = hz < 200 ? -18.0 : -12.0, At = std::pow(10.0, lvl / 20.0);
    const double L = std::abs(1.0 / (S(hz, gT) + 1.0));
    const double pred = db(cd(16.0 * At * At * L * L * L / 12.0));
    const auto h = harmonics(dev("transformer").make, kSr, hz, lvl, 5, 0.5);
    check(std::fabs(h.harmonicDb[1] - pred) < 0.5, "transformer at " + fmt(hz) + " Hz: H3/H1 = d^2 A^2 |L|^3 / 12 (falls ~18 dB/oct)",
          fmt(h.harmonicDb[1]) + " dB vs " + fmt(pred));
  }

  // Tape: low level, the emphasis pair cancels and only ADAA's cos(pi f / 2 fs) at 2x remains.
  double tw = 0;
  for (const auto& p : frequencyResponse(dev("tape").make, kSr, -70, 100, 16000, 3, 0.3))
    tw = std::max(tw, std::fabs(p.gainDb - 20.0 * std::log10(std::cos(kPi * p.hz / (2 * kSr)))));
  // Driven, the emphasised top saturates first.
  const auto hot = frequencyResponse(dev("tape").make, kSr, -3, 100, 100, 6, 0.3)[0].gainDb;
  const auto hotHi = frequencyResponse(dev("tape").make, kSr, -3, 8000, 8000, 6, 0.3)[0].gainDb;
  check(tw < 0.05 && hotHi < hot - 2.0, "tape: emphasis pair cancels at low level; driven, highs compress before lows",
        "low-level error " + fmt(tw) + " dB; at -3 dBFS 100 Hz " + fmt(hot) + " dB, 8 kHz " + fmt(hotHi) + " dB");
}

}  // namespace

int main() {
  g_devices = standardDevices(kSr);
  testFilters();
  testSaturation();
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
