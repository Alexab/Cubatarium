#!/usr/bin/env python3
"""Run the CTest part of the visual-stability gate (G1) and refuse silent holes.

GPU driver tests exit 77 when no OpenGL context is available and CTest then
reports them as skipped, which looks green. On a gate machine that is a hole in
the safety net, so the gate passes only when every expected test ran and passed:

* the tests labelled ``visual`` must be exactly the expected list, read from
  ``<build>/visual_gate_tests.txt`` (written by CMake at configure time) or,
  without it, from the CUBATARIUM_VISUAL_GATE_TESTS block in CMakeLists.txt, so
  a renamed test or a label replaced by a later set_tests_properties() fails;
* the executables behind the tests are built first unless ``--skip-build``;
  the targets come from the Release branch of ``<build>/CTestTestfile.cmake``;
* a skipped test is accepted only with ``--allow-gpu-skip`` (CI without a GPU)
  and only when it carries the ``gpu`` label and CTest skipped it through
  SKIP_RETURN_CODE 77; not-run, disabled and missing executables always fail;
* a non-zero ctest exit code always fails.

Usage (Release only, see AGENTS.md):
  python -B tools/run_visual_gate.py                    # build the visual targets, then run
  python -B tools/run_visual_gate.py --skip-build       # run already built tests
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[1]
LABEL = "visual"
# ctest -L takes a regular expression matched against each label; a bare
# "visual" would also select labels such as "nonvisual".
LABEL_REGEX = "^" + LABEL + "$"
GPU_LABEL = "gpu"
EXPECTED_LIST = "visual_gate_tests.txt"
GPU_SKIP_MESSAGE = re.compile(r"\bSKIP_RETURN_CODE\s*=\s*77\b")
OUTCOMES = ("passed", "failed", "gpu_skipped", "not_run")


class GateError(RuntimeError):
    """A condition that fails the gate before (or instead of) a test verdict."""


def _run(command: list[str], **kwargs) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(command, **kwargs)
    except OSError as error:
        raise GateError(f"cannot run {command[0]}: {error}") from error


# --- the expected set ---------------------------------------------------------

def list_visual_tests(build_dir: Path, config: str) -> list[dict]:
    """Tests labelled exactly ``visual``, as ``ctest --show-only=json-v1`` lists them."""
    proc = _run(["ctest", "--test-dir", str(build_dir), "-C", config, "-N",
                 "-L", LABEL_REGEX, "--show-only=json-v1"],
                capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0:
        raise GateError(f"listing the '{LABEL}' tests failed (ctest exit {proc.returncode}): "
                        + (proc.stderr or proc.stdout or "").strip())
    try:
        return json.loads(proc.stdout).get("tests", [])
    except (json.JSONDecodeError, AttributeError) as error:
        raise GateError(f"ctest --show-only=json-v1 printed no test list: {error}") from error


def test_labels(test: dict) -> set[str]:
    """LABELS property of a json-v1 test entry."""
    for prop in test.get("properties") or []:
        if prop.get("name") == "LABELS":
            value = prop.get("value") or []
            return {value} if isinstance(value, str) else set(value)
    return set()


def split_names(text: str) -> list[str]:
    """Names of a CMake list (';'-separated) or whitespace-separated text, deduplicated."""
    names = (name.strip().strip('"') for name in re.split(r"[;\s]+", text))
    return list(dict.fromkeys(name for name in names if name))


def _without_comments(cmake_text: str) -> str:
    return re.sub(r"#[^\n]*", "", cmake_text)


def test_definitions(cmake_path: Path) -> str:
    """Expand the project's explicit test includes for pre-configure target lookup."""
    text = cmake_path.read_text(encoding="utf-8")
    modules = re.compile(r"(?m)^[ \t]*include\((cmake/Tests/[A-Za-z0-9_]+\.cmake)\)[ \t]*$")
    return modules.sub(lambda m: (cmake_path.parent / m[1]).read_text(encoding="utf-8"), text)


