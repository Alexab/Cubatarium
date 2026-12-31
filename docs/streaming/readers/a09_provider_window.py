"""Reconcile one process across the finite A09/A10 proof table, without new sampling."""
import json
from copy import deepcopy
from a09_a10_checkpoint import D, PHASES, Path, controls, pinned, read, require, validate
from a09_dynamic_stores import run as dynamic_run


def obligations(spec, method, domains):
    sources = {k: pinned(v) for k, v in spec["originals"].items()}
    remaining = {(k, "/remaining_measurements/" + str(i)): text
                 for k, src in sources.items() for i, text in enumerate(src["remaining_measurements"])}
    result = []
    for row in method["original_measurement_obligation_map"]:
        key = row["source"], row["pointer"]
        require(remaining.pop(key, None) == row["original_text"], "original")
        ids = row["proof_domains"]
        require(ids and set(ids) <= domains.keys(), "missing domain")
        result.append(dict(**row, status="INCOMPLETE", failed_dependencies=[k for k in ids if domains[k]["status"] == "FAIL"]))
    require(not remaining and len(result) == 14, "coverage")
    return result


def matched(sample, stack, window, method):
    cp, gpu = sample["checkpoint"], sample["windows_gpu_memory"]
    require(cp["process_id"] == window["process"] and cp["status"] == gpu["status"] == "PASS", "process")
    address = cp["address_space"]
    require(address["status"] == "PASS" and
            address["range_bytes"] == address["inspected_bytes"] ==
            sum(address[k + "_bytes"] for k in ("free", "reserved", "committed")) and
            address["committed_bytes"] == sum(address[k + "_committed_bytes"]
                                              for k in ("image", "mapped", "private", "other")), "address")
    registered = cp["registered_stack_window"]
    owners = registered["owners"].values()
    require(registered["status"] == "PASS" and registered["stable"] and
            stack["active"] == registered["registered"] == sum(v["active"] for v in owners) and
            stack["reserved"] == sum(v["reserved_bytes"] for v in owners) and
            stack["committed_within_reserved"] == sum(v["committed_bytes"] for v in owners) and
            stack["guard_within_committed"] == sum(v["guard_bytes"] for v in owners) and
            stack["template_within_loader"] == registered["linked_template"]["payload_within_loader_bytes"],
            "nested stack")
    counters = {}
    for domain, field in (("process_private_commit", "private_commit_bytes"), ("working_set", "working_set_bytes")):
        readings = []
        for side in ("before", "after"):
            require(cp[side]["observed"], side)
            row = dict(window, identity=side, domain=domain, kind="observed", value=cp[side][field])
            validate(window, [row], domain)
            readings.append(row["value"])
        counters[domain] = readings
    segments = []
    for adapter in gpu["adapters"]:
        for node in adapter["nodes"]:
            for kind in ("local", "non_local"):
                require(node[kind]["observed"], "segment")
                identity = (adapter["luid_high"], adapter["luid_low"], node["physical_adapter_index"], kind)
                segments.append(dict(window, identity=identity, domain="WDDM_per_segment_usage",
                                     kind="observed", value=node[kind]["current_usage_bytes"]))
    require(segments, "segments")
    validate(window, segments, "WDDM_per_segment_usage")
    platform = cp["platform_resources"]
    opaque = {key: cp[key]["status"] for key in ("module_tls", "slot_storage", "replaced_tls_vectors")}
    opaque["ucrt"] = platform["file_resources"]["ucrt"]["status"]
    require(set(opaque.values()) == {"UNSUPPORTED"}, "provider status changed")
    return dict(window=window, counters_before_after=counters, registered_stack=stack,
                address_reserved=address["reserved_bytes"], address_committed=address["committed_bytes"],
                segments=[dict(identity=r["identity"], usage=r["value"]) for r in segments],
                handle_status=platform["executive_handles"]["status"],
                opaque={k: dict(status=v, bytes=None) for k, v in opaque.items()},
                rejected=controls(window, row, method))


def validate_join(rows, epoch):
    for phase, row in rows.items():
        w = row["window"]
        require(w["phase"] == phase and w["sequence"] == PHASES.index(phase), "phase")
        require(w["world_epoch"] == (epoch if phase in PHASES[2:4] else None), "epoch")
        require(all(v["status"] == "UNSUPPORTED" and v["bytes"] is None
                    for v in row["opaque"].values()), "opaque zero")
        require(set(row["counters_before_after"]) == {"process_private_commit", "working_set"},
                "stack double charge")


