"""Replay one missing opaque framebuffer hit in retained native cave depth evidence."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import tempfile

from engine_build_provenance import file_hash
from engine_fixture_reference import evaluate, expected_surface_section, near_cave_surface
from engine_s6_negative_archive import load_json, primary_checkout, scratch_build


BUILD = "build/desktop-msvc"
ARCHIVE = f"{BUILD}/engine-positive-air-border-depth-owner-20261120-native"
DEPTH = "renderer_pixel_opaque_hit_distance"
TRACE = "logs/perf_20261120-033459_18896.jsonl"
FILES = {
    "fixture.json": "d280fd20dba375780a8904813878bfc03bd8ca65b08ae9459dcbaedd30e5a25f",
    "fixture-depth-reference.json": "37b83914115b4480b671a67ebd2355ccc98af6485cc8876c5a8c0a46c94cc2bd",
    "flight_sim_report.json": "18a424b6d5b7d542278c5d808004b2aa3a1ad9b9fe6b6437d233ad1e4aa97d7b",
    TRACE: "6eeb56cbd041bf955a1e5fda53f7363ec5c622abce99c944df894a08380992c9",
}
EPOCHS = (5040, 4980, 4920)
TARGET = (5040, 5040, 1248, 675)
DONOR = (3540, 3540, 544, 405)


def identity(row):
    return (row["frame_epoch"], row["renderer_pixel_probe_id"], row["renderer_pixel_x"], row["renderer_pixel_y"])


def inputs(perf):
    samples = {}
    lines = []
    with perf.open("rb") as stream:
        for line in stream:
            if b'"renderer_pixel_probe"' not in line:
                continue
            row = json.loads(line)
            if row.get("kind") != "renderer_pixel_probe":
                continue
            if row["frame_epoch"] in EPOCHS:
                lines.append(line)
            key = identity(row)
            if key in (TARGET, DONOR):
                if key in samples:
                    raise ValueError("duplicate native target or no-hit observation")
                samples[key] = row, line
    if len(lines) != 480 or samples.keys() != {TARGET, DONOR}:
        raise ValueError("the retained native excerpt differs from the fixed control")
    return b"".join(lines), samples


def replay(root):
    archive = primary_checkout(root) / ARCHIVE
    scene = load_json(archive / "fixture.json", FILES["fixture.json"])
    cached_name = "fixture-depth-reference.json"
    cached = load_json(archive / cached_name, FILES[cached_name])
    report = load_json(archive / "flight_sim_report.json", FILES["flight_sim_report.json"])
    perf = (archive / TRACE).resolve()
    if perf != Path(report["perf_jsonl"]).resolve() or file_hash(perf) != FILES[TRACE]:
        raise ValueError("the original depth trace does not belong to the sealed native archive")
    full = evaluate(scene, perf)
    if full != cached or full["status"] != "PASS" or full["checked"] != 12466:
        raise ValueError("the production verifier did not reproduce the original native depth verdict")

    original, samples = inputs(perf)
    row, original_line = samples[TARGET]
    donor, _ = samples[DONOR]
    origin = [row["renderer_pixel_ray_origin_" + axis] for axis in "xyz"]
    direction = [row["renderer_pixel_ray_direction_" + axis] for axis in "xyz"]
    expected = near_cave_surface(scene, origin, direction)
    if (expected is None or row[DEPTH] != 19.9596 or donor[DEPTH] != -1 or
            row["renderer_pixel_opaque_vertex_light_face_index"] != 4 or
            row["renderer_pixel_opaque_surface_valid"] != 1 or row["renderer_pixel_opaque_draw_ready"] != 1 or
            abs(row[DEPTH] - expected) > .05 + expected * .001 or
            abs(origin[1] + expected * direction[1] - scene["cave_bounds"]["floor"]) > 1e-6):
        raise ValueError("the target must be a witnessed floor face with a native no-hit value available")
    section = expected_surface_section(scene, origin, direction, expected)
    fault_line, count = re.subn(rb'("renderer_pixel_opaque_hit_distance"\s*:\s*)19\.9596(?=\s*[,}])',
                               rb"\g<1>-1", original_line)
    if count != 1 or original.count(original_line) != 1 or json.loads(fault_line) != {**row, DEPTH: donor[DEPTH]}:
        raise ValueError("the replay fault must change only the target's measured opaque depth")
    faulty = original.replace(original_line, fault_line, 1)
    own_build = scratch_build(root)
    with tempfile.TemporaryDirectory(prefix="s6-03-hidden-face-", dir=own_build) as scratch_name:
        scratch = Path(scratch_name).resolve()
        if scratch.parent != own_build:
            raise ValueError("the scratch path escapes the isolated build")
        trace = scratch / "depth-paints.jsonl"
        trace.write_bytes(original)
        positive = evaluate(scene, trace)
        if positive["status"] != "PASS" or positive["checked"] != 480 or positive["frame_epochs"] != 3:
            raise ValueError("the fixed native copy lacks positive opaque depth coverage")
        try:
            trace.write_bytes(faulty)
            negative = evaluate(scene, trace)
        finally:
            trace.write_bytes(original)
        expected_example = dict(frame_epoch=TARGET[0], origin=origin, direction=direction,
                                expected=expected, framebuffer_distance=-1)
        if (negative["status"] != "FAIL" or negative["faults"] != 1 or negative["checked"] != positive["checked"] or
                negative["skipped_unscoped_or_occluded"] != positive["skipped_unscoped_or_occluded"] or
                negative["examples"] != [expected_example]):
            raise ValueError(f"the controlled missing framebuffer hit was not detected: {negative}")
        attributed, = negative["fault_attribution"]["sections"]
        if attributed["coord"] != list(section) or attributed["voxel_matches_reference"] != 1:
            raise ValueError("native voxel evidence does not independently locate the expected face")
        restored = evaluate(scene, trace)
        if restored != positive or trace.read_bytes() != original:
            raise ValueError("the restored copy does not reproduce the native positive")
    if any(file_hash(archive / name) != digest for name, digest in FILES.items()):
        raise ValueError("a retained historical depth input changed during replay")
    return dict(schema="engine-s6-03-hidden-face-depth-negative.v1", status="PASS",
                source_archive=ARCHIVE, source_sha256=FILES, full_positive=full,
                copied_epochs=EPOCHS, positive=positive, negative=negative, restored=restored,
                target=TARGET, source_of_no_hit_value=DONOR, changed_rows=1, changed_field=DEPTH,
                original_hit_distance=row[DEPTH], fault_hit_distance=donor[DEPTH],
                original_excerpt_sha256=sha256(original).hexdigest(), fault_excerpt_sha256=sha256(faulty).hexdigest(),
                restored_excerpt_sha256=sha256(original).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    print(json.dumps(replay(Path(__file__).resolve().parents[1]), indent=2))
