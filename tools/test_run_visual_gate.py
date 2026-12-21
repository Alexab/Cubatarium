"""Unit tests for the visual gate runner (no build, no GPU, no real ctest needed)."""
import contextlib
import io
import json
import re
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import run_visual_gate as gate

BUILD = "E:/Work/Home/Cubatarium/build/desktop-msvc"
CONFIG_REGEX = {
    "Debug": "^([Dd][Ee][Bb][Uu][Gg])$",
    "Release": "^([Rr][Ee][Ll][Ee][Aa][Ss][Ee])$",
    "MinSizeRel": "^([Mm][Ii][Nn][Ss][Ii][Zz][Ee][Rr][Ee][Ll])$",
    "RelWithDebInfo": "^([Rr][Ee][Ll][Ww][Ii][Tt][Hh][Dd][Ee][Bb][Ii][Nn][Ff][Oo])$",
}
HEADER = ("# CMake generated Testfile for \n# Source directory: E:/Work/Home/Cubatarium\n"
          f"# Build directory: {BUILD}\n# \n# This file includes the relevant testing commands "
          "required for \n# testing this directory and lists subdirectories to be tested as well.\n")


def ctest_block(name, target, *args, labels="unit", configs=tuple(CONFIG_REGEX), props="",
                build=BUILD, test_token=None):
    """One test as the Visual Studio generator writes it into CTestTestfile.cmake."""
    token = test_token or name
    lines = []
    for index, config in enumerate(configs):
        command = " ".join(f'"{part}"' for part in (f"{build}/{config}/{target}.exe", *args))
        lines.append(f'{"if" if index == 0 else "elseif"}("${{CTEST_CONFIGURATION_TYPE}}" '
                     f'MATCHES "{CONFIG_REGEX[config]}")')
        lines.append(f"  add_test({token} {command})")
        lines.append(f'  set_tests_properties({token} PROPERTIES  LABELS "{labels}"{props} '
                     '_BACKTRACE_TRIPLES "E:/Work/Home/Cubatarium/CMakeLists.txt;1969;add_test;'
                     'E:/Work/Home/Cubatarium/CMakeLists.txt;0;")')
    if len(configs) == len(CONFIG_REGEX):
        lines += ["else()", f"  add_test({token} NOT_AVAILABLE)"]
    lines.append("endif()")
    return "\n".join(lines) + "\n"


GPU_PROPS = ' SKIP_RETURN_CODE "77" TIMEOUT "30"'
CTEST_FILE = HEADER + "".join([
    ctest_block("light_sync-noop_test", "chunk_lighting_propagation_test", "--sync-noop",
                labels="unit;lighting;streaming;visual"),
    ctest_block("light_six-faces_test", "chunk_lighting_propagation_test", "--six-faces",
                labels="unit;lighting;streaming;visual"),
    ctest_block("light_calculation_certificate_test", "relight_result_install_test", "--light-proof",
                labels="unit;streaming;lighting;visual"),
    ctest_block("gpu_relight_snapshot_gl33_driver_test", "gpu_relight_snapshot_driver_test", "--gl33",
                labels="gpu;integration;lighting;streaming;visual", props=GPU_PROPS),
    # add_test(... CONFIGURATIONS Release): one branch, no else().
    ctest_block("texture_publication_mixed_window_test", "texture_publication_driver_test",
                "--mixed-window", f"{BUILD}/texture-publication-mixed-window.json",
                labels="gpu;integration;texture;memory", configs=("Release",), props=GPU_PROPS),
    ctest_block("debug_only_test", "debug_only_test", configs=("Debug",)),
    # A command that is not a build target of this tree.
    'if("${CTEST_CONFIGURATION_TYPE}" MATCHES "^([Rr][Ee][Ll][Ee][Aa][Ss][Ee])$")\n'
    '  add_test(engine_smoke_run_test "C:/Python313/python.exe" "-B" "-m" "unittest" '
    '"test_engine_smoke_run")\n'
    "endif()\n",
    'subdirs("_deps/sub-build")\n',
])
# Newer CMake writes bracket arguments; a subdirectory file must be followed too.
SUB_CTEST_FILE = (HEADER + ctest_block("sub_visual_test", "sub_target",
                                       build=f"{BUILD}/_deps/sub-build",
                                       test_token="[=[sub_visual_test]=]")
                  + "# trailing comment with add_test(fake_test \"x\")\n")

