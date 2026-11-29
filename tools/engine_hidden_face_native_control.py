"""Run one reversible opaque-face omission on an isolated Desktop Release."""

import argparse
from contextlib import contextmanager
from hashlib import sha256
import json
import math
from pathlib import Path
from tempfile import NamedTemporaryFile

from engine_build_provenance import file_hash
from engine_fixture_reference import evaluate, near_cave_surface
from engine_hidden_face_depth_control import ARCHIVE, BUILD, DEPTH, FILES, TRACE
from engine_s6_negative_archive import load_json, scratch_build

ROOT = Path(__file__).resolve().parents[1]
SHADER = "shaders/fshader_greedy.glsl"
SCENE = "dry-rgb-air-border"
WORLD = "World_261"
PHASES = ("baseline", "omission", "restored")
PIXELS = {(608, 45): (20, -49, 51), (800, 45): (20, -49, 50)}
TARGET, NEIGHBOR = PIXELS
TARGET_CELL = PIXELS[TARGET]
POSE = (22, -46.88, 51)
RESOLUTION = [1280, 720]
SECTION = "chunks/1_-4_3.json"
SECTION_SHA = "4ad6f6766d59d4c579f64c7c7334c013b4d813f9f27423644c8fbd0539adbd96"
LIVE_COMPONENTS = ("runtime", "startup", "observation", "normal_shutdown", "build_provenance")
MAIN = b"void main()\n{\n"
DISCARD = b"""    // S6.03 one authored opaque voxel top in the stationary cave.
    if (uGreedyShaderMode == kGreedyModeColor && vFaceIndex == 4 &&
        abs(vWorldPos.y + 48.5) < 0.0009765625 &&
        vWorldPos.x >= 19.5 && vWorldPos.x < 20.5 &&
        vWorldPos.z >= 50.5 && vWorldPos.z < 51.5) {
        discard;
    }
"""


def digest(payload):
    return sha256(payload).hexdigest()


def patched_shader(original):
    newline = b"\r\n" if b"\r\n" in original else b"\n"
    marker = MAIN.replace(b"\n", newline)
    insertion = DISCARD.replace(b"\n", newline)
    if (not original.startswith(b"#version 330 core") or original.count(marker) != 1 or
            insertion in original or b"early_fragment_tests" in original):
        raise ValueError("the Desktop shader no longer has the expected late depth path")
    return original.replace(marker, marker + insertion, 1)


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def replace_bytes(path, payload):
    with NamedTemporaryFile(dir=path.parent, prefix=".s6-03-", delete=False) as temp:
        temp.write(payload)
        pending = Path(temp.name)
    try:
        pending.replace(path)
    finally:
        pending.unlink(missing_ok=True)


@contextmanager
def shader_overlay(root, runtime, artifacts, phase):
    """Use the smoke runner's exclusive runtime lease, including during rollback."""
    path = runtime / SHADER
    if phase not in PHASES or path.resolve() != root / "bin" / SHADER:
        raise ValueError("expected a named control phase and an ordinary isolated shader file")
    source = (root / SHADER).read_bytes()
    original = path.read_bytes()
    if original != source:
        raise ValueError("runtime fragment shader differs from the tracked shader")
    active = patched_shader(source) if phase == "omission" else source
    if phase == "omission":
        (artifacts / "fshader_greedy.original.glsl").write_bytes(original)
        (artifacts / "fshader_greedy.omitted-face.glsl").write_bytes(active)
        replace_bytes(path, active)
    try:
        if path.read_bytes() != active:
            raise ValueError("the phase shader was not installed")
        yield
    finally:
        try:
            active_after = digest(path.read_bytes())
        finally:
            if phase == "omission":
                replace_bytes(path, original)
        restored = digest(path.read_bytes())
        write_json(artifacts / "hidden-face-shader.json", dict(
            phase=phase, source=digest(source), installed=digest(active),
            before_rollback=active_after, restored=restored,
            tracked_after=digest((root / SHADER).read_bytes())))
        if active_after != digest(active) or restored != digest(original):
            raise ValueError("runtime shader identity or byte-exact rollback failed")


