# tonic2 API overview (v0.1)

tonic2 is header-only C++20. Add `include/` to the include path (or link the CMake target
`tonic2::tonic2`). Everything lives in namespace `tonic`. This page is the map; each header documents
its own details.

## Layers

| Layer | Headers | What you use it for |
|-|-|-|
| DSP kernels | `tonic/dsp/*.hpp` | Plain structs: oscillators, filters, envelopes, noise, sequencing, delays, reverb, dynamics, limiter, loudness, oversampling. Use them directly in any audio code. |
| Graph | `tonic/graph/*.hpp` | Nodes wrapping kernels, `GraphBuilder` → `CompiledGraph` |
| Engine | `tonic/engine/*.hpp` | Runs a compiled graph: parameters, macros, MIDI CC, note events, lock-free graph swaps, presets |
| Patching syntax | `tonic/dsl/patch.hpp`, `tonic/dsl/mixer.hpp` | Build graphs as expressions; mixer and FX matrix |
| Rendering | `tonic/render/*.hpp` | Offline rendering and WAV I/O |
| UI helpers | `tonic/ui/*.hpp` | Knob surface layout, value formatting, CC map serialisation |
| Analysis | `tonic/analysis/*.hpp` | STFT distance, CMA-ES, sound matching, audio features (offline) |
| Version | `tonic/version.hpp` | `tonic::kVersionString`, `TONIC2_VERSION_*` |

Front ends outside the library: `adapters/dpf` (VST3 / CLAP / LV2 plugin from any patch),
`adapters/standalone` (`tonic2_play`), `tools/` (render, match, golden, patch agent).

## The usual path: patch → compile → engine

```cpp
#include "tonic/dsl/patch.hpp"
#include "tonic/engine/engine.hpp"
using namespace tonic;

dsl::Patch p;
auto cutoff = p.param("cutoff", 80, 12000, 600);              // engine parameter (smoothed)
auto bright = p.param("brightness", 0, 1, 0);
p.macro(bright, {{cutoff, 0.f, 3000.f, 2.f}});                // macro: adds 0..3000 Hz, curve 2
p.midiCc(74, bright);
auto voices = p.voices({8, dsl::VoiceMode::Poly, 2, 9.f}, [&](dsl::Patch& v) {
  auto env = v.adsr(0.01, 0.3, 0.6, 0.4);
  v.output(v.saw(v.pitch()) * env * v.velocity() * 0.2f >> dsl::lowpass(v.use(cutoff) + env * 2000.f, 0.8f));
});
p.output(voices >> dsl::pan(0.f) >> dsl::brickwall(-1.f));
auto c = p.compile(48000.0, 512);           // c.graph (null on error), c.layout, c.error

engine::Engine e;
e.prepare(48000.0, 512, c.layout);          // control thread, audio stopped
e.setGraph(std::move(c.graph));             // control thread, any time; lock-free, click-free
e.process(nullptr, 0, outs, 2, frames, events, numEvents);   // audio thread
e.setParam(cutoffId, 2000.f);               // UI thread
e.collectGarbage();                         // control thread, frees replaced graphs
```

## Threads

| Call | Thread | Notes |
|-|-|-|
| `Patch` building, `compile`, `GraphBuilder::compile` | control | allocates |
| `Engine::prepare` | control, audio stopped | allocates |
| `Engine::setGraph`, `collectGarbage`, `setParam`, `mapCc`, `learnCc`, `setCarryState`, `latency` | control / UI | lock-free |
| `Engine::process`, every `Node::process`, `adoptState` | audio | never allocates, frees, locks or throws (tested) |
| Meter / loudness readouts (`Meter`, `LoudnessReadout`) | any | atomics |
| `presetToJson` / `presetFromJson`, analysis, rendering | control / offline | allocate |

## Events and timing

`engine::Event` carries a frame offset inside the `process()` call: note on/off (velocity, MIDI channel),
parameter values, per-note expressions (pitch bend, pressure, timbre), MIDI CC and pitch wheel. All take
effect on their exact frame. Parameters and macros are smoothed per sample. In the DPF plugin, MIDI CC is
sample-accurate and host automation is block-accurate (see the roadmap).

## Graph swaps

`Engine::setGraph` swaps graphs at the start of the next block. By default the new graph takes over the
running state of the old one, node by node in build order where type and channel layout match (phase,
filter and delay memory, envelope stages, held voices), so a rebuilt patch continues without a click.
`setCarryState(false)` starts each new graph from silence. Parameter values always survive swaps.

## Nodes (one family)

Every setting is an input port, so anything can modulate anything. Parameters and note signals enter
through `ParamSignalNode` and `ControlSignalNode`. Construction arguments are only things that cannot change
while a graph runs (channel counts, waveform, oversampling factor, lookahead, a fixed pan or gain).
Main nodes: `ConstantNode`, `GainNode`, `PanNode`, `BinaryOpNode`, `UnaryOpNode`, `OscillatorNode`,
`NoiseNode`, `LadderNode`, `SvfNode`, `EnvelopeNode`, `DelayNode`, `SmoothNode`, `SnapToScaleNode`,
`SelectNode`, effect nodes in `fx_nodes.hpp`, `VoiceNode`, and mixer nodes (`StripNode`, `MeterNode`,
`LoudnessMeterNode`, `LimiterNode`).

`CompiledGraph::latency()` reports the slowest path's delay (lookahead, oversampling, voices);
`Engine::latency()` returns it for the current graph and the plugin reports it to the host.

## Presets

`engine::presetToJson(layout, values, name)` and `engine::presetFromJson(json, layout)` read and write
`{"name": ..., "params": {name: value}}`, clamped to ranges, defaults for missing values, unknown names
reported. The same shape `tonic2_match --json` and the patch agent write.

## Stability

v0.1 is the first tagged API. Before 1.0, a minor version may change it; CHANGELOG.md lists every change.
Most stable: DSP kernels, `Engine`, `Event`, `ParamSpec`/`Layout`, the patching syntax and presets.
Most likely to change: graph node constructors (as nodes gain inputs), the DPF adapter's plugin glue, and
`tonic/analysis`. Planned work is in [roadmap.md](roadmap.md).
