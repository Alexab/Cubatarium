"""Replay supplemental camera views without replacing the original R35 chain."""
from collections import Counter
import copy
from v01_material_chain import chain, D, ROOT, Path, read, json, verified, digest
from v01_removal import camera, draw
from engine_source_observation import build_route
from engine_rgb_reference import json_rows
from engine_bound_field_evidence import preview_clear

if not __debug__:
    raise RuntimeError("Enable assertions")
spec = read(D/"S6_V01_LAUNCH_R37_2026_12_16.json")
root = Path(spec["output"])
scene = read(verified(spec["fixture"]))
rows, _ = chain.stages(chain.GPU)
results = {}
for key, run in spec["runs"].items():
    folder = root/key
    h = read(verified(run["input"]))
    plan = read(verified(run["actions"]))
    assert plan == run["action_data"]
    bot = read(folder/"bot-route.json")
    row = copy.deepcopy(next(r for r in rows if r["id"] == key))
    raw = copy.deepcopy(bot)
    raw["waypoints"] = row["route"]["waypoints"]
    assert build_route(raw, scene, plan, scene["starting_eye"]) == bot
    row["route"].update(world_actions=plan, waypoints=bot["waypoints"])
    route = read(folder/"route.json")
    files = route["build_provenance"]["record"]["source"]["files"]
    assert files["shaders/fshader_greedy.glsl"] == digest(ROOT/"bin/shaders/fshader_greedy.glsl")
    exit_data = read(root/(key+".exit.json"))
    assert exit_data["config"] == spec["config"]
    material = chain.material_receipt(row, folder, h["source"], h["before"], {h["source"]},
                                      exit_data["code"], scene["rgb_fixture"]["pack_id"])
    extra = [plan["entries"][0]["cell"]] if key == "source-removal-return" else []
    report = read(folder/"flight_sim_report.json")
    perf = Path(report["perf_jsonl"])
    counts = Counter()
    for probe in json_rows(perf):
        if probe.get("kind") != "renderer_pixel_probe":
            continue
        counts["probes"] += 1
        if probe.get("renderer_pixel_opaque_preview_shader_override") == 1:
            counts["requested"] += 1
            if probe.get("renderer_pixel_opaque_physical_preview_bypassed") is True:
                counts["physical"] += 1
            if preview_clear(probe):
                counts["clear"] += 1
    artifacts = [folder/name for name in ("route.json", "bot-route.json", "flight_sim_report.json",
                 "world-actions-evidence.json", "smoke-verdict.json")]
    artifacts.extend((folder/"logs").glob("*.log.INFO.*"))
    result = dict(material=material, probes=dict(counts), perf=digest(perf),
                  artifacts={p.name:digest(p) for p in artifacts},
                  camera=camera(scene, folder, initial_extra_emitters=extra),
                  draw=draw(scene, folder, initial_extra_emitters=extra))
    results[key] = result
    print(key, counts, [(k, result[k]["status"], result[k].get("reason"),
          result[k].get("missing_coverage")) for k in ("camera", "draw")], flush=True)
(root/"replay.json").write_text(json.dumps(results, indent=2))