def gate_tests_from_cmake(cmake_text: str) -> list[str]:
    """Names in the set(CUBATARIUM_VISUAL_GATE_TESTS ...) block of CMakeLists.txt."""
    match = re.search(r"\bset\s*\(\s*CUBATARIUM_VISUAL_GATE_TESTS\b([^)]*)\)", cmake_text)
    if not match:
        raise GateError("CMakeLists.txt has no set(CUBATARIUM_VISUAL_GATE_TESTS ...) block")
    names = split_names(_without_comments(match.group(1)))
    unresolved = [name for name in names if "$" in name]
    if unresolved:
        raise GateError("CUBATARIUM_VISUAL_GATE_TESTS uses variables this runner cannot resolve "
                        f"(re-run CMake configure to write {EXPECTED_LIST}): " + ", ".join(unresolved))
    return names


def expected_tests(build_dir: Path, cmake_path: Path) -> tuple[list[str], str]:
    """Expected gate tests and where they came from.

    Compare the configured list with the current source, including for
    --skip-build, so stale build trees cannot silently omit new tests.
    """
    listing = build_dir / EXPECTED_LIST
    if listing.is_file():
        names, source = split_names(listing.read_text(encoding="utf-8")), str(listing)
    else:
        if not cmake_path.is_file():
            raise GateError(f"neither {listing} nor {cmake_path} exists")
        names = gate_tests_from_cmake(cmake_path.read_text(encoding="utf-8"))
        source = f"CUBATARIUM_VISUAL_GATE_TESTS in {cmake_path}"
    if not names:
        raise GateError(f"{source} names no visual gate tests")
    if listing.is_file() and cmake_path.is_file():
        declared = gate_tests_from_cmake(cmake_path.read_text(encoding="utf-8"))
        changes = set_differences(declared, names)
        if changes:
            raise GateError(f"{listing} differs from {cmake_path}; re-run CMake configure: "
                            + "; ".join(changes))
    return names, source


def set_differences(expected: list[str], actual: list[str]) -> list[str]:
    """Human-readable differences between two name lists (empty when equal as sets)."""
    missing = [name for name in expected if name not in actual]
    extra = [name for name in actual if name not in expected]
    problems = []
    if missing:
        problems.append("missing: " + ", ".join(missing))
    if extra:
        problems.append("extra: " + ", ".join(extra))
    return problems


def check_expected(tests: list[dict], build_dir: Path, cmake_path: Path) -> None:
    """Fail unless the tests labelled ``visual`` are exactly the expected list."""
    if not tests:
        raise GateError(f"no tests carry the '{LABEL}' label; configure the build tree first")
    expected, source = expected_tests(build_dir, cmake_path)
    problems = set_differences(expected, [test["name"] for test in tests])
    if problems:
        raise GateError(f"the tests labelled '{LABEL}' differ from {source} (test renamed or not "
                        "registered, or LABELS replaced by a later set_tests_properties()): "
                        + "; ".join(problems))


# --- test -> build target -----------------------------------------------------

_CMAKE_TOKEN = re.compile(r"""
    (?P<comment>\#\[(?P<ceq>=*)\[.*?\](?P=ceq)\]|\#[^\n]*)
  | \[(?P<beq>=*)\[\n?(?P<bracket>.*?)\](?P=beq)\]
  | "(?P<quoted>(?:\\.|[^"\\])*)"
  | (?P<open>\()
  | (?P<close>\))
  | (?P<unquoted>(?:\\.|[^\s()#"\\])+)
  | (?P<space>\s+)
""", re.X | re.S)
_CMAKE_ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0"}


def _unescape(value: str) -> str:
    return re.sub(r"\\(.)", lambda m: _CMAKE_ESCAPES.get(m.group(1), m.group(1)), value,
                  flags=re.S)


