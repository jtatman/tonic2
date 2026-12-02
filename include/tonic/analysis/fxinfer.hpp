// Effects inference (M13): given a dry signal and the same signal after unknown processing, estimate the
// processing as a chain of this library's blocks, with settings.
//
// The chain template has a fixed order and five slots, each empty or one block:
//   EQ (passive EQ: low boost at 60 Hz, air bell at 10 kHz; always fitted, 0 dB = flat)
//   -> saturation (tanh, triode, diode, tape, transformer; drive)
//   -> compressor (VCA, opto, FET, vari-mu; threshold, amount)
//   -> echo (tape, BBD; time, feedback, mix)
//   -> space (spring, FDN reverb; decay, mix)
// The search is analysis by synthesis, slot by slot in the order the roadmap ranks by reliability
// (spectral balance, then time, space, dynamics, nonlinearity): for each slot every block type is fitted
// together with everything already chosen (CMA-ES over the settings, warm-started), scored by the
// multi-resolution STFT distance to the processed signal, and kept only if it lowers the distance by a
// clear margin over an equal-budget refit of the chain without it. Echo time and reverb decay are not
// searched blindly: they are read from the impulse response deconvolved from the two signals, then refined.
// A final pass removes any block whose removal costs less than the keep margin.
//
// The dry signal is the clean render of whatever was processed (for vitalgen: the fitted synth patch
// played from the transcribed MIDI); dry and processed must be time-aligned.
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "../dsp/analog_filters.hpp"
#include "../dsp/reverb.hpp"
#include "../dsp/saturation.hpp"
#include "../dsp/vintage_dynamics.hpp"
#include "../dsp/vintage_time.hpp"
#include "cmaes.hpp"
#include "spectral.hpp"

