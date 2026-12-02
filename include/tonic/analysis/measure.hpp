// Measurement bench: the standard audio measurements, for any mono processor.
//
// A device is a factory that returns a fresh processor (float in -> float out), so every measurement
// starts from clean state. Stereo kernels are measured on one channel through a small adapter.
//
//   frequency and phase response   stepped sines, least-squares sine fit after settling
//   harmonics, THD, THD+N          one sine; harmonics fitted individually; odd/even balance
//   THD against level              the above over a level sweep
//   SMPTE intermodulation          60 Hz + 7 kHz (4:1); sidebands at 7 kHz +- n * 60 Hz
//   latency                        impulse response peak
//   static curve                   steady sine at each input level -> output level (compressors)
//   attack and release times       level steps; time to 63 % and 90 % of the gain change
//   RT60                           impulse response, Schroeder backward integration, T30 fit
//   noise floor                    silence in, RMS out
//   aliasing                       energy away from the harmonics of a high sine (nonlinearities)
//
// Offline / control thread only: allocates freely. Levels are dBFS of the sine peak (0 dBFS = amplitude 1).
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <string>
#include <vector>

#include "spectral.hpp"

namespace tonic::analysis {

using Processor = std::function<float(float)>;
using DeviceFactory = std::function<Processor()>;

constexpr double kTwoPiD = 6.283185307179586476925286766559;

inline double dbToAmp(double db) { return std::pow(10.0, db / 20.0); }
inline double ampToDb(double a) { return 20.0 * std::log10(std::max(a, 1e-12)); }

// ---- sine fitting --------------------------------------------------------------------------------

struct SineFit {
  double amplitude = 0.0;  // peak
  double phase = 0.0;      // radians, of a*cos(w t + phase)
  double dc = 0.0;
};

// Least-squares fit of a*cos(w n + p) + dc to x[0..n), w = 2 pi f / sr (time origin at x[0]).
inline SineFit fitSine(const float* x, size_t n, double f, double sr) {
  const double w = kTwoPiD * f / sr;
  // Normal equations for [cos, sin, 1].
  double cc = 0, ss = 0, cs = 0, c1 = 0, s1 = 0, nn = double(n), xc = 0, xs = 0, x1 = 0;
  for (size_t i = 0; i < n; ++i) {
    const double c = std::cos(w * double(i)), s = std::sin(w * double(i)), v = x[i];
    cc += c * c; ss += s * s; cs += c * s; c1 += c; s1 += s;
    xc += v * c; xs += v * s; x1 += v;
  }
  // Solve [[cc cs c1][cs ss s1][c1 s1 nn]] [A B D] = [xc xs x1] by Cramer's rule.
  const double m[3][3] = {{cc, cs, c1}, {cs, ss, s1}, {c1, s1, nn}};
  const double r[3] = {xc, xs, x1};
  auto det3 = [](const double a[3][3]) {
    return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
           a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  };
  const double d = det3(m);
  SineFit fit;
  if (std::fabs(d) < 1e-30) return fit;
  double sol[3];
  for (int k = 0; k < 3; ++k) {
    double t[3][3];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) t[i][j] = j == k ? r[i] : m[i][j];
    sol[k] = det3(t) / d;
  }
  // A cos + B sin = amp cos(w n + phase) with amp cos(phase) = A, -amp sin(phase) = B.
  fit.amplitude = std::hypot(sol[0], sol[1]);
  fit.phase = std::atan2(-sol[1], sol[0]);
  fit.dc = sol[2];
  return fit;
}

// Runs a fresh device on `in` and returns the output.
inline std::vector<float> runDevice(const DeviceFactory& make, const std::vector<float>& in) {
  Processor p = make();
  std::vector<float> out(in.size());
  for (size_t i = 0; i < in.size(); ++i) out[i] = p(in[i]);
  return out;
}

inline std::vector<float> sine(double f, double sr, double seconds, double amp) {
  std::vector<float> x(static_cast<size_t>(seconds * sr));
  for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(amp * std::sin(kTwoPiD * f * double(i) / sr));
  return x;
}

