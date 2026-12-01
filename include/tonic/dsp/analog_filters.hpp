// Analog-style filters from a stated linear model, discretised exactly the same way every time.
//
// Each filter is a linear network of N integrators (states y, cutoff-normalised so the analog model is
// dy/dt = wc (A y + B u)) plus one feedback path u = x + k c.y around it, with a nonlinearity where the
// circuit has one. ZdfNetwork discretises the network with the trapezoidal rule in the topology-
// preserving form (each integrator y = g v + s, s <- 2y - s), solving the instantaneous loop exactly
// ("zero-delay feedback"). Without the nonlinearity the digital filter is precisely the bilinear transform
// of the analog model, prewarped so a chosen frequency lands exactly. With it, the loop is solved
// linearly and the nonlinearity then applied to the loop signal (the same one-step approximation as the
// Moog ladder in filters.hpp).
//
// DiodeLadder   four coupled RC stages, each loading its neighbours (equal capacitors):
//                 y1' = x - 2 y1 + y2,  y2' = y1 - 2 y2 + y3,  y3' = y2 - 2 y3 + y4,  y4' = y3 - y4
//               Open loop H(p) = 1 / (p^4 + 7 p^3 + 15 p^2 + 10 p + 1) (p = s / wc), widely spread poles:
//               -3 dB at 0.11849 wc, 21.9 dB per octave far above. Negative feedback u = tanh(x - k y4).
//               The loop phase reaches -180 deg at p = sqrt(10/7), where H = -49/901, so it self-oscillates
//               at k = 901/49 = 18.39. `cutoff` is that frequency (the resonance sits on the knob):
//               resonance r in [0, 1) gives k = r 901/49, gain at the cutoff (49/901) / (1 - r) and at DC
//               1 / (1 + k): resonance thins the bass, as in the circuit.
// SallenKey     two-pole low-pass with band-pass feedback (the OTA Sallen-Key of the MS-20 family):
//                 y1' = u - y1,  y2' = y1 - y2,  u = x + k tanh(y1 - y2)  (diode-limited feedback)
//               Linear: H(p) = 1 / (p^2 + (2 - k) p + 1); `cutoff` is the natural frequency wc, where
//               the gain is 1 / (2 - k) = Q. resonance r in [0, 1) gives k = 2 r; Q = 1 / (2 (1 - r)); r >= 1 self-oscillates.
//               The limited feedback keeps self-oscillation bounded and makes the resonance scream.
#pragma once

#include <array>
#include <cmath>

#include "filters.hpp"
#include "math.hpp"
#include "oversampling.hpp"

namespace tonic::dsp {

// Linear N-integrator network with one feedback path, trapezoidal / TPT discretisation. N <= 4.
// Recomputes its loop matrices when the cutoff changes (a 4x4 solve), so per-sample cutoff modulation
// costs about 100 multiply-adds.
struct ZdfNetwork {
  static constexpr int kMax = 4;
  using Vec = std::array<double, kMax>;
  using Mat = std::array<Vec, kMax>;

  int n = 0;
  Mat A{};  // cutoff-normalised state matrix
  Vec B{};  // input vector
  Vec c{};  // feedback tap: fb = c . y

  void reset() { s_.fill(0.0); }
  // g = prewarped integrator gain (wc T / 2 after prewarping).
  void setGain(double g) {
    // M = (I - g A)^-1; y = M s + (g M B) u.
    Mat m{};
    Mat inv{};
    for (int i = 0; i < n; ++i)
      for (int j = 0; j < n; ++j) { m[i][j] = (i == j ? 1.0 : 0.0) - g * A[i][j]; inv[i][j] = i == j ? 1.0 : 0.0; }
    for (int col = 0; col < n; ++col) {  // Gauss-Jordan; I - gA is diagonally dominant here, no pivoting
      const double p = 1.0 / m[col][col];
      for (int j = 0; j < n; ++j) { m[col][j] *= p; inv[col][j] *= p; }
      for (int r = 0; r < n; ++r) {
        if (r == col) continue;
        const double f = m[r][col];
        for (int j = 0; j < n; ++j) { m[r][j] -= f * m[col][j]; inv[r][j] -= f * inv[col][j]; }
      }
    }
    M_ = inv;
    for (int i = 0; i < n; ++i) {
      q_[i] = 0.0;
      for (int j = 0; j < n; ++j) q_[i] += inv[i][j] * g * B[j];
    }
    cq_ = 0.0;
    for (int i = 0; i < n; ++i) cq_ += c[i] * q_[i];
  }
  // Instantaneous part of the feedback signal: fb = fbFree() + fbGain() * u.
  double fbFree() const {
    double f = 0.0;
    for (int i = 0; i < n; ++i) {
      double yi = 0.0;
      for (int j = 0; j < n; ++j) yi += M_[i][j] * s_[j];
      f += c[i] * yi;
    }
    return f;
  }
  double fbGain() const { return cq_; }
  // Advance one sample with loop input u; returns the new states.
  const Vec& step(double u) {
    Vec y{};
    for (int i = 0; i < n; ++i) {
      double v = q_[i] * u;
      for (int j = 0; j < n; ++j) v += M_[i][j] * s_[j];
      y[i] = v;
    }
    for (int i = 0; i < n; ++i) s_[i] = 2.0 * y[i] - s_[i];
    y_ = y;
    return y_;
  }
  void adoptState(const ZdfNetwork& o) { s_ = o.s_; }

