"""Generate candidate control bindings. No renderer is started by this reader."""
import inspect
import json
from pathlib import Path
import sys
import tempfile

D = Path(__file__).resolve().parents[1]
ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import engine_hidden_face_native_control as hidden
import engine_zero_blocklight_native_control as zero
import engine_smoke_run as smoke
from engine_s6_shader_overlay import digest

ARCHIVE = {"stale-removal":"stale_removal", "air-without-field":"air_without_field",
           "wrong-binding":"incorrect_light_binding", "corrupt-reference":"damaged_visual_reference"}


def verified(record):
    path = Path(record["path"])
    assert smoke.digest(path) == record["sha256"]
    return path


def test_overlay(raw, parent):
    with tempfile.TemporaryDirectory(dir=parent) as temp:
        root = Path(temp)
        for directory in (root,root/"bin"):
            path = directory/hidden.SHADER
            path.parent.mkdir(parents=True,exist_ok=True)
            path.write_bytes(raw)
        variant = hidden.patched_shader(raw)
        assert variant != raw
        checks = {}
        for label in (*hidden.PHASES,"interrupted"):
            phase = "omission" if label == "interrupted" else label
            expected = variant if phase == "omission" else raw
            folder = root/label
            folder.mkdir()
            try:
                with hidden.shader_overlay(root,root/"bin",folder,phase):
                    assert path.read_bytes() == expected
                    if label == "interrupted":
                        raise InterruptedError("exercise rollback")
            except InterruptedError:
                assert label == "interrupted"
            receipt = json.loads((folder/"hidden-face-shader.json").read_bytes())
            assert receipt == dict(phase=phase, source=digest(raw), installed=digest(expected),
                                   before_rollback=digest(expected), restored=digest(raw),
                                   tracked_after=digest(raw))
            assert path.read_bytes() == raw
            checks[label] = receipt
        return checks


def hidden_options(row, phase):
    assert row["route"]["scene"] == hidden.SCENE and tuple(row["pose"]["position"]) == hidden.POSE
    args = dict(world=hidden.WORLD, artifacts="$RUN/"+row["id"]+"/"+phase,
                fixture_scene=hidden.SCENE, render_distance=3, startup_only=True,
                normal_shutdown=True, idle_seconds=15, fly_seconds=15, stop_seconds=10,
                process_timeout=row["functional_timeout_seconds"], force_cpu_backends=True,
                yaw=row["pose"]["yaw"], pitch=row["pose"]["pitch"], hidden_face_phase=phase)
    inspect.signature(smoke.run).bind(**args)
    return args


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = json.loads((D/"S6_V01_LAUNCH_R14_2026_12_16.json").read_bytes())
    common = json.loads(verified(spec["common"]).read_bytes())
    matrix = json.loads(verified(spec["matrix"]).read_bytes())
    runner = verified(spec["runner"]).read_text(encoding="utf8")
    raw = verified(spec["shader"]).read_bytes()
    checks = test_overlay(raw, spec["artifacts"])
    archive = common["existing_archive_controls"]
    rows = [r for r in matrix["rows"] if r["id"].startswith("negative-")]
    assert [r["id"] for r in rows] == spec["cases"] and len(rows)==6
    result = {}
    for row in rows:
        fault = row["route"]["fault"]
        assert row["id"] == "negative-"+fault and row["route"]["one_fault_at_a_time"]
        assert row["backend_profile"] == "desktop-cpu-full-direct"
        assert row["phases"] == ["healthy","one-fault","exact-restored"]
        assert row["expected_components"]["process_or_route_FAILURE_is_not_a_successful_control"]
        item = {key:row[key] for key in ("route","pose","backend_profile","functional_timeout_seconds",
                                          "expected_components","required_artifacts")}
        result[row["id"]] = item
        item["phases"] = dict.fromkeys(row["phases"])
        item["live"] = "UNTESTED"
        if fault == "hidden-face":
            item["phases"] = {key:hidden_options(row,phase) for key,phase in zip(row["phases"],hidden.PHASES)}
            item.update(api="tools/engine_smoke_run.py::run", shader_checks=checks,
                        remaining="Isolated run, actual CPU direct witness, depth and unrelated property checks")
        elif fault == "zero-blocklight":
            assert zero.SCENE != row["route"]["scene"] and zero.ORDINARY_SHA == digest(raw)
            assert "or force_cpu_backends or world_actions is not None" in runner
            variant = zero.zero_shader(raw)
            assert digest(variant) == spec["zero_variant"]
            assert variant.replace(zero.ZERO_WRITE,b"",1) == raw
            assert variant.index(zero.BOUND_FETCH) < variant.index(zero.ZERO_WRITE) < variant.index(b"float blockLit =")
            item.update(historical_scene=zero.SCENE, historical_sha=zero.HISTORICAL_ORDINARY_SHA,
                        current_sha=digest(raw), variant=digest(variant),
                        remaining="CPU direct air-border needs its own light consumption proof. Retain GPU bound field route.")
        else:
            report = archive[ARCHIVE[fault]]
            path = Path(archive["report_directory"])/report["report"]
            assert smoke.digest(path) == report["report_sha256"]
            tool = ROOT/"tools"/path.with_suffix(".py").name
            item.update(replay=report, reader=tool.name, reader_sha=smoke.digest(tool),
                        remaining="Live single-property producer plus restoration required")
    print(json.dumps(result,indent=2))


if __name__ == "__main__":
    main()
