"""Join recorded Release checkpoint windows without inferring provider bounds."""
import hashlib
import json
from pathlib import Path

D = Path(__file__).resolve().parents[1]
PHASES = ("before_window_initialization", "after_window_initialization",
          "before_owner_release", "after_owner_release", "after_context_destroy")


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def pinned(ref):
    path = Path(ref["path"])
    require(hashlib.sha256(path.read_bytes()).hexdigest() == ref["sha256"], str(path))
    return read(path)


def inventory(contract, plan):
    card = plan["steps"][8]
    require(card["id"] == "A09", "card")
    evidence = {}
    witnesses = []
    for name, ref in contract["inputs"].items():
        entry = card[name]
        require(entry["receipt"] == ref, name)
        evidence[name] = receipt = pinned(ref)
        if "required_postcommit_witness" in entry:
            spec = entry["required_postcommit_witness"]
            witness = read(spec["path"])
            require(witness["status"] == spec["status"] and witness["clean"] and
                    witness["receipt"]["sha256"] == ref["sha256"], name)
            witnesses.append(dict(name=name, head=witness["head"]))
    source = evidence["owner_index"]["result"]
    groups = {}
    cases = []
    links = ["bound", "logger_rollback main_log sites text prune bound", "allocator",
             "storage", "worlds", "io", "gui",
             "generations visual_join item_stage item_generation preview_join item_view item_overlap lab_pair",
             "thread_template desktop_thread fluid_owner sky_owner diagnostic_thread",
             "gpu", "atlas gpu", "phase thread_template gpu", "phase"]
    gaps = {"W51-W57": "W55-W57 unsupported runtime backing",
            "W58": "FAIL driver retirement",
            "W72-W81": "W75-W77 unsupported backing and indirect owner gaps"}
    for (group, _, gate), names in zip(source["groups"], links, strict=True):
        edges = group.split("-")
        ids = [f"W{i:02}" for i in range(int(edges[0][1:]), int(edges[-1][1:]) + 1)]
        cases.extend(ids)
        groups[group] = dict(ids=ids, gate=gate, disposition=gaps.get(group, "scoped lifetimes only"),
                             evidence={n: evidence[n]["status"] for n in names.split()})
    require(cases == card["case_ids"] == [f"W{i:02}" for i in range(1, 84)], "W partition")
    require(len(groups) == 13 and gaps.keys() <= groups.keys(), "groups")
    require(evidence["gpu"]["result"]["W58"] == "FAIL", "W58 must remain visible")
    method = pinned(contract["method"])
    obligations = evidence["input_join"]["obligations"]
    require(obligations == method["original_measurement_obligation_map"] and len(obligations) == 14,
            "obligation map")
    domains = {r["id"]: dict(gate=r["pass_gate"], missing=r["missing_proof"], obligations=[],
                             approved=r["method_approved"]) for r in method["rows"]}
    seen = set()
    for i, row in enumerate(obligations):
        key = row["source"], row["pointer"]
        _, field, index = key[1].split("/")
        require(key not in seen and read(key[0])[field][int(index)] == row["original_text"], key)
        seen.add(key)
        for domain in row["proof_domains"]:
            domains[domain]["obligations"].append(i)
    require(len(domains) == 8 and all(x["obligations"] for x in domains.values()), "domain coverage")
    return dict(groups=groups, witnesses=witnesses, domains=domains), evidence, method


def validate(window, rows, domain):
    seen = set()
    for row in rows:
        for field in ("process", "phase", "build", "world", "sequence"):
            require(window[field] == row[field], field)
        require(row["domain"] == domain, "mixed domains")
        require(row["identity"] not in seen, "duplicate backing")
        seen.add(row["identity"])
        require(row["kind"] != "stack" or domain == "registered_stack_reserved_committed", "stack")
        require(domain != "requested_data_upper" or row["kind"] == "source_upper", "observed upper")
        require(type(row["value"]) is int and row["value"] >= 0 and row["kind"] != "opaque",
                "unattributed")


