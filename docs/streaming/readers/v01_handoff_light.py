"""Bound sky and emitted light from reconstructed handoff input before reading probes."""
from collections import Counter, deque
import math
import shutil
import tempfile
from v01_far import D, Path, read, verified, digest, json, value
from engine_smoke_run import world_fingerprint
from engine_optics_wet import prepare, PRIMARY
from v01_grid import current

ROOT = D.parents[1]
FACES = [(s*(i==0),s*(i==1),s*(i==2)) for i in range(3) for s in (-1,1)]


def level(field, target, emission, sky, boundary):
    # Every flood step costs at least one. Assign even the unknown perimeter
    # maximum level, and treat all non-stone cells as free air for lateral cost.
    queue = deque([(target,0)])
    seen = {target}
    result = 0
    while queue:
        p,dist = queue.popleft()
        if dist == 15:
            result = max(result, boundary-dist)
            continue
        result = max(result, emission.get(p,0)-dist)
        if field[p] == "stone":
            continue
        if sky:
            x,y,z = p
            incoming = 15
            for top in range(-16,y,-1):
                cell = field[x,top,z]
                if cell == "stone":
                    incoming = 0
                    break
                incoming -= int(cell=="water")
            result = max(result,incoming-dist)
        for offset in FACES:
            q = tuple(a+b for a,b in zip(p,offset))
            if q not in seen:
                seen.add(q)
                queue.append((q,dist+1))
    return result


def proof(world, model):
    eye = model["camera"]
    ray = model["recipe"]["direction"]
    distance = (model["recipe"]["floor_y"]-eye[1])/ray[1]
    point = [a+b*distance for a,b in zip(eye,ray)]
    x,y,z = target = tuple(math.floor(n+.5) for n in point)
    assert target==(4,-60,51) and distance==26
    cells = {}
    for cx in range(-1,2):
        for cy in range(-4,0):
            for cz in range(2,5):
                frame = read(world/"chunks"/f"{cx}_{cy}_{cz}.json")
                assert [frame[k] for k in ("cx","cy","cz")]==[cx,cy,cz]
                for v in frame["voxels"]:
                    p = tuple(16*c+v[k] for c,k in zip((cx,cy,cz),("lx","ly","lz")))
                    assert p not in cells and v["type"] in ("stone","water")
                    cells[p] = v["type"]
    assert cells[x,y-1,z]=="stone" and cells[target]=="water"
    for i in range(x-15,x+16):
        for j in range(z-15,z+16):
            assert cells[i,-16,j]=="stone" and cells[i,-61,j]=="stone"
    sky = level(cells,target,{},True,15)
    block = level(cells,target,{},False,15)
    assert sky==block==0
    assert level(cells,target,{(x+1,y,z):15},False,15)==14
    assert level(cells,target,{(x+14,y,z):15},False,15)==1
    assert level(cells,target,{},False,0)==block
    shaft = cells.copy()
    for i in range(y+1,-15):
        shaft[x,i,z]="air"
    assert level(shaft,target,{},True,15)==15
    return dict(target=target,point=point,sky=sky,block=block,geometry_cells=len(cells))


def reconstruct(root, source, route, model):
    recorded = route["fixture_scene"]["wet_handoff_reference"]
    world = root/"worlds"/route["fixture_world"]
    assert world.name.startswith("EngineSmoke_") and world.parent==root/"worlds"
    shutil.copytree(source,world)
    packs = root/"resource_packs"
    blocks = packs/PRIMARY/"blocks"
    blocks.mkdir(parents=True)
    for name in ("stone.json","water.json"):
        shutil.copyfile(ROOT/"bin/resource_packs"/PRIMARY/"blocks"/name,blocks/name)
    generated = prepare(world,route["minimum_chunks"],handoff=True)["wet_handoff_reference"]
    for field in ("source_material_sha256","files_sha256","frame_sha256","pack"):
        assert generated[field]==recorded[field],field
    assert world_fingerprint(world)==route["prepared_world_sha256"]
    for name in ("stone","water"):
        block = read(packs/generated["pack"]/"blocks"/(name+".json"))
        assert block.get("lighting",{}).get("emission",0)==0
        assert bool(block["render"].get("transparent",False))==(name=="water")
    ambient = read(world/"world_data.json")["environment"]["lighting"]["min_ambient"]
    assert abs(ambient-.12)<1e-7
    return dict(**proof(world,model),ambient=ambient,prepared=route["prepared_world_sha256"])