// Settling time and measurement window for a sine at f: whole cycles, at least `minSeconds`.
inline size_t cyclesWindow(double f, double sr, double minSeconds) {
  const double cycles = std::max(10.0, std::ceil(minSeconds * f));
  return static_cast<size_t>(std::lround(cycles * sr / f));
}

// ---- frequency response --------------------------------------------------------------------------

struct ResponsePoint {
  double hz, gainDb, phaseDeg;
};

// Gain and phase at log-spaced frequencies. `settle` covers filter transients and delays.
inline std::vector<ResponsePoint> frequencyResponse(const DeviceFactory& make, double sr, double levelDb = -12.0,
                                                    double fmin = 20.0, double fmax = 20000.0, int pointsPerOctave = 6,
                                                    double settle = 0.1) {
  std::vector<ResponsePoint> pts;
  fmax = std::min(fmax, 0.45 * sr);
  const int n = static_cast<int>(std::floor(std::log2(fmax / fmin) * pointsPerOctave)) + 1;
  for (int k = 0; k < n; ++k) {
    const double f = fmin * std::pow(2.0, double(k) / pointsPerOctave);
    const size_t skip = static_cast<size_t>(settle * sr), win = cyclesWindow(f, sr, 0.05);
    const auto in = sine(f, sr, double(skip + win) / sr + 1.0 / sr, dbToAmp(levelDb));
    const auto out = runDevice(make, in);
    const SineFit a = fitSine(in.data() + skip, win, f, sr), b = fitSine(out.data() + skip, win, f, sr);
    double ph = (b.phase - a.phase) * 180.0 / 3.14159265358979323846;
    while (ph > 180.0) ph -= 360.0;
    while (ph <= -180.0) ph += 360.0;
    pts.push_back({f, ampToDb(b.amplitude / std::max(a.amplitude, 1e-12)), ph});
  }
  return pts;
}

// Gain (dB) interpolated in log frequency from a response.
inline double gainAt(const std::vector<ResponsePoint>& r, double hz) {
  if (r.empty()) return 0.0;
  if (hz <= r.front().hz) return r.front().gainDb;
  for (size_t i = 1; i < r.size(); ++i)
    if (hz <= r[i].hz) {
      const double t = std::log(hz / r[i - 1].hz) / std::log(r[i].hz / r[i - 1].hz);
      return r[i - 1].gainDb + t * (r[i].gainDb - r[i - 1].gainDb);
    }
  return r.back().gainDb;
}

// Frequency where the response first falls `dropDb` below its value at `refHz` (searching upward), 0 if never.
inline double cornerAbove(const std::vector<ResponsePoint>& r, double refHz, double dropDb = 3.0) {
  const double ref = gainAt(r, refHz);
  for (size_t i = 1; i < r.size(); ++i) {
    if (r[i].hz <= refHz) continue;
    if (r[i].gainDb <= ref - dropDb) {
      const double g0 = r[i - 1].gainDb, g1 = r[i].gainDb, t = (ref - dropDb - g0) / (g1 - g0);
      return r[i - 1].hz * std::pow(r[i].hz / r[i - 1].hz, std::clamp(t, 0.0, 1.0));
    }
  }
  return 0.0;
}

// ---- harmonic distortion -------------------------------------------------------------------------

struct Harmonics {
  double levelDb = 0;              // input level
  double fundamentalDb = 0;        // output fundamental, dBFS
  std::vector<double> harmonicDb;  // harmonics 2..N relative to the fundamental (dB)
  double thdPercent = 0;           // sqrt(sum h_k^2) / h_1
  double thdnPercent = 0;          // RMS of everything but the fundamental / fundamental RMS
  double evenOddDb = 0;            // energy of even harmonics relative to odd (dB); > 0 = more even
};

