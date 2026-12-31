"""Join the eight missing observations without summing across scenarios."""
import json
import re
import sys
from pathlib import Path
from a09_a10_checkpoint import D, read, require, pinned
from a09_stack_overlap import run as check_stacks


def verify(folder):
    spec = read(D / "S4_02_A09_GL_ROLES_2026_12_13.json")
    requested = pinned(spec["prior"])["result"]["not_witnessed_in_selected_reports"]
    cases = []
    for case in ("first", "repeat"):
        data = read(folder / (case + ".json"))
        obj = data["object_icon_owner"]
        icons = data["creature_item_icon_owner"]
        effects = data["effects_gpu_storage"]
        require(all(r["status"] == "PASS" for r in (data, obj, icons, effects)), case)
        require(icons["borrowed_skin_preserved"] and obj["shutdown_retires_owned_gl"], "owners")
        values = {k: icons[k] for k in ("creature_icon", "skin_icon", "item_icon")}
        values.update(object_icon=obj["object_icon"], weather_depth=effects["weather_depth"])
        require(min(values.values()) > 0 and values["weather_depth"] == 256, "textures")
        cases.append(values)
    require(cases[0] == cases[1], "repeated logical extents")
    observed = cases[0].copy()
    terrain = read(folder / "terrain.json")
    require(terrain["status"] == "PASS" and terrain["retired"]["logical_bytes"] == 0, "terrain")
    roles = terrain["held"]["roles"]
    pool = roles["greedy_pool"]
    require(pool["objects"] == 2 and pool["logical_bytes"] > 0 and
            roles["greedy_batch"] == {"objects": 0, "logical_bytes": 0}, "pool alias")
    observed["greedy_batch"] = dict(shared_pool=pool, separate_objects=0,
                                     scope="Two pooled batches only. No standalone batch witnessed.")
    log = (folder / "greedy.log").read_text(encoding="utf-8-sig")
    fields = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", log)}
    require(fields["faces"] > 0 and fields["cold_cancel_phases"] == 3 and
            fields["logical_ssbo_bytes"] == fields["visibility_ssbo_bytes"] + fields["mask_ssbo_bytes"]
            and min(fields["visibility_ssbo_bytes"], fields["mask_ssbo_bytes"]) > 0, "compute")
    observed["greedy_compute"] = fields["logical_ssbo_bytes"]
    lab = read(folder / "lab.json")
    require(lab["passed"] and lab["pairs_passed"] and lab["icon_readback"]["status"] == "PASS"
            and lab["retired_images"] == lab["lab_images"] and lab["baseline"] == lab["closed"]
            and 0 < lab["item_lab_color"] <= lab["lab_image_bytes"], "Item Lab")
    observed["item_lab_color"] = lab["item_lab_color"]
    require(sorted(observed) == requested, "original roles")
    return dict(observed=observed, startup=check_stacks(folder / "native"),
                scope="Independent positive role samples, including fallback creature, borrowed skin and "
                      "one Item Lab panel. No simultaneous sum, standalone batch, global bound or WDDM verdict.")


if __name__ == "__main__":
    print(json.dumps(verify(Path(sys.argv[1])), indent=2))
