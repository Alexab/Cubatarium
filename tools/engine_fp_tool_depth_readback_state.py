"""Check a standalone actual-GL FP tool readback state receipt."""

import argparse
import hashlib
import json
import math
from pathlib import Path


ERROR_GROUPS = {"prior", "snapshot", "setup", "read", "restore", "post_snapshot"}
WIDTH, HEIGHT = 8, 4
D24_TOLERANCE = 4.0 / ((1 << 24) - 1)
INVALID_FRAMEBUFFER_OPERATION = 0x0506
INCOMPLETE_MISSING_ATTACHMENT = 0x8CD7
PACK_STATE = {
    "read_framebuffer": 0, "pack_alignment": 8, "pack_row_length": 13,
    "pack_skip_rows": 2, "pack_skip_pixels": 3, "pack_swap_bytes": 1,
}
SENTINEL = [(i * 37 + 11) & 255 for i in range(128)]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify_errors(row, expected, label):
    require(set(row) == {"codes", "truncated"} and row["truncated"] is False
            and row["codes"] == expected and all(type(code) is int for code in row["codes"]),
            f"unexpected or truncated {label} GL errors")


def verify_state(row, seeded, expected_read_error):
    require(all(row[key] is True for key in ("before_observed", "setup_attempted",
                                             "read_attempted", "restore_attempted", "after_observed")),
            "incomplete observed readback lifecycle")
    for key in ("before", "after"):
        state = row[key]
        require(state == seeded and all(type(value) is int for value in state.values()),
                f"{key} GL state differs from the seeded read framebuffer, PBO or PACK values")
    errors = row["errors"]
    require(set(errors) == ERROR_GROUPS, "missing separate GL error groups")
    for name in sorted(ERROR_GROUPS):
        verify_errors(errors[name], expected_read_error if name == "read" else [], name)
    require(row["state_restored"] is True and row["accepted"] is (not expected_read_error),
            "readback acceptance or state verdict contradicts actual receipts")
    size = row["receipt_inline_bytes"]
    require(type(size) is int and size > 0, "missing stack readback receipt layout")


def verify_driver(report):
    require(report["schema"] == "fp-tool-depth-readback-state-driver.v1" and report["status"] == "PASS",
            "standalone actual GL driver did not pass")
    loader = report["loader_errors"]
    require(set(loader) == {"codes", "truncated"} and loader["truncated"] is False
            and isinstance(loader["codes"], list) and len(loader["codes"]) < 16
            and all(type(code) is int and code > 0 for code in loader["codes"]),
            "invalid or truncated loader error census")
    profile = report["gl_profile"]
    viewport = profile["viewport"]
    require(len(viewport) == 4 and all(type(value) is int for value in viewport)
            and viewport[:2] == [0, 0] and viewport[2] >= WIDTH and viewport[3] >= HEIGHT
            and isinstance(profile["renderer"], str) and bool(profile["renderer"])
            and isinstance(profile["version"], str) and bool(profile["version"])
            and type(profile["context_mask"]) is int and profile["context_mask"] & 1
            and profile["depth_bits"] == 24 and profile["component_type"] == 0x8C17
            and profile["samples"] == profile["sample_buffers"] == 0
            and profile["draw_framebuffer"] == profile["read_framebuffer"] == 0,
            "profile is not Core D24 UNORM default framebuffer without multisampling")
    verify_errors(profile["query_errors"], [], "profile query")
    verify_errors(report["fixture_setup_errors"], [], "fixture setup")
    scissor = report["fixture_scissor"]
    require(set(scissor) == {"before", "after"}, "missing fixture scissor snapshots")
    for state in scissor.values():
        box = state["box"]
        require(set(state) == {"enabled", "box"} and type(state["enabled"]) is bool
                and isinstance(box, list) and len(box) == 4 and all(type(value) is int for value in box)
                and box[2] >= 0 and box[3] >= 0, "invalid fixture scissor snapshot")
    require(scissor["before"] == scissor["after"], "fixture scissor enable or box was not restored")
    fixture = report["fixture"]
    require(fixture == {"width": WIDTH, "height": HEIGHT, "depth_tolerance": D24_TOLERANCE},
            "fixed standalone depth fixture changed")
    seeded = report["seeded_state"]
    pbo = seeded["pixel_pack_buffer"]
    require(type(pbo) is int and pbo > 0 and seeded == dict(PACK_STATE, pixel_pack_buffer=pbo),
            "missing nondefault sentinel PBO or PACK state")
    positive, negative = report["positive"], report["negative"]
    require(positive["source_framebuffer"] == 0, "positive read source is not the default framebuffer")
    require(type(negative["source_framebuffer"]) is int and negative["source_framebuffer"] > 0
            and negative["source_status"] == INCOMPLETE_MISSING_ATTACHMENT,
            "negative source is not an actual incomplete private FBO")
    verify_errors(positive["inspection_errors"], [], "positive inspection")
    verify_errors(negative["setup_errors"], [], "incomplete-FBO setup")
    verify_errors(negative["inspection_errors"], [], "negative inspection")
    verify_state(positive["readback"], seeded, [])
    verify_state(negative["readback"], seeded, [INVALID_FRAMEBUFFER_OPERATION])
    require(positive["readback"]["receipt_inline_bytes"] == negative["readback"]["receipt_inline_bytes"],
            "standalone readback receipt layout changed between rows")
    for data in (report["sentinel_before"], positive["sentinel_after"], negative["sentinel_after"]):
        require(data == SENTINEL and all(type(byte) is int for byte in data),
                "actual sentinel PBO bytes changed")
    payload = positive["payload"]
    require(len(payload) == WIDTH * HEIGHT and all(type(v) in (int, float) and math.isfinite(v)
                                                   for v in payload),
            "invalid standalone client depth payload")
    max_delta = max(abs(v - (.25 if i % WIDTH < WIDTH // 2 else .75)) for i, v in enumerate(payload))
    require(max_delta <= D24_TOLERANCE, "standalone client depth values exceed fixed D24 tolerance")
    require("payload" not in negative and negative["unmodified_client_sentinel"] == [-17] * (WIDTH * HEIGHT),
            "refused actual read published or changed client payload")
    return {"passed": True, "driver_profile": profile, "fixture_scissor": scissor,
            "same_before_after": seeded,
            "actual_gl_read_error": INVALID_FRAMEBUFFER_OPERATION,
            "positive_depth_samples": len(payload), "max_absolute_depth_error": max_delta,
            "depth_tolerance": D24_TOLERANCE, "untouched_pbo_bytes": len(SENTINEL),
            "receipt_inline_bytes": positive["readback"]["receipt_inline_bytes"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        source = args.report.read_bytes()
        result = verify_driver(json.loads(source.decode("utf-8-sig")))
        result["report_sha256"] = hashlib.sha256(source).hexdigest()
    except (ValueError, KeyError, TypeError, IndexError, OSError, OverflowError) as error:
        result = {"passed": False, "error": str(error)}
    result["schema"] = "fp-tool-depth-readback-state-verification.v1"
    with args.output.open("x", encoding="utf-8") as output:
        output.write(json.dumps(result, indent=2) + "\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
