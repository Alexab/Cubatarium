"""Assemble the Windows runtime from tracked assets and the pinned audio packs."""
import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/audio"))
import music_pack  # noqa: E402
import sound_pack  # noqa: E402

OUT = Path(__file__).resolve().parent / "InstallSources"
BIN = OUT / "bin"


def check_stock_config(path):
    """Keep the shipping defaults aligned with the RD4 visual checks."""
    config = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(config, dict):
        raise ValueError(f"{path}: expected a configuration object")
    render = config.get("render")
    ui = config.get("ui")
    if not isinstance(render, dict) or not isinstance(ui, dict):
        raise ValueError(f"{path}: expected render and ui objects")
    if config.get("render_distance_chunks") != 4:
        raise ValueError(f"{path}: render_distance_chunks must be 4")
    for key in ("distance_fog", "greedy_meshing", "face_quads", "frustum_culling", "batch_cache"):
        if render.get(key) is not True:
            raise ValueError(f"{path}: render.{key} must be true")
    for key in ("distance_fog_start_ratio", "distance_fog_end_margin_blocks"):
        if key in render:
            raise ValueError(f"{path}: remove render.{key} to use the engine default")
    if ui.get("show_performance") is not False:
        raise ValueError(f"{path}: ui.show_performance must be false")


def copy(src, dest):
    if src.is_symlink() or not src.is_file() or not src.stat().st_size:
        raise ValueError(f"Missing or invalid asset: {src}")
    with src.open("rb") as stream:
        if stream.read(64).startswith(b"version https://git-lfs.github.com/spec/v1"):
            raise ValueError(f"Unresolved Git LFS pointer: {src}")
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dest)


def check_project(project, license_text, cmake):
    """Keep the Windows publisher and release number tied to the source tree."""
    owner = re.search(r"^Copyright \(c\) [0-9]{4} (.+)$", license_text, re.MULTILINE)
    release = re.search(r"^project\(Cubatarium VERSION ([0-9.]+) ", cmake, re.MULTILINE)
    if not owner or not release:
        raise ValueError("Missing version or copyright in CMakeLists.txt or LICENSE")
    expected = {"CompanyName": owner[1], "Copyright": owner[0], "GetCopyrightFromExe": "0",
                "AppVersion": release[1], "ShowPublisher": "1"}
    for key, value in expected.items():
        if re.findall(rf"^{key}=(.*)$", project, re.MULTILINE) != [value]:
            raise ValueError(f"Incorrect or missing {key} in Cubatarium.aip")
    return release[1]


def check_release_inputs():
    check_stock_config(ROOT / "config.json.example")
    return check_project((OUT.parent / "Cubatarium.aip").read_text(encoding="utf-8-sig"),
                         (ROOT / "LICENSE").read_text(encoding="utf-8"),
                         (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))


def stage(out=OUT):
    bin_dir = out / "bin"
    version = check_release_inputs()
    header = ROOT / "build/desktop-msvc/generated/Version.h"
    built = re.search(r'kCubatariumVersion = "([^"]+)"', header.read_text()).group(1)
    if built.split("-", 1)[0] != version or built.endswith("-dirty"):
        raise ValueError(f"Clean Release build required: {built} vs installer {version}")
    if subprocess.check_output(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT):
        raise ValueError("Commit changes before staging a Release build")
    head = subprocess.check_output(["git", "rev-parse", "--short=7", "HEAD"], cwd=ROOT, text=True).strip()
    if built == version:
        tags = subprocess.check_output(["git", "tag", "--points-at", "HEAD"], cwd=ROOT, text=True)
        if not {version, f"v{version}"}.intersection(tags.splitlines()):
            raise ValueError(f"Missing release tag for {built}")
    elif not built.endswith(f"-{head}"):
        raise ValueError(f"Rebuild from the current commit {head} before staging {built}")
    # Check both audio inventories before creating InstallSources.
    sounds = sound_pack.check_installed()
    music = music_pack.verify()
    if out.exists():
        raise FileExistsError(out)
    trees = ["shaders", "content", "models", "objects", "fonts", "resource_packs"]
    paths = subprocess.check_output(["git", "ls-files", "-z", "--", *trees], cwd=ROOT)
    for name in paths.decode("utf-8").split("\0"):
        if not name or name.endswith("/.gitkeep") or name.startswith("resource_packs/minecraft_legacy_16/"):
            continue
        copy(ROOT / name, bin_dir / name)
    for tree in trees:
        if not (bin_dir / tree).is_dir():
            raise ValueError(f"Empty tree: {tree}")
    for name in ["LICENSE", "THIRD_PARTY_NOTICES.md"]:
        copy(ROOT / name, out / name)
    copy(ROOT / "bin/Cubatarium.exe", bin_dir / "Cubatarium.exe")
    copy(ROOT / "resources/branding/icon-64.png", bin_dir / "icon.png")
    copy(ROOT / "config.json.example", bin_dir / "config.json")
    check_stock_config(bin_dir / "config.json")
    for name in sounds:
        copy(sound_pack.INSTALLED / name, bin_dir / "audio/sounds" / name)
    for name in music:
        copy(music_pack.MUSIC / name, bin_dir / "audio/music" / name)
    music_pack.verify(bin_dir / "audio/music", bin_dir / "content")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-config", action="store_true", help="validate the stock config and installer metadata")
    if parser.parse_args().check_config:
        check_release_inputs()
    else:
        stage()
