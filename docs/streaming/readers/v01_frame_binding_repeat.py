"""Run a temporary prior-frame binding control on the isolated smoke world only."""
import os
import subprocess
from v01_removal import inspect, read, D, Path, json, digest

spec = read(D/"S6_V01_LAUNCH_R29B_2026_12_16.json")
base = read(Path(spec["prior"]["path"]))
out = Path(spec["output"])
source = Path(spec["source"]["path"])
exe = Path(spec["original_exe"]["path"])
flag = "CUBA_V01_TEST_PRIOR_BINDING"


def variant(original):
    newline = b"\r\n" if b"\r\n" in original else b"\n"
    key = b"            if (const auto &bound = opaque_vertex_light.bound_light)"
    assert original.count(key) == 1
    extra = """            auto bound = opaque_vertex_light.bound_light;
            if (bound && record.renderer_pixel_x == 864 && record.renderer_pixel_y == 405 &&
                bound->frame_epoch == frame_epoch && bound->valid && bound->cpu_matches &&
                std::getenv("CUBA_V01_TEST_PRIOR_BINDING"))
            {
              static std::shared_ptr<const BoundSectionLightCapture> prior;
              static bool used = false;
              static unsigned prior_value = 0;
              const auto sample = bound->SampleSurface(opaque_vertex_light.surface,
                                                       opaque_vertex_light.face_index);
              if (!used && sample && *sample && *sample == prior_value && prior && prior->frame_epoch < frame_epoch &&
                  prior->world_epoch == bound->world_epoch && prior->program == bound->program &&
                  prior->atlas_texture == bound->atlas_texture && prior->table_texture == bound->table_texture &&
                  prior->handle == bound->handle && prior->field_incarnation == bound->field_incarnation &&
                  prior->field_revision == bound->field_revision && !prior->draw_table && !bound->draw_table &&
                  prior->geometry_incarnation == bound->geometry_incarnation &&
                  prior->geometry_content == bound->geometry_content &&
                  prior->geometry_command == bound->geometry_command &&
                  prior->SampleSurface(opaque_vertex_light.surface, opaque_vertex_light.face_index) == sample)
              {
                CubatariumLogInfo("PriorFrameBinding", "current=" + std::to_string(frame_epoch) +
                    " donor=" + std::to_string(prior->frame_epoch) + " packed=" + std::to_string(*sample));
                bound = prior;
                used = true;
                prior.reset();
              }
              else if (!used && sample && *sample)
              {
                prior = bound;
                prior_value = *sample;
              }
            }
            if (bound)"""
    return b"#include <cstdlib>" + newline + original.replace(
        key, extra.encode().replace(b"\n", newline))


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
