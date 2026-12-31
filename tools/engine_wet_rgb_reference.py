"""Independent fixed-ray reference for scoped S6.02 optical samples.

The authored cases specify linear pre-fog colors, water spans and thin
straight-alpha surfaces. No live material, fog state, depth or pixel value
sets an expectation. The join receipt selects a normal-color pixel probe
from a controlled capture of the authored case. Native scene and material
provenance, fluid-surface shading and full visual acceptance are separate.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path

from engine_rgb_reference import json_rows, number


FLOOR_Y = -43.5
STONE_ID = 560
DIRECTION = (-.6, -.8, 0.0)
FLOOR_RGB = (180, 96, 48)
AIR_RGB = (168, 192, 224)
WATER_RGB = (24, 80, 176)
AIR_START, AIR_END = 4.0, 12.0
WATER_START, WATER_END, WATER_MIN = 0.0, 8.0, .25
POCKET_SPAN = (FLOOR_Y, -37.5)
RGB_TOLERANCE = 2.0
HANDOFF_CASE = "wet_native_handoff"
HANDOFF_EYE_Y, HANDOFF_FLOOR_Y, HANDOFF_DISTANCE = -41.88, -60.5, 26.0
HANDOFF_AIR_RANGE = (16.0, 36.0)
HANDOFF_FOG_EXPONENT = (1.0, 1.12)
HANDOFF_DY = (HANDOFF_FLOOR_Y - HANDOFF_EYE_Y) / HANDOFF_DISTANCE


@dataclass(frozen=True)
class Layer:
    y: float
    rgba: tuple[int, int, int, int]


@dataclass(frozen=True)
class Case:
    eye_y: float
    water: bool = False
    pocket: bool = False
    atmosphere: bool = True
    layers: tuple[Layer, ...] = ()
    eye_x: float = 22.0
    floor_y: float = FLOOR_Y
    water_top_y: float = -30.5
    direction: tuple[float, float, float] = DIRECTION
    air_range: tuple[float, float] = (AIR_START, AIR_END)
    air_tint: tuple[int, int, int] = AIR_RGB

    @property
    def camera(self):
        return (self.eye_x, self.eye_y, 51.0)


CASES = {
    "dry_near": Case(-41.9),
    "dry_far": Case(-37.1),
    "wet_near": Case(-41.9, water=True),
    "wet_far": Case(-37.1, water=True),
    "air_pocket": Case(-41.88, water=True, pocket=True),
    # The native submerged wash shares its pigment with water. This separate
    # control uses the product distance range and a supported deep floor.
    HANDOFF_CASE: Case(HANDOFF_EYE_Y, water=True, floor_y=HANDOFF_FLOOR_Y, water_top_y=-16.5,
                       direction=(-math.sqrt(1 - HANDOFF_DY ** 2), HANDOFF_DY, 0.0),
                       air_range=HANDOFF_AIR_RANGE, air_tint=WATER_RGB),
    "transparent_layers": Case(
        -36.88, atmosphere=False, eye_x=18.0,
        # The near and hidden layers are upward faces. The far layer is the
        # east face of x=13. Its intersection follows the fixed descending ray.
        layers=(Layer(-38.5, (232, 24, 96, 64)),
                Layer(-44.5, (232, 24, 96, 64)),
                Layer(-36.88 - .8 * (18.0 - 13.5) / .6, (16, 144, 240, 128))),
    ),
}


def _span_length(y_low, y_high, span):
    bottom, top = span
    return max(0.0, min(y_high, top) - max(y_low, bottom))


def _ramp(distance, start, end):
    if distance <= start:
        return 0.0
    if distance >= end:
        return 1.0
    return (distance - start) / (end - start)


def _mix(base, tint, weight):
    return tuple(base_channel + (tint_channel - base_channel) * weight
                 for base_channel, tint_channel in zip(base, tint))


def predict(case: Case) -> dict:
    """Evaluate the authored downward ray and optical inputs in linear RGB."""
    direction_y = abs(case.direction[1])
    water_span = (case.floor_y, case.water_top_y)
    distance = (case.eye_y - case.floor_y) / direction_y
    wet_height = _span_length(case.floor_y, case.eye_y, water_span) if case.water else 0.0
    if case.pocket:
        wet_height -= _span_length(case.floor_y, case.eye_y, POCKET_SPAN)
    path = wet_height / direction_y
    submerged = case.water and not case.pocket and case.floor_y < case.eye_y < case.water_top_y
    air = _ramp(distance, *case.air_range) if case.atmosphere else 0.0
    water = (max(WATER_MIN if submerged else 0.0, _ramp(path, WATER_START, WATER_END))
             if path > 0.0 else 0.0)
    # A distant wet surface gives up its water tint as atmospheric fog takes
    # over. This model uses authored distances and pigments throughout.
    before = _mix(_mix(FLOOR_RGB, WATER_RGB, water * (1.0 - air)), case.air_tint, air)
    after = before
    visible = sorted((layer for layer in case.layers if case.floor_y < layer.y < case.eye_y),
                     key=lambda layer: layer.y)
    for layer in visible:
        after = _mix(after, layer.rgba[:3], layer.rgba[3] / 255)
    return dict(distance=distance, submerged=submerged, water_distance=path,
                atmospheric_weight=air, water_weight=water, pretransparent_rgb=before,
                final_rgb=after, transparent_layers=len(visible))


def _pixel_identity(frame, probe, x, y):
    return (type(frame) is int and frame > 0 and type(probe) is int and probe > 0 and
            type(x) is int and x >= 0 and type(y) is int and y >= 0)


def _same_numbers(actual, expected, tolerance):
    return all(number(value) and abs(value - want) <= tolerance
               for value, want in zip(actual, expected))


def _point(row, prefix):
    return tuple(row["renderer_pixel_" + prefix + "_" + axis] for axis in "xyz")


def _rgb(row, key):
    packed = row["renderer_pixel_" + key]
    if type(packed) is not int or not 0 <= packed <= 0xffffffff:
        raise ValueError("invalid framebuffer RGBA")
    return tuple((packed >> shift) & 255 for shift in (24, 16, 8))


def _pocket_bracket(case, tick, rows):
    if not number(tick) or tick <= 0:
        raise ValueError("invalid optical sample timestamp")
    previous = following = None
    last_tick = -1
    for row in rows:
        t = row["steady_tick_ms"]
        if (row["schema"] != "diagnostic-bot-trace.v1" or type(t) is not int or
                t <= last_tick):
            raise ValueError("invalid air-pocket observation timestamp or schema")
        last_tick = t
        if t <= tick:
            previous = row
        else:
            following = row
            break
    if (previous is None or following is None or
            tick - previous["steady_tick_ms"] > 750 or following["steady_tick_ms"] - tick > 750):
        return None
    for row in (previous, following):
        position = row["position"]
        if (len(position) != 3 or not _same_numbers(position, case.camera, .025) or
                row["eye_in_fluid"] is not False or row["air_pocket_above_in_fluid"] is not True or
                row["air_pocket_side_in_fluid"] is not True):
            raise ValueError("air-pocket pose or surrounding medium does not match")
    return [previous["steady_tick_ms"], following["steady_tick_ms"]]


def evaluate(case_name: str, receipt: dict, rows, *, pocket_rows=None,
             voxel_floor=False, native_submerged=False, native_air_pocket=False) -> dict:
    """Compare exactly the requested sample with the frozen optical recipe."""
    def verdict(status, reason, **extra):
        return dict(schema="engine-wet-rgb-reference.v1", status=status, reason=reason,
                    case=case_name,
                    scope="One authored fixed-ray optical sample in a normal-color world buffer",
                    **extra)

    try:
        case = CASES[case_name]
        if native_submerged and case_name not in ("wet_near", HANDOFF_CASE):
            raise ValueError("no native binding for this submerged profile")
        if native_air_pocket and not case.pocket:
            raise ValueError("native air-pocket fog binding requires the pocket case")
        native_cave = native_submerged or native_air_pocket
        expected = predict(case)
        frame, probe = receipt["frame_epoch"], receipt["probe_id"]
        x, y = receipt["pixel"]
        if (receipt["schema"] != "engine-wet-rgb-join.v1" or receipt["case"] != case_name or
                not _pixel_identity(frame, probe, x, y)):
            return verdict("FAIL", "invalid_optical_join")
        sample = None
        for row in rows:
            if row.get("kind") != "renderer_pixel_probe":
                continue
            identity = (row.get("frame_epoch"), row.get("renderer_pixel_probe_id"),
                        row.get("renderer_pixel_x"), row.get("renderer_pixel_y"))
            if identity != (frame, probe, x, y):
                continue
            if sample is not None or not _pixel_identity(*identity):
                return verdict("FAIL", "duplicate_or_invalid_optical_sample")
            sample = row
        if sample is None:
            return verdict("UNTESTED", "missing_joined_optical_sample")
        if not all(key in sample for key in ("renderer_pixel_rgba",
                                            "renderer_pixel_pretransparent_rgba")):
            return verdict("UNTESTED", "missing_framebuffer_pass")
        pocket_ticks = None
        if case.pocket:
            if pocket_rows is None:
                return verdict("UNTESTED", "missing_air_pocket_medium_witness")
            pocket_ticks = _pocket_bracket(case, sample["renderer_pixel_sample_steady_ms"], pocket_rows)
            if pocket_ticks is None:
                return verdict("UNTESTED", "missing_same_paint_air_pocket_witness")

        if not (_same_numbers(_point(sample, "camera_pos"), case.camera, .025) and
                _same_numbers(_point(sample, "ray_origin"), case.camera, .025) and
                _same_numbers(_point(sample, "ray_direction"), case.direction, .005)):
            return verdict("FAIL", "optical_pose_mismatch")
        depth = sample["renderer_pixel_opaque_hit_distance"]
        if voxel_floor:
            opaque_block = sample["renderer_pixel_voxel_hit_block_id"]
            opaque_face = sample["renderer_pixel_voxel_entry_face"]
        else:
            opaque_block = sample["renderer_pixel_opaque_vertex_light_block_id"]
            opaque_face = sample["renderer_pixel_opaque_vertex_light_face_index"]
        if (sample["renderer_pixel_marker_mode"] is not False or
                sample["renderer_pixel_marker_visible"] is not False or
                sample["renderer_pixel_shader_light_debug_mode"] != 0 or
                not _same_numbers((sample["renderer_pixel_shader_precipitation"],
                                   sample["renderer_pixel_shader_wetness"]), (0, 0), .001) or
                sample["renderer_pixel_opaque_surface_valid"] != 1 or
                opaque_block != STONE_ID or opaque_face != 4 or
                not number(depth) or abs(depth - expected["distance"]) > .05):
            return verdict("FAIL", "optical_opaque_floor_mismatch")
        # Fog inputs bind this scoped experiment. They never enter predict().
        flags = dict(fog_state_valid=1, fog_enabled=int(case.atmosphere), air_fog_enabled=0,
                     underwater_fog_submerged=int(expected["submerged"]))
        if native_cave:
            flags.update(fog_enabled=0, air_fog_enabled=1, fog_horizontal=0)
        if case.water:
            underwater_enabled = sample["renderer_pixel_underwater_fog_enabled"]
            if not native_air_pocket or type(underwater_enabled) is not int or underwater_enabled != 0:
                flags["underwater_fog_enabled"] = 1
        if any(type(sample["renderer_pixel_" + key]) is not int or
               sample["renderer_pixel_" + key] != value for key, value in flags.items()):
            return verdict("FAIL", "optical_fog_state_mismatch")
        parameters = {}
        if native_cave:
            start, end = (sample["renderer_pixel_fog_" + name] for name in ("start", "end"))
            if case_name == HANDOFF_CASE:
                exponent = sample["renderer_pixel_fog_env_multiplier"]
                if (not _same_numbers((start, end), case.air_range, .001) or
                        not number(exponent) or not HANDOFF_FOG_EXPONENT[0] <= exponent <= HANDOFF_FOG_EXPONENT[1] or
                        not start < depth < end):
                    return verdict("FAIL", "native_submerged_handoff_air_profile_mismatch")
                parameters.update(fog_density=1.0)
            elif (not number(start) or not number(end) or
                  start < max(depth, expected["distance"]) or end <= start):
                return verdict("FAIL", "native_air_pocket_air_fog_contributes" if native_air_pocket
                               else "native_wet_near_air_fog_contributes")
            parameters.update(fog_min_blend=0.0)
            if native_submerged:
                for component in ("fog_color_", "fog_target_color_"):
                    parameters.update({component + axis: value / 255 for axis, value in zip("rgb", WATER_RGB)})
        elif case.atmosphere:
            parameters.update(fog_start=case.air_range[0], fog_end=case.air_range[1], fog_min_blend=0.0,
                              fog_density=1.0, fog_env_multiplier=1.0)
            parameters.update({"fog_color_" + axis: value / 255 for axis, value in zip("rgb", case.air_tint)})
        if expected["water_distance"] > 0 or native_air_pocket:
            parameters.update(underwater_fog_start=WATER_START, underwater_fog_end=WATER_END,
                              underwater_fog_min_blend=.18 if native_cave else WATER_MIN)
        if not _same_numbers((sample["renderer_pixel_" + key] for key in parameters),
                             parameters.values(), .001):
            return verdict("FAIL", "optical_fog_profile_mismatch")

        observed = dict(pretransparent_rgb=_rgb(sample, "pretransparent_rgba"),
                        final_rgb=_rgb(sample, "rgba"))
        faults = [key for key, value in observed.items()
                  if not _same_numbers(value, expected[key], RGB_TOLERANCE)]
        if native_air_pocket and underwater_enabled == 0 and not faults:
            return verdict("UNTESTED", "native_air_pocket_per_column_fog_disabled",
                           expected=expected, observed=observed, frame_epoch=frame, probe_id=probe,
                           pixel=[x, y], air_pocket_medium_ticks=pocket_ticks)
        return verdict("FAIL" if faults else "PASS", "fixed_ray_optical_rgb",
                       expected=expected, observed=observed, faulty_passes=faults,
                       frame_epoch=frame, probe_id=probe, pixel=[x, y],
                       **({"air_pocket_medium_ticks": pocket_ticks} if case.pocket else {}))
    except KeyError as error:
        return verdict("UNTESTED", "missing_optical_witness", field=error.args[0])
    except (TypeError, ValueError, AttributeError, OSError, OverflowError):
        return verdict("FAIL", "malformed_optical_evidence")


def evaluate_capture(case_name: str, receipt: dict, trace: Path, pocket_artifacts: Path | None) -> dict:
    if case_name != "air_pocket" or pocket_artifacts is None:
        return evaluate(case_name, receipt, json_rows(trace))
    from engine_air_pocket import evaluate as evaluate_pocket_load

    try:
        report = json.loads((pocket_artifacts / "flight_sim_report.json").read_text(encoding="utf-8"))
        scene = json.loads((pocket_artifacts / "fixture.json").read_text(encoding="utf-8"))
        if Path(report["perf_jsonl"]).resolve() != trace.resolve():
            raise ValueError("air-pocket and optical traces belong to different captures")
        witness = evaluate_pocket_load(pocket_artifacts, report, scene)
        if witness["status"] == "PASS":
            return evaluate(case_name, receipt, json_rows(trace),
                            pocket_rows=json_rows(pocket_artifacts / "diagnostic_bot.jsonl"))
        return dict(schema="engine-wet-rgb-reference.v1", case=case_name, status=witness["status"],
                    reason="air_pocket_load_contract", air_pocket_load=witness)
    except FileNotFoundError:
        return dict(schema="engine-wet-rgb-reference.v1", case=case_name, status="UNTESTED",
                    reason="missing_air_pocket_capture_artifacts")
    except (KeyError, TypeError, ValueError, OSError):
        return dict(schema="engine-wet-rgb-reference.v1", case=case_name, status="FAIL",
                    reason="invalid_air_pocket_capture_join")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", choices=CASES, required=True)
    parser.add_argument("--receipt", type=Path, required=True)
    parser.add_argument("--trace", type=Path, required=True)
    parser.add_argument("--pocket-artifacts", type=Path,
                        help="same air-pocket capture folder with native medium observations")
    args = parser.parse_args()
    if not args.receipt.is_file() or not args.trace.is_file():
        result = evaluate(args.case, {}, ())
    else:
        try:
            receipt = json.loads(args.receipt.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            result = evaluate(args.case, None, ())
        else:
            result = evaluate_capture(args.case, receipt, args.trace, args.pocket_artifacts)
    print(json.dumps(result, indent=2))
    return {"PASS": 0, "FAIL": 1, "UNTESTED": 2}[result["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
