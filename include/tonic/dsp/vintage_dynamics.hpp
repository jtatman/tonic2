// Vintage compressor topologies, each defined by its detector, its gain law and its ballistics, written
// down so the bench can check them (tests/vintage_tests.cpp). Mono kernels; levels in dBFS, times in s.
//
// VcaCompressor    feed-forward, true-RMS detector (the classic VCA program compressor):
//                    m = c m + (1 - c) x^2 (tau = rms time), L = 10 log10 m
//                    reduction = (L - T)(1 - 1/R) above T, optional 10 dB quadratic soft knee
//                  It reacts to RMS, not peaks: a sine starts compressing 3.01 dB later than a peak
//                  detector would (sine RMS = peak - 3.01 dB), a square at its peak level.
// OptoCompressor   feedback (detector on the output), electro-optical cell with memory:
//                    r = S max(0, Lout - T)          S = peak-reduction gain, dB per dB
//                  In feedback the static slope is 1 / (1 + S) (r = S (Lin - r - T) => r = S (Lin - T)/(1 + S)).
//                  The cell: fast part f (attack 10 ms, release 60 ms) and a slow part that charges from
//                  the fast part (tau 1.5 s up and down); reduction = 0.6 f + 0.4 slow. A short burst
//                  releases fast; a long hold charges the slow part and releases in two stages
//                  (about 105 ms to 50 % recovery, 2.1 s to 90 %), the program-dependent release of opto units.
// FetCompressor    feed-forward peak detector, very fast attack (20 us - 1 ms), 6 dB soft knee, plus the FET
//                  gain element's even-order distortion, which grows with gain reduction:
//                    y = g x + d (1 - g) (g x)^2    => H2 / H1 = d (1 - g) g A / 2
// VariMuCompressor variable-mu (remote-cutoff tube) gain law: the control voltage is the detected
//                  amplitude above threshold, and the tube's gain falls exponentially with it:
//                    reduction dB = K max(0, a - 10^(T/20))   (a = detected peak amplitude, K dB per unit)
//                  so the ratio rises continuously with level: a knee that never ends.
//
// All use the smooth decoupled peak ballistics of dynamics.hpp where they have attack and release.
#pragma once

#include <algorithm>
#include <cmath>

#include "math.hpp"
#include "saturation.hpp"

namespace tonic::dsp {

// p = max(v, aR p + (1 - aR) v); out = aA out + (1 - aA) p.
struct DecoupledPeak {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; set(attack_, release_); }
  void reset() { p_ = out_ = 0.0; }
  void set(double attack, double release) {
    attack_ = attack; release_ = release;
    aA_ = coef(attack); aR_ = coef(release);
  }
  double process(double v) {
    p_ = std::max(v, aR_ * p_ + (1.0 - aR_) * v);
    out_ = aA_ * out_ + (1.0 - aA_) * p_;
    return out_;
  }
  double value() const { return out_; }
  void adoptState(const DecoupledPeak& o) { p_ = o.p_; out_ = o.out_; }

 private:
  double coef(double s) const { return s > 0.0 ? std::exp(-1.0 / (s * sampleRate_)) : 0.0; }
  double sampleRate_ = 48000.0, attack_ = 0.005, release_ = 0.1, aA_ = 0.0, aR_ = 0.0, p_ = 0.0, out_ = 0.0;
};

inline double overToReduction(double over, double ratio, double knee) {
  const double slope = 1.0 - 1.0 / std::max(ratio, 1.0);
  if (knee > 0.0) {
    if (2.0 * over < -knee) return 0.0;
    if (2.0 * over <= knee) { const double x = over + 0.5 * knee; return slope * x * x / (2.0 * knee); }
    return slope * over;
  }
  return over > 0.0 ? slope * over : 0.0;
}

struct VcaCompressor {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; setRmsTime(rmsTime_); reset(); }
  void reset() { ms_ = 0.0; }
  void setThreshold(double db) { threshold_ = db; }
  void setRatio(double r) { ratio_ = std::max(r, 1.0); }
  void setSoftKnee(bool on) { knee_ = on ? 10.0 : 0.0; }
  void setRmsTime(double s) { rmsTime_ = s; c_ = std::exp(-1.0 / (std::max(s, 1e-4) * sampleRate_)); }
  void setMakeup(double db) { makeup_ = db; }
  float process(float x) {
    ms_ = c_ * ms_ + (1.0 - c_) * double(x) * x;
    reductionDb_ = overToReduction(10.0 * std::log10(std::max(ms_, 1e-24)) - threshold_, ratio_, knee_);
    return static_cast<float>(x * std::pow(10.0, (makeup_ - reductionDb_) / 20.0));
  }
  double gainReductionDb() const { return reductionDb_; }
  void adoptState(const VcaCompressor& o) { ms_ = o.ms_; }

 private:
  double sampleRate_ = 48000.0, threshold_ = -20.0, ratio_ = 4.0, knee_ = 0.0, rmsTime_ = 0.015, c_ = 0.0, makeup_ = 0.0;
  double ms_ = 0.0, reductionDb_ = 0.0;
};

