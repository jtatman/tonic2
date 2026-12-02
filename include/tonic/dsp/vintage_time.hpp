// Vintage time-based effects: bucket-brigade (BBD) delay and chorus, tape delay, spring reverb.
// Checked by tests/vintage_tests.cpp against the maths stated here.
//
// Bbd             a clocked bucket-brigade line, simulated at its own clock rather than as a plain delay:
//                 N stages, two-phase clock fc, so the delay is N / (2 fc) and the line holds N/2 samples
//                 taken at the clock instants (the input interpolated linearly to each instant). Between
//                 clock ticks the output holds (zero-order hold: sinc(f / fc) droop and images around fc),
//                 then a 2-pole Butterworth reconstruction low-pass. A matching anti-alias low-pass sits in
//                 front. Both are cut at min(maxCut, 0.4 fc), i.e. 80 % of the BBD's Nyquist, so long
//                 delays on a short line get dark exactly as the hardware does (4096 stages at 300 ms:
//                 fc 6.8 kHz, bandwidth 2.7 kHz). Not modelled: compander, clock bleed, hiss.
// BbdChorus       two 1024-stage BBDs swept by one triangle LFO in antiphase: 7 ms centre, 2.5 ms depth,
//                 0.45 Hz; dry 1 - 0.35 a, wet 0.7 a (a = amount). These are the settings of the
//                 mausynth-rebuild chorus, so the two can be compared directly.
// BbdDelay        one 4096-stage BBD echo with soft-clipped feedback.
// TapeDelay       a tape loop: record head -> TapeStage (emphasis, saturation) -> playback head after D s
//                 with wow and flutter, D(t) = D (1 + w sin(2 pi fw t) + f sin(2 pi ff t)); playback
//                 band-limited by the head (2-pole high-pass 60 Hz, 2-pole low-pass 6 kHz). A tone f0
//                 comes back frequency-modulated: peak deviation f0 * 2 pi D (w fw + f ff).
// SpringReverb    a dispersive loop: delay T -> K first-order all-passes (coefficient a) -> 2-pole low-pass
//                 at 4.5 kHz -> gain -> back. Each all-pass delays frequency w by (1 - a^2) / (1 + 2a cos w + a^2)
//                 samples; with a < 0 lows are delayed most, so each echo is a falling chirp (the spring
//                 "drip"). The loop gain is set so the 1 kHz decay equals the RT60 setting:
//                 g = 10^(-3 L / RT60) / |LP(1 kHz)|, L = T + K tau_ap(1 kHz) (loop delay at 1 kHz).
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "delay.hpp"
#include "filters.hpp"
#include "math.hpp"
#include "saturation.hpp"

namespace tonic::dsp {

struct Bbd {
  void prepare(double sampleRate, int stages, double maxCutHz = 9000.0) {
    sampleRate_ = sampleRate;
    stages_ = std::max(stages, 2);
    maxCut_ = maxCutHz;
    cells_.assign(static_cast<size_t>(stages_ / 2), 0.0f);
    inLp_.prepare(sampleRate);
    outLp_.prepare(sampleRate);
    setDelay(delay_);
    reset();
  }
  void reset() {
    std::fill(cells_.begin(), cells_.end(), 0.0f);
    w_ = 0; phase_ = 0.0; xPrev_ = 0.0f; held_ = 0.0f;
    inLp_.reset(); outLp_.reset();
  }
  void setDelay(double seconds) {
    delay_ = std::clamp(seconds, 1e-4, 2.0);
    clock_ = stages_ / (2.0 * delay_);
    const double cut = std::min(maxCut_, 0.4 * clock_);
    if (std::fabs(cut - cut_) > 0.005 * cut_) {  // retune only on a real change (cheap modulation)
      cut_ = cut;
      inLp_.setCutoff(cut); inLp_.setQ(0.70710678);
      outLp_.setCutoff(cut); outLp_.setQ(0.70710678);
    }
  }
  double clockHz() const { return clock_; }
  double cutoffHz() const { return cut_; }

  float process(float in) {
    const float x = inLp_.processLow(in);
    const double r = clock_ / sampleRate_;  // ticks per sample
    double p = phase_, t = 0.0;
    while (p + r * (1.0 - t) >= 1.0) {
      t += (1.0 - p) / r;
      p = 0.0;
      cells_[w_] = xPrev_ + (x - xPrev_) * static_cast<float>(t);  // sample at the clock instant
      w_ = (w_ + 1 == cells_.size()) ? 0 : w_ + 1;
      held_ = cells_[w_];  // the oldest charge reaches the output
    }
    phase_ = p + r * (1.0 - t);
    xPrev_ = x;
    return outLp_.processLow(held_);
  }
  void adoptState(const Bbd& o) {
    if (o.cells_.size() != cells_.size()) return;
    cells_ = o.cells_;  // same size: no allocation
    w_ = o.w_; phase_ = o.phase_; xPrev_ = o.xPrev_; held_ = o.held_;
    inLp_.adoptState(o.inLp_); outLp_.adoptState(o.outLp_);
  }

