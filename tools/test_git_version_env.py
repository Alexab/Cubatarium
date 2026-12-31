"""Regression tests for the Windows version refresh invoked by MSBuild."""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import unittest


WRAPPER = Path(__file__).resolve().parents[1] / "cmake" / "RunVersionWithGitEnv.py"
spec = importlib.util.spec_from_file_location("version_wrapper", WRAPPER)
wrapper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wrapper)


class VersionEnvironmentTest(unittest.TestCase):
    def test_only_restore_known_empty_entries(self):
        source = {"GIT_CONFIG_KEY_0": "test.a", "GIT_CONFIG_KEY_1": "test.b",
                  "GIT_CONFIG_VALUE_1": "current", "GIT_CONFIG_KEY_3": "test.c"}
        actual = wrapper.version_environment(source, "0,1,2")
        self.assertEqual(actual, {**source, "GIT_CONFIG_VALUE_0": ""})
        self.assertNotIn("GIT_CONFIG_VALUE_0", source)

    def test_child_receives_empty_value_and_returns_its_exit_status(self):
        # Synthetic variable outside the user's active Git option range.
        index = str(int(os.environ.get("GIT_CONFIG_COUNT", "0")) + 10)
        key = f"GIT_CONFIG_VALUE_{index}"
        env = os.environ.copy()
        env[f"GIT_CONFIG_KEY_{index}"] = "test.empty"
        env.pop(key, None)
        child = f"import os,sys; sys.exit(7 if os.environ.get({key!r}) == '' else 3)"
        result = subprocess.run([sys.executable, "-B", str(WRAPPER), index,
                                 sys.executable, "-B", "-c", child], env=env)
        self.assertEqual(result.returncode, 7)


if __name__ == "__main__":
    unittest.main()
