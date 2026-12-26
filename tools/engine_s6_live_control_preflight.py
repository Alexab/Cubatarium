"""Check the S6.03 live-control route and shader inputs without running Release."""

import argparse
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import subprocess

from engine_hidden_face_native_control import PHASES, SHADER, patched_shader, references
from engine_bound_field_evidence import read_bound_field
import engine_floor_light_binding_control as saved_binding
from engine_s6_historical_light_controls import ZERO_PHASES
from engine_s6_negative_archive import BUILD, load_json, primary_checkout
from engine_zero_blocklight_native_control import PHASES as ZERO_NATIVE_PHASES, TRACE_ENV as ZERO_ENVIRONMENT, zero_shader


ROOT = Path(__file__).resolve().parents[1]
TARGET = "df2d7c2210fb7087f6c15f3f0ad76e73f1bcfe3c"
REPLAY_PARENT = "bc58a96ca19467cf03867cecb2989f72008b4430"
MANIFEST = "docs/streaming/S6_03_LIVE_CONTROL_PREFLIGHT_2026_11_29.json"
WORLD = "World_261"
WORLD_SHA = "820e89c6c84294655a4f38b0abdc009439799e81edbe8d629c2c11fbfe3fee75"
HIDDEN_ARCHIVE = "build/parallel-s6-reference/build/desktop-msvc/s6-03-live-hidden-face-r1"
HIDDEN_ROUTES = (
    "0f806508ce94e0df337749bb8dc1556536b1004c2010dea10828a5851be5cb36",
    "b65cdf203eec1350ea5e7635489a9cb236d4be9ed81785e23fead764e71a427b",
    "6fc29d082572cd41cdbd4dcf402a06944bb8d5ef5f95f4f0d16cb33d3e12901d",
)
ZERO_RECEIPT = "bound-field-zero-shader-control-20261120.json"
ZERO_RECEIPT_SHA = "a4142c6824430126157720b5b2ea6a046fa0014ed965e8a00f7472906cef8a55"
ZERO_HISTORICAL_SCRIPTS = {
    "run_bound_field_zero_shader_control_20261120.py": "2ba1e5adf8e3f6c26310be7f7f37acd9eeeb344f48342bb9dadfc9347a83d4b7",
    "run_bound_shader_variant_native_20261120.py": "c81628dfb5b9215dcb6c772542ec40c39c773cb6cb2f888b082ed33c507f79c7",
}
ZERO_ROUTES = (
    ("77282eb3175798dbede6973d34a1339f3ccbba167e8a102f2b09892d61d09da6",
     "963ec31f17ac687eaa5b9c51a5d4891039e9bc7612cfcca011dd4d8779ec9184"),
    ("840ed7b50881405ec6fa4a8454f4b677f5efce773f88532a32235bcce2155f3b",
     "1c607e3d6c3ff767274fb1f4a5857bd4f0d4712367b3c667944f372133bca4a7"),
)
ZERO_COMMAND = ["--world", WORLD, "--fixture-scene", "dry-rgb-negative-cave",
                "--render-distance", "3", "--sprint", "--fly-seconds", "300", "--process-timeout", "900"]
BASELINE_STABLE = [
    SHADER, "tools/engine_smoke_run.py", "tools/engine_build_provenance.py",
    "tools/release_build_with_provenance.py", "tools/engine_fixture_reference.py",
    "tools/engine_floor_light_reference.py", "tools/engine_rgb_reference.py",
    "tools/engine_smoke_fixtures.py", "tools/flight_sim_run.py",
]


def digest(raw):
    return sha256(raw).hexdigest()


def git_bytes(commit, path):
    return subprocess.check_output(["git", "cat-file", "--filters", f"--path={path}", f"{commit}:{path}"],
                                   cwd=ROOT)


def hidden_inputs(primary, ordinary):
    archive = primary / HIDDEN_ARCHIVE
    scene, rays = references(ROOT)
    route_fields = dict(world_source=WORLD, world_seed=3940561794, source_world_sha256=WORLD_SHA,
                        startup_only=True, normal_shutdown=True, render_distance_override=3,
                        idle_seconds=15, fly_seconds=15, stop_seconds=10, yaw=180, pitch=-25,
                        minimum_chunks=16)
    for phase, expected in zip(PHASES, HIDDEN_ROUTES):
        route = load_json(archive / phase / "route.json", expected)
        command = route["command"]
        if (any(route[k] != v for k, v in route_fields.items()) or "--strict-no-relocation" not in command or
                "--no-hold-forward" not in command or command[command.index("--process-timeout") + 1] != "120"):
            raise ValueError(f"archived hidden-face route changed: {phase}")
    return dict(archive=HIDDEN_ARCHIVE, historical_route_sha256=dict(zip(PHASES, HIDDEN_ROUTES)),
                fixture="dry-rgb-air-border", start=scene["starting_eye"], archived_rays=[
                    dict(pixel=pixel, direction=direction) for pixel, direction in rays.items()
                ], timeout_wall_seconds=120, route=route_fields, phases=PHASES,
                prospective_omission_shader_sha256=digest(patched_shader(ordinary)),
                native_launcher="tools/engine_hidden_face_native_control.py",
                native_leg="UNTESTED")


