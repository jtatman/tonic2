# Effects inference: held-out evaluation

Generated with `tonic2_fxinfer --eval 16 --first 2000 --seconds 2.5` (seeds 2000-2015; never used while the
estimator was developed). Each row: a random chain from `randomChain(seed)` applied to the dry phrase
`dryPhrase(seed)`, then `inferChain` given only the dry and processed signals. Default options: 120 CMA-ES
evaluations per fit, keep margin 10 %.

## Summary

| Measure | Result |
|-|-|
| Saturation: right type (or correctly absent) | 13 / 16 |
| Compressor: right type (or correctly absent) | 14 / 16 |
| Echo: present / absent as rendered | 15 / 16 |
| Space (spring or reverb): present / absent as rendered | 16 / 16 |
| EQ error, mean per band | 1.94 dB |
| Echo time error, mean (when found) | 2.0 ms |
| STFT distance, dry -> estimate (median) | 4.79 -> 0.22 |

What goes wrong, and why:

- **Transformer saturation is missed twice (2002, 2007).** The transformer mostly reshapes the low end,
  and the search explains that with a bigger EQ low boost (+12 dB instead of +4). This is a real
  identifiability limit at these levels, not a search failure: the two explanations sound close on a
  2.5 s phrase.
- **One tape echo is missed (2004).** Its 150 ms repeat sits inside a 1.4 s reverb and behind a FET
  compressor. Screening found no lag that beat the margin.
- **The densest chain (2011: saturation, compressor, echo and spring all present) gets the echo right but
  swaps the other three blocks for neighbours:** tanh becomes diode, FET becomes VCA, spring becomes reverb.
- **Compressor threshold and amount trade off against each other.** The type is usually right, but the
  pair can drift (2009 amount 0.90 -> 0.31; 2010 threshold -23 -> -34 dB) while giving nearly the same
  gain reduction on this material.

## Rows

