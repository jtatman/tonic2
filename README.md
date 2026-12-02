# tonic2

A realtime-safe C++20 synthesis library: the successor core to [Tonic](https://github.com/jtatman/Tonic).
Released into the public domain under the [Unlicense](LICENSE).

```cpp
dsl::Patch p;
auto cutoff = p.param("cutoff", 80, 12000, 500);
auto env    = p.adsr(0.005, 0.25, 0.4, 0.3);
auto osc    = p.saw(p.pitch()) + p.square(p.pitch() * 0.5f, 0.3f) * 0.6f;
p.output(osc * env * 0.35f >> dsl::ladder(cutoff + env * 2500.f, 0.3f) >> dsl::pan(0.f));
auto c = p.compile(48000, 512);   // c.graph, c.layout, c.error
```

**Status: v0.2.0.** DSP kernels, graph and engine (lock-free, click-free graph swaps), parameters and macros,
patching syntax, voices, mixer with loudness metering and a brickwall master limiter, presets, a DPF plugin
adapter (VST3 / CLAP / LV2) and a standalone player; since 0.2.0 also a measurement bench, character blocks
(saturation, analog filters, vintage dynamics and time effects), the Tonic Vintage instrument and Tonic Strip
effect, effects inference and measured preset variations. See the [API overview](docs/api.md), the
[changelog](CHANGELOG.md) and the [design document](https://github.com/jtatman/Tonic/blob/phase1-design/docs/phase1-core-design.md).

For where machine learning could plug in (sound matching, text-to-patch, neural nodes), see the
[AI synthesis survey](docs/ai-synthesis-survey.md).
Where the project goes next, with needs, wants and milestones: [roadmap](docs/roadmap.md).

## DSP kernels (`include/tonic/dsp/`, header-only)

| Header | Contents |
|---|---|
| `oscillator.hpp` | Band-limited sine, saw, square/PWM (minBLEP by default, PolyBLEP optional), triangle (PolyBLAMP) |
| `minblep.hpp` | Minimum-phase band-limited step table, generated at runtime (Blackman sinc at 0.9 Nyquist, real cepstrum) |
| `filters.hpp` | ZDF state-variable filter (LP/BP/HP/notch), ZDF 4-pole ladder with saturation (optional 2x/4x oversampling) |
| `oversampling.hpp` | 2x/4x linear-phase halfband FIR oversampler (63-tap Kaiser, ~80 dB stopband, flat to ~20 kHz) |
| `envelope.hpp` | Analog-style exponential ADSR with exact segment times |
| `smoother.hpp` | One-pole and linear parameter smoothers |
| `noise.hpp` | Deterministic xorshift white noise, pink noise (Kellet) |
| `sequencing.hpp` | Metro (tempo clock), step sequencer, sample & hold, LFNoise (stepped or ramped) |
| `delay.hpp` | Fractional delay line (cubic), stereo feedback delay with ping-pong, bitcrusher |
| `reverb.hpp` | 8-line FDN reverb (Hadamard feedback, RT60 decay, damping, size) |
| `dynamics.hpp` | Compressor / limiter (smooth decoupled peak detector, soft knee, attack/release, sidechain) |
| `saturation.hpp` | ADAA waveshapers (tanh, hard clip, diode, triode), `Saturator` stage (1x/2x/4x), transformer core saturation, tape stage (M10) |
| `analog_filters.hpp` | ZDF network solver; diode ladder, OTA Sallen-Key, passive program EQ (M10) |
| `vintage_dynamics.hpp` | VCA (RMS), opto (feedback, program-dependent release), FET, vari-mu compressors (M11) |
| `vintage_time.hpp` | Clocked BBD line, BBD chorus and echo, tape delay with wow/flutter, dispersive spring reverb (M11) |
| `limiter.hpp` | Lookahead brickwall limiter (output never exceeds the ceiling; reports its latency) |
| `loudness.hpp` | BS.1770 / EBU R128 loudness: K-weighting, momentary, short-term, gated integrated LUFS, RMS, peak |
| `math.hpp` | Helpers (Pade tanh, dB, MIDI to Hz, TPT gain) |

Kernel rules: plain structs, no virtual functions, no allocation after `prepare()`, no global state,
no exceptions. They are meant to be ported line-for-line to Rust and Go.

Each character block (M10/M11) states its maths in its header, and `character_tests` / `vintage_tests`
check it: linear responses against their analog prototypes, harmonic ratios against the curves' Taylor
terms, static laws and ballistics against their formulas. All of them are patchable through
`include/tonic/dsl/character.hpp`: `signal >> dsl::sallenKey(cutoff, res) >> dsl::saturate(SaturationCurve::Triode, drive)
>> dsl::bbdChorus(0.6f) >> dsl::spring(2.f, 0.2f) >> dsl::optoComp(-20.f, 2.f) >> dsl::tape(2.f)`.

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Tests check measured behavior (oscillator frequency, aliasing, filter response, envelope timing,
smoother response, block-size independence, stability) and compare against golden renders in
`tests/golden/`. To accept an intentional change: `build/tonic2_golden --update tests/golden`.

## Graph and engine (`include/tonic/graph/`, `include/tonic/engine/`)

```cpp
using namespace tonic;
graph::GraphBuilder b;
auto k   = [&](float v) { return b.add<graph::ConstantNode>(v); };  // settings are signals on input ports
auto osc = b.add<graph::OscillatorNode>(dsp::Waveform::Saw);        // in: 0 = frequency (Hz), 1 = pulse width
auto lad = b.add<graph::LadderNode>(1, 1.5);                        // 1 channel, drive 1.5; in: signal, cutoff, resonance
auto pan = b.add<graph::PanNode>(0.3f);
b.connect(k(110.f), 0, osc, 0);  b.connect(k(0.5f), 0, osc, 1);
b.connect(osc, 0, lad, 0);       b.connect(k(1200.f), 0, lad, 1);  b.connect(k(0.5f), 0, lad, 2);
b.connect(lad, 0, pan, 0);
b.setOutput(pan);
auto result = b.compile(48000.0, 512);     // control thread; result.error explains failures

engine::Engine e;
e.prepare(48000.0, 512);
e.setGraph(std::move(result.graph));       // control thread, any time (lock-free swap)
e.process(inputs, numIn, outputs, numOut, numFrames);   // audio thread, any block size
e.collectGarbage();                         // control thread, frees replaced graphs
```

- Compilation validates ports and channel counts, removes nodes that don't reach the output,
  rejects cycles, sums multiple connections into one input, broadcasts mono to N channels, and
  reuses buffers (a 50-node chain uses 2 buffers).
- `process()` never allocates, frees, locks or throws. Tests check this with an allocation counter
  while graphs are hot-swapped from another thread; CI also runs ThreadSanitizer and ASan/UBSan.

## Parameters, macros and events (M3)

```cpp
engine::Layout layout;
int cutoff = layout.add({"cutoff", 80.f, 12000.f, 600.f, 0.03f});   // name, min, max, default, smoothing (s)
int bright = layout.add({"brightness", 0.f, 1.f, 0.f, 0.05f});
layout.macros.push_back({bright, {{cutoff, 0.f, 4000.f, 2.f}}});      // macro adds 0..4000 Hz, curve 2
engine.prepare(48000.0, 512, layout);

// In a graph, parameters and note signals are ordinary signals: ParamSignalNode(cutoff, 600) -> LadderNode input 1
engine::Event ev[] = {engine::Event::noteOn(0, 57), engine::Event::param(240, bright, 0.8f)};
engine.process(in, numIn, out, numOut, numFrames, ev, 2);   // events land on their exact frame
engine.setParam(cutoff, 2000.f);                              // UI thread, smoothed, lock-free
```

- Parameters live in the engine, so values survive graph swaps. Changes from events, the UI, and
  macros are smoothed per parameter and delivered to nodes as per-sample buffers.
- Graph swaps also carry running state: the new graph's nodes take over the phase, filter and delay
  memory, envelope stages and held voices of the nodes built at the same position in the old graph (same
  type and channel layout), copying state but never settings. Rebuilding a patch with changed values is
  therefore click-free, and held notes and reverb tails continue. `Engine::setCarryState(false)` turns it off.
- Notes drive gate, trigger, pitch and velocity buffers (mono, last-note priority; polyphony is M5).
- `render::renderOffline()` drives an engine with an event list; `render::writeWavFloat()` writes it.
  `build/tonic2_render out.wav` renders a demo phrase (oscillators, ladder, envelope, macro sweep).

## Patching syntax (M4, `include/tonic/dsl/patch.hpp`)

- `Patch` sources: `param`, `macro`, `pitch/gate/trigger/velocity`, `constant`, `sine/saw/square/triangle`,
  `noise`, `adsr`, `mtof`, `dbToGain`, `tanh`, `mix`.
- Arithmetic (`+ - * /`) works between signals and floats; mono signals broadcast to multichannel.
- Effects apply with `>>`: `ladder(cutoff, resonance, drive)`, `lowpass/highpass/bandpass/notch(cutoff, q)`,
  `pan(position)`, `delay(seconds, feedback, mix)`. Every setting accepts a float or a signal, so
  anything can be modulated at audio rate.
- Envelope times and sustain accept numbers or signals: `p.adsr(attackParam, 0.1, sustainMacro, 0.3)`; changing
  sustain while a note is held glides instead of clicking.
- Utilities: `x >> dsl::smooth(seconds)` (Tonic 1 `.smoothed()`), `p.snapToScale(midi, {0,2,3,5,7,10}, root)`,
  `p.select(index, {a, b, c})` (Tonic 1 ControlSwitcher).
- Ported Tonic 1 units: `pinkNoise`, `lfNoise(rate)`, `metro(bpm, division)`, `stepper(trigger, {values})`,
  `sampleHold(trigger, min, max)`; effects `modDelay(time, feedback, mix, pingPong)`, `crush(bits, rate)`,
  `reverb(size, decay, damping, mix)`, `compressor(...)`, `limiter(ceiling)`, `ducker(sidechain)`.
- Mistakes (channel mismatch, signals from another patch, missing output) are reported by `compile()`.
- `>>` binds looser than `+` and `*`: `a + b >> fx` filters the sum; prefer `(a + b) >> fx`.

`examples/demo_synths.hpp` has a mono synth and ports of Tonic 1's SineSum, FMDrone and FilteredNoise
demos (differences from the originals are commented). Render one with `build/tonic2_render fmdrone out.wav`.

## Voices (M5)

```cpp
auto cutoff = p.param("cutoff", 100, 8000, 900);
auto synth = p.voices({8, dsl::VoiceMode::Poly, 2, 9.f}, [&](dsl::Patch& v) {   // 8 voices, 2-voice unison, +/-9 cents
  auto env = v.adsr(0.01, 0.4, 0.5, 0.6);
  v.output(v.saw(v.pitch()) * env * v.velocity() >> dsl::lowpass(v.use(cutoff) + env * 2500.f));
});
p.output(synth >> dsl::pan(0.f) >> dsl::delay(0.33, 0.35f, 0.25f));   // shared effects after the voices
```

- Modes: `Poly`, `Mono` (last-note priority, retrigger), `Legato` (no retrigger while notes overlap);
  `unison` voices per note with symmetric detune.
- Stealing takes the oldest released voice, then the oldest held one. Released voices are freed once
  silent (below -100 dBFS for a block) and cost nothing while free.
- Per-voice signals: `pitch`, `gate`, `trigger`, `velocity`, and per-note expressions `pressure`,
  `timbre` and pitch bend (`Event::expression`, as in CLAP note expressions / MPE).
- Glide and pitch wheel: `VoiceConfig::glideSeconds` (one-pole portamento on the note pitch; voices starting
  from silence jump) and `bendRange` (pitch wheel, `Event::pitchWheel`, -1..1). Bends apply instantly on top
  of the glide. The plugin adapter forwards MIDI pitch-wheel messages.
- Routing: `VoiceConfig::channel` (MIDI channel 0..15, -1 = any) and `lowKey`/`highKey` let several voice
  nodes in one patch play different parts or a keyboard split; events without a channel reach every node.
  The DPF adapter keeps the MIDI channel of incoming notes.
- Outer parameters are read inside a voice with `v.use(param)`; declaring parameters inside a voice is
  an error. The build function runs once per voice immediately, so it may capture locals by reference.
- Benchmark (`voice_tests`): a 16-voice saw+square+ladder synth runs at ~55x realtime on one core
  (WSL, recent x86) and ~37x on a 2019-era Intel Mac.

## Mixer and FX matrix (M6, `include/tonic/dsl/mixer.hpp`)

```cpp
dsl::Mixer mix(p);
auto echo = mix.fxReturn([](dsl::Signal in) { return in >> dsl::delay(0.375, 0.45f, 1.f); });
auto keys = mix.group({.gainDb = -1.f});
auto pad  = mix.strip(padSig,  {.gainDb = -3.f, .pan = -0.25f}, &keys);
auto lead = mix.strip(leadSig, {.gainDb = leadGain, .solo = leadSolo});
mix.send(pad, echo, space * 0.6f);              // post-fader; pass true for pre-fader
p.output(mix.master({.gainDb = -1.f}));
float peak = lead.meter->readAndReset();         // any thread
```

- Strips: gain (dB), pan with constant-power (-3 dB), linear (-6 dB) or compromise (-4.5 dB) law
  (stereo inputs use balance), mute with a 5 ms fade, solo, peak meter, pre/post-fader sends.
- Groups sum strips and are soloable; FX returns are solo-safe; the master has its own strip and meter.
- `dsl::fxMatrix(in, slots, routes)`: effect slots wired by a feed-forward routing matrix
  (`{kFxIn, 0}, {0, 1}, {1, kFxOut}` = serial; several routes to one slot are summed). Any route gain can
  be a parameter, so serial/parallel morphs crossfade without clicks. Backward routes are rejected.
- Every setting is a Value, so parameters, macros and modulation all work.

**Latency.** `CompiledGraph::latency()` is the slowest path's total delay in frames (limiter lookahead,
oversampled ladders, voices report their inner graph's), and `Engine::latency()` returns it for the current
graph; the plugin reports it to the host on activate (`DISTRHO_PLUGIN_WANT_LATENCY`). `latencyMismatch()`
flags signals summed into one input whose paths differ in latency (e.g. dry plus oversampled); automatic
delay compensation of such parallel paths is not implemented.

**Loudness and limiting.** `mix.master()` ends in a BS.1770 / EBU R128 loudness meter: `mix.masterLoudness()`
gives momentary (400 ms), short-term (3 s) and gated integrated LUFS, plus 300 ms RMS and peak, readable from any
thread (`dsp::LoudnessMeter`, verified on the EBU Tech 3341 reference signals at 44.1 and 48 kHz). An optional
lookahead brickwall limiter sits before it: `mix.master({}, {.on = true, .ceilingDb = -1.f})`, or
`signal >> dsl::brickwall(-1.f)` anywhere. Its output never exceeds the ceiling (sample peaks), and it reports
`lookahead - 1` frames of latency. `dsl::loudness(readout)` taps loudness on any signal.

## Plugins (M7, `adapters/dpf/`)

Any patch becomes a VST3 / CLAP / LV2 plugin through [DPF](https://github.com/DISTRHO/DPF) (ISC license,
no Steinberg SDK needed). Two synth plugins are built:

- **Tonic Poly** (`tonic2_poly`): the poly demo.
- **Tonic Vintage** (`tonic2_vintage`, M12): an 8-voice polysynth built only from the character blocks.
  Per voice, two detuned saws and a sub feed an OTA Sallen-Key filter and triode drive. The stereo path
  is BBD chorus, then spring reverb, then a console strip (transformer, passive EQ, opto compressor, tape).
  Ten presets are in `presets/vintage/`, loadable with the UI's LOAD button; `preset_bank_tests` plays
  every one. CPU cost is about 4 % of a core for the shared chain plus about 1 % per voice
  ([docs/cpu.md](docs/cpu.md), from `tonic2_cpu`). Screenshot: [docs/ui/vintage_main.png](docs/ui/vintage_main.png).
- **Tonic Strip** (`tonic2_strip`): an insert effect, the console channel strip. Signal path: input trim,
  transformer, passive EQ ("low boost", "air"), then compressor, mix, tape, output trim.
  - "character" picks the compressor and crossfades between neighbours: 0 opto, 1 FET, 2 VCA, 3 vari-mu.
  - "mix" blends the uncompressed signal back in (parallel compression).
  - Latency is 31 frames (the tape stage runs at 2x) and is reported to the host.
  - Screenshot: [docs/ui/strip_main.png](docs/ui/strip_main.png).

Effects read the host's audio with `Patch::audioIn(channels)`; consecutive calls take consecutive host
channels, and it is an error inside voices.

Building:

```bash
git submodule update --init third_party/DPF
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DTONIC2_BUILD_DPF=ON
cmake --build build -j          # build/bin/tonic2_poly.{vst3,clap,lv2}
ctest --test-dir build          # includes a minimal CLAP host that loads the plugin and renders a chord
```

On Windows with Visual Studio 2022:

```powershell
powershell -ExecutionPolicy Bypass -File tools/build_windows.ps1   # build-win/bin/tonic2_poly.vst3 etc. + ctest
powershell -ExecutionPolicy Bypass -File tools/host_render.ps1     # render a song through the VST3 in a real host
```

`host_render.ps1` drives the songengine Go VST3 host offline (`-plugin role=path.vst3` on every role,
including kick, hats and fx), checks from songengine's routing diagram that every part is played by the
plugin under test, then checks the output level. It accepts `-Plugin` for any other VST3.

- `TonicDpfPlugin` (generic): engine parameters become host parameters; MIDI notes become
  sample-accurate engine events; the patch is compiled in `activate()` at the host sample rate.
- New plugin = a `DistrhoPluginInfo.h` + a one-line `createPlugin()` passing a patch build function.
- No custom UI yet (hosts show generic controls). CI builds all three formats on Linux, Windows and
  macOS, runs the CLAP host test, and uploads the plugins as artifacts.

## MIDI CC, MIDI learn and automation timing

```cpp
p.midiCc(74, brightness);        // patch-level binding: CC 0..127 sweeps the parameter's range
engine.mapCc(1, cutoff.id);      // control thread, any time
engine.learnCc(macro.id);        // MIDI learn: the next CC that arrives is bound to `macro`
```

- One parameter per CC; bind a macro to move several parameters from one knob.
- CC events are sample-accurate (engine events with frame offsets; the plugin adapter forwards them).
- Host automation through DPF is block-accurate: DPF applies parameter changes at the start of the
  host block, and the engine smooths them. `tonic2_probe` (a test plugin whose output equals its parameter)
  checks both behaviours in the CLAP host test.

## Plugin UI (`adapters/dpf/TonicDpfUI.hpp`, `include/tonic/ui/surface.hpp`)

A minimal control surface instead of a panel full of knobs:

| Main | Detail |
|---|---|
| ![main](docs/ui/ui_main.png) | ![detail](docs/ui/ui_detail.png) |

**MIDI learn:** click LEARN, click a control, move a knob on your controller; right-click a control in learn mode to
clear its CC. Bindings are saved with the project (plugin state `ccmap`, verified through a CLAP state round trip
in the host test). When the UI runs in the plugin's process it shows learned bindings live.

![learn](docs/ui/ui_learn.png)

- **Main:** up to 8 knobs, matching an 8-knob MIDI controller. Parameters marked `UiPlace::Main` come first,
  then macros (marked with a dot), then CC-bound parameters (with a `CC nn` tag). Empty slots stay visible.
- **Detail:** every visible parameter as a slider.
- Drag knobs vertically (Shift = fine), scroll to nudge, double-click or right-click to reset.
- Parameters carry a unit, log scaling and UI placement (`engine::ParamSpec::unit/log/ui`); the
  selection and formatting logic lives in `tonic/ui/surface.hpp`, independent of any GUI toolkit.
- The UI is generic: a plugin's `createUI()` passes the same patch build function as its DSP side.
- Build without the UI (headless Linux) with `-DTONIC2_DPF_UI=OFF`. Screenshots on Windows:
  `build-win/.../tonic2_uishot.exe build-win/bin/tonic2_poly-vst2.dll out.bmp` (`TONIC2_UI_PAGE=detail` for
  the detail page).

## Presets (`include/tonic/engine/preset.hpp`)

A preset is parameter values by name, as JSON: `{"name": "Warm pad", "params": {"cutoff": 900, "level": -6}}`.
The same shape `tonic2_match --json` and the patch agent write, so their results load directly; other keys
are ignored. Values are clamped to each parameter's range, parameters a preset leaves out keep their
defaults, and names the patch does not have are reported rather than fatal.

- Plugin: **SAVE** / **LOAD** in the header. Loading applies each value as an ordinary parameter edit, so
  the host records it (and can undo it) like any knob move.
- `tonic2_render <demo> out.wav --preset pad.json [--set cutoff=1200]` (`--set` overrides the preset).
- `tonic2_play --demo poly --preset pad.json`.

## Standalone player (`adapters/standalone/play.cpp`)

Play any demo patch on an audio device with live MIDI input, no plugin host needed:

```powershell
build-win\adapters\standalone\Release\tonic2_play.exe --list              # audio outputs and MIDI inputs
build-win\adapters\standalone\Release\tonic2_play.exe --demo poly --midi 0
build-win\adapters\standalone\Release\tonic2_play.exe --demo mono --audio 0 --midi all
build-win\adapters\standalone\Release\tonic2_play.exe --null --notes --seconds 1   # silent self-test
```

- Audio through [miniaudio](https://github.com/mackron/miniaudio) (public domain / MIT-0): WASAPI, CoreAudio,
  ALSA/PulseAudio, JACK. MIDI through RtMidi (bundled with DPF): WinMM, CoreMIDI, ALSA. Notes, CC (with the
  patch's CC bindings), pitch wheel and channels are passed to the engine via a lock-free queue.
- Build with `-DTONIC2_BUILD_STANDALONE=ON` (on by default in `tools/build_windows.ps1`).
- Verified end to end on Windows: songengine sent a song's MIDI into a loopMIDI port and `tonic2_play` rendered it.
- On macOS and Linux the DPF `jack` target also builds `tonic2_poly` as a standalone app with the plugin UI
  (JACK or native audio). On Windows/MSVC DPF's native fallback is unavailable, so use `tonic2_play` there.
- ASIO is not enabled: Steinberg's ASIO SDK is GPLv3 or proprietary, which would change the license of the binary.

## Measurement bench (`include/tonic/analysis/measure.hpp`, `tools/measure.cpp`)

Standard audio measurements for any processor, so every effect is checked by numbers rather than by ear:
frequency and phase response, harmonics / THD / THD+N against level (with the odd/even balance that
characterises a saturation stage), SMPTE intermodulation, latency, compressor static curves, attack and
release times, RT60, noise floor and aliasing. `measure_tests` validates each measurement on systems with
known answers (an exact one-pole response to within 1e-7 dB, a computable 2nd harmonic, a known decay).
`analysis/devices.hpp` lists the library's kernels as bench devices, and `measure_effects_tests` checks each
against what its settings promise (for example SVF band-pass gain Q at the centre, compressor slope 1/4 above
threshold, brickwall ceiling and latency, bitcrusher SNR near 6.02 N + 1.76 dB).

```bash
tonic2_measure --list
tonic2_measure compressor reverb          # Markdown report for some devices
tonic2_measure > docs/measurements.md     # the published report: docs/measurements.md
```

Findings so far: compressor release takes about twice its set time to recover 63 % of the gain change
(attack matches exactly) and the reverb's broadband RT60 reads about 11 % short of its decay setting; both
are tracked for the dynamics and time-effects milestone.

## Variations (M14, `include/tonic/engine/variations.hpp`, `include/tonic/analysis/variations.hpp`)

New presets near an existing one, kept close to its sound by measurement. All operations work in each
setting's knob coordinate (log for log parameters) and are deterministic per seed. Gain-like settings
(level, input, output) are locked by default.

- **vary:** random steps (10–25 % of knob travel). A variant is kept only if its rendered sound stays
  within bounds of the source: level ±3 dB, brightness ±0.5 octave, band balance, attack, sustain, tail.
- **inpaint:** keep chosen settings (`--lock cutoff,resonance`) and redraw the rest anywhere in range.
  A draw that sounds too different is pulled back toward the source to the farthest point inside the bounds.
- **breed, morph:** a mix of two presets, or points between them, checked against both parents' range.

```bash
build/tonic2_vary --demo vintage --preset presets/vintage/velvet_pad.json --count 8 --out variants --wav
build/tonic2_vary --demo vintage --preset a.json --mode inpaint --lock cutoff,resonance
build/tonic2_vary --demo vintage --preset a.json --with b.json --mode morph --count 5
python tools/listening_notes.py variants      # descriptions from the local audio model (lfm3-omni)
```

In the plugins, **VARY** applies a quick 10 % variation (Shift: 25 %) as ordinary parameter edits, and
**UNDO** steps back, up to 32 levels. The plugin can't render to check the sound, so bounded variants come
from `tonic2_vary` and are loaded with LOAD. Results and listening notes: [docs/variations.md](docs/variations.md).

## Effects inference (M13, `include/tonic/analysis/fxinfer.hpp`, `tools/fxinfer.cpp`)

Given a dry signal and the same signal after unknown processing, `inferChain` estimates the processing as a
chain of this library's blocks with settings. The template is fixed-order: EQ, then saturation (tanh /
triode / diode / tape / transformer), compressor (VCA / opto / FET / vari-mu), echo (tape / BBD) and space
(spring / FDN reverb); each slot is empty or one block.

- **Impulse response first:** the linear part is deconvolved from the two signals,
  H = W·conj(D) / (|D|² + ε). Echo taps show as spikes in it and reverberation as a dense tail, so echo
  time and reverb decay are read off rather than searched.
- **Then analysis by synthesis:** each slot's block types are fitted with CMA-ES against the
  multi-resolution STFT distance. A block is kept only if it beats an equal-budget refit of the chain
  without it by 10 %. A final pruning pass removes blocks that are not earning their place.

```bash
build/tonic2_fxinfer dry.wav wet.wav --json chain.json   # any PCM 16/24/32 or float WAV, time-aligned
build/tonic2_fxinfer --eval 16 --first 2000             # synthetic held-out evaluation (Markdown)
```

vitalgen calls it with `--fx`: it renders the fitted Vital patch over a window of the transcribed notes and
passes that and the same window of the stem, then stores the chain and a `confidence` score (the share of
the difference explained) in its manifest. See "Effects inference with tonic2" in vitalgen's README. The
held-out results are in [docs/fxinfer.md](docs/fxinfer.md).

## Sound matching (`include/tonic/analysis/`, `tools/match.cpp`)

Finds parameter values that make a patch sound like a target recording, with no machine-learning
dependencies (step 1 of the [AI synthesis survey](docs/ai-synthesis-survey.md)).

- `spectral.hpp`: FFT and a multi-resolution STFT distance (spectral convergence plus log-magnitude L1
  at FFT sizes 256, 1024 and 4096), the loss used in DDSP and most sound-matching papers.
- `cmaes.hpp`: full-covariance CMA-ES over the unit box, with seeded, reproducible randomness and parallel evaluation.
- `match.hpp`: renders the patch offline with its note script and searches the chosen parameters
  through their normalised (log where declared) ranges. Each candidate gets a fresh engine.

```bash
tonic2_render poly target.wav    # or any float WAV written by a tonic2 tool
tonic2_match --demo poly --target target.wav --params "cutoff,resonance,env amount,level" --json best.json --out best.wav
tonic2_match --demo poly --truth "cutoff=2000,resonance=3,env amount=800,level=-9" --params "cutoff,resonance,env amount,level"
```

The last command recovers all four values (1.99 kHz, 2.85, 797 Hz, -8.9 dB) in 400 renders, about
40 s on 6 threads. `tests/match_tests.cpp` checks the FFT, the distance, CMA-ES on sphere, corner and
Rosenbrock problems, determinism, and recovery of the mono demo's cutoff and resonance.

## Text-to-patch agent (`tools/patch_agent/`)

Describe a sound in words and an LLM programs a demo patch to match (step 2 of the
[AI synthesis survey](docs/ai-synthesis-survey.md)). It runs as a loop:

1. `tonic2_render --layout <demo>` prints the demo's description and parameters (ranges, units, which
   parameters each macro drives) as JSON.
2. The model proposes a value for every parameter. A JSON schema built from the layout constrains the
   reply, and out-of-range values are clamped and reported back.
3. `tonic2_render <demo> out.wav --set "name=value,..." --features` renders the values and measures
   level, spectral centroid and rolloff, flatness, band balance, attack, sustain and tail
   (`include/tonic/analysis/features.hpp`). The model can't hear, so these numbers are its feedback.
4. The model revises or reports done, for up to `--rounds` rounds. A done flag only counts from
   round `--min-rounds` on (default 2): every small model tested declared victory on round 1, which
   left the feedback unused.

**Listening critic** (`critic.py`, `--critic lfm3-omni`): an audio-capable model hears each render
(16 kHz mono clip, loudness normalised, sent in Ollama's `images` field) and returns a constrained
verdict: a 1-5 match score, whether brightness and character suit the description, and a short note.
The verdict goes back to the proposer next to the measurements, and the agent keeps the round the
critic scored highest rather than simply the last one. lfm3-omni answered 7 of 8 blind A/B listening
tests (tone or noise, silent or not, bright or dark synth) through the native API.

The proposing model sits behind a small interface (`backends.py`: `start(system, schema)`, `ask(text) -> dict`):

| `--backend` | Runs on | Needs |
|-|-|-|
| `anthropic` | Claude Opus 5.5 via the Messages API (structured outputs, refusal fallback) | API credits; `pip install -r requirements.txt`; `ANTHROPIC_API_KEY` or `ant auth login` |
| `claude-code` | Claude via the Claude Code CLI in headless mode (`claude -p --json-schema`, no tools) | the `claude` CLI, logged in (its own login, separate from `ant`); billed to its subscription |
| `ollama` | Ollama's native `/api/chat`: schema `format`, `think` off by default (`--think`), `--num-ctx` per request | a local Ollama; nothing else |
| `openai` | any OpenAI-style `/chat/completions` server: llama.cpp, LM Studio, vLLM, Ollama's compatibility layer | a local server and model |

```bash
python tools/patch_agent/patch_agent.py "warm evolving pad" --demo poly --backend ollama --model lfm3 --critic lfm3-omni --min-rounds 3 --out pad
python tools/patch_agent/patch_agent.py "squelchy acid bass" --demo mono --backend claude-code --effort high
# -> PREFIX.json (chosen round's {"params": {...}}, its verdict and the round history), PREFIX.wav, PREFIX_rounds/
```

**Benchmarking** (`tools/patch_agent/bench.py`): `agent` runs every proposer × critic combination over
a prompt set and scores the kept render with direction checks against the defaults; `listen` gives
an audio model blind A/B questions to show whether it really hears clips. Prompts and checks are data
in `bench_prompts.json` (features or parameters compared absolutely, as a ratio or as a difference to
the defaults, combined with `any`/`all`), so new prompts need no code.

```bash
python tools/patch_agent/bench.py agent --proposer ollama:ornith:9b@http://10.209.1.214:11434 --proposer claude-code:opus \
       --critic none --critic lfm3-omni --repeats 2 --out results.json
python tools/patch_agent/bench.py listen lfm3-omni          # 7/8 right; a model that cannot hear scores about 4
python tools/patch_agent/patch_agent.py "warm pad" --backend ollama --ollama-url http://10.209.1.214:11434 \
       --model ornith:9b --critic lfm3-omni --critic-url http://localhost:11434 --min-rounds 3
```

Results so far (3 prompts × 2 runs, 3 direction checks each, `--min-rounds 3`, scored on the kept
render; small samples, so treat differences of 1-2 as noise):

| Proposer | Without critic | With `--critic lfm3-omni` | Time per run |
|-|-|-|-|
| Claude via `claude-code` (CLI 2.1.110, `opus` = claude-opus-4-6) | 12/18 | **16/18** | 60 / 78 s |
| `ornith:9b` on a remote Ollama | 12/18 | **15/18** | 36 / 61 s |
| `qwythos-9b`, `amr-reasoning` (9B) | 10/18, 9/18 | not run | ~45 s |
| `lfm3` (1.7B, local) | 9/18 | 11/18 | 84 / 148 s (model swaps on a 4 GB GPU) |

With a capable proposer the critic helps consistently, mostly by stopping overshoot (acid basses stayed
bass-heavy instead of jumping to a 6 kHz centroid). The critic itself is coarse: its descriptions
barely change between rounds and its 1-5 rating is nearly constant, so round selection rarely matters yet.

Thinking models: thinking is off by default on both local backends (`think: false` natively,
`reasoning_effort: "none"` on the OpenAI-style one). With it on, `qwen3:4b` took over 10 minutes per
reply, and `lfm3` overran a 4,096-token reply on every try. Small (1.7-4B) models follow the schema
but reason poorly about sound; the Claude backends are expected to do much better.
`test_patch_agent.py` covers every backend and the critic with fakes (scripted SDK client, fake CLI,
local HTTP servers) and runs the loop against real `tonic2_render` output, so ctest needs neither
network nor SDK.
