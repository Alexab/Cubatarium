"""Fail-closed joins for native coordinator pipeline reports; no runtime proof here."""
import math
PIPELINE_CASES = ("coordinator-O37", "coordinator-O38")

def pipeline_profile(case):
    if case not in PIPELINE_CASES:
        raise ValueError("unsupported coordinator pipeline case")
    return "full" if case == PIPELINE_CASES[0] else "flat"

def evaluate_pipeline_report(report, case, profile):
    result = {"status": "FAIL", "native_execution_proven": False,
              "scope": "Selected native pipeline report only; full B05 remains open"}
    try:
        full = case == PIPELINE_CASES[0]
        if profile != pipeline_profile(case):
            return result
        r = report
        def yes(obj, *keys):
            return all(obj[k] is True for k in keys)
        def no(obj, *keys):
            return all(obj[k] is False for k in keys)
        def integer(obj, key, minimum=0):
            value = obj[key]
            return type(value) is int and value >= minimum
        if (type(r) is not dict or r.get("exception") is not None or
                r["schema"] != "b05-original-pipeline-native.v1" or
                r["status"] != "PASS_SCOPED_ORIGINAL_PIPELINE_NATIVE_FULL51_AND_B05_OPEN" or
                not integer(r, "selected_case") or r["selected_case"] != (36 if full else 37) or
                r["B05_complete"] is not False or r["profile"] != profile or
                r["application"] != {"requested_profile": profile, "active_pipeline": profile}):
            return result
        elapsed = r["physical_seconds"]
        if type(elapsed) not in (int, float) or not math.isfinite(elapsed) or not 0 <= elapsed <= 10:
            return result
        gl, before, operation, end = (r[k] for k in ("gl", "before", "operation", "consumer"))
        if (not yes(gl, "probed") or not integer(gl, "query_error") or gl["query_error"] != 0 or
                gl["force_cpu"] is not (not full) or
                not all(type(gl[k]) is str and gl[k].strip() for k in ("version", "renderer", "glsl")) or
                not yes(before, "data_preserved", "predecessor_preserved", "worker_idle_confirmed") or
                before["backend"] != ("gpu_greedy" if full else "cpu_greedy") or
                not yes(operation, "data_preserved", "accepted_record_preserved") or
                not no(operation, "cpu_owner") or
                not yes(end, "complete", "data_preserved", "accepted_record_preserved", "current", "inputs_current", "record_present") or
                not no(end, "dirty", "cpu_owner", "pending_gpu") or
                not all(integer(obj, key) for obj in (before, operation, end) for key in ("publication", "progress", "gpu_token")) or
                end["publication"] <= before["publication"] or
                not all(integer(r, key) for key in ("operation_kicks", "operation_finishes")) or
                not all(integer(before, key) for key in ("completed", "kicked_count")) or
                any(obj["actual_profile"] != profile or obj["backend"] != before["backend"] for obj in (before, operation, end)) or
                not all(integer(end, key, 1) for key in ("published_geom", "current_geom", "published_light", "current_light")) or
                end["published_geom"] != end["current_geom"] or end["published_light"] != end["current_light"]):
            return result
        if full:
            if (not yes(gl, "compute", "ssbo") or not integer(gl, "major", 4) or
                    not integer(gl, "minor") or (gl["major"], gl["minor"]) < (4, 3) or
                    not integer(gl, "max_compute_invocations", 1) or not integer(gl, "max_ssbo_bindings", 1) or
                    not yes(before, "queued", "pipeline_ready") or not no(before, "cpu_owner") or
                    before["completed"] != 0 or before["kicked_count"] != 0 or
                    not yes(operation, "pending_gpu", "predecessor_preserved") or
                    r["operation_kicks"] <= 0 or operation["progress"] <= before["progress"] or
                    not integer(before, "visual") or not integer(operation, "visual") or
                    operation["visual"] != (3 if before["visual"] in (0, 1, 2) else before["visual"]) or
                    not yes(end, "gpu_live_draw") or end["gpu_token"] <= 0 or
                    end["progress"] < before["progress"] + 2):
                return result
        else:
            if (not no(before, "pending_gpu", "gpu_live_draw") or before["completed"] != 1 or
                    not yes(operation, "current", "inputs_current", "drawable", "lit_face") or
                    not no(operation, "pending_gpu", "gpu_live_draw") or
                    operation["gpu_token"] != 0 or end["gpu_token"] != 0 or
                    operation["publication"] <= before["publication"] or
                    operation["progress"] != before["progress"] or end["progress"] != before["progress"] or
                    r["operation_kicks"] != 0 or r["operation_finishes"] != 0 or not no(end, "gpu_live_draw")):
                return result
        result["status"] = "PASS"
        return result
    except (KeyError, TypeError, ValueError, IndexError, AttributeError):
        return result
