# Preset variations: measured bounds and listening notes

Generated with `tonic2_vary` (tonic/analysis/variations.hpp) on the vintage synth's presets, rendering the
demo's chord progression for 3 s. A variant is kept only if every measured feature stays within its bound
of the source:

| Feature | Bound |
|-|-|
| Level (RMS) | ±3 dB |
| Brightness (centroid) | ±0.5 octave |
| Flatness | ±0.1 |
| Band energy shares (4 bands) | ±0.12 each |
| Attack | ±1 octave |
| Sustain ratio | ±0.2 |
| Tail level | ±12 dB |

The "bounds ratio" column is the largest deviation over its bound (≤ 1 is inside). "max param move" is the
largest change of any setting, as a fraction of its knob's travel.

## Vary: Velvet Pad (seed 3)

Demo `vintage`, 3.0 s render, seed 3. Source: -21.6 dB, 324 Hz, flat 0.00, att 10 ms, sus 0.39.

| # | how | max param move | bounds ratio | worst feature | features |
|-|-|-|-|-|-|
| 1 | vary 0.120 | 0.256 | 0.20 | level | -21.0 dB, 345 Hz, flat 0.00, att 10 ms, sus 0.39 |
| 2 | vary 0.120 | 0.188 | 0.33 | brightness | -22.0 dB, 290 Hz, flat 0.00, att 10 ms, sus 0.42 |
| 3 | vary 0.120 | 0.139 | 0.43 | brightness | -21.0 dB, 376 Hz, flat 0.00, att 10 ms, sus 0.44 |
| 4 | vary 0.120 | 0.218 | 1.00 | attack | -19.6 dB, 294 Hz, flat 0.00, att 20 ms, sus 0.35 |

4 of 4 within bounds.

## Inpaint: Brass Stab, cutoff and resonance locked (seed 5)

Every unlocked setting is redrawn anywhere in its range. A draw that sounds too different is pulled back
toward the source to the farthest point inside the bounds; the "of the draw" figure is how far along that
line it got.

Demo `vintage`, 3.0 s render, seed 5. Source: -23.5 dB, 256 Hz, flat 0.00, att 0 ms, sus 0.40.

| # | how | max param move | bounds ratio | worst feature | features |
|-|-|-|-|-|-|
| 1 | inpaint 0.98 of the draw | 0.561 | 0.96 | low-mid band | -21.4 dB, 265 Hz, flat 0.00, att 0 ms, sus 0.43 |
| 2 | inpaint | 0.677 | 0.88 | low band | -24.4 dB, 268 Hz, flat 0.00, att 0 ms, sus 0.37 |
| 3 | inpaint 0.15 of the draw | 0.103 | 0.97 | low band | -23.1 dB, 228 Hz, flat 0.00, att 0 ms, sus 0.41 |

3 of 3 within bounds.

## Listening notes

Each render was played to lfm3-omni, the local audio model the patch agent uses as a critic, using
`tools/listening_notes.py`. It describes tone, character and envelope; it does not decide what is within
bounds.

| render | tone | character | envelope | what the model hears |
|-|-|-|-|-|
| Velvet Pad source | bright | soft | sustained | sustained |
| Velvet Pad vary 1 | dark | soft | sustained | sustained |
| Velvet Pad vary 2 | dark | soft | sustained | sustained |
| Velvet Pad vary 3 | bright | soft | sustained | sustained |
| Velvet Pad vary 4 | bright | soft | sustained | sustained |

| render | tone | character | envelope | what the model hears |
|-|-|-|-|-|
| Brass Stab source | dark | soft | sustained | sustained |
| Brass Stab inpaint 1 | bright | soft | sustained | sustained |
| Brass Stab inpaint 2 | dark | soft | sustained | sustained |
| Brass Stab inpaint 3 | dark | soft | sustained | sustained |

What this shows:

- **Character and envelope agree with the measurements.** Every variant is described like its source:
  soft and sustained.
- **Tone labels are not reliable at this resolution.** They flip between "dark" and "bright" in ways the
  measurements don't support. Velvet Pad variant 1 is measurably brighter than its source (centroid 345 vs
  324 Hz) yet is labelled "dark".
- **The model's free-text sentence was uninformative** (it repeated "sustained").

Treat these notes as a coarse second opinion from a 2B audio model. The measured features are what keep
variants within bounds.
