"""Generate or verify authored ray inputs. Never promote them to native captures."""
import hashlib
import json
import math
import sys
from copy import deepcopy
from dataclasses import asdict
from itertools import product
from a09_visual_join import D, Path, read, verified

ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
from engine_wet_rgb_reference import CASES, predict

SCENES = {"dry-two-transparent-layers":"transparent_layers", "wet-near":"wet_near",
          "wet-far-original":"wet_far", "atmospheric-wet-handoff":"wet_native_handoff",
          "air-pocket":"air_pocket", "air-water-surface-transition":None}
BACKENDS = ("desktop-gpu-full-mdi","desktop-cpu-full-direct","gles-full")


def model(name):
    if name is None:
        return None
    ray = CASES[name]
    return dict(name=name, camera=list(ray.camera), yaw=180,
                pitch=math.degrees(math.asin(ray.direction[1])), recipe=asdict(ray),
                prediction=predict(ray))


def generate(spec):
    for path,sha in spec["files"].items():
        assert hashlib.sha256((ROOT/path).read_bytes().replace(b"\r\n", b"\n")).hexdigest() == sha
    r1 = read(verified(spec["r1"]))
    launch = read(verified(r1["manifest"]))
    candidate = read(verified(launch["candidate"]))
    assert not read(verified(spec["r2"]))["status"].startswith("COMPLETE")
    cards = [verified(ref).name for ref in spec["cards"]]
    inputs = {name:model(name) for name in SCENES.values() if name}
    assert inputs["wet_far"]["camera"] == [22,-37.1,51]
    assert [round(x) for x in inputs["wet_far"]["prediction"]["final_rgb"]] == [135,140,168]
    entries = {}
    for scene,backend in product(SCENES,BACKENDS):
        name = f"optics-{backend}-{scene}"
        slot = launch["entries"][name]
        row = candidate["rows"][int(slot["pointer"].split("/")[-1])]
        assert row["id"] == name and row["backend_profile"] == slot["backend"] == backend
        assert row["route"]["case"] == scene and row["route"]["natural_movement_only"]
        assert row["route"]["keep_original_wet_far"] == (scene=="wet-far-original")
        assert row["phases"] == slot["phases"] == ["observer-ON","observer-OFF"]
        assert all(card in row["requirement_refs"] for card in cards)
        assert not row["execution_ready"] and slot["argv"] is None
        entries[name] = dict(pointer=slot["pointer"], backend=backend, scene=scene,
            ray=SCENES[scene], phases=row["phases"], gates=row["expected_components"],
            required_backend=candidate["backend_profiles"][backend]["actual_required"],
            blockers=row["blocking_fields"], full_image_reference=None, native_argv=None,
            transition_route=None, execution_ready=False)
    assert set(entries) == {n for n in launch["entries"] if n.startswith("optics-")}
    return json.loads(json.dumps(dict(candidate=launch["candidate"], cards=spec["cards"],
        revision=spec["revision"], models=inputs, entries=entries,
        scope="Authored fixed rays only. Native pose, live OFF binding, full image and transition remain open.")))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_V01_LAUNCH_R3_2026_12_16.json")
    target = ROOT/spec["output"]
    expected = generate(spec)
    if sys.argv[1:] == ["--generate"]:
        with target.open("x", encoding="utf8") as out:
            json.dump(expected,out,indent=2,ensure_ascii=False)
            out.write("\n")
    else:
        assert not sys.argv[1:]
    actual = read(target)
    assert expected == actual
    for change in ("pose","backend","phase"):
        bad = deepcopy(actual)
        entry = bad["entries"]["optics-gles-full-wet-far-original"]
        if change == "pose":
            bad["models"]["wet_far"]["camera"][1] = -41.9
        elif change == "backend":
            entry["backend"] = BACKENDS[0]
        else:
            entry["phases"].pop()
        assert bad != expected
    print("18 optics rows, 36 phases, 15 fixed ray inputs, 3 open transitions, no native acceptance")
