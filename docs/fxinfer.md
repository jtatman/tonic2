# Effects inference: held-out evaluation

Generated with `tonic2_fxinfer --eval 16 --first 2000 --seconds 2.5` (seeds 2000-2015; never used while the
estimator was developed). Each row: a random chain from `randomChain(seed)` applied to the dry phrase
`dryPhrase(seed)`, then `inferChain` given only the dry and processed signals. Default options: 120 CMA-ES
evaluations per fit, keep margin 10 %, one search (`--restarts 1`).

## Summary

| Measure | Result | 0.2.0 (before the echo-lag fix) |
|-|-|-|
| Saturation: right type (or correctly absent) | 14 / 16 | 13 / 16 |
| Compressor: right type (or correctly absent) | 15 / 16 | 14 / 16 |
| Echo: present / absent as rendered | 16 / 16 | 15 / 16 |
| Space (spring or reverb): present / absent as rendered | 15 / 16 | 16 / 16 |
| EQ error, mean per band | 1.86 dB | 1.94 dB |
| Echo time error, mean (when found) | 0.2 ms | 2.0 ms |
| STFT distance, dry -> estimate (median) | 4.79 -> 0.23 | 4.79 -> 0.22 |

The echo-lag fix (after 0.2.0): the fitted echo time stays within 4 % of the lag it was measured at, and
once every other block is fitted all candidate lags are screened again and the two best refitted. Before,
the echo time searched the whole 50-800 ms range, so later fits could pull it off the true lag; an echo at
a wrong lag then helped so little that pruning removed it. That made results depend on the search's
random path: a CI runner and a desktop got different chains from the same input (one held-out test chain
lost its echo in 10 of 12 search seeds).

What goes wrong, and why:

- **Transformer saturation is missed twice (2002, 2007).** The transformer mostly reshapes the low end,
  and the search explains that with a bigger EQ low boost. This is a real identifiability limit at these
  levels, not a search failure: the two explanations sound close on a 2.5 s phrase.
- **One spring is missed (2013).** The chain also has a 416 ms tape echo and a VCA compressor; the
  estimate has the echo at 417 ms with more feedback (0.78 instead of 0.36) and no spring.
- **EQ is the least determined setting.** It trades off against the compressor (2009: low shelf 4.8 dB
  off; 2011: air 5 dB off) and against saturation (2003, tape: air 6 dB off). Chains with EQ and at most
  a clean saturator land within 0.3 dB (2000, 2005).
- **The densest chain (2011: saturation, compressor, echo and spring all present)** gets saturation,
  compressor and echo right but reads the spring as a short reverb.
- **A search occasionally drops a block or keeps a neighbour.** Those runs fit worse, so `--restarts 3`
  (best of three searches by distance) avoids most of them at three times the cost.

## Rows