VISUAL = ["light_sync-noop_test", "light_calculation_certificate_test",
          "gpu_relight_snapshot_gl33_driver_test"]
GPU = {"gpu_relight_snapshot_gl33_driver_test"}


def json_test(name, built=False):
    """A test entry as ``ctest -N --show-only=json-v1`` prints it."""
    labels = ["gpu", "integration", "visual"] if name in GPU else ["unit", "visual"]
    test = {"backtrace": 1, "config": "Release", "name": name,
            "properties": [{"name": "LABELS", "value": labels},
                           {"name": "WORKING_DIRECTORY", "value": BUILD}]}
    if name in GPU:
        test["properties"].insert(1, {"name": "SKIP_RETURN_CODE", "value": 77})
    if built:
        test["command"] = [f"{BUILD}/Release/{name}.exe"]
    return test


def junit_xml(cases):
    """CTest --output-junit layout; cases are (name, status, child element or '')."""
    body = "".join(f'  <testcase name="{name}" classname="{name}" time="0.1" status="{status}">'
                   f"{child}<system-out>out</system-out></testcase>\n"
                   for name, status, child in cases)
    return ('<?xml version="1.0" encoding="UTF-8"?>\n<testsuite name="HOST" tests="{0}" '
            'failures="0" disabled="0" skipped="0" hostname="" time="1">\n{1}</testsuite>\n'
            ).format(len(cases), body)


SKIP_77 = '<skipped message="SKIP_RETURN_CODE=77"/>'


class TempDirTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)

    def write(self, relative, text):
        path = self.dir / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path


class CTestTestfileMappingTest(TempDirTest):
    def setUp(self):
        super().setUp()
        self.write("CTestTestfile.cmake", CTEST_FILE)
        self.write("_deps/sub-build/CTestTestfile.cmake", SUB_CTEST_FILE)

    def test_release_branch_commands_are_read_before_anything_is_built(self):
        commands = gate.ctest_commands(self.dir, "Release")
        self.assertEqual(commands["light_sync-noop_test"],
                         [f"{BUILD}/Release/chunk_lighting_propagation_test.exe", "--sync-noop"])
        self.assertEqual(commands["texture_publication_mixed_window_test"][0],
                         f"{BUILD}/Release/texture_publication_driver_test.exe")
        self.assertEqual(commands["sub_visual_test"],
                         [f"{BUILD}/_deps/sub-build/Release/sub_target.exe"])
        self.assertNotIn("debug_only_test", commands)
        self.assertNotIn("fake_test", commands)

    def test_loop_registered_and_shared_executables_map_to_their_targets(self):
        commands = gate.ctest_commands(self.dir, "Release")
        tests = [{"name": name} for name in
                 ["light_sync-noop_test", "light_six-faces_test", "light_calculation_certificate_test",
                  "gpu_relight_snapshot_gl33_driver_test", "texture_publication_mixed_window_test",
                  "sub_visual_test"]]
        # An empty CMakeLists text proves CTestTestfile.cmake alone does the mapping.
        self.assertEqual(gate.target_names(tests, commands, ""),
                         ["chunk_lighting_propagation_test", "relight_result_install_test",
                          "gpu_relight_snapshot_driver_test", "texture_publication_driver_test",
                          "sub_target"])

    def test_test_outside_the_release_configuration_is_not_mappable(self):
        commands = gate.ctest_commands(self.dir, "Profile")
        self.assertEqual(commands["light_sync-noop_test"], ["NOT_AVAILABLE"])
        with self.assertRaisesRegex(gate.GateError, "light_sync-noop_test.*not available"):
            gate.target_names([{"name": "light_sync-noop_test"}], commands, "", "Profile")

    def test_command_that_is_not_a_release_target_fails_clearly(self):
        commands = gate.ctest_commands(self.dir, "Release")
        with self.assertRaisesRegex(gate.GateError, "cannot map test 'engine_smoke_run_test'"):
            gate.target_names([{"name": "engine_smoke_run_test"}], commands, "")

    def test_unlisted_test_falls_back_to_cmakelists_and_fails_when_unknown(self):
        commands = gate.ctest_commands(self.dir, "Release")
        cmake = "add_test(NAME new_visual_test COMMAND $<TARGET_FILE:new_target> --flag)\n"
        self.assertEqual(gate.target_names([{"name": "new_visual_test"}], commands, cmake),
                         ["new_target"])
        with self.assertRaisesRegex(gate.GateError, "cannot map test 'ghost_test'"):
            gate.target_names([{"name": "ghost_test"}], commands, cmake)

    def test_missing_ctest_file_leaves_everything_to_the_fallback(self):
        self.assertEqual(gate.ctest_commands(self.dir / "nowhere", "Release"), {})


