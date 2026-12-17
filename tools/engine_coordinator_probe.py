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

COVERAGE_CASES = tuple(f"coordinator-O{n}" for n in range(39, 52))
COORDINATOR_CASES = PIPELINE_CASES + COVERAGE_CASES


def expected_profile(case):
    if case not in COORDINATOR_CASES:
        raise ValueError("unsupported coordinator case")
    return "full" if case == PIPELINE_CASES[0] else "flat"


def evaluate_coverage_report(r, case, profile):
    result = {"status": "FAIL", "native_execution_proven": False,
              "scope": "Selected native coverage report only; full B05 remains open"}
    try:
        if case not in COVERAGE_CASES or profile != "flat" or type(r) is not dict:
            return result
        i = int(case[13:]) - 1
        if (r.get("exception") is not None or r["schema"] != "b05-original-coverage-native.v1" or
                r["status"] != "PASS_SCOPED_ORIGINAL_COVERAGE_NATIVE_FULL_B05_OPEN" or
                type(r["selected_case"]) is not int or r["selected_case"] != i or
                r["profile"] != profile or r["B05_complete"] is not False or
                r["application"] != {"requested_profile": profile, "active_pipeline": profile}):
            return result
        elapsed = r["physical_seconds"]
        if type(elapsed) not in (int, float) or not math.isfinite(elapsed) or not 0 <= elapsed <= 10:
            return result
        required = ("gl", "regime", "face_toward_publisher", "delta", "publisher",
                    "publisher_column_mask", "hot_birth_preserved", "frame_between")
        if any(key not in r for key in required):
            return dict(result, status="INCOMPLETE", reason="native coverage provider operands missing")
        gl = r["gl"]
        if (gl["probed"] is not True or gl["force_cpu"] is not True or
                type(gl["query_error"]) is not int or gl["query_error"] != 0 or
                not all(type(gl[k]) is str and gl[k].strip() for k in ("version", "renderer", "glsl")) or
                type(r["regime"]) is not int or r["regime"] != (0 if i == 38 else 1 if i == 39 else 2) or
                r["hot_birth_preserved"] is not True or type(r["frame_between"]) is not bool):
            return result
        delta = {41: [1, 0, 0], 42: [-1, 0, 0], 43: [0, 0, 1], 44: [0, 0, -1],
                 49: [0, 1, 0], 50: [0, -1, 0]}.get(i, [1, 0, 0])
        face = {(1, 0, 0): 0, (-1, 0, 0): 1, (0, 0, 1): 4, (0, 0, -1): 5,
                (0, 1, 0): 2, (0, -1, 0): 3}[tuple(delta)]
        if (any(type(v) is not int for v in r["delta"] + r["publisher"]) or
                r["delta"] != delta or r["publisher"] != [-v for v in delta] or
                type(r["face_toward_publisher"]) is not int or r["face_toward_publisher"] != face or
                type(r["publisher_column_mask"]) is not int or not 0 <= r["publisher_column_mask"] <= 63):
            return result
        before, first, after, end = (r[k] for k in ("before", "first", "after", "consumer"))
        number_keys = ("publisher_coverage", "publisher_publication", "publisher_incarnation", "target_wait",
                       "target_publication", "target_frames", "target_peer_mask", "dependencies", "other_y_mask")
        flag_keys = ("data_preserved", "accepted_record_preserved", "publisher_drawable", "publisher_current",
                     "target_current", "target_dirty", "target_coalesced")
        for state in (before, first, after):
            if any(type(state[k]) is not int or state[k] < 0 for k in number_keys):
                return result
            if any(type(state[k]) is not bool for k in flag_keys):
                return result
        if (not all(after[k] is True for k in ("data_preserved", "accepted_record_preserved", "publisher_drawable", "publisher_current")) or
                after["target_publication"] != before["target_publication"] or end["complete"] is not True or
                before["data_preserved"] is not True or before["accepted_record_preserved"] is not True or
                before["publisher_drawable"] is not False or before["target_publication"] <= 0 or
                before["publisher_incarnation"] <= 0 or
                any(state[k] > 63 for state in (before, first, after) for k in ("target_peer_mask", "other_y_mask")) or
                after["publisher_publication"] <= before["publisher_publication"] or
                after["publisher_incarnation"] != before["publisher_incarnation"]):
            return result
        if i in (38, 39):
            effect = r["publisher_column_mask"] == 0 and (i == 38 or after["publisher_coverage"] > 0)
        elif i == 40:
            effect = r["publisher_column_mask"] > 0 and after["other_y_mask"] == before["other_y_mask"] == 63 and after["publisher_coverage"] > 0
        elif i in (45, 46):
            effect = (after["publisher_coverage"] == 0 and after["target_frames"] == before["target_frames"] and
                      not after["target_coalesced"] and all(after[k] == before[k] for k in ("target_dirty", "target_peer_mask", "target_wait")) and
                      (i == 45 or before["target_wait"] > 0))
            if i == 46:
                if "prior_publisher_incarnation" not in r:
                    return dict(result, status="INCOMPLETE", reason="actual recreated publisher identity missing")
                effect = effect and type(r["prior_publisher_incarnation"]) is int and 0 < r["prior_publisher_incarnation"] != before["publisher_incarnation"]
            if not effect:
                return result
            if "normal_recovery" not in r:
                return dict(result, status="INCOMPLETE", reason="separate actual native normal recovery is required")
            recovery = r["normal_recovery"]
            if (recovery["complete"] is not True or recovery["accepted_data_after_maintenance"] is not True or
                    type(recovery["rounds"]) is not int or not 1 <= recovery["rounds"] <= 32 or
                    type(recovery["stages"]) is not list or len(recovery["stages"]) != recovery["rounds"]):
                return result
            current = recovery["after"]; data = recovery["stages"][-1]["data_after"]
            owner, prior_owner = recovery["after_owner"], recovery["before_owner"]
            if (not all(current[k] is True for k in ("accepted_record_preserved", "publisher_current", "publisher_drawable", "target_current")) or
                    type(current["target_publication"]) is not int or current["target_publication"] <= before["target_publication"] or
                    type(current["target_peer_mask"]) is not int or not 0 <= current["target_peer_mask"] <= 63 or current["target_peer_mask"] & (1 << face) or
                    type(current["target_wait"]) is not int or current["target_wait"] != 0 or
                    type(current["publisher_coverage"]) is not int or current["publisher_coverage"] < 0 or
                    (i == 46 and current["publisher_coverage"] < before["target_wait"]) or
                    not all(data[k] is True for k in ("corner_record_same", "corner_voxels_ready", "corner_current", "corner_inputs_current")) or
                    any(type(data[k]) is not int or data[k] != 8 for k in ("target_voxel", "corner_voxel")) or
                    any(type(data[k]) is not int or data[k] < 1 for k in ("corner_publication", "corner_expected_publication")) or
                    data["corner_publication"] < data["corner_expected_publication"] or
                    any(type(obj[k]) is not int or obj[k] < 1 for obj in (owner, prior_owner) for k in ("incarnation", "world_epoch")) or
                    owner["incarnation"] != prior_owner["incarnation"] or owner["incarnation"] != before["publisher_incarnation"] or
                    owner["world_epoch"] != prior_owner["world_epoch"]):
                return result
            return dict(result, status="PASS")
        elif i in (49, 50):
            bit = 1 << face
            effect = (after["publisher_coverage"] > 0 and after["target_frames"] == before["target_frames"] and
                      after["dependencies"] > 0 and before["target_peer_mask"] & bit != 0 and after["target_peer_mask"] & bit == 0)
        elif i in (47, 48):
            effect = (first["target_frames"] > before["target_frames"] and first["target_coalesced"] and after["target_dirty"] and
                      (after["target_frames"] == first["target_frames"] and not r["frame_between"] if i == 47 else
                       r["frame_between"] and after["target_frames"] > first["target_frames"]))
        else:
            effect = after["publisher_coverage"] > 0 and after["target_frames"] > before["target_frames"] and after["target_coalesced"] and after["target_dirty"]
        if not effect:
            return result
        if i == 38:
            if end["publisher_current"] is not True:
                return result
        elif (not all(end[k] is True for k in ("data_preserved", "accepted_record_preserved", "target_current", "actual_current_successor")) or
              type(end["target_publication"]) is not int or end["target_publication"] <= before["target_publication"] or
              (i == 40 and (end["other_y_mask"] != 63 or end["independent_other_y_preserved"] is not True))):
            return result
        return dict(result, status="PASS")
    except (KeyError, TypeError, ValueError, IndexError, AttributeError):
        return result
