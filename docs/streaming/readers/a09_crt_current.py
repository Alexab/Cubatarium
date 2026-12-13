"""Recompile the W55/W56 size probes only for the pinned desktop toolchain."""
import hashlib
import json
from pathlib import Path
import re
import subprocess

from a09_a10_checkpoint import D, pinned, read, require


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def current(value):
    return value.replace("14.51.36231", "14.52.37025")


def measure(name, source, folder):
    layout = source["compiled_layout"]
    command = [current(s) for s in layout["command"]]
    original = Path(next(s for s in command if s.endswith(".cpp")))
    require(digest(original) == layout["exact_source_sha256"][str(original)], "probe identity")
    text = original.read_text()
    headers = []
    hashes = {}
    for raw, expected in layout["exact_source_sha256"].items():
        path = Path(current(raw))
        if path.parent == original.parent:
            continue
        hashes[str(path)] = digest(path)
        if path.suffix == ".h":
            headers.append(path.read_text(encoding="utf-8-sig"))
        else:
            require(hashes[str(path)] == expected, str(path))
    declarations = re.findall(r"typedef struct .*?\n}[^;]+;", text, re.S)
    require(len(declarations) == (6 if name == "threads" else 4) and
            all(any(item in h for h in headers) for item in declarations), "current typedefs")
    cpp = folder / original.name
    require(text.count("195136260") == 1, "compiler pin")
    cpp.write_text(text.replace("195136260", "195237029"))
    command = [s.replace(str(original.with_suffix("")), str(cpp.with_suffix(""))) for s in command]
    require("/MT" in command and "/O2" in command and "/DNDEBUG" in command, "Release")
    with (folder / (name + ".log")).open("wb") as log:
        subprocess.run(command, cwd=folder, stdout=log, stderr=subprocess.STDOUT, timeout=40, check=True)
    values = list(map(int, subprocess.check_output([str(cpp.with_suffix(".exe"))], timeout=10).split()))
    expected = dict(layout["layout"])
    if name == "threads":
        expected["msvc_full_version"] = 195237029
    require(values == list(expected.values()), (name, values, expected))
    return dict(layout=expected, declarations=len(declarations), sha256=hashes, command=command,
                compiler=digest(Path(command[0])), probe=digest(cpp), executable=digest(cpp.with_suffix(".exe")))


if __name__ == "__main__":
    contract = read(D / "S4_02_A09_CRT_CURRENT_2026_12_13.json")
    folder = Path(contract["artifacts"]).resolve()
    threads, locale, tls = map(pinned, contract["inputs"])
    libs = {}
    for key, info in threads["linked_runtime_libraries"].items():
        path = Path(current(info["path"]))
        libs[key] = dict(path=str(path), sha256=digest(path))
    require(libs["LIBUCRT.LIB"]["sha256"] == locale["linked_ucrt"]["sha256"], "UCRT identity")
    result = dict(threads=measure("threads", threads, folder), locale=measure("locale", locale, folder),
                  libraries=libs, loader_profile="NOT_QUALIFIED",
                  remaining=[s["remaining_measurements"] for s in (threads, locale, tls)])
    (folder / "layout.json").write_text(json.dumps(result, indent=2) + "\n")
    print(result["threads"]["layout"], result["locale"]["layout"])