inline Harmonics harmonics(const DeviceFactory& make, double sr, double f0 = 1000.0, double levelDb = -6.0, int count = 10,
                           double settle = 0.2) {
  Harmonics h;
  h.levelDb = levelDb;
  const size_t skip = static_cast<size_t>(settle * sr), win = cyclesWindow(f0, sr, 0.25);
  const auto in = sine(f0, sr, double(skip + win) / sr + 1.0 / sr, dbToAmp(levelDb));
  const auto out = runDevice(make, in);
  const float* x = out.data() + skip;
  const SineFit fund = fitSine(x, win, f0, sr);
  h.fundamentalDb = ampToDb(fund.amplitude);
  double sumH = 0, even = 0, odd = 0;
  for (int k = 2; k <= count; ++k) {
    if (k * f0 >= 0.5 * sr) break;
    const double a = fitSine(x, win, k * f0, sr).amplitude;
    h.harmonicDb.push_back(ampToDb(a / std::max(fund.amplitude, 1e-12)));
    sumH += a * a;
    (k % 2 ? odd : even) += a * a;
  }
  h.thdPercent = 100.0 * std::sqrt(sumH) / std::max(fund.amplitude, 1e-12);
  // THD+N: residual after removing DC and the fitted fundamental.
  double res = 0;
  const double w = kTwoPiD * f0 / sr;
  for (size_t i = 0; i < win; ++i) {
    const double e = x[i] - fund.dc - fund.amplitude * std::cos(w * double(i) + fund.phase);
    res += e * e;
  }
  const double fundRms = fund.amplitude / std::sqrt(2.0);
  h.thdnPercent = 100.0 * std::sqrt(res / double(win)) / std::max(fundRms, 1e-12);
  h.evenOddDb = 10.0 * std::log10(std::max(even, 1e-30) / std::max(odd, 1e-30));
  return h;
}

inline std::vector<Harmonics> thdSweep(const DeviceFactory& make, double sr, const std::vector<double>& levelsDb,
                                       double f0 = 1000.0) {
  std::vector<Harmonics> r;
  for (double l : levelsDb) r.push_back(harmonics(make, sr, f0, l));
  return r;
}

// ---- intermodulation (SMPTE) ---------------------------------------------------------------------

// 60 Hz + 7 kHz at 4:1 amplitude, peak at `levelDb`. Returns IMD in percent: RMS of the sidebands
// 7 kHz +- n * 60 Hz (n = 1..4) relative to the 7 kHz component.
inline double smpteImd(const DeviceFactory& make, double sr, double levelDb = -6.0, double settle = 0.2) {
  const double peak = dbToAmp(levelDb), lo = peak * 0.8, hi = peak * 0.2;
  const size_t skip = static_cast<size_t>(settle * sr), win = static_cast<size_t>(std::lround(30.0 * sr / 60.0));  // 30 cycles of 60 Hz
  std::vector<float> in(skip + win);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = static_cast<float>(lo * std::sin(kTwoPiD * 60.0 * double(i) / sr) + hi * std::sin(kTwoPiD * 7000.0 * double(i) / sr));
  const auto out = runDevice(make, in);
  const float* x = out.data() + skip;
  const double carrier = fitSine(x, win, 7000.0, sr).amplitude;
  double sb = 0;
  for (int n = 1; n <= 4; ++n)
    for (int s : {-1, 1}) {
      const double a = fitSine(x, win, 7000.0 + s * n * 60.0, sr).amplitude;
      sb += a * a;
    }
  return 100.0 * std::sqrt(sb) / std::max(carrier, 1e-12);
}

// ---- latency ---------------------------------------------------------------------------------------

// Frames from an impulse in to the largest output sample (within maxSeconds).
inline int impulseLatency(const DeviceFactory& make, double sr, double maxSeconds = 0.5, double amp = 0.5) {
  std::vector<float> in(static_cast<size_t>(maxSeconds * sr), 0.f);
  in[0] = static_cast<float>(amp);
  const auto out = runDevice(make, in);
  size_t best = 0;
  for (size_t i = 1; i < out.size(); ++i) if (std::fabs(out[i]) > std::fabs(out[best])) best = i;
  return static_cast<int>(best);
}

// ---- dynamics --------------------------------------------------------------------------------------

struct CurvePoint {
  double inDb, outDb;
};