class CMakeListsFallbackTest(unittest.TestCase):
    CMAKE = """
cubatarium_add_test(NAME chunk_lighting_propagation_test SOURCES a.cpp)
foreach(_sync_light_mode sync-noop sync-neighbor six-faces)
  add_test(NAME light_${_sync_light_mode}_test
      COMMAND $<TARGET_FILE:chunk_lighting_propagation_test> --${_sync_light_mode})
endforeach()
set(UNIT_TARGETS
  mesh_publish_contract_test   # comment
  packed_quad_parity_test)
foreach(_t IN LISTS UNIT_TARGETS)
  add_test(NAME ${_t} COMMAND $<TARGET_FILE:${_t}>)
endforeach()
add_test(NAME gpu_relight_snapshot_gl33_driver_test
    COMMAND $<TARGET_FILE:gpu_relight_snapshot_driver_test> --gl33)
add_test(NAME light_calculation_certificate_test COMMAND relight_result_install_test --light-proof)
add_test(NAME tool_test COMMAND ${CMAKE_COMMAND} -P script.cmake)
cubatarium_add_test(NAME underwater_fog_column_test SOURCES b.cpp)
"""

    def test_explicit_loop_and_auto_registered_tests(self):
        expected = {
            "gpu_relight_snapshot_gl33_driver_test": "gpu_relight_snapshot_driver_test",
            "light_calculation_certificate_test": "relight_result_install_test",
            "light_sync-noop_test": "chunk_lighting_propagation_test",
            "light_six-faces_test": "chunk_lighting_propagation_test",
            "mesh_publish_contract_test": "mesh_publish_contract_test",
            "underwater_fog_column_test": "underwater_fog_column_test",
        }
        for test, target in expected.items():
            self.assertEqual(gate.target_for_test(test, self.CMAKE), target, test)

    def test_unmappable_names_fail(self):
        for test in ("light_bogus_test", "tool_test", "never_declared_test"):
            with self.assertRaises(gate.GateError, msg=test):
                gate.target_for_test(test, self.CMAKE)

    def test_conflicting_literal_registrations_fail(self):
        cmake = "add_test(NAME x_test COMMAND a_test)\nadd_test(NAME x_test COMMAND b_test)\n"
        with self.assertRaisesRegex(gate.GateError, "several targets"):
            gate.target_for_test("x_test", cmake)


