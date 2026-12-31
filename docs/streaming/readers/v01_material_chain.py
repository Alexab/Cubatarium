"""Evaluate sequential desktop material handoffs independently of matrix acceptance."""
import subprocess
import sys
from v01_route_cost import verified
from v01_removal import D, Path, read, json, digest, world_fingerprint, ROOT
import engine_source_chain as chain


def run(exercise):
    spec=read(D/"S6_V01_LAUNCH_R35_2026_12_16.json")
    verified(spec["matrix"])
    root=Path(spec["output"])
    rows,_=chain.stages(chain.GPU)
    initial=read(verified(spec["admission"]))["result"]
    source,expected=initial["source"],initial["fingerprint"]
    admission=chain.admit(rows[0],source,expected)
    seen={source}
    previous=None
    for row in rows:
        key=row["id"]
        folder=root/key
        cmd=spec["commands"][key].copy()
        if previous:
            assert cmd[4]=="$previous.fixture_world"
            cmd[4]=source
        assert cmd==chain.command(chain.GPU,row,source,folder,root/(key+".json"),
                                  row["functional_timeout_seconds"])+["--observe-bound-light"]
        assert read(root/(key+".json"))==row["route"]["world_actions"]
        handoff=root/(key+".handoff.json")
        log=root/(key+".log")
        status=root/(key+".exit.json")
        verified(spec["config"])
        assert world_fingerprint(ROOT/"bin/worlds"/source)==expected
        if exercise and not status.exists():
            with log.open("xb") as stream:
                proc=subprocess.run(cmd,cwd=ROOT,stdout=stream,stderr=subprocess.STDOUT)
            status.write_text(json.dumps(dict(code=proc.returncode,command=cmd)))
        result=read(status)
        assert result["command"]==cmd
        verified(spec["config"])
        assert world_fingerprint(ROOT/"bin/resource_packs"/initial["pack"])==initial["pack_hash"]
        item=chain.material_receipt(row,folder,source,expected,seen,result["code"],admission["pack"])
        route=read(folder/"route.json")
        backend=set()
        for path in (folder/"logs").glob("*.log.INFO.*"):
            with path.open(errors="replace") as stream:
                for line in stream:
                    if "[RenderBackend] Bound " in line:
                        backend.add(line.split("[RenderBackend] Bound ",1)[1].strip())
        item.update(previous=digest(previous) if previous else None,command=cmd,
                    route=digest(folder/"route.json"),backend=sorted(backend),
                    release=route["build_provenance"]["record_sha256"],
                    components={k:v["status"] for k,v in read(folder/"smoke-verdict.json")["components"].items()})
        if exercise and not handoff.exists():
            handoff.write_text(json.dumps(item,indent=2))
        assert read(handoff)==item
        print(key,item["output_cell"]["id"],item["aggregate"],item["backend"],flush=True)
        previous=handoff
        source,expected=item["target"],item["after"]
        seen.add(source)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    run(sys.argv[1:]==["--exercise"])