def geometry_inputs(fixture):
    """Verify the independent saved cells before starting the renderer."""
    raw = (fixture / SECTION).read_bytes()
    section = json.loads(raw)
    voxels = {(row["lx"], row["ly"], row["lz"]): row["type"] for row in section["voxels"]}
    if (digest(raw) != SECTION_SHA or tuple(section[k] for k in ("cx", "cy", "cz")) != (1, -4, 3) or
            len(voxels) != len(section["voxels"]) or
            any(voxels.get(tuple(n % 16 for n in cell)) != "stone" for cell in PIXELS.values()) or
            any((fixture / f"chunks/1_-3_3.{ext}").exists() for ext in ("json", "cchunk"))):
        raise ValueError("the fixture lacks the two opaque floor cells and the AIR above them")
    metadata = json.loads((fixture / "world_data.json").read_bytes())
    packs = metadata["resource_packs"]
    selected = "EngineSmoke_rgb_" + fixture.name.removeprefix("EngineSmoke_")
    position = json.loads((fixture / "users.json").read_bytes())["Username"]["position"]
    if (packs.get("primary") != ["cubatarium_worldgen_cc0"] or
            packs.get("secondary") != [selected] or tuple(position) != POSE):
        raise ValueError("the active authored pack or saved starting pose differs")
    packs["secondary"] = ["isolated_constant_floor_rgb_pack"]
    return dict(section=SECTION, section_sha256=digest(raw), block_id=560,
                normalized_world_data_sha256=digest(json.dumps(metadata, sort_keys=True).encode()),
                starting_eye=position)


def field(row, name):
    return row["renderer_pixel_" + name]


def vector(row, name):
    return tuple(field(row, name + "_" + coord) for coord in "xyz")


def plane_cell(scene, row):
    """Locate the solid-side cell using the authored plane and measured viewing ray."""
    origin, direction = vector(row, "ray_origin"), vector(row, "ray_direction")
    expected = near_cave_surface(scene, origin, direction)
    if expected is None or direction[1] >= 0:
        return expected, None
    x, y, z = (a + expected * b for a, b in zip(origin, direction))
    if abs(y - scene["cave_bounds"]["floor"]) > 1e-6:
        return expected, None
    return expected, (math.floor(x + .5), TARGET_CELL[1], math.floor(z + .5))


def paint_rows(perf):
    with perf.open("rb") as stream:
        for line in stream:
            if b'"renderer_pixel_probe"' in line:
                row = json.loads(line)
                if row.get("kind") == "renderer_pixel_probe":
                    yield row, line


def references(root):
    archive = root.parents[1] / ARCHIVE
    scene = load_json(archive / "fixture.json", FILES["fixture.json"])
    perf = archive / TRACE
    if file_hash(perf) != FILES[TRACE]:
        raise ValueError("the retained positive depth trace differs from its certificate")
    refs = {}
    for row, _ in paint_rows(perf):
        pixel = field(row, "x"), field(row, "y")
        key = row["frame_epoch"], pixel
        if key[0] in (1, 120, 240) and pixel in PIXELS:
            expected, cell = plane_cell(scene, row)
            if (key in refs or cell != PIXELS[pixel] or
                    vector(row, "camera_pos") != POSE or vector(row, "ray_origin") != POSE or
                    vector(row, "voxel_hit") != cell or field(row, "voxel_hit_block_id") != 560 or
                    field(row, "opaque_vertex_light_face_index") != 4 or
                    abs(row[DEPTH] - expected) > .05 + expected * .001):
                raise ValueError("the retained positive does not prove the frozen target or neighbor")
            refs[key] = vector(row, "ray_direction")
    frozen = {pixel: refs[120, pixel] for pixel in PIXELS}
    if len(refs) != 6 or any(direction != frozen[pixel] for (_, pixel), direction in refs.items()):
        raise ValueError("expected three retained captures at the same exact stationary pose")
    return scene, frozen


def paint_phase(scene, perf, rays):
    frames = {}
    for row, raw in paint_rows(perf):
        epoch = row["frame_epoch"]
        probe_id = field(row, "probe_id")
        if (epoch <= 0 or probe_id <= 0 or
                vector(row, "camera_pos") != POSE or vector(row, "ray_origin") != POSE):
            continue
        pixel = field(row, "x"), field(row, "y")
        # Streaming updates and render probes have independent counters.
        # Keep both native IDs when matching pixels and when joining phases.
        frame = frames.setdefault((epoch, probe_id), {})
        if pixel in frame:
            raise ValueError("duplicate same-frame pixel")
        frame[pixel] = row, raw
    return {key: frame for key, frame in frames.items()
            if all(pixel in frame and vector(frame[pixel][0], "ray_direction") == ray and
                   plane_cell(scene, frame[pixel][0])[1] == PIXELS[pixel] and
                   vector(frame[pixel][0], "voxel_hit") == PIXELS[pixel] and
                   field(frame[pixel][0], "voxel_hit_block_id") == 560 and
                   field(frame[pixel][0], "voxel_chunk_published_geom_rev") > 0
                   for pixel, ray in rays.items())}


def missing(scene, row):
    expected, cell = plane_cell(scene, row)
    depth = row[DEPTH]
    absent = expected is not None and (depth < 0 or depth > expected + .05 + expected * .001)
    return absent, cell