namespace tonic::analysis {

enum class SatType { None, Tanh, Triode, Diode, Tape, Transformer };
enum class CompType { None, Vca, Opto, Fet, VariMu };
enum class EchoType { None, Tape, Bbd };
enum class SpaceType { None, Spring, Reverb };

inline const char* name(SatType t) {
  const char* n[] = {"none", "tanh", "triode", "diode", "tape", "transformer"};
  return n[static_cast<int>(t)];
}
inline const char* name(CompType t) {
  const char* n[] = {"none", "vca", "opto", "fet", "vari-mu"};
  return n[static_cast<int>(t)];
}
inline const char* name(EchoType t) {
  const char* n[] = {"none", "tape", "bbd"};
  return n[static_cast<int>(t)];
}
inline const char* name(SpaceType t) {
  const char* n[] = {"none", "spring", "reverb"};
  return n[static_cast<int>(t)];
}

struct FxChain {
  double lowBoostDb = 0.0, airDb = 0.0;                 // EQ, 0..12 dB each
  SatType sat = SatType::None;
  double drive = 1.0;                                   // 1..8
  CompType comp = CompType::None;
  double thresholdDb = -20.0, amount = 0.5;             // -40..0 dB, 0..1
  EchoType echo = EchoType::None;
  double echoTime = 0.3, feedback = 0.3, echoMix = 0.3; // 0.05..0.8 s, 0..0.8, 0..1
  SpaceType space = SpaceType::None;
  double decay = 1.5, spaceMix = 0.3;                   // 0.3..4 s, 0..1
};

inline std::string describe(const FxChain& c) {
  char b[512];
  std::snprintf(b, sizeof b,
                "EQ low %+.1f dB, air %+.1f dB | sat %s drive %.2f | comp %s thr %.1f dB amount %.2f | echo %s %.0f ms fb %.2f mix %.2f | "
                "space %s decay %.2f s mix %.2f",
                c.lowBoostDb, c.airDb, name(c.sat), c.sat == SatType::None ? 0.0 : c.drive, name(c.comp),
                c.comp == CompType::None ? 0.0 : c.thresholdDb, c.comp == CompType::None ? 0.0 : c.amount, name(c.echo),
                c.echo == EchoType::None ? 0.0 : c.echoTime * 1000.0, c.echo == EchoType::None ? 0.0 : c.feedback,
                c.echo == EchoType::None ? 0.0 : c.echoMix, name(c.space), c.space == SpaceType::None ? 0.0 : c.decay,
                c.space == SpaceType::None ? 0.0 : c.spaceMix);
  return b;
}

// Runs the chain on a mono signal (spring and reverb: left output). Deterministic.
inline std::vector<float> applyChain(const FxChain& c, const std::vector<float>& dry, double sr) {
  std::vector<float> y(dry.size());
  dsp::PassiveEq eq;
  eq.prepare(sr);
  eq.setLow(60.0, c.lowBoostDb, 0.0);
  eq.setHighBoost(10000.0, c.airDb, 0.7);
  eq.setHighAtten(18000.0, 0.0);
  for (size_t i = 0; i < y.size(); ++i) y[i] = eq.process(dry[i]);

  if (c.sat != SatType::None) {
    if (c.sat == SatType::Tape) {
      dsp::TapeStage t; t.prepare(sr); t.setDrive(c.drive);
      for (float& v : y) v = t.process(v);
    } else if (c.sat == SatType::Transformer) {
      dsp::Transformer t; t.prepare(sr); t.setCoreCorner(40.0); t.setDrive(c.drive);
      for (float& v : y) v = t.process(v);
    } else {
      dsp::Saturator s; s.prepare(sr);
      s.setCurve(c.sat == SatType::Tanh ? dsp::SaturationCurve::Tanh : c.sat == SatType::Triode ? dsp::SaturationCurve::Triode
                                                                                                    : dsp::SaturationCurve::Diode);
      s.setDrive(c.drive);
      for (float& v : y) v = s.process(v);
    }
  }

  switch (c.comp) {
    case CompType::None: break;
    case CompType::Vca: {
      dsp::VcaCompressor k; k.prepare(sr); k.setSoftKnee(true); k.setThreshold(c.thresholdDb); k.setRatio(1.0 + 7.0 * c.amount);
      for (float& v : y) v = k.process(v);
      break;
    }
    case CompType::Opto: {
      dsp::OptoCompressor k; k.prepare(sr); k.setThreshold(c.thresholdDb); k.setPeakReduction(4.0 * c.amount);
      for (float& v : y) v = k.process(v);
      break;
    }
    case CompType::Fet: {
      dsp::FetCompressor k; k.prepare(sr); k.setThreshold(c.thresholdDb); k.setRatio(2.0 + 18.0 * c.amount);
      k.setAttack(0.0003); k.setRelease(0.12); k.setColour(0.5);
      for (float& v : y) v = k.process(v);
      break;
    }
    case CompType::VariMu: {
      dsp::VariMuCompressor k; k.prepare(sr); k.setThreshold(c.thresholdDb); k.setSlope(40.0 * c.amount); k.setTimes(0.0004, 0.4);
      for (float& v : y) v = k.process(v);
      break;
    }
  }

  auto mixIn = [](float dryV, float wetV, double mix) { return static_cast<float>(dryV * (1.0 - mix) + wetV * mix); };
  if (c.echo == EchoType::Tape) {
    dsp::TapeDelay d; d.prepare(sr, 1.0); d.setTime(c.echoTime); d.setFeedback(c.feedback); d.setDrive(1.5);
    for (float& v : y) v = mixIn(v, d.process(v), c.echoMix);
  } else if (c.echo == EchoType::Bbd) {
    dsp::BbdDelay d; d.prepare(sr); d.setTime(c.echoTime); d.setFeedback(c.feedback);
    for (float& v : y) v = mixIn(v, d.process(v), c.echoMix);
  }

  if (c.space == SpaceType::Spring) {
    dsp::SpringReverb s; s.prepare(sr); s.setDecay(c.decay);
    for (float& v : y) v = mixIn(v, s.process(v), c.spaceMix);
  } else if (c.space == SpaceType::Reverb) {
    auto r = std::make_unique<dsp::Reverb>();
    r->prepare(sr); r->setDecay(static_cast<float>(c.decay));
    for (float& v : y) { float l, rr; r->process(v, v, l, rr); v = mixIn(v, l, c.spaceMix); }
  }
  return y;
}

// ---- settings <-> unit box -------------------------------------------------------------------------

namespace fxdetail {
inline double lin(double u, double lo, double hi) { return lo + std::clamp(u, 0.0, 1.0) * (hi - lo); }
inline double unlin(double v, double lo, double hi) { return std::clamp((v - lo) / (hi - lo), 0.0, 1.0); }
inline double logm(double u, double lo, double hi) { return lo * std::pow(hi / lo, std::clamp(u, 0.0, 1.0)); }
inline double unlog(double v, double lo, double hi) { return std::clamp(std::log(v / lo) / std::log(hi / lo), 0.0, 1.0); }

// The continuous settings that are active for the chain's block types, as unit-box coordinates. The echo
// time spans [echoLo, echoHi] s (log): inferChain narrows it to a window around the measured lag, because
// the objective is many-peaked in the echo time and a free search wanders off the true lag.
inline std::vector<double> pack(const FxChain& c, double echoLo = 0.05, double echoHi = 0.8) {
  std::vector<double> x = {unlin(c.lowBoostDb, -6, 12), unlin(c.airDb, -6, 12)};
  if (c.sat != SatType::None) x.push_back(unlog(c.drive, 1.0, 8.0));
  if (c.comp != CompType::None) { x.push_back(unlin(c.thresholdDb, -40, 0)); x.push_back(c.amount); }
  if (c.echo != EchoType::None) { x.push_back(unlog(c.echoTime, echoLo, echoHi)); x.push_back(unlin(c.feedback, 0, 0.8)); x.push_back(c.echoMix); }
  if (c.space != SpaceType::None) { x.push_back(unlog(c.decay, 0.3, 4.0)); x.push_back(c.spaceMix); }
  return x;
}
inline FxChain unpack(FxChain c, const std::vector<double>& x, double echoLo = 0.05, double echoHi = 0.8) {
  size_t k = 0;
  c.lowBoostDb = lin(x[k++], -6, 12);
  c.airDb = lin(x[k++], -6, 12);
  if (c.sat != SatType::None) c.drive = logm(x[k++], 1.0, 8.0);
  if (c.comp != CompType::None) { c.thresholdDb = lin(x[k++], -40, 0); c.amount = std::clamp(x[k++], 0.0, 1.0); }
  if (c.echo != EchoType::None) { c.echoTime = logm(x[k++], echoLo, echoHi); c.feedback = lin(x[k++], 0, 0.8); c.echoMix = std::clamp(x[k++], 0.0, 1.0); }
  if (c.space != SpaceType::None) { c.decay = logm(x[k++], 0.3, 4.0); c.spaceMix = std::clamp(x[k++], 0.0, 1.0); }
  return c;
}
}  // namespace fxdetail

// Linear part of the processing as an impulse response: H = W conj(D) / (|D|^2 + eps), regularised
// deconvolution over the whole signal (the dry signal's own repetitions are divided out, unlike a plain
// cross-correlation). Echo taps show as spikes and reverberation as a dense tail; nonlinear and
// time-varying stages (saturation, compression) only add a noise floor. Returns maxLag samples.
inline std::vector<double> estimateIr(const std::vector<float>& dry, const std::vector<float>& wet, size_t maxLag) {
  size_t n = 1;
  while (n < 2 * std::max(dry.size(), wet.size())) n <<= 1;
  std::vector<std::complex<double>> D(n), W(n);
  for (size_t i = 0; i < dry.size(); ++i) D[i] = dry[i];
  for (size_t i = 0; i < wet.size(); ++i) W[i] = wet[i];
  fft(D);
  fft(W);
  double p = 0;
  for (const auto& v : D) p += std::norm(v);
  const double eps = 1e-3 * p / double(n);
  std::vector<std::complex<double>> H(n);
  // Inverse transform by conjugating, transforming forward and dividing by n (h is real).
  for (size_t k = 0; k < n; ++k) H[k] = std::conj(W[k] * std::conj(D[k]) / (std::norm(D[k]) + eps));
  fft(H);
  std::vector<double> h(std::min(maxLag, n));
  for (size_t i = 0; i < h.size(); ++i) h[i] = H[i].real() / double(n);
  return h;
}

struct IrFeatures {
  int direct = 0;           // sample of the direct path (the chain's latency)
  double directGain = 0;    // burst amplitude there (energy over +/- 1 ms)
  bool echo = false;
  double echoTime = 0;      // s, from the direct path
  double echoGain = 0;      // |h| at the first echo
  double secondGain = 0;    // |h| around twice the echo time
  bool echoFromEnvelope = false;  // found by the envelope detector (a wobbling, e.g. tape, echo)
  double tailDecay = 0;     // s, RT60 of the dense tail (Schroeder early decay, -5 to -15 dB x 6), if any
};

// The strongest echo in an impulse response `h` sampled at `rate`: a burst of energy (summed over
// +/- halfWindow s) between 60 ms and 0.8 s after the direct path that stands well above the level
// around it (reverb tails are dense; echoes are not). Not an echo: a burst with a comparable one at half
// its time, i.e. a short loop repeating (a spring repeats every ~46 ms, under the 60 ms floor). Contrast
// is the burst's level over the 90th percentile of the search range.
struct EchoPeak {
  bool found = false;
  double time = 0, gain = 0, second = 0, direct = 0, contrast = 0;  // contrast: gain over the 90th percentile
};
inline EchoPeak findEcho(const std::vector<double>& h, double rate, int directAt, double halfWindow, double minContrast) {
  EchoPeak e;
  const size_t half = static_cast<size_t>(halfWindow * rate), d = size_t(directAt);
  std::vector<double> cum(h.size() + 1, 0.0);
  for (size_t i = 0; i < h.size(); ++i) cum[i + 1] = cum[i] + h[i] * h[i];
  auto amp = [&](size_t c) {
    const size_t a = c > half ? c - half : 0, b = std::min(h.size(), c + half + 1);
    return std::sqrt(cum[b] - cum[a]);
  };
  e.direct = amp(d);
  const size_t lo = d + size_t(0.06 * rate), hi = std::min(h.size(), d + size_t(0.8 * rate));
  if (lo >= hi) return e;
  std::vector<double> mag;
  size_t at = lo;
  for (size_t i = lo; i < hi; ++i) {
    mag.push_back(amp(i));
    if (mag.back() > e.gain) { e.gain = mag.back(); at = i; }
  }
  std::vector<double> sorted = mag;
  std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() * 9 / 10), sorted.end());
  const double p90 = sorted[sorted.size() * 9 / 10];
  const size_t mid = d + (at - d) / 2;
  double halfAmp = 0;
  for (size_t i = mid > 2 * half + 2 ? mid - 2 * half - 2 : 0; i <= std::min(h.size() - 1, mid + 2 * half + 2); ++i) halfAmp = std::max(halfAmp, amp(i));
  e.contrast = e.gain / std::max(p90, 1e-30);
  e.found = e.gain > 0.05 * e.direct && e.contrast >= minContrast && halfAmp < 0.5 * e.gain;
  if (!e.found) return e;
  // Time from the largest single sample near the burst (the burst centre can sit off the peak).
  size_t peak = at;
  for (size_t i = at > half ? at - half : 0; i <= std::min(h.size() - 1, at + half); ++i)
    if (std::fabs(h[i]) > std::fabs(h[peak])) peak = i;
  e.time = double(peak - d) / rate;
  const size_t two = 2 * peak - d;
  for (size_t i = two > 2 * half + 2 ? two - 2 * half - 2 : 0; i < std::min(h.size(), two + 2 * half + 3); ++i) e.second = std::max(e.second, amp(i));
  return e;
}

