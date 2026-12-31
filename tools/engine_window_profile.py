"""Validate actual post-render QHD samples from the flight window."""
import hashlib
import json
import math


def sample(path, resolution):
    size = [2560, 1440]
    def vector(v, length):
        return (type(v) is list and len(v) == length and
                all(type(n) in (float, int) and math.isfinite(n) for n in v))

    first = end = None
    count = 0
    digest = hashlib.sha256()
    try:
        if resolution != size:
            raise ValueError("final resolution")
        with path.open("rb") as stream:
            for line in stream:
                digest.update(line)
                row = json.loads(line)
                if end is not None or not isinstance(row, dict):
                    raise ValueError("unexpected record")
                if "frames" in row:
                    if set(row) != {"frames"} or type(row["frames"]) is not int:
                        raise ValueError("invalid footer")
                    end = row["frames"]
                    continue
                if row["client"] != size or row["framebuffer"] != size or row["viewport"] != [0, 0, *size]:
                    raise ValueError("window extent or viewport")
                if type(row["target"]) is not int or row["target"] != 0:
                    raise ValueError("wrong draw target")
                if not vector(row["scale"], 2) or min(row["scale"]) <= 0:
                    raise ValueError("invalid content scale")
                if not vector(row["eye"], 3) or not vector(row["angles"], 2):
                    raise ValueError("invalid camera")
                if first is None:
                    first = row
                if (type(row["frame"]) is not int or row["frame"] < 1 or
                        row["frame"] != first["frame"] + count or row["scale"] != first["scale"]):
                    raise ValueError("frame gap or scale change")
                count += 1
        if not count or count != end:
            raise ValueError("incomplete frame series")
    except (OSError, KeyError, ValueError, TypeError, OverflowError) as error:
        return dict(status="FAIL", reason=str(error), frames=count)
    return dict(status="PASS", frames=count, first_rendered=first, sha256=digest.hexdigest(),
                scope="Post-render target only. Route and reference acceptance separate.")