def cmake_commands(text: str) -> list[tuple[str, list[str]]]:
    """(lower-case name, arguments) of every command invocation in CMake code.

    Enough of the CMake grammar for generated CTestTestfile.cmake files: quoted,
    bracket and unquoted arguments and comments. Variables are not expanded.
    """
    commands: list[tuple[str, list[str]]] = []
    name: str | None = None
    args: list[str] | None = None
    depth = 0
    for match in _CMAKE_TOKEN.finditer(text):
        if match.group("comment") is not None or match.group("space") is not None:
            continue
        if args is None:
            unquoted = match.group("unquoted")
            if match.group("open") is not None and name:
                args, depth = [], 0
            elif unquoted is not None and re.fullmatch(r"[A-Za-z_]\w*", unquoted):
                name = unquoted.lower()
            else:
                name = None
            continue
        if match.group("open") is not None:
            depth += 1
            args.append("(")
        elif match.group("close") is not None:
            if depth == 0:
                commands.append((name or "", args))
                name, args = None, None
            else:
                depth -= 1
                args.append(")")
        elif match.group("quoted") is not None:
            args.append(_unescape(match.group("quoted")))
        elif match.group("bracket") is not None:
            args.append(match.group("bracket"))
        else:
            args.append(_unescape(match.group("unquoted")))
    return commands


def _configuration_matches(condition: list[str], config: str) -> bool:
    """Evaluate the ``"${CTEST_CONFIGURATION_TYPE}" MATCHES "<regex>"`` conditions
    of a generated CTestTestfile.cmake; any other condition counts as false."""
    if (len(condition) == 3 and condition[1] == "MATCHES"
            and condition[0] in ("${CTEST_CONFIGURATION_TYPE}", "CTEST_CONFIGURATION_TYPE")):
        try:
            return re.search(condition[2], config) is not None
        except re.error:
            return False
    return False


def ctest_commands(build_dir: Path, config: str) -> dict[str, list[str]]:
    """Command line of every test in ``config``, read from the generated CTestTestfile.cmake.

    Multi-config generators (Visual Studio) emit every add_test() inside
    ``if("${CTEST_CONFIGURATION_TYPE}" MATCHES "^([Rr][Ee]...)$")`` branches at
    configure time, so the Release executable of each test is known before
    anything is built. A test with no branch for ``config`` maps to
    ``["NOT_AVAILABLE"]``. subdirs() are followed.
    """
    tests: dict[str, list[str]] = {}
    pending = [build_dir / "CTestTestfile.cmake"]
    seen: set[str] = set()
    while pending:
        path = pending.pop(0)
        key = str(path.resolve()).lower()
        if key in seen or not path.is_file():
            continue
        seen.add(key)
        branches: list[list[bool]] = []  # [parent active, a branch was taken, active now]
        for name, args in cmake_commands(path.read_text(encoding="utf-8", errors="replace")):
            active = branches[-1][2] if branches else True
            if name == "if":
                taken = active and _configuration_matches(args, config)
                branches.append([active, taken, taken])
            elif name == "elseif" and branches:
                frame = branches[-1]
                frame[2] = frame[0] and not frame[1] and _configuration_matches(args, config)
                frame[1] = frame[1] or frame[2]
            elif name == "else" and branches:
                frame = branches[-1]
                frame[2], frame[1] = frame[0] and not frame[1], True
            elif name == "endif" and branches:
                branches.pop()
            elif not active:
                continue
            elif name == "add_test" and args:
                tests.setdefault(args[0], args[1:])
            elif name == "subdirs":
                pending.extend(path.parent / sub / "CTestTestfile.cmake" for sub in args)
    return tests


def target_from_command(test_name: str, command: list[str], config: str = "Release") -> str:
    """Build target behind a test whose command is ``<dir>/<config>/<target>.exe ...``."""
    if not command or command[0] == "NOT_AVAILABLE":
        raise GateError(f"test '{test_name}' is not available in the {config} configuration "
                        "(CTestTestfile.cmake has no command for it)")
    executable = PurePosixPath(command[0].replace("\\", "/"))
    file_name = executable.name
    target = file_name[:-4] if file_name.lower().endswith(".exe") else file_name
    if executable.parent.name.lower() != config.lower() or not target:
        raise GateError(f"cannot map test '{test_name}' to a build target: its {config} command "
                        f"'{command[0]}' is not '<dir>/{config}/<target>.exe'")
    return target