def observations(q, expected, hashes):
    perf, = (q/"logs").glob("perf*.jsonl")
    assert digest(perf)==hashes[perf.name] and digest(q/"window.jsonl")==hashes["window.jsonl"]
    with (q/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    candidates = {}
    if q.name=="ON":
        path = q/"opaque-fragments.jsonl"
        assert digest(path)==hashes[path.name]
        with path.open() as stream:
            for a in map(json.loads,stream):
                key = a["epoch"],a["probe"],a["x"],a["y"]
                assert key not in candidates
                j, = [i for i,h in enumerate(a["hits"]) if value(h[0])==a["depth"]]
                h = a["hits"][j]
                t = a["triangles"][str(j)]
                assert t["material"]==560 and h[3]==4 and h[12]==1
                cell = tuple(math.floor(value(n)+.5) for n in h[8:11])
                assert cell==expected["target"]
                assert a["shader_light"][j]==t["light"]["sample"]==0
                assert t["light"]["valid"] and t["light"]["current"]
                candidates[key] = h[4:8]
    counts = Counter()
    seen = set()
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"]!="renderer_pixel_probe":
                continue
            key = tuple(r[k] for k in ("frame_epoch","renderer_pixel_probe_id","renderer_pixel_x","renderer_pixel_y"))
            if key[2:]!=(1280,720):
                continue
            assert key not in seen
            seen.add(key)
            assert tuple(r["renderer_pixel_voxel_hit_"+i] for i in "xyz")== (4,-61,51)
            bound = r["renderer_pixel_opaque_bound_field"]
            assert bound["packed"]==0 and bound["valid"] and bound["cpu_matches"]
            if q.name=="ON":
                assert candidates[key]==bound["handle"]
            counts[current(r,frames[key[0]])]+=1
    assert len(seen)==(558 if q.name=="ON" else 608)
    assert not candidates or set(candidates)==seen
    return dict(counts=dict(counts),shader_samples=len(candidates))


def main():
    spec = read(D/"S6_V01_LAUNCH_R10_2026_12_16.json")
    for item in spec["sources"]:
        verified(item)
    prior = read(verified(spec["r9"]))
    native = read(verified(prior["contract"]))
    inputs = read(verified(read(verified(spec["r3"]))["output"]))
    model = inputs["models"]["wet_native_handoff"]
    save = read(verified(inputs["candidate"]))["saves"]["W261"]
    source = Path(save["sealed_source_path"])
    assert world_fingerprint(source)==save["exact_final_snapshot_sha256"]
    out = Path(spec["output"])
    result = {}
    for mode in ("ON","OFF"):
        q = Path(native["commands"][mode]["command"][6])
        hashes = prior["results"][mode]["hashes"]
        assert digest(q/"route.json")==hashes["route.json"]
        route = read(q/"route.json")
        assert route["source_world_sha256"]==save["exact_final_snapshot_sha256"]
        with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
            expected = reconstruct(Path(tmp),source,route,model)
        # Full lighting at clear noon, non-emissive opaque upward face.
        gain = max(expected["ambient"]*.8,.005)
        before = [v*gain for v in (180,96,48)]
        expected["full_prefog"] = before
        expected["full_nominal"] = [.25*f+.75*w for f,w in zip(before,(24,80,176))]
        old = prior["results"][mode]["trace"]
        authored = model["prediction"]["final_rgb"]
        assert authored == [63,84,144]
        assert old["material_inputs"] == [[[180,96,48,255],[180,96,48,255],True,False]]
        color, = old["colors"]
        assert color[:3]==[round(x) for x in expected["full_nominal"]]
        assert all(abs(a-b)>2 for a,b in zip(authored,color[:3]))
        assert sum(n for _,status,reason,n in old["groups"] if status=="FAIL"
                   and reason=="fixed_ray_optical_rgb")==color[3]-1
        result[mode] = dict(expected=expected,observed=observations(q,expected,hashes),
                            authored=authored, original_verdict="FAIL", measured=color[:3])
        print(mode,result[mode],flush=True)
    out.write_text(json.dumps(result,indent=2))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
