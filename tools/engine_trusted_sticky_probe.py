"""Strict joins for the opt-in C04 saved-column native reports."""
import math

CASES = ("trusted-sticky-standard", "trusted-sticky-consume")


class _Incomplete(Exception):
    pass


def _require(condition, reason):
    if not condition:
        raise ValueError(reason)


def _uint(value, positive=False):
    return type(value) is int and value >= int(positive)


def evaluate_trusted_sticky_report(probe, requested_case, expected_profile):
    """Keep absent/unsupported evidence distinct from a contradictory report."""
    if (not isinstance(probe, dict) or not probe or requested_case not in CASES or
            expected_profile not in ("full", "flat")):
        return {"status": "INCOMPLETE", "reason": "missing_or_unsupported_native_evidence"}
    try:
        if probe.get("status") in ("UNTESTED", "INCOMPLETE"):
            raise _Incomplete("native_case_not_reached")
        full = expected_profile == "full"
        path = requested_case[len("trusted-sticky-"):]
        _require(probe["schema"] == "b03-actual-trusted-sticky-native-case.v1" and
                 probe["status"] == "PASS_FOCUSED_TRUSTED_STICKY_REQUIRES_COMMITTED_C04" and
                 probe["case"] == requested_case and probe["path"] == path and
                 probe["profile"] == expected_profile and probe.get("exception") is None,
                 "native_case_selector_or_verdict")
        _require(all(probe[key] is False for key in ("C04_complete", "C03_complete", "B03_complete")),
                 "native_report_overclaims_aggregate")
        _require(probe["application"] == {"requested_profile": expected_profile,
                                         "active_pipeline": expected_profile}, "configured_profile")
        elapsed = probe["elapsed_ms"]
        _require(type(elapsed) in (int, float) and math.isfinite(elapsed) and 0 < elapsed < 10000,
                 "original_physical_deadline")
        gl = probe["gl"]
        _require(gl["probed"] is True and gl["force_cpu"] is (not full) and
                 all(isinstance(gl[key], str) and gl[key] for key in ("version", "renderer", "glsl")) and
                 all(type(gl[key]) is bool for key in ("compute", "ssbo")), "actual_GL_profile")
        setup, trace = probe["physical_setup"], probe["setup_trace"]
        physical, load, before = setup["physical"], setup["load_state"], setup["before_notification"]
        _require(setup["path"] == path and setup["profile"] == expected_profile and
                 setup["actual_saved_then_loaded"] is True and setup["incarnation_changed"] is True and
                 trace["configured"] is True and trace["streamer_and_io_configured"] is True and
                 trace["source_save_acknowledged"] is True, "actual_saved_load_admission")
        _require(physical["baked_capture"] is True and physical["private_field_binding"] is False and
                 physical["has_drawable"] is True and physical["roof_open"] is False and
                 physical["fully_dark"] is full and physical["has_lit_face"] is (not full) and
                 _uint(physical["field"], True) and type(physical["physical_sky_above_block"]) is int and
                 physical["physical_sky_above_block"] == (0 if full else 15), "actual_physical_pipeline")
        _require(_uint(probe["incarnation_before_load"], True) and
                 _uint(probe["incarnation_after_load"], True) and
                 probe["incarnation_before_load"] != probe["incarnation_after_load"] == load["incarnation"] == before["incarnation"],
                 "actual_reload_incarnation")
        _require(load == trace["after_actual_load"] and before["data_preserved"] is True and
                 before["predecessor_preserved"] is True and before["current_publication"] is False and
                 load["data_preserved"] is True and load["predecessor_preserved"] is True,
                 "actual_loaded_data_and_retained_predecessor")
        trusted_before, trusted_after, delta = (probe[key] for key in
            ("disk_trusted_before", "disk_trusted_after", "disk_trusted_delta"))
        _require(_uint(trusted_before) and _uint(trusted_after) and _uint(delta) and
                 trusted_after - trusted_before == delta and delta in (0, 1), "actual_trusted_counter")
        sticky = setup["sticky_before"]
        _require(type(sticky) is bool and load["sticky"] is sticky and before["sticky"] is sticky,
                 "actual_sticky_admission_join")
        _require((not full or (delta == 1 and sticky)) and
                 (delta != 1 or (sticky and load["disk_light_complete"] is True and
                                  load["current_column_light"] is True)) and
                 (delta != 0 or (not full and not sticky)), "actual_trusted_load_branch")
        state_keys = ("native_before", "native_after", "native_repeat", "native_equivalent", "native_consumer")
        native_before = probe["native_before"]
        identities = ("world_address", "store_address", "persistence_address", "world_epoch", "lighting_identity")
        _require(all(_uint(native_before[key], key != "lighting_identity") for key in identities),
                 "actual_world_input_identity")
        if native_before["authority"] is not True:
            raise _Incomplete("required_current_demand_authority_unavailable")
        _require(native_before["column_sticky"] is sticky and native_before["io_quiescent"] is True,
                 "actual_completed_load_owner")
        base_sections = native_before["sections"]
        _require(len(base_sections) == 3 and [r["coord"] for r in base_sections] ==
                 [[0, -4, 0], [0, -3, 0], [0, -2, 0]], "actual_three_section_membership")
        for stage, key in enumerate(state_keys):
            state = probe[key]
            _require(all(state[name] == native_before[name] for name in identities) and
                     state["authority"] is True and state["disk_trusted"] == trusted_after and
                     state["pending_disk_load"] is False and type(state["io_quiescent"]) is bool,
                     "same_actual_world_store_input_owner")
            sections = state["sections"]
            _require(len(sections) == 3, "actual_section_count")
            shared = before if stage == 0 else probe[("admission", "repeat", "equivalent_key", "consumer")[stage - 1]]
            center = sections[1]
            _require(shared["epoch"] == state["world_epoch"] and
                     shared["incarnation"] == center["incarnation"] and shared["current_light"] == center["field"] and
                     shared["publication"] == center["publication"] and shared["published_geom"] == center["published_geom"] and
                     shared["published_light"] == center["published_light"] and
                     shared["sticky"] is state["column_sticky"] and shared["dirty"] is center["dirty"] and
                     shared["current_publication"] is center["current"], "actual_shared_native_snapshot_join")
            for base, row in zip(base_sections, sections):
                _require(row["coord"] == base["coord"] and row["chunk"] is True and
                         _uint(row["incarnation"], True) and _uint(row["field"], True) and
                         _uint(row["content"]) and all(row[name] == base[name] for name in
                            ("incarnation", "content", "field")) and
                         all(_uint(row[name]) for name in ("registry_geom", "publication", "published_geom", "published_light")),
                         "same_actual_section_input")
                if stage < 4:
                    _require(all(row[name] == base[name] for name in
                             ("publication", "published_geom", "published_light")), "retained_predecessor_before_consumer")
                else:
                    _require(all(row[name] is True for name in
                             ("current", "inputs_current", "settled", "satisfying", "demand_present")) and
                             all(row[name] is False for name in
                             ("dirty", "preview", "raa", "inflight", "gpu_pending", "gpu_extract", "capture_pending")) and
                             row["publication"] > base["publication"] and
                             row["published_geom"] == row["registry_geom"] > 0 and
                             row["published_light"] == row["field"], "actual_current_publication_without_remaining_owner")
                    demand = row["demand"]
                    _require(all(_uint(demand[name]) for name in
                             ("epoch", "incarnation", "desired_geom", "published_geom", "desired_light", "published_light",
                              "desired_coverage", "published_coverage")) and
                             demand["epoch"] == state["world_epoch"] and demand["incarnation"] == row["incarnation"] and
                             demand["published_geom"] == row["published_geom"] >= demand["desired_geom"] and
                             demand["published_light"] == row["published_light"] >= demand["desired_light"] and
                             demand["published_coverage"] >= demand["desired_coverage"], "actual_demand_publication_join")
        for index, key in enumerate(("admission", "repeat", "equivalent_key"), 1):
            state = probe[key]
            _require(all(state[name] is True for name in
                     ("complete", "data_preserved", "predecessor_preserved", "accepted_owner_preserved",
                      "actual_path_observed", "entered_execute", "birth_unchanged")) and
                     type(state["mark_relit_entries"]) is int and state["mark_relit_entries"] == 1 and
                     type(state["consume_entries"]) is int and state["consume_entries"] == int(path == "consume"),
                     "actual_notification_path_retained_owner_and_source")
            _require(not sticky or state["sticky"] is True or state["current_publication"] is True or
                     state["executable_owner"] is True, "no_premature_sticky_retirement")
            _require(all(state[name] == before[name] for name in
                     ("epoch", "incarnation", "current_light", "all_declarations", "valid_producer_declarations",
                      "producer_known", "source_current")) and
                     _uint(state["progress"]) and state["progress"] == before["progress"] and
                     _uint(state["stall"]) and before["stall"] <= state["stall"] <= before["stall"] + (index if full else 0),
                     "unchanged_actual_input_unknown_support_and_honest_progress")
        _require(probe["repeat_birth_unchanged"] is True and probe["equivalent_birth_unchanged"] is True,
                 "actual_hot_projection_identity")
        consumer, native_consumer = probe["consumer"], probe["native_consumer"]
        center = native_consumer["sections"][1]
        _require(all(consumer[name] is True for name in
                 ("complete", "data_preserved", "all_current_publications", "current_publication")) and
                 consumer["sticky"] is False and consumer["pending"] is False and
                 native_consumer["column_sticky"] is False and
                 consumer["epoch"] == native_consumer["world_epoch"] and
                 consumer["incarnation"] == center["incarnation"] and
                 consumer["current_light"] == center["field"] == consumer["published_light"] and
                 consumer["published_geom"] == center["published_geom"] and
                 consumer["publication"] == center["publication"] and
                 center["incarnation"] == probe["incarnation_after_load"], "actual_current_three_publication_consumer")
        return {"status": "PASS", "reason": "actual_saved_load_owner_input_and_current_publication_join"}
    except (KeyError, _Incomplete) as error:
        return {"status": "INCOMPLETE", "reason": str(error)}
    except (ValueError, TypeError, IndexError, AttributeError) as error:
        return {"status": "FAIL", "reason": str(error)}
