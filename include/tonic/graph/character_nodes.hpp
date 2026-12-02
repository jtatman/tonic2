// Signal nodes for the character blocks (M10 dsp/saturation.hpp, dsp/analog_filters.hpp; M11
// dsp/vintage_dynamics.hpp, dsp/vintage_time.hpp). As everywhere in the graph, input 0 is the signal and
// every setting is a mono input port; a kernel's setter runs only when that setting's value changes.
//
// Most blocks are mono kernels run once per channel (KernelNode + a small Spec saying how to prepare,
// set and run the kernel). Compressors run unlinked, one detector per channel. The chorus and spring
// reverb are stereo by construction and have their own nodes.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "../dsp/analog_filters.hpp"
#include "../dsp/saturation.hpp"
#include "../dsp/vintage_dynamics.hpp"
#include "../dsp/vintage_time.hpp"
#include "node.hpp"

namespace tonic::graph {

// Spec requirements:
//   using Kernel; struct Config; static constexpr int kSettings;
//   static void prepare(Kernel&, double sr, const Config&);
//   static void set(Kernel&, int setting, float value);
//   static float process(Kernel&, float x);
//   static double latency(const Kernel&);
//   Kernel::adoptState(const Kernel&)
template <class Spec>
class KernelNode final : public Node {
 public:
  using Kernel = typename Spec::Kernel;
  using Config = typename Spec::Config;

  KernelNode(int channels, Config cfg = {}) : Node(ports(channels), {channels}), cfg_(cfg), k_(static_cast<size_t>(channels)) {}
  void prepare(double sr, int) override {
    for (auto& k : k_) Spec::prepare(k, sr, cfg_);
    last_.fill(std::numeric_limits<float>::quiet_NaN());
  }
  void process(const ProcessArgs& a) override {
    for (int i = 0; i < a.numFrames; ++i) {
      for (int s = 0; s < Spec::kSettings; ++s) {
        const float v = a.input(1 + s, 0)[i];
        if (!(v == last_[static_cast<size_t>(s)])) {  // NaN start: always applied once
          last_[static_cast<size_t>(s)] = v;
          for (auto& k : k_) Spec::set(k, s, v);
        }
      }
      for (size_t c = 0; c < k_.size(); ++c)
        a.output(0, static_cast<int>(c))[i] = Spec::process(k_[c], a.input(0, static_cast<int>(c))[i]);
    }
  }
  int latency() const override { return k_.empty() ? 0 : static_cast<int>(std::lround(Spec::latency(k_[0]))); }
  void adoptState(const Node& previous) noexcept override {
    const auto& o = static_cast<const KernelNode&>(previous);
    for (size_t c = 0; c < k_.size(); ++c) k_[c].adoptState(o.k_[c]);
  }

 private:
  static std::vector<int> ports(int channels) {
    std::vector<int> p(static_cast<size_t>(1 + Spec::kSettings), 1);
    p[0] = channels;
    return p;
  }
  Config cfg_;
  std::vector<Kernel> k_;
  std::array<float, Spec::kSettings> last_{};
};

namespace spec {

struct NoConfig {};
inline float mixed(float dry, float wet, float mix) {
  const float m = std::clamp(mix, 0.f, 1.f);
  return dry * (1.f - m) + wet * m;
}

// Saturator: drive, asymmetry (diode k / triode bias; ignored by tanh and hard clip).
struct Saturate {
  using Kernel = dsp::Saturator;
  struct Config { dsp::SaturationCurve curve = dsp::SaturationCurve::Tanh; int oversample = 1; bool antialias = true; };
  static constexpr int kSettings = 2;
  static void prepare(Kernel& k, double sr, const Config& c) {
    k.prepare(sr); k.setCurve(c.curve); k.setOversampling(c.oversample); k.setAntialias(c.antialias); k.reset();
  }
  static void set(Kernel& k, int s, float v) {
    if (s == 0) k.setDrive(v);
    else if (v != 0.f) k.setAsymmetry(v);
  }
  static float process(Kernel& k, float x) { return k.process(x); }
  // The oversampler's whole frames only: ADAA's half sample (at the processing rate) cannot be compensated
  // by whole-frame delay and is left out rather than rounded up to a frame.
  static double latency(const Kernel& k) { return std::floor(k.latency()); }
};

// Transformer: drive, core corner (Hz).
struct Transformer {
  using Kernel = dsp::Transformer;
  using Config = NoConfig;
  static constexpr int kSettings = 2;
  static void prepare(Kernel& k, double sr, const Config&) { k.prepare(sr); k.reset(); }
  static void set(Kernel& k, int s, float v) { if (s == 0) k.setDrive(v); else k.setCoreCorner(v); }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel&) { return 0.0; }
};

// Tape stage: drive.
struct Tape {
  using Kernel = dsp::TapeStage;
  using Config = NoConfig;
  static constexpr int kSettings = 1;
  static void prepare(Kernel& k, double sr, const Config&) { k.prepare(sr); k.reset(); }
  static void set(Kernel& k, int, float v) { k.setDrive(v); }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel& k) { return std::floor(k.latency()); }  // whole frames, as Saturate
};

