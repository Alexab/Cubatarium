"""Join the six scoped controls without changing matrix membership or smoke gates."""
import hashlib
from v01_removal import D, Path, read, json, digest
from v01_route_cost import verified

spec=read(D/"S6_V01_LAUNCH_R34_2026_12_16.json")
out=Path(spec["output"])
cases={"hidden-face":(17,"shader omission","depth"),
       "zero-blocklight":(16,"shader transport","rgb"),
       "stale-removal":(27,"CPU emitter","camera, bound field and rgb"),
       "air-without-field":(28,"camera consumer handle","camera owner"),
       "wrong-binding":(32,"draw capture consumer","binding frame"),
       "corrupt-reference":(33,"private material texture","authored rgb")}
phases=["healthy","one-fault","exact-restored"]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def inspect_run(root, row, report, phase, number):
    for filename,expected in report["hashes"].items():
        assert digest(root/filename)==expected,(root,filename)
    route=read(root/"route.json")
    smoke=read(root/"smoke-verdict.json")
    comp=smoke["components"]
    for k in ("runtime","build_provenance","normal_shutdown","startup"):
        assert comp[k]["status"]=="PASS",(root,k)
    if number==17:
        assert route["startup_only"] and comp["observation"]["status"]=="PASS"
    else:
        assert comp["route"]["status"]=="PASS"
    assert route["world_seed"]==row["seed"]
    scene=route["source_observation_scene"] or route["fixture_scene"]
    assert scene["starting_eye"]==row["pose"]["position"]
    assert all(route[k]==row["pose"][k] for k in ("yaw","pitch"))
    cmd=route["command"]
    assert float(cmd[cmd.index("--process-timeout")+1])==row["functional_timeout_seconds"]
    assert "--normal-shutdown" in cmd
    proof=route["build_provenance"]
    record=proof["record"]
    assert record["config"]=="Release" and record["exe_sha256"]==route["exe_sha256"]
    source=record["source"]
    assert sha(json.dumps(source["files"],sort_keys=True,separators=(",",":")).encode())==source["sha256"]
    dest=out/row["id"]/phase/"release-provenance.json"
    dest.parent.mkdir(parents=True,exist_ok=True)
    data=(json.dumps(record,indent=2)+"\n").encode()
    if sha(data)!=proof["record_sha256"]:
        data=data.replace(b"\n",b"\r\n")
    assert sha(data)==proof["record_sha256"]
    dest.write_bytes(data)
    assert digest(root/"config.unpacked-meshing.json")==route["config_sha256"]
    assert digest(root/"bot-route.json")==route["bot_route_sha256"]
    backend=set()
    for path in (root/"logs").glob("*.log.INFO.*"):
        with path.open(errors="replace") as stream:
            for line in stream:
                if "[RenderBackend] Bound " in line:
                    backend.add(line.split("[RenderBackend] Bound ",1)[1].strip())
    assert backend=={"mesher=cpu_greedy store=cpu_staging cull=cpu_frustum"},backend
    flight=read(root/"flight_sim_report.json")
    assert flight["diagnostic_relocations_after_start"]==0 and flight["exit_code"]==0
    failed={k for k,v in comp.items() if v["status"]=="FAIL"}
    assert failed==({"fixture_floor_rgb"} if number==16 and phase=="one-fault" else set())
    perf=Path(flight["perf_jsonl"])
    assert perf.resolve().parent==(root/"logs").resolve()
    files={p.name:digest(p) for p in (root/"route.json",root/"bot-route.json",
           root/"config.original.json",root/"flight_sim_report.json",root/"smoke-verdict.json",perf)}
    bot=root/"diagnostic_bot.jsonl"
    if bot.exists():
        files[bot.name]=digest(bot)
    return dict(root=str(root),files=files,backend=sorted(backend),argv=cmd,
                config=route["config_sha256"],save=route["source_world_sha256"],
                prepared=route["prepared_world_sha256"],exe=record["exe_sha256"],
                source=source["sha256"],provenance=proof["record_sha256"],
                provenance_copy=str(dest),aggregate=smoke["status"],
                components={k:v["status"] for k,v in comp.items()},
                png_count=len(list((root/"captures").glob("*.png"))),
                inspection=comp["inspection"],bot_log=bot.exists())