// Amplitude envelope at about 1 kHz (|x| through two 40 Hz one-poles), mean removed. Echo detection on
// envelopes survives wow and flutter, which phase-modulate an echo out of correlation at audio rate.
inline std::vector<float> envelopeKHz(const std::vector<float>& x, double sr, int& decimation) {
  decimation = std::max(1, static_cast<int>(std::lround(sr / 1000.0)));
  const double a = std::exp(-dsp::kTwoPi * 40.0 / sr);
  double s1 = 0, s2 = 0, mean = 0;
  std::vector<float> e;
  for (size_t i = 0; i < x.size(); ++i) {
    s1 = a * s1 + (1 - a) * std::fabs(double(x[i]));
    s2 = a * s2 + (1 - a) * s1;
    if (i % size_t(decimation) == 0) { e.push_back(static_cast<float>(s2)); mean += s2; }
  }
  if (!e.empty()) mean /= double(e.size());
  for (float& v : e) v = static_cast<float>(v - mean);
  return e;
}

inline IrFeatures irFeatures(const std::vector<double>& h, double sr) {
  IrFeatures f;
  const size_t dEnd = std::min(h.size(), static_cast<size_t>(0.01 * sr));
  for (size_t i = 0; i < dEnd; ++i)
    if (std::fabs(h[i]) > f.directGain) { f.directGain = std::fabs(h[i]); f.direct = int(i); }
  // Audio rate: only clean, strong echoes (wow smears tape echoes; reverb reflections reach contrast ~9).
  const EchoPeak p = findEcho(h, sr, f.direct, 0.00025, 12.0);
  f.echo = p.found;
  f.echoTime = p.time;
  f.echoGain = p.gain;
  f.secondGain = p.second;
  f.directGain = p.direct;
  // Dense tail: Schroeder decay of h from 5 ms after the direct path, echo spikes left out.
  const size_t s0 = size_t(f.direct) + size_t(0.005 * sr);
  std::vector<double> e(h.size(), 0.0);
  double acc = 0;
  for (size_t i = h.size(); i-- > s0;) {
    bool spike = false;
    if (f.echo)
      for (int k = 1; k <= 8 && !spike; ++k) spike = std::fabs(double(i) - (f.direct + k * f.echoTime * sr)) < 0.003 * sr;
    if (!spike) acc += h[i] * h[i];
    e[i] = acc;
  }
  if (acc > 1e-6 * f.directGain * f.directGain && s0 < e.size()) {
    // Early decay (-5 to -15 dB, x 6): the deconvolution's noise floor stretches the later part.
    double t5 = -1, t15 = -1;
    for (size_t i = s0; i < e.size(); ++i) {
      const double db = 10.0 * std::log10(std::max(e[i], 1e-30) / acc);
      if (t5 < 0 && db <= -5.0) t5 = double(i) / sr;
      if (t15 < 0 && db <= -15.0) { t15 = double(i) / sr; break; }
    }
    if (t5 > 0 && t15 > t5) f.tailDecay = 6.0 * (t15 - t5);
  }
  return f;
}

