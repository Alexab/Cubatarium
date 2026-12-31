"""Check the Release column sweep against the accepted per-source measurements."""
import json
import sys
from pathlib import Path


def check(actual, reference):
    t = actual["transient"]
    base, joined = t["base"], t["joined"]
    if len(base) != 9 or len(joined) != 9 or base[:7] != joined[:7]:
        raise ValueError("unexpected column components")
    if min(t["phase"], t["direct"]) <= 0 or t["retry_count"] != 96:
        raise ValueError("expected both ingress sources with a full retry queue")
    if any(row[-1] != sum(row[:-1]) for row in (base, joined)):
        raise ValueError("inconsistent component sum")
    expected = base[7] + t["phase"] + t["direct"]
    corrected = base[:7] + [expected, base[-1] - base[7] + expected]
    normalized = {**actual, "transient": {**t, "joined": corrected}}
    if normalized != reference:
        raise ValueError("unexpected change outside the joined ingress counters")
    if joined != corrected:
        gap = expected - joined[7]
        if gap != t["direct"] or corrected[-1] - joined[-1] != gap:
            raise ValueError("unclassified ingress difference")
        return {"status": "FAIL_DIRECT_INGRESS_OMITTED", "missing": gap}
    return {"status": "PASS", "ingress": expected, "total": joined[-1]}


if __name__ == "__main__":
    result = check(*(json.loads(Path(arg).read_text(encoding="utf-8-sig"))
                     for arg in sys.argv[1:]))
    print(json.dumps(result))
    sys.exit(int(result["status"] != "PASS"))
