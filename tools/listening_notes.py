"""Listening notes for preset variations: an audio model describes each render.

    python tools/listening_notes.py DIR [--model lfm3-omni] [--url http://localhost:11434]

DIR holds renders from `tonic2_vary ... --out DIR --wav`: "<name> source.wav" and "<name> <mode> N.wav".
Each is played to the audio-capable Ollama model of the patch agent's critic (tools/patch_agent/critic.py),
which reports tone (dark / medium / bright), character (soft / medium / harsh), envelope (plucked /
sustained) and a sentence. The table puts every variant next to its source, so "same character, different
detail" can be read off. The model describes; it does not decide what is within bounds (the measured
features in tonic2_vary do that).
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "patch_agent"))
from critic import OllamaAudioCritic  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir", type=Path)
    ap.add_argument("--model", default="lfm3-omni")
    ap.add_argument("--url", default="http://localhost:11434")
    args = ap.parse_args()
    critic = OllamaAudioCritic(model=args.model, base_url=args.url)
    wavs = sorted(args.dir.glob("*.wav"), key=lambda p: (0 if p.stem.endswith(" source") else 1, p.name))
    if not wavs:
        print(f"no .wav files in {args.dir}", file=sys.stderr)
        return 1
    print(f"| render | tone | character | envelope | what the model hears |\n|-|-|-|-|-|")
    for w in wavs:
        v = critic.judge("a synthesizer patch", w)
        note = str(v.get("notes", "")).replace("|", "/").replace("\n", " ")
        print(f"| {w.stem} | {v.get('brightness', '?')} | {v.get('character', '?')} | {v.get('envelope', '?')} | {note} |", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