class ExpectedSetTest(TempDirTest):
    CMAKE = ("set(CUBATARIUM_VISUAL_GATE_TESTS\n    light_sync-noop_test  # loop-registered\n"
             "    light_calculation_certificate_test\n    gpu_relight_snapshot_gl33_driver_test)\n"
             "foreach(_v IN LISTS CUBATARIUM_VISUAL_GATE_TESTS)\nendforeach()\n")

    def setUp(self):
        super().setUp()
        self.cmake = self.write("src/CMakeLists.txt", self.CMAKE)

    def test_fallback_reads_only_included_test_modules(self):
        self.write("src/cmake/Tests/Render.cmake", "add_test(NAME mesh_test COMMAND render_test)")
        self.write("src/cmake/Tests/Unused.cmake", "add_test(NAME mesh_test COMMAND stale_test)")
        self.cmake.write_text("include(cmake/Tests/Render.cmake)\n"
                              "# include(cmake/Tests/Unused.cmake)\n", encoding="utf-8")
        self.assertEqual(gate.target_for_test("mesh_test", gate.test_definitions(self.cmake)),
                         "render_test")

    def test_missing_module_fails_before_build(self):
        self.cmake.write_text("include(cmake/Tests/Missing.cmake)", encoding="utf-8")
        with self.assertRaises(FileNotFoundError):
            gate.test_definitions(self.cmake)

    def test_stale_configure_time_list_fails_even_if_labels_match_it(self):
        self.write("visual_gate_tests.txt", "a_test;b_test;c_test\n")
        with self.assertRaisesRegex(gate.GateError, "re-run CMake configure"):
            gate.expected_tests(self.dir, self.cmake)

    def test_equal_configured_set_in_another_order_is_accepted(self):
        self.write("visual_gate_tests.txt", ";".join(reversed(VISUAL)))
        names, source = gate.expected_tests(self.dir, self.cmake)
        self.assertEqual(names, list(reversed(VISUAL)))
        self.assertIn("visual_gate_tests.txt", source)

    def test_cmakelists_block_is_the_fallback(self):
        names, source = gate.expected_tests(self.dir, self.cmake)
        self.assertEqual(names, VISUAL)
        self.assertIn("CUBATARIUM_VISUAL_GATE_TESTS", source)

    def test_missing_sources_and_empty_list_fail(self):
        with self.assertRaises(gate.GateError):
            gate.expected_tests(self.dir, self.dir / "absent.txt")
        self.write("visual_gate_tests.txt", "\n")
        with self.assertRaisesRegex(gate.GateError, "names no visual gate tests"):
            gate.expected_tests(self.dir, self.cmake)

    def test_renamed_test_and_replaced_labels_fail(self):
        # A rename drops the old name (if(TEST ...) skips it silently); a later
        # set_tests_properties(LABELS ...) drops 'visual' from another test.
        listed = [json_test("light_sync-noop_test"), json_test("light_calc_cert_test")]
        with self.assertRaises(gate.GateError) as caught:
            gate.check_expected(listed, self.dir, self.cmake)
        message = str(caught.exception)
        self.assertIn("missing: light_calculation_certificate_test, "
                      "gpu_relight_snapshot_gl33_driver_test", message)
        self.assertIn("extra: light_calc_cert_test", message)
        gate.check_expected([json_test(name) for name in reversed(VISUAL)], self.dir, self.cmake)

    def test_no_visual_tests_fail(self):
        with self.assertRaisesRegex(gate.GateError, "no tests carry"):
            gate.check_expected([], self.dir, self.cmake)