def run():
    spec = read(D / "S4_02_A09_PROVIDER_WINDOW_2026_12_13.json")
    method = pinned(spec["method"])
    evidence = {k: pinned(v["receipt"]) for k, v in spec["inputs"].items()}
    for key, receipt in evidence.items():
        require(receipt["status"] == spec["inputs"][key]["status"], key)
    old = evidence["checkpoint"]
    groups = old["groups"]
    require(len(groups) == 13 and sorted(k for g in groups.values() for k in g["ids"]) ==
            [f"W{i:02}" for i in range(1, 84)], "W coverage")
    groups["W51-W57"]["disposition"] = "Scoped W55-W57 receipts only. No process-wide internal widths."
    for group, keys in (("W51-W57", ("stack_window", "stack_overlap", "crt_current", "tls_current")),
                        ("W72-W81", ("tls_coverage",)), ("W58", ("w58_detach",)),
                        ("W59-W71", tuple(k for k in evidence if k in (
                            "gl_owner_join", "gl_roles", "pool_growth", "pool_budget", "resource_join",
                            "actor_cache", "glyph_replace", "geometry_stream", "effects_compute",
                            "gl_identity", "batch_membership", "dynamic_stores")))):
        groups[group]["new_scoped_evidence"] = {k: evidence[k]["status"] for k in keys}
    w58 = evidence["w58_detach"]["result"]
    drops = {k: v["retirement_drop"] for k, v in w58["cases"].items() if v["status"] == "FAIL"}
    require(len(drops) == 4 and max(drops.values()) < w58["threshold"] == 16777216, "driver")
    domains = {r["id"]: dict(status="FAIL" if r["id"] == "P_DRIVER" else "INCOMPLETE",
                             approved=r["method_approved"], gate=r["pass_gate"], missing=r["missing_proof"])
               for r in method["rows"]}
    require(len(domains) == 8 and domains.keys() == old["domains"].keys() and
            not any(r["approved"] for r in domains.values()), "domains")
    original = obligations(spec, method, domains)
    dynamic = evidence["dynamic_stores"]
    files = {Path(r["path"]).name: r for r in dynamic["reports"]}
    ref = files["desktop-normal-shutdown.json"]
    folder = Path(ref["path"]).parents[1]
    require(dynamic_run(folder) == dynamic["result"], "dynamic replay")
    report, route = pinned(ref), pinned(files["route.json"])
    current = dynamic["result"]["window"]
    epoch = report["world_epoch"]
    require(epoch == current["identity"]["world_epoch"] > 0, "world epoch")
    phases = {}
    for seq, phase in enumerate(PHASES):
        # The world epoch is witnessed at release only, never inferred at startup.
        window = dict(process=current["owner_window"]["pid"], phase=phase, sequence=seq,
                      world_epoch=epoch if seq in (2, 3) else None,
                      build=[current["source_sha256"], route["exe_sha256"]],
                      world=[route["fixture_world"], current["world_sha256"]])
        phases[phase] = matched(report[phase], current["startup"]["summary"]["phases"][phase], window, method)
    validate_join(phases, epoch)
    rejected = []
    for reason in ("epoch", "opaque zero", "stack double charge", "missing domain"):
        bad = deepcopy(phases)
        target = bad[PHASES[2]]
        try:
            if reason == "epoch":
                target["window"]["world_epoch"] += 1
            elif reason == "opaque zero":
                target["opaque"]["module_tls"]["bytes"] = 0
            elif reason == "stack double charge":
                target["counters_before_after"]["stack"] = target["registered_stack"]["reserved"]
            else:
                obligations(spec, method, {k: v for k, v in domains.items() if k != "P_GL_RESOURCE"})
            validate_join(bad, epoch)
        except ValueError as exc:
            require(str(exc) == reason, reason)
            rejected.append(reason)
        else:
            raise AssertionError(reason)
    return dict(groups=groups, domains=domains, original=original, phases=phases, controls=rejected,
                retirement_drops=drops, threshold=w58["threshold"], gaps=evidence["tls_coverage"]["gaps"],
                gl_release_window=current["owner_window"], dynamic=dynamic["result"]["dynamic"],
                scope="Counters bracket each checkpoint. Stack commitment is nested. No sums across "
                      "domains or runs. Release epoch identifies retiring resources only. Historical W58 "
                      "failure is preserved separately. Method approval and global proof remain open.")


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