def sample(scene, frame_key, pixel, rows):
    baseline, omitted, restored = rows
    values = [(row[DEPTH], field(row, "pretransparent_depth")) for row in rows]
    if any(not math.isfinite(v) for pair in values for v in pair):
        raise ValueError("nonfinite native depth")
    expected, cell = plane_cell(scene, baseline)
    tolerance = .05 + expected * .001
    if (values[0] != values[2] or abs(values[0][0] - expected) > tolerance or
            not 0 <= values[0][1] < .999999 or
            any(abs(field(row, "voxel_hit_distance") - expected) > tolerance for row in rows) or
            any(field(row, "opaque_draw_ready") != 1 or field(row, "opaque_surface_valid") != 1 or
                field(row, "opaque_vertex_light_face_index") != 4 for row in (baseline, restored))):
        raise ValueError("baseline/restored depth or independent voxel is not exact")
    if pixel == TARGET:
        if not missing(scene, omitted)[0] or values[1][1] <= values[0][1] or values[1][1] > 1:
            raise ValueError("the target native pretransparent depth did not lose the known floor hit")
    elif values[1] != values[0] or field(omitted, "opaque_vertex_light_face_index") != 4:
        raise ValueError("the untouched neighboring face changed")
    epoch, probe_id = frame_key
    return dict(epoch=epoch, probe_id=probe_id, pixel=pixel, cell=cell,
                expected_distance=expected, depth_by_phase=values)