// Steady 1 kHz sine at each input level; output level after `settle` seconds.
inline std::vector<CurvePoint> staticCurve(const DeviceFactory& make, double sr, const std::vector<double>& levelsDb,
                                           double f = 1000.0, double settle = 0.5) {
  std::vector<CurvePoint> c;
  for (double l : levelsDb) {
    const size_t skip = static_cast<size_t>(settle * sr), win = cyclesWindow(f, sr, 0.05);
    const auto in = sine(f, sr, double(skip + win) / sr + 1.0 / sr, dbToAmp(l));
    const auto out = runDevice(make, in);
    c.push_back({l, ampToDb(fitSine(out.data() + skip, win, f, sr).amplitude)});
  }
  return c;
}

struct Timing {
  double attack63Ms = 0, attack90Ms = 0;    // after a step up: time to 63 % / 90 % of the final gain change
  double release63Ms = 0, release90Ms = 0;  // after a step down
  double reductionDb = 0;                   // steady gain reduction at the high level
};

// Gain envelope (output / input level) of a 1 kHz sine stepping lowDb -> highDb -> lowDb. `latency` (frames)
// aligns the output with the input first, so a lookahead device is judged on when its gain changes
// relative to the audio it acts on (a lookahead limiter's attack then reads as 0: it is done in time).
inline Timing envelopeTimes(const DeviceFactory& make, double sr, double lowDb = -40.0, double highDb = -6.0,
                            double holdHigh = 1.0, double holdLow = 1.5, double f = 1000.0, int latency = 0) {
  const size_t pre = static_cast<size_t>(0.5 * sr), up = static_cast<size_t>(holdHigh * sr), down = static_cast<size_t>(holdLow * sr);
  std::vector<float> in(pre + up + down), lvl(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    const double a = dbToAmp(i >= pre && i < pre + up ? highDb : lowDb);
    lvl[i] = static_cast<float>(a);
    in[i] = static_cast<float>(a * std::sin(kTwoPiD * f * double(i) / sr));
  }
  auto out = runDevice(make, in);
  if (latency > 0 && static_cast<size_t>(latency) < out.size()) {  // align: out[i] responds to in[i]
    out.erase(out.begin(), out.begin() + latency);
    out.resize(in.size(), out.empty() ? 0.f : out.back());
  }
  // Gain in dB per cycle: output cycle peak over input amplitude.
  const size_t cyc = static_cast<size_t>(std::lround(sr / f));
  std::vector<double> t, g;
  for (size_t s = 0; s + cyc <= out.size(); s += cyc) {
    float pk = 0.f;
    for (size_t i = s; i < s + cyc; ++i) pk = std::max(pk, std::fabs(out[i]));
    t.push_back(double(s) / sr);
    g.push_back(ampToDb(pk / lvl[s + cyc / 2]));
  }
  auto gainAtTime = [&](double sec) { return g[std::min(g.size() - 1, static_cast<size_t>(sec * sr / double(cyc)))]; };
  const double t0 = double(pre) / sr, t1 = double(pre + up) / sr;
  const double before = gainAtTime(t0 - 0.05), during = gainAtTime(t1 - 0.05), after = gainAtTime(double(in.size()) / sr - 0.05);
  Timing r;
  r.reductionDb = before - during;
  auto crossing = [&](double from, double start, double target, double fraction) {
    const double level = start + fraction * (target - start);
    for (size_t k = 0; k < t.size(); ++k) {
      if (t[k] < from) continue;
      if ((target < start && g[k] <= level) || (target >= start && g[k] >= level)) return (t[k] - from) * 1000.0;
    }
    return -1.0;
  };
  r.attack63Ms = crossing(t0, before, during, 0.632);
  r.attack90Ms = crossing(t0, before, during, 0.9);
  r.release63Ms = crossing(t1, during, after, 0.632);
  r.release90Ms = crossing(t1, during, after, 0.9);
  return r;
}

// ---- reverb ----------------------------------------------------------------------------------------

