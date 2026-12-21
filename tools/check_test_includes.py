#!/usr/bin/env python3
"""Check direct references to src/Test in native application sources."""

import posixpath
import re
from pathlib import Path

from audit.cpp_lex import mask_cpp


ROOT = Path(__file__).resolve().parents[1] / "src"
DIRECTIVE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^">\n]+)[">]', re.M)
NATIVE_SUFFIXES = {".cpp", ".cc", ".cxx", ".c", ".hpp", ".hh", ".h", ".inl", ".ipp"}

# Both sources belong to CubatariumQa on Windows. Offline readers use their old paths.
QA_SOURCES = {
    "App/Platform/AsyncIoStorageFixture.cpp",
    "App/Platform/StreamingSchedulerReinitProbe.cpp",
}

# Retire these precise pairs as the remaining hooks move into QA.
LEGACY = {
    ("App/Application.cpp", f"Test/Native/{name}.h")
    for name in (
        "ItemLabArtQa", "ItemLabDiagnosticsQa", "ItemLabSceneQa", "ItemPerformanceQa",
        "ItemPresentationQa", "ItemFieldConsumerQa", "ItemWorldVisualQa",
        "ItemsInventoryQa", "OwnershipQa", "PlayerWindowCapture", "PreviewGpuQa",
    )
} | {
    ("App/Platform/WindowManager.cpp", f"Test/Native/{name}.h")
    for name in ("ModernPendingMaterialCapture", "SelectedLightRecovery", "WestWetProgressReceipt")
} | {
    (f"App/Platform/{name}.h", "Test/Native/CreatureQaResourceCacheProbe.h")
    for name in (
        "CreatureQaCapture", "CreatureQaEnvelopeCapture", "CreatureQaSaveProbe",
        "CreatureQaTextureMappingProbe",
    )
} | {
    ("App/Platform/CreatureQaCapture.h", "Test/Native/CreatureQaPosedCullingProbe.h"),
    ("App/Platform/CreatureQaCapture.h", "Test/Native/CreatureQaResourceReloadProbe.h"),
}


def resolve_header(source, include):
    """Check both the including file's directory and the compiler's src root."""
    for base in (posixpath.dirname(source), ""):
        path = posixpath.normpath(posixpath.join("src", base, include.replace("\\", "/")))
        if path.casefold().startswith("src/test/"):
            return path[4:]
    return None


def dependencies(root):
    for file in sorted(root.rglob("*")):
        if file.suffix.lower() not in NATIVE_SUFFIXES or not file.is_file():
            continue
        source = file.relative_to(root).as_posix()
        if source.startswith("Test/") or source in QA_SOURCES:
            continue
        if source.startswith("App/QA/") and file.suffix == ".cpp":
            continue
        text = file.read_text(encoding="utf-8-sig", errors="replace")
        if "test" not in text.casefold():
            continue
        # The second mask preserves include names. Check the first mask too
        # so a directive inside a multiline raw string cannot match.
        code = mask_cpp(text)
        for match in DIRECTIVE.finditer(mask_cpp(text, strings=False)):
            if "#" not in code[match.start():match.start(1)]:
                continue
            target = resolve_header(source, match[1])
            if target:
                yield source, target, text.count("\n", 0, match.start()) + 1


def check(root, allowed=LEGACY):
    seen = set()
    errors = []
    for source, target, line in dependencies(root):
        pair = (source, target)
        seen.add(pair)
        if pair not in allowed:
            errors.append(f"{source}:{line} includes {target} outside a QA implementation")
    for source, target in sorted(allowed - seen):
        errors.append(f"Remove obsolete exception for {source} -> {target}")
    return errors


if __name__ == "__main__":
    issues = check(ROOT)
    for issue in issues:
        print(issue)
    print(f"Test includes outside QA: {len(LEGACY)} legacy dependencies, {len(issues)} issues")
    raise SystemExit(int(bool(issues)))