// Impulse-response analysis of a dry / processed pair: audio-rate deconvolution, and when it finds no echo,
// the same on amplitude envelopes (for echoes smeared by wow and flutter).
inline IrFeatures analyseIr(const std::vector<float>& dry, const std::vector<float>& wet, double sr) {
  IrFeatures f = irFeatures(estimateIr(dry, wet, static_cast<size_t>(1.5 * sr)), sr);
  if (f.echo) return f;
  int dec = 1;
  const auto ed = envelopeKHz(dry, sr, dec), ew = envelopeKHz(wet, sr, dec);
  const double rate = sr / dec;
  const auto he = estimateIr(ed, ew, static_cast<size_t>(1.5 * rate));
  int direct = 0;
  for (int i = 0; i < std::min<int>(10, int(he.size())); ++i)
    if (std::fabs(he[size_t(i)]) > std::fabs(he[size_t(direct)])) direct = i;
  // Envelopes: clear bursts only (true tape echoes reach contrast 3-5 here, but so do some reverbs and
  // compressors). Weaker echoes are left to the screening in inferChain.
  const EchoPeak p = findEcho(he, rate, direct, 0.002, 6.0);
  if (p.found) {
    f.echo = true;
    f.echoFromEnvelope = true;
    f.echoTime = p.time;
    f.echoGain = p.gain / std::max(p.direct, 1e-12) * f.directGain;  // relative level carried over
    f.secondGain = p.second / std::max(p.direct, 1e-12) * f.directGain;
  }
  return f;
}

