"""Join the opt-in native terrain and save-error UI reports to smoke."""

import json


TERRAIN_PATH = "terrain-save-probe/report.json"
UI_PATH = "terrain-save-probe/save-error-ui/report.json"
TERRAIN_SCHEMA = "terrain-save-failure-native.v1"
UI_SCHEMA = "save-error-ui-native.v1"
FATAL_AUTOSAVE_SCOPE = "Queued WindowManager autosave with no_space_on_device injected during terrain capture"

RELIGHT_REASONS = {"read_set": 5, "catalog": 4, "profile": 2, "configuration": 3, "incarnation": 5}
SAVE_CASES = ("incomplete", "write_failure")
SAVE_OPERATIONS = ("save_then_load", "save_then_create", "shutdown")
SAVE_REQUIRED = (
    "async_cold_edit_preserved", "cold_edit_preserved", "full_core_save_failure_and_retry_checked",
    "metadata_only_preserved_dirty", "newer_edit_invalidated_ack", "runner_retry_checked", "unload_waited_for_ack",
)
WRITE_ONLY = (
    "async_failure_retained", "cooperative_write_fence_checked", "folder_switch_checked",
    "io_timeout_and_retry_checked", "late_edit_and_column_checked", "snapshot_fence_checked",
)
DEFAULT_CASE_FLAGS = {
    "section_owner_column_aggregate": (
        "stale_geometry_rejected", "replacement_rejected", "recompute_recovers", "repeat_idempotent",
        "band_local_noop", "executor_retains_physical_debt", "executor_settle_clears_debt",
        "publication_rejects_uncertified_sibling", "publication_current_light_recovers",
        "partial_draw_not_complete", "actual_publication_recovers", "retained_geometry_not_complete",
        "no_surface_requires_retirement", "retained_cross_not_complete", "actual_cross_retirement_recovers",
        "actual_gpu_pending_not_complete", "actual_gpu_successor_recovers", "record_retained_gpu_not_current",
        "record_cpu_completion_without_gpu",
    ),
    "desktop_gpu_relight_owner": ("cpu_padded_bytes_match", "current_certificate", "scope_restored"),
    "relight_cancel_quiesce_resume": (
        "exact_spec_retained", "no_dispatch_during_quiesce", "certified_air_successor",
        "outside_band_target", "replacement_retires_debt",
    ),
    **{f"relight_stale_{name}": ("certified_air_successor",) for name in RELIGHT_REASONS},
    **{f"persisted_world_load_{name}": ("certified_field", "real_async_load_owner", "terrain_fluid_preserved")
       for name in ("compatible", "materials", "legacy")},
    **{f"seal_map_{name}": ("actual_owners_saved", "control_untouched", "dirty_map_before_remesh",
                           "light_obligation_retained", "no_mesh_published") for name in ("far", "near")},
    **{f"fluid_visual_{name}": ("capacity_exercised", "cold_block_and_fluid_state",
                               "dirty_after_drain", "dirty_before_drain") for name in ("rejection", "eviction")},
    **{f"fluid_light_{name}": ("accepted", "dirty_owner", "mutated", "source_state")
       for name in ("addition", "removal_alcove", "player_placement")},
    **{name: SAVE_REQUIRED for name in SAVE_CASES},
}
FLAT_CASES = {
    (False, False): "flat_section_publication",
    (True, False): "face_repair_lifecycle",
    (False, True): "flow_signed_publication",
}
SCOPES = {
    "save_recovery": "Incomplete and failed writes, retry, full-save facade, runner and fences",
    "save_lifecycle": "Isolated terrain save API failures and recovery, full-save facade and runner gates",
    "flat_section_publication": "CPU/Flat geometry publication and replacement",
    "face_repair_lifecycle": "CPU/Flat face repair and current successor publication",
    "flow_signed_publication": "CPU/Flat signed-slice flow publication",
}


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def exact(row, **expected):
    require(isinstance(row, dict), "expected an object")
    for field, value in expected.items():
        actual = row.get(field)
        require(type(actual) is type(value) and actual == value, f"invalid {field}")


def true_flags(row, fields):
    exact(row, **dict.fromkeys(fields, True))


def positive_int(row, field):
    number = row.get(field)
    require(type(number) is int and number > 0, f"invalid {field}")


def indexed_rows(rows, field, required):
    require(isinstance(rows, list), f"missing {field} rows")
    result = {}
    for row in rows:
        require(isinstance(row, dict) and isinstance(row.get(field), str) and row[field],
                f"invalid {field} row")
        name = row[field]
        require(name not in result, f"duplicate {field}: {name}")
        exact(row, status="PASS")
        result[name] = row
    require(set(required) <= result.keys(), f"missing {field}: {', '.join(sorted(set(required) - result.keys()))}")
    return result


def phase_end(row, field, final):
    phases = row.get(field)
    require(isinstance(phases, list) and phases and all(isinstance(name, str) and name for name in phases)
            and phases[-1] == final, f"invalid {field} completion")


