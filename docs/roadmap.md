# tonic2 roadmap

Status: 2026-12-01. M8 is done (v0.1.0) and M9-M14 are done (v0.2.0): every milestone in this plan is complete. This replaces the open-ended "what next" lists: everything below is sorted into
needs, wants and nice-to-haves, and grouped into milestones with exit criteria. Milestones M1-M7 (the
Phase 1 core) are done; this document starts at M8. Beads epics track each milestone.

## Direction in one paragraph

Finish and stabilise the core engine, then grow it into a **vintage synthesis and character-effects
engine** built from small, measured building blocks: nonlinear stages, analog-style filters, dynamics,
time-based effects and console paths, each with the maths written down and tests that measure it.
Machine learning stays at the edges: offline tools that analyse audio and fit parameters, never a
requirement in the audio path. The text-to-patch LLM agent is finished as an experiment and goes on the
back burner.

## What exists today

| Area | Assets |
|-|-|
| Core library (`include/tonic/`, header-only C++20) | DSP kernels, graph builder with lock-free swap, engine with smoothed parameters and macros, sample-accurate events, patching syntax, polyphonic voices, mixer and FX matrix |
| DSP | minBLEP oscillators, 2×/4× oversampled ladder, SVF, ADSR, white/pink/smooth noise, FDN reverb, compressor/limiter/ducker, cubic delay, ping-pong, bitcrusher, sequencing (metro, stepper, sample-and-hold) |
| Front ends | DPF plugin (VST3, CLAP, LV2; VST2 test-only) with an 8-macro UI and MIDI learn; `tonic2_play` standalone (audio devices + live MIDI); offline renderer |
| Analysis (`include/tonic/analysis/`) | FFT and multi-resolution STFT distance, CMA-ES, sound matching (`tonic2_match`), audio features |
| Tools | `tonic2_render` (`--layout/--set/--features`), `tonic2_match`, golden renders, songengine host test, Windows build script, `patch_agent` (4 LLM backends, listening critic), `bench.py` |
| Quality | 10 C++ test suites, bit-identical reference renders across gcc/clang/MSVC, sanitizers, allocation tracking, CI on Linux/Windows/macOS (8 jobs) |
| Docs | design doc (Tonic repo), AI synthesis survey, this roadmap, README per area |
| Related workspace projects | `vital-synth-preset-generator` (stems, audio→MIDI, timbre→Vital patches, ES refinement); `mausynth-rebuild` (BBD-style chorus, FDN room, polyphase halfband decimator, preset authoring); `basshouse-synth`; `synth-knowledge` (notes on synths and topics) |

## Needs, wants, nice-to-haves

**Needs** (the core is not "done" without these)
- One node family (`tonic2-dz3`): the parameter-id nodes and the port-driven signal nodes merge. Prerequisite for patches as data and a clean public API.
- Click-free graph swaps (`tonic2-8nn`): oscillator phase and filter state carry over when a patch is rebuilt.
- Host correctness: latency reporting (`tonic2-7ut`), sample-accurate automation inside a block (`tonic2-bf9`), real-host test on macOS (`tonic2-24x`).
- Presets as data: the plugin saves and loads `{"params": {...}}` files (the shape `tonic2_match` and the agent already write).
- Measurement toolkit: frequency response, THD/IMD against level, compressor static curve and timing, noise floor, as library code with a CLI. Every effect gets measured, not just listened to.
- Meters and a master limiter (`tonic2-okh`): RMS/LUFS needed to judge any effect work.
- A tagged 0.1 release with a stable, documented API.