class JUnitVerdictTest(TempDirTest):
    LABELS = {"gpu_relight_snapshot_gl33_driver_test": {"gpu", "visual"},
              "light_sync-noop_test": {"unit", "visual"}}

    def summary(self, *cases):
        path = self.write("gate.xml", junit_xml(cases))
        return gate.summarize_junit(path, self.LABELS)

    def verdicts(self, summary):
        return gate.verdict(summary, False)[0], gate.verdict(summary, True)[0]

    def test_all_passed(self):
        status, detail = gate.verdict(self.summary(("light_sync-noop_test", "run", ""),
                                                   ("gpu_relight_snapshot_gl33_driver_test", "run", "")),
                                      allow_gpu_skip=False)
        self.assertEqual(status, "PASS")
        self.assertIn("2/2", detail)

    def test_gpu_skip_with_exit_77_is_allowed_only_with_the_flag(self):
        summary = self.summary(("light_sync-noop_test", "run", ""),
                               ("gpu_relight_snapshot_gl33_driver_test", "notrun", SKIP_77))
        self.assertEqual(summary["gpu_skipped"], ["gpu_relight_snapshot_gl33_driver_test"])
        self.assertEqual(self.verdicts(summary), ("FAIL", "PASS"))

    def test_exit_77_without_the_gpu_label_always_fails(self):
        summary = self.summary(("light_sync-noop_test", "notrun", SKIP_77))
        self.assertEqual(summary["not_run"], ["light_sync-noop_test"])
        self.assertIn("not labelled 'gpu'", gate.verdict(summary, True)[1])
        self.assertEqual(self.verdicts(summary), ("FAIL", "FAIL"))

    def test_other_not_run_results_always_fail(self):
        gpu = "gpu_relight_snapshot_gl33_driver_test"
        for status, child in [("notrun", '<skipped message="Unable to find executable"/>'),
                              ("notrun", '<skipped message="Missing Configuration"/>'),
                              ("notrun", '<skipped message="SKIP_REGULAR_EXPRESSION_MATCHED"/>'),
                              ("notrun", '<skipped message="SKIP_RETURN_CODE=770"/>'),
                              ("notrun", ""), ("disabled", ""), ("weird", "")]:
            summary = self.summary((gpu, status, child))
            self.assertEqual(summary["not_run"], [gpu], (status, child))
            self.assertEqual(self.verdicts(summary), ("FAIL", "FAIL"), (status, child))

    def test_failure_and_empty_suite_fail(self):
        summary = self.summary(("light_sync-noop_test", "fail", '<failure message="Failed"/>'))
        self.assertEqual(self.verdicts(summary), ("FAIL", "FAIL"))
        self.assertEqual(self.verdicts(self.summary()), ("FAIL", "FAIL"))

    def test_report_must_cover_exactly_the_listed_tests(self):
        summary = self.summary(("light_sync-noop_test", "run", ""), ("stray_test", "run", ""))
        gate.reconcile_report(summary, ["light_sync-noop_test", "gpu_relight_snapshot_gl33_driver_test"])
        status, detail = gate.verdict(summary, True)
        self.assertEqual(status, "FAIL")
        self.assertIn("gpu_relight_snapshot_gl33_driver_test (absent from the JUnit report)", detail)
        self.assertIn("stray_test (reported but not in", detail)

    def test_labels_come_from_json_v1_properties(self):
        self.assertEqual(gate.test_labels(json_test("gpu_relight_snapshot_gl33_driver_test")),
                         {"gpu", "integration", "visual"})
        self.assertEqual(gate.test_labels({"name": "x"}), set())


class FakeTools:
    """Stands in for ctest and cmake behind subprocess.run."""

    def __init__(self, listings, junit=None, ctest_rc=0, build_rc=0):
        self.listings = list(listings)
        self.junit = junit
        self.ctest_rc = ctest_rc
        self.build_rc = build_rc
        self.calls = []

    def __call__(self, command, **kwargs):
        self.calls.append(list(command))
        if command[0] == "cmake":
            return subprocess.CompletedProcess(command, self.build_rc)
        if "-N" in command:
            names = self.listings.pop(0) if len(self.listings) > 1 else self.listings[0]
            payload = {"kind": "ctestInfo", "version": {"major": 1, "minor": 0},
                       "backtraceGraph": {}, "tests": [json_test(name) for name in names]}
            return subprocess.CompletedProcess(command, 0, stdout=json.dumps(payload), stderr="")
        if self.junit is not None:
            Path(command[command.index("--output-junit") + 1]).write_text(self.junit, encoding="utf-8")
        return subprocess.CompletedProcess(command, self.ctest_rc)

    def runs(self, tool, flag=None):
        return [call for call in self.calls if call[0] == tool and (flag is None or flag in call)]


