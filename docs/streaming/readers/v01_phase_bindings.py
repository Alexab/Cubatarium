"""Join candidate requirements to scoped receipts without issuing acceptance."""
from collections import Counter
from v01_route_cost import verified
from v01_removal import D, read, json

if not __debug__:
    raise RuntimeError("Enable assertions")
spec = read(D/"S6_V01_LAUNCH_R38_2026_12_16.json")
matrix = read(verified(spec["matrix"]))
cards = {int(k): read(verified(v)) for k, v in spec["cards"].items()}
assert cards[34]["matrix"] == spec["matrix"]
optics = read(verified(cards[3]["output"]))
rows = {r["id"]: r for r in matrix["rows"]}
assert len(rows) == len(matrix["rows"]) == 50
coverage = {key: [] for key in rows}


def join(path, group):
    if isinstance(group, dict):
        for name, items in group.items():
            join(path+"/"+name, items)
    else:
        assert isinstance(group, list) and group
        for key in group:
            coverage[key].append(path)


join("coverage_map", matrix["coverage_map"])
assert all(coverage.values())
chain = cards[35]["runs"]
previous = None
for stage in ("edit-return", "edit-cold-reload", "removal-return", "removal-cold-reload"):
    link = chain["source-"+stage]
    h = link["handoff"]
    assert read(verified(link["receipt"])) == h
    if previous:
        assert (h["source"], h["before"]) == (previous["target"], previous["after"])
    previous = h

counts = Counter()
out = {}
for key, row in rows.items():
    phases = row["phases"]
    assert phases and len(set(phases)) == len(phases)
    if key.startswith("optics-"):
        assert phases == ["observer-ON", "observer-OFF"]
    elif key.endswith("-source-edit-removal-chain"):
        assert phases == ["edit-return", "edit-cold-reload", "removal-return", "removal-cold-reload"]
    elif key.startswith("negative-"):
        assert phases == ["healthy", "one-fault", "exact-restored"]
    elif not key.startswith("long-matched-"):
        assert phases == ["normal"]
    item = dict(requirements=coverage[key], backend=row["backend_profile"], phases=phases,
                candidate_gaps=row["blocking_fields"], accepted=False)
    if key in cards[34]["controls"]:
        group = "R34 scoped controls"
        control = cards[34]["controls"][key]
        runs = control["runs"]
        assert set(runs) == set(phases)
        assert [runs[p]["expected"] for p in phases] == ["PASS", "FAIL", "PASS"]
        item.update(property=control["property"], scope=control["scope"],
                    aggregates={p:runs[p]["aggregate"] for p in phases},
                    remaining="Final backend, inspection and aggregate gates")
    elif key in chain:
        group = "R35 GPU material chain"
        item.update(aggregate=chain[key]["handoff"]["aggregate"],
                    remaining="Original route visual and performance evidence")
        if key in cards[37]["results"]:
            supplemental = cards[37]["results"][key]
            assert all(supplemental[k]["status"] == "PASS" for k in ("camera","draw"))
            assert cards[35]["results"]["results"][key]["draw"]["status"] == "UNTESTED"
            item.update(original_draw="UNTESTED", supplemental_draw="PASS")
    elif key in optics["entries"]:
        entry = optics["entries"][key]
        assert entry["phases"] == phases and entry["backend"] == item["backend"]
        if entry["ray"]:
            group = "R3 fixed ray"
            model = optics["models"][entry["ray"]]
            item.update(input_pose={k:model[k] for k in ("camera","yaw","pitch")},
                        remaining="Native fixture, matched ON/OFF capture and full image reference")
        else:
            group = "Transition route open"
            assert entry["scene"] == "air-water-surface-transition"
            item.update(remaining="Natural movement across water surface and matched frame references")
    elif key in cards[1]["commands"]:
        group = "R1 CLI"
        item.update(remaining="Final save, component references and release binding")
        if key in cards[2]["results"]:
            assert cards[2]["results"][key]["pose"]["frames"]["status"] == "PASS"
            group = "R2 QHD pose"
            item.update(remaining="2k image reference and final paired capture")
    elif key == "desktop-cpu-full-direct-source-edit-removal-chain":
        group = "R12 CPU commands"
        commands = [c for c in cards[12]["commands"] if c["profile"] == item["backend"]]
        assert [c["stage"] for c in commands] == ["source-"+p for p in phases]
        item.update(remaining="Native CPU direct chain within 900 seconds")
    elif key.startswith("gles-full-"):
        group = "GLES producer open"
        item.update(remaining="GLES native runner, save handoffs and parity evidence")
    elif key.startswith("long-matched-"):
        group = "V12 protocol"
        assert phases == ["matched-baseline","candidate"]
        item.update(remaining="V12 protocol and C_PROVIDER agreement before measurement")
    else:
        group = "Dedicated adapter"
        item.update(remaining={"air-pocket-load":"Native pocket load and independent reference",
                               "ecology-full-original":"Full ecology fixture and original thresholds"}[key])
    counts[group] += len(phases)
    item["evidence_class"] = group
    out[key] = item

assert len(cards[1]["commands"]) == 14 and len(chain) == 4
assert set(cards[37]["results"]) == {"source-edit-return","source-removal-return"}
assert counts["Transition route open"] == 6 and counts["R2 QHD pose"] == 2
assert counts["V12 protocol"] == 4 and sum(counts.values()) == 88
assert counts["R34 scoped controls"] == 18 and counts["R3 fixed ray"] == 30
print(json.dumps(dict(phase_counts=counts, rows=out)))
