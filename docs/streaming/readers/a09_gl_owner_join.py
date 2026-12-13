"""Reconcile selected GL backing at owner retirement, independently per process."""
import json
import re
from copy import deepcopy
from a09_a10_checkpoint import D, Path, read, require, pinned

OWNERS = {"application", "core", "geometry", "world", "text_renderer", "view"}


def roles(file, array):
    text = Path(file).read_text()
    return set(re.findall(r'"([a-z_]+)"', text.split(array + "{", 1)[1].split("};", 1)[0]))


BUFFERS = roles("src/Render/Engine/TerrainGpuBuffers.h", "TerrainGpuBufferRoleNames")
IMAGES = roles("src/Render/Engine/RenderImageStorage.h", "RenderImageRoles")


def pair(start, end, images=False):
    for row in (start, end):
        require(row["status"] == "PASS" and not row["overflow"] and not row["failed_queries"], "query")
    count = len(start["images"]) if images else start["unique_objects"]
    require(count > 0 and start["references"] == end["references"] >= count and
            end["names_without_object"] == start["names_without_object"] + count, "names")
    require(start["logical_bytes"] > 0 and end["logical_bytes"] == 0, "bytes")
    if images:
        require(not end["images"] and not start["images_without_storage"] and
                not end["images_without_storage"], "image retirement")
        return
    require(not end["unique_objects"], "buffer retirement")
    for row in (start, end):
        require(not row["shared_across_roles"] and
                sum(r["objects"] for r in row["roles"].values()) == row["unique_objects"] and
                sum(r["logical_bytes"] for r in row["roles"].values()) == row["logical_bytes"], "roles")


