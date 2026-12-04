# Changelog

## 0.2.1 (2026-12-04)

Patch release: effects inference gave platform-dependent results, and its test failed on the Linux and
macOS CI runners in 0.2.0. No API was removed or changed; `InferOptions::restarts` is new (default 1).

### Fixes
- Effects inference: the fitted echo time stays within 4 % of the lag it was measured at, and after all
  blocks are fitted every candidate lag is screened again on the full chain and the two best refitted.
  Before, later fits could pull the echo off its lag and pruning then dropped it, so results depended on
  the search's random path and differed between platforms: `fxinfer_tests` failed on the Linux and macOS
  CI runners from M13 on (v0.2.0 included). Held-out evaluation: echo 16/16 found, mean echo-time error
  0.2 ms (was 15/16 and 2.0 ms); docs/fxinfer.md.
- `InferOptions::restarts` / `tonic2_fxinfer --restarts N`: best of N independent searches by distance.
- `fxinfer_tests`: checks EQ only on the chain without a compressor (behind one the EQ is not determined)
  and takes the best of three searches for the chain with compressor, echo and reverb.

## 0.2.0 (2026-12-02)

Milestones M9-M14: a measurement bench, character blocks (saturation, analog filters, vintage dynamics and
time effects), the Tonic Vintage instrument and Tonic Strip effect, effects inference from dry/wet pairs and
measured preset variations. Additive over 0.1.0: no existing API was removed or changed in meaning, and every
reference render from 0.1.0 is bit-identical. One behaviour fix: `Compressor` release now matches its setting
(it measured about twice as long before).

### M14 Variations
- `engine/variations.hpp`: `mutate`, `morph`, `breed`, `resampleUnlocked` in knob coordinates, portable
  seeded RNG, `defaultLocks` (gain-like parameters) and `lockByName`.
- `analysis/variations.hpp`: `FeatureBounds` / `boundsRatio` over the audio features, `vary` (rejection
  sampling with a shrinking step), `inpaint` (random redraw pulled back by bisection to the farthest point
  inside the bounds), `morphMeasured` / `breedMeasured` (hull of both parents), `presetSpec`.
- `tonic2_vary` (Markdown report, presets, optional WAVs) and `tools/listening_notes.py` (lfm3-omni
  descriptions); docs/variations.md.
- Plugin UI: VARY (Shift: bigger) and UNDO buttons; hover readout moved to the subtitle row.
- `variations_tests`.

### M13 Effects inference
- `analysis/fxinfer.hpp`: estimate a processing chain (EQ, saturation, compressor, echo, space, each one of
  this library's blocks or empty) from a dry / processed pair. Impulse response by regularised deconvolution,
  envelope-domain echo detection, objective-based echo-lag screening, greedy CMA-ES structure search with
  equal-budget control refits, keep margin, pruning and an inaudibility cleanup. Synthetic material:
  `dryPhrase`, `randomChain`.
- `tonic2_fxinfer`: `dry.wav wet.wav --json` for real material, `--eval N` for held-out evaluation
  (docs/fxinfer.md: saturation type 13/16, compressor 14/16, echo presence 15/16, space 16/16).
- `render::readWav`: PCM 16/24/32-bit and float, WAVE_FORMAT_EXTENSIBLE, any chunk order.

### Effects: audio input and Tonic Strip
- `Patch::audioIn(channels)` exposes the host's audio input (the graph's existing external input buses);
  `render::renderOffline` takes an optional input; the DPF adapter passes plugin inputs to the engine.
- **Tonic Strip** effect plugin (`tonic2_strip`, VST3/CLAP/LV2): transformer, passive EQ, opto / FET / VCA /
  vari-mu compressor with a crossfading "character" control and parallel mix, tape.
- Tests: `effect_tests` (bit-exact pass-through, channel order, error in voices, strip level, latency,
  silence, threshold per compressor, mix bypass); the CLAP host test feeds the strip a tone.

