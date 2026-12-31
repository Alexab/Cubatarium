"""Source contracts for the desktop Full optical probes. No observed RGB as input."""
from hashlib import sha256
from pathlib import Path
from engine_rgb_reference import constant_png, valid_material_witness
from engine_wet_rgb_reference import CASES, FLOOR_RGB, WATER_RGB, HANDOFF_CASE, HANDOFF_FOG_EXPONENT

FLOORS = dict(transparent_layers="transparency_floor", wet_near="wet_near_floor",
              wet_far="wet_far_floor", wet_native_handoff="wet_handoff_floor",
              air_pocket="air_pocket_rgb_floor")


def authored(name, files):
    colors = {FLOORS[name]: [*FLOOR_RGB,255]}
    faces = {"stone":[FLOORS[name]]*6}
    if name == "transparent_layers":
        near, hidden, far = CASES[name].layers
        if near.rgba != hidden.rgba:
            raise ValueError("hidden face recipe changed")
        colors.update(transparency_near=list(near.rgba),transparency_far=list(far.rgba),
                      transparency_clear=[0,0,0,0])
        faces["glowstone"] = ["transparency_"+s for s in ("clear","far","clear","clear","near","clear")]
    hashes = {"textures/blocks/"+s+".png":sha256(constant_png(c)).hexdigest() for s,c in colors.items()}
    if hashes != {k:v for k,v in files.items() if k.endswith(".png")}:
        raise ValueError("authored texture bytes differ")
    return dict(colors=colors,faces=faces,hashes=hashes)


def witness(m, world, epoch, stem):
    return (m["frame_epoch"]==epoch and Path(m["world_folder"])==world and
            m["name"]=="stone" and m["material_id"]==560 and m["gl_error"]==0 and
            m["texture_id"]>0 and (m["width"],m["height"])==(96,16) and
            valid_material_witness(m,dict(rgba=[*FLOOR_RGB,255],emission=0,stem=stem)))


def bound(r, m, f):
    p = "renderer_pixel_"
    e = r[p+"opaque_bound_field"]
    return (r["frame_epoch"]==m["frame_epoch"]==e["frame_epoch"]==f["streaming_frame_epoch"]
            and e["world_epoch"]==f["world_epoch"] and e["valid"] and e["cpu_matches"]
            and e["field_revision"]==r[p+"opaque_field_light_rev"]
            and e["field_incarnation"]==r[p+"opaque_field_incarnation"]
            and e["geometry_content"]==r[p+"opaque_chunk_content_revision"]
            and e["geometry_incarnation"]==r[p+"opaque_incarnation"]
            and r[p+"voxel_hit_block_id"]==r[p+"opaque_vertex_light_block_id"]==m["material_id"]
            and r[p+"voxel_entry_face"]==r[p+"opaque_vertex_light_face_index"]==4
            and r[p+"voxel_face_texture_ready"]==1 and r[p+"voxel_face_texture_id"]==m["texture_id"])


def full_handoff(proof):
    if (proof["target"] != [4,-60,51] or proof["sky"] or proof["block"] or
            abs(proof["ambient"]-.12)>1e-7):
        raise ValueError("unverified handoff lighting")
    # At clear noon the packed zero-light cell uses the daytime ambient floor.
    # For saturated water with the same atmospheric tint, the remaining floor
    # contribution is air * (1-air). Its maximum is at air=.5.
    case = CASES[HANDOFF_CASE]
    distance = (case.floor_y-case.eye_y)/case.direction[1]
    lo,hi = case.air_range
    if (distance,lo,hi,case.air_tint)!=(26,16,36,WATER_RGB):
        raise ValueError("handoff recipe changed")
    result = []
    for exponent in HANDOFF_FOG_EXPONENT:
        air = ((distance-lo)/(hi-lo))**exponent
        weight = air*(1-air)
        result.append([w+(f*.8*proof["ambient"]-w)*weight for f,w in zip(FLOOR_RGB,WATER_RGB)])
    return result
