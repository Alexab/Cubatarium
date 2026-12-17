"""Join only named engine lifetimes. Unsupported provider observations stay open."""
from a09_visual_join import D, Path, read, verified, digest, json


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    root = Path(read(D / "S4_02_A09_THREAD_TEMPLATE_2026_12_13.json")["artifacts"])
    prior = read(D / "S4_02_A09_OWNERS_ACCEPTANCE_2026_12_13.json")["result"]
    outcome = read(verified(prior["outcomes"]["io-owners"]))
    assert outcome["exit_code"] == 0
    io = read(verified(outcome["report"]))
    files = io["crt_file_tables"]
    assert files["supported"] and files["descriptors_reused"] and files["file_slots_reused"]
    assert files["process_handles_after"] == files["process_handles_before"]
    assert 0 < files["current_requested_heap_upper"] <= files["requested_heap_upper"]
    visual = read(D / "S4_02_A09_GENERATIONS_ACCEPTANCE_2026_12_13.json")
    for report in visual["reports"][:2]:
        paths = read(verified(report))["visual_filesystem_sources"]
        assert paths["status"] == "PASS" and paths["handles_restored"] and paths["overflow_rejected"]
    handles = io["windows_io_resources"]
    assert handles["status"] == "PASS" and handles["duplicate_shared_object"]
    assert handles["same_file_independent_objects"] and not handles["per_object_charge_observed"]
    stacks = io["native_thread_stacks"]
    assert stacks["status"] == "PASS" and stacks["borrowed_stack_deduplicated"]
    assert stacks["handles_restored"] and stacks["retirement_observed"]
    assert stacks["matched_before"] == stacks["matched_after"] < stacks["matched_held"]
    assert stacks["worker_commit_before_growth"] < stacks["worker_commit_in_grown_frame"] <= stacks["worker_reserved_bytes"]
    thread = read(root / "thread.json")
    assert thread["status"] == "PASS" and thread["ordinary_equality_checks"] == 8
    assert thread["ordinary_refusal_prefixes"] and thread["ordinary_query_allocate0"] and not thread["thread_exit_live"]
    t = thread["linked_template"]
    assert t["overflow_rejected"] and t["three_payload"] == 3*(t["initialized"] + t["zero_fill"]) > 0
    missing = {k: io[k]["status"] for k in ("windows_crt_threads","windows_crt_locale","windows_executable_tls")}
    assert t["compiler"] == 195237029 and set(missing.values()) == {"UNSUPPORTED"}
    provider = read(D / "S4_02_A10_PROVIDER_PROOF_METHOD_2026_12_11.json")
    domains = {r["id"]:r["pass_gate"] for r in provider["rows"]}
    owners = read(D / "S4_02_A09_OWNERS_2026_12_13.json")
    rows = {}
    for i, (scope, ids) in enumerate((
        ("CRT file slot reuse", "ALLOCATOR PLATFORM_IO"),
        ("Visual path lifetime", "ENGINE ALLOCATOR PLATFORM_IO"),
        ("Shared versus independent file ownership", "PLATFORM_IO KERNEL"),
        ("Registered stack lifetime", "THREAD KERNEL"),
        ("Thread runtime backing", "ALLOCATOR THREAD"),
        ("Shared locale backing", "ALLOCATOR THREAD"),
        ("Executable thread payload inside loader backing", "THREAD ALLOCATOR")), 51):
        cert = verified(owners["certificates"][i-1])
        assert cert.name.startswith(f"S4_02_E12_W{i}_") and "PASS_E12_OPEN" in read(cert)["status"]
        rows[f"W{i}"] = dict(scope=scope, certificate=cert.name, sha256=digest(cert),
            evidence="scoped_lifetime" if i < 55 else "INCOMPLETE",
            outstanding={"P_"+k:domains["P_"+k] for k in ids.split()})
    result = dict(rows=rows, unsupported=missing, fixture=thread, io=outcome["report"],
                  matched_totals=domains["P_MATCHED_TOTALS"], whole_runtime_complete=False)
    (root / "join.json").write_text(json.dumps(result, indent=2))
    print("W51-W54 scoped. W55-W57 incomplete.", missing)


if __name__ == "__main__":
    main()
