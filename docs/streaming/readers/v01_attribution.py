"""Cross-check R5 CPU labels against same-pixel shader observations."""
from collections import Counter
import struct
from v01_triangle import D, Path, read, verified, digest, json, current


def binding_matches(key, bound, packet, hit, tri):
    return (key[1] == bound["frame_epoch"] == packet["epoch"]
            and packet["program"] == bound["program"]
            and hit[4:8] == bound["handle"]
            and bool(hit[13]) == bound["draw_table"]
            and [tri["count"], tri["first"], tri["base"]] == bound["geometry_command"])


def inspect(root, name, prior, expected):
    perf, = (root/name/"logs").glob("perf*.jsonl")
    raw = root/(name+"-fragment.jsonl")
    assert digest(perf) == prior["grid"]["evidence"]["summary"]["perf"]
    assert digest(raw) == prior["fragments"]["sha256"]
    window = root/name/"window.jsonl"
    assert digest(window) == prior["grid"]["evidence"]["summary"]["inspection"]["window_sha256"]
    frames = {}
    with window.open() as stream:
        for frame in map(json.loads,stream):
            if "frame" in frame:
                epoch = frame["streaming_frame_epoch"]
                assert epoch not in frames
                frames[epoch] = frame
    packets = {}
    with raw.open() as stream:
        for p in map(json.loads, stream):
            key = p["probe"], p["epoch"], p["x"], p["y"]
            assert key not in packets
            packets[key] = p
    details = {tuple(x["key"]): x for x in prior["fragments"]["detail"]}
    seen, counts, cases = set(), Counter(), []
    controls = False
    prefix = "renderer_pixel_opaque_"
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"] != "renderer_pixel_probe" or not r[prefix+"surface_valid"]:
                continue
            key = tuple(r[k] for k in ("renderer_pixel_probe_id","frame_epoch","renderer_pixel_x","renderer_pixel_y"))
            assert key not in seen
            seen.add(key)
            p = packets[key]
            bound = r[prefix+"bound_field"]
            z, = struct.unpack("<I",struct.pack("<f",p["depth"]))
            slots = [j for j,h in enumerate(p["hits"]) if h[0] == z]
            assert slots and set(map(str,slots)) == set(p["triangles"])
            verdict = current(r,frames[key[1]])
            if len(slots) > 1:
                counts["tied"] += 1
                counts["tied_"+verdict] += 1
                continue
            if not bound["captured"]:
                counts["missing_single"] += 1
                continue
            j, = slots
            hit, tri = p["hits"][j], p["triangles"][str(j)]
            face = r[prefix+"vertex_light_face_index"]
            assert verdict == details.get(key, {}).get("verdict","current_draw")
            same = binding_matches(key,bound,p,hit,tri)
            if same and not controls:
                for bad in (dict(bound,frame_epoch=key[1]+1),dict(bound,geometry_command=[0,0,0])):
                    assert not binding_matches(key,bad,p,hit,tri)
                controls = True
            if face == hit[3] and same:
                counts["consistent_"+verdict] += 1
                continue
            assert face == (2,3,0,1,5,4)[hit[3]]
            assert tri["material"] == r[prefix+"vertex_light_block_id"]
            axis = (2,0,2,0,1,1)[face]
            plane, = {v[axis] for v in tri["vertices"]}
            assert plane == details[key]["plane"]
            offset = r[prefix+"surface_"+"xyz"[axis]] - plane
            other = [h[0]-z for h in p["hits"] if h[3]==face and h[4:8]==bound["handle"]]
            chunk = [r[prefix+"chunk_"+a] for a in "xyz"]
            counts["opposite_"+verdict] += 1
            counts["handle"] += hit[4:8]!=bound["handle"]
            counts["different_chunk"] += chunk!=tri["chunk"]
            counts["different_command"] += bound["geometry_command"]!=[tri["count"],tri["first"],tri["base"]]
            counts["same_face_handle_other_depth"] += bool(other)
            counts["one_float_step_farther"] += 1 in other
            cases.append(dict(key=key, cpu_face=face, shader_face=hit[3], prior=verdict,
                              same_binding=same, cpu_chunk=chunk, shader_chunk=tri["chunk"],
                              prior_fragment_float_steps=other, indexed_plane=plane,
                              reconstructed_offset=offset, material=tri["material"]))
    assert controls and [len(seen),len(cases),counts["tied"],counts["handle"]] == expected
    return dict(counts=counts,cases=cases,rejected=["epoch","command"],samples=len(seen))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_PIXEL_R5_ATTRIBUTION_2026_12_13.json")
    receipt = read(verified(spec["input"]))
    path = verified(receipt["verification"])
    data = read(path)
    assert data == receipt["result"]
    result = {k:inspect(path.parent,k,data[k],v) for k,v in spec["cases"].items()}
    Path(spec["output"]).write_text(json.dumps(result,indent=2)+"\n",encoding="utf8")
    for k,v in result.items():
        print(k,v["counts"])
