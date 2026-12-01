// Loudness metering per ITU-R BS.1770-4 / EBU R128: K-weighting, momentary (400 ms) and short-term (3 s)
// loudness, gated integrated loudness, plus plain RMS (300 ms) and sample peak.
//
// Energies are collected in 100 ms steps (the 75 % overlap of BS.1770's 400 ms gating blocks). Integrated
// loudness uses a fixed histogram of block loudness (0.1 LU bins from -70 to +10 LUFS) with the absolute
// gate (-70 LUFS) and the relative gate (-10 LU), so it never allocates after prepare() and runs for any
// length of programme. Bin quantisation only affects which blocks pass the relative gate; the energy sums
// themselves are exact.
//
// K-weighting coefficients are computed for the actual sample rate from the analogue prototypes (the same
// formulas as libebur128), so 44.1, 48 and 96 kHz all meter correctly. Channel weights are 1.0 (L, R, C);
// surround channels are not modelled.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "math.hpp"

namespace tonic::dsp {

// Second-order section, transposed direct form II, double precision.
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  double z1 = 0, z2 = 0;
  double process(double x) {
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void reset() { z1 = z2 = 0; }
};

// BS.1770 K-weighting: a high shelf (+4 dB above ~1.5 kHz, the head) followed by the RLB high-pass.
struct KWeighting {
  Biquad shelf, highpass;
  void prepare(double sampleRate) {
    {
      const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
      const double K = std::tan(kPi * f0 / sampleRate);
      const double Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
      const double a0 = 1.0 + K / Q + K * K;
      shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
      shelf.b1 = 2.0 * (K * K - Vh) / a0;
      shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
      shelf.a1 = 2.0 * (K * K - 1.0) / a0;
      shelf.a2 = (1.0 - K / Q + K * K) / a0;
    }
    {
      const double f0 = 38.13547087602444, Q = 0.5003270373238773;
      const double K = std::tan(kPi * f0 / sampleRate);
      const double a0 = 1.0 + K / Q + K * K;
      highpass.b0 = 1.0;
      highpass.b1 = -2.0;
      highpass.b2 = 1.0;
      highpass.a1 = 2.0 * (K * K - 1.0) / a0;
      highpass.a2 = (1.0 - K / Q + K * K) / a0;
    }
    reset();
  }
  double process(double x) { return highpass.process(shelf.process(x)); }
  void reset() { shelf.reset(); highpass.reset(); }
};

struct LoudnessValues {
  float momentary = -120.f;   // LUFS, last 400 ms
  float shortTerm = -120.f;   // LUFS, last 3 s
  float integrated = -120.f;  // LUFS, gated, since the last reset
  float rmsDb = -120.f;       // dBFS, unweighted, last 300 ms (all channels)
  float peakDb = -120.f;      // dBFS, sample peak since the previous 100 ms step
};

class LoudnessMeter {
 public:
  static constexpr int kMaxChannels = 8;
  static constexpr int kSteps = 30;  // 100 ms steps kept: 3 s for short-term loudness
  static constexpr double kHistLo = -70.0, kHistHi = 10.0, kHistStep = 0.1;
  static constexpr int kBins = static_cast<int>((kHistHi - kHistLo) / kHistStep);

  // Control thread.
  void prepare(double sampleRate, int channels) {
    channels_ = std::clamp(channels, 1, kMaxChannels);
    stepLen_ = std::max(1, static_cast<int>(std::lround(sampleRate * 0.1)));
    for (auto& k : kw_) k.prepare(sampleRate);
    reset();
  }
  void reset() {
    for (auto& k : kw_) k.reset();
    stepK_.fill(0.0);
    stepRaw_.fill(0.0);
    accK_ = accRaw_ = 0.0;
    peak_ = 0.f;
    pos_ = 0;
    stepsSeen_ = 0;
    resetIntegrated();
    values_ = {};
  }
  void resetIntegrated() {
    histCount_.fill(0);
    histEnergy_.fill(0.0);
  }

