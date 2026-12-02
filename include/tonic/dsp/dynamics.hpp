// Feed-forward compressor / limiter with a log-domain gain computer.
// Static curve on the instantaneous level |x| in dB: threshold, ratio, quadratic soft knee, giving a target
// gain reduction r (dB, >= 0). Ballistics are the "smooth decoupled peak detector" in the gain-reduction
// domain (Giannoulis, Massberg and Reiss, JAES 2012):
//     p = max(r, aR p + (1 - aR) r)        release: p holds each peak and decays towards r with tau_R
//     g = aA g + (1 - aA) p                 attack: one-pole with tau_A
// so a step up reaches 63 % of its gain change at the attack time, and a step down releases with tau_R
// followed by the attack smoother: 63 % recovery at about tau_R + tau_A. Holding peaks in the reduction
// domain also stops the gain following every half-cycle. Use ratio ~1000 for limiting.
#pragma once

#include <algorithm>
#include <cmath>

#include "math.hpp"

namespace tonic::dsp {

struct Compressor {
  void prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    setAttack(attack_);
    setRelease(release_);
    reset();
  }
  void reset() { reductionDb_ = 0.0f; peakDb_ = 0.0f; }
  void setThreshold(float db) { threshold_ = db; }
  void setRatio(float ratio) { ratio_ = std::max(ratio, 1.0f); }
  void setKnee(float db) { knee_ = std::max(db, 0.0f); }
  void setAttack(float seconds) {
    attack_ = seconds;
    attackCoef_ = coef(seconds);
  }
  void setRelease(float seconds) {
    release_ = seconds;
    releaseCoef_ = coef(seconds);
  }
  void setMakeup(float db) { makeup_ = db; }

  float process(float in) { return in * gainFor(std::fabs(in)); }
  void process(float& l, float& r) {
    const float g = gainFor(std::max(std::fabs(l), std::fabs(r)));
    l *= g;
    r *= g;
  }

  // Linear gain for an external detector value (linear magnitude); advances the smoother.
  float gainFor(float detector) {
    const float over = gainToDb(detector) - threshold_;
    const float slope = 1.0f / ratio_ - 1.0f;  // <= 0
    float target;                              // gain reduction in dB, >= 0
    if (2.0f * over < -knee_ || (knee_ <= 0.0f && over <= 0.0f)) target = 0.0f;  // hard knee: no 0/0 at threshold
    else if (knee_ > 0.0f && 2.0f * over <= knee_) {
      const float x = over + knee_ * 0.5f;
      target = -slope * x * x / (2.0f * knee_);
    } else target = -slope * over;
    peakDb_ = std::max(target, releaseCoef_ * peakDb_ + (1.0f - releaseCoef_) * target);
    reductionDb_ = attackCoef_ * reductionDb_ + (1.0f - attackCoef_) * peakDb_;
    return dbToGain(makeup_ - reductionDb_);
  }
  float gainReductionDb() const { return reductionDb_; }

 private:
  float coef(float seconds) const {
    return seconds > 0.0f ? static_cast<float>(std::exp(-1.0 / (static_cast<double>(seconds) * sampleRate_))) : 0.0f;
  }

  double sampleRate_ = 48000.0;
  float threshold_ = -18.0f, ratio_ = 2.0f, knee_ = 0.0f, makeup_ = 0.0f;
  float attack_ = 0.005f, release_ = 0.1f;
  float attackCoef_ = coef(0.005f), releaseCoef_ = coef(0.1f);
  float reductionDb_ = 0.0f, peakDb_ = 0.0f;

 public:
  // Graph swap: continue the detector and gain reduction, so a held signal does not pump.
  void adoptState(const Compressor& o) { reductionDb_ = o.reductionDb_; peakDb_ = o.peakDb_; }
};

}  // namespace tonic::dsp
