"""Reconcile generation lifecycle and named checkpoint fields only."""
from a09_visual_join import D, Path, read, verified, digest, json

PHASES = ("before_window_initialization", "after_window_initialization", "before_owner_release",
          "after_owner_release", "after_context_destroy")


def profile(root, name, spec):
    folder = root / name
    outcome = read(root / (name+".outcome.json"))
    assert outcome["restored"] and outcome["command"] == spec[name]["command"]
    config = folder / ("config.original.json" if name == "full" else "config.flat-publication.json")
    route = read(folder/"route.json")
    assert route["config_sha256"] == digest(config) and read(config)["render"]["lighting_mode"] == name
    assert route["exe_sha256"] == read(root/"release-provenance.json")["exe_sha256"]
    assert route["source_world_sha256"] == read(D/"S4_02_A09_VISUAL_2026_12_13.json")["source_world_sha256"]
    assert route["normal_shutdown"] and "--strict-no-relocation" in route["command"]
    smoke = read(folder/"smoke-verdict.json")
    components = {k:v["status"] for k,v in smoke["components"].items()}
    legacy = read(folder/"legacy-gates.json")
    assert legacy["process_rc"] == 0 and not legacy["hang_killed"]
    assert outcome["exit"] == {"PASS":0,"FAIL":1,"UNTESTED":2}[smoke["status"]]
    failures = {k:[g for g,v in legacy[k].items() if v is False] for k in ("gates","gates_stop")}
    assert smoke["runner_exit_code"] == 1 and any(failures.values())
    assert all(components[k]=="PASS" for k in ("runtime","build_provenance","startup","terrain_save_failure","generation_shutdown","normal_shutdown"))
    terrain = read(folder/"terrain-save-probe/report.json")
    assert terrain["status"] == terrain["generation_producer_retirement"]["status"] == "PASS"
    change = terrain["world_generation_replacement"]
    assert change["status"] == "PASS" and [c["save_failed"] for c in change["cycles"]] == [False,False,True]
    for i,c in enumerate(change["cycles"]):
        assert c["cycle"] == i and c["old_pair_retired"] and c["successor_committed"]
        assert c["parked_polls"] > 0 and c["held_at_least_ms"] >= 200
    scheduler = terrain["streaming_scheduler_reinit"]
    assert scheduler["status"] == "PASS" and scheduler["normal_destruction_joins"] and scheduler["max_visible_pairs"] == 1
    assert len(scheduler["cycles"]) == 3 and all(c["busy_retries"] and c["old_payloads_retired"] and
        c["successor_callbacks"] and c["visible_pairs_upper"] == 1 for c in scheduler["cycles"])
    stop = read(folder/"generation-shutdown.json")
    assert stop["status"] == "PASS" and stop["runner"]["waiting_ticks"] > 0
    for case in ("direct","runner"):
        assert stop[case]["status"] == "PASS" and all(stop[case][k] is True for k in
            ("queued_cancelled","valid_worker_cancellation","no_publication","owners_retired","retired_after_release"))
    desktop = read(folder/"desktop-normal-shutdown.json")
    assert desktop["status"] == "PASS" and desktop["context_released"] and not desktop["whole_runtime_complete"]
    assert not desktop["buffers_after"]["logical_bytes"] and not desktop["images_after"]["logical_bytes"]
    assert len(desktop["owners"]) == 6 and all(o["present_before"] and o["retired_before_context"] for o in desktop["owners"].values())
    phases = {}
    for key in PHASES:
        c = desktop[key]["checkpoint"]
        assert c["status"] == "PASS" and c["driver_complete"] and not c["whole_runtime_complete"]
        p = c["platform_resources"]
        phases[key] = dict(pid=c["process_id"], images=c["module_images"]["status"], tls=c["module_tls"]["status"],
            vector=c["replaced_tls_vectors"]["status"], slots=c["slot_storage"]["status"],
            handles=p["executive_handles"]["status"], files=p["file_resources"]["status"],
            crt=p["file_resources"]["ucrt"]["status"])
    assert len({c["pid"] for c in phases.values()}) == 1
    hashes = {f:digest(folder/f) for f in ("route.json","smoke-verdict.json","generation-shutdown.json",
              "desktop-normal-shutdown.json","terrain-save-probe/report.json")}
    return dict(legacy_failures=failures, flight_exit=smoke["runner_exit_code"], aggregate=smoke["status"], components=components, phases=phases, change=change,
                scheduler=scheduler, stop=stop, hashes=hashes)


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S4_02_A09_PHASE_2026_12_13.json")
    root = Path(spec["artifacts"])
    certs = read(D/"S4_02_A09_OWNERS_2026_12_13.json")["certificates"]
    evidence = {verified(certs[i-1]).name:read(verified(certs[i-1])) for i in range(72,84)}
    provider = read(D/"S4_02_A10_PROVIDER_PROOF_METHOD_2026_12_11.json")
    links = provider["original_measurement_obligation_map"]
    assert len({(r["source"],r["pointer"]) for r in links}) == len(links) == 14
    for link in links:
        obj = evidence[Path(link["source"]).name]
        for part in link["pointer"].split("/")[1:]:
            obj = obj[int(part)] if isinstance(obj,list) else obj[part]
        assert obj == link["original_text"] and link["proof_domains"]
        assert set(link["proof_domains"]) <= {r["id"] for r in provider["rows"]}
    assert read(D/"S4_02_E12_W81_FLAT_SEARCH_PROVIDER_BOUNDARY_2026_11_30.json")["status"] == "SOURCE_BOUNDARY_LOCATED_PROVIDER_BYTES_OPEN"
    fast = read(D/"S4_02_E12_W83_FAST_GENERATION_EXIT_ACCEPTANCE_2026_11_30.json")
    assert fast["root_accepted"] and fast["independent_check"]["status"] == "PASS"
    receipt = fast["actual_cpp_receipt"]
    last = receipt["last_in_process"]
    assert receipt["status"] == "PASS" and not receipt["exit_code"] and last["busy_detach"] and last["owners_retained"]
    assert all(last[k] == receipt["before"][k] and last[k] for k in ("scheduler","populator","control","result_slots","buffer_budget"))
    assert not any(last[k] for k in ("active_published","queued_published","active_token_current","queued_token_current"))
    gpu = read(verified(read(D/"S4_02_A09_GPU_PROGRESS_2026_12_13.json")["verification"]))
    assert gpu["W58"] == "FAIL" and gpu["W79"] == "PASS_FIXTURE_ONLY"
    profiles = {k:profile(root,k,spec) for k in ("full","flat")}
    result = dict(profiles=profiles, original_links=links, fast_exit="historical scoped retained owners only",
                  W79=gpu["W79"], W58=gpu["W58"], provider_complete=False)
    (root/"join.json").write_text(json.dumps(result,indent=2))
    for k,v in profiles.items():
        print(k,v["aggregate"],v["components"],v["phases"]["after_context_destroy"])


if __name__ == "__main__":
    main()
