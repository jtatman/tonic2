#!/usr/bin/env bash
# Real-host test (macOS / Linux): renders a generated song through a VST3 plugin with the songengine Go VST3
# host, offline, and checks that every part was played by the plugin and the level is sane.
# Same checks as tools/host_render.ps1 (Windows).
#
#   tools/host_render.sh [-p path/to/tonic2_poly.vst3] [-e path/to/songengine] [-o out.wav] [-g genre] [-b bars]
#
# Defaults: build/bin/tonic2_poly.vst3, $TONIC2_SONGENGINE, ./host_tonic2_poly.wav, house, 8 bars.
set -euo pipefail
plugin="build/bin/tonic2_poly.vst3"
engine="${TONIC2_SONGENGINE:-}"
out=""
genre="house"
bars=8
seed="0x1234"
while getopts "p:e:o:g:b:s:" opt; do
  case $opt in
    p) plugin="$OPTARG" ;; e) engine="$OPTARG" ;; o) out="$OPTARG" ;;
    g) genre="$OPTARG" ;; b) bars="$OPTARG" ;; s) seed="$OPTARG" ;;
    *) echo "usage: $0 [-p plugin.vst3] [-e songengine] [-o out.wav] [-g genre] [-b bars] [-s seed]" >&2; exit 2 ;;
  esac
done
name="$(basename "$plugin" .vst3)"
[ -n "$out" ] || out="host_${name}.wav"
[ -e "$plugin" ] || { echo "plugin not found: $plugin" >&2; exit 1; }
[ -n "$engine" ] && [ -x "$engine" ] || { echo "songengine host not found (use -e or TONIC2_SONGENGINE)" >&2; exit 1; }

args=(-seed "$seed" -genre "$genre" -channels 4 -bars "$bars" -wav "$out")
for role in drums kick hats perc bass lead keys pad arp noise fx; do args+=(-plugin "$role=$plugin"); done
rm -f "$out"

# DPF's VST3 wrapper prints a soft assert each block because the host passes no output parameter list;
# that is allowed by VST3 and harmless, so it is filtered from the shown log.
set +e
log="$("$engine" "${args[@]}" 2>&1)"
status=$?
set -e
printf '%s\n' "$log" | grep -v -E "outparamsptr|DistrhoPluginVST3\.cpp|^\s*\[dpf\]\s*$" | tail -n 10
[ $status -eq 0 ] || { echo "songengine exited with $status" >&2; exit 1; }
[ -s "$out" ] || { echo "no output written" >&2; exit 1; }

# Every sequenced part must be played by the plugin under test.
parts="$(printf '%s\n' "$log" | grep -E '(\|--|`--) ch[0-9]+ .* notes ' | grep -v priority || true)"
[ -n "$parts" ] || { echo "could not read the part routing from songengine's output" >&2; exit 1; }
foreign="$(printf '%s\n' "$parts" | grep -v -F "$name" || true)"
if [ -n "$foreign" ]; then printf 'not on the plugin: %s\n' "$foreign"; echo "some parts are not played by $name" >&2; exit 1; fi
echo "all $(printf '%s\n' "$parts" | wc -l | tr -d ' ') parts played by $name"

peak="$(printf '%s\n' "$log" | grep -o -E 'peak [0-9.]+' | tail -n 1 | awk '{print $2}')"
echo "host render: $out ($(wc -c < "$out" | tr -d ' ') bytes, peak ${peak:-?})"
awk -v p="${peak:--1}" 'BEGIN { exit !(p > 0.001 && p < 1.0) }' || { echo "suspicious level: peak ${peak:-none}" >&2; exit 1; }
echo "PASS: plugin loaded and rendered in a real VST3 host"