// Candidate echo lags (s) for screening: the strongest bursts of the audio-rate impulse response and of
// the envelope impulse response between 60 ms and 0.8 s, at least 5 ms apart. Echoes that neither
// detector can confirm on its own (wow-smeared tape echoes) are usually among these; the objective decides.
inline std::vector<double> echoLagCandidates(const std::vector<float>& dry, const std::vector<float>& wet, double sr, int fine = 8,
                                             int coarse = 3) {
  std::vector<double> lags;
  auto take = [&](const std::vector<double>& h, double rate, double halfWindow, int count) {
    int direct = 0;
    const int dEnd = std::min<int>(int(h.size()), std::max(10, int(0.01 * rate)));
    for (int i = 0; i < dEnd; ++i) if (std::fabs(h[size_t(i)]) > std::fabs(h[size_t(direct)])) direct = i;
    const size_t half = std::max<size_t>(1, size_t(halfWindow * rate));
    std::vector<double> cum(h.size() + 1, 0.0);
    for (size_t i = 0; i < h.size(); ++i) cum[i + 1] = cum[i] + h[i] * h[i];
    std::vector<std::pair<double, size_t>> peaks;
    const size_t lo = size_t(direct) + size_t(0.06 * rate), hi = std::min(h.size(), size_t(direct) + size_t(0.8 * rate));
    for (size_t i = lo; i < hi; ++i) {
      const size_t a = i > half ? i - half : 0, b = std::min(h.size(), i + half + 1);
      peaks.push_back({cum[b] - cum[a], i});
    }
    std::sort(peaks.begin(), peaks.end(), std::greater<>());
    int added = 0;
    for (const auto& [e, i] : peaks) {
      const double t = double(i - size_t(direct)) / rate;
      bool near = false;
      for (double l : lags) near |= std::fabs(l - t) < 0.005;
      if (near) continue;
      lags.push_back(t);
      if (++added == count) break;
    }
  };
  take(estimateIr(dry, wet, static_cast<size_t>(1.0 * sr)), sr, 0.00025, fine);
  int dec = 1;
  const auto ed = envelopeKHz(dry, sr, dec), ew = envelopeKHz(wet, sr, dec);
  take(estimateIr(ed, ew, static_cast<size_t>(1.0 * sr / dec)), sr / dec, 0.002, coarse);
  return lags;
}

struct InferOptions {
  int evalsPerFit = 120;
  int threads = 1;
  double keepRatio = 0.9;  // a block is kept only if it brings the distance below keepRatio x without it
  unsigned seed = 1;
  // Independent searches (seeds seed, seed + 1000003, ...); the one with the lowest distance wins. The
  // greedy search occasionally drops a block or keeps a wrong neighbour, and those runs fit worse, so the
  // best of three is far more reliable than one (and costs three times as much).
  int restarts = 1;
  std::function<void(const std::string&)> log;
};

struct InferResult {
  FxChain chain;
  double distance = 0.0;     // STFT distance of the estimated chain's output to the processed signal
  double dryDistance = 0.0;  // distance of the dry signal itself (no processing)
  int evals = 0;
  IrFeatures ir;             // what the impulse-response analysis saw
};

// Blocks whose fitted settings make them inaudible count as absent.
inline FxChain withoutInaudible(FxChain c) {
  if (c.sat != SatType::None && c.drive < 1.25) c.sat = SatType::None;
  if (c.comp != CompType::None && c.amount < 0.08) c.comp = CompType::None;
  if (c.echo != EchoType::None && c.echoMix < 0.04) c.echo = EchoType::None;
  if (c.space != SpaceType::None && c.spaceMix < 0.04) c.space = SpaceType::None;
  return c;
}