struct OptoCompressor {
  void prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    fast_.prepare(sampleRate);
    fast_.set(0.010, 0.060);
    slowCoef_ = std::exp(-1.0 / (1.5 * sampleRate));
    reset();
  }
  void reset() { fast_.reset(); slow_ = 0.0; y1_ = 0.0; }
  void setThreshold(double db) { threshold_ = db; }
  // Peak reduction gain S (dB of reduction per dB over threshold at the output); static ratio 1 + S.
  void setPeakReduction(double s) { s_ = std::max(s, 0.0); }
  void setMakeup(double db) { makeup_ = db; }
  float process(float x) {
    const double over = 20.0 * std::log10(std::max(std::fabs(y1_), 1e-12)) - threshold_;
    const double f = fast_.process(over > 0.0 ? s_ * over : 0.0);
    slow_ = slowCoef_ * slow_ + (1.0 - slowCoef_) * f;
    reductionDb_ = 0.6 * f + 0.4 * slow_;
    const double g = std::pow(10.0, -reductionDb_ / 20.0);
    y1_ = g * x;
    return static_cast<float>(y1_ * std::pow(10.0, makeup_ / 20.0));
  }
  double gainReductionDb() const { return reductionDb_; }
  void adoptState(const OptoCompressor& o) { fast_.adoptState(o.fast_); slow_ = o.slow_; y1_ = o.y1_; }

 private:
  double sampleRate_ = 48000.0, threshold_ = -20.0, s_ = 2.0, makeup_ = 0.0, slowCoef_ = 0.0;
  DecoupledPeak fast_;
  double slow_ = 0.0, y1_ = 0.0, reductionDb_ = 0.0;
};

struct FetCompressor {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; det_.prepare(sampleRate); det_.set(attack_, release_); dc_.prepare(sampleRate); reset(); }
  void reset() { det_.reset(); dc_.reset(); }
  void setThreshold(double db) { threshold_ = db; }
  void setRatio(double r) { ratio_ = std::max(r, 1.0); }
  void setAttack(double s) { attack_ = std::clamp(s, 20e-6, 1e-3); det_.set(attack_, release_); }
  void setRelease(double s) { release_ = std::clamp(s, 0.05, 1.1); det_.set(attack_, release_); }
  // FET distortion amount d (0 = clean VCA-like gain element).
  void setColour(double d) { colour_ = std::max(d, 0.0); }
  void setMakeup(double db) { makeup_ = db; }
  float process(float x) {
    const double over = 20.0 * std::log10(std::max(std::fabs(double(x)), 1e-12)) - threshold_;
    reductionDb_ = det_.process(overToReduction(over, ratio_, 6.0));
    const double g = std::pow(10.0, -reductionDb_ / 20.0), v = g * x;
    const double y = dc_.process(v + colour_ * (1.0 - g) * v * v);
    return static_cast<float>(y * std::pow(10.0, makeup_ / 20.0));
  }
  double gainReductionDb() const { return reductionDb_; }
  void adoptState(const FetCompressor& o) { det_.adoptState(o.det_); dc_.adoptState(o.dc_); }

 private:
  double sampleRate_ = 48000.0, threshold_ = -20.0, ratio_ = 4.0, attack_ = 200e-6, release_ = 0.1, colour_ = 0.5, makeup_ = 0.0;
  DecoupledPeak det_;
  DcBlocker dc_;
  double reductionDb_ = 0.0;
};

struct VariMuCompressor {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; det_.prepare(sampleRate); det_.set(attack_, release_); reset(); }
  void reset() { det_.reset(); }
  void setThreshold(double db) { threshold_ = db; }
  // K: dB of reduction per unit of detected amplitude above threshold (the tube's mu slope).
  void setSlope(double k) { k_ = std::max(k, 0.0); }
  void setTimes(double attack, double release) { attack_ = attack; release_ = release; det_.set(attack, release); }
  void setMakeup(double db) { makeup_ = db; }
  float process(float x) {
    const double a = det_.process(std::fabs(double(x)));
    reductionDb_ = k_ * std::max(0.0, a - std::pow(10.0, threshold_ / 20.0));
    return static_cast<float>(x * std::pow(10.0, (makeup_ - reductionDb_) / 20.0));
  }
  double gainReductionDb() const { return reductionDb_; }
  void adoptState(const VariMuCompressor& o) { det_.adoptState(o.det_); }

 private:
  double sampleRate_ = 48000.0, threshold_ = -20.0, k_ = 20.0, attack_ = 0.0004, release_ = 0.3, makeup_ = 0.0;
  DecoupledPeak det_;
  double reductionDb_ = 0.0;
};

}  // namespace tonic::dsp