| # | true chain | estimated chain | dist (dry -> est) |
| 2000 | EQ low +4.5 dB, air +3.0 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +4.5 dB, air +3.0 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 0.118 -> 0.000 |
| 2001 | EQ low +2.0 dB, air +4.0 dB | sat diode drive 4.31 | comp fet thr -25.9 dB amount 0.45 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low -1.5 dB, air +3.0 dB | sat diode drive 5.10 | comp fet thr -26.5 dB amount 0.36 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 8.472 -> 0.095 |
| 2002 | EQ low +5.0 dB, air +0.0 dB | sat transformer drive 2.87 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.44 s mix 0.45 | EQ low +4.9 dB, air +0.1 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.38 s mix 0.45 | 4.042 -> 0.026 |
| 2003 | EQ low +3.5 dB, air +7.0 dB | sat tape drive 2.81 | comp none thr 0.0 dB amount 0.00 | echo bbd 394 ms fb 0.32 mix 0.47 | space spring decay 1.54 s mix 0.29 | EQ low +6.4 dB, air +1.0 dB | sat tape drive 3.39 | comp none thr 0.0 dB amount 0.00 | echo bbd 394 ms fb 0.56 mix 0.45 | space spring decay 1.46 s mix 0.20 | 4.834 -> 0.628 |
| 2004 | EQ low +1.5 dB, air +2.0 dB | sat none drive 0.00 | comp fet thr -20.2 dB amount 0.58 | echo tape 150 ms fb 0.47 mix 0.44 | space reverb decay 1.37 s mix 0.34 | EQ low +3.9 dB, air +3.7 dB | sat none drive 0.00 | comp fet thr -24.4 dB amount 0.18 | echo tape 150 ms fb 0.48 mix 0.42 | space reverb decay 3.56 s mix 0.20 | 11.643 -> 0.505 |
| 2005 | EQ low +5.0 dB, air +1.5 dB | sat diode drive 3.04 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +4.7 dB, air +1.4 dB | sat diode drive 3.07 | comp none thr 0.0 dB amount 0.00 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 1.190 -> 0.012 |
| 2006 | EQ low +1.0 dB, air +8.0 dB | sat none drive 0.00 | comp opto thr -21.1 dB amount 0.55 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +1.4 dB, air +8.2 dB | sat none drive 0.00 | comp opto thr -21.7 dB amount 0.51 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 2.346 -> 0.030 |
| 2007 | EQ low +4.0 dB, air +2.5 dB | sat transformer drive 4.24 | comp none thr 0.0 dB amount 0.00 | echo bbd 124 ms fb 0.33 mix 0.30 | space none decay 0.00 s mix 0.00 | EQ low +6.8 dB, air +1.9 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 124 ms fb 0.33 mix 0.29 | space none decay 0.00 s mix 0.00 | 2.859 -> 0.405 |
| 2008 | EQ low +6.5 dB, air +7.5 dB | sat tanh drive 3.88 | comp fet thr -20.3 dB amount 0.89 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | EQ low +8.4 dB, air +7.5 dB | sat tanh drive 3.86 | comp fet thr -19.8 dB amount 0.86 | echo none 0 ms fb 0.00 mix 0.00 | space none decay 0.00 s mix 0.00 | 2.900 -> 0.077 |
| 2009 | EQ low +3.5 dB, air +6.0 dB | sat diode drive 5.85 | comp vca thr -23.3 dB amount 0.90 | echo none 0 ms fb 0.00 mix 0.00 | space spring decay 1.43 s mix 0.32 | EQ low +8.3 dB, air +1.3 dB | sat diode drive 7.32 | comp vca thr -23.9 dB amount 0.46 | echo none 0 ms fb 0.00 mix 0.00 | space spring decay 1.49 s mix 0.30 | 5.329 -> 0.284 |
| 2010 | EQ low +8.0 dB, air +1.5 dB | sat none drive 0.00 | comp vari-mu thr -23.0 dB amount 0.61 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.39 s mix 0.42 | EQ low +6.1 dB, air -1.1 dB | sat none drive 0.00 | comp vari-mu thr -26.7 dB amount 0.60 | echo none 0 ms fb 0.00 mix 0.00 | space reverb decay 2.40 s mix 0.44 | 5.925 -> 0.185 |
| 2011 | EQ low +1.0 dB, air +7.0 dB | sat tanh drive 3.62 | comp fet thr -24.0 dB amount 0.51 | echo tape 468 ms fb 0.47 mix 0.40 | space spring decay 2.37 s mix 0.27 | EQ low -2.0 dB, air +2.0 dB | sat tanh drive 5.22 | comp fet thr -27.4 dB amount 0.37 | echo tape 468 ms fb 0.53 mix 0.45 | space reverb decay 0.41 s mix 0.08 | 11.738 -> 1.052 |
| 2012 | EQ low +4.5 dB, air +8.5 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 338 ms fb 0.18 mix 0.33 | space none decay 0.00 s mix 0.00 | EQ low +7.1 dB, air +8.6 dB | sat none drive 0.00 | comp none thr 0.0 dB amount 0.00 | echo bbd 338 ms fb 0.20 mix 0.33 | space none decay 0.00 s mix 0.00 | 3.229 -> 0.290 |
| 2013 | EQ low +5.5 dB, air +2.0 dB | sat none drive 0.00 | comp vca thr -27.9 dB amount 0.68 | echo tape 416 ms fb 0.36 mix 0.28 | space spring decay 2.37 s mix 0.41 | EQ low +7.2 dB, air +3.9 dB | sat none drive 0.00 | comp vca thr -35.1 dB amount 0.45 | echo tape 417 ms fb 0.78 mix 0.31 | space none decay 0.00 s mix 0.00 | 8.810 -> 1.302 |
| 2014 | EQ low +5.5 dB, air +5.0 dB | sat none drive 0.00 | comp opto thr -19.3 dB amount 0.81 | echo tape 246 ms fb 0.17 mix 0.31 | space none decay 0.00 s mix 0.00 | EQ low +8.5 dB, air +3.7 dB | sat none drive 0.00 | comp opto thr -18.9 dB amount 0.87 | echo tape 246 ms fb 0.20 mix 0.31 | space none decay 0.00 s mix 0.00 | 5.243 -> 0.185 |
| 2015 | EQ low +2.0 dB, air +8.5 dB | sat tape drive 2.92 | comp vari-mu thr -33.5 dB amount 0.51 | echo tape 360 ms fb 0.44 mix 0.30 | space none decay 0.00 s mix 0.00 | EQ low +0.1 dB, air +9.7 dB | sat tape drive 2.44 | comp fet thr -16.4 dB amount 0.57 | echo tape 360 ms fb 0.33 mix 0.34 | space none decay 0.00 s mix 0.00 | 4.741 -> 0.376 |