namespace fxdetail {
inline InferResult inferOnce(const std::vector<float>& dry, const std::vector<float>& wet, double sr, const InferOptions& opt) {
  const SpectralTarget target = analyse(wet);
  InferResult r;
  auto score = [&](const FxChain& c) { return stftDistance(target, applyChain(c, dry, sr)); };
  auto say = [&](const std::string& s) { if (opt.log) opt.log(s); };
  unsigned fits = 0;
  // The echo time is searched only within +/- 4 % of its anchor (the measured lag the echo was fitted
  // from): the objective is many-peaked in the echo time, and a free search wanders off the true lag. Both
  // detectors place a lag to within about a millisecond; 4 % leaves room for wow and flutter.
  double anchor = 0.0;  // of the current best chain (0: no echo)
  auto fit = [&](FxChain c, double at = -1.0) {
    if (at < 0.0) at = anchor;
    const double echoLo = at > 0.0 ? std::max(0.05, at * 0.96) : 0.05, echoHi = at > 0.0 ? std::min(0.8, at * 1.04) : 0.8;
    CmaesOptions co;
    co.maxEvals = opt.evalsPerFit;
    co.threads = opt.threads;
    co.seed = uint64_t(opt.seed) * 131u + (fits++);
    co.sigma0 = 0.15;
    const auto res = minimizeCmaes(fxdetail::pack(c, echoLo, echoHi),
                                   [&](const std::vector<double>& x) { return score(fxdetail::unpack(c, x, echoLo, echoHi)); }, co);
    r.evals += res.evals;
    return std::make_pair(fxdetail::unpack(c, res.best, echoLo, echoHi), res.bestValue);
  };

  r.dryDistance = score(FxChain{});
  r.ir = analyseIr(dry, wet, sr);
  const IrFeatures ir = r.ir;
  say("IR: direct " + std::to_string(ir.direct) + ", echo " + (ir.echo ? std::to_string(ir.echoTime * 1000) + " ms" : "none") +
      ", tail decay " + std::to_string(ir.tailDecay) + " s");
  auto [best, bestD] = fit(FxChain{});  // EQ only
  say("EQ: " + std::to_string(bestD) + "  (dry " + std::to_string(r.dryDistance) + ")");

  // One slot: refit the current chain with the same budget a candidate gets (so a candidate wins on
  // structure, not on extra search), then keep the best candidate if it clearly beats that.
  // `anchors` (echo slot): each candidate's echo anchor; otherwise candidates keep the current one.
  auto trySlot = [&](const char* slot, const std::vector<std::function<FxChain(FxChain)>>& candidates,
                     const std::vector<double>& anchors = {}) {
    auto [control, controlD] = fit(best);
    if (controlD < bestD) { best = control; bestD = controlD; }
    FxChain winner = best;
    double winnerD = bestD, winnerAnchor = anchor;
    for (size_t i = 0; i < candidates.size(); ++i) {
      const double at = i < anchors.size() ? anchors[i] : anchor;
      auto [c, d] = fit(candidates[i](best), at);
      c = withoutInaudible(c);
      say(std::string(slot) + " candidate: " + std::to_string(d) + "  " + describe(c));
      if (d < winnerD) { winner = c; winnerD = d; winnerAnchor = c.echo == EchoType::None ? 0.0 : at; }
    }
    if (winnerD < opt.keepRatio * bestD) { best = winner; bestD = winnerD; anchor = winnerAnchor; }
    say(std::string(slot) + " -> " + describe(best) + "  " + std::to_string(bestD));
  };

  // Echo: a detected echo is fitted directly; otherwise candidate lags are screened with the objective
  // itself (no fitting: a few mixes and both echo types per lag), and the three best lags that clearly
  // lower the distance are each fitted (with both echo types): the screen ranks lags roughly, the fits
  // decide, and a lag cannot be corrected once fitted (see the anchor above).
  struct Lag { double d, time, mix; };
  std::vector<Lag> lags;
  std::vector<double> lagCandidates;
  double echoFb = 0.3;
  if (ir.echo) {
    lags.push_back({0.0, ir.echoTime, ir.echoGain / (ir.directGain + ir.echoGain)});
    echoFb = std::clamp(ir.secondGain / std::max(ir.echoGain, 1e-9), 0.0, 0.8);
  } else {
    lagCandidates = echoLagCandidates(dry, wet, sr);
    for (double lag : lagCandidates) {
      Lag l{bestD, lag, 0.3};
      for (EchoType t : {EchoType::Tape, EchoType::Bbd})
        for (double mix : {0.15, 0.3, 0.5}) {
          FxChain c = best;
          c.echo = t; c.echoTime = lag; c.echoMix = mix; c.feedback = 0.3;
          const double d = score(c);
          ++r.evals;
          if (d < l.d) { l.d = d; l.mix = mix; }
        }
      if (l.d <= 0.97 * bestD) lags.push_back(l);
    }
    std::stable_sort(lags.begin(), lags.end(), [](const Lag& a, const Lag& b) { return a.d < b.d; });
    if (lags.size() > 3) lags.resize(3);
    std::string list;
    for (const auto& l : lags) list += " " + std::to_string(l.time * 1000) + " ms (" + std::to_string(l.d) + ")";
    say("echo screening vs " + std::to_string(bestD) + ":" + (list.empty() ? std::string(" none") : list));
  }
  if (!lags.empty()) {
    std::vector<std::function<FxChain(FxChain)>> makes;
    std::vector<double> anchors;
    for (const auto& l : lags)
      for (EchoType t : {EchoType::Tape, EchoType::Bbd}) {
        makes.push_back([=](FxChain c) { c.echo = t; c.echoTime = l.time; c.feedback = echoFb; c.echoMix = l.mix; return c; });
        anchors.push_back(l.time);
      }
    trySlot("echo", makes, anchors);
  }
  const double decay0 = ir.tailDecay > 0.3 ? std::min(ir.tailDecay, 4.0) : 1.5;
  trySlot("space", {[&](FxChain c) { c.space = SpaceType::Spring; c.decay = decay0; c.spaceMix = 0.3; return c; },
                    [&](FxChain c) { c.space = SpaceType::Reverb; c.decay = decay0; c.spaceMix = 0.3; return c; }});
  trySlot("comp", {[](FxChain c) { c.comp = CompType::Vca; return c; }, [](FxChain c) { c.comp = CompType::Opto; return c; },
                   [](FxChain c) { c.comp = CompType::Fet; return c; }, [](FxChain c) { c.comp = CompType::VariMu; return c; }});
  trySlot("sat", {[](FxChain c) { c.sat = SatType::Tanh; c.drive = 3; return c; }, [](FxChain c) { c.sat = SatType::Triode; c.drive = 3; return c; },
                  [](FxChain c) { c.sat = SatType::Diode; c.drive = 3; return c; }, [](FxChain c) { c.sat = SatType::Tape; c.drive = 3; return c; },
                  [](FxChain c) { c.sat = SatType::Transformer; c.drive = 3; return c; }});

  // Prune: a kept block whose removal (with a refit) costs less than the keep margin goes.
  auto [polished, pd] = fit(best);
  if (pd < bestD) { best = polished; bestD = pd; }

  // Lag re-check: the echo screen above ranks lags on a chain of EQ only, where a wrong lag (often a
  // fraction of the true one) can win by a hair and the true one can rank low. With every other block in
  // place the ranking is reliable, so every candidate lag is screened again on the full chain (scored,
  // not fitted), and the two best other lags are fitted. One replaces the current lag if it fits better,
  // or adds an echo the slot left out if it clears the keep margin. A directly detected echo is not
  // re-checked.
  if (!lagCandidates.empty()) {
    const FxChain base = best;
    const double baseD = bestD;
    std::vector<Lag> again;
    for (double lag : lagCandidates) {
      if (base.echo != EchoType::None && std::fabs(lag - anchor) < 0.005) continue;
      Lag l{1e300, lag, 0.3};
      for (EchoType t : {EchoType::Tape, EchoType::Bbd}) {
        if (base.echo != EchoType::None && t != base.echo) continue;
        for (double mix : {0.15, 0.3, 0.5}) {
          FxChain c = base;
          c.echo = t; c.echoTime = lag; c.echoMix = mix;
          if (base.echo == EchoType::None) c.feedback = 0.3;
          const double d = score(c);
          ++r.evals;
          if (d < l.d) { l.d = d; l.mix = mix; }
        }
      }
      if (l.d < 1e300) again.push_back(l);
    }
    std::stable_sort(again.begin(), again.end(), [](const Lag& a, const Lag& b) { return a.d < b.d; });
    if (again.size() > 2) again.resize(2);
    for (const auto& l : again)
      for (EchoType t : {EchoType::Tape, EchoType::Bbd}) {
        if (base.echo != EchoType::None && t != base.echo) continue;
        FxChain c = base;
        c.echo = t; c.echoTime = l.time; c.echoMix = l.mix;
        if (base.echo == EchoType::None) c.feedback = echoFb;
        auto [cl, dl] = fit(c, l.time);
        cl = withoutInaudible(cl);
        say("lag re-check: " + std::to_string(dl) + " vs " + std::to_string(bestD) + "  " + describe(cl));
        const double need = base.echo == EchoType::None ? opt.keepRatio * baseD : bestD;
        if (dl < need && dl < bestD && cl.echo != EchoType::None) { best = cl; bestD = dl; anchor = l.time; }
      }
  }
  const std::vector<std::function<bool(FxChain&)>> removers = {
      [](FxChain& c) { if (c.sat == SatType::None) return false; c.sat = SatType::None; return true; },
      [](FxChain& c) { if (c.comp == CompType::None) return false; c.comp = CompType::None; return true; },
      [](FxChain& c) { if (c.echo == EchoType::None) return false; c.echo = EchoType::None; return true; },
      [](FxChain& c) { if (c.space == SpaceType::None) return false; c.space = SpaceType::None; return true; }};
  for (const auto& remove : removers) {
    FxChain c = best;
    if (!remove(c)) continue;
    auto [cr, dr] = fit(c);
    say("prune test: " + std::to_string(dr) + " vs " + std::to_string(bestD));
    if (dr * opt.keepRatio < bestD) { best = cr; bestD = dr; }
  }
  r.chain = withoutInaudible(best);
  r.distance = bestD;
  return r;
}
}  // namespace fxdetail

