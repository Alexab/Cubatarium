"""Join stamp changes to each write and compare saved endpoint light planes."""
from contextlib import redirect_stdout
from io import StringIO
import re
from v01_unload import D, Path, read, json, digest, main as analyze
from engine_world_actions import read_binary_cell


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    contract = D/"S6_V01_LAUNCH_R21_DIAGNOSTIC_2026_12_16.json"
    spec = read(contract)
    folder = Path(spec["artifacts"])
    output = StringIO()
    with redirect_stdout(output):
        analyze(contract)
    result = json.loads(output.getvalue())
    rows = (folder/"round-trip-residency.log").read_text().splitlines()[:-1]
    pending = None
    changed = set()
    hints = []
    for line in rows:
        f = dict(re.findall(r"(\w+)=(\S+)",line))
        event = f["source"]
        value = f["value"]
        if event.startswith(("hint_","attempt_")):
            hints.append(dict(event=event,tick=int(f["tick_ms"]),depth_or_index=int(value)))
        if event == "disk_save_waiting":
            pending = value
        if event in ("stamp_at_ack","stamp_at_revisit"):
            assert pending == value
            job = result["jobs"][value]
            cy = int(f["coord"].split(",")[1])
            mask = int(f["origin"].split(",")[1])
            assert 0 < mask < 256
            changed.add(cy)
            job.setdefault(event,[]).append(dict(y=cy,fields=[
                name for i,name in enumerate(spec["fields"]) if mask & (1<<i)]))
        if event in ("unload_stamp_changed","disk_save_committed"):
            assert pending == value
            result["jobs"][value]["path"] = next(h["event"] for h in reversed(hints)
                                               if h["event"].startswith("attempt_"))
    for job in result["jobs"].values():
        if job["decision"] == "unload_stamp_changed":
            assert job["stamp_at_revisit"]
    result["hints"] = hints
    original = D.parents[1]/"bin/worlds"/spec["world"]
    target = Path(read(folder/"world-actions.json")["world_folder"])
    planes = {}
    for cy in sorted(changed):
        paths = [root/"chunks"/f"1_{cy}_3.cchunk" for root in (original,target)]
        a,b = [p.read_bytes() for p in paths]
        for data in (a,b):
            read_binary_cell(data,(1,cy,3),(0,0,0))
            assert data[4] == 4
        # CCHK v4 ends with the raw 4096 light bytes and 10 weather bytes.
        planes[cy] = dict(hashes=[digest(p) for p in paths],prefix_equal=a[:-4106]==b[:-4106],
                          different_light_bytes=sum(x!=y for x,y in zip(a[-4106:-10],b[-4106:-10])),
                          weather_equal=a[-10:]==b[-10:])
    result["endpoint_planes_only"] = planes
    print(json.dumps(result,indent=2))


if __name__ == "__main__":
    main()
