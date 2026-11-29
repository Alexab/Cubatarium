"""Replay one archived ready AIR paint with its canonical field identity absent."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import shutil
import tempfile

from engine_build_provenance import file_hash
from engine_source_camera_reference import evaluate
from engine_s6_negative_archive import load_json, primary_checkout, scratch_build


BUILD = "build/desktop-msvc"
ARCHIVE = f"{BUILD}/engine-air-source-removal-cold-restored-20261120-native"
FIXTURE = f"{BUILD}/engine-positive-air-border-depth-owner-20261120-native/fixture.json"
FIXTURE_SHA256 = "d280fd20dba375780a8904813878bfc03bd8ca65b08ae9459dcbaedd30e5a25f"
INPUTS = {
    "source-camera-reference.json": "b1b78c80d17ba0177b3c541a2d49ad6d6ca9a8d6a2384cb31a32ebc0350603ff",
    "world-actions-evidence.json": "13351ac919760d197a6ed9694d24be064d1b525940ad12ba6647f21f6fb3f26d",
    "flight_sim_report.json": "e03e950412e5150add487a4189cb8b4ce907c73a395ad19291b13d54c488665d",
    "bot-route.json": "876faabb54e6ebe6621646131395c8643fe6b4e2e9c83d859bc32103939a2174",
    "world-actions.json": "29c604996bb38a20710d8c964c3d44b02d332238e4d68463095ac7418aea1a54",
    "logs/Cubatarium.exe.RYZEN7-5825U.User.log.INFO.20261120-051911.6448": "65f51fe5639336cef56851633074fa3470402087a9b78521d0123dc1f7ae7035",
    "logs/Cubatarium.exe.RYZEN7-5825U.User.log.INFO.20261120-052038.6448": "300cd27009812ff0e343dc8211be6b8e969ead4d792c05f771a501422cc3ce7d",
    "logs/Cubatarium.exe.RYZEN7-5825U.User.log.INFO.20261120-052048.6448": "91dc17d39d6e122f09448ae2b082317c889e4c44cb97b03abae9f321f0c4cd66",
    "logs/Cubatarium.exe.RYZEN7-5825U.User.log.INFO.20261120-052056.6448": "f1ce199a3a3b6a410867ab142a510416cd346d4717e194c50ea4e267742bfdbf",
}
CAMERA = b"[CameraLightSample]"
FIRST_PAINT = b"[FirstWorldFrameWitness]"
TARGET = dict(world_epoch=b"4", frame_epoch=b"65", cell=b"(22,-47,51)", physical=b"1", resident=b"0",
              ready=b"1", sky=b"0", block_light=b"11", field_incarnation=b"11")


def camera_stream(archive):
    logs = sorted((archive / "logs").glob("*.log.INFO.*"))
    if {log.relative_to(archive).as_posix() for log in logs} != {name for name in INPUTS if name.startswith("logs/")}:
        raise ValueError("retained native INFO log inventory differs")
    lines, target_rows = [], []
    for log in logs:
        with log.open("rb") as stream:
            for line in stream:
                if CAMERA not in line and FIRST_PAINT not in line:
                    continue
                lines.append(line)
                if CAMERA not in line:
                    continue
                fields = dict(re.findall(rb"\b(\w+)=([^\s]+)", line))
                if all(fields.get(name.encode("ascii")) == value for name, value in TARGET.items()):
                    target_rows.append(line)
    if len(target_rows) != 1 or sum(CAMERA in line for line in lines) != 1100:
        raise ValueError("retained camera stream differs from the sealed positive paints")
    target = target_rows[0]
    fault, replaced = re.subn(rb"\bfield_incarnation=11(?=\s|$)", b"field_incarnation=0", target)
    if replaced != 1:
        raise ValueError("exactly one native field identity must change")
    return b"".join(lines), target, fault


def replay(root):
    primary = primary_checkout(root)
    archive = primary / ARCHIVE
    fixture = primary / FIXTURE
    scene = load_json(fixture, FIXTURE_SHA256)
    before = {archive / name: digest for name, digest in INPUTS.items()}
    material = load_json(archive / "world-actions-evidence.json", INPUTS["world-actions-evidence.json"])
    disk = material["cells"][0]["disk"]
    before.update({fixture: FIXTURE_SHA256, Path(disk["path"]): disk["sha256"]})
    if any(file_hash(path) != digest for path, digest in before.items()):
        raise ValueError("the retained cold AIR inputs differ from the sealed capture")
    cached = load_json(archive / "source-camera-reference.json", INPUTS["source-camera-reference.json"])

    def observe(folder):
        return json.loads(json.dumps(evaluate(scene, folder)))

    positive = observe(archive)
    if positive != cached or positive["status"] != "PASS" or positive["observed_paints"] != 1100:
        raise ValueError("the production verifier did not reproduce the native cold AIR positive")
    stream, target, fault = camera_stream(archive)
    if stream.count(target) != 1:
        raise ValueError("the replacement would affect more than one camera paint")
    faulty_stream = stream.replace(target, fault, 1)
    own_build = scratch_build(root)
    with tempfile.TemporaryDirectory(prefix="s6-03-air-field-", dir=own_build) as scratch_name:
        scratch = Path(scratch_name).resolve()
        if scratch.parent != own_build:
            raise ValueError("the scratch path escapes the isolated build")
        for name in ("bot-route.json", "world-actions.json", "flight_sim_report.json"):
            shutil.copyfile(archive / name, scratch / name)
        trace = scratch / "logs" / "Cubatarium.log.INFO.camera"
        trace.parent.mkdir()
        trace.write_bytes(stream)
        if observe(scratch) != positive:
            raise ValueError("the copied camera stream does not reproduce the entire native verdict")
        try:
            trace.write_bytes(faulty_stream)
            negative = observe(scratch)
        finally:
            trace.write_bytes(stream)
        expected_example = dict(frame=65, cell=[22, -47, 51], expected=11, actual=11, sky=0)
        if (negative["status"] != "FAIL" or negative["faults"] != 1 or negative["missing_coverage"] or
                negative["observed_paints"] != 1100 or negative["counts"].get("after_ready") != 1100 or
                negative["examples"] != [expected_example]):
            raise ValueError(f"the production verifier missed the ready AIR identity fault: {negative}")
        restored = observe(scratch)
        if trace.read_bytes() != stream or restored != positive:
            raise ValueError("the restored camera stream does not reproduce the native positive verdict")
    if any(file_hash(path) != digest for path, digest in before.items()):
        raise ValueError("a retained historical input changed during the isolated replay")
    return dict(schema="engine-s6-03-ready-air-field-identity-negative.v1", status="PASS",
                source_archive=ARCHIVE, source_scene=FIXTURE, positive=positive, negative=negative, restored=restored,
                changed_records=1, changed_fields=["field_incarnation"], previous_identity=11, faulty_identity=0,
                copied_stream_sha256=sha256(stream).hexdigest(), fault_stream_sha256=sha256(faulty_stream).hexdigest(),
                restored_stream_sha256=sha256(stream).hexdigest(), retained_inputs_sha256_unchanged=len(before),
                source_inputs_sha256=INPUTS, fixture_sha256=FIXTURE_SHA256, retained_disk_sha256=disk["sha256"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    print(json.dumps(replay(Path(__file__).resolve().parents[1]), indent=2))
