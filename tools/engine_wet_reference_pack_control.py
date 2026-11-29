"""Replay a sealed wet-near capture with one well-formed corrupted reference texture."""
import argparse
from contextlib import contextmanager
from copy import deepcopy
import importlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from engine_build_provenance import file_hash
from engine_rgb_reference import constant_png
from engine_s6_negative_archive import load_json, primary_checkout, scratch_build


ARCHIVE = "build/desktop-msvc/s6-fixed-wet-near-native-20261128-r1"
BASELINE = "scoped-wet-near-replay-afca49071.json"
BASELINE_SHA256 = "52ac922f944d8ba78b4c60dc7495e0d3b816c3cf8000babb55006d7aa67e02eb"
TEXTURE = "textures/blocks/wet_near_floor.png"
MATERIAL_MARKER = "[RgbReferenceMaterial] "
VERIFIER_REVISION = "120ec3b10858e2da0d842dbf40f5ac917adcc56c"
VERIFIER_MODULES = {
    "engine_wet_fog_capture": "114140711dc93b361e88446daf2ee40a4154ce86beff3fcac242e861c21ad424",
    "engine_transparency_capture": "9749f4e0d012f1c751848dc1086fb4a39856d565342733461d42122c118b0992",
    "engine_wet_rgb_reference": "45ba14e3b4d70d640f9edfbc12c9d1863beb8018af8bd476f9d043dbc5782525",
}


@contextmanager
def archived_verifier(root):
    """Use the archived reducer in scratch without adding its optical code to this branch."""
    if any(name in sys.modules for name in VERIFIER_MODULES):
        raise ValueError("an unsealed optical verifier is already loaded")
    with tempfile.TemporaryDirectory(prefix="s6-03-old-verifier-", dir=scratch_build(root)) as scratch:
        for name, expected in VERIFIER_MODULES.items():
            payload = subprocess.check_output(["git", "show", f"{VERIFIER_REVISION}:tools/{name}.py"], cwd=root)
            location = Path(scratch) / f"{name}.py"
            location.write_bytes(payload)
            if file_hash(location) != expected:
                raise ValueError(f"archived verifier source differs: {name}")
        sys.path.insert(0, scratch)
        try:
            yield importlib.import_module("engine_wet_fog_capture")
        finally:
            sys.path.remove(scratch)
            for name in VERIFIER_MODULES:
                sys.modules.pop(name, None)


def copy_inputs(source, destination, names):
    for name in names:
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / name, target)


def rebase_world_folder(source_log, copied_log, old_world, copied_world):
    """Change only the copied atlas records' logistical world locator."""
    count = 0
    with (
        source_log.open(encoding="utf-8", errors="replace") as input_stream,
        copied_log.open("w", encoding="utf-8", newline="\n") as output_stream,
    ):
        for line in input_stream:
            prefix, marker, payload = line.partition(MATERIAL_MARKER)
            if marker:
                observation = json.loads(payload)
                if Path(observation["world_folder"]).resolve() == old_world:
                    observation["world_folder"] = str(copied_world)
                    line = prefix + marker + json.dumps(observation, separators=(",", ":")) + "\n"
                    count += 1
            output_stream.write(line)
    if count == 0:
        raise ValueError("the copied atlas log has no native observations from the sealed world")
    return count


def replay(root):
    historical = primary_checkout(root) / "build/parallel-s6-reference"
    with archived_verifier(root) as verifier:
        return replay_control(root, historical, verifier)


