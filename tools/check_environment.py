"""Verify the runtime flag inventory and reject new direct environment reads."""
from collections import Counter
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
HEADER = "src/Core/EnvironmentRegistry.h"
SUFFIXES = {".cpp", ".h", ".hpp", ".c", ".inl", ".cc", ".cxx", ".mm", ".ipp"}
ENTRY = re.compile(
    r'^\s*\{"((?:CUBA_|CUBATARIUM_)\w+)", Kind::(Trace|Behavior|QA|GuardOverride)\}, // reads=(\d+)$',
    re.MULTILINE,
)
# Comments, ordinary strings and raw strings must not create spurious calls.
TOKEN = re.compile(
    r'//[^\n]*|/\*.*?\*/|R"(?P<tag>[^\s()\\]{0,16})\(.*?\)(?P=tag)"'
    r'|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|\w+|[^\s]', re.DOTALL
)
NAME = re.compile(r'"((?:CUBA_|CUBATARIUM_)\w+)"')
READERS = {"getenv", "_wgetenv", "_dupenv_s", "_wdupenv_s", "getenv_s", "_wgetenv_s",
           "GetEnvironmentVariable", "GetEnvironmentVariableA", "GetEnvironmentVariableW",
           "secure_getenv", "SDL_getenv"}
# Existing wrappers and test-only lookups with a non-literal argument.
INDIRECT = {
    ('src/App/Platform/WindowFlightDiagnostics.cpp', 'getenv', 'name'): 2,
    ('src/Core/Environment.h', 'getenv', 'name'): 1,
    ('src/Core/FrameStageWatchdog.h', 'getenv', 'name'): 1,
    ('src/Core/Memory/WindowsFileObjectObservation.h', 'GetEnvironmentVariableW', 'name'): 1,
    ('src/Diagnostics/RenderProbes/GeometryPixelProbes.cpp', 'getenv', 'name'): 1,
    ('src/Render/Diagnostics/GeometryDrawWitnessProbes.cpp', 'getenv', 'name'): 2,
    ('src/Test/ComputeGpuStorageFixture.h', 'getenv', 'Key'): 1,
    ('src/Test/DeterministicReplayTest.cpp', 'getenv', '"EXTENDED"'): 1,
    ('src/Test/GpuLegacyFaceStorageFixture.h', 'getenv', 'Key'): 1,
    ('src/Test/GpuLegacyFaceStorageFixture.h', 'getenv', 'MaskEnvironment'): 2,
    ('src/Test/RuntimeNameStorageFixture.h', 'getenv', 'name'): 1,
    ('src/Test/WestTransparentStateDriverFixture.h', 'getenv', 'Names'): 1,
    ('src/World/Chunks/ChunkResidencyTrace.h', 'getenv', 'secondary'): 1,
    ('src/World/Core/RuntimeTuning.cpp', 'getenv', 'name'): 1,
}


def scan(source):
    tokens = [m[0] for m in TOKEN.finditer(source) if not m[0].startswith(("//", "/*"))]
    names = {m[1] for t in tokens if (m := NAME.fullmatch(t))}
    direct = Counter()
    indirect = Counter()
    for i, t in enumerate(tokens):
        if t not in READERS or tokens[i + 1:i + 2] != ["("]:
            continue
        argument = tokens[i + 2] if i + 2 < len(tokens) else ""
        name = NAME.fullmatch(argument)
        if t == "getenv" and name and tokens[i + 3:i + 4] == [")"]:
            direct[name[1]] += 1
        else:
            indirect[t, argument] += 1
    return names, direct, indirect


def check(registry, sources, allowed=INDIRECT):
    issues = []
    entries = ENTRY.findall(registry)
    budgets = {key: int(count) for key, _, count in entries}
    if not entries or len(entries) != len(budgets):
        issues.append("empty registry or duplicate key")
    if len(entries) != registry.count('{"CUBA'):
        issues.append("malformed environment registry entry")
    names = set()
    reads, indirect = Counter(), Counter()
    for path, source in sources:
        literals, local, other = scan(source)
        if path == "src/Test/RuntimeNameStorageFixture.h":
            literals.discard("CUBA_QA_W11_TRUE_")  # prefix for synthetic oversized keys
        names.update(literals)
        reads.update(local)
        indirect.update({(path, *key): n for key, n in other.items()})
    for key in sorted(names - budgets.keys()):
        issues.append(f"{key}: register the new environment variable")
    for key in sorted(budgets.keys() - names):
        issues.append(f"{key}: unused registry entry")
    for key, limit in budgets.items():
        if reads[key] != limit:
            issues.append(f"{key}: {reads[key]} direct getenv calls, expected {limit}")
    for key in sorted(indirect.keys() | allowed.keys()):
        if indirect[key] != allowed.get(key, 0):
            issues.append(f"{key}: {indirect[key]} indirect reads, expected {allowed.get(key, 0)}")
    return issues


def main():
    sources = ((p.relative_to(ROOT).as_posix(), p.read_text(encoding="utf-8-sig"))
               for p in (ROOT / "src").rglob("*")
               if p.suffix in SUFFIXES and p != ROOT / HEADER)
    registry = (ROOT / HEADER).read_text(encoding="utf-8")
    issues = check(registry, sources)
    for issue in issues:
        print(issue, file=sys.stderr)
    print(f"environment registry: {len(ENTRY.findall(registry))} keys, {len(issues)} issues")
    return int(bool(issues))


if __name__ == "__main__":
    sys.exit(main())
