import copy
import json
import unittest

from hashlib import sha256
from engine_s6_execution_contract import DEFAULT, HISTORICAL, PERFORMANCE, assess, verify_save_inputs


class MatrixContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.candidate = json.loads(DEFAULT.read_text(encoding="utf-8"))
        cls.historical = json.loads(HISTORICAL.read_text(encoding="utf-8"))

    def mutated(self):
        return copy.deepcopy(self.candidate)

    def reject(self, value, reason):
        result = assess(value, self.historical)
        self.assertEqual(result["structure_verdict"], "FAIL")
        self.assertTrue(any(reason in e for e in result["errors"]), result["errors"])
        self.assertFalse(result["runtime_executed"])

    def test_candidate_not_executable(self):
        result = assess(self.candidate, self.historical)
        self.assertEqual(result["structure_verdict"], "PASS", result["errors"])
        self.assertEqual(result["execution_verdict"], "INCOMPLETE")
        self.assertEqual((result["case_count"], result["functional_phase_slots"]), (50, 84))
        self.assertFalse(result["S6_complete"])

    def test_source_controls(self):
        source = self.candidate["saves"]
        def lookup(path):
            return next(s["exact_final_snapshot_sha256"] for s in source.values()
                        if s["sealed_source_path"] == str(path))

        def verify(matrix, change=None, read=lookup):
            raw = json.dumps(matrix).encode()
            decision = json.loads(PERFORMANCE.read_bytes())
            decision["matrix_candidate"].update(bytes=len(raw), sha256=sha256(raw).hexdigest())
            if change:
                change(decision)
            return verify_save_inputs(matrix, raw, decision, read)

        checked = verify(self.candidate)
        self.assertEqual(sum(len(s["cases"]) for s in checked["sources"].values()), 50)
        self.assertFalse(checked["route_start_verified"])
        for field in ("seed", "pose", "sealed_source_path", "exact_final_snapshot_sha256", "seal_receipt"):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "seal identity"):
                matrix = self.mutated()
                matrix["saves"]["W164"][field] = None
                verify(matrix)
        with self.assertRaisesRegex(ValueError, "source content"):
            verify(self.candidate, read=lambda _: "0"*64)
        with self.assertRaisesRegex(ValueError, "matrix binding"):
            verify(self.candidate, lambda d: d["matrix_candidate"].update(sha256="0"*64))
        with self.assertRaisesRegex(ValueError, "long profile membership"):
            verify(self.candidate, lambda d: d["long_profiles"].pop())
        with self.assertRaisesRegex(ValueError, "long profile identity"):
            verify(self.candidate, lambda d: d["long_profiles"][0].update(case_id="long-matched-w164"))

    def test_crossed_source(self):
        matrix = self.mutated()
        matrix["rows"][0]["seed"] = matrix["saves"]["W164"]["seed"]
        self.reject(matrix, "seed:startup")

    def test_missing_core(self):
        v = self.mutated(); v["rows"] = [r for r in v["rows"] if r["id"] != "startup"]
        self.reject(v, "historical_payload:startup")

    def test_missing_historical_candidate(self):
        v = self.mutated(); v["rows"] = [r for r in v["rows"] if r["id"] != "air-pocket-load"]
        self.reject(v, "historical_payload:air-pocket-load")

    def test_sync_request_not_cpu_parity(self):
        v = self.mutated(); v["coverage_map"]["backend_parity"]["desktop-cpu-full-direct"].append("rgb-air-sync")
        self.reject(v, "backend_claim:rgb-air-sync")

    def test_optics_off_required(self):
        v = self.mutated(); next(r for r in v["rows"] if r["id"].startswith("optics-"))["phases"].remove("observer-OFF")
        self.reject(v, "optics_phases")

    def test_control_restoration_required(self):
        v = self.mutated(); next(r for r in v["rows"] if r["id"] == "negative-wrong-binding")["phases"].remove("exact-restored")
        self.reject(v, "control_phases")

    def test_ready_requires_bindings(self):
        v = self.mutated(); v["rows"][0]["execution_ready"] = True
        self.reject(v, "unbound_ready")

    def test_unknown_coverage_target(self):
        v = self.mutated(); v["coverage_map"]["startup"].append("absent-row")
        self.reject(v, "coverage_target")

    def test_duplicate_case(self):
        v = self.mutated(); v["rows"].append(copy.deepcopy(v["rows"][0]))
        self.reject(v, "duplicate_case_id")

    def test_reuse_needs_direct_proof(self):
        v = self.mutated(); v["execution_dispositions"][0]["decision"] = "REUSE"
        self.reject(v, "reuse_proof")

    def test_approval_must_bind_membership(self):
        v = self.mutated(); v["membership_approval"] = {"status": "APPROVED"}
        self.reject(v, "membership_approval_binding")

    def test_cpu_integration_not_gpu_evidence(self):
        v = self.mutated()
        next(r for r in v["rows"] if r["id"] == "ecology-full-original")["backend_profile"] = "desktop-gpu-full-mdi"
        self.reject(v, "cpu_functional_backend")


if __name__ == "__main__":
    unittest.main()