def zero_inputs(primary, ordinary):
    primary_build = primary / BUILD
    receipt = load_json(primary_build / ZERO_RECEIPT, ZERO_RECEIPT_SHA)
    for name, expected in ZERO_HISTORICAL_SCRIPTS.items():
        if digest((primary_build / name).read_bytes()) != expected:
            raise ValueError(f"archived launcher differs: {name}")
    if (digest(ordinary) != receipt["before_shader_sha256"] or
            digest(zero_shader(ordinary, historical=True)) != receipt["control_shader_sha256"] or
            receipt["exact_shader_restore"] is not True):
        raise ValueError("the target GLSL cannot reproduce the historical native shader bytes")
    runs = {}
    route_fields = dict(world_source=WORLD, source_world_sha256=WORLD_SHA, render_distance_override=3,
                        yaw=180, pitch=-25, minimum_chunks=16, idle_seconds=5, stop_seconds=20,
                        fly_seconds=300, sprint=True)
    for (phase, spec), (route_sha, wrapper_sha) in zip(ZERO_PHASES.items(), ZERO_ROUTES):
        archive = primary_build / spec["name"]
        route = load_json(archive / "route.json", route_sha)
        wrapper = load_json(archive / "wrapper-process-result.json", wrapper_sha)
        command = wrapper["command"]
        args = command[command.index("tools/engine_smoke_run.py") + 1:]
        out_index = args.index("--artifacts")
        if (Path(args[out_index + 1]).resolve() != archive or
                args[:out_index] + args[out_index + 2:] != ZERO_COMMAND or
                any(route[k] != v for k, v in route_fields.items()) or
                "--strict-no-relocation" not in route["command"] or
                any(route["diagnostic_environment"].get(k) != v for k, v in ZERO_ENVIRONMENT.items())):
            raise ValueError(f"archived zero-blocklight route changed: {phase}")
        runs[phase] = dict(archive=f"{BUILD}/{spec['name']}", route_sha256=route_sha,
                           wrapper_sha256=wrapper_sha, wrapper_exit=wrapper["returncode"],
                           rgb_status_checked_faults=spec["counts"])
    return dict(archived_shader_receipt=f"{BUILD}/{ZERO_RECEIPT}", archived_shader_receipt_sha256=ZERO_RECEIPT_SHA,
                archived_launcher_sha256=ZERO_HISTORICAL_SCRIPTS, archived_runs=runs,
                command_options=ZERO_COMMAND, route=route_fields, trace_environment=ZERO_ENVIRONMENT,
                byte_exact_zero_variant_sha256=receipt["control_shader_sha256"],
                native_leg="UNTESTED", runtime_only_lease_hook="IMPLEMENTED",
                native_launcher="tools/engine_zero_blocklight_native_control.py", phases=ZERO_NATIVE_PHASES)


def preflight():
    primary = primary_checkout(ROOT)
    stable = {}
    for path in BASELINE_STABLE:
        target = git_bytes(TARGET, path)
        if target != git_bytes(REPLAY_PARENT, path):
            raise ValueError(f"review the changed target input before staging a new native run: {path}")
        stable[path] = digest(target)
    ordinary = git_bytes(TARGET, SHADER)
    if (ROOT / SHADER).read_bytes() != ordinary:
        raise ValueError("working-copy normal shader differs from the staged target bytes")
    return dict(schema="engine-s6-03-live-control-preflight.v1", offline="PASS",
                integration_target=TARGET, replay_parent=REPLAY_PARENT, common_inputs_sha256=stable,
                ordinary_shader_sha256=digest(ordinary), hidden_face=hidden_inputs(primary, ordinary),
                zero_blocklight=zero_inputs(primary, ordinary), frame_zero=frame_zero_check(primary))


def frame_zero_check(primary):
    reader_path = "tools/engine_bound_field_evidence.py"
    reader = git_bytes(TARGET, reader_path)
    if (ROOT / reader_path).read_bytes() != reader:
        raise ValueError("working-copy field reader differs from the integration target")
    archive = primary / saved_binding.ARCHIVE
    report_path = archive / "flight_sim_report.json"
    report = load_json(report_path, saved_binding.FILES["flight_sim_report.json"])
    _, samples = saved_binding.copy_excerpt(Path(report["perf_jsonl"]))
    row = deepcopy(samples[saved_binding.TARGET][0])
    field = row[saved_binding.FIELD]
    row["frame_epoch"] = field["frame_epoch"] = 0
    if read_bound_field(row) != field:
        raise ValueError("matching frame zero must retain the valid bound field")
    rejected = {}
    for value, reason in ((1, "another frame"), (False, "invalid frame identity"), (None, "invalid frame identity")):
        field["frame_epoch"] = value
        try:
            read_bound_field(row)
        except ValueError as error:
            if reason not in str(error):
                raise
            rejected[str(value)] = str(error)
        else:
            raise ValueError("invalid or foreign frame was accepted at frame zero")
    return dict(status="PASS", reader_sha256=digest(reader),
                source="offline copy of a retained valid GPU receipt", cases_rejected=rejected)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args()
    outcome = preflight()
    payload = json.loads(json.dumps(outcome))
    if args.verify:
        expected = json.loads((ROOT / MANIFEST).read_bytes())
        if payload != expected:
            raise ValueError("staged control dependencies or archive evidence changed")
        print(json.dumps(dict(status="PASS", archived_routes=5, current_native="UNTESTED")))
    else:
        print(json.dumps(payload, indent=2))
