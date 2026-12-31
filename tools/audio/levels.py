#!/usr/bin/env python3
"""Measure how loud every sound set plays and level the sets.

A set's level is the A-weighted loudness of the loudest 50 ms of its clips, in
dB relative to full scale, with the set gain applied and averaged over the
variants. A loop uses the 95th percentile of its 50 ms windows instead, so one
drip does not stand for the whole bed. The volume sliders and the distance to
the source are not included.

    python -B tools/audio/levels.py [bin/audio/sounds]          print the levels
    python -B tools/audio/levels.py [bin/audio/sounds] --apply  set the gains
"""
import argparse
import json
import re
from pathlib import Path
import wave

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
MANIFEST = ROOT / "content/audio/sounds.json"
WINDOW = 0.05
# Quiet beds under steps, steps under work, warnings above calm voices.
# The first matching pattern wins.
TARGETS = [(re.compile(pattern), level) for pattern, level in (
    (r"footstep\.paws", -31), (r"footstep\.barefoot", -30), (r"footstep\.", -27),
    (r"(dig|dug|break)\.", -21), (r"place\.", -23),
    (r"voice\..*\.idle", -26), (r"voice\..*\.(alert|attack)", -23),
    (r"voice\..*\.hurt", -24), (r"voice\..*\.death", -25),
    (r"creature\.", -23),
    (r"melee\.swing", -27), (r"melee\.hit", -22), (r"ranged\.", -25), (r"impact\.", -25),
    (r"(eat|drink|craft|pickup)\.", -25), (r"(un)?equip\.", -26),
    (r"splash\.", -22), (r"water\.", -25), (r"motion\.", -30), (r"ui\.", -28),
    (r"ambient\.storm\.loop", -33), (r"ambient\.deep\.loop", -38),
    (r"ambient\.underwater\.loop", -40), (r"ambient\..*\.loop", -36),
    (r"world\.", -34), (r"ambient\.thunder", -23), (r"ambient\.rumble", -32),
    (r"ambient\.torch\.", -36), (r"ambient\.", -28),
)]
# Corrections stay moderate, no clip may be pushed into the limiter, and a bed
# with single loud moments is not raised further.
MAX_CHANGE, MAX_PEAK, MAX_BED_MOMENT = 10.0, 0.9, -28.0


def a_weight(freq):
    f2 = np.square(freq)
    top = 12194.0**2 * f2 * f2
    low = (f2 + 20.6**2) * np.sqrt((f2 + 107.7**2) * (f2 + 737.9**2)) * (f2 + 12194.0**2)
    return top / np.maximum(low, 1e-30) * 10 ** (2.0 / 20)


def clip_level(path, loop):
    """A-weighted dB of the clip, of its loudest 50 ms, and the sample peak."""
    with wave.open(str(path)) as source:
        if source.getsampwidth() != 2:
            raise ValueError(f"{path}: 16-bit PCM expected")
        rate = source.getframerate()
        pcm = np.frombuffer(source.readframes(source.getnframes()), "<i2")
        pcm = pcm.reshape(-1, source.getnchannels()).mean(1) / 32768.0
    size = max(1, int(rate * WINDOW))
    padded = np.concatenate([pcm, np.zeros(size)])
    spectrum = np.fft.rfft(padded)
    weighted = np.fft.irfft(spectrum * a_weight(np.fft.rfftfreq(len(padded), 1 / rate)), len(padded))
    total = np.concatenate([[0.0], np.cumsum(weighted**2)])
    power = np.maximum(total[size:] - total[:-size], 0) / size
    loudest = 10 * np.log10(max(power.max(), 1e-12))
    level = 10 * np.log10(max(np.percentile(power, 95), 1e-12)) if loop else loudest
    return level, loudest, float(np.max(np.abs(pcm)))


def measure(item, sounds):
    """Level, loudest moment and peak of a set at gain 1."""
    loop = item["name"].endswith(".loop")
    clips = [clip_level(sounds / name, loop) for name in item["files"]]
    return float(np.mean([clip[0] for clip in clips])), max(c[1] for c in clips), max(c[2] for c in clips)


def target(name):
    return next((level for pattern, level in TARGETS if pattern.match(name)), None)


def leveled_gain(item, level, loudest, peak):
    goal, old = target(item["name"]), 20 * np.log10(item["gain"])
    if goal is None:
        raise ValueError(f"{item['name']}: no target level")
    gain = float(np.clip(goal - level, old - MAX_CHANGE, old + MAX_CHANGE))
    if item["name"].endswith(".loop") and gain > old and loudest + gain > MAX_BED_MOMENT:
        gain = max(old, MAX_BED_MOMENT - loudest)
    return round(min(10 ** (gain / 20), MAX_PEAK / max(peak, 1e-6)), 3)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("sounds", type=Path, nargs="?", default=ROOT / "bin/audio/sounds")
    parser.add_argument("--apply", action="store_true", help="write the leveled gains into sounds.json")
    args = parser.parse_args()
    text = MANIFEST.read_bytes().decode("utf-8")
    for item in json.loads(text)["sets"]:
        level, loudest, peak = measure(item, args.sounds)
        gain = leveled_gain(item, level, loudest, peak) if args.apply else item["gain"]
        if args.apply:
            pattern = re.compile(r'("name": "%s"[^{}]*?"gain": )[0-9.]+' % re.escape(item["name"]))
            text, count = pattern.subn(lambda found: found[1] + str(gain), text)
            if count != 1:
                raise ValueError(f"{item['name']}: gain not found in {MANIFEST}")
        db = 20 * np.log10(gain)
        print(f"{item['name']}\t{item['gain']}\t{gain}\t{level + db:.1f}\t{target(item['name'])}\t{peak * gain:.2f}")
    if args.apply:
        MANIFEST.write_bytes(text.encode("utf-8"))


if __name__ == "__main__":
    main()
