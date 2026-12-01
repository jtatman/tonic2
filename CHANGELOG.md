# Changelog

## 0.1.0 (2026-12-01)

First tagged release: the Phase 1 core (milestones M1-M7) plus milestone M8, "Core 0.1".

### Core
- Header-only C++20 library: DSP kernels, graph builder and compiled graph, engine with lock-free graph swaps,
  smoothed parameters, macros, MIDI CC and learn, sample-accurate note, parameter and expression events.
- One node family: every setting is an input port; parameters and note signals enter as signals
  (`ParamSignalNode`, `ControlSignalNode`). The older parameter-id nodes (`graph/nodes.hpp`) are gone, and the
  port-driven nodes carry the plain names (`OscillatorNode`, `LadderNode`, `SvfNode`, `EnvelopeNode`).
- Click-free graph swaps: a new graph takes over the running state of the old one (phase, filter and delay
  memory, envelope stages, reverb tails, held voices). `Engine::setCarryState(false)` turns it off.
- Latency: `CompiledGraph::latency()` / `Engine::latency()`; parallel paths that are out of step are flagged
  (`latencyMismatch()`).
- Presets as JSON (`engine/preset.hpp`).
- `tonic/version.hpp`.

### DSP
- minBLEP oscillators, 2x/4x oversampled ladder, SVF, ADSR, white and pink noise, sequencing, cubic delays,
  ping-pong delay, bitcrusher, FDN reverb, compressor/limiter with sidechain.
- New in 0.1: lookahead brickwall limiter (`dsp/limiter.hpp`, never exceeds the ceiling) and BS.1770 / EBU
  R128 loudness metering (`dsp/loudness.hpp`, verified on EBU Tech 3341 signals at 44.1 and 48 kHz).

### Patching syntax, voices, mixer
- Expression syntax with `>>` effects, polyphonic voices (modes, stealing, unison, MPE-style expressions,
  channel and key routing, glide, pitch wheel), mixer with strips, groups, sends, FX returns and FX matrix.
- New in 0.1: `dsl::brickwall()`, `dsl::loudness()`; `Mixer::master()` meters loudness (`masterLoudness()`)
  and takes an optional brickwall limiter.

### Plugin and tools
- DPF adapter: VST3, CLAP, LV2 (VST2 for tests). 8-knob UI with a detail page and MIDI learn.
- New in 0.1: preset SAVE / LOAD in the plugin UI; latency reported to hosts; universal (arm64 + x86_64)
  macOS builds in CI; VST3 verified in a real host on macOS (`tools/host_render.sh`) as well as Windows.
- `tonic2_play` (audio devices + live MIDI), `tonic2_render` (`--layout`, `--set`, `--preset`, `--features`),
  `tonic2_match` (sound matching), text-to-patch agent with pluggable LLM backends and a listening critic.

### Known limitations
- Host automation through DPF is block-accurate (smoothed, so rarely audible); MIDI CC is sample-accurate.
- No automatic delay compensation for parallel paths with different latency (they are reported).
- The limiter detects sample peaks, not inter-sample (true) peaks.
- The plugin's preset file dialogs have not been exercised in a GUI host.
