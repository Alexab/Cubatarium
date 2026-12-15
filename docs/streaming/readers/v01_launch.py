"""Compile and check candidate launch arguments. Never start the desktop here."""
import contextlib
import hashlib
import inspect
import io
import sys
from unittest.mock import patch
from a09_visual_join import D, Path, read, verified, json

ROOT = D.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import engine_smoke_run as smoke


def fingerprint(root):
    h = hashlib.sha256()
    assert root.is_dir() and not root.is_symlink()
    for path in sorted(root.rglob("*")):
        assert not path.is_symlink()
        if path.is_file():
            h.update(path.relative_to(root).as_posix().encode() + b"\0")
            h.update(hashlib.sha256(path.read_bytes()).digest())
    return h.hexdigest()


def cli(argv):
    assert argv[:3] == ["python","-B","tools/engine_smoke_run.py"]
    sig = inspect.signature(smoke.run)
    with patch.object(sys, "argv", argv[2:]), patch.object(smoke, "run", autospec=True,
            return_value={"status":"UNTESTED"}) as mock, contextlib.redirect_stdout(io.StringIO()):
        assert smoke.main() == 2
        mock.assert_called_once()
        actual = sig.bind(*mock.call_args.args, **mock.call_args.kwargs)
    actual.apply_defaults()
    return actual.arguments


def command(row, saved, qhd, location):
    p, route = row["producer"], row["route"]
    cpu = row["backend_profile"] == "desktop-cpu-full-direct"
    world = saved["world"]
    if p.get("kind") == "existing_python_function":
        assert p["module"] == "tools/engine_smoke_run.py" and p["callable"] == "run"
        assert world == p.get("world", world)
        args = dict(p["kwargs"], yaw=route["requested_yaw"], pitch=route["requested_pitch"])
        argv = ["python","-B",p["module"],"--world",world,"--artifacts",str(location)]
        for k,v in args.items():
            argv.append("--no-packed-meshing" if k=="unpacked_meshing" else "--"+k.replace("_","-"))
            if v is not True:
                argv.extend(map(str, v if isinstance(v,list) else [v]))
    elif p.get("kind") == "EXISTING_FRONTIER_PRODUCER_PLUS_WINDOW_PROFILE_ADAPTER":
        assert p["requested_physical_framebuffer"] == [2560,1440]
        profile = qhd["cpu" if cpu else "stock"]
        assert profile["case"] == row["id"]
        argv = profile["command"].copy()
        argv[argv.index("--artifacts")+1] = str(location)
        args = dict(qhd_window=True, normal_shutdown=True, record_replay=True, observe_bound_light=True,
                    minimum_chunks=8, yaw=180, pitch=-25, fly_seconds=300, idle_seconds=5,
                    stop_seconds=20, process_timeout=510, force_cpu_backends=cpu, unpacked_meshing=cpu)
    else:
        return None
    actual = cli(argv)
    expected = inspect.signature(smoke.run).bind(world, location, **args)
    expected.apply_defaults()
    assert actual == expected.arguments, row["id"]
    assert actual["force_cpu_backends"] == cpu
    assert actual["process_timeout"] <= row["functional_timeout_seconds"]
    assert actual["fixture_scene"] == route["fixture"] and route["strict_no_relocation"]
    assert actual["yaw"] == route["requested_yaw"] and actual["pitch"] == route["requested_pitch"]
    if not route["fixture"]:
        pose = saved["pose"]
        assert route["saved_or_prepared_eye"] == (pose["position"] if isinstance(pose,dict) else pose)
    return argv


def build(spec):
    candidate = read(verified(spec["candidate"]))
    sources = read(verified(spec["inputs"]))["save_inputs"]["sources"]
    qhd = read(verified(read(verified(spec["qhd"]))["contract"]))
    assert verified(spec["runner"]).resolve() == Path(smoke.__file__).resolve()
    assert candidate["C_MATRIX"] == "NOT_APPROVED"
    saves = candidate["saves"]
    for k,s in saves.items():
        assert sources[k]["seed"] == s["seed"]
        for path in (Path(s["sealed_source_path"]), ROOT/"bin/worlds"/s["world"]):
            assert fingerprint(path) == s["exact_final_snapshot_sha256"] == sources[k]["sha256"], path
    entries = {}
    for i,r in enumerate(candidate["rows"]):
        name = r["id"]
        assert name not in entries and r["phases"]
        saved = saves[r["save_profile"]]
        assert saved["seed"] == r["seed"]
        argv = command(r,saved,qhd,Path(spec["artifacts"])/name)
        entries[name] = dict(pointer=f"/rows/{i}", phases=r["phases"], backend=r["backend_profile"],
            save_snapshot_sha256=saved["exact_final_snapshot_sha256"], argv=argv,
            timeout=r["functional_timeout_seconds"], producer=r["producer"].get("kind"),
            status="CLI_PARSED_ONLY" if argv else "UNBOUND", execution_ready=False)
    assert len(entries)==50 and sum(bool(x["argv"]) for x in entries.values())==14
    assert sum(len(v["phases"]) for k,v in entries.items() if not k.startswith("long-matched-"))==84
    assert sum(len(v["phases"]) for v in entries.values())==88
    return dict(candidate=spec["candidate"], working_directory=str(ROOT), entries=entries,
                C_MATRIX="NOT_APPROVED", pending=candidate["prelaunch_binding_fields"],
                scope="CLI arguments only. No diagnostic environment inherited from R9. Recheck inputs and bind final Release, effective config, references and artifacts before execution.")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_V01_LAUNCH_R1_2026_12_16.json")
    target = ROOT/spec["manifest"]
    expected = build(spec)
    if sys.argv[1:] == ["--generate"]:
        with target.open("x", encoding="utf8") as out:
            json.dump(expected,out,indent=2,ensure_ascii=False)
            out.write("\n")
    else:
        assert not sys.argv[1:]
    actual = read(target)
    assert actual == expected
    for field in ("save_snapshot_sha256","backend","timeout","phases"):
        altered = read(target)
        altered["entries"]["startup"][field] = [] if field=="phases" else None
        assert altered != expected
    print("PASS 14 CLI, 50 cases, 84 functional phase positions, 4 performance positions. No execution.")
