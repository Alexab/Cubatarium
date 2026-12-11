"""Synthetic validator mutation controls. These are never native execution evidence."""
import copy
import unittest
from engine_coordinator_probe import PIPELINE_CASES, evaluate_pipeline_report, pipeline_profile


def fixture(full):
    state = dict(data_preserved=True, accepted_record_preserved=True, publication=1,
                 progress=0, gpu_token=0, actual_profile="full" if full else "flat",
                 backend="gpu_greedy" if full else "cpu_greedy", cpu_owner=False,
                 pending_gpu=False, gpu_live_draw=False, current=True, inputs_current=True,
                 drawable=True, lit_face=True, visual=0)
    before = dict(state, predecessor_preserved=True, worker_idle_confirmed=True,
                  completed=0 if full else 1, kicked_count=0, queued=full, pipeline_ready=full)
    operation = dict(state, predecessor_preserved=True, publication=1 if full else 2,
                     pending_gpu=full, progress=1 if full else 0, visual=3 if full else 0)
    end = dict(state, complete=True, record_present=True, dirty=False, publication=2,
               gpu_live_draw=full, gpu_token=5 if full else 0, progress=2 if full else 0,
               published_geom=2, current_geom=2, published_light=1, current_light=1)
    profile = state["actual_profile"]
    return dict(schema="b05-original-pipeline-native.v1",
                status="PASS_SCOPED_ORIGINAL_PIPELINE_NATIVE_FULL51_AND_B05_OPEN",
                selected_case=36 if full else 37, B05_complete=False, profile=profile,
                application=dict(requested_profile=profile, active_pipeline=profile),
                physical_seconds=0.1, gl=dict(probed=True, query_error=0, force_cpu=not full,
                version="synthetic", renderer="synthetic", glsl="synthetic", compute=full,
                ssbo=full, major=4, minor=3, max_compute_invocations=1024, max_ssbo_bindings=8),
                before=before, operation=operation, consumer=end,
                operation_kicks=1 if full else 0, operation_finishes=0)


class PipelineReportControls(unittest.TestCase):
    def test_exact_selectors(self):
        for bad in (None, "coordinator-O37junk", "coordinator-O36", "coordinator-O39", "coordinator-O037"):
            with self.assertRaises(ValueError):
                pipeline_profile(bad)

    def test_synthetic_valid_envelopes(self):
        for full, case in zip((True, False), PIPELINE_CASES):
            value = evaluate_pipeline_report(fixture(full), case, pipeline_profile(case))
            self.assertEqual(value["status"], "PASS")
            self.assertIs(value["native_execution_proven"], False)

    def test_mutations_fail_closed(self):
        edits = [((), "schema", "b05-original-pipeline-positive-allocation.v1"),
                 ((), "status", "PASS"), ((), "B05_complete", True), ((), "selected_case", True),
                 ((), "physical_seconds", True), ((), "physical_seconds", float("nan")),
                 ((), "physical_seconds", 10.01), ((), "exception", "failure"),
                 (("gl",), "probed", 1), (("gl",), "query_error", True),
                 (("gl",), "renderer", ""), (("before",), "worker_idle_confirmed", False),
                 (("before",), "completed", True), (("before",), "predecessor_preserved", False),
                 (("operation",), "accepted_record_preserved", False),
                 (("consumer",), "inputs_current", False), (("consumer",), "gpu_token", False),
                 (("consumer",), "dirty", True), (("consumer",), "publication", 1),
                 (("consumer",), "published_geom", 1), (("consumer",), "current_light", 2),
                 (("consumer",), "actual_profile", "wrong"), (("consumer",), "backend", "wrong")]
        for full, case in zip((True, False), PIPELINE_CASES):
            base = fixture(full)
            for path, key, bad in edits:
                with self.subTest(case=case, path=path, key=key, bad=bad):
                    value = copy.deepcopy(base); obj = value
                    for part in path: obj = obj[part]
                    obj[key] = bad
                    self.assertEqual(evaluate_pipeline_report(value, case, pipeline_profile(case))["status"], "FAIL")
            for key in base:
                value = copy.deepcopy(base); del value[key]
                self.assertEqual(evaluate_pipeline_report(value, case, pipeline_profile(case))["status"], "FAIL", key)
            self.assertEqual(evaluate_pipeline_report(base, case, "wrong")["status"], "FAIL")
        for bad in (None, [], "PASS", {}, {"status": "PASS"}):
            self.assertEqual(evaluate_pipeline_report(bad, PIPELINE_CASES[0], "full")["status"], "FAIL")

    def test_backend_specific_rejections(self):
        for full, path, key, bad in [(True, "gl", "compute", False), (True, "gl", "max_ssbo_bindings", 0),
                                    (True, "operation", "visual", 0), (True, "consumer", "gpu_token", 0),
                                    (False, "gl", "force_cpu", False), (False, "operation", "gpu_token", 1)]:
            value = fixture(full); value[path][key] = bad; case = PIPELINE_CASES[0 if full else 1]
            self.assertEqual(evaluate_pipeline_report(value, case, pipeline_profile(case))["status"], "FAIL")

if __name__ == "__main__": unittest.main()
