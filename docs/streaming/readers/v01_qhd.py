"""Bind recorded R9 post-render evidence to R1 commands, keeping reference gaps open."""
from pathlib import Path
from tempfile import TemporaryDirectory
from v01_pose import D, read, verified, json, check, sample
from v01_inspection import grid


def controls(path):
    with path.open() as stream:
        first, second = json.loads(next(stream)), json.loads(next(stream))
    size = [2560,1440]
    with TemporaryDirectory() as temp:
        probe = Path(temp)/"window.jsonl"
        def run(row):
            probe.write_text("".join(json.dumps(r)+"\n" for r in (first,row,{"frames":2})))
            return sample(probe,size)["status"]
        assert run(second) == "PASS"
        for change in (dict(client=[1924,1055]), dict(framebuffer=[1920,1080]),
                       dict(viewport=[1,0,*size]), dict(scale=[0,1]),
                       dict(scale=[second["scale"][0]*2,second["scale"][1]])):
            assert run(dict(second,**change)) == "FAIL"


def main():
    spec = read(D/"S6_V01_LAUNCH_R2_2026_12_16.json")
    launch = read(verified(read(verified(spec["r1"]))["manifest"]))
    r9 = read(verified(spec["r9"]))
    native = read(verified(r9["contract"]))
    assert native["matrix"] == launch["candidate"]
    matrix = read(verified(launch["candidate"]))
    assert read(verified(spec["r10"]))["status"].startswith("PASS_OFFLINE_JOIN_ONLY")
    root = Path(native["artifacts"]).resolve()
    assert verified(r9["artifacts"][1]).resolve() == (root/"release-provenance.json").resolve()
    result = {}
    for key in ("stock","cpu"):
        ident = native[key]["case"]
        case, = [r for r in matrix["rows"] if r["id"]==ident]
        entry = launch["entries"][ident]
        args = native[key]["command"].copy()
        i = args.index("--artifacts")+1
        assert Path(args[i]) == root/key
        args[i] = entry["argv"][i]
        assert args == entry["argv"] and entry["backend"] == case["backend_profile"]
        pose = check(native,matrix,key)
        evidence = grid(root/key,pose,case)
        window = pose["frames"]
        assert evidence["window_sha256"] == window["sha256"]
        assert len({v["frame"] for v in evidence["views"]}) == 24
        assert len({v["id"] for v in evidence["views"]}) == 24
        controls(root/key/"window.jsonl")
        visual = read(root/key/"smoke-verdict.json")["components"]["visual"]
        assert visual["status"] == "UNTESTED" and visual["reason"] == "missing_visual_reference"
        result[ident] = dict(pose=pose, inspection=evidence, visual=visual,
                             diagnostic_environment=native[key]["env"],
                             scale=window["first_rendered"]["scale"], frames=window["frames"],
                             reference_manifest_sha256=None, execution_ready=False)
        print(ident,window["frames"],result[ident]["scale"],visual,flush=True)
    Path(spec["output"]).write_text(json.dumps(result,indent=2))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