def controls(window, row, method):
    requested = "requested_data_upper"
    tests = [(k, [dict(row, **{k: None})], row["domain"]) for k in ("process", "phase", "world", "build")]
    tests += [("stack", [dict(row, domain=requested, kind="stack")], requested),
              ("duplicate backing", [row, row], row["domain"]),
              ("mixed domains", [row], "kernel_charge"),
              ("observed upper", [dict(row, domain=requested)], requested),
              ("unattributed", [dict(row, kind="opaque", value=0)], row["domain"])]
    rejected = []
    for reason, rows, domain in tests:
        try:
            validate(window, rows, domain)
        except ValueError as exc:
            require(str(exc) == reason, reason)
            rejected.append(reason)
        else:
            raise ValueError("accepted " + reason)
    require(len(method["negative_controls_required"]) == 6, "control contract")
    return rejected


def profile(name, refs, evidence, method):
    data = {k: pinned(v) for k, v in refs.items()}
    route = data["route.json"]
    desktop = data["desktop-normal-shutdown.json"]
    build = route["build_provenance"]
    require(build["status"] == desktop["status"] == "PASS" and
            data["flight_sim_report.json"]["world"] == route["fixture_world"], name)
    if name != "lab":
        hashes = evidence["phase"]["result"]["profiles"][name]["hashes"]
        for file in ("route.json", "desktop-normal-shutdown.json", "smoke-verdict.json"):
            require(hashes[file] == refs[file]["sha256"], file)
    else:
        require(refs["route.json"] in evidence["lab_pair"]["reports"], "lab")
    record = build["record"]
    pid = desktop[PHASES[0]]["checkpoint"]["process_id"]
    result = []
    for seq, phase in enumerate(PHASES):
        sample = desktop[phase]
        cp, gpu = sample["checkpoint"], sample["windows_gpu_memory"]
        require(cp["process_id"] == pid and cp["status"] == gpu["status"] == "PASS", phase)
        window = dict(process=pid, phase=phase, sequence=seq,
                      build=[record["source"]["sha256"], record["exe_sha256"]],
                      world=[route["fixture_world"], route["source_world_sha256"]])
        rows = []
        for side in ("before", "after"):
            require(cp[side]["observed"], side)
            for domain, field in (("process_private_commit", "private_commit_bytes"),
                                  ("working_set", "working_set_bytes")):
                row = dict(window, domain=domain, kind="observed", identity=side, value=cp[side][field])
                validate(window, [row], domain)
                rows.append(row)
        segments = []
        for adapter in gpu["adapters"]:
            for node in adapter["nodes"]:
                for segment in ("local", "non_local"):
                    r = node[segment]
                    require(r["observed"], segment)
                    key = (adapter["luid_high"], adapter["luid_low"], node["physical_adapter_index"], segment)
                    segments.append(dict(window, domain="WDDM_per_segment_usage", identity=key,
                                         kind="observed", value=r["current_usage_bytes"]))
        require(segments, phase)
        validate(window, segments, "WDDM_per_segment_usage")
        platform = cp["platform_resources"]
        result.append(dict(window=window, samples=[{k: v for k, v in r.items() if k not in window}
                                                   for r in rows + segments],
                           tls=cp["module_tls"]["status"], slots=cp["slot_storage"]["status"],
                           crt=platform["file_resources"]["ucrt"]["status"],
                           handles=platform["executive_handles"]["status"],
                           stack_join="INCOMPLETE", resource_attribution="INCOMPLETE",
                           rejected=controls(window, rows[0], method)))
    return dict(windows=result, smoke=data["smoke-verdict.json"]["status"])


if __name__ == "__main__":
    contract = read(D / "S4_02_A09_A10_CHECKPOINT_2026_12_13.json")
    out, evidence, method = inventory(contract, read(D / "ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json"))
    require(set(contract["runs"]) == {"full", "flat", "lab"}, "profiles")
    out["profiles"] = {k: profile(k, refs, evidence, method) for k, refs in contract["runs"].items()}
    out.update(status="INCOMPLETE", A09_complete=False, A10_complete=False,
               scope="Recorded checkpoint windows only. No simultaneous sample, attributed allocation, source bound or approval inferred.")
    with (Path(contract["artifacts"]) / contract["output"]).open("x", encoding="utf8") as f:
        json.dump(out, f, indent=2)
    print("83 cases, 14 obligations, 15 windows, 9 rejected controls per window. INCOMPLETE")
