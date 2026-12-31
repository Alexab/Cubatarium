#!/usr/bin/env python3
"""Pin, verify and install the shipped sound pack.

packaging/audio/manifest.json pins the archive and every clip in it by SHA-256.
The clips must be exactly those named by content/audio/sounds.json, so a set
added without a recording fails here and not as silence in the game.

    python -B tools/audio/sound_pack.py --verify
    python -B tools/audio/sound_pack.py --install [bin/audio/sounds]
    python -B tools/audio/sound_pack.py --build bin/audio/sounds

Standard library only, so G0 runs it without audio packages. The decoded audio
is checked by audit_pack.py.
"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from fixture_worlds import check_archive_bytes, digest  # noqa: E402

SCHEMA = "cubatarium.sound_pack.v1"
PACK = ROOT / "packaging/audio"
SOUNDS = ROOT / "content/audio/sounds.json"
INSTALLED = ROOT / "bin/audio/sounds"
PREFIX = "sounds/"


def declared_files(sounds=SOUNDS):
    """Relative paths named by the sound sets, validated as safe POSIX paths."""
    names = {name for item in json.loads(sounds.read_text(encoding="utf-8"))["sets"]
             for name in item["files"]}
    for name in names:
        path = PurePosixPath(name)
        if path.is_absolute() or ".." in path.parts or ":" in name or "\\" in name:
            raise ValueError(f"unsafe sound path: {name}")
    return names


def load(pack=PACK):
    manifest = json.loads((pack / "manifest.json").read_text(encoding="utf-8"))
    if manifest.get("schema") != SCHEMA or not isinstance(manifest.get("files"), dict):
        raise ValueError(f"{pack / 'manifest.json'} is not a {SCHEMA} manifest")
    return manifest


def check_names(files, sounds=SOUNDS):
    declared = declared_files(sounds)
    if set(files) != declared:
        raise ValueError(f"sound pack and sounds.json differ: missing "
                         f"{sorted(declared - set(files))[:5]}, unused {sorted(set(files) - declared)[:5]}")


def verify(pack=PACK, sounds=SOUNDS):
    manifest = load(pack)
    check_names(manifest["files"], sounds)
    archive = pack / manifest["archive"]
    check_archive_bytes(archive, manifest)
    with zipfile.ZipFile(archive) as source:
        entries = [i.filename for i in source.infolist() if not i.is_dir()]
        if sorted(entries) != sorted(PREFIX + name for name in manifest["files"]):
            raise ValueError(f"{archive.name} does not hold exactly the listed clips")
        for name, expected in manifest["files"].items():
            if hashlib.sha256(source.read(PREFIX + name)).hexdigest() != expected:
                raise ValueError(f"{name} does not match its pinned SHA-256")
    return manifest


def check_installed(root=INSTALLED, pack=PACK, sounds=SOUNDS):
    """Return every pinned clip under root, or fail listing what is wrong."""
    files = load(pack)["files"]
    check_names(files, sounds)
    bad = [name for name, expected in sorted(files.items())
           if not (root / name).is_file() or digest(root / name) != expected]
    if bad:
        raise ValueError(f"{len(bad)} of {len(files)} sounds are missing or changed under {root}, "
                         f"for example {bad[:3]}. Run: python -B tools/audio/sound_pack.py --install")
    return sorted(files)


def install(root=INSTALLED, pack=PACK, sounds=SOUNDS, replace=False):
    """Add missing clips. A different local file is kept unless replace is set."""
    manifest = verify(pack, sounds)
    pending = []
    for name, expected in manifest["files"].items():
        target = root / name
        if not target.is_file():
            pending.append(name)
        elif digest(target) != expected:
            if not replace:
                raise ValueError(f"{target} differs from the pack; use --replace to overwrite it")
            pending.append(name)
    with zipfile.ZipFile(pack / manifest["archive"]) as source:
        for name in pending:
            target = root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(source.read(PREFIX + name))
    return len(pending)


def build(root, pack=PACK, sounds=SOUNDS):
    """Write a reproducible archive: fixed order, timestamps and attributes."""
    names = sorted(declared_files(sounds))
    missing = [name for name in names if not (root / name).is_file()]
    if missing:
        raise ValueError(f"{len(missing)} declared sounds are missing, for example {missing[:3]}")
    pack.mkdir(parents=True, exist_ok=True)
    archive = pack / "sounds.zip"
    files = {}
    with zipfile.ZipFile(archive, "w") as output:
        for name in names:
            data = (root / name).read_bytes()
            files[name] = hashlib.sha256(data).hexdigest()
            info = zipfile.ZipInfo(PREFIX + name, (1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            info.external_attr = 0o644 << 16
            output.writestr(info, data, compresslevel=9)
    manifest = {"schema": SCHEMA, "archive": archive.name, "archive_sha256": digest(archive),
                "files": files}
    (pack / "manifest.json").write_text(json.dumps(manifest, indent=1) + "\n",
                                        encoding="utf-8", newline="\n")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--verify", action="store_true")
    action.add_argument("--install", nargs="?", const=INSTALLED, type=Path, metavar="SOUNDS")
    action.add_argument("--build", type=Path, metavar="SOUNDS")
    parser.add_argument("--replace", action="store_true", help="overwrite changed local clips")
    args = parser.parse_args()
    try:
        if args.verify:
            print(f"sound pack: {len(verify()['files'])} clips match")
        elif args.build:
            print(f"sound pack: {len(build(args.build)['files'])} clips pinned")
        else:
            print(f"sound pack: installed {install(args.install, replace=args.replace)} clips")
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        print(f"sound pack: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
