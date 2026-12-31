#!/usr/bin/env python3
"""Reproduce the two pinned G1 worlds with the Release --create-world CLI.

The default compares newly generated block IDs with the reviewed manifest.
--candidate-dir produces archives and a separate manifest for review. It never
replaces the pinned files, even when generation changes intentionally.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from fixture_worlds import (DEFAULT_MANIFEST, MANIFEST_SCHEMA, archive_manifest_entry,
                            block_fingerprint, digest, expected_generated_blocks,
                            tree_totals, world_fingerprint)
from flight_sim_fixed_day import fixed_day_payload

WORLDS = (
    # The legacy "hills" generator disables caves. Use the 3D overworld
    # terrain at seed 7 so the gate also exercises underground geometry.
    ("Gate_Hills", 7, "overworld", "Rolling terrain and caves"),
    ("Gate_Shore", 20261020, "overworld", "Coast and sea"),
)
PACK = "cubatarium_worldgen_cc0"


def generate(exe: Path, output: Path, name: str, seed: int, generator: str) -> Path:
    report = output / f"{name}.json"
    output.mkdir(parents=True)
    subprocess.run([str(exe), "--console", "--create-world", "--name", name,
                    "--seed", str(seed), "--generator", generator, "--preset", "balanced",
                    "--terrain-backend", "density_3d", "--radius-chunks", "4", "--pack", PACK,
                    "--output", str(output), "--report-json", str(report)],
                   cwd=ROOT, timeout=600, check=True)
    result = json.loads(report.read_text(encoding="utf-8"))
    world = output / name
    expected = {"world_name": name, "seed": seed, "generator": generator,
                "preset": "balanced", "radius_chunks": 4}
    if (result.get("success") is not True or any(result.get(k) != v for k, v in expected.items())
            or result["chunk_files"] != len(list((world / "chunks").glob("*.cchunk")))):
        raise ValueError(f"unexpected create-world report: {result}")
    path = world / "world_data.json"
    payload = fixed_day_payload(path.read_bytes(), 0.25)
    data = json.loads(payload)
    proc = data["procedural"]
    if (data["world_seed"] != seed or proc["generator"] != generator
            or proc["preset"] != "balanced" or proc["terrain_backend"] != "density_3d"
            or proc["caves"] is not True or data["resource_packs"]["primary"] != [PACK]):
        raise ValueError(f"{name}: unexpected procedural settings {proc} or packs {data['resource_packs']}")
    path.write_bytes(payload)
    return world


def archive_candidate(world: Path, output: Path) -> dict:
    archive = output / (world.name + ".zip")
    with zipfile.ZipFile(archive, "x") as bundle:
        for path in sorted(world.rglob("*")):
            if path.is_file():
                # Avoid local timestamps and OS-specific permissions in the ZIP.
                info = zipfile.ZipInfo(path.relative_to(world.parent).as_posix())
                info.create_system = 3
                info.external_attr = 0o100644 << 16
                bundle.writestr(info, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)
    count, size = tree_totals(world)
    return {"archive": archive.name, "archive_sha256": digest(archive),
            "world_fingerprint": world_fingerprint(world), "files": count, "bytes": size}


def run(candidate_dir: Path | None, repeats: int) -> None:
    if candidate_dir:
        candidate_dir.mkdir(parents=True, exist_ok=False)
    records = []
    with tempfile.TemporaryDirectory(prefix="gate-worlds-", dir=ROOT / "build") as directory:
        scratch = Path(directory)
        # Core looks up config.json next to the executable. Never consume a
        # player's installed packs, username, seed or other local preferences.
        exe = scratch / "Cubatarium.exe"
        shutil.copyfile(ROOT / "bin" / exe.name, exe)
        shutil.copyfile(ROOT / "config.json.example", scratch / "config.json")
        for name, seed, generator, role in WORLDS:
            expected = None
            if not candidate_dir:
                record = archive_manifest_entry(DEFAULT_MANIFEST.parent / (name + ".zip"))
                if (record["world"], record["seed"], record["generator"]) != (name, seed, generator):
                    raise ValueError(f"{name}: generation parameters differ from the manifest")
                expected = expected_generated_blocks(record)
                if "generation_change" in record:
                    print(f"{name} generation change: {record['generation_change']['reason']}")
            for attempt in range(repeats):
                world = generate(exe, scratch / f"{name}-{attempt}", name, seed, generator)
                actual = block_fingerprint(world)
                print(f"{name} run {attempt + 1}: {actual}", flush=True)
                if expected is not None and actual != expected:
                    raise ValueError(f"{name}: block fingerprint differs, expected {expected}")
                if attempt == 0:
                    first, expected = world, actual
            if candidate_dir:
                records.append({"world": name, "seed": seed, "generator": generator, "role": role,
                                "block_fingerprint": expected, **archive_candidate(first, candidate_dir)})
    if candidate_dir:
        (candidate_dir / "manifest.json").write_text(json.dumps(
            {"schema": MANIFEST_SCHEMA, "worlds": records}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate-dir", type=Path, help="new directory for review, never overwritten")
    parser.add_argument("--repeats", type=int, default=2)
    args = parser.parse_args()
    if args.repeats < (2 if args.candidate_dir else 1):
        parser.error("generate at least once, twice for new candidates")
    run(args.candidate_dir, args.repeats)
