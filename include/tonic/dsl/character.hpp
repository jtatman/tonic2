// Patching syntax for the character blocks (graph/character_nodes.hpp): `signal >> dsl::diodeLadder(...)`.
// Settings are Values (constants, params or signals), like every other effect.
//
//   saturate(curve, drive, asym, os)    tanh / hard clip / diode / triode waveshaper with ADAA
//   transformer(drive, coreHz)          core saturation, lows first
//   tape(drive)                         emphasis + ADAA tanh + de-emphasis (2x)
//   diodeLadder(cutoff, res, drive, os) 4-pole coupled ladder, cutoff = resonant frequency
//   sallenKey(cutoff, res, os)          OTA 2-pole with limited feedback
//   passiveEq(...)                      program-EQ boost/cut, bell, high shelf
//   vcaComp / optoComp / fetComp / variMu   compressor topologies (unlinked per channel)
//   bbdChorus(amount, rate)             stereo BBD chorus
//   bbdEcho(time, feedback, mix)        4096-stage BBD echo
//   tapeEcho(time, feedback, mix, drive, wow)   tape delay
//   spring(decay, mix)                  stereo spring reverb
#pragma once

#include "../graph/character_nodes.hpp"
#include "patch.hpp"

namespace tonic::dsl {

namespace detail {
template <class Spec>
Signal kernel(Signal in, typename Spec::Config cfg, std::initializer_list<Value> settings) {
  return in.patch()->effect(std::make_unique<graph::KernelNode<Spec>>(in.channels(), cfg), in, settings, in.channels());
}
inline Signal stereo(Signal in, std::unique_ptr<graph::Node> node, std::initializer_list<Value> settings) {
  return in.patch()->effect(std::move(node), in, settings, 2);
}
}  // namespace detail

using dsp::SaturationCurve;

struct Saturate {
  SaturationCurve curve;
  Value drive, asym;
  int oversample;
  bool antialias;
  Signal apply(Signal in) const {
    return detail::kernel<graph::spec::Saturate>(in, {curve, oversample, antialias}, {drive, asym});
  }
};
// asym: diode negative-side clip k, triode bias b; 0 keeps the curve's default (diode 2, triode 0.5).
inline Saturate saturate(SaturationCurve curve, Value drive, Value asym = 0.f, int oversample = 1, bool antialias = true) {
  return {curve, drive, asym, oversample, antialias};
}

struct Transformer {
  Value drive, coreHz;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::Transformer>(in, {}, {drive, coreHz}); }
};
inline Transformer transformer(Value drive = 2.f, Value coreHz = 40.f) { return {drive, coreHz}; }

struct Tape {
  Value drive;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::Tape>(in, {}, {drive}); }
};
inline Tape tape(Value drive = 2.f) { return {drive}; }

struct DiodeLadder {
  Value cutoff, resonance;
  double drive;
  int oversample;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::DiodeLadder>(in, {drive, oversample}, {cutoff, resonance}); }
};
inline DiodeLadder diodeLadder(Value cutoff, Value resonance = 0.f, double drive = 1.0, int oversample = 1) {
  return {cutoff, resonance, drive, oversample};
}

struct SallenKey {
  Value cutoff, resonance;
  int oversample;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::SallenKey>(in, {oversample}, {cutoff, resonance}); }
};
inline SallenKey sallenKey(Value cutoff, Value resonance = 0.f, int oversample = 1) { return {cutoff, resonance, oversample}; }

struct PassiveEq {
  Value lowHz = 60.f, lowBoost = 0.f, lowAtten = 0.f, highHz = 8000.f, highBoost = 0.f, highQ = 1.f, highAttenHz = 16000.f,
        highAtten = 0.f;
  Signal apply(Signal in) const {
    return detail::kernel<graph::spec::PassiveEq>(in, {}, {lowHz, lowBoost, lowAtten, highHz, highBoost, highQ, highAttenHz, highAtten});
  }
};
inline PassiveEq passiveEq(Value lowHz, Value lowBoost, Value lowAtten, Value highHz, Value highBoost, Value highQ = 1.f,
                           Value highAttenHz = 16000.f, Value highAtten = 0.f) {
  return {lowHz, lowBoost, lowAtten, highHz, highBoost, highQ, highAttenHz, highAtten};
}

struct VcaComp {
  Value threshold, ratio, makeup;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::VcaComp>(in, {}, {threshold, ratio, makeup}); }
};
inline VcaComp vcaComp(Value threshold = -18.f, Value ratio = 3.f, Value makeup = 0.f) { return {threshold, ratio, makeup}; }

struct OptoComp {
  Value threshold, peakReduction, makeup;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::OptoComp>(in, {}, {threshold, peakReduction, makeup}); }
};
inline OptoComp optoComp(Value threshold = -20.f, Value peakReduction = 2.f, Value makeup = 0.f) {
  return {threshold, peakReduction, makeup};
}

struct FetComp {
  Value threshold, ratio, attack, release, makeup, colour;
  Signal apply(Signal in) const {
    return detail::kernel<graph::spec::FetComp>(in, {}, {threshold, ratio, attack, release, makeup, colour});
  }
};
inline FetComp fetComp(Value threshold = -20.f, Value ratio = 4.f, Value attack = 0.0002f, Value release = 0.1f, Value makeup = 0.f,
                       Value colour = 0.5f) {
  return {threshold, ratio, attack, release, makeup, colour};
}

struct VariMu {
  Value threshold, slope, release, makeup;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::VariMuComp>(in, {}, {threshold, slope, release, makeup}); }
};
inline VariMu variMu(Value threshold = -20.f, Value slope = 20.f, Value release = 0.3f, Value makeup = 0.f) {
  return {threshold, slope, release, makeup};
}

struct BbdChorus {
  Value amount, rate;
  Signal apply(Signal in) const { return detail::stereo(in, std::make_unique<graph::BbdChorusNode>(), {amount, rate}); }
};
inline BbdChorus bbdChorus(Value amount = 1.f, Value rate = 0.45f) { return {amount, rate}; }

struct BbdEcho {
  Value time, feedback, mix;
  Signal apply(Signal in) const { return detail::kernel<graph::spec::BbdEcho>(in, {}, {time, feedback, mix}); }
};
inline BbdEcho bbdEcho(Value time = 0.3f, Value feedback = 0.4f, Value mix = 0.3f) { return {time, feedback, mix}; }

struct TapeEcho {
  Value time, feedback, mix, drive, wow;
  double maxSeconds;
  Signal apply(Signal in) const {
    return detail::kernel<graph::spec::TapeEcho>(in, {maxSeconds}, {time, feedback, mix, drive, wow});
  }
};
inline TapeEcho tapeEcho(Value time = 0.35f, Value feedback = 0.4f, Value mix = 0.3f, Value drive = 1.5f, Value wow = 0.0015f,
                         double maxSeconds = 2.0) {
  return {time, feedback, mix, drive, wow, maxSeconds};
}

struct Spring {
  Value decay, mix;
  Signal apply(Signal in) const { return detail::stereo(in, std::make_unique<graph::SpringNode>(), {decay, mix}); }
};
inline Spring spring(Value decay = 2.f, Value mix = 0.25f) { return {decay, mix}; }

}  // namespace tonic::dsl
