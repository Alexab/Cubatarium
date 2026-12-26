import copy
import json
from pathlib import Path
import tempfile
import unittest

import engine_terrain_probe_evidence as probe


def ui_report():
    return {
        "schema": "save-error-ui-native.v1", "status": "PASS",
        "error": "Terrain save failed. Local edits remain in memory; retry saving before leaving.",
        "close_callback_called": False, "loading_close_requested_quit": False,
        "loading_close_intercepted": True, "failure_screen_retained": True,
        "retry_via_mouse": True, "progress_storage_retired": True,
        "fatal_save_menu": "PASS",
        "fatal_save_scope": "Queued WindowManager autosave with no_space_on_device injected during terrain capture",
        "fatal_autosave": {"fault_count": 1, "dirty_edit_retained": True, "committed_predecessor_retained": True},
    }


def replacement_report(*, gpu):
    return dict(mesh_world_replacement=[dict(status="PASS", gpu=gpu, cpu_forced=not gpu, packed_allowed=gpu,
                                             old_accepted=True, completed=int(not gpu), gpu_pending=int(gpu),
                                             gpu_queued=int(gpu), retired=True, current=True, packed_successor=gpu)],
                relight_world_retirement=[dict(gpu=gpu, queued=0, retired=True)])


def terrain_report():
    cases = {kind: dict(kind=kind, status="PASS", **dict.fromkeys(flags, True))
             for kind, flags in probe.DEFAULT_CASE_FLAGS.items()}
    cases["desktop_gpu_relight_owner"]["actual_dispatches"] = 15
    for name, reason in probe.RELIGHT_REASONS.items():
        cases[f"relight_stale_{name}"].update(validation_reason=reason, stale_applied=0, successor_job=9401)
    for name in ("near", "far"):
        cases[f"seal_map_{name}"]["cached_dry_columns"] = 4
    for name, before, after in (("addition", 14, 13), ("removal_alcove", 12, 13), ("player_placement", 15, 14)):
        cases[f"fluid_light_{name}"].update(physics_tick_called=name != "player_placement",
                                            sky_before=before, sky_delivered=after, sky_explicit_recompute=after)
    for name in ("incomplete", "write_failure"):
        write = name == "write_failure"
        cases[name].update(
            **dict.fromkeys(probe.WRITE_ONLY, write), files_preserved=7, dirty_preserved=1,
            failure="The controlled save failed.", failure_phases=["scan", "save_failed"],
            recovery_phases=["scan", "chunks", "save_metadata", "done"],
            runner_failure_gates=[dict(operation=op, status="PASS", phases=["scan", "save_failed"])
                                  for op in ("save_then_load", "save_then_create", "shutdown")],
            write_fence_evidence=dict(timeout_seconds=10.01, timeout_phases=["save_failed"],
                                      blocked_after_drain=True, ack_after_sync_switch=True,
                                      fenced_save_phases=["done"], late_exit_phases=["save_failed"],
                                      resumable_late_edit_phases=["done"]) if write else {},
        )
    return dict(schema="terrain-save-failure-native.v1", status="PASS", cases=list(cases.values()),
                fluid_drying_policy_restored=True, **replacement_report(gpu=True))


def flat_report(*, face=False, flow=False):
    report = dict(schema="terrain-save-failure-native.v1", status="PASS", variant="flat_publication",
                  face_repair_only=face, flow_only=flow)
    if face:
        report.update(
            cases=[dict(kind="face_repair_lifecycle", status="PASS")],
            face_repair_queue=dict(deduped=True, missing_peer_retained=True, current_successor=True),
            face_repair_retirement=dict(removed_owner_retired=True, fresh_incarnation=True, current_reissue=True),
            face_repair_world_replacement=dict(epoch_changed=True, old_owners_retired=True,
                                               fresh_incarnation=True, current_successor=True),
            face_repair_overlay=dict(actual_overlay_published=True, missing_peer_retained=True,
                                     dependency_transferred=True, same_state_refused=True, current_successor=True),
        )
    elif flow:
        report.update(
            cases=[dict(kind="flow_signed_publication", status="PASS")],
            flow_signed_publication=[
                dict(mode=mode, round=cycle, merged=True, dispatched=1, both_dirty=True, both_current=True)
                for mode in range(3) for cycle in range(2)
            ],
        )
    else:
        report.update(replacement_report(gpu=False))
        report.update(
            cases=[dict(kind="flat_section_publication", status="PASS", physical_certificate_absent=True,
                        actual_publication_recovers=True, geometry_mutation_rejected=True, replacement_without_relight=True)],
            flat_publication_steps=[
                dict(phase=phase, physical=False, complete=current, section_current=current,
                     inputs_current=current, drawable=drawable)
                for phase, current, drawable in (
                    ("unpublished", False, False), ("published", True, True),
                    ("stale_geometry", False, True), ("replacement", True, True))
            ],
        )
    return report


