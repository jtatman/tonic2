// Lookahead brickwall limiter (stereo-linked, up to kMaxChannels). The output never exceeds the ceiling.
//
// For each frame the gain needed to keep the loudest channel at the ceiling is g = min(1, ceiling/|x|).
// The applied gain is
//   1. the minimum of g over the last L frames (L = lookahead),
//   2. averaged over the last L frames (a linear fade into each reduction, so no hard corners),
//   3. released no faster than the release time allows (one-pole, falling instantly).
// Every minimum in step 2's average covers the frame now leaving the L-1 frame delay line, so the
// average is at most that frame's required gain: no overshoot, by construction. Step 3 only ever lowers
// the gain further. Sample peaks only (no inter-sample / true-peak detection).
//
// Latency: lookahead - 1 frames; report it to the host.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace tonic::dsp {

class Limiter {
 public:
  static constexpr int kMaxChannels = 8;

  // Control thread. lookahead in frames (>= 1); allocates.
  void prepare(double sampleRate, int channels, int lookahead) {
    sampleRate_ = sampleRate;
    channels_ = std::clamp(channels, 1, kMaxChannels);
    L_ = std::max(1, lookahead);
    D_ = L_ - 1;  // audio delay: exactly L-1 frames (see the header comment)
    for (int c = 0; c < channels_; ++c) delay_[static_cast<size_t>(c)].assign(static_cast<size_t>(std::max(1, D_)), 0.f);
    cap_ = L_ + 1;  // the deque holds at most the last L frames plus the one being pushed
    dqIdx_.assign(static_cast<size_t>(cap_), 0);
    dqVal_.assign(static_cast<size_t>(cap_), 1.0);
    box_.assign(static_cast<size_t>(L_), 1.0);
    setRelease(release_);
    reset();
  }
  void reset() {
    for (int c = 0; c < channels_; ++c) std::fill(delay_[static_cast<size_t>(c)].begin(), delay_[static_cast<size_t>(c)].end(), 0.f);
    std::fill(box_.begin(), box_.end(), 1.0);
    boxSum_ = static_cast<double>(L_);
    head_ = count_ = 0;
    n_ = 0;
    pos_ = dpos_ = 0;
    out_ = 1.0;
    reduction_ = 0.f;
  }
  void setCeilingDb(float db) { ceiling_ = std::pow(10.0, std::min(db, 0.f) / 20.0); }
  void setRelease(float seconds) {
    release_ = std::max(seconds, 0.001f);
    relCoef_ = 1.0 - std::exp(-1.0 / (release_ * sampleRate_));
  }
  int latency() const { return L_ - 1; }

  // Graph swap: continue another limiter's delay line and gain state (same lookahead and channels only).
  void adoptState(const Limiter& o) {
    if (o.L_ != L_ || o.channels_ != channels_) return;
    for (int c = 0; c < channels_; ++c)
      std::copy(o.delay_[static_cast<size_t>(c)].begin(), o.delay_[static_cast<size_t>(c)].end(), delay_[static_cast<size_t>(c)].begin());
    std::copy(o.dqIdx_.begin(), o.dqIdx_.end(), dqIdx_.begin());
    std::copy(o.dqVal_.begin(), o.dqVal_.end(), dqVal_.begin());
    std::copy(o.box_.begin(), o.box_.end(), box_.begin());
    boxSum_ = o.boxSum_; head_ = o.head_; count_ = o.count_; n_ = o.n_; pos_ = o.pos_; dpos_ = o.dpos_; out_ = o.out_;
  }
  float reductionDb() const { return reduction_; }  // current gain reduction (positive dB)

  // Audio thread: one frame in place (ch[0..channels)).
  void process(float* ch) {
    // 1. Required gain for this frame.
    float peak = 0.f;
    for (int c = 0; c < channels_; ++c) peak = std::max(peak, std::fabs(ch[c]));
    const double g = peak > ceiling_ ? ceiling_ / peak : 1.0;

    // 2. Sliding minimum over the last L frames (monotonic deque in fixed ring buffers).
    while (count_ > 0 && dqVal_[static_cast<size_t>(back())] >= g) --count_;  // drop entries that can no longer be the minimum
    pushBack(g);
    if (dqIdx_[static_cast<size_t>(head_)] <= n_ - L_) popFront();
    const double m = dqVal_[static_cast<size_t>(head_)];

    // 3. Boxcar average of the minimum over the last L frames.
    boxSum_ += m - box_[static_cast<size_t>(pos_)];
    box_[static_cast<size_t>(pos_)] = m;
    const double avg = std::min(1.0, boxSum_ / L_);

    // 4. Release: fall immediately, recover with a one-pole.
    out_ = avg < out_ ? avg : out_ + relCoef_ * (avg - out_);
    reduction_ = static_cast<float>(-20.0 * std::log10(std::max(out_, 1e-9)));

    // Delay L-1 frames and apply.
    for (int c = 0; c < channels_; ++c) {
      auto& d = delay_[static_cast<size_t>(c)];
      const float x = ch[c];
      const float delayed = D_ > 0 ? d[static_cast<size_t>(dpos_)] : x;
      if (D_ > 0) d[static_cast<size_t>(dpos_)] = x;
      ch[c] = static_cast<float>(delayed * out_);
    }
    if (D_ > 0) dpos_ = (dpos_ + 1) % D_;
    pos_ = (pos_ + 1) % L_;
    ++n_;
  }

 private:
  int back() const { return (head_ + count_ - 1) % cap_; }
  void pushBack(double g) {
    const int at = (head_ + count_) % cap_;
    dqIdx_[static_cast<size_t>(at)] = n_;
    dqVal_[static_cast<size_t>(at)] = g;
    ++count_;
  }
  void popFront() { head_ = (head_ + 1) % cap_; --count_; }

  double sampleRate_ = 48000.0, ceiling_ = std::pow(10.0, -1.0 / 20.0), relCoef_ = 0.0, out_ = 1.0;
  float release_ = 0.1f, reduction_ = 0.f;
  int channels_ = 2, L_ = 1, D_ = 0, cap_ = 2, pos_ = 0, dpos_ = 0, head_ = 0, count_ = 0;
  long long n_ = 0;
  std::array<std::vector<float>, kMaxChannels> delay_{};
  std::vector<double> dqVal_, box_;
  std::vector<long long> dqIdx_;
  double boxSum_ = 1.0;
};

}  // namespace tonic::dsp
