"""Verify or regenerate the immutable inputs used by source-only render tests."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures/render-references"
BUILD = Path("build/desktop-msvc")
REPLAY = BUILD / "s5-modern-pending-replay"
PREPARED = REPLAY / "source-scope-7a6bba0-r2"
SUMMARY = BUILD / "s5-modern-pending-causal-r1/native-r1/captures/modern_pending.material-summary.json"
INSPECTION = REPLAY / "native-current/captures/inspection_0027.png.json"
USERS = Path("bin/worlds/ItemVisualPerfQA/users.json")
# Raw captures are pinned independently of their portable, path-free projections.
RAW = {
    SUMMARY: "31bd3b3b486f7563b135ff7d61bca680d263a8d8d54caa15b2b196a7bd800eda",
    INSPECTION: "7332913cd53d93c97101c7a399ee9a044aa9fb938c1ea0f802edafef60686072",
    PREPARED / "reconstruction.json": "c00b91cf6cc3bdce4a95d5cff6d68966d4778e67a9d073181dc806e06e0c2701",
    USERS: "6e4ccfd58d6cb87efb14d3464325f53468c67bc7b369a6ce5d4ef0c33ebce24b",
}
GIT_FILES = {
    "greedy-961c30149.glsl": "961c30149dfba48a07e87004e8b77259087ecc5a:shaders/fshader_greedy.glsl",
    "greedy-b3c580729.glsl": "b3c58072992be277e3fe8f56c94a9c703311e9c8:shaders/fshader_greedy.glsl",
    "legacy-item.glsl": "36cb5d51a88d89ab18ee9fd38a08765e35d6c5af:shaders/fshader_fp_legacy_item.glsl",
    "rat-ab4ea98df.json": "ab4ea98dfdacce9930a2f9f198f9c859317aff51:models/creatures/rat/creature.json",
}
HASHES = {
    "greedy-961c30149.glsl": "488e2e1a7215c3255090c5cd57d0e9589afd988918e86978f317289b960f4a9a",
    "greedy-b3c580729.glsl": "b2cb8aefc4e5e9795122d0e77193db6d4ed2df12007799422cf8a94182578ea6",
    "legacy-item.glsl": "0b10ae37bda5439d7e69c7a61c102e5137f09454939648162a3ece72489b9733",
    "rat-ab4ea98df.json": "ddf2026fcdfa5e77ff0b51e2ad7af70262d11743a72a87e01469f9828492d9f1",
    "summary.json": "cd9df08c0b3aa7a07e722e6f2c43473182a46750ff9b590a4231d1ad1e799b7d",
    "reconstruction.json": "d77331507be9577cea987b3f8aa40577bda872d39f0afb4050aebdf5a41f58ec",
    "camera.json": "36718f94c9d4bdee6dc14a84a0dab2a19549ea9cd27ac168f4c8cded8fefb1eb",
    "inspection.json": RAW[INSPECTION],
}


def checked(data, expected, name):
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f"{name}: expected SHA-256 {expected}")
    return data


def pinned(path, expected):
    if not path.is_file():
        raise ValueError(f"Missing archived render input {path} (expected SHA-256 {expected}). "
                         "See tests/fixtures/render-references/README.md for preparation.")
    return checked(path.read_bytes(), expected, path)


def fixture(name):
    return pinned(FIXTURES / name, HASHES[name])


def portable_material_inputs():
    """Scope only unit-test paths. Live replays still require the complete original capture."""
    from unittest.mock import patch
    import engine_modern_pending_material_reference as optical

    fixture("inspection.json")
    fixture("reconstruction.json")
    return patch.multiple(optical, SOURCE=ROOT / "models/items/raw_meat",
                          DEFINITION=ROOT / "content/items/raw_meat.json",
                          INSPECTION=FIXTURES / "inspection.json", PREPARED=FIXTURES,
                          RECONSTRUCTION_SHA=HASHES["reconstruction.json"])


def encoded(value):
    return (json.dumps(value, indent=2, sort_keys=True) + "\n").encode()


def regenerate(archive, output):
    # No automatic refresh of the in-tree references, even after verification.
    if output.exists():
        raise ValueError(f"Use a new directory for the candidate inputs: {output}")
    raw = {name: pinned(archive / name, expected) for name, expected in RAW.items()}
    packet = json.loads(raw[SUMMARY])
    for phase in ("pending", "current"):
        packet[phase]["asset_path"] = "bin/models/items/raw_meat/model.gltf"
    scene = json.loads(raw[PREPARED / "reconstruction.json"])
    scene["staged_world"] = "isolated-runtime/worlds/EngineSmoke_S5ModernPendingExact"
    scene["staged_runtime_config"] = "isolated-runtime/config.json"
    # Only the eye coordinates are inputs to either synthetic room.
    eye = json.loads(raw[USERS])["Username"]["position"]
    data = {"camera.json": encoded({"Username": {"position": eye}}), "summary.json": encoded(packet),
            "reconstruction.json": encoded(scene), "inspection.json": raw[INSPECTION]}
    for name, spec in GIT_FILES.items():
        data[name] = subprocess.check_output(["git", "cat-file", "blob", spec], cwd=ROOT)
    # This first control captured Windows checkout bytes, the second captured a Git blob.
    data["greedy-961c30149.glsl"] = data["greedy-961c30149.glsl"].replace(b"\n", b"\r\n")
    for name, expected in HASHES.items():
        checked(data[name], expected, name)
    output.mkdir(parents=True)
    for name, content in data.items():
        (output / name).write_bytes(content)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--verify", action="store_true")
    mode.add_argument("--archive-root", type=Path, help="Checkout containing the original S5 receipts and camera save")
    parser.add_argument("--output", type=Path, help="New candidate directory (requires --archive-root)")
    args = parser.parse_args()
    if bool(args.archive_root) != bool(args.output):
        parser.error("--archive-root and --output must be supplied together")
    try:
        if args.verify:
            for name in HASHES:
                fixture(name)
        else:
            regenerate(args.archive_root, args.output)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Render input validation failed: {error}\n")
    print(f"Verified {len(HASHES)} archived render inputs.")


if __name__ == "__main__":
    main()