def main():
    matrix=read(verified(spec["matrix"]))
    cards={int(k):read(verified(v)) for k,v in spec["cards"].items()}
    contracts={k:read(verified(v["contract"])) for k,v in cards.items()}
    rows={r["id"]:r for r in matrix["rows"] if r["id"].startswith("negative-")}
    assert set(rows)==set(cards[14]["results"])=={"negative-"+k for k in cases}
    joined={}
    for name,(n,kind,property_name) in cases.items():
        key="negative-"+name
        print(key,flush=True)
        row=rows[key]
        old=cards[14]["results"][key]
        assert row["phases"]==phases and row["backend_profile"]=="desktop-cpu-full-direct"
        for k in ("route","pose","backend_profile","functional_timeout_seconds","expected_components","required_artifacts"):
            assert row[k]==old[k],k
        card=cards[n]
        contract=contracts[n]
        if n<20:
            raw=read(verified(card["joined"]))
        elif n==27:
            raw=read(verified(card["independent"]))
            assert raw["draw"]["status"]=="FAIL" and card["stale_match"]["camera"]>0
        else:
            raw=read(verified(card["comparison"]))
            assert raw==card["results"]
        runs={}
        for i,phase in enumerate(phases):
            expected="FAIL" if i==1 else "PASS"
            if n<20:
                alias=["baseline","zero" if n==16 else "omission","restored"][i]
                root=Path(contracts[15]["command"][6]) if n==16 and i==0 else Path(contract["artifacts"])/alias
                report=raw[alias] if n==16 else raw["observed"][alias]
                if n==16:
                    assert report["field"]["status"]=="PASS" and report["rgb"]["status"]==expected
                else:
                    assert raw["status"]=="PASS" and raw["production_depth"][alias]["status"]==expected
            else:
                if i==0 and n!=33:
                    report=read(verified(card["healthy"]))
                    root=Path(read(verified(contract["prior"]))["artifacts"] if n==27 else contract["healthy_root"])
                else:
                    item=card.get("artifacts",card["results"])[phase]
                    report=read(verified(item["report"]))
                    root=Path(contract["runs"][phase][6])
                assert report["draw"]["status"]==expected
                assert report["camera"]["status"]==(expected if n in (27,28) else "PASS")
                if n==28:
                    assert raw[phase]["faults"]==int(i==1) and raw[phase]["draw"]["status"]=="PASS"
                if n==32:
                    assert len(raw[phase]["markers"])==int(i==1) and raw[phase]["draw"]["status"]=="PASS"
                if n==33 and i==1:
                    assert raw[phase]["measured"]["authored_misses"]==raw[phase]["measured"]["changed_matches"]
            runs[phase]=dict(expected=expected,**inspect_run(root,row,report,phase,n))
        snapshots=[read(Path(r["provenance_copy"]))["source"]["files"] for r in runs.values()]
        assert snapshots[0]==snapshots[2]
        changed=sorted(k for k in snapshots[0].keys()|snapshots[1].keys()
                       if snapshots[0].get(k)!=snapshots[1].get(k))
        assert changed==({27:["src/World/Lighting/ChunkRelightSnapshot.cpp"],
                          28:["src/Render/Engine/GeometryEngine.cpp"],
                          32:["src/Render/Engine/GeometryEngine.cpp"]}.get(n,[]))
        joined[key]=dict(card=n,contract=card["contract"],kind=kind,property=property_name,
                         scope=card["scope"],changed_build_sources=changed,runs=runs)
    assert len({r["root"] for x in joined.values() for r in x["runs"].values()})==17
    (out/"joined.json").write_text(json.dumps(joined,indent=2))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
