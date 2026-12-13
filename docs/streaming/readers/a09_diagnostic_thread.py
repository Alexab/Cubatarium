"""Check opt-in runtime owners without adding payload to loader backing."""
from a09_desktop_thread import D, Path, read, verified, digest, json, measure


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S4_02_A09_DIAGNOSTIC_THREAD_2026_12_13.json")
    verified(spec["prior"])
    root = Path(spec["artifacts"])
    build = read(root/"release-provenance.json")
    outcome = read(root/"stock.outcome.json")
    route = read(root/"stock/route.json")
    smoke = read(root/"stock/smoke-verdict.json")
    assert build["config"]=="Release" and route["exe_sha256"]==build["exe_sha256"]
    assert route["build_provenance"]["status"]=="PASS" and outcome["restored"]
    assert outcome["source"]==build["source"]["sha256"]
    assert outcome["command"]==spec["stock"]["command"]
    assert route["source_world_sha256"]==spec["source_world_sha256"]
    for k,v in spec["stock"]["env"].items():
        assert route["diagnostic_environment"][k]==v
    for name in ("runtime","normal_shutdown","controller_replay","inspection","qhd_window"):
        assert smoke["components"][name]["status"]=="PASS"
    assert (root/"watchdog.log").read_text().startswith("watchdog_start ")
    phases = {}
    for phase in spec["phases"]:
        path = root/"stock-domain"/("flight-"+phase+".json")
        row = measure(read(path),phase)
        phases[phase] = dict(**row,sha256=digest(path))
        for name in ("profiler","profiler_timer"):
            owner = row["owners"][name]
            assert owner["entered"] == owner["peak_active"] == 1 and not owner["borrowed"]
            if phase=="menu":
                assert owner["active"]==1 and owner["reserved_bytes"]>0
            if phase=="terminal":
                assert owner["retired"]==1 and owner["reserved_bytes"]==0
        if phase!="menu":
            for name in ("frame_watchdog","frame_capture"):
                owner = row["owners"][name]
                assert owner["entered"]==owner["peak_active"]==owner["active"]==1
                assert not owner["borrowed"] and owner["reserved_bytes"]>0
        print(phase,row["registered"],row["payload"],row["providers"])
    assert len({r["width"] for r in phases.values()})==1
    summary = dict(phases=phases,exe=build["exe_sha256"],whole_runtime_complete=False,
                   add_to_loader_backing=False,smoke=smoke["status"])
    (root/"join.json").write_text(json.dumps(summary,indent=2))


if __name__=="__main__":
    main()
