"""Strict joins for the opt-in canonical G05 physical case reports."""
import math

KINDS = ("queued", "stall-first", "stall-limit", "stall-kick", "open-sky",
         "open-sky-repeat", "open-sky-live", "open-sky-sla")
PATHS = ("standard", "consume")
CASES = tuple(f"gpu-{kind}-{path}" for kind in KINDS for path in PATHS)


def validate_gpu_repair_report(probe, requested_case, expected_profile):
    try:
        if (not isinstance(probe, dict) or requested_case not in CASES or
                expected_profile not in ("full", "flat")):
            return False
        operation, path = requested_case[4:].rsplit("-", 1)
        full = expected_profile == "full"
        repair = operation.startswith("open-sky")
        if (probe["schema"] != "b03-actual-gpu-repair-native-case.v1" or
                probe["status"] != "PASS_FOCUSED_GPU_REPAIR_REQUIRES_COMMITTED_G05" or
                probe["case"] != requested_case or probe["operation"] != operation or
                probe["path"] != path or probe["profile"] != expected_profile or
                probe.get("exception") is not None or
                any(probe[key] is not False for key in ("G05_complete", "C04_complete", "C03_complete", "B03_complete"))):
            return False
        if probe["application"] != {"requested_profile": expected_profile, "active_pipeline": expected_profile}:
            return False
        elapsed = probe["elapsed_ms"]
        if type(elapsed) not in (int, float) or not math.isfinite(elapsed) or not 0 < elapsed < 10000:
            return False
        setup = probe["physical_setup"]
        physical, gl, queue = setup["physical"], probe["gl"], setup["initial_queue"]
        if (gl != setup["gl"] or gl["probed"] is not True or
                not all(isinstance(gl[key], str) and gl[key] for key in ("version", "renderer", "glsl")) or
                gl["force_cpu"] is not (not full) or gl["backend"] != ("gpu_greedy" if full else "cpu_greedy") or
                physical["baked_capture"] is not True or physical["private_field_binding"] is not False or
                physical["has_drawable"] is not True or physical["roof_open"] is not False or
                physical["fully_dark"] is not full or physical["has_lit_face"] is not (not full) or
                type(physical["field"]) is not int or physical["field"] <= 0 or
                type(physical["physical_sky_above_block"]) is not int or
                physical["physical_sky_above_block"] != (0 if full else 15)):
            return False
        if (queue["queued"] is not full or queue["pending_gpu"] is not full or
                queue["predecessor_preserved"] is not True or queue["data_preserved"] is not True or
                (full and (queue["pipeline_ready"] is not True or type(queue["queued_count"]) is not int or queue["queued_count"] != 1))):
            return False
        before, admission, repeat, equivalent, consumer = (probe[key] for key in
            ("before", "admission", "repeat", "equivalent_key", "consumer"))
        identity = (before["demand"]["epoch"], before["demand"]["incarnation"])
        if not all(type(value) is int and value > 0 for value in identity):
            return False
        for state in (before, admission, repeat, equivalent, consumer):
            demand = state["demand"]
            if any(type(state[key]) is not int or state[key] < 0 for key in
                   ("publication", "source_geom", "published_geom", "published_light", "meshed_light", "progress",
                    "stall", "visual_attempt", "prefer_kick_calls", "queued_count", "kicked_count", "completed", "declarations")):
                return False
            deadline = state["visual_deadline"]
            if type(deadline) not in (int, float) or not math.isfinite(deadline) or deadline < 0:
                return False
            if ((demand["epoch"], demand["incarnation"]) != identity or
                    demand["published_geom"] != state["published_geom"] or
                    demand["published_light"] != state["published_light"] or state["data_preserved"] is not True or
                    state["cpu_owner"] is not False or state["completed"] != 0):
                return False
        for state in (admission, repeat, equivalent):
            if (not all(state[key] is True for key in ("complete", "data_and_field_preserved", "predecessor_preserved",
                    "accepted_owner_preserved", "source_current", "entered_execute", "actual_path_observed")) or
                    type(state["consume_path_entries"]) is not int or state["consume_path_entries"] != int(path == "consume")):
                return False
        if probe["repeat_birth_unchanged"] is not True or probe["equivalent_birth_unchanged"] is not True:
            return False
        if (consumer["complete"] is not True or consumer["current"] is not True or
                any(consumer[key] is not False for key in ("dirty", "inflight", "pending_gpu"))):
            return False
        if full:
            if (consumer["gpu_resident"] is not True or consumer["gpu_live_draw"] is not True or
                    type(consumer["gpu_token"]) is not int or consumer["gpu_token"] <= 0 or
                    consumer["publication"] <= before["publication"] or
                    consumer["source_geom"] != consumer["published_geom"] or
                    consumer["published_light"] != physical["field"] or
                    consumer["meshed_light"] != consumer["published_light"]):
                return False
            if not repair:
                expected_stall = 0 if operation == "queued" else (1 if operation == "stall-first" else 8)
                if (admission["queued"] is not True or admission["inflight"] is not True or
                        admission["dirty"] is not (operation != "queued") or
                        admission["stall"] != expected_stall or
                        admission["prefer_kick_calls"] != before["prefer_kick_calls"] + int(operation == "stall-kick") or
                        any(state["progress"] != 0 for state in (admission, repeat, equivalent))):
                    return False
            else:
                target = before["demand"]
                if any(state["demand"][key] != target[key] for state in (admission, repeat, equivalent, consumer)
                       for key in ("open_sky_event", "open_sky_target", "open_sky_baseline")):
                    return False
                if (setup["current_before_enter"]["current"] is not True or
                        target["open_sky_event"] <= 0 or target["open_sky_pending"] is not True or
                        target["open_sky_target"] != physical["field"] or
                        consumer["demand"]["open_sky_event"] != target["open_sky_event"] or
                        consumer["demand"]["open_sky_target"] != target["open_sky_target"] or
                        consumer["demand"]["open_sky_pending"] is not False or
                        consumer["demand"]["open_sky_published"] is not True or
                        consumer["published_geom"] <= target["open_sky_baseline"]):
                    return False
                if operation in ("open-sky", "open-sky-sla"):
                    if (admission["dirty"] is not True or admission["progress"] <= before["progress"] or
                            admission["visual_attempt"] <= before["visual_attempt"]):
                        return False
                elif (any(admission[key] != before[key] for key in ("progress", "visual_attempt", "visual_deadline", "source_geom")) or
                        admission["dirty"] is not (operation != "open-sky-live") or
                        (operation == "open-sky-live" and (admission["queued"] is not True or admission["inflight"] is not True))):
                    return False
                if any(state[key] != admission[key] for state in (repeat, equivalent)
                       for key in ("progress", "visual_attempt", "visual_deadline", "source_geom")):
                    return False
        elif (consumer["gpu_token"] != 0 or consumer["publication"] != before["publication"] or
                any(state["progress"] != 0 or state["stall"] != 0 or state["demand"]["open_sky_event"] != 0 or
                    state["dirty"] is not False or state["pending_gpu"] is not False
                    for state in (admission, repeat, equivalent, consumer))):
            return False
        if operation == "open-sky-sla":
            wait = setup["real_wait_ms"]
            if (type(wait) not in (int, float) or not math.isfinite(wait) or wait < 3100 or elapsed < wait or
                    any(setup["before_wait"][key] is not False for key in ("inflight", "pending_gpu", "cpu_owner"))):
                return False
        return True
    except (KeyError, TypeError, ValueError, AttributeError, OverflowError):
        return False