// Diode ladder: cutoff (Hz, the resonant frequency), resonance 0..1.
struct DiodeLadder {
  using Kernel = dsp::DiodeLadder;
  struct Config { double drive = 1.0; int oversample = 1; };
  static constexpr int kSettings = 2;
  static void prepare(Kernel& k, double sr, const Config& c) { k.prepare(sr); k.setOversampling(c.oversample); k.setDrive(c.drive); k.reset(); }
  static void set(Kernel& k, int s, float v) { if (s == 0) k.setCutoff(v); else k.setResonance(v); }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel& k) { return k.latency(); }
};

// Sallen-Key: cutoff (Hz), resonance 0..1.25 (>= 1 self-oscillates).
struct SallenKey {
  using Kernel = dsp::SallenKey;
  struct Config { int oversample = 1; };
  static constexpr int kSettings = 2;
  static void prepare(Kernel& k, double sr, const Config& c) { k.prepare(sr); k.setOversampling(c.oversample); k.reset(); }
  static void set(Kernel& k, int s, float v) { if (s == 0) k.setCutoff(v); else k.setResonance(v); }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel& k) { return k.latency(); }
};

// Passive EQ: low Hz, low boost dB, low atten dB, high Hz, high boost dB, high Q, high-atten Hz, high atten dB.
struct PassiveEq {
  struct Kernel {
    dsp::PassiveEq eq;
    float v[8] = {60.f, 0.f, 0.f, 8000.f, 0.f, 1.f, 16000.f, 0.f};
    void adoptState(const Kernel& o) { eq.adoptState(o.eq); }
  };
  using Config = NoConfig;
  static constexpr int kSettings = 8;
  static void prepare(Kernel& k, double sr, const Config&) { k.eq.prepare(sr); k.eq.reset(); }
  static void set(Kernel& k, int s, float v) {
    k.v[s] = v;
    if (s <= 2) k.eq.setLow(k.v[0], k.v[1], k.v[2]);
    else if (s <= 5) k.eq.setHighBoost(k.v[3], k.v[4], k.v[5]);
    else k.eq.setHighAtten(k.v[6], k.v[7]);
  }
  static float process(Kernel& k, float x) { return k.eq.process(x); }
  static double latency(const Kernel&) { return 0.0; }
};

// VCA compressor: threshold dB, ratio, makeup dB (true RMS, 15 ms).
struct VcaComp {
  using Kernel = dsp::VcaCompressor;
  using Config = NoConfig;
  static constexpr int kSettings = 3;
  static void prepare(Kernel& k, double sr, const Config&) { k.prepare(sr); k.setSoftKnee(true); }
  static void set(Kernel& k, int s, float v) { if (s == 0) k.setThreshold(v); else if (s == 1) k.setRatio(v); else k.setMakeup(v); }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel&) { return 0.0; }
};

// Opto compressor: threshold dB, peak reduction S (ratio 1 + S), makeup dB.
struct OptoComp {
  using Kernel = dsp::OptoCompressor;
  using Config = NoConfig;
  static constexpr int kSettings = 3;
  static void prepare(Kernel& k, double sr, const Config&) { k.prepare(sr); }
  static void set(Kernel& k, int s, float v) { if (s == 0) k.setThreshold(v); else if (s == 1) k.setPeakReduction(v); else k.setMakeup(v); }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel&) { return 0.0; }
};

// FET compressor: threshold dB, ratio, attack s, release s, makeup dB, colour.
struct FetComp {
  using Kernel = dsp::FetCompressor;
  using Config = NoConfig;
  static constexpr int kSettings = 6;
  static void prepare(Kernel& k, double sr, const Config&) { k.prepare(sr); }
  static void set(Kernel& k, int s, float v) {
    switch (s) {
      case 0: k.setThreshold(v); break;
      case 1: k.setRatio(v); break;
      case 2: k.setAttack(v); break;
      case 3: k.setRelease(v); break;
      case 4: k.setMakeup(v); break;
      default: k.setColour(v); break;
    }
  }
  static float process(Kernel& k, float x) { return k.process(x); }
  static double latency(const Kernel&) { return 0.0; }
};