_CMAKE_WORD = r"(?:[A-Za-z0-9_.+-]|\$\{\w+\})+"
_ADD_TEST_NAMED = re.compile(
    r"\badd_test\s*\(\s*NAME\s+(?P<name>" + _CMAKE_WORD + r")\s+COMMAND\s+"
    r"(?:\$<TARGET_FILE:(?P<file>" + _CMAKE_WORD + r")>|(?P<plain>" + _CMAKE_WORD + r")(?=[\s)]))")


def _loop_values(cmake_text: str) -> dict[str, set[str]]:
    """Literal values of every foreach() loop variable (``IN LISTS`` through literal set())."""
    lists: dict[str, list[str]] = {}
    for match in re.finditer(r"\bset\s*\(\s*(\w+)\b([^)]*)\)", cmake_text):
        lists.setdefault(match.group(1), split_names(_without_comments(match.group(2))))
    values: dict[str, set[str]] = {}
    for match in re.finditer(r"\bforeach\s*\(\s*(\w+)\s+([^)]*)\)", cmake_text):
        items = split_names(_without_comments(match.group(2)))
        if items[:1] == ["RANGE"] or items[:2] == ["IN", "ZIP_LISTS"]:
            continue
        if items[:1] == ["IN"]:
            resolved, mode = [], None
            for item in items[1:]:
                if item in ("LISTS", "ITEMS"):
                    mode = item
                elif mode == "LISTS":
                    resolved.extend(lists.get(item, []))
                elif mode == "ITEMS":
                    resolved.append(item)
            items = resolved
        values.setdefault(match.group(1), set()).update(item for item in items if "$" not in item)
    return values


def _bind_loop_name(pattern: str, test_name: str, loops: dict[str, set[str]]) -> dict | None:
    """Loop-variable values that turn ``pattern`` (e.g. light_${mode}_test) into ``test_name``."""
    parts = re.split(r"\$\{(\w+)\}", pattern)
    groups: dict[str, str] = {}
    regex = ""
    for index, part in enumerate(parts):
        if index % 2 == 0:
            regex += re.escape(part)
        elif part in groups:
            regex += f"(?P={groups[part]})"
        elif loops.get(part):
            groups[part] = f"v{len(groups)}"
            choices = "|".join(re.escape(value) for value in sorted(loops[part], key=len, reverse=True))
            regex += f"(?P<{groups[part]}>{choices})"
        else:
            return None
    match = re.fullmatch(regex, test_name)
    return {var: match.group(group) for var, group in groups.items()} if match else None


def _declared_executable(name: str, cmake_text: str) -> bool:
    return re.search(r"\b(?:cubatarium_add_test\s*\(\s*NAME\s+|add_executable\s*\(\s*)"
                     + re.escape(name) + r"(?=[\s)])", cmake_text) is not None


def target_for_test(test_name: str, cmake_text: str) -> str:
    """Fallback mapping from CMakeLists.txt, for tests CTestTestfile.cmake does not list.

    Reads ``add_test(NAME <test> COMMAND $<TARGET_FILE:<target>>|<target> ...)``,
    including names built in foreach() loops such as ``light_${mode}_test``.
    Without one, a test named like a declared executable (cubatarium_add_test or
    add_executable; CMakeLists.txt auto-registers every ``*_test`` target under
    its own name) runs that target. Raises GateError when the test maps to no
    target or to several.
    """
    literal: list[str] = []
    looped: list[str] = []
    loops: dict[str, set[str]] | None = None
    for match in _ADD_TEST_NAMED.finditer(cmake_text):
        pattern = match.group("name")
        target = match.group("file") or match.group("plain")
        if "${" not in pattern:
            if pattern == test_name and "${" not in target:
                literal.append(target)
            continue
        if loops is None:
            loops = _loop_values(cmake_text)
        bound = _bind_loop_name(pattern, test_name, loops)
        if bound is not None:
            resolved = re.sub(r"\$\{(\w+)\}", lambda m: bound.get(m.group(1), m.group(0)), target)
            if "${" not in resolved:
                looped.append(resolved)
    candidates = list(dict.fromkeys(literal or looped))
    if not candidates and _declared_executable(test_name, cmake_text):
        candidates = [test_name]
    if not candidates:
        raise GateError(f"cannot map test '{test_name}' to a build target: CTestTestfile.cmake "
                        "does not list it and CMakeLists.txt has neither add_test(NAME "
                        f"{test_name} COMMAND <target> ...) nor an executable of that name")
    if len(candidates) > 1:
        raise GateError(f"test '{test_name}' maps to several targets in CMakeLists.txt: "
                        + ", ".join(candidates))
    return candidates[0]


