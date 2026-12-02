// The library's processing kernels as bench devices with representative settings, for the measurement
// bench (measure.hpp, tools/measure.cpp, tests/measure_effects_tests.cpp). Each device states what kind
// of processor it is, which decides the measurements that make sense for it.
#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "../dsp/analog_filters.hpp"
#include "../dsp/delay.hpp"
#include "../dsp/dynamics.hpp"
#include "../dsp/filters.hpp"
#include "../dsp/limiter.hpp"
#include "../dsp/oversampling.hpp"
#include "../dsp/reverb.hpp"
#include "../dsp/saturation.hpp"
#include "../dsp/vintage_dynamics.hpp"
#include "../dsp/vintage_time.hpp"
#include "measure.hpp"

namespace tonic::analysis {

enum class DeviceKind { Filter, Saturation, Dynamics, Delay, Reverb, LoFi, Utility };

struct BenchDevice {
  std::string name;         // short id, e.g. "svf-lowpass"
  std::string description;  // settings in words
  DeviceKind kind;
  DeviceFactory make;
  int reportedLatency = 0;  // what the kernel says about itself (checked against the measurement)
  double stepHighDb = -6.0; // level of the high step in attack / release measurements (dynamics)
};

inline const char* kindName(DeviceKind k) {
  switch (k) {
    case DeviceKind::Filter: return "filter";
    case DeviceKind::Saturation: return "saturation";
    case DeviceKind::Dynamics: return "dynamics";
    case DeviceKind::Delay: return "delay";
    case DeviceKind::Reverb: return "reverb";
    case DeviceKind::LoFi: return "lo-fi";
    case DeviceKind::Utility: return "utility";
  }
  return "?";
}

inline std::vector<BenchDevice> standardDevices(double sr) {
  std::vector<BenchDevice> d;

  auto svf = [sr](int mode, double hz, double q) -> DeviceFactory {
    return [sr, mode, hz, q] {
      auto f = std::make_shared<dsp::Svf>();
      f->prepare(sr);
      f->setCutoff(hz);
      f->setQ(q);
      return Processor([f, mode](float x) {
        const auto o = f->process(x);
        return mode == 0 ? o.low : mode == 1 ? o.high : mode == 2 ? o.band : o.notch;
      });
    };
  };
  d.push_back({"svf-lowpass", "state-variable low-pass, 1 kHz, Q 0.707", DeviceKind::Filter, svf(0, 1000, 0.7071)});
  d.push_back({"svf-highpass", "state-variable high-pass, 1 kHz, Q 0.707", DeviceKind::Filter, svf(1, 1000, 0.7071)});
  d.push_back({"svf-bandpass", "state-variable band-pass, 1 kHz, Q 4", DeviceKind::Filter, svf(2, 1000, 4.0)});
  d.push_back({"svf-notch", "state-variable notch, 1 kHz, Q 2", DeviceKind::Filter, svf(3, 1000, 2.0)});

  auto ladder = [sr](double hz, double res, double drive, int os) -> DeviceFactory {
    return [sr, hz, res, drive, os] {
      auto f = std::make_shared<dsp::Ladder>();
      f->prepare(sr);
      f->setOversampling(os);
      f->setCutoff(hz);
      f->setResonance(res);
      f->setDrive(drive);
      return Processor([f](float x) { return f->process(x); });
    };
  };
  d.push_back({"ladder", "4-pole ladder low-pass, 1 kHz, resonance 0, drive 1", DeviceKind::Filter, ladder(1000, 0.0, 1.0, 1)});
  d.push_back({"ladder-resonant", "ladder, 1 kHz, resonance 0.8", DeviceKind::Filter, ladder(1000, 0.8, 1.0, 1)});
  {
    dsp::Ladder probe;
    probe.prepare(sr);
    probe.setOversampling(4);
    const int os4 = static_cast<int>(std::lround(probe.latency()));
    d.push_back({"ladder-driven", "ladder, 8 kHz (open), drive 4, no oversampling", DeviceKind::Saturation, ladder(8000, 0.0, 4.0, 1)});
    d.push_back({"ladder-driven-4x", "ladder, 8 kHz (open), drive 4, 4x oversampling", DeviceKind::Saturation,
                 ladder(8000, 0.0, 4.0, 4), os4});
  }

  // M10 character blocks: analog-model filters, ADAA saturation, transformer, tape.
  auto diode = [sr](double hz, double res) -> DeviceFactory {
    return [sr, hz, res] {
      auto f = std::make_shared<dsp::DiodeLadder>();
      f->prepare(sr);
      f->setCutoff(hz);
      f->setResonance(res);
      return Processor([f](float x) { return f->process(x); });
    };
  };
  d.push_back({"diode-ladder", "diode ladder, cutoff (resonant frequency) 1 kHz, resonance 0 (open-loop -3 dB at 99 Hz)", DeviceKind::Filter,
               diode(1000, 0.0)});
  d.push_back({"diode-ladder-resonant", "diode ladder, 1 kHz, resonance 0.9", DeviceKind::Filter, diode(1000, 0.9)});
  auto sk = [sr](double hz, double res) -> DeviceFactory {
    return [sr, hz, res] {
      auto f = std::make_shared<dsp::SallenKey>();
      f->prepare(sr);
      f->setCutoff(hz);
      f->setResonance(res);
      return Processor([f](float x) { return f->process(x); });
    };
  };
  d.push_back({"sallen-key", "OTA Sallen-Key low-pass, 1 kHz, resonance 0 (Q 0.5)", DeviceKind::Filter, sk(1000, 0.0)});
  d.push_back({"sallen-key-resonant", "OTA Sallen-Key low-pass, 1 kHz, resonance 0.8 (Q 2.5)", DeviceKind::Filter, sk(1000, 0.8)});
  d.push_back({"passive-eq", "passive program EQ: 60 Hz +10 / -6 dB, 8 kHz bell +6 dB Q 1, 16 kHz shelf -4 dB", DeviceKind::Filter, [sr] {
                 auto e = std::make_shared<dsp::PassiveEq>();
                 e->prepare(sr);
                 e->setLow(60, 10, 6);
                 e->setHighBoost(8000, 6, 1.0);
                 e->setHighAtten(16000, 4);
                 return Processor([e](float x) { return e->process(x); });
               }});

  auto sat = [sr](dsp::SaturationCurve c, double drive, double asym, bool adaa, int os) -> DeviceFactory {
    return [sr, c, drive, asym, adaa, os] {
      auto s = std::make_shared<dsp::Saturator>();
      s->prepare(sr);
      s->setCurve(c);
      if (asym != 0.0) s->setAsymmetry(asym);
      s->setDrive(drive);
      s->setAntialias(adaa);
      s->setOversampling(os);
      return Processor([s](float x) { return s->process(x); });
    };
  };
  using SC = dsp::SaturationCurve;
  {
    dsp::Saturator probe;
    probe.prepare(sr);
    probe.setOversampling(2);
    const int lat2 = static_cast<int>(std::lround(probe.latency()));
    d.push_back({"sat-tanh-plain", "tanh waveshaper, drive 4, no antialiasing", DeviceKind::Saturation, sat(SC::Tanh, 4, 0, false, 1)});
    d.push_back({"sat-tanh", "tanh waveshaper, drive 4, ADAA", DeviceKind::Saturation, sat(SC::Tanh, 4, 0, true, 1)});
    d.push_back({"sat-tanh-2x", "tanh waveshaper, drive 4, ADAA at 2x oversampling", DeviceKind::Saturation, sat(SC::Tanh, 4, 0, true, 2), lat2});
    d.push_back({"sat-hardclip-plain", "hard clipper, drive 4, no antialiasing", DeviceKind::Saturation, sat(SC::HardClip, 4, 0, false, 1)});
    d.push_back({"sat-hardclip", "hard clipper, drive 4, ADAA", DeviceKind::Saturation, sat(SC::HardClip, 4, 0, true, 1)});
    d.push_back({"sat-diode", "diode (asymmetric exponential) clipper, drive 2, negative side k 2, ADAA", DeviceKind::Saturation,
                 sat(SC::Diode, 2, 2.0, true, 1)});
    d.push_back({"sat-triode", "triode (bias-shifted tanh), drive 2, bias 0.5, ADAA", DeviceKind::Saturation, sat(SC::Triode, 2, 0.5, true, 1)});
  }
  d.push_back({"transformer", "transformer core saturation, core corner 40 Hz, drive 4", DeviceKind::Saturation, [sr] {
                 auto t = std::make_shared<dsp::Transformer>();
                 t->prepare(sr);
                 t->setCoreCorner(40);
                 t->setDrive(4);
                 return Processor([t](float x) { return t->process(x); });
               }});
  {
    dsp::TapeStage probe;
    probe.prepare(sr);
    d.push_back({"tape", "tape stage: +12 dB emphasis at 3 kHz, tanh drive 3 with ADAA at 2x, de-emphasis", DeviceKind::Saturation,
                 [sr] {
                   auto t = std::make_shared<dsp::TapeStage>();
                   t->prepare(sr);
                   t->setDrive(3);
                   return Processor([t](float x) { return t->process(x); });
                 },
                 static_cast<int>(std::lround(probe.latency()))});
  }

  auto comp = [sr](float thr, float ratio, float knee, float att, float rel) -> DeviceFactory {
    return [sr, thr, ratio, knee, att, rel] {
      auto c = std::make_shared<dsp::Compressor>();
      c->prepare(sr);
      c->setThreshold(thr);
      c->setRatio(ratio);
      c->setKnee(knee);
      c->setAttack(att);
      c->setRelease(rel);
      return Processor([c](float x) { return c->process(x); });
    };
  };
  d.push_back({"compressor", "compressor, -20 dB threshold, 4:1, hard knee, 5 ms / 100 ms", DeviceKind::Dynamics,
               comp(-20.f, 4.f, 0.f, 0.005f, 0.1f)});
  d.push_back({"compressor-soft", "compressor, -20 dB, 4:1, 12 dB soft knee, 20 ms / 250 ms", DeviceKind::Dynamics,
               comp(-20.f, 4.f, 12.f, 0.02f, 0.25f)});
  {
    const int la = static_cast<int>(std::lround(0.0015 * sr));
    d.push_back({"brickwall", "lookahead brickwall limiter, -1 dB ceiling, 1.5 ms, 100 ms release", DeviceKind::Dynamics,
                 [sr, la] {
                   auto l = std::make_shared<dsp::Limiter>();
                   l->prepare(sr, 1, la);
                   l->setCeilingDb(-1.f);
                   l->setRelease(0.1f);
                   return Processor([l](float x) { l->process(&x); return x; });
                 },
                 la - 1, 6.0});
  }

  d.push_back({"delay", "delay line read 250 ms behind the write (cubic), no feedback", DeviceKind::Delay,
               [sr] {
                 auto line = std::make_shared<dsp::DelayLine>();
                 line->prepare(sr, 1.0);
                 const double samples = 0.25 * sr;
                 return Processor([line, samples](float x) {
                   const float y = line->read(samples);
                   line->write(x);
                   return y;
                 });
               },
               static_cast<int>(std::lround(0.25 * sr))});
  d.push_back({"reverb", "FDN reverb, size 0.5, decay 1.8 s, damping 8 kHz, fully wet (left)", DeviceKind::Reverb, [sr] {
                 auto r = std::make_shared<dsp::Reverb>();
                 r->prepare(sr);
                 r->setSize(0.5f);
                 r->setDecay(1.8f);
                 r->setDamping(8000.f);
                 return Processor([r](float x) {
                   float l, rr;
                   r->process(x, x, l, rr);
                   return l;
                 });
               }});

  // M11 vintage dynamics and time effects.
  d.push_back({"vca-comp", "VCA compressor, true RMS (15 ms), -20 dB threshold, 4:1, hard knee", DeviceKind::Dynamics, [sr] {
                 auto c = std::make_shared<dsp::VcaCompressor>();
                 c->prepare(sr);
                 c->setThreshold(-20); c->setRatio(4);
                 return Processor([c](float x) { return c->process(x); });
               }});
  d.push_back({"opto-comp", "opto compressor (feedback), -20 dB threshold, peak reduction 2 (3:1)", DeviceKind::Dynamics, [sr] {
                 auto c = std::make_shared<dsp::OptoCompressor>();
                 c->prepare(sr);
                 c->setThreshold(-20); c->setPeakReduction(2);
                 return Processor([c](float x) { return c->process(x); });
               }});
  d.push_back({"fet-comp", "FET compressor, -20 dB, 4:1, 200 us / 100 ms, colour 0.5", DeviceKind::Dynamics, [sr] {
                 auto c = std::make_shared<dsp::FetCompressor>();
                 c->prepare(sr);
                 c->setThreshold(-20); c->setRatio(4); c->setAttack(200e-6); c->setRelease(0.1); c->setColour(0.5);
                 return Processor([c](float x) { return c->process(x); });
               }});
  d.push_back({"varimu-comp", "variable-mu compressor, -20 dB threshold, 20 dB per unit amplitude, 0.4 ms / 300 ms", DeviceKind::Dynamics, [sr] {
                 auto c = std::make_shared<dsp::VariMuCompressor>();
                 c->prepare(sr);
                 c->setThreshold(-20); c->setSlope(20); c->setTimes(0.0004, 0.3);
                 return Processor([c](float x) { return c->process(x); });
               }});
  d.push_back({"bbd-chorus", "BBD chorus, 2 x 1024 stages, 7 +/- 2.5 ms at 0.45 Hz, amount 1 (left out)", DeviceKind::Delay, [sr] {
                 auto c = std::make_shared<dsp::BbdChorus>();
                 c->prepare(sr);
                 return Processor([c](float x) { float l = x, r = x; c->process(l, r); return l; });
               }});
  d.push_back({"bbd-delay", "BBD echo, 4096 stages, 250 ms (clock 8.2 kHz, bandwidth 3.3 kHz), no feedback, wet", DeviceKind::Delay,
               [sr] {
                 auto b = std::make_shared<dsp::BbdDelay>();
                 b->prepare(sr);
                 b->setTime(0.25);
                 return Processor([b](float x) { return b->process(x); });
               },
               static_cast<int>(std::lround(0.25 * sr))});
  d.push_back({"tape-delay", "tape delay, 300 ms, no feedback, wow 0.15 % at 0.6 Hz, flutter 0.04 % at 7 Hz, wet", DeviceKind::Delay,
               [sr] {
                 auto t = std::make_shared<dsp::TapeDelay>();
                 t->prepare(sr);
                 t->setTime(0.3);
                 t->setDrive(1.5);
                 return Processor([t](float x) { return t->process(x); });
               },
               static_cast<int>(std::lround(0.3 * sr))});
  d.push_back({"spring", "spring reverb, 37 ms loop, 100 all-passes a -0.65, decay 2 s at 1 kHz, wet", DeviceKind::Reverb, [sr] {
                 auto s = std::make_shared<dsp::SpringReverb>();
                 s->prepare(sr);
                 return Processor([s](float x) { return s->process(x); });
               }});

  auto crush = [sr](float bits) -> DeviceFactory {
    return [sr, bits] {
      auto c = std::make_shared<dsp::BitCrusher>();
      c->prepare(sr);
      return Processor([c, bits, sr](float x) { return c->process(x, bits, sr); });
    };
  };
  d.push_back({"crush-8bit", "bitcrusher, 8 bits, no rate reduction", DeviceKind::LoFi, crush(8.f)});
  d.push_back({"crush-12bit", "bitcrusher, 12 bits, no rate reduction", DeviceKind::LoFi, crush(12.f)});

  auto oversampler = [](int factor) -> DeviceFactory {
    return [factor] {
      auto os = std::make_shared<dsp::Oversampler>();
      os->prepare(factor);
      return Processor([os, factor](float x) {
        float buf[4];
        os->up(x, buf);
        (void)factor;
        return os->down(buf);
      });
    };
  };
  {
    dsp::Oversampler o2, o4;
    o2.prepare(2);
    o4.prepare(4);
    d.push_back({"oversampler-2x", "halfband up/down pair, 2x (no processing between)", DeviceKind::Utility, oversampler(2),
                 static_cast<int>(std::lround(o2.latency()))});
    d.push_back({"oversampler-4x", "halfband up/down pair, 4x (no processing between)", DeviceKind::Utility, oversampler(4),
                 static_cast<int>(std::lround(o4.latency()))});
  }
  return d;
}

}  // namespace tonic::analysis