inline InferResult inferChain(const std::vector<float>& dry, const std::vector<float>& wet, double sr, const InferOptions& opt = {}) {
  InferResult best;
  int evals = 0;
  for (int k = 0; k < std::max(1, opt.restarts); ++k) {
    InferOptions o = opt;
    o.seed = opt.seed + unsigned(k) * 1000003u;
    if (opt.restarts > 1) o.log = [&](const std::string& s) { if (opt.log) opt.log("[" + std::to_string(k + 1) + "] " + s); };
    InferResult r = fxdetail::inferOnce(dry, wet, sr, o);
    evals += r.evals;
    if (k == 0 || r.distance < best.distance) best = r;
  }
  best.evals = evals;
  return best;
}

// ---- synthetic material for the dataset ----------------------------------------------------------

namespace fxdetail {
struct Uniform {  // portable: the same sequence on every platform (no std distributions)
  explicit Uniform(uint64_t seed) : g(seed) {}
  double uniform() { return static_cast<double>(g() >> 11) * (1.0 / 9007199254740992.0); }
  std::mt19937_64 g;
};
}  // namespace fxdetail

// A deterministic dry phrase: notes of random pitch, length, accent and timbre (saw / square through a
// low-pass with an envelope), separated by gaps so decays and echoes are exposed; the last 30 % is silence.
inline std::vector<float> dryPhrase(unsigned seed, double seconds, double sr) {
  fxdetail::Uniform rng(seed);
  std::vector<float> x(static_cast<size_t>(seconds * sr), 0.f);
  size_t at = static_cast<size_t>(0.02 * sr);
  const size_t stop = static_cast<size_t>(0.7 * double(x.size()));  // the last 30 % stays silent: tails show
  while (at < stop) {
    const double len = 0.08 + 0.35 * rng.uniform(), gap = 0.05 + 0.3 * rng.uniform();
    const double hz = 110.0 * std::pow(2.0, std::floor(rng.uniform() * 24.0) / 12.0);
    const double amp = 0.15 + 0.75 * rng.uniform();
    const bool square = rng.uniform() < 0.5;
    dsp::Svf f;
    f.prepare(sr);
    f.setQ(1.0);
    double ph = 0.0;
    const size_t n = static_cast<size_t>(len * sr);
    for (size_t i = 0; i < n && at + i < stop; ++i) {
      const double t = double(i) / sr, env = std::min(1.0, t / 0.003) * std::exp(-t / (0.4 * len + 0.05));
      ph += hz / sr;
      ph -= std::floor(ph);
      const double raw = square ? (ph < 0.5 ? 1.0 : -1.0) : 2.0 * ph - 1.0;
      f.setCutoff(300.0 + 5000.0 * env);
      x[at + i] = static_cast<float>(amp * env * f.processLow(static_cast<float>(raw)));
    }
    at += static_cast<size_t>((len + gap) * sr);
  }
  return x;
}