def desktop(report):
    pre, post = (report[k]["checkpoint"] for k in ("before_owner_release", "after_owner_release"))
    require(pre["process_id"] == post["process_id"] > 0, "pid")
    require(report["status"] == pre["status"] == post["status"] == "PASS" and
            report["context_before"] and report["context_after_owners"] and report["context_released"], "context")
    require(set(report["owners"]) == OWNERS and all(o["present_before"] and o["retired_before_context"]
            for o in report["owners"].values()), "owners")
    buffers, images = report["buffers_before"], report["images_before"]
    pair(buffers, report["buffers_after"])
    pair(images, report["images_after"], True)
    require(set(buffers["roles"]) == set(report["buffers_after"]["roles"]) == BUFFERS, "role set")
    seen, active = set(), set()
    total = levels = 0
    for image in images["images"]:
        # GL_RENDERBUFFER and texture identifiers occupy different namespaces.
        identity = (image["target"] == 0x8D41, image["name"])
        require(identity not in seen and identity[1] > 0, "image alias")
        seen.add(identity)
        require(image["roles"] and set(image["roles"]) <= IMAGES, "image role")
        active.update(image["roles"])
        size = 0
        for index, level in enumerate(image["levels"]):
            require(not level["compressed"] and level["level"] == index, "level")
            bits = 1
            for field in ("width", "height", "depth", "samples", "bits_per_sample"):
                require(level[field] > 0, "extent")
                bits *= level[field]
            require((bits + 7) // 8 == level["logical_bytes"], "mip")
            size += level["logical_bytes"]
            levels += 1
        require(size == image["logical_bytes"] > 0, "image bytes")
        total += size
    require(total == images["logical_bytes"], "image total")
    return dict(pid=pre["process_id"], buffers=buffers["unique_objects"], images=len(seen),
                buffer_bytes=buffers["logical_bytes"], image_bytes=total, levels=levels,
                active_buffers=sorted(k for k, v in buffers["roles"].items() if v["objects"]),
                active_images=sorted(active))


def capture(flight):
    gpu, cpu = (flight.get(k) for k in ("window_capture_gpu_lifetime", "window_capture_cpu_storage"))
    if gpu is None and cpu is None:
        return dict(status="UNTESTED")
    pair(gpu["before_shutdown"], gpu["after_shutdown"])
    before, after = cpu["before_shutdown"], cpu["after_shutdown"]
    require(before["worker_handle_observed"] and not after["worker_handle_observed"] and
            after["accepted_frames"] == after["persisted_frames"] > 0 and
            not any(after["current"].values()), "drain")
    require(after["file_opens"] == after["file_closes"] > 0 and not after["file_open_failures"]
            and not after["file_close_failures"], "output")
    png = after["png_write"]
    sample = png["capture"]
    require(png["file_handle_observed"] and png["worker_stack"]["observed"] and
            sample["live_output_files"] == 1 and sample["codec_live_request_bytes"] >=
            png["payload_bytes"] > 0 and after["codec_sampled"], "encoder")
    return dict(status="PASS", frames=after["persisted_frames"], output_files=after["file_closes"],
                readback_bytes=gpu["before_shutdown"]["roles"]["window_capture"]["logical_bytes"],
                png_payload=png["payload_bytes"])


def controls(report, flight):
    tests = {
        "pid": ("after_owner_release", "checkpoint", "process_id"),
        "owners": ("owners", "world", "retired_before_context"),
        "roles": ("buffers_before", "roles", "greedy_pool", "logical_bytes"),
        "image alias": ("images_before", "images", 1),
        "mip": ("images_before", "images", 0, "levels", 0, "logical_bytes"),
        "buffer retirement": ("buffers_after", "unique_objects"),
        "drain": ("window_capture_cpu_storage", "after_shutdown", "current", "active_slots"),
        "output": ("window_capture_cpu_storage", "after_shutdown", "file_closes")}
    for reason, path in tests.items():
        cpu = reason in ("drain", "output")
        changed = deepcopy(flight if cpu else report)
        target = changed
        for key in path[:-1]:
            target = target[key]
        key = path[-1]
        target[key] = target[0] if reason == "image alias" else False if reason == "owners" else target[key] + 1
        try:
            (capture if cpu else desktop)(changed)
        except ValueError as exc:
            require(str(exc) == reason, reason)
        else:
            raise ValueError("missed " + reason)
    return list(tests)


def supplemental(inputs):
    evidence = {}

    def record(label, snap):
        require(snap["status"] == "PASS" and not snap["failed_queries"] and not snap["overflow"], label)
        for name, value in snap.get("roles", {}).items():
            if value["logical_bytes"] and value["objects"]:
                evidence.setdefault(name, []).append(label)
        for image in snap.get("images", []):
            if image["logical_bytes"]:
                for name in image["roles"]:
                    evidence.setdefault(name, []).append(label)

    for ref in inputs["atlas"]["result"]["reports"]:
        test = pinned(ref)
        for section, fixture in test.items():
            if not section.endswith("_gpu_storage"):
                continue
            require(fixture["status"] == "PASS", section)
            for name, snap in fixture.items():
                if isinstance(snap, dict) and "roles" in snap:
                    record(f"{Path(ref['path']).stem}/{section}/{name}", snap)
    for ref in inputs["gpu"]["reports"]:
        name = Path(ref["path"]).name
        if name in ("W59.json", "W60.json", "W61.json"):
            test = pinned(ref)
            require(test["status"] == "PASS" and not test["retired"]["logical_bytes"], name)
            for phase, snap in test.items():
                if isinstance(snap, dict) and ("roles" in snap or "images" in snap):
                    record(f"{name}/{phase}", snap)
    lab = pinned(next(ref for ref in inputs["lab_pair"]["reports"] if Path(ref["path"]).name == "lab.json"))
    require(lab["passed"] and lab["closed"] == lab["baseline"] and
            lab["retired_images"] == lab["lab_images"] > 0, "Item Lab")
    record("Item Lab/contacts", lab["contacts"])
    icons = lab["icon_readback"]
    require(icons["status"] == "PASS" and icons["retired_names"] == icons["queued"]["unique_objects"], "icons")
    record("Item Lab/readback", icons["queued"])
    return evidence


def run():
    spec = read(D / "S4_02_A09_GL_OWNER_JOIN_2026_12_13.json")
    inputs = {k: pinned(v) for k, v in spec["inputs"].items()}
    certificates = inputs["atlas"]["result"]["rows"]
    require(set(certificates) == {f"W{i}" for i in range(59, 72)}, "certificate coverage")
    for key, entry in certificates.items():
        require(key in Path(entry["certificate"]["path"]).name, "certificate identity")
        pinned(entry["certificate"])
    require(inputs["w58_detach"]["status"].startswith("FAIL"), "W58")
    results = {}
    for key, refs in spec["runs"].items():
        if key in ("flat", "full"):
            hashes = inputs["phase"]["result"]["profiles"][key]["hashes"]
            require(all(refs[k]["sha256"] == hashes[k] for k in
                        ("route.json", "desktop-normal-shutdown.json", "smoke-verdict.json")), "profile")
        else:
            require(all(r in inputs[key]["reports"] for r in refs.values()), "receipt")
        data = {k: pinned(v) for k, v in refs.items()}
        route, flight = data["route.json"], data["flight_sim_report.json"]
        build = route["build_provenance"]
        smoke = data["smoke-verdict.json"]
        require(build["status"] == smoke["components"]["normal_shutdown"]["status"] == "PASS" and
                build["record"]["config"] == "Release" and route["fixture_world"] == flight["world"]
                and flight["exit_code"] == 0, "run identity")
        report = data["desktop-normal-shutdown.json"]
        result = desktop(report)
        result.update(capture=capture(flight), smoke=smoke["status"], world=flight["world"],
                      source=build["record"]["source"]["sha256"], exe=build["record"]["exe_sha256"])
        results[key] = result
        if key == "tls_coverage":
            rejected = controls(report, flight)
    require(len(results) == 7 and sum(v["capture"]["status"] == "PASS" for v in results.values()) == 5,
            "capture coverage")
    extra = supplemental(inputs)
    absent = (BUFFERS | IMAGES).difference(*(r["active_buffers"] + r["active_images"] for r in results.values()))
    return dict(results=results, rejected=rejected, separate_observations={k:extra[k] for k in sorted(absent & extra.keys())},
                not_witnessed_in_selected_reports=sorted(absent - extra.keys()),
                inactive_buffers=sorted(BUFFERS.difference(*(v["active_buffers"] for v in results.values()))),
                inactive_images=sorted(IMAGES.difference(*(v["active_images"] for v in results.values()))),
                scope="Selected logical GL objects at shutdown only. Earlier capture and CPU storage are separate. "
                      "No transient peak, full graph or WDDM release inferred.")


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
