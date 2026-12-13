"""Join scoped Release observations without summing unrelated runs."""
import copy
import json
from a09_a10_checkpoint import D, pinned, read, require


def source(name):
    return (D.parents[1] / "src/Gui" / name).read_text(encoding="utf-8-sig")


def verify(rows):
    names = ("fixture atlas_peak_fixture after_fix gui_gpu_fixture preview_fixture pack_fixture "
             "actor_fixture geometry_fixture effects_and_capture_fixture compute_fixture "
             "capture_cpu_fixture capture_cpu_fixture").split()
    f = {i: rows[i][name] for i, name in enumerate(names, 60)}
    for i, r in f.items():
        require(r["status"] == "PASS", str(i))
    require(f[60]["failed_resize_retained_target"] and f[60]["light_page_collected"], "resize")
    require(f[61]["rollback"] and f[61]["failed_upload_observed"] and f[61]["cleaned"], "atlas")
    cases = f[62]["cases"]
    require(cases and all(c["bounded_and_retired"] and c["predecessor_exact"] and
                          c["exact_retry_with_same_names"] and c["ordinary_peak"] <= c["ordinary_upper"]
                          for c in cases), "rollback")
    require(f[63]["old_glyphs"] == f[63]["retired_old_glyphs"] > 0 and
            f[63]["failed_font_preserved"], "glyphs")
    require(all(f[i]["same_size_refusal_retried"] for i in (64, 66, 67)), "upload retry")
    require(f[66]["independent_viewmodel_retirement"] and f[67]["retired_names"] > 0 and
            f[68]["retired_effect_names"] > 0 and f[68]["capture_retired_names"] > 0, "retirement")
    require(f[69]["context_recreation"] and f[69]["retired_compute_names"] > 0 and
            all(f[69][k + "_refusal_dispatched"] is False for k in ("fluid", "sort", "transport")),
            "compute")
    preview = source("Preview/ContentPreviewRenderer.cpp")
    require("kMaxTargetSize = 512;" in preview and
            "std::clamp(size, kMinTargetSize, kMaxTargetSize)" in preview and
            "Target.Initialize(clamped)" in preview, "preview clamp")
    peaks = {}
    for case, sides in (("refused_resize", (64, 256)), ("successful_resize", (64, 512))):
        snap = rows[65]["preview_target_overlap"][case]
        images = snap["images"]
        require(not snap["failed_queries"] and not snap["overflow"] and
                sorted((r["width"], r["bits_per_sample"]) for r in images) ==
                sorted((s, bits) for s in sides for bits in (24, 32)) and
                all(r["width"] == r["height"] and r["samples"] == 1 and
                    r["logical_bytes"] == r["width"] ** 2 * r["bits_per_sample"] // 8
                    for r in images) and snap["logical_bytes"] == sum(s*s*7 for s in sides), case)
        peaks[case] = snap["logical_bytes"]
    service = source("Cache/InventoryIconService.cpp")
    body = service[service.index("bool UInventoryIconService::StoreIconTexture("):]
    require("kMaxReadbacks = 256;" in service and "kMaxReadbackSize = 512;" in service and
            body.index("size <= 0") < body.index("Readbacks->Jobs.size() >= kMaxReadbacks || size > kMaxReadbackSize")
            < body.index("jobs.emplace_back") < body.index("requestedBytes = size * size * 4")
            < body.index("glBufferData(GL_PIXEL_PACK_BUFFER") < body.index("allocatedBytes != requestedBytes")
            < body.index("glReadPixels("), "admission")
    q = f[65]
    full = q["full"]
    require(q["job_limit"] == full["unique_objects"] == q["cancelled_names"] == 256 and
            q["side_limit"] == 512 and q["invalid_read_and_extent_rejected"] and
            not full["overflow"] and not full["failed_queries"] and
            0 < full["logical_bytes"] <= q["logical_bytes_upper"] == 256*512*512*4, "queue")
    for i in (70, 71):
        s = f[i]["saturated"]
        c = s["current"]
        frame = f[i]["frame_pixel_bytes"]
        require(frame == f[68]["capture_frame_bytes"] > 0 and
                c["slot_pixel_bytes"] == c["copied_slots"] * frame and
                c["queued_pixel_bytes"] == c["queued_frames"] * frame and
                c["encoder_pixel_bytes"] == frame and
                c["frame_pixel_bytes"] == (c["copied_slots"] + c["queued_frames"] + 1) * frame and
                c["live_bytes"] == c["frame_pixel_bytes"] + c["codec_live_request_bytes"] and
                f[i]["codec_refusal_retried"] and f[i]["verified_receipt"], "frame")
    require(c["metadata_bytes"] == sum(c[k + "_path_bytes"] for k in ("encoder", "queued", "slot"))
            and c["tracked_live_bytes"] == c["live_bytes"] + c["metadata_bytes"] and
            f[71]["file_open_refusal_recovered"], "output")
    return dict(preview_observed=peaks, preview_two_targets_upper_at_32_24_bits=2*512*512*7,
                mixed_pack_bytes=full["logical_bytes"], per_service_pack_upper=q["logical_bytes_upper"],
                rollback_cases=len(cases), W71_saturated_current=c,
                scope="Independent historical samples. No global maximum, physical residency or cross-run total.")


if __name__ == "__main__":
    spec = read(D / "S4_02_A09_RESOURCE_JOIN_2026_12_13.json")
    rows = {int(k): pinned(v) for k, v in spec["inputs"].items()}
    result = verify(rows)
    rejected = []
    for label, path, key, value in (
        ("missing candidate", [65, "preview_target_overlap", "successful_resize"], "images", []),
        ("overflow", [65, "pack_fixture", "full"], "overflow", True),
        ("excess queue", [65, "pack_fixture", "full"], "unique_objects", 257),
        ("duplicate frame", [71, "capture_cpu_fixture", "saturated", "current"], "frame_pixel_bytes",
         result["W71_saturated_current"]["frame_pixel_bytes"] + rows[71]["capture_cpu_fixture"]["frame_pixel_bytes"]),
    ):
        changed = copy.deepcopy(rows)
        target = changed
        for part in path:
            target = target[part]
        target[key] = value
        try:
            verify(changed)
        except ValueError as exc:
            rejected.append([label, str(exc)])
        else:
            raise AssertionError(label)
    print(json.dumps(dict(**result, rejected=rejected), indent=2))
