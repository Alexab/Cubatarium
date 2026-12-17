"""Recheck the retained S6.03 zero-blocklight and stale-removal controls."""

from hashlib import sha256
import json
from pathlib import Path
import re

from engine_air_field_identity_control import FIXTURE, FIXTURE_SHA256
from engine_build_provenance import file_hash
from engine_floor_light_reference import evaluate as evaluate_field
from engine_rgb_reference import evaluate as evaluate_rgb
from engine_s6_negative_archive import BUILD, load_json, primary_checkout
from engine_source_camera_reference import evaluate as evaluate_camera, evaluate_records


ZERO_ASSESSMENT = ("native-bound-field-rgb-causal-assessment-20261120.json",
                   "9294a2d6379efbef83a76080ff0375abe757618792fc6ef1e736b1d7ce16eb2c")
STALE_ASSESSMENT = ("source-removal-assessment-20261120.json",
                    "384603c29fc3208d767c4b4faf6e8a8f2ba4aa117de9ceaa0866db274ff2435a")
STALE_ARCHIVE = "engine-air-source-removal-20261120-native"
STALE_LOG_SHA = "b5638b89004de3b6845313947f9b1069a30ab3c0212c07335e6b36e24deb7069"
STALE_INPUTS = {
    "bot-route.json": "075bcae6b9221c416536c5bd9899c72f93824b5f75f208bd6243c841b7de58de",
    "flight_sim_report.json": "6797d553a2db7a88d0a2655e248a8f4532f844466319a0b04921185b0c44e8b3",
    "world-actions.json": "088ead5983e91dd8df1f810af1f4cc6bb7c8f10dbd80e77f954c5a5e49cd22a9",
    "world-actions-evidence.json": "c027a28f4b2bcc19a8be58c1615558ac749a4e75dee483ac90ec047a71f85ee1",
}
ZERO_PHASES = {
    "zero_shader_control": {
        "name": "engine-bound-positive-rgb-zero-shader-20261120-native",
        "counts": ("FAIL", 2842, 2779),
        "logs": "03a02b9deddce4ab4ceb6bd806d94d12854b4cae5573a09d57a660d9741c0d9a",
        "perf": "475b1164f437f63d76c06fe0f280e01e8e3b3077438cca372e7b6a472df06837",
        "files": {
            "fixture.json": "dbec79e4316da9e279cb956a47b70fc000469177226bc8e8f1057c46798ae537",
            "flight_sim_report.json": "2f4838f0b7556535473943bcf34be3c5dcaf98e2e124a5eb9401384dceb76e74",
            "fixture-floor-light-reference.json": "f2f0b4833115c2c837ab9a1e7e32258734418c6a83a1f42a666974cf32403c58",
            "fixture-floor-rgb-reference.json": "bed3bbdd0d73215d4216034e0855de4664e602339ad00029f3178ff97889d87e",
        },
    },
    "restored_normal": {
        "name": "engine-bound-positive-floor-rgb-restored-20261120-native",
        "counts": ("PASS", 2974, 0),
        "logs": "c7df5d664038d3f830ab65230bd1d802d630dcda9cf4c7d8f401cb5dc3550407",
        "perf": "54c1b28054e1a1f76f2f95c78b2ccbd0c26b0732df6a9b8a84d54ed79e6ecd7a",
        "files": {
            "fixture.json": "bd2b0c3d87b6b0d7ae1f679f4a0a1d538b93acf90a9fcb2d0e20b220de040646",
            "flight_sim_report.json": "d77c537f5aaf1b14dde771ba45c0d54574e19208210330deb5db3593a53d7c73",
            "fixture-floor-light-reference.json": "32d9ad9c18a695fb3322182758934a021879b614e5e2871f83e7fa425d4b95aa",
            "fixture-floor-rgb-reference.json": "56a4d67a2201d72b8af74c62b8ff943340b06bcd104d5175a399a81e433bd291",
        },
    },
}


def info_logs(archive, expected):
    logs = sorted((archive / "logs").glob("*.log.INFO.*"))
    raw = {p.name: file_hash(p) for p in logs}
    if sha256(json.dumps(raw, sort_keys=True).encode()).hexdigest() != expected:
        raise ValueError(f"INFO logs differ from the retained input: {archive.name}")
    return logs, raw