def replay_control(root, historical, verifier):
    archive = historical / ARCHIVE
    baseline = load_json(archive / BASELINE, BASELINE_SHA256)
    files = baseline["sha256"]
    if any(file_hash(archive / name) != expected for name, expected in files.items()):
        raise ValueError("the retained wet-near capture differs from the sealed positive replay")
    scene = json.loads((archive / "fixture.json").read_bytes())
    report = json.loads((archive / "flight_sim_report.json").read_bytes())
    perf = Path(report["perf_jsonl"]).resolve()
    log, = (archive / "logs").glob("*.log.INFO.*")
    if perf.parent != archive / "logs" or perf.relative_to(archive).as_posix() not in files:
        raise ValueError("performance trace belongs to a different native capture")
    bot = archive / "diagnostic_bot.jsonl"

    def evaluate(fixture, source_log):
        return json.loads(json.dumps(verifier.evaluate_native(fixture, perf, [source_log], bot, flight_report=report)))

    original = evaluate(scene, log)
    if original != baseline["replay"] or original["status"] != "PASS" or original["distinct_frames"] != 136:
        raise ValueError("the native positive wet-near verdict did not reproduce")
    plan = scene["wet_near_reference"]
    source_world = Path(plan["world_path"]).resolve()
    runtime = (historical / "bin").resolve()
    if source_world.parent != runtime / "worlds" or not source_world.name.startswith("EngineSmoke_"):
        raise ValueError("the retained world does not belong to the isolated run")
    source_packs = runtime / "resource_packs"
    overlay = source_packs / plan["pack"]
    texture = overlay / TEXTURE
    original_texture = texture.read_bytes()
    if original_texture != constant_png(verifier.FLOOR_RGBA):
        raise ValueError("the retained authored floor texture differs")
    changed_rgba = [verifier.FLOOR_RGBA[0] + 1, *verifier.FLOOR_RGBA[1:]]
    changed_texture = constant_png(changed_rgba)
    own_build = scratch_build(root)

    with tempfile.TemporaryDirectory(prefix="s6-03-wet-reference-", dir=own_build) as scratch_name:
        scratch = Path(scratch_name).resolve()
        if scratch.parent != own_build:
            raise ValueError("the scratch path escapes the isolated build")
        copied_world = scratch / "worlds" / source_world.name
        texture_pack = scratch / "resource_packs" / plan["pack"]
        copy_inputs(source_world, copied_world, ["world_data.json", *(f"chunks/{name}" for name in plan["frame_sha256"])])
        copy_inputs(overlay, texture_pack, plan["files_sha256"])
        copy_inputs(source_packs / verifier.PRIMARY / "blocks", scratch / "resource_packs" / verifier.PRIMARY / "blocks",
                    plan["source_material_sha256"])
        copied_log = scratch / log.name
        rebased_records = rebase_world_folder(log, copied_log, source_world, copied_world)
        copied_scene = deepcopy(scene)
        copied_plan = copied_scene["wet_near_reference"]
        copied_plan["world_path"] = str(copied_world)
        if evaluate(copied_scene, copied_log) != original:
            raise ValueError("the untouched isolated copy differs from the real positive replay")

        copied_texture = texture_pack / TEXTURE
        if copied_texture.samefile(texture):
            raise ValueError("copied reference texture aliases the retained source")
        copied_texture.write_bytes(changed_texture)
        changed_sha = file_hash(copied_texture)
        copied_plan["files_sha256"][TEXTURE] = changed_sha
        copied_hashes = {file.relative_to(texture_pack).as_posix(): file_hash(file)
                         for file in texture_pack.rglob("*") if file.is_file()}
        if copied_hashes != copied_plan["files_sha256"] or changed_sha == plan["files_sha256"][TEXTURE]:
            raise ValueError("the changed reference texture must agree with the copied manifest")
        failed = evaluate(copied_scene, copied_log)
        if failed["status"] != "FAIL" or failed["reason"] != "wet_near_material_pack_changed":
            raise ValueError(f"the production reader missed the authored reference fault: {failed}")

        copied_texture.write_bytes(original_texture)
        copied_plan["files_sha256"][TEXTURE] = plan["files_sha256"][TEXTURE]
        restored = evaluate(copied_scene, copied_log)
        if restored != original:
            raise ValueError("the restored reference did not reproduce the positive verdict")

    if (file_hash(texture) != plan["files_sha256"][TEXTURE] or
            any(file_hash(archive / name) != expected for name, expected in files.items()) or
            evaluate(scene, log) != original):
        raise ValueError("the retained source or positive verdict changed during replay")
    return dict(schema="engine-s6-wet-reference-pack-negative.v1", status="PASS", archive=ARCHIVE,
                original_replay=original, isolated_positive_equal=True, fault=failed,
                replacement_reference_rgba=changed_rgba, original_reference_rgba=verifier.FLOOR_RGBA,
                texture=TEXTURE, reference_sha256_before=plan["files_sha256"][TEXTURE],
                reference_sha256_fault=changed_sha, copied_pack_manifest_consistent_during_fault=True,
                restored_replay_equal=True, original_replay_after_control_equal=True,
                retained_archive_hashes_unchanged=len(files), copied_atlas_world_locator_rebases=rebased_records)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    print(json.dumps(replay(Path(__file__).resolve().parents[1]), indent=2))
