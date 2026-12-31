"""Stage and exercise an isolated Windows portable installation without running setup."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

import stage

ROOT = stage.ROOT
sys.path.insert(0, str(ROOT / "tools"))
from engine_build_provenance import file_hash, inspect_build  # noqa: E402


def release():
    stage.check_release_inputs()
    result = inspect_build(ROOT, ROOT / "bin/Cubatarium.exe")
    if result["status"] != "PASS":
        raise ValueError(f"Verified Release provenance required: {result['reason']}")
    return result["record"]["exe_sha256"]


def expected_files():
    """Derive the installation inventory from Git and the pinned audio lists."""
    roots = ("shaders", "content", "models", "objects", "fonts", "resource_packs")
    listing = subprocess.check_output(["git", "ls-files", "-z", "--", *roots], cwd=ROOT)
    files = {"bin/" + name: ROOT / name for name in listing.decode().split("\0") if name
             and not name.endswith("/.gitkeep") and not name.startswith("resource_packs/minecraft_legacy_16/")}
    files.update({"LICENSE": ROOT / "LICENSE", "THIRD_PARTY_NOTICES.md": ROOT / "THIRD_PARTY_NOTICES.md",
                  "bin/config.json": ROOT / "config.json.example", "bin/Cubatarium.exe": ROOT / "bin/Cubatarium.exe",
                  "bin/icon.png": ROOT / "resources/branding/icon-64.png"})
    for name in stage.sound_pack.check_installed():
        files["bin/audio/sounds/" + name] = stage.sound_pack.INSTALLED / name
    for name in stage.music_pack.verify():
        files["bin/audio/music/" + name] = stage.music_pack.MUSIC / name
    return files


def verify_files(root, expected):
    actual = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    if actual != set(expected):
        raise ValueError(f"Wrong portable inventory: {sorted(actual ^ set(expected))[:5]}")
    for name, source in expected.items():
        if file_hash(root / name) != file_hash(source):
            raise ValueError(f"Portable file differs from source: {name}")
    stage.check_stock_config(root / "bin/config.json")
    stage.sound_pack.check_installed(root / "bin/audio/sounds")
    stage.music_pack.verify(root / "bin/audio/music", root / "bin/content")


def prepare(archive):
    exe_sha = release()
    if archive.exists():
        raise FileExistsError(archive)
    archive.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=archive.parent) as temp:
        payload = Path(temp) / "InstallSources"
        stage.stage(payload)
        files = expected_files()
        verify_files(payload, files)
        with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED, compresslevel=1) as output:
            for name in sorted(files):
                output.write(payload / name, name)
    return dict(status="PASS", operation="stage", archive_sha256=file_hash(archive),
                exe_sha256=exe_sha, files=len(files))


def extract(archive, folder, expected):
    # Stage only known relative names, once each, into a new output directory.
    with zipfile.ZipFile(archive) as source:
        if sorted(source.namelist()) != sorted(expected):
            raise ValueError("Unexpected, missing or duplicate archive entries")
        for name, original in expected.items():
            dest = folder / name
            if (not dest.resolve().is_relative_to(folder.resolve()) or
                    source.getinfo(name).file_size != original.stat().st_size):
                raise ValueError(f"Invalid installation entry: {name}")
        folder.mkdir(parents=True)
        for name in expected:
            dest = folder / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            with source.open(name) as src, dest.open("xb") as dst:
                shutil.copyfileobj(src, dst)


def install(archive, digest, folder):
    if file_hash(archive) != digest:
        raise ValueError("Portable archive SHA-256 differs from the package host")
    exe_sha = release()
    expected = expected_files()
    extract(archive, folder, expected)
    verify_files(folder, expected)
    # Exercise writable local state without installing into the real user profile.
    with tempfile.TemporaryDirectory(dir=folder / "bin") as temp:
        marker = Path(temp) / "state"
        marker.write_bytes(b"save")
        if marker.read_bytes() != b"save":
            raise ValueError("Portable installation directory is not writable")
    return dict(status="PASS", operation="portable-install", archive_sha256=digest, exe_sha256=exe_sha,
                files=len(expected), writable=True, native_setup="UNTESTED", game_launch="UNTESTED")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", type=Path, help="Build a new portable ZIP from a clean Release")
    action.add_argument("--install", type=Path, help="Verify and unpack a ZIP into a new directory")
    parser.add_argument("--sha256", help="Expected SHA-256 printed on the package host")
    parser.add_argument("--directory", type=Path, help="New isolated installation directory")
    args = parser.parse_args()
    if (args.install and not (args.sha256 and args.directory)) or (args.prepare and (args.sha256 or args.directory)):
        parser.error("--install requires --sha256 and --directory, --prepare takes only a new ZIP path")
    try:
        result = prepare(args.prepare) if args.prepare else install(args.install, args.sha256.lower(), args.directory)
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Portable validation failed: {error}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