// A random chain with each slot present at probability 1/2 and settings away from the extremes, so a
// present block is audible.
inline FxChain randomChain(unsigned seed) {
  fxdetail::Uniform rng(seed * 7919u + 13u);
  auto u = [&](double lo, double hi) { return lo + (hi - lo) * rng.uniform(); };
  FxChain c;
  c.lowBoostDb = std::round(u(0, 9) * 2) / 2;
  c.airDb = std::round(u(0, 9) * 2) / 2;
  if (rng.uniform() < 0.5) { c.sat = static_cast<SatType>(1 + int(rng.uniform() * 5) % 5); c.drive = u(2.5, 6.0); }
  if (rng.uniform() < 0.5) { c.comp = static_cast<CompType>(1 + int(rng.uniform() * 4) % 4); c.thresholdDb = u(-34, -18); c.amount = u(0.4, 0.9); }
  if (rng.uniform() < 0.5) { c.echo = static_cast<EchoType>(1 + int(rng.uniform() * 2) % 2); c.echoTime = u(0.12, 0.5); c.feedback = u(0.15, 0.5); c.echoMix = u(0.25, 0.5); }
  if (rng.uniform() < 0.5) { c.space = static_cast<SpaceType>(1 + int(rng.uniform() * 2) % 2); c.decay = u(0.8, 3.0); c.spaceMix = u(0.2, 0.45); }
  return c;
}

}  // namespace tonic::analysis
