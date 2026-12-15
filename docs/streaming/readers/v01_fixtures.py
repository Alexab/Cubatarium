"""Exercise authored optical fixtures in disposable worlds, with no desktop launch."""
import math
import shutil
import sys
import tempfile
from a09_visual_join import D, Path, read, verified, json, digest

ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import engine_optics_layers as dry
import engine_optics_wet as wet
from engine_smoke_run import unpacked_meshing_payload


def exercise(root, source, name, model, config, corrupt=False):
    world = root/"worlds"/("EngineSmoke_"+name)
    (world/"chunks").mkdir(parents=True)
    for file in ("users.json","world_data.json","creatures.json"):
        if (source/file).is_file():
            shutil.copyfile(source/file,world/file)
    packs = root/"resource_packs"
    blocks = packs/dry.PRIMARY/"blocks"
    blocks.mkdir(parents=True)
    for block in ("stone","water","glowstone"):
        file = block+".json"
        shutil.copyfile(ROOT/"bin/resource_packs"/dry.PRIMARY/"blocks"/file,blocks/file)
    if corrupt:
        path = blocks/"stone.json"
        path.write_text(json.dumps(dict(read(path),id=-1)))
    layers = name=="transparent_layers"
    handoff = name=="wet_native_handoff"
    scene = dry.prepare(world,8) if layers else wet.prepare(
        world,8,handoff=handoff,far=name=="wet_far",air_pocket=name=="air_pocket")
    user = read(world/"users.json")["Username"]
    assert user["position"] == scene["starting_eye"]
    assert user["yaw"] == model["yaw"] and user["pitch"] == model["pitch"]
    delta = math.dist(user["position"], model["camera"])
    assert delta == 0 or (name=="wet_near" and user["position"] == [22,-41.88,51])
    if name=="air_pocket":
        assert scene["carved_water_cells"]==150
    plan, = [v for k,v in scene.items() if k.endswith("_reference")]
    assert read(world/"world_data.json")["resource_packs"]["secondary"] == [plan["pack"]]
    files = plan.get("files_sha256",plan.get("pack_sha256"))
    assert files and all(digest(packs/plan["pack"]/p)==sha for p,sha in files.items())
    profiles = {}
    for cpu in (False,True):
        raw = unpacked_meshing_payload(config) if cpu else config
        payload = dry.config_payload(raw) if layers else wet.config_payload(raw,handoff=handoff)
        after = json.loads(payload)
        render = after["render"]
        assert render["lighting_mode"] == "full" and render["async_meshing"]
        assert render["gpu_packed_meshing"] is not cpu and not after["physics"]["enable_fluids"]
        assert render["distance_fog"] is not layers
        profiles["cpu" if cpu else "stock"] = {k:render[k] for k in (
            "lighting_mode","async_meshing","gpu_packed_meshing","distance_fog")}
    return dict(scene=scene["name"], saved=user["position"], authored=model["camera"],
                eye_delta=delta, profiles=profiles, frame_hashes=plan["frame_sha256"], pack=files)


def main():
    spec = read(D/"S6_V01_LAUNCH_R4_2026_12_16.json")
    inputs = read(verified(read(verified(spec["r3"]))["output"]))
    save = read(verified(inputs["candidate"]))["saves"]["W261"]
    source = Path(save["sealed_source_path"])
    config = (ROOT/"bin/config.json").read_bytes()
    flat = json.loads(config)
    flat["render"]["lighting_mode"] = "flat"
    for module in (dry,wet):
        try:
            module.config_payload(json.dumps(flat).encode())
        except ValueError as exc:
            assert "Full" in str(exc)
        else:
            raise AssertionError("flat profile accepted")
    target = Path(spec["output"])
    result = {}
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        for name,model in inputs["models"].items():
            result[name] = exercise(Path(temp)/name,source,name,model,config)
            print(name,result[name]["eye_delta"],flush=True)
        try:
            exercise(Path(temp)/"control",source,"wet_near",inputs["models"]["wet_near"],config,True)
        except ValueError as exc:
            assert "material" in str(exc) or "identity" in str(exc)
        else:
            raise AssertionError("wrong stone accepted")
    assert len(result)==5
    target.write_text(json.dumps(result,indent=2))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