def verify(directory, scene, rays, joined_directory):
    frames = {}
    common_inputs = {}
    shader_receipts = {}
    source = (directory / "omission/fshader_greedy.original.glsl").read_bytes()
    source_hash = digest(source)
    for phase in PHASES:
        archive = directory / phase
        local = lambda name: json.loads((archive / name).read_bytes())
        report, route, verdict = (local(name) for name in
                                  ("flight_sim_report.json", "route.json", "smoke-verdict.json"))
        perf = Path(report["perf_jsonl"]).resolve(strict=True)
        if (not perf.is_relative_to(archive.resolve() / "logs") or
                report["resolution"] != RESOLUTION or report["strict_no_relocation"] is not True or
                report["diagnostic_relocations_after_start"] != 0 or
                route["build_provenance"]["status"] != "PASS" or
                route["build_provenance"]["record"]["source"]["files"][SHADER] != source_hash or
                any(verdict["components"][k]["status"] != "PASS" for k in LIVE_COMPONENTS)):
            raise ValueError(f"{phase} lacks a complete stationary Release receipt")
        shader = local("hidden-face-shader.json")
        installed = digest(patched_shader(source) if phase == "omission" else source)
        if shader != dict(phase=phase, source=source_hash, installed=installed,
                          before_rollback=installed, restored=source_hash, tracked_after=source_hash):
            raise ValueError(f"{phase} shader install and rollback differ from the plan")
        input_scene = local("fixture.json")
        if any(input_scene[key] != scene[key] for key in ("starting_eye", "cave_bounds", "variant")):
            raise ValueError("live scene geometry differs from the retained analytic reference")
        native = local("hidden-face-inputs.json")
        if (native["section"] != SECTION or native["section_sha256"] != SECTION_SHA or
                native["block_id"] != 560 or tuple(native["starting_eye"]) != POSE):
            raise ValueError(f"{phase} lost the authored section or pose receipt")
        common_inputs[phase] = dict(
            native=native, release_provenance_sha256=route["build_provenance"]["record_sha256"],
            route={k: route[k] for k in ("exe_sha256", "git_sha", "source_world_sha256",
                                        "config_sha256", "bot_route_sha256")},
            pack={k: v for k, v in input_scene["rgb_fixture"]["files_sha256"].items() if k != "pack.json"})
        shader_receipts[phase] = shader
        frames[phase] = paint_phase(scene, perf, rays)

    if any(value != common_inputs["baseline"] for value in common_inputs.values()):
        raise ValueError("the three phases used different executable, geometry, route, material or config")
    joined_frames = sorted(set.intersection(*(set(phase) for phase in frames.values())))
    if len({epoch for epoch, _ in joined_frames}) < 3:
        raise ValueError("fewer than three common exact stationary frame/pixel joins")
    samples = [sample(scene, key, pixel, [frames[phase][key][pixel][0] for phase in PHASES])
               for key in joined_frames for pixel in PIXELS]

    depth = {}
    for phase in PHASES:
        trace = joined_directory / phase / "joined-opaque-depth.jsonl"
        trace.parent.mkdir(parents=True, exist_ok=True)
        paint = [entry for key in joined_frames for entry in frames[phase][key].values()]
        trace.write_bytes(b"".join(raw for _, raw in paint))
        result = evaluate(scene, trace)
        if phase == "omission":
            faults = [cell for row, _ in paint for absent, cell in (missing(scene, row),) if absent]
            if (result["status"] != "FAIL" or result["faults"] != len(faults) or
                    len(faults) < len(joined_frames) or any(cell != TARGET_CELL for cell in faults)):
                raise ValueError("production depth faults extend beyond the intentionally omitted face")
        elif result["status"] != "PASS":
            raise ValueError(f"{phase} did not pass the production depth reducer")
        depth[phase] = result
    if len({(result["checked"], result["skipped_unscoped_or_occluded"])
            for result in depth.values()}) != 1:
        raise ValueError("omission or restoration changed production depth coverage")
    return dict(status="PASS", common_frames=joined_frames, samples=samples, inputs=common_inputs["baseline"],
                phases={phase: len(value) for phase, value in frames.items()},
                shaders=shader_receipts, production_depth=depth)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--preflight", action="store_true")
    action.add_argument("--artifacts", type=Path)
    action.add_argument("--replay", type=Path, help="verify retained native phases without launching the game")
    args = parser.parse_args()
    if ROOT.parent.name != "build" or ROOT.name not in ("parallel-s6-reference", "s6-03-negative-controls"):
        raise ValueError("run this isolated control from an S6 worktree inside build")
    scene, rays = references(ROOT)
    if args.preflight:
        original = (ROOT / SHADER).read_bytes()
        print(json.dumps(dict(status="PASS", live_status="UNTESTED", scene=SCENE, pose=POSE,
                              phase_budget_seconds=dict(idle=15, fly=15, stop=10, wall_timeout=120),
                              phases=PHASES, shader_sha256=digest(original),
                              omission_sha256=digest(patched_shader(original)),
                              pixels=[dict(pixel=p, cell=PIXELS[p], direction=d) for p, d in rays.items()]),
                         indent=2))
        return
    if args.replay:
        archive = args.replay.resolve()
        out = (scratch_build(ROOT) / "s6-03-live-hidden-face-replay").resolve()
        if out.is_relative_to(archive) or not out.is_relative_to(ROOT / BUILD):
            raise ValueError("replay output must stay in the current build outside the input archive")
        verdict = verify(archive, scene, rays, out)
        write_json(out / "hidden-face-native-replay.json", verdict)
        print(f"PASS on {len(verdict['common_frames'])} retained native frame/pixel joins")
        return
    out = args.artifacts.resolve()
    if not out.is_relative_to(ROOT / BUILD):
        raise ValueError("artifacts must be inside the isolated Release build tree")
    from engine_smoke_run import run, world_fingerprint
    runtime = ROOT / "bin"
    paths = ("Cubatarium.exe", "config.json", SHADER, f"worlds/{WORLD}/world_data.json")
    for name in paths:
        local = runtime / name
        primary = ROOT.parents[1] / "bin" / name
        if not local.resolve().is_relative_to(runtime) or (primary.exists() and local.samefile(primary)):
            raise ValueError("side runtime identity overlaps the primary checkout")
    initial = {name: file_hash(runtime / name) for name in paths}
    source_world = runtime / "worlds" / WORLD
    original_world = world_fingerprint(source_world)
    out.mkdir(parents=True, exist_ok=False)
    for phase in PHASES:
        print(f"Starting {phase} through flight_sim_run", flush=True)
        result = run(WORLD, out / phase, fixture_scene=SCENE, render_distance=3, startup_only=True,
                     normal_shutdown=True, idle_seconds=15, fly_seconds=15, stop_seconds=10,
                     process_timeout=120, hidden_face_phase=phase)
        statuses = {k: result["components"][k]["status"] for k in LIVE_COMPONENTS}
        if any(status != "PASS" for status in statuses.values()):
            raise ValueError(f"{phase} failed the scoped stationary native smoke: {statuses}")
    try:
        verdict = verify(out, scene, rays, out)
        if (any(file_hash(runtime / name) != value for name, value in initial.items()) or
                world_fingerprint(source_world) != original_world or
                verdict["inputs"]["route"]["source_world_sha256"] != original_world):
            raise ValueError("isolated runtime or original world changed across the phases")
    except (OSError, ValueError, KeyError) as exc:
        write_json(out / "hidden-face-native-verdict.json", dict(status="FAIL", reason=str(exc)))
        raise
    verdict["runtime_restored_sha256"] = initial
    write_json(out / "hidden-face-native-verdict.json", verdict)
    print(f"PASS on {len(verdict['common_frames'])} common native frame/pixel joins")


if __name__ == "__main__":
    main()