def validate_saves(cases):
    for name in SAVE_CASES:
        case = cases[name]
        write_failure = name == "write_failure"
        exact(case, **dict.fromkeys(WRITE_ONLY, write_failure))
        for field in ("files_preserved", "dirty_preserved"):
            positive_int(case, field)
        require(isinstance(case.get("failure"), str) and case["failure"].strip(),
                "missing controlled save failure message")
        phase_end(case, "failure_phases", "save_failed")
        phase_end(case, "recovery_phases", "done")
        operations = indexed_rows(case.get("runner_failure_gates"), "operation", SAVE_OPERATIONS)
        for operation in SAVE_OPERATIONS:
            phase_end(operations[operation], "phases", "save_failed")
        fence = case.get("write_fence_evidence")
        require(isinstance(fence, dict) and (write_failure or not fence), "invalid write fence evidence")
        if write_failure:
            exact(fence, blocked_after_drain=True, ack_after_sync_switch=True)
            waited = fence.get("timeout_seconds")
            require(type(waited) in (int, float) and 9.99 <= waited < 13,
                    "invalid native I/O timeout")
            for field, final in (("timeout_phases", "save_failed"), ("fenced_save_phases", "done"),
                                 ("late_exit_phases", "save_failed"), ("resumable_late_edit_phases", "done")):
                phase_end(fence, field, final)


def validate_replacement(report, *, gpu):
    rows = report.get("mesh_world_replacement")
    relight = report.get("relight_world_retirement")
    require(isinstance(rows, list) and len(rows) == 1, "expected one mesh world replacement")
    require(isinstance(relight, list) and len(relight) == 1, "expected one relight world retirement")
    exact(rows[0], status="PASS", gpu=gpu, cpu_forced=not gpu, packed_allowed=gpu,
          old_accepted=True, completed=int(not gpu), gpu_pending=int(gpu), gpu_queued=int(gpu),
          retired=True, current=True, packed_successor=gpu)
    exact(relight[0], gpu=gpu, queued=0, retired=True)


def validate_default(report, cases):
    validate_replacement(report, gpu=True)
    exact(report, fluid_drying_policy_restored=True)
    for name, fields in DEFAULT_CASE_FLAGS.items():
        try:
            true_flags(cases[name], fields)
        except ValueError as error:
            raise ValueError(f"{name}: {error}") from error
    exact(cases["desktop_gpu_relight_owner"], actual_dispatches=15)
    for name, reason in RELIGHT_REASONS.items():
        case = cases[f"relight_stale_{name}"]
        exact(case, validation_reason=reason, stale_applied=0)
        positive_int(case, "successor_job")
    for name in ("far", "near"):
        positive_int(cases[f"seal_map_{name}"], "cached_dry_columns")
    for name in ("addition", "removal_alcove", "player_placement"):
        case = cases[f"fluid_light_{name}"]
        exact(case, physics_tick_called=(name != "player_placement"))
        before, delivered, recomputed = (case.get(k) for k in ("sky_before", "sky_delivered", "sky_explicit_recompute"))
        require(all(type(v) is int and 0 <= v <= 15 for v in (before, delivered, recomputed))
                and delivered == recomputed and (delivered > before if name == "removal_alcove" else delivered < before),
                f"invalid fluid light delivery: {name}")
    validate_saves(cases)


def validate_flat(report, case, kind):
    if kind == "flat_section_publication":
        validate_replacement(report, gpu=False)
        true_flags(case, ("physical_certificate_absent", "actual_publication_recovers",
                          "geometry_mutation_rejected", "replacement_without_relight"))
        phases = ("unpublished", "published", "stale_geometry", "replacement")
        rows = report.get("flat_publication_steps")
        require(isinstance(rows, list) and len(rows) == len(phases), "missing Flat publication steps")
        for row, phase in zip(rows, phases):
            current = phase in ("published", "replacement")
            exact(row, phase=phase, physical=False, complete=current,
                  section_current=current, inputs_current=current)
            if current:
                exact(row, drawable=True)
    elif kind == "face_repair_lifecycle":
        for field, flags in {
            "face_repair_queue": ("deduped", "missing_peer_retained", "current_successor"),
            "face_repair_retirement": ("removed_owner_retired", "fresh_incarnation", "current_reissue"),
            "face_repair_world_replacement": ("epoch_changed", "old_owners_retired", "fresh_incarnation", "current_successor"),
            "face_repair_overlay": ("actual_overlay_published", "missing_peer_retained", "dependency_transferred",
                                    "same_state_refused", "current_successor"),
        }.items():
            true_flags(report.get(field), flags)
    else:
        rows = report.get("flow_signed_publication")
        expected = {(mode, cycle) for mode in range(3) for cycle in range(2)}
        require(isinstance(rows, list) and len(rows) == len(expected), "missing signed flow rows")
        observed = set()
        for row in rows:
            exact(row, merged=True, dispatched=1, both_dirty=True, both_current=True)
            mode, cycle = row.get("mode"), row.get("round")
            require(type(mode) is int and type(cycle) is int, "invalid signed flow row identity")
            observed.add((mode, cycle))
        require(observed == expected, "incomplete signed flow mode/round coverage")