| # | true chain | estimated chain | dist (dry -> est) |
|-|-|-|-|
| 2000 | EQ low +4.5 dB, air +3.0 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +4.5 dB, air +3.0 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 0.118 -> 0.000 |
| 2001 | EQ low +2.0 dB, air +4.0 dB | sat diode drive 4.31 | comp fet thr -25.9 dB amount 0.45 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low -1.5 dB, air +4.9 dB | sat diode drive 3.07 | comp fet thr -25.2 dB amount 0.52 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 8.472 -> 0.134 |
| 2002 | EQ low +5.0 dB, air +0.0 dB | sat transformer drive 2.87 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.44 s mix 0.45 | EQ low +4.7 dB, air +0.7 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.45 s mix 0.44 | 4.042 -> 0.039 |
| 2003 | EQ low +3.5 dB, air +7.0 dB | sat tape drive 2.81 | comp none thr 0.0 dB amount 0.00 | echo bbd 394 ms fb 0.32 mix 0.47 | space spring decay 1.54 s mix 0.29 | EQ low +11.4 dB, air +1.3 dB | sat tape drive 3.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 394 ms fb 0.30 mix 0.46 | space spring decay 1.47 s mix 0.17 | 4.834 -> 0.624 |
| 2004 | EQ low +1.5 dB, air +2.0 dB | sat none drive 0.00 | comp fet thr -20.2 dB amount 0.58 | echo tape 150 ms fb 0.47 mix 0.44 | space reverb decay 1.37 s mix 0.34 | EQ low +2.4 dB, air +1.8 dB | sat none drive 0.00 | comp fet thr -26.4 dB amount 0.61 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.17 s mix 0.35 | 11.643 -> 0.779 |
| 2005 | EQ low +5.0 dB, air +1.5 dB | sat diode drive 3.04 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +5.1 dB, air +1.5 dB | sat diode drive 2.98 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 1.190 -> 0.015 |
| 2006 | EQ low +1.0 dB, air +8.0 dB | sat none drive 0.00 | comp opto thr -21.1 dB amount 0.55 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +1.4 dB, air +8.2 dB | sat none drive 0.00 | comp opto thr -21.7 dB amount 0.51 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 2.346 -> 0.030 |
| 2007 | EQ low +4.0 dB, air +2.5 dB | sat transformer drive 4.24 | comp none thr 0.0 dB amount 0.00 | echo bbd 124 ms fb 0.33 mix 0.30 | space none decay 0.00 s mix 0.00 | EQ low +12.0 dB, air +0.7 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 124 ms fb 0.26 mix 0.28 | space none decay 0.00 s mix 0.00 | 2.859 -> 0.605 |
| 2008 | EQ low +6.5 dB, air +7.5 dB | sat tanh drive 3.88 | comp fet thr -20.3 dB amount 0.89 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +8.4 dB, air +7.5 dB | sat tanh drive 3.86 | comp fet thr -19.8 dB amount 0.86 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 2.900 -> 0.077 |
| 2009 | EQ low +3.5 dB, air +6.0 dB | sat diode drive 5.85 | comp vca thr -23.3 dB amount 0.90 | echo none 0 ms fb 0.00 mix 0.00 | space spring decay 1.43 s mix 0.32 | EQ low +3.8 dB, air +6.9 dB | sat diode drive 6.46 | comp vca thr -24.1 dB amount 0.31 | echo none 0 ms fb 0.00 mix 0.00 | space spring decay 1.32 s mix 0.33 | 5.329 -> 0.157 |
| 2010 | EQ low +8.0 dB, air +1.5 dB | sat none drive 0.00 | comp vari-mu thr -23.0 dB amount 0.61 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.39 s mix 0.42 | EQ low +7.1 dB, air +1.9 dB | sat none drive 0.00 | comp vari-mu thr -33.5 dB amount 0.56 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.50 s mix 0.42 | 5.925 -> 0.081 |
| 2011 | EQ low +1.0 dB, air +7.0 dB | sat tanh drive 3.62 | comp fet thr -24.0 dB amount 0.51 | echo tape 468 ms fb 0.47 mix 0.40 | space spring decay 2.37 s mix 0.27 | EQ low -0.8 dB, air +10.1 dB | sat diode drive 2.48 | comp vca thr -33.1 dB amount 0.40 | echo tape 465 ms fb 0.57 mix 0.39 | space reverb decay 0.30 s mix 0.14 | 11.738 -> 1.253 |
| 2012 | EQ low +4.5 dB, air +8.5 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 338 ms fb 0.18 mix 0.33 | space none decay 0.00 s mix 0.00 | EQ low +5.3 dB, air +9.7 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 338 ms fb 0.16 mix 0.32 | space none decay 0.00 s mix 0.00 | 3.229 -> 0.293 |
| 2013 | EQ low +5.5 dB, air +2.0 dB | sat none drive 0.00 | comp vca thr -27.9 dB amount 0.68 | echo tape 416 ms fb 0.36 mix 0.28 | space spring decay 2.37 s mix 0.41 | EQ low +8.1 dB, air +3.1 dB | sat none drive 0.00 | comp vca thr -28.8 dB amount 0.56 | echo tape 409 ms fb 0.80 mix 0.14 | space spring decay 2.15 s mix 0.50 | 8.810 -> 0.649 |
| 2014 | EQ low +5.5 dB, air +5.0 dB | sat none drive 0.00 | comp opto thr -19.3 dB amount 0.81 | echo tape 246 ms fb 0.17 mix 0.31 | space none decay 0.00 s mix 0.00 | EQ low +6.5 dB, air +2.2 dB | sat none drive 0.00 | comp opto thr -22.7 dB amount 0.76 | echo tape 245 ms fb 0.27 mix 0.19 | space none decay 0.00 s mix 0.00 | 5.243 -> 0.596 |
| 2015 | EQ low +2.0 dB, air +8.5 dB | sat tape drive 2.92 | comp vari-mu thr -33.5 dB amount 0.51 | echo tape 360 ms fb 0.44 mix 0.30 | space none decay 0.00 s mix 0.00 | EQ low +11.4 dB, air +4.9 dB | sat tape drive 3.00 | comp fet thr -16.5 dB amount 0.45 | echo tape 358 ms fb 0.41 mix 0.28 | space none decay 0.00 s mix 0.00 | 4.741 -> 0.650 |