def target_names(tests: list[dict], commands: dict[str, list[str]], cmake_text: str,
                 config: str = "Release") -> list[str]:
    """Distinct build targets behind the tests (several tests may share one executable).

    ``commands`` (from ctest_commands) is authoritative; CMakeLists.txt is read
    only for tests it does not list.
    """
    names: list[str] = []
    for test in tests:
        name = test["name"]
        if name in commands:
            target = target_from_command(name, commands[name], config)
        else:
            target = target_for_test(name, cmake_text)
        if target not in names:
            names.append(target)
    return names


# --- verdict ------------------------------------------------------------------

def summarize_junit(path: Path, labels: dict[str, set[str]] | None = None) -> dict:
    """Sort CTest JUnit test cases into passed, failed, gpu_skipped and not_run.

    gpu_skipped holds only tests that carry the ``gpu`` label and were skipped
    through SKIP_RETURN_CODE 77 (no GL context); any other skip, a disabled test
    or a missing executable is not_run. ``reasons`` explains not_run entries.
    """
    try:
        suite = ET.parse(path).getroot()
    except ET.ParseError as error:
        raise GateError(f"unreadable JUnit report {path}: {error}") from error
    labels = labels or {}
    result: dict = {outcome: [] for outcome in OUTCOMES}
    result["reasons"] = {}
    for case in suite.iter("testcase"):
        name = case.get("name", "?")
        status = case.get("status")
        skipped = case.find("skipped")
        message = (skipped.get("message") or "") if skipped is not None else ""
        if case.find("failure") is not None or case.find("error") is not None or status == "fail":
            result["failed"].append(name)
        elif status == "run" and skipped is None:
            result["passed"].append(name)
        elif (status == "notrun" and GPU_SKIP_MESSAGE.search(message)
              and GPU_LABEL in labels.get(name, ())):
            result["gpu_skipped"].append(name)
        else:
            reason = message or f"status {status or 'missing'}"
            if GPU_SKIP_MESSAGE.search(message):
                reason += f", not labelled '{GPU_LABEL}'"
            result["not_run"].append(name)
            result["reasons"][name] = reason
    return result


def reconcile_report(summary: dict, listed: list[str]) -> None:
    """Every listed test must appear in the report, and nothing else."""
    reported = [name for outcome in OUTCOMES for name in summary[outcome]]
    for name in listed:
        if name not in reported:
            summary["not_run"].append(name)
            summary["reasons"][name] = "absent from the JUnit report"
    for name in reported:
        if name not in listed:
            for outcome in OUTCOMES:
                if name in summary[outcome]:
                    summary[outcome].remove(name)
            summary["not_run"].append(name)
            summary["reasons"][name] = f"reported but not in the '{LABEL}' test list"


def verdict(summary: dict, allow_gpu_skip: bool) -> tuple[str, str]:
    reasons = summary.get("reasons", {})

    def described(names: list[str]) -> str:
        return ", ".join(f"{name} ({reasons[name]})" if name in reasons else name for name in names)

    total = sum(len(summary[outcome]) for outcome in OUTCOMES)
    if total == 0:
        return "FAIL", f"no tests carry the '{LABEL}' label (re-run CMake configure)"
    problems = []
    if summary["failed"]:
        problems.append("failed: " + described(summary["failed"]))
    if summary["not_run"]:
        problems.append("did not run (never accepted, not even with --allow-gpu-skip): "
                        + described(summary["not_run"]))
    if summary["gpu_skipped"] and not allow_gpu_skip:
        problems.append("GPU tests skipped without a GL context (exit 77; not allowed on a gate "
                        "machine): " + ", ".join(summary["gpu_skipped"]))
    if problems:
        return "FAIL", "; ".join(problems)
    skipped = summary["gpu_skipped"]
    note = f" ({len(skipped)} GPU test(s) skipped, allowed: {', '.join(skipped)})" if skipped else ""
    return "PASS", f"{len(summary['passed'])}/{total} passed{note}"


