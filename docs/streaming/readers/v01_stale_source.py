"""Run a temporary CPU emitter control on the isolated smoke world only."""
import os
import subprocess
from v01_removal import inspect, read, D, Path, json, digest

spec = read(D/"S6_V01_LAUNCH_R27_2026_12_16.json")
base = read(Path(spec["prior"]["path"]))
out = Path(spec["output"])
source = Path(spec["source"]["path"])
exe = Path(spec["original_exe"]["path"])
flag = "CUBA_V01_TEST_STALE_22_49_51"


def variant(original):
    newline = b"\r\n" if b"\r\n" in original else b"\n"
    key = b"    bool gpu_complete = false;"
    assert original.count(key) == 1
    extra = """    if (Spec.include_block_light && InputProfile.ContainsY(-49) &&
        std::getenv("CUBA_V01_TEST_STALE_22_49_51"))
    {
      const glm::ivec3 cell(22, -49, 51);
      const auto coord = UChunkManager::WorldToChunk(cell);
      const auto *data = GeometryData(coord);
      if (Light.find(coord) != Light.end() && data &&
          (*data)[UChunk::LocalIndex(UChunkManager::WorldToLocal(cell))] == BLOCK_AIR)
        WriteBlockLight(cell, 15);
    }
"""
    return b"#include <cstdlib>" + newline + original.replace(
        key, extra.encode().replace(b"\n", newline) + key)


def launch(name):
    env = os.environ.copy()
    if name == "one-fault":
        env[flag] = "1"
    with (out/(name+".log")).open("xb") as log:
        proc = subprocess.run(spec["runs"][name], stdout=log, stderr=subprocess.STDOUT, env=env)
    print(name, "smoke", proc.returncode, flush=True)


def build(name):
    with (out/(name+"-build.log")).open("xb") as log:
        subprocess.run(spec["build"], stdout=log, stderr=subprocess.STDOUT,
                       timeout=spec["build_timeout"], check=True)
    (out/(name+"-identity.json")).write_text(json.dumps(
        dict(source=digest(source), exe=digest(exe))))
    print(name, "built", flush=True)


def exercise():
    assert digest(source) == spec["source"]["sha256"] and flag not in os.environ
    assert digest(exe) == spec["original_exe"]["sha256"]
    original = source.read_bytes()
    changed = variant(original)
    assert not any((out/name).exists() for name in spec["runs"])
    with (out/"original.cpp").open("xb") as backup:
        backup.write(original)
    try:
        source.write_bytes(changed)
        build("one-fault")
        launch("one-fault")
    finally:
        if source.read_bytes() != changed:
            raise RuntimeError("Unexpected concurrent source change, original retained in artifacts")
        source.write_bytes(original)
        assert digest(source) == spec["source"]["sha256"]
        build("exact-restored")
    launch("exact-restored")


if __name__ == "__main__":
    import sys
    if not __debug__:
        raise RuntimeError("Assertions required")
    if sys.argv[1:] == ["--exercise"]:
        exercise()
    else:
        for name, cmd in spec["runs"].items():
            result = inspect(dict(base, artifacts=cmd[6]))
            (out/(name+".json")).write_text(json.dumps(result, indent=2))
