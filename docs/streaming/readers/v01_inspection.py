"""Check both QHD inspection grids before considering any pixel comparisons."""
from v01_pose import D, Path, read, verified, digest, json
from engine_smoke_run import inspection_evidence
import math
import struct


def matches(frame, receipt, angles):
    return (receipt["frame_sequence"] == frame["frame"]
            and frame["target"] == 0
            and frame["viewport"] == [0, 0, 2560, 1440]
            and frame["framebuffer"] == [receipt["width"], receipt["height"]] == [2560, 1440]
            and frame["angles"] == [receipt["yaw"], receipt["pitch"]] == angles
            and struct.pack("<3f", *frame["eye"]) == struct.pack("<3f", *receipt["position"]))


def grid(q, evidence, case):
    assert case["id"] == evidence["case"]
    for name, sha in evidence["hashes"].items():
        assert digest(q/name) == sha
    report = read(q/"flight_sim_report.json")
    check = inspection_evidence(q, report)
    assert check["verified"] == check["requested"] == 24
    assert check["join_strength"] == "request_readback_frame_pose_png"
    frames = {}
    with (q/"window.jsonl").open() as stream:
        for row in map(json.loads, stream):
            if "frame" in row:
                assert row["frame"] not in frames
                frames[row["frame"]] = row
    base = [evidence["first_tick"]["yaw"], case["route"]["requested_yaw"]]
    result = []
    for i in range(24):
        png = q/"captures"/f"inspection_{i:04}.png"
        receipt = read(png.with_suffix(".png.json"))
        frame = frames[receipt["frame_sequence"]]
        angles = [base[i//12] + 90*((i%12)//3), [-45, 0, 45][i%3]]
        assert matches(frame, receipt, angles), (q, i, frame, receipt)
        for change in (dict(frame=-1), dict(eye=[0,0,0]), dict(framebuffer=[1280,720]),
                       dict(angles=[angles[0]+90, angles[1]]), dict(angles=[angles[0],89])):
            assert not matches(dict(frame, **change), receipt, angles)
        result.append(dict(id=i, frame=frame["frame"], eye=frame["eye"], angles=angles,
                           png_sha256=digest(png), receipt_sha256=digest(png.with_suffix(".png.json"))))
    return dict(views=result, window_sha256=digest(q/"window.jsonl"))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_INSPECTION_2026_12_13.json")
    contract = read(verified(spec["contract"]))
    matrix = read(verified(contract["matrix"]))
    evidence = read(verified(spec["input"]))
    out = {}
    for key in ("stock", "cpu"):
        case, = [c for c in matrix["rows"] if c["id"] == contract[key]["case"]]
        out[key] = grid(Path(contract["artifacts"])/key, evidence[key], case)
    pairs = []
    for a, b in zip(out["stock"]["views"], out["cpu"]["views"], strict=True):
        assert a["angles"] == b["angles"] and a["id"] == b["id"]
        pairs.append(dict(id=a["id"], exact_pose=a["eye"] == b["eye"],
                          distance_blocks=math.dist(a["eye"], b["eye"])))
    count = sum(p["exact_pose"] for p in pairs)
    out.update(pairs=pairs, exact_pose_pairs=count, visual="INCOMPLETE",
               scope="Frame and camera evidence only. Independent scene and pixel references still required.")
    Path(spec["artifacts"]).write_text(json.dumps(out, indent=2))
    print("48 rendered views verified, exact cross-profile poses", count, "of 24")
