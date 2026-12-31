"""Reconcile recorded TLS checkpoints without transferring observations between runs."""
import json
from pathlib import Path
import sys
from a09_a10_checkpoint import D, PHASES, pinned, read, require
from a09_stack_overlap import run as check_stacks
from a09_tls_current import verify_fixture


def totals(rows):
    return {key: sum(row[key] for row in rows)
            for key in ("blocks", "data_bytes", "heap_overhead_bytes")}


def historical(cp, number):
    tls = cp["module_tls"]
    threads = tls["threads"]
    require(tls["status"] == "PASS" and
            len(threads) == tls["process_threads"] == tls["stable_threads"], "W75 threads")
    by_module = totals([m["storage"] for m in tls["modules"]])
    require(by_module == totals([t["module_blocks"] for t in threads]), "W75 rollup alias")
    # Own executable TLS is already included in the observed module blocks.
    out = dict(pid=cp["process_id"], module_blocks=by_module,
               active_vectors=totals([t["vector"] for t in threads]))
    if number >= 76:
        vectors = cp["replaced_tls_vectors"]
        require(vectors["status"] == "PASS" and vectors["sampled"] and not vectors["limit_reached"]
                and not vectors["unconfirmed"] and vectors["observed_replacements"] ==
                vectors["released"] + vectors["retained"]["blocks"], "W76 replacements")
        out["retained_vectors"] = vectors["retained"]
        out["expansion"] = totals([t["dynamic_expansion"]["storage"] for t in threads])
    if number >= 77:
        slots = cp["slot_storage"]
        require(slots["status"] == "PASS" and slots["process_threads"] == len(threads)
                and out["expansion"] == slots["expansion_arrays"], "W77 expansion alias")
        refs = [slots[k] for k in ("inline_tls", "expanded_tls", "fls")]
        require(all(r["nonzero_values"] == r["default_heap_references"] + r["unmatched_values"]
                    for r in refs), "W77 references")
        require(sum(r["default_heap_references"] for r in refs) ==
                slots["distinct_default_heap_payload"]["blocks"] + slots["payload_aliases"] +
                slots["metadata_aliases"], "W77 shared blocks")
        out["unmatched_references"] = sum(r["unmatched_values"] for r in refs)
    return out


def verify(folder):
    contract = read(D / "S4_02_A09_TLS_COVERAGE_2026_12_13.json")
    history = {}
    missing = []
    for number, ref in enumerate(contract["inputs"], 75):
        cert = pinned(ref)
        for profile in ("flat", "full"):
            key = f"W{number}-{profile}"
            (path,) = [p for p in cert["artifact_sha256"]
                       if p.endswith(f"-{profile}-native/desktop-normal-shutdown.json")]
            report = pinned(dict(path=path, sha256=cert["artifact_sha256"][path]))
            history[key] = {}
            for phase in PHASES:
                if phase not in report:
                    missing.append([key, phase])
                    continue
                history[key][phase] = historical(report[phase]["checkpoint"], number)
            require(len({v["pid"] for v in history[key].values()}) == 1, "process")
    require(missing == [[f"W75-{k}", PHASES[1]] for k in ("flat", "full")], "archive coverage")
    for mode in ("first", "repeat"):
        test = read(folder / (mode + ".json"))
        verify_fixture(test["tls"])
        cases = test["cases"]
        for k in ("limited", "unconfirmed", "unsampled", "unsupported"):
            require(cases[k]["confirmed_retained"] is None and cases[k]["status"] ==
                    ("UNSUPPORTED" if k == "unsupported" else "PARTIAL"), k)
        for k, expected in (("measured_zero", 0), ("retained", 88)):
            require(cases[k]["status"] == "PASS" and
                    cases[k]["confirmed_retained"]["data_bytes"] == expected, k)
    native = folder / "native"
    stack = check_stacks(native)
    flight = read(native / "flight_sim_report.json")["native_thread_stacks_after_loop"]
    require(all(flight[k]["status"] == "PASS" for k in
                ("linked_crt_thread_storage", "crt_locale_storage", "windows_executable_tls_heap")), "W55-W57")
    report = read(native / "desktop-normal-shutdown.json")
    current = {}
    for phase in PHASES:
        cp = report[phase]["checkpoint"]
        vectors = cp["replaced_tls_vectors"]
        require(not vectors["sampled"] and vectors["confirmed_retained"] is None, "unknown retention")
        current[phase] = [cp[k]["status"] for k in ("module_tls", "replaced_tls_vectors", "slot_storage")]
        require(current[phase] == ["UNSUPPORTED"] * 3, "current profile")
    return dict(history=history, missing=missing, current=current, stack=stack,
                provider_complete=False, scope="Historical phase-local comparisons only. "
                "Slot references are not additive with module payload or process totals.")


if __name__ == "__main__":
    print(json.dumps(verify(Path(sys.argv[1])), indent=2))