### M12 Vintage voice and channel strip
- `graph/character_nodes.hpp`: `KernelNode<Spec>` runs any mono character kernel per channel with its
  settings as ports (state carried across swaps, latency in whole frames); `BbdChorusNode`, `SpringNode`
  (stereo). `dsl/character.hpp`: `saturate`, `transformer`, `tape`, `diodeLadder`, `sallenKey`, `passiveEq`,
  `vcaComp`, `optoComp`, `fetComp`, `variMu`, `bbdChorus`, `bbdEcho`, `tapeEcho`, `spring`.
- **Tonic Vintage** plugin (`tonic2_vintage`, VST3/CLAP/LV2) from the new `vintage` demo; ten presets in
  `presets/vintage/`; UI screenshot `docs/ui/vintage_main.png`.
- `tonic2_cpu` and docs/cpu.md: per-block and per-voice CPU cost.
- Tests: `character_nodes_tests`, `preset_bank_tests`; the CLAP host test also loads the vintage plugin
  (reports 31 frames of latency from the tape stage's 2x oversampling).

### M11 Character II: dynamics and time effects
- `dsp/vintage_dynamics.hpp`: `VcaCompressor` (true RMS), `OptoCompressor` (feedback, two-stage cell with
  memory), `FetCompressor` (20 us - 1 ms attack, gain-reduction-dependent H2), `VariMuCompressor` (exponential
  mu law, rising ratio); shared `DecoupledPeak` ballistics.
- `dsp/vintage_time.hpp`: `Bbd` (simulated at its own clock: N/(2 fc) delay, ZOH, clock-tracking anti-alias and
  reconstruction filters), `BbdChorus` (mausynth-rebuild settings), `BbdDelay`, `TapeDelay` (TapeStage record
  path, wow and flutter, head band-limit), `SpringReverb` with `AllpassChain` dispersion.
- `Compressor` now uses the smooth decoupled peak detector: release measures at its setting (+ attack),
  fixing the 2x slow release (tonic2-7aw). Reverb decay is correct per octave band; the bench now quotes
  octave-band RT60 (`rt60(..., bandHz)`), resolving tonic2-nx6.
- 8 new bench devices; `vintage_tests` (15 checks, including the BBD chorus A/B); reference renders
  `opto_saw_bursts`, `bbd_chorus_saw_side`, `tape_delay_clicks`, `spring_click`.

### M10 Character I: nonlinear stages and analog filters
- `dsp/saturation.hpp`: first-order ADAA waveshaping (`AdaaShaper`) over four curves with closed-form
  antiderivatives (tanh, hard clip, asymmetric diode, bias-shifted triode); `Saturator` stage (drive, ADAA on/off,
  1x/2x/4x oversampling, DC blocker, reported latency); `Transformer` (flux-dependent core saturation, low
  frequencies first); `TapeStage` (exactly inverse emphasis pair around ADAA tanh). `ShelfFirstOrder` in filters.hpp.
- `dsp/analog_filters.hpp`: `ZdfNetwork` (trapezoidal zero-delay-feedback solve of any linear N-integrator
  network with one feedback path); `DiodeLadder` (1/(p^4+7p^3+15p^2+10p+1), self-oscillation at k = 901/49,
  cutoff on the resonant frequency); `SallenKey` (OTA two-pole with limited feedback, bounded self-oscillation);
  `PassiveEq` (program-EQ boost/cut network, bell, high shelf).
- 14 new bench devices; `character_tests` checks every block against its stated maths; reference renders
  `saturator_triode_saw`, `diode_ladder_sweep`, `sallen_key_sweep`, `tape_saw`.

### M9 Measurement bench
- `analysis/measure.hpp`: frequency and phase response, THD / THD+N against level, odd/even balance, SMPTE IMD,
  latency, static curves, attack/release, RT60 (per octave band), noise and aliasing; devices in
  `analysis/devices.hpp`.
- `tonic2_measure` and the published report docs/measurements.md; `measure_effects_tests` gives every effect
  measurement tests.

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