// Vari-mu compressor: threshold dB, slope (dB per unit amplitude), release s, makeup dB.
struct VariMuComp {
  struct Kernel {
    dsp::VariMuCompressor c;
    void adoptState(const Kernel& o) { c.adoptState(o.c); }
  };
  using Config = NoConfig;
  static constexpr int kSettings = 4;
  static void prepare(Kernel& k, double sr, const Config&) { k.c.prepare(sr); }
  static void set(Kernel& k, int s, float v) {
    if (s == 0) k.c.setThreshold(v);
    else if (s == 1) k.c.setSlope(v);
    else if (s == 2) k.c.setTimes(0.0004, std::max(v, 0.01f));
    else k.c.setMakeup(v);
  }
  static float process(Kernel& k, float x) { return k.c.process(x); }
  static double latency(const Kernel&) { return 0.0; }
};

// BBD echo: time s, feedback, mix.
struct BbdEcho {
  struct Kernel {
    dsp::BbdDelay d;
    float mix = 0.3f;
    void adoptState(const Kernel& o) { d.adoptState(o.d); }
  };
  using Config = NoConfig;
  static constexpr int kSettings = 3;
  static void prepare(Kernel& k, double sr, const Config&) { k.d.prepare(sr); }
  static void set(Kernel& k, int s, float v) { if (s == 0) k.d.setTime(v); else if (s == 1) k.d.setFeedback(v); else k.mix = v; }
  static float process(Kernel& k, float x) { return mixed(x, k.d.process(x), k.mix); }
  static double latency(const Kernel&) { return 0.0; }
};

// Tape delay: time s, feedback, mix, drive, wow depth (fraction; flutter follows at a quarter).
struct TapeEcho {
  struct Kernel {
    dsp::TapeDelay d;
    float mix = 0.3f;
    void adoptState(const Kernel& o) { d.adoptState(o.d); }
  };
  struct Config { double maxSeconds = 2.0; };
  static constexpr int kSettings = 5;
  static void prepare(Kernel& k, double sr, const Config& c) { k.d.prepare(sr, c.maxSeconds); }
  static void set(Kernel& k, int s, float v) {
    switch (s) {
      case 0: k.d.setTime(v); break;
      case 1: k.d.setFeedback(v); break;
      case 2: k.mix = v; break;
      case 3: k.d.setDrive(v); break;
      default: k.d.setWow(v, 0.6); k.d.setFlutter(0.25 * v, 7.0); break;
    }
  }
  static float process(Kernel& k, float x) { return mixed(x, k.d.process(x), k.mix); }
  static double latency(const Kernel&) { return 0.0; }
};

}  // namespace spec

// Stereo BBD chorus. Inputs: 0 = signal (stereo; mono is broadcast), 1 = amount 0..1, 2 = rate (Hz).
class BbdChorusNode final : public Node {
 public:
  BbdChorusNode() : Node({2, 1, 1}, {2}) {}
  void prepare(double sr, int) override { c_.prepare(sr); lastA_ = lastR_ = -1.f; }
  void process(const ProcessArgs& a) override {
    for (int i = 0; i < a.numFrames; ++i) {
      const float am = a.input(1, 0)[i], rt = a.input(2, 0)[i];
      if (am != lastA_) { lastA_ = am; c_.setAmount(am); }
      if (rt != lastR_) { lastR_ = rt; c_.setRate(rt); }
      float l = a.input(0, 0)[i], r = a.input(0, 1)[i];
      c_.process(l, r);
      a.output(0, 0)[i] = l;
      a.output(0, 1)[i] = r;
    }
  }
  void adoptState(const Node& previous) noexcept override { c_.adoptState(static_cast<const BbdChorusNode&>(previous).c_); }

 private:
  dsp::BbdChorus c_;
  float lastA_ = -1.f, lastR_ = -1.f;
};

// Stereo spring reverb: two springs of different lengths (37 / 43 ms), one per side.
// Inputs: 0 = signal (stereo; mono is broadcast), 1 = decay (s, at 1 kHz), 2 = mix (wet amount 0..1).
class SpringNode final : public Node {
 public:
  SpringNode() : Node({2, 1, 1}, {2}) {}
  void prepare(double sr, int) override {
    s_[0].prepare(sr); s_[0].setLength(0.037);
    s_[1].prepare(sr); s_[1].setLength(0.043);
    lastD_ = -1.f;
  }
  void process(const ProcessArgs& a) override {
    for (int i = 0; i < a.numFrames; ++i) {
      const float d = a.input(1, 0)[i], m = a.input(2, 0)[i];
      if (d != lastD_) { lastD_ = d; s_[0].setDecay(d); s_[1].setDecay(d); }
      for (int c = 0; c < 2; ++c) {
        const float x = a.input(0, c)[i];
        a.output(0, c)[i] = spec::mixed(x, s_[c].process(x), m);
      }
    }
  }
  void adoptState(const Node& previous) noexcept override {
    const auto& o = static_cast<const SpringNode&>(previous);
    s_[0].adoptState(o.s_[0]);
    s_[1].adoptState(o.s_[1]);
  }

 private:
  dsp::SpringReverb s_[2];
  float lastD_ = -1.f;
};

}  // namespace tonic::graph
