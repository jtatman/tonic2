// Zero-delay-feedback (topology-preserving transform) filters.
// Stay stable and well-behaved when cutoff is modulated quickly, unlike direct-form biquads.
#pragma once

#include "math.hpp"
#include "oversampling.hpp"

namespace tonic::dsp {

// State-variable filter (Simper / Zavalishin TPT form). All four responses from one update.
struct Svf {
  struct Out { float low, band, high, notch; };

  void prepare(double sampleRate) { sampleRate_ = sampleRate; update(); }
  void reset() { ic1_ = ic2_ = 0.0; }
  void setCutoff(double hz) { cutoff_ = hz; update(); }
  // Q = 0.707 is Butterworth (no peak). Higher Q resonates.
  void setQ(double q) { q_ = q > 0.05 ? q : 0.05; update(); }

  Out process(float x) {
    const double v3 = x - ic2_;
    const double v1 = a1_ * ic1_ + a2_ * v3;
    const double v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
    ic1_ = 2.0 * v1 - ic1_;
    ic2_ = 2.0 * v2 - ic2_;
    const double high = x - k_ * v1 - v2;
    return {static_cast<float>(v2), static_cast<float>(v1), static_cast<float>(high),
            static_cast<float>(v2 + high)};
  }
  float processLow(float x) { return process(x).low; }

 private:
  void update() {
    const double g = tptGain(cutoff_, sampleRate_);
    k_ = 1.0 / q_;
    a1_ = 1.0 / (1.0 + g * (g + k_));
    a2_ = g * a1_;
    a3_ = g * a2_;
  }
  double sampleRate_ = 48000.0, cutoff_ = 1000.0, q_ = 0.70710678;
  double k_ = 1.41421356, a1_ = 0, a2_ = 0, a3_ = 0;
  double ic1_ = 0, ic2_ = 0;

 public:
  // Graph swap: continue another filter's memory. Coefficients stay this filter's own.
  void adoptState(const Svf& o) { ic1_ = o.ic1_; ic2_ = o.ic2_; }
};

// Four-pole (24 dB/oct) ladder low-pass, ZDF solve of the feedback loop.
// resonance 0..1 maps to feedback 0..4 (self-oscillation near 1). drive > 1 saturates the input.
struct Ladder {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; update(); }
  void reset() { s_[0] = s_[1] = s_[2] = s_[3] = 0.0; os_.prepare(os_.factor()); }
  // Run the filter at 1x, 2x or 4x the sample rate. Oversampling keeps the saturation's new harmonics from
  // aliasing when drive or resonance is high; it adds latency() samples of delay.
  void setOversampling(int factor) { os_.prepare(factor); update(); }
  int oversampling() const { return os_.factor(); }
  double latency() const { return os_.latency(); }
  void setCutoff(double hz) { cutoff_ = hz; update(); }
  void setResonance(double r) { k_ = 4.0 * std::clamp(r, 0.0, 1.0); }
  void setDrive(double d) { drive_ = d > 0.01 ? d : 0.01; }

  float process(float in) {
    if (os_.factor() == 1) return processCore(in);
    float buf[4];
    os_.up(in, buf);
    for (int i = 0; i < os_.factor(); ++i) buf[i] = processCore(buf[i]);
    return os_.down(buf);
  }

 private:
  float processCore(float in) {
    const double G2 = G_ * G_, G4 = G2 * G2;
    const double oneMinusG = 1.0 - G_;
    // Contribution of the stage states to the 4th stage output.
    const double S = G_ * G2 * oneMinusG * s_[0] + G2 * oneMinusG * s_[1] + G_ * oneMinusG * s_[2] +
                     oneMinusG * s_[3];
    const double x = drive_ * in;
    const double y4 = (G4 * x + S) / (1.0 + k_ * G4);
    double u = x - k_ * y4;
    u = padeTanh(static_cast<float>(u));  // nonlinearity at the loop input
    for (double& s : s_) {
      const double v = (u - s) * G_;
      const double y = v + s;
      s = y + v;
      u = y;
    }
    // Compensate passband loss from feedback so resonance doesn't thin the sound as much.
    // Divide by drive so drive changes the amount of saturation, not the output level.
    return static_cast<float>(u * (1.0 + 0.5 * k_) / drive_);
  }

  void update() {
    const double g = tptGain(cutoff_, sampleRate_ * os_.factor());
    G_ = g / (1.0 + g);
  }
  double sampleRate_ = 48000.0, cutoff_ = 1000.0, k_ = 0.0, drive_ = 1.0, G_ = 0.0;
  Oversampler os_;
  double s_[4] = {0, 0, 0, 0};

 public:
  // Graph swap: continue another ladder's stage memory (and oversampler history at the same factor).
  void adoptState(const Ladder& o) {
    for (int i = 0; i < 4; ++i) s_[i] = o.s_[i];
    os_.adoptState(o.os_);
  }
};

// First-order shelf (TPT one-pole), high or low: H = 1 + (G - 1) * HP (or LP). setInverse makes the exact
// digital inverse of the same shelf (corner f / G, gain 1 / G on the same bilinear map), used to undo an
// emphasis.
struct ShelfFirstOrder {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; update(); }
  void reset() { s_ = 0.0; }
  void set(bool high, double hz, double gainDb, bool inverse = false) {
    high_ = high; hz_ = hz; gainDb_ = gainDb; inverse_ = inverse; update();
  }
  double process(double x) {
    const double v = (x - s_) * G_;
    const double lp = v + s_;
    s_ = lp + v;
    return x + (gain_ - 1.0) * (high_ ? x - lp : lp);
  }
  void adoptState(const ShelfFirstOrder& o) { s_ = o.s_; }

 private:
  void update() {
    const double gl = std::pow(10.0, gainDb_ / 20.0);
    double g = tptGain(hz_, sampleRate_);
    gain_ = gl;
    if (inverse_) {
      gain_ = 1.0 / gl;
      g = high_ ? g / gl : g * gl;  // inverse of (G s + w)/(s + w) is (s + w)/(G s + w): corner w / G
    }
    G_ = g / (1.0 + g);
  }
  double sampleRate_ = 48000.0, hz_ = 1000.0, gainDb_ = 0.0, gain_ = 1.0, G_ = 0.0, s_ = 0.0;
  bool high_ = true, inverse_ = false;
};

}  // namespace tonic::dsp