 private:
  double sampleRate_ = 48000.0, delay_ = 0.007, clock_ = 0.0, maxCut_ = 9000.0, cut_ = -1.0, phase_ = 0.0;
  int stages_ = 1024;
  std::vector<float> cells_;
  size_t w_ = 0;
  float xPrev_ = 0.0f, held_ = 0.0f;
  Svf inLp_, outLp_;
};

struct BbdChorus {
  void prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    l_.prepare(sampleRate, 1024);
    r_.prepare(sampleRate, 1024);
    reset();
  }
  void reset() { l_.reset(); r_.reset(); phase_ = 0.0; }
  void setAmount(double a) { amount_ = std::clamp(a, 0.0, 1.0); }
  void setRate(double hz) { rate_ = hz; }
  void setDelay(double centreMs, double depthMs) { centre_ = centreMs; depth_ = depthMs; }
  void process(float& left, float& right) {
    const double tri = phase_ < 0.5 ? phase_ * 4.0 - 1.0 : 3.0 - phase_ * 4.0;  // -1..1
    l_.setDelay((centre_ + depth_ * tri) * 1e-3);
    r_.setDelay((centre_ - depth_ * tri) * 1e-3);
    const double wl = l_.process(left), wr = r_.process(right);
    const double dry = 1.0 - 0.35 * amount_, wet = 0.7 * amount_;
    left = static_cast<float>(left * dry + wl * wet);
    right = static_cast<float>(right * dry + wr * wet);
    phase_ += rate_ / sampleRate_;
    if (phase_ >= 1.0) phase_ -= 1.0;
  }
  void adoptState(const BbdChorus& o) { l_.adoptState(o.l_); r_.adoptState(o.r_); phase_ = o.phase_; }

 private:
  double sampleRate_ = 48000.0, amount_ = 1.0, rate_ = 0.45, centre_ = 7.0, depth_ = 2.5, phase_ = 0.0;
  Bbd l_, r_;
};

struct BbdDelay {
  void prepare(double sampleRate) { line_.prepare(sampleRate, 4096, 12000.0); reset(); }
  void reset() { line_.reset(); fb_ = 0.0f; }
  void setTime(double seconds) { line_.setDelay(seconds); }
  void setFeedback(double f) { feedback_ = std::clamp(f, 0.0, 1.2); }
  double cutoffHz() const { return line_.cutoffHz(); }
  // Wet signal; mix with the dry outside.
  float process(float x) {
    const float y = line_.process(x + static_cast<float>(feedback_) * fb_);
    fb_ = static_cast<float>(std::tanh(double(y)));
    return y;
  }
  void adoptState(const BbdDelay& o) { line_.adoptState(o.line_); fb_ = o.fb_; }

 private:
  Bbd line_;
  double feedback_ = 0.0;
  float fb_ = 0.0f;
};

struct TapeDelay {
  void prepare(double sampleRate, double maxSeconds = 2.0) {
    sampleRate_ = sampleRate;
    line_.prepare(sampleRate, maxSeconds * 1.05 + 0.01);
    rec_.prepare(sampleRate);
    hp_.prepare(sampleRate); hp_.setCutoff(60.0); hp_.setQ(0.70710678);
    lp_.prepare(sampleRate); lp_.setCutoff(6000.0); lp_.setQ(0.70710678);
    maxSeconds_ = maxSeconds;
    reset();
  }
  void reset() { line_.reset(); rec_.reset(); hp_.reset(); lp_.reset(); wowPh_ = flutPh_ = 0.0; }
  void setTime(double seconds) { time_ = std::clamp(seconds, 0.01, maxSeconds_); }
  void setFeedback(double f) { feedback_ = std::clamp(f, 0.0, 1.1); }
  void setDrive(double d) { rec_.setDrive(d); }
  // Fractional depths of the delay time, and rates in Hz.
  void setWow(double depth, double hz) { wow_ = depth; wowHz_ = hz; }
  void setFlutter(double depth, double hz) { flut_ = depth; flutHz_ = hz; }

