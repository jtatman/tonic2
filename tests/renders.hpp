// Reference renders shared by the golden-file generator and the tests.
// Changing a render on purpose: run `tonic2_golden --update` and commit the new files.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "tonic/dsp/analog_filters.hpp"
#include "tonic/dsp/envelope.hpp"
#include "tonic/dsp/filters.hpp"
#include "tonic/dsp/noise.hpp"
#include "tonic/dsp/oscillator.hpp"
#include "tonic/dsp/saturation.hpp"
#include "tonic/dsp/vintage_dynamics.hpp"
#include "tonic/dsp/vintage_time.hpp"

namespace renders {

using namespace tonic::dsp;
constexpr double kRate = 48000.0;
constexpr int kFrames = 4096;

inline std::vector<float> oscillator(Waveform w, double hz, double pw = 0.5) {
  Oscillator o;
  o.prepare(kRate);
  o.setWaveform(w);
  o.setFrequency(hz);
  o.setPulseWidth(pw);
  std::vector<float> out(kFrames);
  o.process(out.data(), kFrames);
  return out;
}

inline std::vector<float> svfSweep() {
  WhiteNoise n(1234);
  Svf f;
  f.prepare(kRate);
  f.setQ(4.0);
  std::vector<float> out(kFrames);
  for (int i = 0; i < kFrames; ++i) {
    f.setCutoff(100.0 * std::pow(100.0, i / double(kFrames)));  // 100 Hz -> 10 kHz
    out[i] = f.processLow(n.process() * 0.5f);
  }
  return out;
}

inline std::vector<float> ladderResonant() {
  Oscillator o;
  o.prepare(kRate);
  o.setWaveform(Waveform::Saw);
  o.setFrequency(110.0);
  Ladder l;
  l.prepare(kRate);
  l.setResonance(0.85);
  l.setDrive(2.0);
  std::vector<float> out(kFrames);
  for (int i = 0; i < kFrames; ++i) {
    l.setCutoff(300.0 + 2700.0 * i / double(kFrames));
    out[i] = l.process(o.process());
  }
  return out;
}

inline std::vector<float> adsr() {
  Adsr e;
  e.prepare(kRate);
  e.set(0.01, 0.02, 0.5, 0.03);
  e.noteOn();
  std::vector<float> out(kFrames);
  for (int i = 0; i < kFrames; ++i) {
    if (i == 2400) e.noteOff();
    out[i] = e.process();
  }
  return out;
}

// M10 character blocks on a saw, each with a parameter swept so the render covers its range.
inline std::vector<float> sawThrough(double hz, const std::function<float(float, double)>& fx) {
  Oscillator o;
  o.prepare(kRate);
  o.setWaveform(Waveform::Saw);
  o.setFrequency(hz);
  std::vector<float> out(kFrames);
  for (int i = 0; i < kFrames; ++i) out[i] = fx(o.process(), i / double(kFrames));
  return out;
}

inline std::vector<float> triodeSaw() {
  Saturator s;
  s.prepare(kRate);
  s.setCurve(SaturationCurve::Triode);
  s.setOversampling(2);
  return sawThrough(110.0, [&](float x, double t) { s.setDrive(1.0 + 7.0 * t); return s.process(0.8f * x); });
}

inline std::vector<float> diodeLadderSweep() {
  DiodeLadder f;
  f.prepare(kRate);
  f.setResonance(0.85);
  f.setDrive(2.0);
  return sawThrough(55.0, [&](float x, double t) { f.setCutoff(200.0 * std::pow(15.0, t)); return f.process(x); });
}

inline std::vector<float> sallenKeySweep() {
  SallenKey f;
  f.prepare(kRate);
  f.setResonance(0.9);
  return sawThrough(110.0, [&](float x, double t) { f.setCutoff(300.0 * std::pow(10.0, t)); return f.process(0.5f * x); });
}

inline std::vector<float> tapeSaw() {
  TapeStage s;
  s.prepare(kRate);
  return sawThrough(220.0, [&](float x, double t) { s.setDrive(1.0 + 5.0 * t); return s.process(0.7f * x); });
}

// M11 vintage dynamics and time effects.
inline std::vector<float> optoSawBursts() {
  OptoCompressor c;
  c.prepare(kRate);
  c.setThreshold(-24.0);
  c.setPeakReduction(3.0);
  return sawThrough(110.0, [&](float x, double t) { return c.process((t < 0.5 ? 0.9f : 0.2f) * x); });
}

inline std::vector<float> bbdChorusSaw() {
  BbdChorus c;
  c.prepare(kRate);
  c.setRate(6.0);  // fast enough to sweep inside the render
  return sawThrough(220.0, [&](float x, double) { float l = 0.5f * x, r = l; c.process(l, r); return l - r; });
}

inline std::vector<float> tapeDelayClicks() {
  TapeDelay d;
  d.prepare(kRate, 0.1);
  d.setTime(0.02);
  d.setFeedback(0.7);
  d.setDrive(2.0);
  std::vector<float> out(kFrames);
  for (int i = 0; i < kFrames; ++i) out[i] = d.process(i % 1500 == 0 ? 0.8f : 0.f);
  return out;
}

inline std::vector<float> springClick() {
  SpringReverb s;
  s.prepare(kRate);
  s.setLength(0.02);
  std::vector<float> out(kFrames);
  for (int i = 0; i < kFrames; ++i) out[i] = s.process(i == 0 ? 1.f : 0.f);
  return out;
}

// shiftTolerant: threshold-driven stage changes may land one sample earlier/later across math
// libraries (last-bit exp/log differences), so each sample may match its neighbour in the reference.
struct Named { std::string name; std::function<std::vector<float>()> fn; bool shiftTolerant = false; };

inline std::vector<Named> all() {
  return {
      {"osc_saw_440", [] { return oscillator(Waveform::Saw, 440.0); }},
      {"osc_square_pw30_440", [] { return oscillator(Waveform::Square, 440.0, 0.3); }},
      {"osc_triangle_440", [] { return oscillator(Waveform::Triangle, 440.0); }},
      {"osc_sine_440", [] { return oscillator(Waveform::Sine, 440.0); }},
      {"svf_lp_sweep_q4", svfSweep},
      {"ladder_resonant_saw", ladderResonant},
      {"adsr_basic", adsr, true},
      {"saturator_triode_saw", triodeSaw},
      {"diode_ladder_sweep", diodeLadderSweep},
      {"sallen_key_sweep", sallenKeySweep},
      {"tape_saw", tapeSaw},
      {"opto_saw_bursts", optoSawBursts},
      {"bbd_chorus_saw_side", bbdChorusSaw},
      {"tape_delay_clicks", tapeDelayClicks},
      {"spring_click", springClick},
  };
}

}  // namespace renders