def validate_ui(report):
    # Native UI reports record the intentionally displayed message as "error".
    # The producer uses "failure" for a failed probe assertion or exception.
    require(isinstance(report.get("error"), str) and report["error"].strip(),
            "missing displayed save error")
    exact(report, close_callback_called=False, loading_close_requested_quit=False,
          failure_screen_retained=True, loading_close_intercepted=True, retry_via_mouse=True,
          progress_storage_retired=True, fatal_save_menu="PASS", fatal_save_scope=FATAL_AUTOSAVE_SCOPE)
    exact(report.get("fatal_autosave"), fault_count=1, dirty_edit_retained=True, committed_predecessor_retained=True)


def unique_object(pairs):
    value = {}
    for field, entry in pairs:
        require(field not in value, f"duplicate JSON field: {field}")
        value[field] = entry
    return value


def component(artifacts, path, schema, contradictory, validator, **metadata):
    try:
        report = json.loads((artifacts / path).read_bytes(), object_pairs_hook=unique_object)
    except FileNotFoundError:
        return dict(status="UNTESTED", reason="missing_native_probe_report", artifact=path, **metadata)
    except (OSError, ValueError) as error:
        return dict(status="FAIL", reason="unreadable_native_probe_report", artifact=path, detail=str(error), **metadata)
    try:
        exact(report, schema=schema)
        if report.get("status") != "PASS" or any(key in report for key in contradictory):
            return dict(status="FAIL", reason="failed_native_probe_report", artifact=path,
                        native_status=report.get("status"),
                        **{key: report[key] for key in contradictory if key in report}, **metadata)
        proof = validator(report)
    except ValueError as error:
        return dict(status="FAIL", reason="invalid_native_probe_evidence", artifact=path, detail=str(error), **metadata)
    return dict(status="PASS", reason="verified_native_probe_evidence", artifact=path, **metadata, **proof)


def evaluate(artifacts, *, flat_publication=False, face_repair_only=False, flow_only=False,
             save_recovery_only=False):
    """Evaluate both independent receipts under the requested native mode."""
    flags = (flat_publication, face_repair_only, flow_only)
    require(all(type(flag) is bool for flag in flags) and (flat_publication or not any(flags[1:]))
            and not (face_repair_only and flow_only), "invalid terrain probe options")
    mode = FLAT_CASES[flags[1:]] if flat_publication else "save_lifecycle"

    require(type(save_recovery_only) is bool and not (save_recovery_only and flat_publication),
            "invalid save recovery mode")
    if save_recovery_only:
        mode = "save_recovery"

    def terrain_proof(report):
        if save_recovery_only:
            exact(report, variant=mode, modified_upper_fragment_preserved=True)
            cases = indexed_rows(report.get("cases"), "kind", SAVE_CASES)
            require(len(cases) == len(SAVE_CASES), "unexpected cases in save recovery")
            for case in cases.values():
                true_flags(case, SAVE_REQUIRED)
            validate_saves(cases)
        elif flat_publication:
            exact(report, variant="flat_publication", face_repair_only=face_repair_only, flow_only=flow_only)
            cases = indexed_rows(report.get("cases"), "kind", (mode,))
            require(len(cases) == 1, "unexpected cases in scoped Flat probe")
            validate_flat(report, cases[mode], mode)
        else:
            require(not any(flag in report for flag in ("variant", "face_repair_only", "flow_only")),
                    "terrain report mode does not match the requested save lifecycle")
            cases = indexed_rows(report.get("cases"), "kind", DEFAULT_CASE_FLAGS)
            require(set(FLAT_CASES.values()).isdisjoint(cases),
                    "unexpected Flat case in save lifecycle probe")
            validate_default(report, cases)
        return {"cases": sorted(cases), "save_lifecycle_covered": mode == "save_lifecycle"}

    def ui_proof(report):
        validate_ui(report)
        proof = {"fatal_autosave_fault_count": report["fatal_autosave"]["fault_count"]}
        if save_recovery_only:
            decision = report.get("quarantine")
            exact(decision, stale_click_revoked=True, preserved_bad_files=1, other_edit_reopened=True)
            require(isinstance(decision.get("warning"), str) and "(112, -32)" in decision["warning"],
                    "the warning must identify the disposable damaged column")
            exact(report.get("newer_format"), preflight_retained_session=True,
                  direct_load_refused=True, marker_unchanged=True)
            proof.update(quarantine_verified=True, newer_format_refused=True)
        return proof

    return {
        "terrain_save_failure": component(
            artifacts, TERRAIN_PATH, TERRAIN_SCHEMA, ("error", "failure", "fluid_arrival_failure"), terrain_proof,
            mode=mode, scope=SCOPES[mode]),
        "save_error_ui": component(
            artifacts, UI_PATH, UI_SCHEMA, ("failure",), ui_proof,
            scope="Native save error display, mouse retry, and queued disk-full autosave menu"),
    }
