"""Verify the Cubatarium score used by the portable package and Windows setup."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil

ROOT = Path(__file__).resolve().parents[2]
MUSIC = ROOT / "packaging/audio/music"
PIN = ROOT / "packaging/audio/music.json"
SCHEMA = "cubatarium.music.v1"


def verify(music=MUSIC, content=ROOT / "content", pin=PIN):
    """Check the release playlist, default biome coverage and exact MP3 bytes."""
    manifest = json.loads((content / "audio/music_manifest.json").read_text(encoding="utf-8"))
    if manifest.get("gain") != 0.32 or manifest.get("crossfade_seconds") != 3:
        raise ValueError("Expected music gain 0.32 and a 3-second crossfade")
    contexts = {"overworld": ["overworld.mp3"]}
    for path in (content / "worldgen_packs/default/biomes").glob("*.json"):
        biome = json.loads(path.read_text(encoding="utf-8"))["id"]
        if not re.fullmatch(r"[a-z0-9_]+", biome) or biome in contexts or biome == "night":
            raise ValueError(f"Invalid or duplicate music context in {path}")
        contexts[biome] = [biome + ".mp3"]
    if len(contexts) != 18 or manifest.get("contexts") != contexts:
        raise ValueError("Expected one track for each of the 17 default biomes and overworld")

    registry = json.loads(pin.read_text(encoding="utf-8"))
    files = registry.get("files")
    if registry.get("schema") != SCHEMA or not isinstance(files, dict):
        raise ValueError(f"Invalid music registry: {pin}")
    expected = {tracks[0] for tracks in contexts.values()}
    if set(files) != expected or len(set(files.values())) != len(expected):
        raise ValueError("Music registry must pin a distinct recording for every context")
    actual = {p.name for p in music.iterdir()}
    if actual != expected:
        raise ValueError(f"Music inventory mismatch in {music}: {sorted(actual ^ expected)}")
    for name in sorted(files):
        path = music / name
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Invalid music file: {path}")
        if hashlib.sha256(path.read_bytes()).hexdigest() != files[name]:
            raise ValueError(f"Music SHA-256 mismatch: {path}. Check Git LFS checkout.")
    return sorted(files)


def install(target):
    """Populate a local runtime without replacing a player's recordings."""
    names = verify()
    target.mkdir(parents=True, exist_ok=True)
    for name in names:
        dest = target / name
        if dest.exists():
            if dest.read_bytes() != (MUSIC / name).read_bytes():
                raise ValueError(f"Keeping different local music file: {dest}")
            continue
        with (MUSIC / name).open("rb") as src, dest.open("xb") as dst:
            shutil.copyfileobj(src, dst)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--verify", action="store_true")
    action.add_argument("--install", action="store_true", help="Copy missing tracks to bin/audio/music")
    args = parser.parse_args()
    try:
        if args.install:
            install(ROOT / "bin/audio/music")
        else:
            print(f"Verified {len(verify())} Cubatarium music tracks")
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f"Music pack validation failed: {error}\n")