GREEN = junit_xml([(name, "run", "") for name in VISUAL])


class GateRunTest(TempDirTest):
    def setUp(self):
        super().setUp()
        root = mock.patch.object(gate, "ROOT", self.dir)
        root.start()
        self.addCleanup(root.stop)
        self.write("CMakeLists.txt", ExpectedSetTest.CMAKE)
        self.write("CTestTestfile.cmake", CTEST_FILE)
        self.write("visual_gate_tests.txt", ";".join(VISUAL))
        self.junit = self.dir / "visual-gate.junit.xml"

    def gate(self, tools, *extra):
        output = io.StringIO()
        with mock.patch.object(gate.subprocess, "run", tools), contextlib.redirect_stdout(output):
            code = gate.main(["--build-dir", str(self.dir), *extra])
        return code, output.getvalue()

    def test_builds_the_mapped_release_targets_by_default_then_passes(self):
        tools = FakeTools([VISUAL], junit=GREEN)
        code, output = self.gate(tools)
        self.assertEqual(code, 0, output)
        self.assertIn("visual gate (ctest): PASS - 3/3 passed", output)
        builds = tools.runs("cmake")
        self.assertEqual(len(builds), 1)
        build = builds[0]
        self.assertEqual(build[build.index("--config") + 1], "Release")
        self.assertEqual(build[build.index("--target") + 1:],
                         ["chunk_lighting_propagation_test", "relight_result_install_test",
                          "gpu_relight_snapshot_driver_test"])
        self.assertEqual(len(tools.runs("ctest", "-N")), 2)  # listed again after the build
        run = tools.runs("ctest", "--output-junit")[0]
        self.assertEqual(run[run.index("-L") + 1], "^visual$")
        self.assertEqual(run[run.index("-C") + 1], "Release")

    def test_skip_build_does_not_build(self):
        tools = FakeTools([VISUAL], junit=GREEN)
        code, output = self.gate(tools, "--skip-build")
        self.assertEqual(code, 0, output)
        self.assertEqual(tools.runs("cmake"), [])
        self.assertEqual(len(tools.runs("ctest", "-N")), 1)

    def test_stale_junit_is_deleted_before_ctest_runs(self):
        self.junit.write_text(GREEN, encoding="utf-8")
        code, output = self.gate(FakeTools([VISUAL], junit=None, ctest_rc=0), "--skip-build")
        self.assertEqual(code, 1)
        self.assertIn("FAIL - ctest produced no JUnit report", output)
        self.assertFalse(self.junit.exists())

    def test_nonzero_ctest_exit_fails_even_with_a_green_report(self):
        code, output = self.gate(FakeTools([VISUAL], junit=GREEN, ctest_rc=8), "--skip-build")
        self.assertEqual(code, 1)
        self.assertIn("FAIL - ctest exited with 8", output)

    def test_test_set_changing_during_the_build_fails(self):
        tools = FakeTools([VISUAL, VISUAL[:2]], junit=GREEN)
        code, output = self.gate(tools)
        self.assertEqual(code, 1)
        self.assertIn("changed during the build", output)
        self.assertIn("missing: gpu_relight_snapshot_gl33_driver_test", output)
        self.assertEqual(tools.runs("ctest", "--output-junit"), [])

    def test_expected_set_mismatch_fails_before_building(self):
        self.write("CMakeLists.txt", "set(CUBATARIUM_VISUAL_GATE_TESTS "
                   + " ".join(VISUAL + ["light_six-faces_test"]) + ")")
        self.write("visual_gate_tests.txt", ";".join(VISUAL + ["light_six-faces_test"]) + "\n")
        tools = FakeTools([VISUAL], junit=GREEN)
        code, output = self.gate(tools)
        self.assertEqual(code, 1)
        self.assertIn("missing: light_six-faces_test", output)
        self.assertEqual(tools.runs("cmake"), [])
        self.assertEqual(tools.runs("ctest", "--output-junit"), [])

    def test_unmappable_test_fails_before_building(self):
        names = VISUAL + ["engine_smoke_run_test"]
        self.write("CMakeLists.txt", "set(CUBATARIUM_VISUAL_GATE_TESTS " + " ".join(names) + ")")
        self.write("visual_gate_tests.txt", ";".join(names))
        tools = FakeTools([names], junit=GREEN)
        code, output = self.gate(tools)
        self.assertEqual(code, 1)
        self.assertIn("cannot map test 'engine_smoke_run_test'", output)
        self.assertEqual(tools.runs("cmake"), [])

    def test_build_failure_fails(self):
        tools = FakeTools([VISUAL], junit=GREEN, build_rc=1)
        code, output = self.gate(tools)
        self.assertEqual(code, 1)
        self.assertIn("building the visual test targets failed", output)
        self.assertEqual(tools.runs("ctest", "--output-junit"), [])

    def test_gpu_skip_passes_only_with_allow_gpu_skip(self):
        junit = junit_xml([("light_sync-noop_test", "run", ""),
                           ("light_calculation_certificate_test", "run", ""),
                           ("gpu_relight_snapshot_gl33_driver_test", "notrun", SKIP_77)])
        code, output = self.gate(FakeTools([VISUAL], junit=junit), "--skip-build")
        self.assertEqual(code, 1, output)
        self.assertIn("GPU tests skipped", output)
        code, output = self.gate(FakeTools([VISUAL], junit=junit), "--skip-build", "--allow-gpu-skip")
        self.assertEqual(code, 0, output)
        self.assertIn("PASS - 2/3 passed (1 GPU test(s) skipped, allowed", output)

    def test_missing_executable_fails_even_with_allow_gpu_skip(self):
        junit = junit_xml([("light_sync-noop_test", "run", ""),
                           ("light_calculation_certificate_test", "run", ""),
                           ("gpu_relight_snapshot_gl33_driver_test", "notrun",
                            '<skipped message="Unable to find executable"/>')])
        for ctest_rc in (8, 0):
            code, output = self.gate(FakeTools([VISUAL], junit=junit, ctest_rc=ctest_rc),
                                     "--skip-build", "--allow-gpu-skip")
            self.assertEqual(code, 1, output)
            self.assertIn("Unable to find executable", output)