def write_report(root, path, report):
    dest = root / path
    dest.parent.mkdir(exist_ok=True, parents=True)
    dest.write_text(json.dumps(report), encoding="utf-8")


class TerrainProbeEvidenceTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def terrain_result(self, report, **options):
        write_report(self.root, probe.TERRAIN_PATH, report)
        return probe.evaluate(self.root, **options)["terrain_save_failure"]

    def test_save_recovery_is_scoped_and_needs_both_failures_and_the_edit(self):
        full = terrain_report()
        cases = [row for row in full["cases"] if row["kind"] in probe.SAVE_CASES]
        report = dict(full, variant="save_recovery", cases=cases, modified_upper_fragment_preserved=True)
        scoped = dict(save_recovery_only=True)
        self.assertEqual(self.terrain_result(report, **scoped)["status"], "PASS")
        self.assertEqual(self.terrain_result(report)["status"], "FAIL")
        for bad in (full, dict(report, cases=cases[:1]), dict(report, modified_upper_fragment_preserved=False),
                    dict(report, cases=[dict(cases[0], runner_retry_checked=False), cases[1]])):
            self.assertEqual(self.terrain_result(bad, **scoped)["status"], "FAIL")

    def test_missing_reports_are_independent_and_untested(self):
        self.assertEqual({v["status"] for v in probe.evaluate(self.root).values()}, {"UNTESTED"})
        write_report(self.root, probe.UI_PATH, ui_report())
        verdict = probe.evaluate(self.root)
        self.assertEqual(verdict["terrain_save_failure"]["status"], "UNTESTED")
        self.assertEqual(verdict["save_error_ui"]["status"], "PASS")

    def test_full_probe_reports_its_twenty_cases_and_expected_failed_save_ui(self):
        write_report(self.root, probe.UI_PATH, ui_report())
        terrain = self.terrain_result(terrain_report())
        self.assertEqual(terrain["status"], "PASS")
        self.assertEqual(len(terrain["cases"]), 20)
        self.assertIs(terrain["save_lifecycle_covered"], True)
        self.assertEqual(probe.evaluate(self.root)["save_error_ui"]["fatal_autosave_fault_count"], 1)

    def test_corrupt_json_and_duplicate_fields_fail(self):
        target = self.root / probe.TERRAIN_PATH
        target.parent.mkdir()
        for payload in (b"{", b'{"status":"FAIL","status":"PASS"}'):
            with self.subTest(payload=payload):
                target.write_bytes(payload)
                self.assertEqual(probe.evaluate(self.root)["terrain_save_failure"]["status"], "FAIL")

    def test_wrong_schema_nonpass_and_contradictory_error_fail(self):
        for change in ({"schema": "terrain-save-failure-native.v2"}, {"schema": True},
                       {"status": "FAIL"}, {"status": False}, {"error": "native exception"},
                       {"error": None}, {"failure": "native exception"}, {"fluid_arrival_failure": {}}):
            with self.subTest(change=change):
                result = self.terrain_result(terrain_report() | change)
                self.assertEqual(result["status"], "FAIL")
                self.assertNotIn("save_lifecycle_covered", result)
        self.assertEqual(self.terrain_result([])["status"], "FAIL")

    def test_declared_pass_with_missing_or_contradicting_case_fails(self):
        report = terrain_report()
        for change in ({"cases": report["cases"][:-1]},
                       {"cases": report["cases"] + [report["cases"][0]]},
                       {"cases": report["cases"][:-1] + [report["cases"][-1] | {"status": "FAIL"}]},
                       {"fluid_drying_policy_restored": False}):
            with self.subTest(change=change):
                self.assertEqual(self.terrain_result(report | change)["status"], "FAIL")
        for field, invalid in (("cold_edit_preserved", 1), ("dirty_preserved", True), ("folder_switch_checked", False),
                               ("failure_phases", ["done"]), ("runner_failure_gates", []),
                               ("write_fence_evidence", {})):
            with self.subTest(field=field):
                copy_report = copy.deepcopy(report)
                copy_report["cases"][-1][field] = invalid
                self.assertEqual(self.terrain_result(copy_report)["status"], "FAIL")

        for field in ("blocked_after_drain", "ack_after_sync_switch"):
            for value in (False, None, 1):
                copy_report = copy.deepcopy(report)
                fence = copy_report["cases"][-1]["write_fence_evidence"]
                if value is None:
                    del fence[field]
                else:
                    fence[field] = value
                with self.subTest(field=field, value=value):
                    self.assertEqual(self.terrain_result(copy_report)["status"], "FAIL")

    def test_each_flat_mode_is_scoped_and_requires_its_exact_case_and_flags(self):
        for face, flow in ((False, False), (True, False), (False, True)):
            with self.subTest(face=face, flow=flow):
                source = flat_report(face=face, flow=flow)
                opts = dict(flat_publication=True, face_repair_only=face, flow_only=flow)
                verdict = self.terrain_result(source, **opts)
                self.assertEqual(verdict["status"], "PASS")
                self.assertIs(verdict["save_lifecycle_covered"], False)
                self.assertEqual(verdict["cases"], [source["cases"][0]["kind"]])
                self.assertEqual(self.terrain_result(source)["status"], "FAIL")
                self.assertEqual(self.terrain_result(terrain_report(), **opts)["status"], "FAIL")
                self.assertEqual(self.terrain_result(source | {"flow_only": 0}, **opts)["status"], "FAIL")
                source.pop("face_repair_only")
                self.assertEqual(self.terrain_result(source, **opts)["status"], "FAIL")

    def test_flat_case_wording_cannot_replace_actual_variant_proof(self):
        for opts, source, field in (
            ({}, flat_report(), "flat_publication_steps"),
            ({"face_repair_only": True}, flat_report(face=True), "face_repair_overlay"),
            ({"flow_only": True}, flat_report(flow=True), "flow_signed_publication"),
        ):
            with self.subTest(opts=opts):
                source.pop(field)
                self.assertEqual(self.terrain_result(source, flat_publication=True, **opts)["status"], "FAIL")
        self.assertEqual(self.terrain_result(flat_report(face=True), flat_publication=True, flow_only=True)["status"],
                         "FAIL")

    def test_world_replacement_requires_the_correct_backend_and_owners(self):
        for gpu, make in ((False, flat_report), (True, terrain_report)):
            options = {"flat_publication": not gpu}
            other = make() | replacement_report(gpu=not gpu)
            self.assertEqual(self.terrain_result(other, **options)["status"], "FAIL")
            for key in ("mesh_world_replacement", "relight_world_retirement"):
                for rows in ([], make()[key] * 2):
                    self.assertEqual(self.terrain_result(make() | {key: rows}, **options)["status"], "FAIL")
                for field, value in make()[key][0].items():
                    with self.subTest(gpu=gpu, key=key, field=field):
                        source = make()
                        source[key][0][field] = (not value if type(value) is bool
                                                 else value + 1 if type(value) is int else "FAIL")
                        self.assertEqual(self.terrain_result(source, **options)["status"], "FAIL")

    def test_save_recovery_requires_consent_and_both_format_refusals(self):
        def verdict(report):
            write_report(self.root, probe.UI_PATH, report)
            return probe.evaluate(self.root, save_recovery_only=True)["save_error_ui"]["status"]

        report = ui_report()
        self.assertEqual(verdict(report), "FAIL")
        report["quarantine"] = dict(warning="Saved terrain near block (112, -32)",
                                    stale_click_revoked=True, preserved_bad_files=1, other_edit_reopened=True)
        report["newer_format"] = dict(preflight_retained_session=True,
                                      direct_load_refused=True, marker_unchanged=True)
        self.assertEqual(verdict(report), "PASS")
        for group in ("quarantine", "newer_format"):
            for name in report[group]:
                with self.subTest(group=group, name=name):
                    altered = copy.deepcopy(report)
                    altered[group][name] = False
                    self.assertEqual(verdict(altered), "FAIL")
        for change in (dict(warning="Saved terrain near block (112, 32)"),
                       dict(preserved_bad_files=True), dict(preserved_bad_files=2)):
            altered = copy.deepcopy(report)
            altered["quarantine"].update(change)
            self.assertEqual(verdict(altered), "FAIL")

    def test_ui_requires_native_flags_and_counts_and_rejects_actual_failure(self):
        for update in ({"schema": "foreign"}, {"status": "FAIL"}, {"failure": "native exception"},
                       {"error": None}, {"retry_via_mouse": 1}, {"loading_close_requested_quit": True},
                       {"fatal_save_menu": "UNTESTED"}, {"fatal_autosave": {"fault_count": 1}},
                       {"fatal_autosave": ui_report()["fatal_autosave"] | {"fault_count": True}}):
            with self.subTest(update=update):
                write_report(self.root, probe.UI_PATH, ui_report() | update)
                self.assertEqual(probe.evaluate(self.root)["save_error_ui"]["status"], "FAIL")


if __name__ == "__main__":
    unittest.main()
