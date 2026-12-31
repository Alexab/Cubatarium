"""Join sealed handoff observations to independently authored material inputs."""
from collections import Counter
from v01_far import D, Path, read, verified, digest, json
from engine_optics_material import authored, witness, bound, full_handoff


def inspect(k, spec, old, native, files, proof):
    q = Path(native["commands"][k]["command"][6])
    for name, expected in old["results"][k]["hashes"].items():
        if name.startswith("perf_"):
            perf = q/"logs"/name
            assert digest(perf) == expected
        elif name in ("route.json", "window.jsonl"):
            assert digest(q/name) == expected
    route = read(q/"route.json")
    a = route["fixture_scene"]["wet_handoff_reference"]
    world = Path(a["world_path"])
    assert world == D.parents[1]/"bin/worlds"/route["fixture_world"]
    pack = D.parents[1]/"bin/resource_packs"/a["pack"]
    hashes = {p:digest(pack/p) for p in files}
    assert hashes == a["files_sha256"]
    assert read(pack/"pack.json")["id"] == a["pack"]
    assert all(hashes[p] == files[p] for p in files if p != "pack.json")
    stone = read(pack/"blocks/stone.json")
    floor = "wet_handoff_floor"
    assert stone["id"] == 560 and stone["textures"] == [floor]*6
    faces = ["front","right","back","left","top","bottom"]
    assert read(pack/"texture_overrides.json") == {"stone":[dict(stem=floor, faces=faces)]}
    stem = pack.name+"/"+floor
    frames = {}
    with (q/"window.jsonl").open() as stream:
        for f in map(json.loads, stream):
            if "frame" in f:
                epoch = f["streaming_frame_epoch"]
                assert epoch not in frames
                frames[epoch] = f
    materials = {}
    marker = "[RgbReferenceMaterial] "
    with verified(spec["log"][k]).open(errors="replace") as stream:
        for line in stream:
            if marker in line:
                m = json.loads(line.split(marker,1)[1])
                if m["material_id"] == 560:
                    epoch = m["frame_epoch"]
                    assert epoch not in materials and witness(m,world,epoch,stem)
                    materials[epoch] = m
    assert materials.keys() == frames.keys()
    limits = full_handoff(proof["expected"])
    seen = set()
    colors = Counter()
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"] != "renderer_pixel_probe" or (r["renderer_pixel_x"],r["renderer_pixel_y"]) != (1280,720):
                continue
            epoch = r["frame_epoch"]
            m, f = materials[epoch], frames[epoch]
            assert epoch not in seen and bound(r,m,f)
            seen.add(epoch)
            for key in ("renderer_pixel_rgba","renderer_pixel_pretransparent_rgba"):
                rgb = tuple(r[key].to_bytes(4,"big")[:3])
                assert all(abs(x-y)<=2 for end in limits for x,y in zip(rgb,end))
                colors[str(rgb)] += 1
            if len(seen) == 1:
                assert not witness(dict(m,material_id=0),world,epoch,stem)
                assert not witness(dict(m,stems=["bad"]+m["stems"][1:]),world,epoch,stem)
                assert not witness(dict(m,rgba_min=[180,96,48,254]),world,epoch,stem)
                assert not bound(r,dict(m,texture_id=m["texture_id"]+1),f)
                assert not bound(dict(r,frame_epoch=epoch+1),m,f)
                field = r["renderer_pixel_opaque_bound_field"]
                changed = dict(field,field_revision=field["field_revision"]+1)
                assert not bound(dict(r,renderer_pixel_opaque_bound_field=changed),m,f)
    assert len(frames) == {"ON":559,"OFF":609}[k] == len(seen)+1
    return dict(frames=len(frames), centers=len(seen), unmatched=sorted(frames.keys()-seen),
                full_endpoints=limits, final_and_pretransparent_counts=dict(colors))


def main():
    if not __debug__:
        raise RuntimeError("Requires assertions")
    spec = read(D/"S6_V01_LAUNCH_R11_2026_12_16.json")
    old = read(verified(spec["r9"]))
    native = read(verified(old["contract"]))
    fixtures = read(verified(spec["r4"]))["results"]
    optics = read(verified(read(verified(spec["r3"]))["output"]))
    proof = read(verified(spec["r10"]))["results"]
    case = "wet_native_handoff"
    assert optics["models"][case]["prediction"]["final_rgb"] == [63,84,144]
    inputs = {n:authored(n,r["pack"]) for n,r in fixtures.items()}
    files = fixtures[case]["pack"]
    try:
        authored(case,{**files,"textures/blocks/wet_handoff_floor.png":"bad"})
    except ValueError:
        pass
    else:
        raise AssertionError("altered PNG accepted")
    results = {k:inspect(k,spec,old,native,files,proof[k]) for k in ("ON","OFF")}
    Path(spec["output"]).write_text(json.dumps(dict(inputs=inputs, results=results),indent=2))
    print(results)


if __name__ == "__main__":
    main()
