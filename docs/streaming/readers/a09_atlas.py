"""Join selected renderer lifetimes. No inferred driver release or native acceptance."""
from a09_visual_join import D, Path, read, verified, digest, json

PAIRS = [('gui_gpu_fixture','gui_gpu_storage'),('preview_fixture','preview_gpu_storage'),('pack_fixture','inventory_icon_service_owner'),('actor_fixture','actor_gpu_storage'),('geometry_fixture','geometry_gpu_storage'),('effects_and_capture_fixture','effects_gpu_storage'),('compute_fixture','compute_gpu_storage'),('capture_cpu_fixture','flight_capture_cpu_storage'),('capture_cpu_fixture','flight_capture_cpu_storage')]


def capture(row):
    assert row["codec_refusal_retried"] and row["file_open_refusal_recovered"]
    assert row["verified_receipt"] and row["verified_images"] == 8 and row["retired_gpu_buffers"] == 3
    live = row["saturated"]["current"]
    assert (live["active_slots"], live["queued_frames"], live["encoder_receipt"]) == (3,4,1)
    assert live["frame_pixel_bytes"] == 8 * row["frame_pixel_bytes"]
    assert live["metadata_bytes"] == sum(live[k+"_path_bytes"] for k in ("encoder","queued","slot"))
    assert live["tracked_live_bytes"] == live["live_bytes"] + live["metadata_bytes"]
    for key, counts in (("after_shutdown",(8,8,16,0)),("recovery_after_shutdown",(2,1,2,1))):
        data = row[key]
        assert not any(data["current"].values()) and data["file_opens"] == data["file_closes"]
        assert not data["file_close_failures"] and data["peak_open_files"] == 1
        assert tuple(data[k] for k in ("accepted_frames","persisted_frames","file_opens","file_open_failures")) == counts
    return dict(saturated=live, service_inline=row["after_shutdown"]["service_inline_bytes"])


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_ATLAS_2026_12_13.json")
    root = Path(spec["artifacts"])
    certs = read(D / "S4_02_A09_OWNERS_2026_12_13.json")["certificates"]
    original = {i:read(verified(certs[i-1])) for i in range(59,72)}
    gpu = read(D / "S4_02_A09_GPU_PROGRESS_2026_12_13.json")
    for link in gpu["reports"]:
        verified(link)
    joined = read(verified(gpu["verification"]))
    assert joined["W58"] == "FAIL" and joined["W61"] == "PASS_MIP_ONLY"
    assert joined["W59"] == joined["W60"] == "PASS_FIXTURE_ONLY"
    for name, cmd in spec["commands"].items():
        outcome = read(root / (name+".outcome.json"))
        assert outcome["command"] == cmd and outcome["exit"] == 0
        verified(outcome["log"])
    peak, late, ordinary = (read(root/(name+".json")) for name in ("peak","late","ordinary"))
    assert peak == original[61]["atlas_peak_fixture"] and peak["rollback"] and peak["cleaned"]
    assert late["status"] == ordinary["status"] == "PASS" and ordinary["failed_cases"] == 0
    assert len(late["cases"]) == 2 and {c["reject_transfer"] for c in late["cases"]} == {True,False}
    for c in late["cases"]:
        assert all(c[k] for k in ("bounded_and_retired","cleared","error_drained","exact_retry_with_same_names",
            "first_write_visible_before_failure","pack_restored","predecessor_exact","rejected","staged_candidate_retired"))
        assert 0 < c["ordinary_peak"] <= c["ordinary_upper"]
    assert ordinary["ordinary_refusal_and_exact_retry_cases"] >= original[62]["ordinary_publication_refusal_and_retry_cases"]
    assert ordinary["decoder_refusal_and_exact_retry_cases"] and ordinary["graph_final_zero"]
    assert ordinary["changed_real_GL_pixel_rejected"] and ordinary["retained_and_independent_pixel_oracles"]
    refs = read(D / "S4_02_A09_GENERATIONS_ACCEPTANCE_2026_12_13.json")["reports"][:2]
    assert len({ref["path"] for ref in refs}) == 2
    checks = []
    for ref in refs:
        report = read(verified(ref))
        assert report["status"] == "PASS" and report["selected_final_live"] == 0
        for i,(field,key) in enumerate(PAIRS,63):
            current = report[key]
            assert current["status"] == "PASS"
            previous = original[i][field]
            if i == 65:
                assert current["shared_gpu_readback"] == original[i]["shared_pack_fixture"]
                current = current["gpu_readback"]
            if i == 67:
                roles = current["alias"]["roles"]
                for name in set(roles) - set(previous["alias"]["roles"]):
                    assert roles.pop(name) == {"logical_bytes":0,"objects":0}
            if i < 70:
                assert current == previous, i
            else:
                assert current["frame_pixel_bytes"] == previous["frame_pixel_bytes"]
                assert current["verified_images"] == previous["verified_images"]
        checks.append(capture(report["flight_capture_cpu_storage"]))
    result = dict(reports=refs, capture=checks, upload=peak["simultaneous_logical_bytes"], late=late["cases"],
                  ordinary=ordinary["ordinary_refusal_and_exact_retry_cases"],
                  decoder=ordinary["decoder_refusal_and_exact_retry_cases"],
                  rows={f"W{i}":dict(certificate=certs[i-1], residuals=original[i]["remaining_measurements"])
                        for i in original}, W58=joined["W58"])
    (root/"join.json").write_text(json.dumps(result, indent=2))
    print("PASS scoped renderer controls W59-W71. W58 FAIL retained.")


if __name__ == "__main__":
    main()
