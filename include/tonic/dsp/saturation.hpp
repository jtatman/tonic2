// Saturation stages with antiderivative antialiasing (ADAA).
//
// Every waveshaper here is a memoryless curve f(x) with a closed-form antiderivative F(x). First-order
// ADAA replaces f(x[n]) with the average of f over the straight line from x[n-1] to x[n]:
//
//     y[n] = (F(x[n]) - F(x[n-1])) / (x[n] - x[n-1])        (f((x[n] + x[n-1]) / 2) when the step is tiny)
//
// which suppresses the aliases of the curve's new harmonics by roughly 1/f^2 more than plain waveshaping.
// Its cost, stated so it can be measured: at small signal the average is the two-tap filter
// (1 + z^-1) / 2, i.e. half a sample of delay and a gain of cos(pi f / fs) (-0.6 dB at 5 kHz, -2.6 dB at
// 10 kHz at 48 kHz). Running the stage at 2x or 4x (setOversampling) pushes that loss above the audio band.
//
// The curves (small-signal gain 1 for all; `drive` scales the input and the output is divided by it, so
// drive changes the amount of distortion, not the level):
//   Tanh      f = tanh x                         symmetric; odd harmonics, H3/H1 ~ (drive A)^2 / 12
//   HardClip  f = clamp(x, -1, 1)                 symmetric; hard knee, odd harmonics
//   Diode     f = 1 - e^-x (x >= 0),              asymmetric exponential: clips softly at +1, at -k on the
//               -k (1 - e^(x/k)) (x < 0)          negative side (k = asymmetry); even and odd harmonics,
//                                                 H2/H1 ~ (1 - 1/k) drive A / 8
//   Triode    f = (tanh(x + b) - tanh b) / sech^2 b    bias-shifted tanh (class-A tube stage at bias b):
//                                                 even harmonics, H2/H1 ~ tanh(b) drive A / 2
// The asymmetric curves make a DC offset that follows the level; a 5 Hz DC blocker removes it.
#pragma once

#include <cmath>

#include "filters.hpp"
#include "math.hpp"
#include "oversampling.hpp"

namespace tonic::dsp {

enum class SaturationCurve { Tanh, HardClip, Diode, Triode };

namespace shaper {

// log(cosh x) without overflow.
inline double logCosh(double x) {
  const double a = std::fabs(x);
  return a + std::log1p(std::exp(-2.0 * a)) - 0.69314718055994530942;
}

// The curve. `p` is the asymmetry k (Diode) or the bias b (Triode); unused otherwise.
inline double curve(SaturationCurve c, double x, double p) {
  switch (c) {
    case SaturationCurve::Tanh: return std::tanh(x);
    case SaturationCurve::HardClip: return x > 1.0 ? 1.0 : x < -1.0 ? -1.0 : x;
    case SaturationCurve::Diode: {
      const double k = p > 0.05 ? p : 0.05;
      return x >= 0.0 ? -std::expm1(-x) : k * std::expm1(x / k);
    }
    case SaturationCurve::Triode: {
      const double t = std::tanh(p);
      return (std::tanh(x + p) - t) / (1.0 - t * t);
    }
  }
  return x;
}

// Its antiderivative, F(0) = 0.
inline double antiderivative(SaturationCurve c, double x, double p) {
  switch (c) {
    case SaturationCurve::Tanh: return logCosh(x);
    case SaturationCurve::HardClip: return std::fabs(x) <= 1.0 ? 0.5 * x * x : std::fabs(x) - 0.5;
    case SaturationCurve::Diode: {
      const double k = p > 0.05 ? p : 0.05;
      return x >= 0.0 ? x + std::expm1(-x) : -k * x + k * k * std::expm1(x / k);
    }
    case SaturationCurve::Triode: {
      const double t = std::tanh(p);
      return (logCosh(x + p) - logCosh(p) - x * t) / (1.0 - t * t);
    }
  }
  return 0.5 * x * x;
}

}  // namespace shaper

// First-order ADAA around one curve. Plain struct, one sample of memory.
struct AdaaShaper {
  SaturationCurve curve = SaturationCurve::Tanh;
  double param = 0.0;

  void reset() { x1_ = 0.0; F1_ = 0.0; }
  double process(double x) {
    const double F = shaper::antiderivative(curve, x, param);
    const double d = x - x1_;
    const double y = std::fabs(d) > 1e-5 ? (F - F1_) / d : shaper::curve(curve, 0.5 * (x + x1_), param);
    x1_ = x;
    F1_ = F;
    return y;
  }
  // The curve's antiderivative depends on curve/param: call after changing either so the history matches.
  void resync() { F1_ = shaper::antiderivative(curve, x1_, param); }
  void adoptState(const AdaaShaper& o) { x1_ = o.x1_; resync(); }

 private:
  double x1_ = 0.0, F1_ = 0.0;
};

// One-pole DC blocker (TPT high-pass).
struct DcBlocker {
  void prepare(double sampleRate, double hz = 5.0) { g_ = tptGain(hz, sampleRate); g_ /= 1.0 + g_; }
  void reset() { s_ = 0.0; }
  double process(double x) {
    const double v = (x - s_) * g_;
    const double lp = v + s_;
    s_ = lp + v;
    return x - lp;
  }
  void adoptState(const DcBlocker& o) { s_ = o.s_; }

