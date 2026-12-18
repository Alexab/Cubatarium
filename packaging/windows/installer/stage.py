"""Assemble the Windows runtime from tracked assets and local sound effects."""
import json
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
OUT = Path(__file__).resolve().parent / "InstallSources"
BIN = OUT / "bin"


def copy(src, dest):
    if src.is_symlink() or not src.is_file() or not src.stat().st_size:
        raise ValueError(f"Missing or invalid asset: {src}")
    with src.open("rb") as stream:
        if stream.read(64).startswith(b"version https://git-lfs.github.com/spec/v1"):
            raise ValueError(f"Unresolved Git LFS pointer: {src}")
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dest)


def stage():
    project = (OUT.parent / "Cubatarium.aip").read_text(encoding="utf-8-sig")
    version = re.search(r"^AppVersion=([0-9.]+)$", project, re.MULTILINE).group(1)
    header = ROOT / "build/desktop-msvc/generated/Version.h"
    built = re.search(r'kCubatariumVersion = "([^"]+)"', header.read_text()).group(1)
    if built.split("-", 1)[0] != version or built.endswith("-dirty"):
        raise ValueError(f"Clean Release build required: {built} vs installer {version}")
    if OUT.exists():
        raise FileExistsError(OUT)
    trees = ["shaders", "content", "models", "objects", "fonts", "resource_packs"]
    paths = subprocess.check_output(["git", "ls-files", "-z", "--", *trees], cwd=ROOT)
    for name in paths.decode("utf-8").split("\0"):
        if not name or name.endswith("/.gitkeep") or name.startswith("resource_packs/minecraft_legacy_16/"):
            continue
        copy(ROOT / name, BIN / name)
    for tree in trees:
        if not (BIN / tree).is_dir():
            raise ValueError(f"Empty tree: {tree}")
    for name in ["LICENSE", "THIRD_PARTY_NOTICES.md"]:
        copy(ROOT / name, OUT / name)
    copy(ROOT / "bin/Cubatarium.exe", BIN / "Cubatarium.exe")
    copy(ROOT / "resources/branding/icon-64.png", BIN / "icon.png")
    copy(ROOT / "config.json.example", BIN / "config.json")
    json.loads((BIN / "config.json").read_text(encoding="utf-8"))
    sounds = Path("audio/sounds")
    manifest = json.loads((BIN / "content/audio/sounds.json").read_text(encoding="utf-8"))
    declared = {name for item in manifest["sets"] for name in item["files"]}
    for name in sorted(declared):
        rel = Path(name)
        if rel.anchor or ".." in rel.parts:
            raise ValueError(name)
        src = ROOT / "bin" / sounds / rel
        if src.is_file():
            copy(src, BIN / sounds / rel)
        else:
            print(f"WARNING: optional sound missing: {name}")


if __name__ == "__main__":
    stage()