**Wants** (the reason to keep building)
- Character building blocks (see below): saturation, analog filters, dynamics, time effects, console paths.
- A flagship vintage polysynth voice and a console channel strip assembled only from those blocks.
- Effects inference with the sister project: estimate which processing a recording went through.
- Variations in parameter space: morph between presets, breed variants, "inpaint" (keep some parameters, resample the rest while staying near the original's measured character).
- Patch text format with hot reload in the plugin (needs the unified node family).
- Smaller items: hard sync and FM inputs (`tonic2-d6r`), fast `tan`/coefficient interpolation under modulation (`tonic2-34o`), unison stereo spread (`tonic2-thz`), UI shows effective values (`tonic2-wsg`).

**Nice to have** (only when they serve the wants)
- LLM text-to-patch agent (`tonic2-j00`, `tonic2-5ha`): frozen as is, see below.
- Neural inference node (`tonic2-res`), DDSP-style harmonic voice (`tonic2-mav`).
- Genre/style recognition, CLAP-style text-audio embeddings.
- Go/Rust kernel ports checked against the reference renders; WASM build; small hardware target (Raspberry Pi first).
- Performance work: skip idle voices (`tonic2-o0b`), in-place/SIMD buffers (`tonic2-6z0`).
- `tonic2_play` timestamps and window (`tonic2-nx8`), optional ASIO (`tonic2-wdp`), GUI-host UI test (`tonic2-12e`, `tonic2-cwa`).

## The LLM pathway: verdict

**What it was for:** turning a sentence into a patch. Technically it proved the core's best property:
one explicit parameter description (`ParamSpec`/`Layout`) is enough for an outside program to program
the synth, measure the result and iterate.

**What it costs:** a capable model. 1.7-4B local models follow the format but reason badly (9-11/18
direction checks). A 9B model (`ornith:9b`) or Claude reaches 12/18, and 15-16/18 with the listening
critic, at 1-2 minutes per patch. The checks are crude, the critic is coarse, and every new demo or
parameter needs prompt and check work.

**Practical value ongoing:** low for this project's direction. A musician programming a vintage synth
wants good presets, macros and fast variation, all of which the core can do deterministically. Text
prompts add a dependency (a GPU box or a subscription) for convenience, not for sound.

**Decision proposed:** keep it working and tested, stop extending it. Keep the parts that serve the
engine: audio features, sound matching, CMA-ES, the measurement-style benchmark, and the idea of an
audio-capable critic for automated listening tests.

## Small models worth embedding (offline tools, not the audio path)

| Job | Model class | Size and status | Where it helps |
|-|-|-|-|
| Audio → MIDI | Basic Pitch (ONNX) | ~MB, already in `vitalgen` | style synthesis from reference tracks; drive renders with real phrases |
| Stem separation | Demucs | large, GPU; already in `vitalgen` | isolate the part to analyse |
| Sound → parameters | our own CMA-ES matcher; later a small regressor trained on our renders | no external model | presets from audio, effects inference |
| Variations / inpainting | parameter-space sampling around a preset, constrained by measured features | no ML needed | the cheap, deterministic route to "unique possibilities" |
| Effect chain estimation | small classifier/regressor trained on dry audio rendered through our own blocks | to build | which saturation, EQ shape, compression style |
| Genre / style tags | compact audio taggers or text-audio embeddings | 10-300 MB | sorting references; low priority |
| Latent audio variation | RAVE / DDSP | heavy, licence checks | nice to have only |

The rule that keeps this manageable: **we generate our own training data.** Every block we build can
render thousands of labelled examples, so a model that recognises "tape-like saturation at drive 0.6"
is trained on our renders and validated against known settings, as `tonic2_match` already is.

## Effects inference with the sister project

`vitalgen` already splits stems, transcribes MIDI and fits timbre. The extension: after the synth
timbre is fitted, compare the stem with a clean render of the fitted patch and attribute the difference
to processing, measured in this order (most reliable first):

1. Spectral balance (long-term EQ curve) and stereo width.
2. Dynamics: crest factor, envelope statistics, gain-reduction-like behaviour → compressor style and timing.
3. Nonlinearity: harmonic structure on sustained notes, odd/even balance, level dependence → saturation type.
4. Space and time: decay (RT60), early reflections, delay taps (autocorrelation), modulation (chorus/flanger wobble).

Each estimate maps to blocks in this library, so the output is a processing chain that can be rendered,
compared and refined with the same matcher. "This sounds like a Neve channel" becomes "transformer-style
low-order saturation, gentle high-shelf lift, slow program-dependent compression", which we can build.

## Character building blocks (the library to grow)

Organised as `include/tonic/character/` (name to be settled), every block with: the maths and source
in a header comment, measurement tests (response, THD vs level, timing), a golden render, and the
allocation-free kernel rules. Useful outside this project, so kept free of plugin code.

| Group | Blocks | Techniques |
|-|-|-|
| Nonlinear stages | soft/hard clip, asymmetric diode, triode, transformer (level- and frequency-dependent), tape (hysteresis, head bump, wow and flutter) | static waveshapers with antiderivative antialiasing (ADAA) plus the existing oversampler; hysteresis models |
| Filters | diode ladder, OTA/Sallen-Key (MS-20 style), nonlinear SVF, passive shelving/bell EQ with interacting bands (Pultec-style), Baxandall tone stack | zero-delay-feedback / TPT design (Zavalishin), wave digital filters for passive networks |
| Dynamics | VCA (feed-forward/feedback), opto (program-dependent release), FET (fast, colouring), vari-mu (level-dependent ratio), transient shaper | detector models, side-chain filters, measured static curves |
| Time and space | BBD chorus and delay (port from `mausynth-rebuild`), tape delay, spring reverb (dispersive allpass chains), plate/room (existing FDN) | clocked-delay models, dispersion filters |
| Console paths | input transformer + gain stage + EQ + bus summing with crosstalk and noise | chains of the blocks above |

References to lean on: Zavalishin, *The Art of VA Filter Design* (free); Välimäki/Smith papers on
virtual analog; chowdsp_wdf (BSD-3) for wave digital filters; Airwindows (MIT) for compact character
processing. Emulate circuits and behaviour, describe products only generically, and keep trademarks out
of block names.

## Milestones

Each milestone ends with CI green, tests and measurements for everything new, docs updated, and a tag.

| Milestone | Content | Exit criteria |
|-|-|-|
| **M8 Core 0.1** (done, v0.1.0) | one node family; state carried across swaps; latency reporting; presets as data; loudness meter and brickwall limiter; macOS host test. In-block automation deferred past v0.1 | tagged v0.1.0, API overview (docs/api.md), CHANGELOG |
| **M9 Measurement bench** (done) | response and phase, THD/THD+N vs level, odd/even, SMPTE IMD, latency, static curves, attack/release, RT60, noise, aliasing; `tonic2_measure`; report in docs/measurements.md | every effect has measurement tests (`measure_effects_tests`); two calibration offsets found and tracked under M11 |
| **M10 Character I: nonlinear stages and filters** (done) | ADAA waveshapers (tanh, hard clip, diode, triode), transformer core saturation, tape stage, diode ladder, OTA Sallen-Key, passive program EQ (`dsp/saturation.hpp`, `dsp/analog_filters.hpp`) | `character_tests`: linear responses equal their analog prototypes on the bilinear map (< 0.02 dB), harmonic ratios match the curves' Taylor terms, ADAA cost and benefit measured; four reference renders. Graph/DSL nodes for the blocks follow in M12 |
| **M11 Character II: dynamics and time** (done) | VCA (RMS), opto (feedback, program-dependent release), FET (fast, coloured), vari-mu compressors; clocked BBD line, BBD chorus and echo; tape delay with wow/flutter; dispersive spring reverb (`dsp/vintage_dynamics.hpp`, `dsp/vintage_time.hpp`); compressor release and reverb RT60 calibration resolved | `vintage_tests`: static laws, ballistics, BBD delay/response/clock images, wow FM, spring dispersion and 1 kHz RT60 against their formulas; BBD chorus A/B vs `mausynth-rebuild` (delay sweep within 0.08 ms); four reference renders. Tape hysteresis moved to M12 |
| **M12 Vintage voice and channel strip** (done) | graph nodes and DSL calls for every character block (`graph/character_nodes.hpp`, `dsl/character.hpp`); **Tonic Vintage** plugin (Sallen-Key + triode voices, BBD chorus, spring, console strip: transformer, passive EQ, opto, tape); ten presets in `presets/vintage/` | `character_nodes_tests` (wiring = kernels, latency, swap carry); `preset_bank_tests` plays every preset; CLAP host test and songengine VST3 host render pass; CPU budget in docs/cpu.md (`tonic2_cpu`). Tape hysteresis left as a backlog item |
| **M13 Effects inference** (done) | `analysis/fxinfer.hpp`, `tonic2_fxinfer`: chain template over our blocks, impulse-response deconvolution (echo taps), lag screening, greedy CMA-ES structure search with control refits and pruning; synthetic dataset (dry phrases x random chains); `readWav` for real stems | held-out (docs/fxinfer.md, 16 chains): saturation type 13/16, compressor 14/16, echo presence 15/16, space 16/16, EQ 1.9 dB, echo time 2 ms; `fxinfer_tests`. vitalgen hand-off (`tonic2-47j.1`) needs a change in that repo |
| **M14 Variations** (done) | `engine/variations.hpp` (mutate, morph, breed, inpaint draw; knob coordinates, deterministic), `analysis/variations.hpp` (feature bounds, vary with step shrinking, inpaint with bisection repair, hull checks for morph and breed), `tonic2_vary`, VARY / UNDO in the plugin UI | `variations_tests`: variants re-measured inside every bound, extreme variant rejected (ratio 6.4), locks bit-exact; listening notes from lfm3-omni in docs/variations.md (character and envelope agree; its tone labels are unreliable) |

Back burner (kept working, not extended): text-to-patch agent and benchmark, neural node, DDSP voice,
ports, WASM, hardware target, genre recognition.