 private:
  double g_ = 0.0, s_ = 0.0;
};

// A complete saturation stage: drive -> curve (ADAA or plain) at 1x/2x/4x -> DC blocker.
struct Saturator {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; dc_.prepare(sampleRate); reset(); }
  void reset() { shaper_.reset(); dc_.reset(); os_.prepare(os_.factor()); }
  void setCurve(SaturationCurve c) { shaper_.curve = c; setParamDefault(); shaper_.resync(); }
  // Diode: negative-side clip level k (> 0; 1 = symmetric). Triode: bias b (0 = symmetric tanh).
  void setAsymmetry(double p) {
    shaper_.param = shaper_.curve == SaturationCurve::Diode ? std::max(p, 0.05) : p;
    shaper_.resync();
  }
  void setDrive(double d) { drive_ = d > 1e-3 ? d : 1e-3; }
  void setAntialias(bool on) { adaa_ = on; }
  void setOversampling(int factor) { os_.prepare(factor); }
  int oversampling() const { return os_.factor(); }
  // Base-rate samples of delay: the oversampler's plus ADAA's half sample at the processing rate.
  double latency() const { return os_.latency() + (adaa_ ? 0.5 / os_.factor() : 0.0); }

  float process(float in) {
    double y;
    if (os_.factor() == 1) {
      y = shape(in);
    } else {
      float buf[4];
      os_.up(in, buf);
      for (int i = 0; i < os_.factor(); ++i) buf[i] = static_cast<float>(shape(buf[i]));
      y = os_.down(buf);
    }
    return static_cast<float>(dc_.process(y));
  }

  void adoptState(const Saturator& o) {
    shaper_.adoptState(o.shaper_);
    dc_.adoptState(o.dc_);
    os_.adoptState(o.os_);
  }

 private:
  double shape(double x) {
    const double u = drive_ * x;
    return (adaa_ ? shaper_.process(u) : shaper::curve(shaper_.curve, u, shaper_.param)) / drive_;
  }
  void setParamDefault() {
    if (shaper_.curve == SaturationCurve::Diode) shaper_.param = 2.0;
    else if (shaper_.curve == SaturationCurve::Triode) shaper_.param = 0.5;
    else shaper_.param = 0.0;
  }
  double sampleRate_ = 48000.0, drive_ = 1.0;
  bool adaa_ = true;
  AdaaShaper shaper_;
  DcBlocker dc_;
  Oversampler os_;
};

// Transformer core saturation. The core saturates on flux, and flux is the integral of the voltage, so
// low frequencies saturate first. Model: flux phi = drive * LP(x), LP a one-pole low-pass at the core
// corner fc (an integrator above fc, with DC gain 1), and the lost magnetising current is subtracted:
//
//     y = x - (phi - tanh phi) / drive
//
// Small signals pass unchanged (phi - tanh phi ~ phi^3 / 3). For a tone of amplitude A at f:
//     H3 / H1 ~ drive^2 A^2 |L(f)|^3 / 12,   |L(f)| = 1 / sqrt(1 + (f / fc)^2)
// so distortion falls about 18 dB per octave above fc. Driven hard, the bass collapses towards a
// high-pass (y -> x - LP(x)), as a saturated transformer does. The flux is band-limited by the low-pass,
// so this stage aliases little without oversampling.
struct Transformer {
  void prepare(double sampleRate) { sampleRate_ = sampleRate; update(); }
  void reset() { s_ = 0.0; }
  void setCoreCorner(double hz) { fc_ = hz; update(); }
  void setDrive(double d) { drive_ = d > 1e-3 ? d : 1e-3; }

  float process(float in) {
    const double v = (in - s_) * G_;
    const double lp = v + s_;
    s_ = lp + v;
    const double phi = drive_ * lp;
    return static_cast<float>(in - (phi - std::tanh(phi)) / drive_);
  }
  void adoptState(const Transformer& o) { s_ = o.s_; }

 private:
  void update() { const double g = tptGain(fc_, sampleRate_); G_ = g / (1.0 + g); }
  double sampleRate_ = 48000.0, fc_ = 40.0, drive_ = 4.0, G_ = 0.0, s_ = 0.0;
};

// Tape-style stage: record pre-emphasis (high shelf, +emphasis dB above the corner) -> tanh saturation
// with ADAA (2x oversampling by default) -> the exact inverse de-emphasis. At low level the emphasis pair
// cancels exactly and the response is ADAA's cos(pi f / (os fs)); driven, the emphasised highs saturate
// first, so the top end compresses before the bass: the familiar tape high-frequency squash.
// Not modelled: hysteresis, head bump, wow and flutter, noise.
struct TapeStage {
  void prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    pre_.prepare(sampleRate);
    de_.prepare(sampleRate);
    sat_.prepare(sampleRate);
    sat_.setCurve(SaturationCurve::Tanh);
    sat_.setOversampling(2);
    setEmphasis(emphDb_, emphHz_);
  }
  void reset() { pre_.reset(); de_.reset(); sat_.reset(); }
  void setDrive(double d) { sat_.setDrive(d); }
  void setEmphasis(double db, double hz) {
    emphDb_ = db; emphHz_ = hz;
    pre_.set(true, hz, db);
    de_.set(true, hz, db, true);
  }
  void setOversampling(int factor) { sat_.setOversampling(factor); }
  double latency() const { return sat_.latency(); }
  float process(float x) {
    return static_cast<float>(de_.process(sat_.process(static_cast<float>(pre_.process(x)))));
  }
  void adoptState(const TapeStage& o) { pre_.adoptState(o.pre_); de_.adoptState(o.de_); sat_.adoptState(o.sat_); }

 private:
  double sampleRate_ = 48000.0, emphDb_ = 12.0, emphHz_ = 3000.0;
  ShelfFirstOrder pre_, de_;
  Saturator sat_;
};

}  // namespace tonic::dsp