def zero_blocklight(primary_build):
    assessment_name, assessment_sha = ZERO_ASSESSMENT
    assessment = load_json(primary_build / assessment_name, assessment_sha)
    control = assessment["shader_control"]
    original = control["before_shader_sha256"]
    if (control["expected_rejection_verified"] is not True or control["exact_shader_restore"] is not True or
            control["control_shader_sha256"] == original or set(control["restored_shader_sha256"].values()) != {original}):
        raise ValueError("the archived native shader change or its byte restoration is absent")
    results = {}
    for name, spec in ZERO_PHASES.items():
        archive = primary_build / spec["name"]
        inputs = {k: load_json(archive / k, digest) for k, digest in spec["files"].items()}
        perf = Path(inputs["flight_sim_report.json"]["perf_jsonl"]).resolve()
        if perf.parent != (archive / "logs").resolve() or file_hash(perf) != spec["perf"]:
            raise ValueError("the sealed opaque RGB trace belongs to a different run")
        logs, log_hashes = info_logs(archive, spec["logs"])
        scene = inputs["fixture.json"]
        field, rgb = evaluate_field(scene, perf), evaluate_rgb(scene, perf, logs)
        if ((rgb["status"], rgb["checked"], rgb["faults"]) != spec["counts"] or
                rgb != inputs["fixture-floor-rgb-reference.json"] or
                field != inputs["fixture-floor-light-reference.json"] or
                field["status"] != "PASS" or field["checked"] != rgb["checked"]):
            raise ValueError("the production field/RGB pair did not reproduce")
        results[name] = dict(build=assessment["cases"][name]["built_source_commit"], archive=spec["name"],
                             perf_sha256=spec["perf"], info_sha256=log_hashes, field=field, rgb=rgb)
    return dict(status="PASS", assessment_sha256=assessment_sha, shader_original_sha256=original,
                shader_zero_variant_sha256=control["control_shader_sha256"], native_phases=results)


def stale_removal(primary):
    primary_build = primary / BUILD
    assessment_name, assessment_sha = STALE_ASSESSMENT
    assessment = load_json(primary_build / assessment_name, assessment_sha)
    archive = primary_build / STALE_ARCHIVE
    inputs = {k: load_json(archive / k, digest) for k, digest in STALE_INPUTS.items()}
    scene = load_json(primary / FIXTURE, FIXTURE_SHA256)
    logs, log_hashes = info_logs(archive, STALE_LOG_SHA)
    material = inputs["world-actions-evidence.json"]
    disk = material["cells"][0]["disk"]
    if file_hash(disk["path"]) != disk["sha256"] or disk["id"] != 0:
        raise ValueError("the retained source-removal material on disk differs")
    extra_emitters = ((22, -49, 51),)
    baseline = json.loads(json.dumps(evaluate_camera(scene, archive, initial_extra_emitters=extra_emitters)))
    if (baseline != assessment["native_results"][STALE_ARCHIVE]["reference"] or
            baseline["status"] != "PASS" or baseline["expected_paints"] != 7176):
        raise ValueError("the original native post-removal trace did not reproduce")
    lines = []
    for log in logs:
        with log.open(encoding="utf-8", errors="replace") as stream:
            lines.extend(line for line in stream if "[CameraLightSample]" in line or "[FirstWorldFrameWitness]" in line)
    indices = [i for i, line in enumerate(lines)
               if "[CameraLightSample] world_epoch=4 frame_epoch=66 cell=(22,-47,51) " in line]
    target, = indices
    original = lines[target]
    changed, replaced = re.subn(r"\bblock_light=11(?=\s|$)", "block_light=13", original)
    if replaced != 1 or " ready=1 " not in original:
        raise ValueError("the fixed post-removal paint is no longer the ready light 11 sample")

    def evaluate_copy():
        reduced = evaluate_records(scene, lines, inputs["world-actions.json"],
                                   inputs["bot-route.json"]["world_actions"], material,
                                   expected_frames=inputs["flight_sim_report.json"]["ingame_frames"],
                                   initial_extra_emitters=extra_emitters)
        return json.loads(json.dumps(reduced))

    if evaluate_copy() != baseline:
        raise ValueError("the unmodified camera and first-paint excerpt differs from the native result")
    try:
        lines[target] = changed
        negative = evaluate_copy()
    finally:
        lines[target] = original
    restored = evaluate_copy()
    if (negative != assessment["negative_trace_controls"]["stale_removed_source"]["verdict"] or
            negative["status"] != "FAIL" or negative["faults"] != 1 or restored != baseline):
        raise ValueError("the stale sample did not reproduce its historical FAIL and restored PASS")
    return dict(status="PASS", assessment_sha256=assessment_sha, native_build=assessment["source_commit"],
                archive=STALE_ARCHIVE, archive_info_sha256=log_hashes, baseline=baseline,
                stale=negative, restored=restored, changed_rows=1)


if __name__ == "__main__":
    primary = primary_checkout(Path(__file__).resolve().parents[1])
    print(json.dumps(dict(zero_blocklight=zero_blocklight(primary / BUILD),
                          stale_removal=stale_removal(primary)), indent=2))
