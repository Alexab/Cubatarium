"""Run the pinned R29B producer and evaluator on the optimized R31 build."""
import sys
import v01_frame_binding_repeat as driver
import v01_frame_evidence as evidence
from v01_removal import D, Path, read, inspect, json, digest
from v01_route_cost import verified


def main():
    spec = read(D/"S6_V01_LAUNCH_R32_2026_12_16.json")
    out = Path(spec["output"])
    for item in ("driver", "evaluator", "previous", "source", "prior"):
        verified(spec[item])
    for item in read(verified(spec["optimized"]))["sources"]:
        verified(item)
    assert driver.source == verified(spec["source"])
    assert driver.base == read(verified(spec["prior"]))
    healthy = read(verified(spec["healthy"]))
    for module in (driver, evidence):
        module.spec, module.out = spec, out
    if sys.argv[1:] == ["--exercise"]:
        driver.exercise()
        return
    assert not sys.argv[1:]
    assert digest(driver.exe) == read(out/"exact-restored-identity.json")["exe"]
    results = {}
    for phase in ("healthy", "one-fault", "exact-restored"):
        root = Path(spec["healthy_root"]) if phase == "healthy" else out/phase
        report = json.loads(json.dumps(inspect(dict(driver.base, artifacts=str(root)))))
        if phase == "healthy":
            assert all(healthy[key] == value for key,value in report.items())
        else:
            (out/(phase+".json")).write_text(json.dumps(report,indent=2))
        results[phase] = evidence.evaluate(phase,root,report)
    (out/"comparison.json").write_text(json.dumps(results,indent=2))
    assert all(r["draw"]["status"] == "PASS" for r in results.values())


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
