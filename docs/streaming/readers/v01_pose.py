"""Join the sealed natural pose to the first QHD frame and exact controller replay tick."""
from a09_visual_join import D, Path, read, verified, digest, json
from collections import Counter
import hashlib
import sys
sys.path.insert(0, str(D.parents[1] / "tools"))
from engine_window_profile import sample
from flight_sim_fixed_day import fixed_day_payload


def prepared_hash(saved):
    # Reconstruct the one permitted change in memory, without modifying a source save.
    source = Path(saved["sealed_source_path"])
    natural, prepared = hashlib.sha256(), hashlib.sha256()
    for path in sorted(source.rglob("*")):
        assert not path.is_symlink()
        if path.is_file():
            name = path.relative_to(source).as_posix()
            raw = path.read_bytes()
            prefix = name.encode() + b"\0"
            natural.update(prefix + hashlib.sha256(raw).digest())
            if name == "world_data.json":
                raw = fixed_day_payload(raw, 0.25)
            prepared.update(prefix + hashlib.sha256(raw).digest())
    assert natural.hexdigest() == saved["fingerprint_copied"]
    return prepared.hexdigest()


def matches(case, saved, frame, route, header, tick, backend):
    plan = case["route"]
    obs = tick["observation"]
    return (case["backend_profile"] == backend and case["seed"] == saved["seed"]
            and case["save_profile"] == "W261" and plan["strict_no_relocation"]
            and plan["saved_or_prepared_eye"] == case["pose"] == saved["natural_saved_pose"]["position"]
            and frame["eye"] == obs["position"] == case["pose"]
            and frame["angles"] == [obs["yaw"], obs["pitch"]] ==
                [saved["natural_saved_pose"][k] for k in ("yaw","pitch")]
            and header["kind"] == "header" and header["route"] == route
            and tick["kind"] == "tick" and type(tick["sequence"]) is int and tick["sequence"] == 0
            and route["relative"] is True and route["movement_mode"] == "fly" and route["record_replay"]
            and [p["position"] for p in route["waypoints"]] == plan["waypoints_relative_to_start"]
            and all(p["inspect"] for p in route["waypoints"]))


def check(spec, matrix, key):
    root = Path(spec["artifacts"])
    q = root / key
    case, = [r for r in matrix["rows"] if r["id"] == spec[key]["case"]]
    profile = "desktop-gpu-full-mdi" if key == "stock" else "desktop-cpu-full-direct"
    expected = matrix["backend_profiles"][profile]["actual_required"]
    saved = read(verified(matrix["saves"]["W261"]["seal_receipt"]))["worlds"]["W261"]
    route, bot, report, smoke, replay = [read(q / n) for n in ("route.json", "bot-route.json",
        "flight_sim_report.json", "smoke-verdict.json", "controller-replay-evidence.json")]
    outcome = read(root / (key+".outcome.json"))
    assert outcome["restored"] and outcome["command"] == spec[key]["command"]
    assert route["exe_sha256"] == read(root/"release-provenance.json")["exe_sha256"]
    assert route["source_world_sha256"] == saved["fingerprint_copied"]
    assert route["prepared_world_sha256"] == prepared_hash(saved)
    assert route["world_seed"] == saved["seed"] and route["fixture_scene"] is None
    effective = q/("config.unpacked-meshing.json" if key=="cpu" else "config.original.json")
    assert route["config_sha256"] == digest(effective)
    assert route["unpacked_meshing_requested"] is (key=="cpu")
    assert (route["diagnostic_environment"].get("CUBATARIUM_FORCE_CPU") == "1") == (key=="cpu")
    assert route["bot_route_sha256"] == digest(q/"bot-route.json")
    assert route["yaw"] == case["route"]["requested_yaw"] and route["pitch"] == case["route"]["requested_pitch"]
    assert route["record_replay"] and route["normal_shutdown"] and "--strict-no-relocation" in route["command"]
    assert report["strict_no_relocation"] and not report["teleport_cruise"]
    assert report["diagnostic_relocations_after_start"] == report["rider_carry_assignments_after_start"] == 0
    components = smoke["components"]
    assert all(components[k]["status"] == "PASS" for k in ("runtime","startup","inspection","route_path",
               "route","build_provenance","normal_shutdown"))
    window = sample(q/"window.jsonl", report["resolution"])
    assert window == components["qhd_window"] and window["status"] == "PASS"
    frame = window["first_rendered"]
    transcript = q / "diagnostic_bot_replay.jsonl"
    assert replay == components["controller_replay"] and replay["status"] == "PASS"
    assert replay["transcript_sha256"] == digest(transcript)
    assert replay["verifier_sha256"] == digest(root.parent/"Release/diagnostic_flight_replay.exe")
    with transcript.open("rb") as stream:
        header, tick = json.loads(next(stream)), json.loads(next(stream))
    args = [case, saved, frame, bot, header, tick, profile]
    assert matches(*args)
    for index, value in [(2,dict(frame,eye=[0,0,0])),(5,dict(tick,sequence=1)),
                         (3,dict(bot,relative=False)),(6,"wrong-profile")]:
        changed = args.copy()
        changed[index] = value
        assert not matches(*changed)
    perf, = (q/"logs").glob("perf*.jsonl")
    modes, lighting = set(), Counter()
    with perf.open("rb") as stream:
        for line in stream:
            if line.startswith(b'{"kind":"period"'):
                row = json.loads(line)
                if row["backend_mesher"]:
                    modes.add((row["backend_mesher"],row["backend_store"],row["backend_cull"]))
                    lighting[row["backend_lighting_mode"]] += 1
    assert modes == {(expected["mesher"], expected["store"], "gpu_frustum" if key=="stock" else "cpu_frustum")}, modes
    files = ("route.json","bot-route.json","flight_sim_report.json","smoke-verdict.json",
             "controller-replay-evidence.json","legacy-gates.json","diagnostic_bot.jsonl")
    return dict(case=case["id"], prepared=route["prepared_world_sha256"], config=route["config_sha256"], frames=window, first_tick=tick["observation"], backend=list(modes)[0],
                lighting_labels=dict(lighting), lighting_execution="INCOMPLETE", controls=4,
                smoke=smoke["status"], components={k:v["status"] for k,v in components.items()},
                path=components["route_path"], hashes={f:digest(q/f) for f in files},
                replay=replay, perf_sha256=digest(perf))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_POSE_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    result = {}
    for key in ("stock","cpu"):
        result[key] = check(spec, matrix, key)
        print(key, result[key]["components"], result[key]["lighting_labels"])
    (Path(spec["artifacts"])/"join.json").write_text(json.dumps(result, indent=2))