# --- driver -------------------------------------------------------------------

def run_gate(args: argparse.Namespace) -> tuple[str, str]:
    build_dir = args.build_dir.resolve()
    cmake_path = ROOT / "CMakeLists.txt"
    tests = list_visual_tests(build_dir, args.config)
    check_expected(tests, build_dir, cmake_path)
    if not args.skip_build:
        cmake_text = test_definitions(cmake_path) if cmake_path.is_file() else ""
        targets = target_names(tests, ctest_commands(build_dir, args.config), cmake_text, args.config)
        print(f"building {len(targets)} {args.config} target(s): {' '.join(targets)}", flush=True)
        built = _run(["cmake", "--build", str(build_dir), "--config", args.config,
                      "--parallel", str(args.parallel), "--target", *targets])
        if built.returncode != 0:
            raise GateError(f"building the visual test targets failed (exit {built.returncode})")
        rebuilt = list_visual_tests(build_dir, args.config)
        changed = set_differences([test["name"] for test in tests], [test["name"] for test in rebuilt])
        if changed:
            raise GateError(f"the '{LABEL}' tests changed during the build (CMake re-ran configure); "
                            "re-run the gate: " + "; ".join(changed))
        check_expected(rebuilt, build_dir, cmake_path)
        unbuilt = [target for target in target_names(rebuilt, ctest_commands(build_dir, args.config),
                                                     cmake_text, args.config)
                   if target not in targets]
        if unbuilt:
            raise GateError("the test commands changed during the build (CMake re-ran configure); "
                            "re-run the gate. Not built: " + ", ".join(unbuilt))
        tests = rebuilt
    labels = {test["name"]: test_labels(test) for test in tests}
    junit = (args.junit or build_dir / "visual-gate.junit.xml").resolve()
    try:
        junit.unlink(missing_ok=True)
    except OSError as error:
        raise GateError(f"cannot remove the stale JUnit report {junit}: {error}") from error
    env = os.environ.copy()
    if not args.allow_gpu_skip:
        env["CUBATARIUM_REQUIRE_GPU"] = "1"
    run = _run(["ctest", "--test-dir", str(build_dir), "-C", args.config, "-L", LABEL_REGEX,
                "--timeout", str(args.timeout), "--no-tests=error", "--output-on-failure",
                "--output-junit", str(junit)], env=env)
    if not junit.is_file():
        raise GateError(f"ctest produced no JUnit report (exit {run.returncode})")
    summary = summarize_junit(junit, labels)
    reconcile_report(summary, list(labels))
    status, detail = verdict(summary, args.allow_gpu_skip)
    if run.returncode != 0:
        return "FAIL", f"ctest exited with {run.returncode}; {detail}"
    return status, detail


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build" / "desktop-msvc")
    parser.add_argument("--config", default="Release", choices=["Release"],
                        help="AGENTS.md: Release only")
    build = parser.add_mutually_exclusive_group()
    build.add_argument("--skip-build", action="store_true",
                       help="run the already built tests without building the visual targets")
    build.add_argument("--build", action="store_true",
                       help="build the visual test targets first (the default; kept for old command lines)")
    parser.add_argument("--parallel", type=int, default=8)
    parser.add_argument("--timeout", type=int, default=900,
                        help="timeout in seconds for tests without a TIMEOUT property")
    parser.add_argument("--junit", type=Path, default=None,
                        help="JUnit report path (default: <build-dir>/visual-gate.junit.xml)")
    parser.add_argument("--allow-gpu-skip", action="store_true",
                        help="accept 'gpu' tests skipped with exit 77 (CI runners without OpenGL only)")
    args = parser.parse_args(argv)

    try:
        status, detail = run_gate(args)
    except GateError as error:
        status, detail = "FAIL", str(error)
    print(f"visual gate (ctest): {status} - {detail}")
    return 0 if status == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
