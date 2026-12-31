"""Audit CPU direct floor samples and predict the independent zero-light contrast."""
import json
from pathlib import Path
import sys
from unittest.mock import patch
from collections import Counter

D = Path(__file__).resolve().parents[1]
ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import engine_floor_light_reference as floor
import engine_rgb_reference as rgb
import engine_zero_blocklight_native_control as zero
from engine_smoke_run import digest


def read(path):
    return json.loads(path.read_bytes())


def key(row):
    return tuple(row[k] for k in ("frame_epoch","renderer_pixel_probe_id","renderer_pixel_x","renderer_pixel_y"))


def replay(q, phase):
    scene = read(q/"fixture.json")
    route = read(q/"route.json")
    config = read(q/"config.unpacked-meshing.json")["render"]
    assert config["lighting_mode"] == "full" and config["gpu_packed_meshing"] is False
    assert scene["air_border_fixture"] and scene["starting_eye"] == [22,-46.88,51]
    assert route["source_world_sha256"] == zero.WORLD_SHA
    assert route["diagnostic_environment"]["CUBATARIUM_FORCE_CPU"] == "1"
    report = read(q/"flight_sim_report.json")
    assert report["strict_no_relocation"] and report["diagnostic_relocations_after_start"] == 0
    assert report["exit_code"] == 0
    perf, = (q/"logs").glob("perf*.jsonl")
    logs = sorted((q/"logs").glob("*.log.INFO.*"))
    backend = set()
    for path in logs:
        with path.open(errors="replace") as stream:
            for line in stream:
                if "[RenderBackend] Bound " in line:
                    backend.add(line.split("[RenderBackend] Bound ")[1].strip())
    assert backend == {"mesher=cpu_greedy store=cpu_staging cull=cpu_frustum"}, backend
    components = read(q/"smoke-verdict.json")["components"]
    samples = {}
    read_field = floor.read_bound_field

    def audit(row):
        field = read_field(row)
        if field:
            assert field["draw_table"] is False and field["geometry_command"][0] > 0
            assert row["renderer_pixel_opaque_light_source_kind"] == 1
            assert key(row) not in samples
            samples[key(row)] = field["packed"]
        return field

    with patch.object(floor,"read_bound_field",audit):
        field = floor.evaluate(scene,perf)
    assert len(samples) == field["checked"] == field["source_counts"]["cpu"]
    positive = {k:v>>4 for k,v in samples.items() if v>>4}
    matched = set()
    contrast = Counter()
    shade = rgb.shade_dry_floor

    def compare(row, material, expected, distance, horizontal):
        k = key(row)
        assert k not in matched and positive[k] == expected
        matched.add(k)
        normal = shade(row,material,expected,distance,horizontal)
        dark = shade(row,material,0,distance,horizontal)
        delta = max(abs(a-b) for a,b in zip(normal[0],dark[0]))
        contrast["separable" if delta>4 else "overlap"] += 1
        if phase == "zero":
            for name in ("renderer_pixel_rgba","renderer_pixel_pretransparent_rgba"):
                actual = row[name].to_bytes(4,"big")
                assert max(abs(a-b) for a,b in zip(actual,dark[0])) <= 2
        return normal

    with patch.object(rgb,"shade_dry_floor",compare):
        color = rgb.evaluate(scene,perf,logs)
    assert matched == positive.keys() and contrast["separable"] > 0
    zero.check_phase(phase,components,field,color)
    return dict(backend=sorted(backend), direct=len(samples), positive=len(matched),
                predicted_contrast=dict(contrast), field=field, rgb=color,
                components={k:v["status"] for k,v in components.items()},
                hashes={str(p.relative_to(q)):digest(p) for p in
                        [q/"route.json",q/"fixture.json",q/"smoke-verdict.json",q/"flight_sim_report.json",
                         q/"config.unpacked-meshing.json",perf,*logs]})


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_V01_LAUNCH_R15_2026_12_16.json")
    q = Path(spec["artifacts"])/"baseline"
    assert digest(q/"config.original.json") == spec["config"]["sha256"] == digest(ROOT/"bin/config.json")
    print(json.dumps(replay(q,"baseline"),indent=2))
