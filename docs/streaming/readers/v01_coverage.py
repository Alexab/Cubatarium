"""R8. Exact planar tests on recorded R7 floats, independent of raster precision."""
from fractions import Fraction as F
from collections import Counter
import json
import math
from v01_triangle import D, Path, read, verified, value
from v01_winner import rows, select

AXIS = (2, 0, 2, 0, 1, 1)


def weights(tri, point):
    a, b, c = tri
    def area(x, y, z):
        return (y[0]-x[0])*(z[1]-x[1]) - (y[1]-x[1])*(z[0]-x[0])
    den = area(a, b, c)
    if not den:
        raise ValueError("degenerate projection")
    return [F(n, den) for n in (area(point,b,c), area(a,point,c), area(a,b,point))]


def classify(w):
    return "outside" if min(w) < 0 else "edge" if min(w) == 0 else "inside"


def flatten(v, axis, plane):
    if v[axis] != plane:
        raise ValueError("off plane")
    return [F(v[i]) for i in range(3) if i != axis]


def cell(point, face):
    from struct import pack, unpack
    def floor32(n):
        return math.floor(unpack("<f", pack("<f", n))[0])
    xyz = [floor32(n + .5) for n in point]
    i = AXIS[face]
    xyz[i] = floor32(point[i]+1) - int(face in (2, 3, 5))
    return xyz


def analyze(case, packet):
    key, t, cpu = case["key"], case["trace"], case["cpu"]
    h, verts = t["hit"], t["gpu"]["vertices"]
    slot, reason = select(packet)
    assert not reason and slot == case["slot"] and packet["hits"][slot] == h
    assert packet["triangles"][str(slot)] == t["gpu"]
    assert t["gpu_surface"] == list(map(value, h[8:11]))
    assert cpu["valid"] and cpu["captured"] and cpu["matches"]
    assert cpu["face"] == (2,3,0,1,5,4)[h[3]]
    axis, plane = AXIS[h[3]], value(h[11])
    gpu = [flatten(v, axis, plane) for v in verts]
    selected = [flatten(v, axis, plane) for v in cpu["points"]]
    # At the sample, clip.x - ndc.x * clip.w and its y counterpart vanish.
    ndc = [F(2*i+1, extent)-1 for i,extent in zip(key[2:], (2560,1440))]
    projected = [[F(v[4+j])-ndc[j]*F(v[6]) for j in range(2)] for v in verts]
    w = weights(projected, (0,0))
    assert sum(a*F(v[6]) for a,v in zip(w,verts)) > 0
    center = [sum(a*v[j] for a,v in zip(w,gpu)) for j in range(2)]
    tests = {}
    # Keep signed normal errors separately. Only the two tangent coordinates
    # participate in the projected containment test. Mesh planes remain exact.
    offsets = {}
    def tangent(label, point):
        offsets[label] = point[axis] - plane
        return [F(point[i]) for i in range(3) if i != axis]
    for label, point in (("center",center), ("ray",tangent("ray",cpu["surface"])),
                         ("fragment",tangent("fragment",t["gpu_surface"]))):
        tests[label] = [classify(weights(tri,point)) for tri in (selected,gpu)]
    ca, cb = cell(cpu["surface"],cpu["face"]), cell(t["gpu_surface"],h[3])
    return dict(key=key, offsets=offsets, tests=tests, center=list(map(str,center)), material=cpu["material"],
                cpu_cell=ca, winner_cell=cb, cpu_sample=cpu["sample"], same_handle=h[4:8]==cpu["handle"],
                delta=[b-a for a,b in zip(ca,cb)], issues=case["issues"],
                alternatives=case["alternatives"], faces=[cpu["face"],h[3]])


def main():
    spec = read(D/"S6_PIXEL_R8_2026_12_16.json")
    r7 = read(verified(spec["r7"]))
    verified(spec["light"])
    assert spec["input"] == r7["artifacts"][0]
    source = verified(spec["input"])
    data = read(source)
    tri = [(0,0),(2,0),(0,2)]
    assert classify(weights(tri,(1,1))) == "edge"
    assert classify(weights(tri,(2,2))) == "outside"
    for op in (lambda: flatten([0,0,0],2,1), lambda: weights([(0,0)]*3,(0,0))):
        try:
            op()
        except ValueError:
            continue
        raise AssertionError("invalid geometry accepted")
    result = {}
    totals = Counter()
    for k,n in spec["cases"].items():
        cases = data[k]["cases"]
        totals.update(c["verdict"] for c in cases)
        packets = rows(source.parent/(k+"-fragment.jsonl"))
        from v01_triangle import digest
        assert digest(source.parent/(k+"-fragment.jsonl")) == r7["results"][k]["fragment_sha256"]
        assert len({tuple(c["key"]) for c in cases}) == len(cases)
        for c in cases:
            assert c["slot"] is not None and select(packets[tuple(c["key"])]) == (c["slot"],None)
        detail = [analyze(c,packets[tuple(c["key"])]) for c in cases
                  if c["verdict"] == "current_draw" and c["issues"]]
        assert len(detail) == n
        result[k] = detail
        for label in ("center","ray","fragment"):
            print(k,label,Counter(tuple(a["tests"][label]) for a in detail))
        print(k, Counter(sum(map(abs,a["delta"])) for a in detail))
    assert totals == {"current_draw":2346,"missing_capture":281,"geometry_content":4}
    Path(spec["output"]).write_text(json.dumps(result,indent=2))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
