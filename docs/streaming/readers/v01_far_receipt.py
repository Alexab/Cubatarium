"""Join periodic GL_BACK receipts to QHD poses and exact streaming epochs."""
import shutil
import struct
import tempfile
from v01_far import D, Path, read, verified, json, inspect, digest, _point, _same_numbers
from engine_smoke_run import capture_receipt_matches
from engine_legacy_fp_reference import read_png_rgba


def controls(path, pose):
    def reject(p, position, index):
        try:
            capture_receipt_matches(p, position, index, -1, -1)
        except ValueError:
            return
        raise AssertionError("altered observation accepted")
    reject(path, dict(pose,position=[0,0,0]), 0)
    reject(path, pose, 1)
    with tempfile.TemporaryDirectory() as tmp:
        altered = Path(tmp)/path.name
        shutil.copyfile(path.with_suffix(".png.json"),altered.with_suffix(".png.json"))
        raw = bytearray(path.read_bytes())
        raw[-1] ^= 1
        altered.write_bytes(raw)
        reject(altered,pose,0)


def join(q, result, model):
    with (q/"window.jsonl").open() as stream:
        frames = {f["frame"]:f for f in map(json.loads,stream) if "frame" in f}
    assert len(frames)==result["frames"]
    prev = (-1,-1)
    assert result["images"]
    for index, image in enumerate(result["images"]):
        path = q/"captures"/image["file"]
        assert path.name==f"frame_{index:03}.png"
        receipt = read(path.with_suffix(".png.json"))
        frame = frames[receipt["frame_sequence"]]
        pose = dict(position=frame["eye"],yaw=frame["angles"][0],pitch=frame["angles"][1])
        prev = capture_receipt_matches(path,pose,index,*prev)
        assert prev[1]==index
        assert struct.pack("<5f",*receipt["position"],receipt["yaw"],receipt["pitch"]) == struct.pack(
            "<5f",*frame["eye"],*frame["angles"])
        epoch = frame["streaming_frame_epoch"]
        image.update(receipt_hash=digest(path.with_suffix(".png.json")),frame=prev[0],epoch=epoch,
                     world=frame["world_epoch"],pose=pose,aligned=epoch in result["aligned"])
        if index==0:
            controls(path,pose)
            first = frame
    result["first_camera"] = first["camera"]
    first_image = result["images"][0]
    rays = []
    with next((q/"logs").glob("perf*.jsonl")).open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if (r["kind"]!="renderer_pixel_probe" or r["frame_epoch"]!=first_image["epoch"]
                    or (r["renderer_pixel_x"],r["renderer_pixel_y"])!=(1280,720)):
                continue
            origin, direction = _point(r,"ray_origin"), _point(r,"ray_direction")
            rays.append(dict(probe=r["renderer_pixel_probe_id"],origin=origin,direction=direction,
                aligned=_same_numbers(origin,model["camera"],.025) and
                        _same_numbers(direction,model["recipe"]["direction"],.005),
                scene_rgba=list(r["renderer_pixel_rgba"].to_bytes(4,"big")),
                opaque_rgba=list(r["renderer_pixel_pretransparent_rgba"].to_bytes(4,"big")),
                fog={key:val for key,val in r.items() if "fog" in key and "fluid" not in key},
                material=r["renderer_pixel_voxel_hit_block_id"],
                vertex_material=r["renderer_pixel_opaque_vertex_light_block_id"],
                depth=r["renderer_pixel_pretransparent_depth"]))
    result["first_rays"] = rays
    w,h,rgba = read_png_rgba(q/"captures"/first_image["file"])
    assert (w,h)==(2560,1440)
    offset = 4*((h-1-720)*w+1280)
    result["center_rgba"] = list(rgba[offset:offset+4])
    return rgba


def main():
    spec = read(D/"S6_V01_LAUNCH_R7_2026_12_16.json")
    root = Path(spec["output"]).parent
    model = read(verified(read(verified(spec["r3"]))["output"]))["models"]["wet_far"]
    pair, pixels = {}, {}
    for k in ("ON","OFF"):
        result = pair[k] = inspect(root,spec,model,k)
        pixels[k] = join(root/k,result,model)
        print(k,result["frames"],result["aligned"][:10],result["images"][0],result["center_rgba"])
    a,b = pair.values()
    same = (a["first_camera"]==b["first_camera"] and
            a["images"][0]["pose"]==b["images"][0]["pose"] and
            all(r["images"][0]["aligned"] for r in pair.values()))
    pair["comparison"] = dict(same_camera=same)
    if same:
        delta = [abs(x-y) for x,y in zip(pixels["ON"],pixels["OFF"])]
        changed = [i//4 for i in range(0,len(delta),4) if any(delta[i:i+4])]
        if changed:
            xs = [i%2560 for i in changed]
            pair["comparison"]["bounds_top_left"] = [min(xs),min(changed)//2560,max(xs),max(changed)//2560]
        pair["comparison"].update(max_rgba=[max(delta[i::4]) for i in range(4)],
            changed_pixels=len(changed))
    for r in (a,b):
        r["scene_delta_rgb"] = [[x-round(y) for x,y in zip(ray["scene_rgba"],model["prediction"]["final_rgb"])]
                                for ray in r["first_rays"] if ray["aligned"]]
    print(pair["comparison"])
    Path(spec["output"]).write_text(json.dumps(pair,indent=2))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