 private:
  Mat M_{};
  Vec q_{}, s_{}, y_{};
  double cq_ = 0.0;
};

struct DiodeLadder {
  static constexpr double kSelfOscillation = 901.0 / 49.0;   // feedback where the loop gain reaches 1
  static constexpr double kResonanceFreq = 1.1952286093343936;  // sqrt(10/7): loop phase -180 deg, in wc
  static constexpr double kCorner3dB = 0.11849037769128060;     // open-loop -3 dB point, in wc

  DiodeLadder() {
    net_.n = 4;
    net_.A = {{{-2, 1, 0, 0}, {1, -2, 1, 0}, {0, 1, -2, 1}, {0, 0, 1, -1}}};
    net_.B = {1, 0, 0, 0};
    net_.c = {0, 0, 0, -1};  // u = x - k y4
  }
  void prepare(double sampleRate) { sampleRate_ = sampleRate; update(); }
  void reset() { net_.reset(); os_.prepare(os_.factor()); }
  void setOversampling(int factor) { os_.prepare(factor); update(); }
  double latency() const { return os_.latency(); }
  // The resonant frequency (where the loop phase is -180 degrees); open-loop -3 dB is 0.0991 x this.
  void setCutoff(double hz) { cutoff_ = hz; update(); }
  void setResonance(double r) { k_ = kSelfOscillation * std::clamp(r, 0.0, 1.0); }
  // Input level into the loop's tanh; output is divided by it.
  void setDrive(double d) { drive_ = d > 0.01 ? d : 0.01; }

  float process(float in) {
    if (os_.factor() == 1) return processCore(in);
    float buf[4];
    os_.up(in, buf);
    for (int i = 0; i < os_.factor(); ++i) buf[i] = processCore(buf[i]);
    return os_.down(buf);
  }
  void adoptState(const DiodeLadder& o) { net_.adoptState(o.net_); os_.adoptState(o.os_); }

 private:
  float processCore(float in) {
    const double x = drive_ * in;
    const double uLin = (x + k_ * net_.fbFree()) / (1.0 - k_ * net_.fbGain());
    const auto& y = net_.step(std::tanh(uLin));
    return static_cast<float>(y[3] / drive_);
  }
  void update() {
    const double fs = sampleRate_ * os_.factor();
    const double fc = std::clamp(cutoff_, 1.0, 0.45 * fs);
    net_.setGain(std::tan(kPi * fc / fs) / kResonanceFreq);  // prewarp: the resonance lands exactly on fc
  }
  double sampleRate_ = 48000.0, cutoff_ = 1000.0, k_ = 0.0, drive_ = 1.0;
  ZdfNetwork net_;
  Oversampler os_;
};

struct SallenKey {
  SallenKey() {
    net_.n = 2;
    net_.A = {{{-1, 0}, {1, -1}}};
    net_.B = {1, 0};
    net_.c = {1, -1};  // fb = y1 - y2 (band-pass)
  }
  void prepare(double sampleRate) { sampleRate_ = sampleRate; update(); }
  void reset() { net_.reset(); os_.prepare(os_.factor()); }
  void setOversampling(int factor) { os_.prepare(factor); update(); }
  double latency() const { return os_.latency(); }
  void setCutoff(double hz) { cutoff_ = hz; update(); }
  // r >= 1 (up to 1.25) self-oscillates near the cutoff, its level set by the feedback limit.
  void setResonance(double r) { k_ = 2.0 * std::clamp(r, 0.0, 1.25); }
  // Feedback limiter level: smaller clips the resonance earlier. Output is not affected at small signal.
  void setFeedbackLimit(double l) { limit_ = l > 0.01 ? l : 0.01; }

  float process(float in) {
    if (os_.factor() == 1) return processCore(in);
    float buf[4];
    os_.up(in, buf);
    for (int i = 0; i < os_.factor(); ++i) buf[i] = processCore(buf[i]);
    return os_.down(buf);
  }
  void adoptState(const SallenKey& o) { net_.adoptState(o.net_); os_.adoptState(o.os_); }

