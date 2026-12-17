"""Preserve original W58 acceptance for each independent GL lifetime."""
from a09_gpu import segments, compare, read, D, Path, json
from a09_a10_checkpoint import require, pinned

PHASES = ("cold", "warm", "live", "texture_deleted", "context_retired")
LIMIT = 16 * 1024 * 1024


def evaluate(row, outcome, detach):
    require(row["texture_bytes"] == LIMIT * 4 and row["verified_pixels"] == 2, "upload")
    gl = row["gl_retirement"]
    require(gl["explicit_detach"] == detach and row["texture_retired"] and
            gl["framebuffer_retired"] and gl["bindings_cleared"], "GL lifetime")
    trace = compare([segments(row[p]) for p in PHASES])
    hardware = {(a["luid_high"], a["luid_low"]) for a in row["live"]["adapters"]
                if a["render_supported"] and not a["software_device"]}
    candidates = [k for k in segments(row["live"]) if k[:2] in hardware and
                  trace[k][2] - trace[k][1] >= LIMIT]
    require(candidates, "no growing segment")
    key = max(candidates, key=lambda k: trace[k][2] - trace[k][1])
    _, warm, live, deleted, retired = trace[key]
    samples = gl["retirement_samples"]
    require(1 <= len(samples) <= 12 and samples[-1] == retired, "missing final sample")
    require(all(v is None or live - v < LIMIT for v in samples[:-1]), "early success")
    released = live - retired >= LIMIT
    require(released or len(samples) == 12, "incomplete sample series")
    require(row["status"] == ("PASS" if released else "FAIL") and
            outcome["exit"] == (0 if released else 1), "original verdict")
    if released:
        adapter = row["observed_adapter"]
        require(key == tuple(adapter[k] for k in ("luid_high", "luid_low", "physical_adapter_index", "segment")),
                "adapter mismatch")
    return dict(status=row["status"], key=key, renderer=row["gl_renderer"],
                growth=live-warm, deletion_drop=live-deleted, retirement_drop=live-retired,
                gl=gl, growing_segments=[dict(key=k, samples=trace[k]) for k in candidates])


def run():
    require(__debug__, "enable assertions")
    spec = read(D / "S4_02_A09_W58_DETACH_2026_12_13.json")
    root = Path(spec["artifacts"])
    old = pinned(spec["original"])["fixture"]
    prior = pinned(spec["prior"])["result"]
    require(prior["W58"] == "FAIL" and prior["threshold"] == LIMIT and
            old["live_usage_bytes"] - old["context_retired_usage_bytes"] >= LIMIT, "history")
    results = {}
    for case in ("original", "detach", "detach-repeat", "original-repeat"):
        results[case] = evaluate(read(root / (case + ".json")), read(root / (case + ".outcome.json")),
                                 case.startswith("detach"))
    require(len({(v["key"], v["renderer"]) for v in results.values()}) == 1, "profile mismatch")
    return dict(threshold=LIMIT, cases=results, prior=prior["W58"],
                historical_drop=old["live_usage_bytes"] - old["context_retired_usage_bytes"],
                scope="Separate process samples. No adapter summation or inference of driver ownership.")


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