// RT60 from the impulse response: Schroeder backward integration, line fit from -5 to -35 dB (T30).
// RT60 by Schroeder backward integration and a T30 fit (-5 to -35 dB). With bandHz > 0 the impulse
// response is first filtered to an octave band around bandHz (two cascaded TPT band-passes, Q sqrt 2):
// the reverb convention is to quote low/mid-band decay, since highs usually decay faster.
inline double rt60(const DeviceFactory& make, double sr, double seconds = 8.0, double bandHz = 0.0) {
  std::vector<float> in(static_cast<size_t>(seconds * sr), 0.f);
  in[0] = 1.f;
  auto ir = runDevice(make, in);
  if (bandHz > 0.0) {
    const double g = std::tan(3.14159265358979323846 * std::min(bandHz, 0.45 * sr) / sr), k = 1.0 / 1.41421356;
    const double a1 = 1.0 / (1.0 + g * (g + k)), a2 = g * a1, a3 = g * a2;
    for (int pass = 0; pass < 2; ++pass) {
      double s1 = 0, s2 = 0;
      for (auto& x : ir) {
        const double v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2 * v1 - s1;
        s2 = 2 * v2 - s2;
        x = static_cast<float>(k * v1);  // unity gain at the centre
      }
    }
  }
  std::vector<double> e(ir.size());
  double acc = 0;
  for (size_t i = ir.size(); i-- > 0;) { acc += double(ir[i]) * ir[i]; e[i] = acc; }
  if (acc <= 0) return 0.0;
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  int n = 0;
  for (size_t i = 0; i < e.size(); ++i) {
    const double db = 10.0 * std::log10(e[i] / acc);
    if (db > -5.0) continue;
    if (db < -35.0) break;
    const double x = double(i) / sr;
    sx += x; sy += db; sxx += x * x; sxy += x * db; ++n;
  }
  if (n < 2) return 0.0;
  const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);  // dB per second
  return slope < 0 ? -60.0 / slope : 0.0;
}

// ---- noise and aliasing ----------------------------------------------------------------------------

// RMS output for silent input (dBFS), after `settle`.
inline double noiseFloorDb(const DeviceFactory& make, double sr, double seconds = 1.0, double settle = 0.1) {
  const auto out = runDevice(make, std::vector<float>(static_cast<size_t>((seconds + settle) * sr), 0.f));
  double s = 0;
  const size_t skip = static_cast<size_t>(settle * sr);
  for (size_t i = skip; i < out.size(); ++i) s += double(out[i]) * out[i];
  return 10.0 * std::log10(std::max(s / double(out.size() - skip), 1e-30));
}

// Energy away from the harmonics of f0 (aliases folded back from above Nyquist) relative to the total,
// in dB, for a sine at levelDb. f0 is moved to the nearest FFT bin centre, so the fundamental, its
// harmonics and every folded alias land exactly on bins and window leakage cannot pass for aliasing.
inline double aliasingDb(const DeviceFactory& make, double sr, double f0 = 5000.0, double levelDb = 0.0, double settle = 0.1) {
  const size_t n = 1u << 16, skip = static_cast<size_t>(settle * sr);
  f0 = std::max(1.0, std::round(f0 / (sr / double(n)))) * (sr / double(n));
  const auto in = sine(f0, sr, double(n + skip) / sr + 1.0 / sr, dbToAmp(levelDb));
  const auto out = runDevice(make, in);
  std::vector<std::complex<double>> buf(n);
  for (size_t i = 0; i < n; ++i) {
    const double w = 0.5 - 0.5 * std::cos(kTwoPiD * double(i) / double(n));
    buf[i] = {out[skip + i] * w, 0.0};
  }
  fft(buf);
  const double binHz = sr / double(n);
  double total = 0, alias = 0;
  for (size_t b = 1; b < n / 2; ++b) {
    const double p = std::norm(buf[b]);
    total += p;
    const double hz = double(b) * binHz, k = std::round(hz / f0);
    const bool harmonic = k >= 1 && std::fabs(hz - k * f0) <= 1.5 * binHz;  // Hann: a centred tone spans +-1 bin
    if (!harmonic && hz > 1.5 * binHz) alias += p;
  }
  return 10.0 * std::log10(std::max(alias, 1e-30) / std::max(total, 1e-30));
}

}  // namespace tonic::analysis