 private:
  float processCore(float x) {
    // Linear solve for the feedback, then limit it: u = x + L tanh(k fb / L).
    const double fb = (net_.fbFree() + net_.fbGain() * x) / (1.0 - k_ * net_.fbGain());
    const double u = x + limit_ * std::tanh(k_ * fb / limit_);
    return static_cast<float>(net_.step(u)[1]);
  }
  void update() {
    const double fs = sampleRate_ * os_.factor();
    const double fc = std::clamp(cutoff_, 1.0, 0.45 * fs);
    net_.setGain(std::tan(kPi * fc / fs));
  }
  double sampleRate_ = 48000.0, cutoff_ = 1000.0, k_ = 0.0, limit_ = 1.0;
  ZdfNetwork net_;
  Oversampler os_;
};

// Passive program equaliser (the boost-and-cut network of classic tube program EQs). Every section is a
// stated analog prototype, S the section's own normalised bilinear variable (S = j tan(pi f / fs) / g):
//   low boost   second-order low shelf, +B dB at fl, Q 1 (A = 10^(B/40), g = tan(pi fl / fs) / sqrt A):
//                 H = (S^2 + A S + A^2) / (S^2 + S + 1)
//   low atten   first-order low shelf, -C dB, corner 2 fl:  H = 1 + (10^(-C/20) - 1) / (S + 1)
//               The steeper boost and the gentler cut an octave up give the classic curve when both are
//               used: +10 / -6 dB at 60 Hz makes a +5.4 dB bump near 32 Hz and a -2.9 dB dip near 104 Hz.
//   high boost  peaking bell at fh, +H dB, Q:  H = 1 + (10^(H/20) - 1) (S / Q) / (S^2 + S / Q + 1)
//   high atten  first-order high shelf, -D dB at fa:  H = 1 + (10^(-D/20) - 1) S / (S + 1)
// Linear; no tube make-up stage (put a Saturator after it for that).
struct PassiveEq {
  void prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    lowCut_.prepare(sampleRate); highCut_.prepare(sampleRate);
    update();
  }
  void reset() { lowCut_.reset(); highCut_.reset(); shelf_.reset(); bell_.reset(); }
  void setLow(double hz, double boostDb, double attenDb) { lowHz_ = hz; lowBoostDb_ = boostDb; lowAttenDb_ = attenDb; update(); }
  void setHighBoost(double hz, double boostDb, double q) { highHz_ = hz; highBoostDb_ = boostDb; highQ_ = q > 0.1 ? q : 0.1; update(); }
  void setHighAtten(double hz, double attenDb) { highAttenHz_ = hz; highAttenDb_ = attenDb; update(); }

  float process(float in) {
    double x = in;
    auto s = shelf_.process(x);
    x = x + shelfM1_ * s.band + shelfM2_ * s.low;
    x = lowCut_.process(x);
    auto b = bell_.process(x);
    x = x + bellM1_ * b.band;
    return static_cast<float>(highCut_.process(x));
  }
  void adoptState(const PassiveEq& o) {
    lowCut_.adoptState(o.lowCut_); highCut_.adoptState(o.highCut_);
    shelf_.s1 = o.shelf_.s1; shelf_.s2 = o.shelf_.s2; bell_.s1 = o.bell_.s1; bell_.s2 = o.bell_.s2;
  }

 private:
  // TPT SVF core with explicit g and k: band = S / (S^2 + k S + 1), low = 1 / (S^2 + k S + 1).
  struct SvfCore {
    struct Out { double band, low; };
    void set(double g, double k) { k_ = k; a1 = 1.0 / (1.0 + g * (g + k)); a2 = g * a1; a3 = g * a2; }
    void reset() { s1 = s2 = 0.0; }
    Out process(double x) {
      const double v3 = x - s2;
      const double v1 = a1 * s1 + a2 * v3;
      const double v2 = s2 + a2 * s1 + a3 * v3;
      s1 = 2.0 * v1 - s1;
      s2 = 2.0 * v2 - s2;
      return {v1, v2};
    }
    double k_ = 1.0, a1 = 0, a2 = 0, a3 = 0, s1 = 0, s2 = 0;
  };
  void update() {
    // Low shelf (Simper's form): m1 = k (A - 1), m2 = A^2 - 1, k = 1 / Q, Q = 1.
    const double A = std::pow(10.0, lowBoostDb_ / 40.0);
    shelf_.set(tptGain(lowHz_, sampleRate_) / std::sqrt(A), 1.0);
    shelfM1_ = A - 1.0;
    shelfM2_ = A * A - 1.0;
    lowCut_.set(false, 2.0 * lowHz_, -lowAttenDb_);
    bell_.set(tptGain(highHz_, sampleRate_), 1.0 / highQ_);
    bellM1_ = (std::pow(10.0, highBoostDb_ / 20.0) - 1.0) / highQ_;
    highCut_.set(true, highAttenHz_, -highAttenDb_);
  }
  double sampleRate_ = 48000.0;
  double lowHz_ = 60.0, lowBoostDb_ = 0.0, lowAttenDb_ = 0.0;
  double highHz_ = 8000.0, highBoostDb_ = 0.0, highQ_ = 1.0, highAttenHz_ = 10000.0, highAttenDb_ = 0.0;
  double shelfM1_ = 0.0, shelfM2_ = 0.0, bellM1_ = 0.0;
  SvfCore shelf_, bell_;
  ShelfFirstOrder lowCut_, highCut_;
};

}  // namespace tonic::dsp
