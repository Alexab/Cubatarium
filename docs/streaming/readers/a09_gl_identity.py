"""Join one Desktop GL shutdown window to scoped production limits."""
import hashlib
import json
import sys
from copy import deepcopy
from a09_a10_checkpoint import D, Path, read, require, pinned
from a09_gl_owner_join import desktop
from a09_stack_overlap import run as stacks


def reconcile(report, fx):
    require(report.get("world_epoch", 0) > 0, "epoch")
    counts = report["buffers_before"]["roles"]
    rows = report["buffer_identities"]
    seen = set()
    rebuilt = {k: dict(objects=0, logical_bytes=0) for k in counts}
    fixed = {"geometry_" + suffix: n for suffix, n in (
        ("cube_vertices", 480), ("cube_indices", 144), ("preview_vertices", 480),
        ("preview_indices", 144), ("outline_vertices", 96), ("outline_indices", 96),
        ("crosshair_vertices", 64), ("face_vertices", 80), ("face_indices", 24))}
    strides = dict(geometry_cube_instances=64, geometry_face_instances=80,
                   creature_skeletal_vertices=20, creature_skinned_vertices=40,
                   creature_skeletal_indices=4, creature_skinned_indices=4)
    for row in rows:
        name, size, roles = row["name"], row["logical_bytes"], row["roles"]
        require(name > 0 and name not in seen, "duplicate")
        seen.add(name)
        require(row["retired_before_context"] is True, "live")
        require(size >= 0 and roles and len(set(roles)) == len(roles), "descriptor")
        for role in roles:
            require(role in rebuilt, "unknown role")
            rebuilt[role]["objects"] += 1
            rebuilt[role]["logical_bytes"] += size
    require(rebuilt == counts and len(seen) == report["buffers_before"]["unique_objects"]
            and sum(r["logical_bytes"] for r in rows) == report["buffers_before"]["logical_bytes"], "sizes")
    for role, size in fixed.items():
        require(counts[role]["objects"] <= 1 and
                counts[role]["logical_bytes"] == size * counts[role]["objects"], role)
    for row in rows:
        for role in row["roles"]:
            if role in strides:
                require(row["logical_bytes"] % strides[role] == 0, role)
    for role in ("creature_skeletal", "creature_skinned"):
        require(counts[role + "_vertices"]["objects"] == counts[role + "_indices"]["objects"], role)
    limits = {**fx["effects_upper"], **fx["compute_upper"]}
    for role, maximum in limits.items():
        require(0 <= counts[role]["logical_bytes"] <= maximum, role)
    require(counts["light_transport_scratch"]["objects"] == 0, "transport retirement")
    glyphs = [i for i in report["images_before"]["images"] if "text_glyph" in i["roles"]]
    require(0 < len(glyphs) <= 128 and all(i["bits_per_sample"] == 8 for i in glyphs), "glyph")
    return dict(world_epoch=report["world_epoch"], checked_buffer_names=len(seen),
                glyphs=len(glyphs), glyph_bytes=sum(i["logical_bytes"] for i in glyphs),
                observations={k: counts[k] for k in sorted(set(limits) | set(strides) | {"greedy_pool"})},
                per_owner_limits=limits)


def controls(report, fx):
    rejected = []
    for case in ("duplicate", "live", "sizes", "epoch"):
        bad = deepcopy(report)
        rows = bad["buffer_identities"]
        if case == "duplicate":
            rows.append(rows[0])
        elif case == "live":
            rows[0]["retired_before_context"] = False
        elif case == "sizes":
            rows[0]["logical_bytes"] += 1
        else:
            del bad["world_epoch"]
        try:
            reconcile(bad, fx)
        except ValueError as exc:
            require(str(exc) == case, case)
            rejected.append(case)
        else:
            raise AssertionError(case)
    return rejected


def transport(fx, build):
    path = "src/World/Lighting/GpuLightTransport.cpp"
    data = (D.parents[1] / path).read_bytes()
    require(hashlib.sha256(data).hexdigest() == build["source"]["files"][path], "transport source")
    source = data.decode("utf-8-sig")
    for term in ("count > (1u << 20)", "count * input.depth > (1u << 20)",
                 "input.seeds.size() != count * input.depth", "GLsizeiptr(cells) * sizeof(uint32_t)",
                 "bytes > max_block", "glGenBuffers(4,", "glDeleteBuffers(4,", "uint64_t(bytes) * 4"):
        require(term in source, term)
    samples = []
    for ref in fx["reports"]:
        if Path(ref["path"]).name in ("first.json", "repeat.json"):
            test = pinned(ref)["compute_gpu_storage"]
            peak = test["transport_at_first_dispatch"]
            require(test["status"] == peak["status"] == "PASS" and
                    test["transport_refusal_dispatched"] is False and
                    peak["unique_objects"] == 4 and peak["logical_bytes"] == 384 and
                    peak["roles"]["light_transport_scratch"]["logical_bytes"] == 384 and
                    not test["retained"]["roles"]["light_transport_scratch"]["objects"], "transport fixture")
            samples.append(peak["logical_bytes"])
    require(len(samples) == 2, "transport trials")
    return dict(per_call_upper=4 * 4 * (1 << 20), sample_bytes=samples,
                scope="Four uint32 stores per admitted cell. Controlled GL dispatch only. "
                      "No inference of production use from an empty shutdown role.")


def run(folder):
    spec = read(D / "S4_02_A09_GL_IDENTITY_2026_12_13.json")
    method = pinned(spec["method"])
    rule = next(r for r in method["rows"] if r["id"] == "P_GL_RESOURCE")
    receipts = {key: pinned(ref) for key, ref in spec["inputs"].items()}
    native = folder / "native"
    report = read(native / "desktop-normal-shutdown.json")
    route = read(native / "route.json")
    provenance = route["build_provenance"]
    build = pinned(dict(path=folder / "release-provenance.json", sha256=provenance["record_sha256"]))
    require(route["world_source"] == "World_261" and provenance["status"] == "PASS" and
            build == provenance["record"] and build["config"] == "Release" and
            build["exe_sha256"] == route["exe_sha256"], "build identity")
    historical = {}
    for key, receipt in receipts.items():
        if isinstance(receipt.get("source"), list):
            for source in receipt["source"]:
                path = Path(source["path"]).relative_to(D.parents[1]).as_posix()
                if build["source"]["files"].get(path) != source["sha256"]:
                    historical.setdefault(key, []).append(path)
    fx = receipts["EFFECTS_COMPUTE"]
    require("EFFECTS_COMPUTE" not in historical, "effects sources")
    result = reconcile(report, fx)
    return dict(identity=result, transport=transport(fx, build), owner_window=desktop(report), startup=stacks(native),
                controls=controls(report, fx), source_differences=historical,
                source_sha256=build["source"]["sha256"], world_sha256=route["source_world_sha256"],
                provider_rule=rule["pass_gate"], provider_status="INCOMPLETE",
                scope="One current context across owner teardown. Buffer names are scoped to this window. "
                      "No cross-generation identity, pending allocation, process maximum or driver verdict.")


if __name__ == "__main__":
    print(json.dumps(run(Path(sys.argv[1])), indent=2))