  // Audio thread: one frame, channel samples in ch[0..channels). Returns true when a 100 ms step completed
  // and values() changed.
  bool process(const float* ch) {
    for (int c = 0; c < channels_; ++c) {
      const double y = kw_[static_cast<size_t>(c)].process(ch[c]);
      accK_ += y * y;
      accRaw_ += double(ch[c]) * ch[c];
      peak_ = std::max(peak_, std::fabs(ch[c]));
    }
    if (++pos_ < stepLen_) return false;
    finishStep();
    return true;
  }

  const LoudnessValues& values() const { return values_; }

  static double lufs(double meanSquareSum) { return meanSquareSum > 0 ? -0.691 + 10.0 * std::log10(meanSquareSum) : -120.0; }

 private:
  void finishStep() {
    // Mean square per channel summed over channels (BS.1770 with unit channel weights).
    const size_t slot = static_cast<size_t>(stepsSeen_ % kSteps);
    stepK_[slot] = accK_ / stepLen_;
    stepRaw_[slot] = accRaw_ / stepLen_;
    ++stepsSeen_;
    accK_ = accRaw_ = 0.0;
    pos_ = 0;

    const double block = mean(stepK_, 4);  // 400 ms
    values_.momentary = static_cast<float>(stepsSeen_ >= 4 ? lufs(block) : -120.0);
    values_.shortTerm = static_cast<float>(stepsSeen_ >= kSteps ? lufs(mean(stepK_, kSteps)) : -120.0);
    const double raw = mean(stepRaw_, 3) / channels_;
    values_.rmsDb = static_cast<float>(raw > 0 ? 10.0 * std::log10(raw) : -120.0);
    values_.peakDb = static_cast<float>(peak_ > 0 ? 20.0 * std::log10(peak_) : -120.0);
    peak_ = 0.f;

    if (stepsSeen_ >= 4) {  // every completed 400 ms block enters the integrated histogram
      const double l = lufs(block);
      if (l > kHistLo) {
        const int bin = std::clamp(static_cast<int>((l - kHistLo) / kHistStep), 0, kBins - 1);
        ++histCount_[static_cast<size_t>(bin)];
        histEnergy_[static_cast<size_t>(bin)] += block;
      }
      values_.integrated = static_cast<float>(integrated());
    }
  }

  double mean(const std::array<double, kSteps>& steps, int n) const {
    double s = 0;
    for (int k = 0; k < n; ++k) s += steps[static_cast<size_t>((stepsSeen_ - 1 - k + kSteps * 4) % kSteps)];
    return s / n;
  }

  // Two-pass gating: absolute gate already applied at insertion; relative gate at (ungated mean - 10 LU).
  double integrated() const {
    double e = 0;
    long long n = 0;
    for (int b = 0; b < kBins; ++b) { e += histEnergy_[static_cast<size_t>(b)]; n += histCount_[static_cast<size_t>(b)]; }
    if (n == 0) return -120.0;
    const double gate = lufs(e / double(n)) - 10.0;
    e = 0;
    n = 0;
    for (int b = 0; b < kBins; ++b) {
      if (kHistLo + (b + 0.5) * kHistStep < gate) continue;  // bin centre below the relative gate
      e += histEnergy_[static_cast<size_t>(b)];
      n += histCount_[static_cast<size_t>(b)];
    }
    return n ? lufs(e / double(n)) : -120.0;
  }

  int channels_ = 2, stepLen_ = 4800, pos_ = 0;
  long long stepsSeen_ = 0;
  std::array<KWeighting, kMaxChannels> kw_{};
  std::array<double, kSteps> stepK_{}, stepRaw_{};
  double accK_ = 0, accRaw_ = 0;
  float peak_ = 0.f;
  std::array<long long, kBins> histCount_{};
  std::array<double, kBins> histEnergy_{};
  LoudnessValues values_;
};

}  // namespace tonic::dsp
