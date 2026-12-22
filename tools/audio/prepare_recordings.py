"""Convert credited CC0 calls and level selected sounds from the local game pack."""

import argparse
import hashlib
import json
from pathlib import Path
from urllib.request import urlopen
import numpy as np
import soundfile as sf
from scipy import signal
from render_sounds import AUDIO, RATE, time, window


def recording(key, source, cache, download):
    path = cache / (key + ".mp3")
    if not path.exists() and download:
        if not source["mp3"].startswith("https://cdn.freesound.org/previews/"):
            raise ValueError("unexpected source host")
        with urlopen(source["mp3"], timeout=30) as resp:
            data = resp.read(8 * 1024 * 1024)
        if hashlib.sha256(data).hexdigest() != source["sha256"]:
            raise ValueError(f"{key} download changed")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    if hashlib.sha256(path.read_bytes()).hexdigest() != source["sha256"]:
        raise ValueError(f"{path} changed")
    raw, rate = sf.read(path, always_2d=True)
    return raw.mean(axis=1), rate


def call(key, meta, audio, index):
    raw, rate = audio
    start, end = meta["seconds"][index]
    data = raw[round(start * rate) : round(end * rate)]
    # Second kitten call uses the same meow, with a different pitch and contour.
    rate = round(rate * (0.861 if key == "kitten" and index else 1))
    data = signal.resample_poly(data, RATE, rate)
    lo, hi = (260, 1300) if key == "owl" else (65, 7400)
    data = signal.sosfilt(
        signal.butter(4, (lo, hi), btype="bandpass", fs=RATE, output="sos"), data
    )
    t = time(len(data) / RATE)
    data *= window(t, 0.045, 0.086)
    if key == "kitten" and index:
        data *= np.interp(t, [0, 0.36, 0.83, t[-1]], [0.4, 1, 0.76, 0])
    return data


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("destination", type=Path)
    ap.add_argument(
        "--legacy",
        type=Path,
        help="Original game sounds folder (defaults to destination)",
    )
    ap.add_argument("--cache", type=Path, default=Path("build/audio-sources"))
    ap.add_argument(
        "--download",
        action="store_true",
        help="Fetch missing CC0 files listed in sources.json",
    )
    args = ap.parse_args()
    sources = json.loads((AUDIO / "sources.json").read_text(encoding="utf-8"))
    available = {
        k: recording(k, s, args.cache, args.download) for k, s in sources.items()
    }
    count = 0
    for s in json.loads((AUDIO / "sounds.json").read_text(encoding="utf-8"))["sets"]:
        for i, rel in enumerate(s["files"]):
            if rel.startswith("field/"):
                key = rel.split("/")[1]
                data = call(key, sources[key], available[key], i)
                rate = RATE
                rms = 0.094
            elif rel.startswith("leveled/"):
                data, rate = sf.read(
                    (args.legacy or args.destination) / rel.split("/", 1)[1]
                )
                rms = {
                    "footstep.grass": 0.046,
                    "splash.water": 0.061,
                    "ui.click": 0.062,
                }.get(s["name"], 0.076)
            else:
                continue
            dst = args.destination / rel
            dst.parent.mkdir(exist_ok=True, parents=True)
            data *= min(
                rms / max(data.std(), 1e-8), 0.76 / max(np.abs(data).max(), 1e-8)
            )
            sf.write(dst, data, rate, subtype="PCM_16")
            count += 1
    print(f"Prepared {count} CC0 files")


if __name__ == "__main__":
    main()
