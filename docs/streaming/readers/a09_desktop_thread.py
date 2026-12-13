"""Join the desktop's linked thread payload to same-phase registered stack owners."""
from a09_visual_join import D, Path, read, verified, digest, json


def measure(report, phase):
    assert report["schema"] == "catalog-runtime-domain.v1" and report["entrypoint"] == "flight"
    assert report["phase"] == phase and report["status"] == "PASS"
    stacks = report["native_thread_stacks"]
    t = stacks["linked_executable_thread_template"]
    assert t["status"] == stacks["status"] == "PASS"
    assert not t["add_to_loader_backing"] and not t["whole_runtime_complete"]
    rows = stacks["owners"]
    n = stacks["registered_threads"]
    assert n == stacks["sampled_stacks"] == stacks["matched_threads"] == t["registered_threads"] > 0
    assert stacks["process_threads"] == n + stacks["unregistered_process_threads"]
    assert rows["main"]["active"] == 1 and rows["job_pool"]["active"] > 0
    for row in rows.values():
        assert row["entered"] - row["retired"] == row["active"] == row["sampled"]
        assert row["peak_active"] >= row["active"] >= 0
        assert 0 <= row["guard_bytes"] <= row["committed_bytes"] <= row["reserved_bytes"]
    assert sum(r["active"] for r in rows.values()) == n
    for field in ("committed_bytes","reserved_bytes"):
        assert sum(r[field] for r in rows.values()) == stacks[field]
    width = t["initialized_per_thread"] + t["zero_fill_per_thread"]
    assert width > 0 and n*width == t["payload_bytes"]
    return dict(width=width,payload=n*width,registered=n,owners=rows,
                per_owner={k:r["active"]*width for k,r in rows.items()},
                outside=stacks["unregistered_process_threads"],
                providers={k:stacks[k]["status"] for k in (
                    "crt_locale_storage","linked_crt_thread_storage","windows_executable_tls_heap")})


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S4_02_A09_DESKTOP_THREAD_2026_12_13.json")
    root = Path(spec["artifacts"])
    build = read(root/"release-provenance.json")
    assert build["config"]=="Release"
    assert digest(Path("bin/Cubatarium.exe")) == build["exe_sha256"]
    verified(spec["prior"])
    verified(spec["source"])
    phases, widths = {}, set()
    for profile in ("stock","cpu"):
        run = root/profile
        route = read(run/"route.json")
        outcome = read(root/(profile+".outcome.json"))
        smoke = read(run/"smoke-verdict.json")
        assert outcome["restored"] and outcome["command"]==spec[profile]["command"]
        assert outcome["source"] == build["source"]["sha256"]
        assert route["exe_sha256"]==build["exe_sha256"] and route["source_world_sha256"]==spec["source_world_sha256"]
        assert route["build_provenance"]["status"]=="PASS"
        for name,value in spec[profile]["env"].items():
            assert route["diagnostic_environment"][name]==value
        for component in ("runtime","normal_shutdown","controller_replay","inspection","qhd_window"):
            assert smoke["components"][component]["status"]=="PASS"
        result = {}
        for phase in spec["phases"]:
            path = root/(profile+"-domain")/("flight-"+phase+".json")
            report = read(path)
            row = measure(report,phase)
            assert row["owners"]["frame_capture"]["active"] == int(phase != "menu")
            assert row["owners"]["audio"]["active"] == 1
            widths.add(row["width"])
            result[phase] = dict(**row,sha256=digest(path))
            t = report["native_thread_stacks"]["linked_executable_thread_template"]
            for field in ("registered_threads","payload_bytes","add_to_loader_backing"):
                old = t[field]
                t[field] = old+1
                try:
                    measure(report,phase)
                except AssertionError:
                    pass
                else:
                    raise AssertionError(field)
                t[field] = old
        phases[profile] = result
        print(profile,[(p,r["registered"],r["payload"],r["owners"]["frame_capture"]["active"]) for p,r in result.items()])
    for phase in spec["phases"]:
        assert phases["stock"][phase]["per_owner"] == phases["cpu"][phase]["per_owner"]
    assert len(widths)==1
    summary = dict(phases=phases,exe=build["exe_sha256"],negative_controls=24,
                   whole_runtime_complete=False,add_to_loader_backing=False)
    (root/"join.json").write_text(json.dumps(summary,indent=2))


if __name__=="__main__":
    main()