class RealTreeTest(unittest.TestCase):
    """The checked-in CMakeLists.txt (and a configured build tree when present)."""

    def setUp(self):
        self.cmake = gate.test_definitions(gate.ROOT / "CMakeLists.txt")
        self.expected = gate.gate_tests_from_cmake(self.cmake)

    def test_fallback_maps_every_visual_test(self):
        self.assertGreater(len(self.expected), 0)
        for name in self.expected:
            target = gate.target_for_test(name, self.cmake)
            self.assertRegex(self.cmake, r"\b" + re.escape(target) + r"\b", name)

    def test_configured_tree_maps_every_visual_test_like_the_fallback(self):
        build_dir = gate.ROOT / "build" / "desktop-msvc"
        if not (build_dir / "CTestTestfile.cmake").is_file():
            self.skipTest("no configured build/desktop-msvc tree")
        commands = gate.ctest_commands(build_dir, "Release")
        # Names added to CMakeLists.txt since the last configure are not checked.
        checked = [name for name in self.expected if name in commands]
        self.assertGreater(len(checked), 0)
        for name in checked:
            self.assertEqual(gate.target_from_command(name, commands[name]),
                             gate.target_for_test(name, self.cmake),
                             f"{name}: CTestTestfile.cmake and CMakeLists.txt disagree "
                             "(stale configure?)")
        if "light_sync-noop_test" in commands:
            self.assertEqual(gate.target_from_command("light_sync-noop_test",
                                                      commands["light_sync-noop_test"]),
                             "chunk_lighting_propagation_test")


if __name__ == "__main__":
    unittest.main()
