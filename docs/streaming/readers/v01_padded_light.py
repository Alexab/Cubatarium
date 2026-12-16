"""Evaluate the ordinary post-optimization build on the R26 saved route."""
from v01_removal import inspect, read, D, Path, json, digest
from v01_route_cost import analyze, verified

if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec=read(D/"S6_V01_LAUNCH_R31_2026_12_16.json")
    root=Path(spec["artifacts"])
    route=read(verified(spec["route"]))
    assert route["command"][:6]+route["command"][7:]==spec["command"][:6]+spec["command"][7:]
    def ref(p):
        return dict(path=str(p),sha256=digest(p))
    result=inspect(dict(route,artifacts=str(root)))
    inputs=dict(bot=ref(root/"diagnostic_bot.jsonl"),runner=ref(root/"runner.log"),
                logs=list(map(ref,sorted((root/"logs").glob("*.log.INFO.*")))),
                perf=ref(next((root/"logs").glob("perf*.jsonl"))))
    result.update(cost=analyze(inputs),inputs=inputs)
    print(json.dumps(result,indent=2))
    assert all(v=="PASS" for k,v in result["components"].items() if k not in ("performance","visual"))
    assert all(result[k]["status"]=="PASS" for k in ("camera","draw","lifecycle"))
