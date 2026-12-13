"""Join queued actor inputs and retained geometry to one live GL namespace."""
import json
import sys
from copy import deepcopy
from a09_a10_checkpoint import D, Path, read, require, pinned
from a09_gl_identity import run as verify_window


def actors(snapshot, stores):
    live, queued = {}, {}
    for entry in snapshot["resident"]:
        skin = entry["skinned"]
        key = (skin, entry["key"])
        role = "creature_skinned" if skin else "creature_skeletal"
        v, i = entry["vertex_bytes"], entry["indices"] * 4
        require(key not in live and v > 0 and v % (40 if skin else 20) == 0 and i > 0, "actor key")
        live[key] = (v, i)
        for name, usage, size in ((entry["vertex_name"], role + "_vertices", v),
                                  (entry["index_name"], role + "_indices", i)):
            require(name > 0 and name not in stores, "actor alias")
            stores[name] = (usage, size)
    for entry in snapshot["queued"]:
        skin = entry["skinned"]
        key = (skin, entry["key"])
        floats = entry["floats"]
        require(floats > 0 and floats % 5 == 0 and entry["indices"] > 0, "mesh shape")
        shape = (floats // 5 * (40 if skin else 20), entry["indices"] * 4)
        require(queued.setdefault(key, shape) == shape, "queue alias")
    # Only the first skeletal lookup in a new revision clears that table.
    reset = snapshot["item_revision"] != snapshot["skeletal_revision"] and any(not k[0] for k in queued)
    retained = {k: v for k, v in live.items() if k[0] or not reset}
    for key, shape in queued.items():
        require(retained.get(key, shape) == shape, "resident shape")
    current = sum(v+i for v, i in live.values())
    retired = current - sum(v+i for v, i in retained.values())
    pending = sum(v+i for k, (v, i) in queued.items() if k not in retained)
    return dict(resident_keys=len(live), queued_requests=len(snapshot["queued"]), queued_keys=len(queued),
                resident_bytes=current, before_reset_upper=current + sum(v+i for k, (v, i) in queued.items()
                                                                         if k[0] and k not in live),
                retired_on_lookup=retired, new_bytes=pending, after_admission=current-retired+pending)


def geometry(snapshot, stores):
    capacity = snapshot["batch_capacity"]
    require(capacity >= len(snapshot["batches"]) and snapshot["batch_stride"] > 0, "batch extent")
    reserved = capacity * snapshot["batch_stride"]
    active = 0
    materials = set()
    for row in snapshot["batches"]:
        count = row["matrices"]
        require(row["material"] not in materials and count == row["faces"] == row["sizes"] > 0, "batch")
        materials.add(row["material"])
        active += count
        for key, stride in (("matrix", 64), ("face", 4), ("size", 8)):
            slots = row[key + "_capacity"]
            require(slots >= count, "short capacity")
            reserved += slots * stride
    allocated = 0
    for kind, stride in (("cube", 64), ("face", 80)):
        name, count = snapshot[kind + "_name"], snapshot[kind + "_count"]
        require(0 <= count <= 2147483647 and (name or not count), "instance count")
        if name:
            require(name not in stores, "geometry alias")
            stores[name] = ("geometry_" + kind + "_instances", count * stride)
            allocated += count * stride
    return dict(active=active, retained_cpu_payload=reserved, allocated_gl_bytes=allocated)


def join(report):
    data = report["dynamic_mesh_storage"]
    stores = {}
    actor = actors(data["actors"], stores)
    batches = geometry(data["geometry"], stores)
    observed = {}
    for row in report["buffer_identities"]:
        for role in row["roles"]:
            if role.startswith(("creature_skeletal_", "creature_skinned_")) or role in (
                    "geometry_cube_instances", "geometry_face_instances"):
                require(row["name"] not in observed and row["retired_before_context"], "ownership")
                observed[row["name"]] = (role, row["logical_bytes"])
    require(stores == observed and actor["resident_keys"] > 0, "descriptor join")
    return dict(actors=actor, geometry=batches, matched_names=len(stores))


def fixture(report):
    a = report["actor_gpu_storage"]["mesh_lifetime"]
    g = report["geometry_gpu_storage"]
    require(report["status"] == g["status"] == report["actor_gpu_storage"]["status"] == "PASS", "Release")
    before, changed, after = [actors(a[k], {}) for k in ("queued", "revision_changed", "after_reload")]
    require(all(v["queued_requests"] == 3 and v["queued_keys"] == 2 and v["resident_bytes"] == 204
                for v in (before, changed, after)), "fixture queue")
    require(before["new_bytes"] == 72 and changed["retired_on_lookup"] == 72 and
            changed["new_bytes"] == 144 and after["after_admission"] == a["flushed_bytes"] == 348,
            "fixture revision")
    full, empty = [geometry(g[k], {}) for k in ("retained_batch", "empty_batch")]
    require(full["active"] == 1 and not empty["active"] and
            full["allocated_gl_bytes"] == empty["allocated_gl_bytes"] == 224, "retained stores")
    return dict(before=before, changed=changed, after=after, full=full, empty=empty)


def run(folder):
    spec = read(D / "S4_02_A09_DYNAMIC_STORES_2026_12_13.json")
    for prior in spec["prior"]:
        pinned(prior)
    window = verify_window(folder)
    report = read(folder / "native/desktop-normal-shutdown.json")
    result = join(report)
    trials = [fixture(read(folder / (name + ".json"))) for name in ("first", "repeat")]
    require(trials[0] == trials[1], "repeated trials")
    controls = []
    for case in ("actor size", "geometry count", "queue alias", "short capacity"):
        bad = deepcopy(report["dynamic_mesh_storage"])
        test = read(folder / "first.json")
        if case == "actor size":
            bad["actors"]["resident"][0]["indices"] += 1
        elif case == "geometry count":
            bad["geometry"]["cube_count"] += 1
        elif case == "queue alias":
            test["actor_gpu_storage"]["mesh_lifetime"]["queued"]["queued"][0]["indices"] += 1
        else:
            test["geometry_gpu_storage"]["retained_batch"]["batches"][0]["matrix_capacity"] = 0
        try:
            if case in ("actor size", "geometry count"):
                join(dict(report, dynamic_mesh_storage=bad))
            else:
                fixture(test)
        except ValueError as exc:
            controls.append([case, str(exc)])
        else:
            raise AssertionError(case)
    return dict(window=window, dynamic=result, fixture=trials[0], rejected=controls,
                scope="One owner window and engine draw queue. Admission assumes successful uploads with "
                      "unchanged revision and no new requests. CPU payload excludes allocator overhead.")


if __name__ == "__main__":
    print(json.dumps(run(Path(sys.argv[1])), indent=2))