  float process(float x) {
    const double mod = 1.0 + wow_ * std::sin(kTwoPi * wowPh_) + flut_ * std::sin(kTwoPi * flutPh_);
    const float played = line_.read(time_ * mod * sampleRate_);
    const float y = lp_.processLow(hp_.process(played).high);
    line_.write(rec_.process(x + static_cast<float>(feedback_) * y));
    wowPh_ += wowHz_ / sampleRate_; wowPh_ -= std::floor(wowPh_);
    flutPh_ += flutHz_ / sampleRate_; flutPh_ -= std::floor(flutPh_);
    return y;  // wet
  }
  void adoptState(const TapeDelay& o) {
    line_.adoptState(o.line_); rec_.adoptState(o.rec_); hp_.adoptState(o.hp_); lp_.adoptState(o.lp_);
    wowPh_ = o.wowPh_; flutPh_ = o.flutPh_;
  }

 private:
  double sampleRate_ = 48000.0, maxSeconds_ = 2.0, time_ = 0.3, feedback_ = 0.0;
  double wow_ = 0.0015, wowHz_ = 0.6, flut_ = 0.0004, flutHz_ = 7.0, wowPh_ = 0.0, flutPh_ = 0.0;
  DelayLine line_;
  TapeStage rec_;
  Svf hp_, lp_;
};

// K first-order all-passes in series, H = ((a + z^-1) / (1 + a z^-1))^K: unity gain, group delay
// K (1 - a^2) / (1 + 2a cos w + a^2) samples (the spring's dispersion).
struct AllpassChain {
  static constexpr int kMaxSections = 128;
  void prepare(double sampleRate) { sampleRate_ = sampleRate; }
  void reset() { std::fill(s_, s_ + kMaxSections, 0.0); }
  void set(int sections, double a) { n_ = std::clamp(sections, 0, kMaxSections); a_ = std::clamp(a, -0.95, 0.95); }
  double groupDelay(double hz) const {
    const double w = kTwoPi * hz / sampleRate_;
    return n_ * (1.0 - a_ * a_) / (1.0 + 2.0 * a_ * std::cos(w) + a_ * a_);
  }
  double process(double v) {
    for (int i = 0; i < n_; ++i) {  // y = a v + s; s = v - a y
      const double y = a_ * v + s_[i];
      s_[i] = v - a_ * y;
      v = y;
    }
    return v;
  }
  void adoptState(const AllpassChain& o) { std::copy(o.s_, o.s_ + kMaxSections, s_); }

 private:
  double sampleRate_ = 48000.0, a_ = -0.65;
  int n_ = 100;
  double s_[kMaxSections] = {};
};

struct SpringReverb {
  void prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    line_.prepare(sampleRate, 0.2);
    lp_.prepare(sampleRate); lp_.setCutoff(4500.0); lp_.setQ(0.70710678);
    ap_.prepare(sampleRate);
    update();
    reset();
  }
  void reset() { line_.reset(); lp_.reset(); ap_.reset(); }
  void setLength(double seconds) { length_ = std::clamp(seconds, 0.005, 0.15); update(); }
  void setDecay(double rt60) { rt60_ = std::clamp(rt60, 0.1, 10.0); update(); }
  void setDispersion(int sections, double a) { ap_.set(sections, a); update(); }
  double dispersionDelay(double hz) const { return ap_.groupDelay(hz); }
  double loopGain() const { return g_; }

  float process(float x) {
    const float d = line_.read(length_ * sampleRate_);
    const float out = lp_.processLow(static_cast<float>(ap_.process(d)));
    line_.write(x + static_cast<float>(g_) * out);
    return out;  // wet
  }
  void adoptState(const SpringReverb& o) {
    line_.adoptState(o.line_); lp_.adoptState(o.lp_); ap_.adoptState(o.ap_);
  }

 private:
  void update() {
    const double loop = length_ * sampleRate_ + dispersionDelay(1000.0);  // samples at 1 kHz
    const double g = std::tan(kPi * 4500.0 / sampleRate_), s = std::tan(kPi * 1000.0 / sampleRate_) / g;
    const double lpMag = 1.0 / std::sqrt(1.0 + s * s * s * s);  // Butterworth on the bilinear map
    g_ = std::pow(10.0, -3.0 * loop / (sampleRate_ * rt60_)) / lpMag;
  }
  double sampleRate_ = 48000.0, length_ = 0.037, rt60_ = 2.0, g_ = 0.0;
  DelayLine line_;
  Svf lp_;
  AllpassChain ap_;
};

}  // namespace tonic::dsp
