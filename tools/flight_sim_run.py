#!/usr/bin/env python3
"""Build (optional), run Cubatarium --flight-sim, optionally analyze perf gates."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import subprocess
import sys
import time
from pathlib import Path

from qa_audio_config import muted_test_audio

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "bin"
EXE = BIN / "Cubatarium.exe"
# AF / product acceptance: Release (or RelWithDebInfo) only — RUNTIME_OUTPUT → bin/.
# Debug lives under build/.../Debug with a separate worlds/ tree (no World_164) and
# must never be selected for flight_sim (Creating world... / false cold).
RELEASE_EXE = ROOT / "build" / "desktop-msvc" / "Release" / "Cubatarium.exe"
ANALYZE = Path(__file__).with_name("flight_sim_analyze.py")
DIAG = Path(__file__).with_name("flight_sim_diag.py")
PHASE_HISTORY = BIN / "flight_sim_phase_history.jsonl"

MANUAL_100645_PROXY_CLASS = {
    "focus_missing_mesh_med_min": 1.0,
    "miss_stuck_run_frames_tail_max_min": 100.0,
    "fog_pull_in_rd_fly_med_min": 3.0,
    "visible_black_focus_fly_med_min": 40.0,
    # Manual 122212/100645 eye stays ~50–58; hold-space proxy climbed to ~300.
    "player_y_late_med_min": 45.0,
    "player_y_late_med_max": 70.0,
    "player_y_delta_abs_max": 25.0,
    # Manual west (7,3)→(−3,3); stuck spawn fails product class.
    "focus_west_delta_cx_min": 3.0,
}

# Dual-lane upper stop-line (wall-diet / n01-rework). Adequacy alone is not merge-green.
# A25: mid_fully_dark_stalled is DIAGNOSTIC only — never sole product PASS / merge_green.
DUAL_LANE_STOP_LINE = {
    "vb_fly_med_max": 84.5,
    "stale_vl_fly_med_max": 84.5,
    "unlit_max_cold": 15.0,
    "unlit_max_warm": 19.0,
    "mid_fully_dark_stalled_med_max": 5.0,
}

# A24/A25 safety stop-lines (holes-first; dirty_dropped thrash). Not merge_green alone.
A24_SAFETY_STOP_LINE = {
    "near_focus_holes_periods_gt0_max": 0,
    "dirty_dropped_per_period_max": 800.0,
    "mid_fully_dark_stalled_med_max": 0.0,  # diagnostic companion
}

# Eye-proxy thrash stop-line (N08). Mid-corridor SoT (same band as dual-lane stalled).
# Cumulative stale totals are diagnostic only; interval activity and hole signals
# are interpreted separately. Four merge signals: adequacy / dual-lane / eye_proxy
# / operator eye. Adequacy alone is not merge-green.
EYE_PROXY_STOP_LINE = {
    # mesh_apply_stale_visual is process-lifetime cumulative. Gate the exact
    # per-period delta instead; an absolute mid-run median depends on flight age.
    "mesh_apply_stale_visual_delta_med_max": 1.5,
    "effective_holes_blink_rate_max": 0.05,
    "transparent_cmd_reorder_mid_med_max": 1.0,
    # N01 retain-storm: incomplete material mid med ≪ 134038 baseline (~40).
    "publication_incomplete_material_mid_med_max": 5.0,
    # Audit 2026-09-16 R10: absolute hole count is a gate (blink alone is not enough).
    "near_focus_holes_mid_med_max": 0.0,
    "visual_holes_mid_med_max": 0.0,
}

# Manual west (7,3)→(−3,3). Autofly that stops at cx≈2 is UNTESTED, not PASS coverage.
WEST_COVERAGE_FOCUS_CX_MAX = -3.0
# A31: west COVERED ≠ far-flight. Far checkpoints in world blocks (CHUNK_SIZE=16).
FAR_DISTANCE_CHECKPOINTS_BLOCKS = (0, 1 << 13, 1 << 16, 1 << 19)
CHUNK_SIZE_BLOCKS = 16


def expected_product_start_focus(args: argparse.Namespace) -> list[int] | None:
    product_scenarios = {
        "product-174657",
        "product-174657-dive",
        "product-174657-far",
    }
    position = getattr(args, "product_start_position", None)
    if (
        args.scenario not in product_scenarios
        or not position
        or len(position) < 3
    ):
        return None
    return [
        math.floor(float(position[0]) / CHUNK_SIZE_BLOCKS),
        math.floor(float(position[2]) / CHUNK_SIZE_BLOCKS),
    ]


def normalize_focus(value: object) -> list[int] | None:
    if not isinstance(value, (list, tuple)) or len(value) < 2:
        return None
    try:
        return [int(value[0]), int(value[1])]
    except (TypeError, ValueError):
        return None


def build_flight_route_identity(args: argparse.Namespace) -> dict:
    """Return the readable, route-affecting inputs used for manifest hashing."""
    product_scenarios = {
        "product-174657",
        "product-174657-dive",
        "product-174657-far",
    }
    product_route = args.scenario in product_scenarios
    force_fog_on = os.environ.get("CUBA_FLIGHT_FOG_ON", "").strip().lower() in (
        "1",
        "true",
        "yes",
        "on",
    )
    return {
        "schema": "flight-route.v1",
        "scenario": args.scenario,
        "world": args.world,
        "resume": bool(args.resume),
        "teleport_cruise": bool(args.teleport_cruise),
        "strict_no_relocation": bool(getattr(args, "strict_no_relocation", False)),
        "diagnostic_route_sha256": (
            hashlib.sha256(Path(args.diagnostic_route).read_bytes()).hexdigest()
            if getattr(args, "diagnostic_route", None) else None
        ),
        "product_start_position": (
            [float(v) for v in args.product_start_position]
            if product_route
            else None
        ),
        "product_start_focus_expected": expected_product_start_focus(args),
        "cruise_chunk": [args.cruise_cx, args.cruise_cz],
        "cruise_eye_y": args.cruise_eye_y,
        "yaw_deg": args.yaw,
        "pitch_deg": args.pitch,
        "fly_phase_sec": args.fly_phase_sec,
        "stop_phase_sec": args.stop_phase_sec,
        "idle_sec": args.idle_sec,
        "reverse_course_after_sec": args.reverse_course_after_sec,
        "dive_phase_sec": args.dive_phase_sec,
        "hold_space": bool(args.hold_space),
        "level_forward": bool(getattr(args, "level_forward", False)),
        "sprint": bool(args.sprint),
        "visible": bool(args.visible),
        "move_speed_scale": os.environ.get(
            "CUBA_FLIGHT_MOVE_SPEED_SCALE", "1"
        ),
        "fog_pull_in_enabled": (force_fog_on if product_route else None),
        "fixed_time_of_day": os.environ.get("CUBA_FIXED_TIME"),
        "require_existing_world": bool(
            getattr(args, "require_existing_world", False)
        ),
        "product_start_position_file_pinned": bool(
            getattr(args, "_product174657_users_restore", None)
        ),
    }


def read_perf_runtime_identity(perf_path: Path | None) -> dict:
    """Read the first GL identity sample without scanning a full flight log."""
    if perf_path is None or not perf_path.is_file():
        return {}
    try:
        with perf_path.open("r", encoding="utf-8") as stream:
            for line in stream:
                try:
                    row = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if not row.get("gl_version") and not row.get("gl_renderer"):
                    continue
                return {
                    "gl_capabilities": {
                        "gl_version": row.get("gl_version"),
                        "has_compute": row.get("caps_has_compute"),
                        "has_ssbo": row.get("caps_has_ssbo"),
                    },
                    "gpu_driver": row.get("gl_renderer"),
                }
    except OSError:
        return {}
    return {}


def read_flight_report_resolution(app_report_path: Path) -> list[int] | None:
    """Return the actual flight-sim viewport reported by the application."""
    try:
        data = json.loads(app_report_path.read_text(encoding="utf-8"))
        value = data.get("resolution")
        if not isinstance(value, (list, tuple)) or len(value) < 2:
            return None
        width = int(value[0])
        height = int(value[1])
    except (OSError, json.JSONDecodeError, TypeError, ValueError):
        return None
    if width <= 0 or height <= 0:
        return None
    return [width, height]


def owned_flight_info_logs(
    logs_dir: Path, process_pid: int, started_at: float, finished_at: float
) -> tuple[Path, ...]:
    """Return standard glog INFO shards created by this child, in rotation order."""
    if type(process_pid) is not int or process_pid <= 0 or finished_at < started_at:
        return ()
    candidates = []
    for path in logs_dir.glob("Cubatarium.exe*.INFO.*"):
        match = re.fullmatch(
            r"Cubatarium\.exe.*\.INFO\.(\d{8}-\d{6})\.(\d+)", path.name
        )
        if match is None or int(match.group(2)) != process_pid:
            continue
        try:
            # Glog stores local time at second precision in each shard name.
            created = time.mktime(time.strptime(match.group(1), "%Y%m%d-%H%M%S"))
            if not math.floor(started_at) <= created <= math.floor(finished_at):
                continue
            if path.is_symlink() or not path.is_file():
                continue
            modified = path.stat().st_mtime
            if not started_at - 1.0 <= modified <= finished_at + 1.0:
                continue
            candidates.append((created, path.name, path.resolve()))
        except (OSError, OverflowError, ValueError):
            continue
    return tuple(dict.fromkeys(path for _, _, path in sorted(candidates)))


def observe_startup_disk_read(
    record: str, queued: dict[int, tuple[str, int] | None], complete: set[int]
) -> None:
    """Join completed saved-column I/O to its earlier owned startup demand."""
    fields = dict(re.findall(r"([A-Za-z_]+)=([^\s]+)", record))
    outcome = fields.get("outcome")
    coord = fields.get("coord", "")
    if (fields.get("source") != "disk" or outcome not in ("queued", "complete")
            or re.fullmatch(r"\(-?\d+,0,-?\d+\)", coord) is None):
        return
    try:
        demand = int(fields["demand_id"])
        slices = int(fields["slices" if outcome == "queued" else "timing_slices"])
        read_ms = float(fields["file_read_ms"]) if outcome == "complete" else 0.0
    except (KeyError, ValueError):
        return
    if demand <= 0 or slices <= 0:
        return
    identity = (coord, slices)
    if outcome == "queued":
        if demand in queued:
            queued[demand] = None
            complete.discard(demand)
        else:
            queued[demand] = identity
    elif queued.get(demand) == identity and math.isfinite(read_ms) and read_ms > 0:
        complete.add(demand)


def read_world_startup_identity(
    requested_world: str,
    app_report_path: Path,
    info_log_path: Path | tuple[Path, ...] | None,
    started_at: float,
    *,
    finished_at: float | None = None,
) -> dict:
    """Read native startup from a single INFO file or an ordered shard sequence."""
    app_report = {}
    try:
        if (
            app_report_path.is_file()
            and app_report_path.stat().st_mtime >= started_at - 1.0
            and (finished_at is None or app_report_path.stat().st_mtime <= finished_at + 1.0)
        ):
            payload = json.loads(app_report_path.read_text(encoding="utf-8"))
            if isinstance(payload, dict):
                app_report = payload
    except (OSError, json.JSONDecodeError):
        pass
    runtime_world = app_report.get("world")
    shards = ((info_log_path,) if isinstance(info_log_path, Path)
              else tuple(dict.fromkeys(info_log_path or ())))

    legacy_single_file = isinstance(info_log_path, Path)
    startup_rows: list[dict[str, str]] = []
    saw_load_init = False
    in_spatial_phase = False
    spatial_phase_finished = False
    disk_queued: dict[int, tuple[str, int] | None] = {}
    disk_complete: set[int] = set()
    for shard in shards:
        try:
            with shard.open("r", encoding="utf-8", errors="replace") as stream:
                for line in stream:
                    load_marker = "[WorldLoadPerf]"
                    index = line.find(load_marker)
                    if index >= 0:
                        fields = dict(re.findall(
                            r"([A-Za-z_]+)=([^\s]+)", line[index + len(load_marker):]
                        ))
                        kind, phase = fields.get("kind"), fields.get("phase")
                        if kind not in ("load", "create") or not phase:
                            continue
                        startup_rows.append(fields)
                        # A WorldLoadPerf phase record is emitted on exit.
                        if phase == "init":
                            saw_load_init = kind == "load"
                            in_spatial_phase = False
                            spatial_phase_finished = False
                            disk_queued.clear()
                            disk_complete.clear()
                        elif saw_load_init and kind == "load" and phase == "load_chunks":
                            in_spatial_phase = not legacy_single_file
                            spatial_phase_finished = False
                            disk_queued.clear()
                            disk_complete.clear()
                        elif in_spatial_phase:
                            spatial_phase_finished = kind == "load" and phase == "spatial_chunks"
                            in_spatial_phase = False
                        continue

                    disk_marker = "[WorldColumnSource]"
                    index = line.find(disk_marker) if in_spatial_phase else -1
                    if index >= 0:
                        observe_startup_disk_read(
                            line[index + len(disk_marker):], disk_queued, disk_complete
                        )
        except OSError:
            continue

    initial_rows = [i for i, row in enumerate(startup_rows) if row["phase"] == "init"]
    if len(initial_rows) == 1:
        startup_rows = startup_rows[initial_rows[0]:]
    elif not legacy_single_file or initial_rows:
        # A collected invocation must identify exactly one startup operation.
        startup_rows = []
    startup_kind = startup_rows[0]["kind"] if startup_rows else None
    if any(row["kind"] != startup_kind for row in startup_rows):
        startup_kind = None
    final_row = startup_rows[-1] if startup_kind else {}

    def read_int(row: dict[str, str], key: str) -> int | None:
        try:
            value = int(row[key])
            return value if value >= 0 else None
        except (KeyError, TypeError, ValueError):
            return None

    def read_pair(row: dict[str, str], key: str) -> tuple[int | None, int | None]:
        value = row.get(key, "")
        if "/" not in value:
            return None, None
        left, right = value.split("/", 1)
        try:
            done, total = int(left), int(right)
            return (done, total) if 0 <= done <= total else (None, None)
        except ValueError:
            return None, None

    spatial_done, spatial_total = read_pair(final_row, "spatial_columns")
    generation_done, generation_total = read_pair(
        final_row, "generation_columns"
    )
    chunk_files_read = read_int(final_row, "chunk_files_read")
    voxels_from_files = read_int(final_row, "voxels_from_files")
    disk_columns_read = (
        len(disk_complete) if startup_kind == "load" and spatial_phase_finished
        and runtime_world == requested_world else 0
    )
    has_saved_terrain = (
        (chunk_files_read or 0) > 0
        or (voxels_from_files or 0) > 0
        or disk_columns_read > 0
        # Preserve the legacy caller contract for an explicitly supplied file.
        or (legacy_single_file and (spatial_done or 0) > 0)
    )
    if runtime_world != requested_world:
        storage_mode = "unknown"
        cache_mode = "unknown"
    elif startup_kind == "create":
        storage_mode = "new_world_generated"
        cache_mode = "cold"
    elif startup_kind == "load" and has_saved_terrain:
        storage_mode = "saved_world_terrain_loaded"
        cache_mode = "warm"
    elif startup_kind == "load":
        storage_mode = "existing_world_loaded_without_terrain_evidence"
        cache_mode = "unknown"
    else:
        storage_mode = "unknown"
        cache_mode = "unknown"

    try:
        operation_ms = float(final_row["operation_ms"])
    except (KeyError, TypeError, ValueError):
        operation_ms = None

    return {
        "requested_world": requested_world,
        "info_log_shards": [shard.name for shard in shards],
        "runtime_world": runtime_world,
        "runtime_world_matches_requested": (
            runtime_world == requested_world if runtime_world else None
        ),
        "startup_operation": startup_kind,
        "storage_mode": storage_mode,
        "cache_mode": cache_mode,
        "startup_operation_ms": operation_ms,
        "chunk_files_seen": read_int(final_row, "chunk_files_seen"),
        "chunk_files_read": chunk_files_read,
        "voxels_from_files": voxels_from_files,
        "startup_disk_reads_completed": disk_columns_read,
        "spatial_columns_loaded": spatial_done,
        "spatial_columns_total": spatial_total,
        "generation_columns_completed": generation_done,
        "generation_columns_total": generation_total,
        "start_focus": app_report.get("start_focus"),
        "end_focus": app_report.get("end_focus"),
    }


def newest_perf(after_ts: float, logs_dir: Path | None = None) -> Path | None:
    logs = logs_dir or BIN / "logs"
    if not logs.is_dir():
        return None
    cands = [
        p
        for p in logs.glob("perf_*.jsonl")
        if p.stat().st_mtime >= after_ts - 1.0
    ]
    if not cands:
        return None
    return max(cands, key=lambda p: p.stat().st_mtime)


def resolve_exe() -> Path:
    """Release-only for AF: bin/Cubatarium.exe (Release RUNTIME_OUTPUT).

    Never prefer Debug — ExeDir/worlds under Debug lacks World_164 and triggers
    NeedsCreateWorldOnStartup → Creating world... (invalid product evidence).
    """
    if EXE.is_file():
        return EXE
    if RELEASE_EXE.is_file():
        return RELEASE_EXE
    return EXE


def load_best(path: Path) -> dict | None:
    if not path.is_file():
        return None
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, OSError):
        return None


def compute_product_174657_input_adequacy(perf_path: Path) -> dict:
    """A21 P0.4: product acceptance adequacy from *inputs* (route/load), not symptoms.

    Symptom reproduction (miss_stuck/VB floors) is returned as diagnostic_only and
    must not drive product acceptance or merge_green.
    """
    try:
        rows = []
        for line in perf_path.read_text(encoding="utf-8", errors="replace").splitlines():
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            if row.get("kind") == "period":
                rows.append(row)
        fly = []
        for row in rows:
            try:
                if float(row.get("movement_speed") or 0) > 2.0:
                    fly.append(row)
            except (TypeError, ValueError):
                continue
        use = fly if fly else rows

        def values(key: str, subset: list[dict]) -> list[float]:
            out: list[float] = []
            for row in subset:
                try:
                    val = row.get(key)
                    if val is not None:
                        out.append(float(val))
                except (TypeError, ValueError):
                    continue
            return out

        def median(key: str, subset: list[dict]) -> float | None:
            xs = values(key, subset)
            if not xs:
                return None
            xs = sorted(xs)
            mid = len(xs) // 2
            if len(xs) % 2:
                return xs[mid]
            return (xs[mid - 1] + xs[mid]) / 2.0

        def max_value(key: str, subset: list[dict]) -> float | None:
            xs = values(key, subset)
            return max(xs) if xs else None
    except Exception as exc:  # pragma: no cover
        return {
            "adequacy_pass": False,
            "adequacy_fails": [f"adequacy_analyze_failed:{exc}"],
            "adequacy_mode": "input",
        }

    ys = values("player_y", use)
    y_early = y_late = y_delta = None
    if ys:
        n = len(ys)
        early_n = max(1, n // 10)

        def _med_list(xs: list[float]) -> float:
            xs = sorted(xs)
            mid = len(xs) // 2
            if len(xs) % 2:
                return xs[mid]
            return (xs[mid - 1] + xs[mid]) / 2.0

        y_early = _med_list(ys[:early_n])
        y_late = _med_list(ys[-early_n:])
        y_delta = y_late - y_early

    fcx_all = values("focus_cx", rows)
    focus_west_delta = None
    if len(fcx_all) >= 2:
        focus_west_delta = float(fcx_all[0]) - float(fcx_all[-1])

    speeds = values("movement_speed", use)
    duration_periods = len(rows)
    requested = max_value("dirty_admitted_n", use) or max_value(
        "mesh_dirty_schedule_ok_remesh_n", use
    )

    metrics = {
        "adequacy_mode": "input",
        "periods_n": duration_periods,
        "fly_periods_n": len(fly),
        "movement_speed_fly_med": median("movement_speed", use),
        "player_y_early_med": y_early,
        "player_y_late_med": y_late,
        "player_y_delta": y_delta,
        "focus_west_delta_cx": focus_west_delta,
        "requested_chunks_proxy_max": requested,
        "cache_mode": "warm" if any(
            (r.get("warmup") or r.get("warm")) for r in rows
        )
        else "cold_or_unspecified",
    }
    fails: list[str] = []
    # Input gates: route westward, altitude corridor, enough fly samples, motion.
    if duration_periods < 5:
        fails.append("route_too_short")
    if len(fly) < 3 and (not speeds or max(speeds) <= 2.0):
        fails.append("insufficient_motion_coverage")
    if (
        y_late is None
        or float(y_late) < MANUAL_100645_PROXY_CLASS["player_y_late_med_min"]
        or float(y_late) > MANUAL_100645_PROXY_CLASS["player_y_late_med_max"]
    ):
        fails.append("altitude_out_of_corridor")
    if (
        y_delta is not None
        and abs(float(y_delta))
        > MANUAL_100645_PROXY_CLASS["player_y_delta_abs_max"]
    ):
        fails.append("altitude_climb")
    if (
        focus_west_delta is None
        or float(focus_west_delta)
        < MANUAL_100645_PROXY_CLASS["focus_west_delta_cx_min"]
    ):
        fails.append("focus_not_west")
    metrics["adequacy_pass"] = len(fails) == 0
    metrics["adequacy_fails"] = fails

    # Diagnostic-only symptom class (legacy proxy); never required for pass.
    tail = use[-max(1, len(use) // 3) :] if use else []
    symptom = {
        "focus_missing_mesh_med": median("focus_missing_mesh", use),
        "miss_stuck_run_frames_tail_max": max_value("miss_stuck_run_frames", tail),
        "fog_pull_in_rd_fly_med": median("fog_pull_in_rd", use),
        "visible_black_focus_fly_med": median("visible_black_focus_n", use),
    }
    symptom_fails: list[str] = []
    if (
        symptom["focus_missing_mesh_med"] is None
        or float(symptom["focus_missing_mesh_med"])
        < MANUAL_100645_PROXY_CLASS["focus_missing_mesh_med_min"]
    ):
        symptom_fails.append("focus_missing_too_low")
    if (
        symptom["miss_stuck_run_frames_tail_max"] is None
        or float(symptom["miss_stuck_run_frames_tail_max"])
        < MANUAL_100645_PROXY_CLASS["miss_stuck_run_frames_tail_max_min"]
    ):
        symptom_fails.append("miss_stuck_too_low")
    if (
        symptom["fog_pull_in_rd_fly_med"] is None
        or float(symptom["fog_pull_in_rd_fly_med"])
        < MANUAL_100645_PROXY_CLASS["fog_pull_in_rd_fly_med_min"]
    ):
        symptom_fails.append("fog_rd_collapsed")
    if (
        symptom["visible_black_focus_fly_med"] is None
        or float(symptom["visible_black_focus_fly_med"])
        < MANUAL_100645_PROXY_CLASS["visible_black_focus_fly_med_min"]
    ):
        symptom_fails.append("vb_too_low_for_product_class")
    metrics["symptom_reproduction"] = {
        **symptom,
        "symptom_pass": len(symptom_fails) == 0,
        "symptom_fails": symptom_fails,
        "role": "diagnostic_only",
    }
    return metrics


def compute_product_174657_proxy_adequacy(perf_path: Path) -> dict:
    """Backward-compatible name: now input-based product adequacy (A21 P0.4)."""
    return compute_product_174657_input_adequacy(perf_path)


def compute_dual_lane_stop_line(
    perf_path: Path, *, warm: bool = False
) -> dict:
    """Upper-bound regress vs dual-lane S1/S3 class (not adequacy)."""
    try:
        rows = []
        for line in perf_path.read_text(encoding="utf-8", errors="replace").splitlines():
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            if row.get("kind") == "period":
                rows.append(row)
        fly = []
        for row in rows:
            try:
                if float(row.get("movement_speed") or 0) > 2.0:
                    fly.append(row)
            except (TypeError, ValueError):
                continue
        use = fly if fly else rows

        def values(key: str) -> list[float]:
            out: list[float] = []
            for row in use:
                try:
                    val = row.get(key)
                    if val is not None:
                        out.append(float(val))
                except (TypeError, ValueError):
                    continue
            return out

        def median(xs: list[float]) -> float | None:
            if not xs:
                return None
            xs = sorted(xs)
            mid = len(xs) // 2
            if len(xs) % 2:
                return xs[mid]
            return (xs[mid - 1] + xs[mid]) / 2.0

        vb_xs = values("visible_black_focus_n")
        # Prefer draw-oracle stale VL; fall back to dark_face_stale_near proxy.
        stale_xs = values("draw_oracle_stale_vertex_light_n")
        if not stale_xs:
            stale_xs = values("dark_face_stale_near_n")
        unlit_xs = values("chunk_meshed_unlit")
        mid_third = use[len(use) // 3 : (2 * len(use) // 3)] if len(use) >= 3 else use
        mid_focus = [
            r
            for r in mid_third
            if r.get("focus_cx") is not None and 2.0 <= float(r["focus_cx"]) <= 5.0
        ]
        mid_subset = mid_focus if mid_focus else mid_third

        def mid_values(key: str) -> list[float]:
            out: list[float] = []
            for row in mid_subset:
                try:
                    val = row.get(key)
                    if val is not None:
                        out.append(float(val))
                except (TypeError, ValueError):
                    continue
            return out

        stalled_xs = mid_values("visible_black_fully_dark_stalled_n")
        metrics = {
            "vb_fly_med": median(vb_xs),
            "stale_vl_fly_med": median(stale_xs),
            "unlit_max": max(unlit_xs) if unlit_xs else None,
            "mid_fully_dark_stalled_med": median(stalled_xs),
            "warm": bool(warm),
        }
        fails: list[str] = []
        vb_med = metrics["vb_fly_med"]
        if vb_med is None or float(vb_med) > DUAL_LANE_STOP_LINE["vb_fly_med_max"]:
            fails.append("vb_fly_med_above_dual_lane")
        stale_med = metrics["stale_vl_fly_med"]
        if stale_med is None or float(stale_med) > DUAL_LANE_STOP_LINE[
            "stale_vl_fly_med_max"
        ]:
            fails.append("stale_vl_fly_med_above_dual_lane")
        unlit_cap = (
            DUAL_LANE_STOP_LINE["unlit_max_warm"]
            if warm
            else DUAL_LANE_STOP_LINE["unlit_max_cold"]
        )
        unlit_max = metrics["unlit_max"]
        if unlit_max is None or float(unlit_max) > unlit_cap:
            fails.append("unlit_max_above_dual_lane")
        stalled_med = metrics["mid_fully_dark_stalled_med"]
        if stalled_med is None or float(stalled_med) > DUAL_LANE_STOP_LINE[
            "mid_fully_dark_stalled_med_max"
        ]:
            fails.append("mid_fully_dark_stalled_above_stop_line")
        metrics["dual_lane_stop_line_pass"] = len(fails) == 0
        metrics["dual_lane_stop_line_fails"] = fails
        # Honesty: mid stall alone never implies product CLOSED.
        metrics["mid_stalled_is_diagnostic_only"] = True
        return metrics
    except Exception as exc:  # pragma: no cover
        return {
            "dual_lane_stop_line_pass": False,
            "dual_lane_stop_line_fails": [f"stop_line_analyze_failed:{exc}"],
            "mid_stalled_is_diagnostic_only": True,
        }


def compute_a24_safety_stop_line(perf_path: Path) -> dict:
    """A24/A25: holes + DirtyAdmit thrash stop-lines (before end-debt cosmetics)."""
    try:
        rows: list[dict] = []
        visual_holes_enter_rows: list[dict] = []
        tracked_witness_event_rows: list[dict] = []
        for line in perf_path.read_text(encoding="utf-8", errors="replace").splitlines():
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            if row.get("kind") == "period":
                rows.append(row)
            elif row.get("kind") == "visual_holes_enter":
                visual_holes_enter_rows.append(row)
            elif str(row.get("kind", "")).startswith(
                "near_focus_witness_"
            ):
                tracked_witness_event_rows.append(row)
        fly = [
            r
            for r in rows
            if float(r.get("movement_speed") or 0) > 2.0
        ]
        use = fly if fly else rows
        fly_hole_events = [
            r
            for r in visual_holes_enter_rows
            if float(r.get("movement_speed") or 0) > 2.0
        ]
        hole_events = (
            fly_hole_events if fly_hole_events else visual_holes_enter_rows
        )

        def event_flag(row: dict, key: str) -> bool:
            try:
                return int(float(row.get(key) or 0)) > 0
            except (TypeError, ValueError):
                return False

        def event_probe_result(row: dict) -> int:
            try:
                return int(float(row.get("near_focus_hole_probe_result", -1)))
            except (TypeError, ValueError):
                return -1

        def probe_witness_fog_scope(row: dict) -> str | None:
            """Classify a raw miss by a conservative chunk-AABB fog bound.

            Focus and witness coordinates are horizontal chunk coordinates. The
            focus chunk may contain the camera anywhere, so subtract one whole
            chunk from each axis delta before computing the nearest possible
            horizontal distance to the witness chunk. A lower bound beyond the
            fog horizon proves that the witness is outside the current fog
            radius; an intersecting bound is only a candidate for visibility.
            """
            if (
                event_probe_result(row) != 1
                or not event_flag(row, "near_focus_hole_probe_witness_valid")
            ):
                return None
            try:
                focus_cx = int(float(row["focus_cx"]))
                focus_cz = int(float(row["focus_cz"]))
                witness_cx = int(
                    float(row["near_focus_hole_probe_witness_cx"])
                )
                witness_cz = int(
                    float(row["near_focus_hole_probe_witness_cz"])
                )
                fog_rd = float(row["fog_pull_in_rd"])
                fog_margin = max(0.0, float(row["fog_pull_in_margin"]))
            except (KeyError, TypeError, ValueError):
                return None
            if fog_rd <= 0:
                return None
            dx_blocks = max(
                0, abs(witness_cx - focus_cx) - 1
            ) * CHUNK_SIZE_BLOCKS
            dz_blocks = max(
                0, abs(witness_cz - focus_cz) - 1
            ) * CHUNK_SIZE_BLOCKS
            nearest_horizontal_blocks = math.hypot(dx_blocks, dz_blocks)
            fog_horizon_blocks = max(
                32.0, fog_rd * CHUNK_SIZE_BLOCKS - fog_margin
            )
            return (
                "beyond_fog"
                if nearest_horizontal_blocks > fog_horizon_blocks
                else "intersects_fog"
            )

        def event_probe_witness_matches_proxy(row: dict) -> bool:
            if not event_flag(row, "near_focus_hole_probe_witness_valid"):
                return False
            keys = (
                ("near_focus_hole_probe_witness_cx", "focus_proxy_miss_cx"),
                ("near_focus_hole_probe_witness_cy", "focus_proxy_miss_cy"),
                ("near_focus_hole_probe_witness_cz", "focus_proxy_miss_cz"),
            )
            try:
                return all(
                    int(float(row.get(query_key)))
                    == int(float(row.get(proxy_key)))
                    for query_key, proxy_key in keys
                )
            except (TypeError, ValueError):
                return False

        def query_witness_has_identified_owner(row: dict) -> bool:
            if not event_flag(row, "near_focus_hole_probe_witness_valid"):
                return False
            owner_keys = (
                "near_focus_hole_probe_witness_dirty",
                "near_focus_hole_probe_witness_build_in_flight",
                "near_focus_hole_probe_witness_pending_gpu_apply",
                "near_focus_hole_probe_witness_pending_gpu_queued",
                "near_focus_hole_probe_witness_soft_defer_held",
                "near_focus_hole_probe_witness_geometry_debt",
                "near_focus_hole_probe_witness_repairable_debt",
                "near_focus_hole_probe_witness_flow_ticket_valid",
            )
            return any(event_flag(row, key) for key in owner_keys)

        event_focus_cx: list[float] = []
        for row in hole_events:
            try:
                if row.get("focus_cx") is not None:
                    event_focus_cx.append(float(row["focus_cx"]))
            except (TypeError, ValueError):
                continue
        event_probe_rows = [
            row for row in hole_events if "near_focus_hole_probe_ran" in row
        ]
        event_probe_returned_miss_n = sum(
            event_flag(row, "near_focus_hole_probe_ran")
            and event_probe_result(row) == 1
            for row in event_probe_rows
        )
        event_probe_returned_clear_n = sum(
            event_flag(row, "near_focus_hole_probe_ran")
            and event_probe_result(row) == 0
            for row in event_probe_rows
        )
        event_probe_unavailable_n = sum(
            not event_flag(row, "near_focus_hole_probe_ran")
            or event_probe_result(row) < 0
            for row in event_probe_rows
        )
        # M335's named product corridor is the start locus around cx=0; it is
        # not the temporal midpoint of the long westbound flight.
        west = [
            r
            for r in use
            if r.get("focus_cx") is not None
            and float(r["focus_cx"]) <= 6.0
            and float(r["focus_cx"]) >= -6.0
        ]
        corridor = west if west else use

        def vals(key: str, subset: list[dict]) -> list[float]:
            out: list[float] = []
            for row in subset:
                try:
                    v = row.get(key)
                    if v is not None:
                        out.append(float(v))
                except (TypeError, ValueError):
                    continue
            return out

        def median(xs: list[float]) -> float | None:
            if not xs:
                return None
            xs = sorted(xs)
            mid = len(xs) // 2
            return xs[mid] if len(xs) % 2 else (xs[mid - 1] + xs[mid]) / 2.0

        # A31: whole-route mesh holes (telemetry near_focus_holes), not west-only.
        whole_holes = vals("near_focus_holes", use if use else rows)
        if not whole_holes:
            whole_holes = vals("visual_holes", use if use else rows)
        holes_xs = vals("near_focus_holes", corridor)
        if not holes_xs:
            holes_xs = vals("visual_holes", corridor)
        # dirty_dropped in period rows is a lifetime cumulative counter.
        # Gate uses per-period delta (consecutive samples in full period stream).
        all_dropped = vals("dirty_dropped", use if use else rows)
        dropped_deltas: list[float] = []
        if len(all_dropped) >= 2:
            for i in range(1, len(all_dropped)):
                d = all_dropped[i] - all_dropped[i - 1]
                if d >= 0:
                    dropped_deltas.append(d)
        # Align corridor to deltas via focus_cx membership of use/rows order.
        corridor_deltas: list[float] = []
        src_for_delta = use if use else rows
        if dropped_deltas and len(src_for_delta) == len(all_dropped):
            for i in range(1, len(src_for_delta)):
                row = src_for_delta[i]
                in_corridor = False
                if row.get("focus_cx") is not None:
                    try:
                        cx = float(row["focus_cx"])
                        in_corridor = -6.0 <= cx <= 6.0
                    except (TypeError, ValueError):
                        in_corridor = False
                if not west:
                    # No west corridor filter — all fly/use deltas count.
                    in_corridor = True
                if in_corridor:
                    corridor_deltas.append(dropped_deltas[i - 1])
        if not corridor_deltas:
            corridor_deltas = dropped_deltas
        mid_third = (
            corridor[len(corridor) // 3 : (2 * len(corridor) // 3)]
            if len(corridor) >= 3
            else corridor
        )
        stalled_xs = vals("visible_black_fully_dark_stalled_n", mid_third)
        holes_gt0_corridor = sum(1 for h in holes_xs if h > 0)
        holes_gt0_whole = sum(1 for h in whole_holes if h > 0)
        whole_rows = use if use else rows
        hole_rows = [
            row
            for row in whole_rows
            if float(row.get("near_focus_holes") or row.get("visual_holes") or 0)
            > 0
        ]
        probe_rows = [
            row for row in hole_rows if "near_focus_hole_probe_ran" in row
        ]
        probe_scan_rows = [
            row
            for row in whole_rows
            if event_flag(row, "near_focus_hole_probe_ran")
        ]
        probe_scan_miss_rows = [
            row
            for row in probe_scan_rows
            if event_probe_result(row) == 1
            and event_flag(row, "near_focus_hole_probe_witness_valid")
        ]
        probe_scan_fog_scopes = [
            probe_witness_fog_scope(row) for row in probe_scan_miss_rows
        ]
        event_probe_miss_rows = [
            row
            for row in hole_events
            if event_flag(row, "near_focus_hole_probe_ran")
            and event_probe_result(row) == 1
            and event_flag(row, "near_focus_hole_probe_witness_valid")
        ]
        event_probe_fog_scopes = [
            probe_witness_fog_scope(row) for row in event_probe_miss_rows
        ]
        probe_returned_miss_n = sum(
            int(row.get("near_focus_hole_probe_ran", 0)) == 1
            and int(row.get("near_focus_hole_probe_result", -1)) == 1
            for row in probe_rows
        )
        probe_returned_clear_n = sum(
            int(row.get("near_focus_hole_probe_ran", 0)) == 1
            and int(row.get("near_focus_hole_probe_result", -1)) == 0
            for row in probe_rows
        )
        latched_hole_n = sum(
            int(row.get("near_focus_holes_latched", 0)) > 0
            for row in probe_rows
        )
        proxy_drawable_n = sum(
            int(row.get("focus_proxy_drawable_mesh", 0)) > 0 for row in hole_rows
        )
        proxy_satisfying_n = sum(
            int(row.get("focus_proxy_satisfying_mesh", 0)) > 0
            for row in hole_rows
        )
        screen_ray_hole_events = [
            row for row in hole_events
            if row.get("miss_screen_ray_candidate") == 1
        ]
        screen_ray_selection_state_rows = [
            row for row in screen_ray_hole_events
            if row.get("miss_screen_ray_selected_state_valid") == 1
        ]
        screen_ray_selection_proxy_pairs = [
            row for row in screen_ray_selection_state_rows
            if (
                row.get("miss_cx"), row.get("miss_cy"), row.get("miss_cz")
            ) == (
                row.get("focus_proxy_miss_cx"),
                row.get("focus_proxy_miss_cy"),
                row.get("focus_proxy_miss_cz"),
            )
        ]
        dropped_per = median(corridor_deltas) if corridor_deltas else None
        # Admission breakdown (diagnostic; dirty_dropped alone ≠ correctness).
        def last_or_none(key: str) -> float | None:
            xs = vals(key, use if use else rows)
            return xs[-1] if xs else None

        metrics = {
            "near_focus_holes_periods_gt0": holes_gt0_whole,
            "near_focus_holes_periods_gt0_corridor": holes_gt0_corridor,
            "near_focus_holes_scope": "whole_route_mesh_telemetry",
            "near_focus_holes_corridor_scope": (
                "focus_cx[-6,6] around M335 start locus, not route midpoint"
            ),
            "near_focus_hole_probe_rows": len(probe_rows),
            "near_focus_hole_probe_returned_miss_periods": probe_returned_miss_n,
            "near_focus_hole_probe_returned_clear_periods": probe_returned_clear_n,
            "near_focus_hole_probe_result_semantics": (
                "result from an invoked HasMissingGreedyMeshInHorizontalRadius "
                "query; it can hit a same-frame shared memo, so invocation "
                "does not guarantee an uncached world scan"
            ),
            "near_focus_hole_probe_memo_hit_periods": sum(
                event_flag(row, "near_focus_hole_probe_memo_hit")
                for row in probe_rows
            ),
            "near_focus_hole_probe_witness_matches_proxy_periods": sum(
                event_probe_witness_matches_proxy(row) for row in probe_rows
            ),
            "near_focus_hole_probe_invocations_whole_route": len(
                probe_scan_rows
            ),
            "near_focus_hole_probe_memo_hits_whole_route": sum(
                event_flag(row, "near_focus_hole_probe_memo_hit")
                for row in probe_scan_rows
            ),
            "near_focus_hole_probe_returned_miss_whole_route": sum(
                event_probe_result(row) == 1 for row in probe_scan_rows
            ),
            "near_focus_hole_probe_witness_valid_whole_route": sum(
                event_flag(row, "near_focus_hole_probe_witness_valid")
                for row in probe_scan_rows
            ),
            "near_focus_hole_probe_witness_mesh_present_whole_route": sum(
                event_flag(row, "near_focus_hole_probe_witness_has_mesh")
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_drawable_whole_route": sum(
                event_flag(row, "near_focus_hole_probe_witness_drawable")
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_satisfying_whole_route": sum(
                event_flag(row, "near_focus_hole_probe_witness_satisfying")
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_dirty_whole_route": sum(
                event_flag(row, "near_focus_hole_probe_witness_dirty")
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_build_in_flight_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_build_in_flight"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_pending_gpu_apply_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_pending_gpu_apply"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_pending_gpu_queued_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_pending_gpu_queued"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_soft_defer_held_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_soft_defer_held"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_geometry_debt_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_geometry_debt"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_repairable_debt_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_repairable_debt"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_flow_ticket_whole_route": sum(
                event_flag(
                    row, "near_focus_hole_probe_witness_flow_ticket_valid"
                )
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_no_identified_owner_whole_route": sum(
                not query_witness_has_identified_owner(row)
                for row in probe_scan_miss_rows
            ),
            "near_focus_hole_probe_witness_state_scope": (
                "immediate state snapshot for the exact raw radius-query "
                "coordinate; owner status covers reported dirty, build, GPU, "
                "SoftDefer, publication-debt, and flow-ticket fields only"
            ),
            "near_focus_hole_probe_witness_fog_scope_model": (
                "classify raw miss witness using the nearest possible horizontal "
                "distance from anywhere in the focus chunk to the witness chunk "
                "AABB; beyond_fog proves the chunk lies outside the configured "
                "fog horizon, while intersects_fog is only a visibility candidate"
            ),
            "near_focus_hole_probe_miss_witness_beyond_fog_horizon_whole_route": sum(
                scope == "beyond_fog" for scope in probe_scan_fog_scopes
            ),
            "near_focus_hole_probe_miss_witness_intersects_fog_horizon_whole_route": sum(
                scope == "intersects_fog" for scope in probe_scan_fog_scopes
            ),
            "near_focus_hole_probe_miss_witness_fog_scope_unavailable_whole_route": sum(
                scope is None for scope in probe_scan_fog_scopes
            ),
            "visual_holes_enter_probe_miss_witness_beyond_fog_horizon": sum(
                scope == "beyond_fog" for scope in event_probe_fog_scopes
            ),
            "visual_holes_enter_probe_miss_witness_intersects_fog_horizon": sum(
                scope == "intersects_fog" for scope in event_probe_fog_scopes
            ),
            "visual_holes_enter_probe_miss_witness_fog_scope_unavailable": sum(
                scope is None for scope in event_probe_fog_scopes
            ),
            "near_focus_tracked_witness_lifecycle_events": len(
                tracked_witness_event_rows
            ),
            "near_focus_tracked_witness_resolved_before_fog_events": sum(
                row.get("kind") == "near_focus_witness_resolved_before_fog"
                for row in tracked_witness_event_rows
            ),
            "near_focus_tracked_witness_entered_fog_unready_events": sum(
                row.get("kind") == "near_focus_witness_entered_fog_unready"
                for row in tracked_witness_event_rows
            ),
            "near_focus_tracked_witness_resolved_after_fog_events": sum(
                row.get("kind") == "near_focus_witness_resolved_after_fog"
                for row in tracked_witness_event_rows
            ),
            "near_focus_tracked_witness_exited_fog_unready_events": sum(
                row.get("kind") == "near_focus_witness_exited_fog_unready"
                for row in tracked_witness_event_rows
            ),
            "near_focus_tracked_witness_event_scope": (
                "one exact radius-query witness followed across frames; fog is "
                "the configured distance horizon, not camera-frustum or pixel proof"
            ),
            "near_focus_hole_latched_periods": latched_hole_n,
            "near_focus_hole_proxy_drawable_periods": proxy_drawable_n,
            "near_focus_hole_proxy_satisfying_periods": proxy_satisfying_n,
            "near_focus_holes_period_semantics": (
                "one terminal frame sample per interval; transient rising edges "
                "are reported separately below"
            ),
            "visual_holes_enter_events_in_analysis_scope": len(hole_events),
            "visual_holes_enter_events_scope": (
                "frame-aligned rising edges with movement_speed > 2"
                if fly_hole_events
                else "all frame-aligned rising edges (no moving event rows)"
            ),
            "visual_holes_enter_events_semantics": (
                "mesh-coverage proxy events, not framebuffer evidence"
            ),
            "visual_holes_enter_probe_returned_miss": event_probe_returned_miss_n,
            "visual_holes_enter_probe_returned_clear": event_probe_returned_clear_n,
            "visual_holes_enter_probe_unavailable": event_probe_unavailable_n,
            "visual_holes_enter_probe_memo_hit": sum(
                event_flag(row, "near_focus_hole_probe_memo_hit")
                for row in hole_events
            ),
            "visual_holes_enter_probe_witness_valid": sum(
                event_flag(row, "near_focus_hole_probe_witness_valid")
                for row in hole_events
            ),
            "visual_holes_enter_probe_witness_matches_proxy": sum(
                event_probe_witness_matches_proxy(row) for row in hole_events
            ),
            "visual_holes_enter_probe_witness_differs_from_proxy": sum(
                event_flag(row, "near_focus_hole_probe_witness_valid")
                and not event_probe_witness_matches_proxy(row)
                for row in hole_events
            ),
            "visual_holes_enter_probe_miss_and_proxy_drawable": sum(
                event_flag(row, "near_focus_hole_probe_ran")
                and event_probe_result(row) == 1
                and event_flag(row, "focus_proxy_drawable_mesh")
                for row in hole_events
            ),
            "visual_holes_enter_probe_miss_and_proxy_satisfying": sum(
                event_flag(row, "near_focus_hole_probe_ran")
                and event_probe_result(row) == 1
                and event_flag(row, "focus_proxy_satisfying_mesh")
                for row in hole_events
            ),
            "visual_holes_enter_latched": sum(
                event_flag(row, "near_focus_holes_latched")
                for row in hole_events
            ),
            "visual_holes_enter_proxy_drawable": sum(
                event_flag(row, "focus_proxy_drawable_mesh")
                for row in hole_events
            ),
            "visual_holes_enter_proxy_satisfying": sum(
                event_flag(row, "focus_proxy_satisfying_mesh")
                for row in hole_events
            ),
            "visual_holes_enter_proxy_build_in_flight": sum(
                event_flag(row, "focus_proxy_build_in_flight")
                for row in hole_events
            ),
            "visual_holes_enter_proxy_pending_gpu_apply": sum(
                event_flag(row, "focus_proxy_pending_gpu_apply")
                for row in hole_events
            ),
            "visual_holes_enter_screen_ray_candidate_events": len(
                screen_ray_hole_events
            ),
            "visual_holes_enter_screen_ray_selection_state_known": len(
                screen_ray_selection_state_rows
            ),
            "visual_holes_enter_screen_ray_selection_drawable": sum(
                row.get("miss_screen_ray_selected_drawable") == 1
                for row in screen_ray_selection_state_rows
            ),
            "visual_holes_enter_screen_ray_selection_satisfying": sum(
                row.get("miss_screen_ray_selected_satisfying") == 1
                for row in screen_ray_selection_state_rows
            ),
            "visual_holes_enter_screen_ray_selection_repairable_geometry_debt": sum(
                row.get("miss_screen_ray_selected_repairable_geometry_debt") == 1
                for row in screen_ray_selection_state_rows
            ),
            "visual_holes_enter_screen_ray_selection_proxy_coordinate_match": len(
                screen_ray_selection_proxy_pairs
            ),
            "visual_holes_enter_screen_ray_selection_drawable_changed_before_snapshot": sum(
                row.get("miss_screen_ray_selected_drawable")
                != row.get("focus_proxy_drawable_mesh")
                for row in screen_ray_selection_proxy_pairs
            ),
            "visual_holes_enter_screen_ray_selection_satisfying_changed_before_snapshot": sum(
                row.get("miss_screen_ray_selected_satisfying")
                != row.get("focus_proxy_satisfying_mesh")
                for row in screen_ray_selection_proxy_pairs
            ),
            "visual_holes_enter_screen_ray_selection_repairable_debt_changed_before_snapshot": sum(
                row.get("miss_screen_ray_selected_repairable_geometry_debt")
                != row.get("focus_proxy_repairable_geometry_debt")
                for row in screen_ray_selection_proxy_pairs
            ),
            "visual_holes_enter_screen_ray_selection_state_scope": (
                "selection-time mesh/debt sample from the chosen screen-ray "
                "candidate; focus_proxy fields are sampled later in the same "
                "streaming refresh, joined by the exact miss coordinates"
            ),
            "visual_holes_enter_start_band_events": sum(
                -6.0 <= cx <= 6.0 for cx in event_focus_cx
            ),
            "visual_holes_enter_outside_start_band_events": sum(
                cx < -6.0 or cx > 6.0 for cx in event_focus_cx
            ),
            "visual_holes_enter_focus_cx_min": (
                min(event_focus_cx) if event_focus_cx else None
            ),
            "visual_holes_enter_focus_cx_max": (
                max(event_focus_cx) if event_focus_cx else None
            ),
            "visual_holes_enter_is_diagnostic_only": True,
            "dirty_dropped_per_period": dropped_per,
            "dirty_dropped_per_period_mean": (
                (sum(corridor_deltas) / float(len(corridor_deltas)))
                if corridor_deltas
                else None
            ),
            "dirty_dropped_metric": "period_delta_median",
            "dirty_dropped_is_not_correctness": True,
            "admit_denied_end": last_or_none("dirty_admit_denied"),
            "admit_coalesced_end": last_or_none("dirty_admit_coalesced"),
            "admit_admitted_end": last_or_none("dirty_admit_admitted"),
            "mid_fully_dark_stalled_med": median(stalled_xs),
            "ring_readiness_must_stay_off": True,
            "prefer_kick_not_sole_heal_dod": True,
            "operator_visual_required_for_merge_green": True,
        }
        fails: list[str] = []
        # A31 primary: whole-route periods with mesh holes > 0.
        if holes_gt0_whole > A24_SAFETY_STOP_LINE["near_focus_holes_periods_gt0_max"]:
            fails.append("near_focus_holes_periods_gt0")
        if dropped_per is None or float(dropped_per) > A24_SAFETY_STOP_LINE[
            "dirty_dropped_per_period_max"
        ]:
            fails.append("dirty_dropped_per_period_above_800")
        stalled_med = metrics["mid_fully_dark_stalled_med"]
        if stalled_med is not None and float(stalled_med) > A24_SAFETY_STOP_LINE[
            "mid_fully_dark_stalled_med_max"
        ]:
            # Diagnostic companion — recorded but does not alone fail A24 safety.
            metrics["mid_stalled_diagnostic_warn"] = True
        metrics["a24_safety_stop_line_pass"] = len(fails) == 0
        metrics["a24_safety_stop_line_fails"] = fails
        return metrics
    except Exception as exc:  # pragma: no cover
        return {
            "a24_safety_stop_line_pass": False,
            "a24_safety_stop_line_fails": [f"a24_safety_analyze_failed:{exc}"],
        }


def compute_west_route_coverage(perf_path: Path) -> dict:
    """Full-west product coverage: min focus_cx must reach ≤−3. Else UNTESTED.

    A31: COVERED is not a far-flight proof — also report world-block span and
    whether any FAR_DISTANCE_CHECKPOINTS_BLOCKS threshold was reached.
    """
    try:
        focus_cx: list[float] = []
        for line in perf_path.read_text(encoding="utf-8", errors="replace").splitlines():
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            if row.get("kind") != "period":
                continue
            try:
                if row.get("focus_cx") is not None:
                    focus_cx.append(float(row["focus_cx"]))
            except (TypeError, ValueError):
                continue
        if not focus_cx:
            return {
                "west_route_coverage": "UNTESTED",
                "focus_cx_min": None,
                "focus_cx_max": None,
                "west_route_coverage_reason": "no_period_focus_cx",
                "far_flight": False,
                "far_distance_blocks": None,
                "far_checkpoints_reached": [],
            }
        cx_min = min(focus_cx)
        cx_max = max(focus_cx)
        covered = cx_min <= WEST_COVERAGE_FOCUS_CX_MAX
        span_chunks = abs(cx_max - cx_min)
        distance_blocks = span_chunks * float(CHUNK_SIZE_BLOCKS)
        reached = [c for c in FAR_DISTANCE_CHECKPOINTS_BLOCKS if distance_blocks >= c]
        # Far only if we hit at least 2^13 blocks of focus travel.
        far = distance_blocks >= float(FAR_DISTANCE_CHECKPOINTS_BLOCKS[1])
        return {
            "west_route_coverage": "COVERED" if covered else "UNTESTED",
            "focus_cx_min": cx_min,
            "focus_cx_max": cx_max,
            "west_route_coverage_reason": (
                "reached_cx_le_minus3" if covered else "did_not_reach_cx_minus3"
            ),
            "west_covered_is_not_far_flight": True,
            "far_flight": far,
            "far_distance_blocks": distance_blocks,
            "far_checkpoints_reached": reached,
        }
    except Exception as exc:  # pragma: no cover
        return {
            "west_route_coverage": "UNTESTED",
            "focus_cx_min": None,
            "focus_cx_max": None,
            "west_route_coverage_reason": f"west_coverage_analyze_failed:{exc}",
            "far_flight": False,
            "far_distance_blocks": None,
            "far_checkpoints_reached": [],
        }


def compute_post_stop_convergence(result: dict) -> dict:
    """A31: post-stop gates from scorecard must participate in acceptance."""
    gates = result.get("gates") or {}
    metrics = result.get("metrics") or {}
    required = (
        "post_stop_missing_zero",
        "post_stop_effective_holes_zero",
        "post_stop_pending_falling",
        "post_stop_not_ready_falling",
        "post_stop_focus_dirty_falling",
    )
    fails: list[str] = []
    for k in required:
        if gates.get(k) is not True:
            fails.append(k)
    # A32 S2: when demand_stop_converged is present after stop, require true.
    dsc = metrics.get("demand_stop_converged")
    if dsc is None:
        dsc = metrics.get("post_stop_demand_stop_converged")
    if dsc is not None and not bool(dsc):
        fails.append("demand_stop_converged")
    return {
        "post_stop_convergence_pass": len(fails) == 0,
        "post_stop_convergence_fails": fails,
        "demand_stop_converged": dsc,
    }


def compute_empty_world_stop_line(result: dict) -> dict:
    """A34 P0: opaque_cmd_on_med==0 means empty terrain (creatures-only) — hard FAIL.

    Binding stop-line for product-174657 family; must not close AF todos when empty.
    opaque_on_min may be 0 early in the flight — diagnostic only, not a sole fail.
    """
    metrics = result.get("metrics") or {}
    fails: list[str] = []
    opaque_med = metrics.get("opaque_cmd_on_med")
    opaque_min = metrics.get("opaque_on_min")
    opaque_draw = metrics.get("opaque_draw_n_med")
    if opaque_med is None:
        opaque_med = metrics.get("opaque_cmd_on")
    if opaque_med is not None and float(opaque_med) <= 0.0:
        fails.append("opaque_cmd_on_med_eq_0")
    if opaque_draw is not None and float(opaque_draw) <= 0.0:
        fails.append("opaque_draw_n_med_eq_0")
    # If analyzer omitted med but min is present and zero across all periods —
    # treat as empty only when min is the sole opaque signal and == 0 with no med.
    if opaque_med is None and opaque_min is not None and float(opaque_min) <= 0.0:
        fails.append("opaque_on_min_eq_0_no_med")
    return {
        "empty_world_stop_line_pass": len(fails) == 0,
        "empty_world_stop_line_fails": fails,
        "opaque_cmd_on_med": opaque_med,
        "opaque_on_min": opaque_min,
        "opaque_draw_n_med": opaque_draw,
        "ring_readiness_must_stay_off": True,
    }


def compute_enter_dirty_residual_stop_line(result: dict) -> dict:
    """A35 R0/R1: MeshWarmup wall-timeout or soft settle with mesh_dirty residual.

    EnterLit mesh_dirty=0 can false-clear while WorldLoad MeshService dirty≫0.
    Binding FAIL when timeout stamp fires with residual>0.
    """
    metrics = result.get("metrics") or {}
    fails: list[str] = []
    timeout_dirty = metrics.get("mesh_warmup_timeout_dirty_residual")
    blocked = metrics.get("enter_soft_settle_blocked_dirty_residual")
    residual = metrics.get("enter_mesh_dirty_residual_n")
    if timeout_dirty is not None and int(timeout_dirty) != 0:
        fails.append("mesh_warmup_timeout_dirty_residual")
    if residual is not None and float(residual) > 0 and (
        (timeout_dirty is not None and int(timeout_dirty) != 0)
        or (blocked is not None and int(blocked) != 0)
    ):
        fails.append("enter_wall_timeout_mesh_dirty_residual")
    return {
        "enter_dirty_residual_stop_line_pass": len(fails) == 0,
        "enter_dirty_residual_stop_line_fails": fails,
        "mesh_warmup_timeout_dirty_residual": timeout_dirty,
        "enter_soft_settle_blocked_dirty_residual": blocked,
        "enter_mesh_dirty_residual_n": residual,
    }


def compute_a31_progress_snapshot(result: dict, a24: dict | None, west: dict | None) -> dict:
    """Compact progress fields for PR-to-PR comparison (A31)."""
    metrics = result.get("metrics") or {}
    gates = result.get("gates") or {}
    a24 = a24 or result.get("a24_safety_stop_line") or {}
    west = west or result.get("west_route_coverage") or {}
    post = compute_post_stop_convergence(result)
    return {
        "near_focus_holes_periods_gt0": a24.get("near_focus_holes_periods_gt0"),
        "visible_black_focus_n": metrics.get("visible_black_focus_n"),
        "dirty_dropped_per_period": a24.get("dirty_dropped_per_period"),
        "admit_denied_end": a24.get("admit_denied_end"),
        "admit_coalesced_end": a24.get("admit_coalesced_end"),
        "admit_admitted_end": a24.get("admit_admitted_end"),
        "post_stop_convergence_pass": post.get("post_stop_convergence_pass"),
        "post_stop_convergence_fails": post.get("post_stop_convergence_fails"),
        "post_stop_missing_zero": gates.get("post_stop_missing_zero"),
        "post_stop_effective_holes_zero": gates.get("post_stop_effective_holes_zero"),
        "demand_stop_converged": post.get("demand_stop_converged")
        if post.get("demand_stop_converged") is not None
        else metrics.get("demand_stop_converged")
        or metrics.get("post_stop_demand_stop_converged"),
        "fluid_map_related": metrics.get("dominant_spike_class")
        or metrics.get("dominant_heavy_spike_class"),
        "spike_max_wall_holes": metrics.get("spike_max_wall_holes"),
        "a24_safety_stop_line_pass": a24.get("a24_safety_stop_line_pass"),
        "eye_proxy_stop_line_pass": result.get("eye_proxy_stop_line_pass"),
        "eye_proxy_is_secondary_not_whole_route": True,
        "dual_lane_stop_line_pass": result.get("dual_lane_stop_line_pass"),
        "focus_cx_min": west.get("focus_cx_min")
        if isinstance(west, dict)
        else None,
        "focus_cx_max": west.get("focus_cx_max")
        if isinstance(west, dict)
        else None,
        "far_flight": west.get("far_flight") if isinstance(west, dict) else False,
        "far_distance_blocks": west.get("far_distance_blocks")
        if isinstance(west, dict)
        else None,
        "operator_visual": result.get("operator_visual", "UNTESTED"),
        "operator_visual_is_not_pixel_oracle": True,
        "empty_world_stop_line_pass": result.get("empty_world_stop_line_pass"),
        "enter_dirty_residual_stop_line_pass": result.get(
            "enter_dirty_residual_stop_line_pass"
        ),
        "opaque_cmd_on_med": metrics.get("opaque_cmd_on_med"),
        "opaque_on_min": metrics.get("opaque_on_min"),
    }


def compute_eye_proxy_stop_line(perf_path: Path) -> dict:
    """B4 thrash proxies on mid-corridor (not fly-only). Not adequacy / not pixels."""
    try:
        rows: list[dict] = []
        for line in perf_path.read_text(encoding="utf-8", errors="replace").splitlines():
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            if row.get("kind") == "period":
                rows.append(row)

        mid_third = (
            rows[len(rows) // 3 : (2 * len(rows)) // 3] if len(rows) >= 3 else rows
        )
        # Product mid-corridor is spatial focus_cx∈[2,5], not temporal mid_third.
        # Full-west fly (7→≤−3) shifts temporal mid past that band — search all periods.
        mid_focus: list[dict] = []
        for row in rows:
            try:
                cx = float(row.get("focus_cx") or 0)
            except (TypeError, ValueError):
                continue
            if 2.0 <= cx <= 5.0:
                mid_focus.append(row)
        fly: list[dict] = []
        for row in rows:
            try:
                if float(row.get("movement_speed") or 0) > 2.0:
                    fly.append(row)
            except (TypeError, ValueError):
                continue

        # Audit R10: do not silently PASS on mid_third/stop fallback as product coverage.
        coverage_status = "COVERED"
        if mid_focus:
            use = mid_focus
            segment = "mid_corridor"
            moving = [
                r
                for r in use
                if float(r.get("movement_speed") or 0) > 2.0
            ]
            if len(use) > 0 and len(moving) * 2 < len(use):
                coverage_status = "UNTESTED"
        elif mid_third:
            use = mid_third
            segment = "mid_third"
            coverage_status = "UNTESTED"
        else:
            use = fly if fly else rows
            segment = "fly_fallback"
            coverage_status = "UNTESTED"

        def values(key: str) -> list[float]:
            out: list[float] = []
            for row in use:
                try:
                    val = row.get(key)
                    if val is not None:
                        out.append(float(val))
                except (TypeError, ValueError):
                    continue
            return out

        def field_present(key: str) -> bool:
            return any(key in row and row.get(key) is not None for row in use)

        def median(xs: list[float]) -> float | None:
            if not xs:
                return None
            xs = sorted(xs)
            mid = len(xs) // 2
            if len(xs) % 2:
                return xs[mid]
            return (xs[mid - 1] + xs[mid]) / 2.0

        stale_xs = values("mesh_apply_stale_visual")
        if not stale_xs:
            stale_xs = values("mesh_apply_stale")
        # FramePerfMonitor emits an exact interval delta for this process-lifetime
        # counter. Use it directly; differencing averaged snapshots loses events
        # and makes the result depend on sample cadence. Older logs can fall back
        # to adjacent counter differences.
        stale_delta_xs = values("mesh_apply_stale_delta")
        stale_delta_source = "mesh_apply_stale_delta"
        if not stale_delta_xs:
            stale_delta_source = "adjacent_counter_difference"
            stale_delta_xs = [
                max(0.0, stale_xs[i] - stale_xs[i - 1])
                for i in range(1, len(stale_xs))
            ]

        hole_flags: list[float] = []
        for row in use:
            # N08: blink = missing-mesh holes only. unfinished_visual is SoftDefer/
            # render-ready census and oscillates mid without near_focus_holes.
            holes = float(row.get("near_focus_holes") or 0) > 0 or float(
                row.get("visual_holes") or 0
            ) > 0
            hole_flags.append(1.0 if holes else 0.0)
        blink_transitions = 0
        for i in range(1, len(hole_flags)):
            if hole_flags[i] != hole_flags[i - 1]:
                blink_transitions += 1
        blink_rate = (
            blink_transitions / max(1, len(hole_flags) - 1)
            if len(hole_flags) >= 2
            else 0.0
        )

        holes_xs = values("near_focus_holes")
        visual_holes_xs = values("visual_holes")
        reorder_xs = values("transparent_cmd_reorder_n")
        incomplete_xs = values("publication_incomplete_material_n")
        oom_xs = values("publication_oom_retain_n")
        stale_cumulative_med = median(stale_xs)
        holes_med = median(holes_xs)
        visual_holes_med = median(visual_holes_xs)
        delta_med = median(stale_delta_xs)
        reorder_med = median(reorder_xs)
        incomplete_med = median(incomplete_xs)
        oom_med = median(oom_xs)
        west = compute_west_route_coverage(perf_path)

        # Alias *_fly_* = mid values for one release (readers / old reports).
        metrics = {
            "source": "period_jsonl",
            "perf_path": str(perf_path),
            "eye_proxy_segment": segment,
            "eye_proxy_coverage": coverage_status,
            "eye_proxy_scope": "M335 spatial focus_cx[2,5], not temporal mid-flight",
            # Keep legacy keys for report readers, but document that these are
            # cumulative diagnostics and are no longer a quality gate.
            "mesh_apply_stale_visual_mid_med": stale_cumulative_med,
            "mesh_apply_stale_visual_fly_med": stale_cumulative_med,
            "mesh_apply_stale_visual_cumulative_mid_med": stale_cumulative_med,
            "mesh_apply_stale_visual_delta_med": delta_med,
            "mesh_apply_stale_visual_delta_source": stale_delta_source,
            "effective_holes_blink_rate": blink_rate,
            "transparent_cmd_reorder_mid_med": reorder_med,
            "transparent_cmd_reorder_fly_med": reorder_med,
            "near_focus_holes_mid_med": holes_med,
            "visual_holes_mid_med": visual_holes_med,
            "publication_incomplete_material_mid_med": incomplete_med,
            "publication_oom_retain_mid_med": oom_med,
            "rows_used": len(use),
            **west,
        }
        fails: list[str] = []
        # Fail-closed: missing required fields are UNTESTED, never PASS.
        if not field_present("near_focus_holes") and not field_present("visual_holes"):
            fails.append("missing_holes_fields_untested")
        if not field_present("publication_incomplete_material_n"):
            fails.append("missing_publication_incomplete_field_untested")
        if not stale_xs and not stale_delta_xs:
            fails.append("missing_stale_visual_field_untested")
        if delta_med is None or float(delta_med) > EYE_PROXY_STOP_LINE[
            "mesh_apply_stale_visual_delta_med_max"
        ]:
            fails.append("mesh_apply_stale_visual_delta_med_above_eye_proxy")
        if float(blink_rate) > EYE_PROXY_STOP_LINE["effective_holes_blink_rate_max"]:
            fails.append("effective_holes_blink_rate_above_eye_proxy")
        if reorder_med is not None and float(reorder_med) > EYE_PROXY_STOP_LINE[
            "transparent_cmd_reorder_mid_med_max"
        ]:
            fails.append("transparent_cmd_reorder_mid_med_above_eye_proxy")
        if incomplete_med is not None and float(incomplete_med) > EYE_PROXY_STOP_LINE[
            "publication_incomplete_material_mid_med_max"
        ]:
            fails.append("incomplete_material_mid_med_above_eye_proxy")
        # Absolute hole counts: persistent holes must FAIL even when blink_rate=0.
        if holes_med is not None and float(holes_med) > EYE_PROXY_STOP_LINE[
            "near_focus_holes_mid_med_max"
        ]:
            fails.append("near_focus_holes_mid_med_above_eye_proxy")
        if visual_holes_med is not None and float(visual_holes_med) > EYE_PROXY_STOP_LINE[
            "visual_holes_mid_med_max"
        ]:
            fails.append("visual_holes_mid_med_above_eye_proxy")
        # Holes telem = missing mesh only; stale apply activity without holes is
        # still worth reporting, but base it on per-period activity, not a
        # process-lifetime total.
        if (
            (holes_med is None or float(holes_med) == 0.0)
            and (visual_holes_med is None or float(visual_holes_med) == 0.0)
            and delta_med is not None
            and float(delta_med)
            > EYE_PROXY_STOP_LINE["mesh_apply_stale_visual_delta_med_max"]
        ):
            fails.append("stale_visual_activity_without_hole_counters")
        # Silent mid_third/fly_fallback must not look like a covered mid-corridor PASS.
        if segment in ("mid_third", "fly_fallback"):
            fails.append("eye_proxy_segment_coverage_untested")
        metrics["eye_proxy_stop_line_pass"] = len(fails) == 0
        metrics["eye_proxy_stop_line_fails"] = fails
        return metrics
    except Exception as exc:  # pragma: no cover
        return {
            "eye_proxy_stop_line_pass": False,
            "eye_proxy_stop_line_fails": [f"eye_proxy_analyze_failed:{exc}"],
            "eye_proxy_coverage": "UNTESTED",
            "west_route_coverage": "UNTESTED",
        }


_owned_flight_processes: dict[int, subprocess.Popen] = {}


def kill_cubatarium_orphans() -> int:
    """Clean up this runner's children without touching another game session.

    Keep Popen objects, not stale PID files: poll reaps an exited child before
    deciding whether its PID can still be targeted.
    """
    attempts = 0
    for pid, process in list(_owned_flight_processes.items()):
        if process.poll() is None:
            kill_process_tree(pid)
            attempts += 1
        else:
            _owned_flight_processes.pop(pid, None)
    return attempts


def exe_writable(timeout_sec: float = 5.0) -> bool:
    """True if bin/Cubatarium.exe can be replaced (not locked)."""
    exe = resolve_exe()
    if not exe.is_file():
        return True
    deadline = time.time() + timeout_sec
    while time.time() < deadline:
        try:
            with open(exe, "ab"):
                return True
        except OSError:
            time.sleep(0.25)
    return False


def preflight_cleanup() -> None:
    kill_cubatarium_orphans()
    time.sleep(0.3)
    kill_cubatarium_orphans()
    if not exe_writable(5.0):
        raise SystemExit(
            "FAIL: Cubatarium.exe is locked by another session — abort before build/sim"
        )


def kill_process_tree(pid: int) -> None:
    if sys.platform == "win32":
        subprocess.run(
            ["taskkill", "/F", "/T", "/PID", str(pid)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
    else:
        try:
            import os
            import signal

            os.killpg(os.getpgid(pid), signal.SIGKILL)
        except (ProcessLookupError, PermissionError, OSError):
            pass


def run_with_timeout(
    cmd: list[str], cwd: Path, timeout_sec: float, *, sample_resources: bool = True, audio_dir: Path | None = None
) -> tuple[int, dict]:
    """Run flight-sim while sampling host and app CPU/memory when psutil exists."""
    env = os.environ.copy()
    env.pop("CUBATARIUM_AUDIO_QA", None)
    if audio_dir is not None:
        env["CUBATARIUM_AUDIO_QA"] = str(audio_dir.resolve())
    proc = subprocess.Popen(cmd, cwd=str(cwd), env=env)
    _owned_flight_processes[proc.pid] = proc
    monitor = {
        "schema": "flight-runtime-resources.v1",
        "process_pid": proc.pid,
        "available": False,
        "disabled_by_user": not sample_resources,
        "sample_interval_sec": 1.0,
        "sample_count": 0,
        "logical_cpu_count": None,
        "samples": [],
    }
    psutil_module = None
    app_process = None
    if not sample_resources:
        monitor["unavailable_reason"] = "disabled_by_user"
    else:
        try:
            import psutil
        except ImportError as exc:
            monitor["unavailable_reason"] = type(exc).__name__
        else:
            psutil_module = psutil
            try:
                monitor["logical_cpu_count"] = psutil_module.cpu_count(logical=True) or 1
                app_process = psutil_module.Process(proc.pid)
                # Prime psutil's interval counters so the first recorded sample spans
                # the first second of the actual flight process.
                psutil_module.cpu_percent(interval=None)
                app_process.cpu_percent(interval=None)
                monitor["available"] = True
            except (OSError, psutil_module.Error) as exc:
                monitor["unavailable_reason"] = type(exc).__name__
                psutil_module = None
                app_process = None

    started_at = time.monotonic()
    deadline = started_at + max(0.0, timeout_sec)
    timed_out = False
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0.0:
            if proc.poll() is None:
                timed_out = True
            break
        try:
            proc.wait(
                timeout=min(1.0, remaining) if monitor["available"] else remaining
            )
            break
        except subprocess.TimeoutExpired:
            if psutil_module is None or app_process is None:
                continue
            try:
                host_cpu = float(psutil_module.cpu_percent(interval=None))
                app_cpu_one_core = float(app_process.cpu_percent(interval=None))
                app_memory = app_process.memory_info().rss
                app_threads = app_process.num_threads()
                memory = psutil_module.virtual_memory()
                cpu_count = max(1, int(monitor["logical_cpu_count"] or 1))
                monitor["samples"].append(
                    {
                        "elapsed_sec": round(time.monotonic() - started_at, 3),
                        "host_cpu_percent": host_cpu,
                        "app_cpu_one_core_percent": app_cpu_one_core,
                        "app_cpu_machine_percent": app_cpu_one_core / cpu_count,
                        "other_cpu_machine_percent_estimate": max(
                            0.0, host_cpu - app_cpu_one_core / cpu_count
                        ),
                        "app_rss_mb": app_memory / (1024.0 * 1024.0),
                        "app_threads": app_threads,
                        "system_available_memory_mb": memory.available
                        / (1024.0 * 1024.0),
                    }
                )
            except psutil_module.Error:
                # The app may exit between wait() timing out and this sample.
                pass

    if timed_out:
        print(
            f"WARN: flight-sim hung after {timeout_sec:.0f}s, killing pid={proc.pid}",
            flush=True,
        )
        kill_process_tree(proc.pid)
        kill_cubatarium_orphans()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()

    samples = monitor["samples"]
    monitor["sample_count"] = len(samples)
    for source_key, summary_key in (
        ("host_cpu_percent", "host_cpu_percent_summary"),
        ("app_cpu_machine_percent", "app_cpu_machine_percent_summary"),
        ("other_cpu_machine_percent_estimate", "other_cpu_machine_percent_estimate_summary"),
    ):
        values = sorted(float(sample[source_key]) for sample in samples)
        if values:
            p95_index = min(
                len(values) - 1, max(0, math.ceil(len(values) * 0.95) - 1)
            )
            monitor[summary_key] = {
                "median": values[len(values) // 2],
                "p95": values[p95_index],
                "max": values[-1],
            }
        else:
            monitor[summary_key] = None
    rss_values = [float(sample["app_rss_mb"]) for sample in samples]
    monitor["app_rss_mb_max"] = max(rss_values) if rss_values else None
    available_memory = [
        float(sample["system_available_memory_mb"]) for sample in samples
    ]
    monitor["system_available_memory_mb_min"] = (
        min(available_memory) if available_memory else None
    )
    monitor["timed_out"] = timed_out
    _owned_flight_processes.pop(proc.pid, None)
    return (124 if timed_out else int(proc.returncode or 0)), monitor


def append_phase_history(entry: dict) -> None:
    BIN.mkdir(parents=True, exist_ok=True)
    with PHASE_HISTORY.open("a", encoding="utf-8") as f:
        f.write(json.dumps(entry, ensure_ascii=False) + "\n")


def gates_pass_count(result: dict) -> int:
    g = result.get("gates") or {}
    return sum(1 for v in g.values() if v)


def gates_stop_pass_count(result: dict) -> int:
    g = result.get("gates_stop") or {}
    return sum(1 for v in g.values() if v)


def is_better(result: dict, best: dict | None) -> bool:
    """True only when cruise gates improve vs baseline (never on first 4/8 run)."""
    rc = gates_pass_count(result)
    rsc = gates_stop_pass_count(result)
    if rc < 6 or rsc < 4:
        return False
    if best is None:
        return result.get("pass", False)
    bc = gates_pass_count(best)
    if rc > bc:
        return True
    if rc < bc:
        return False
    rsc = gates_stop_pass_count(result)
    bsc = gates_stop_pass_count(best)
    if rsc > bsc:
        return True
    if rsc < bsc:
        return False
    rm = result.get("metrics") or {}
    bm = best.get("metrics") or {}
    rp = rm.get("pending_light_focus_med")
    bp = bm.get("pending_light_focus_med")
    if rp is not None and bp is not None and rp < bp - 4.0:
        return True
    rw = rm.get("wall_ms_med")
    bw = bm.get("wall_ms_med")
    if rw is not None and bw is not None and rw < bw - 2.0:
        return True
    return False


def annotate_report_hang(report: Path, hang_killed: bool, process_rc: int) -> None:
    """Backward-compatible wrapper; prefer annotate_report_run."""
    annotate_report_run(report, hang_killed, process_rc, perf_jsonl=None)


def annotate_report_run(
    report: Path,
    hang_killed: bool,
    process_rc: int,
    perf_jsonl: Path | None,
    info_log: Path | None = None,
) -> None:
    if not report.is_file():
        return
    if DIAG.is_file():
        import importlib.util

        spec = importlib.util.spec_from_file_location("flight_sim_diag", DIAG)
        if spec and spec.loader:
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            mod.annotate_report_run(
                report, process_rc, hang_killed, perf_jsonl, info_log
            )
            return
    annotate_report_hang_legacy(report, hang_killed, process_rc)


def annotate_report_hang_legacy(report: Path, hang_killed: bool, process_rc: int) -> None:
    if not report.is_file():
        return
    try:
        data = json.loads(report.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, OSError):
        return
    data["hang_killed"] = hang_killed
    data["process_rc"] = process_rc
    if hang_killed:
        data["pass"] = False
    report.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def resolve_process_timeout(requested: float, seconds: float, fly_stop: bool,
                            scenario: str | None) -> float:
    """Honor an explicit wall deadline; retain legacy grace for default runs."""
    if not math.isfinite(requested):
        raise ValueError("process timeout must be finite")
    if requested > 0:
        return requested
    timeout = seconds + 120.0
    if fly_stop and scenario != "fz-manual-plateau":
        timeout = max(timeout, 420.0)
    if scenario in ("break-stand", "visual-dig", "visual-blue", "idle-edit-smoke",
                    "ocean-cruise", "ocean-cruise-enter", "ocean-cruise-stress",
                    "ocean-cruise-short"):
        timeout = max(timeout, seconds + 180.0)
    return timeout


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--audio-check", type=Path, help="Record offline game audio in a new directory")
    ap.add_argument("--world", default="World_164")
    ap.add_argument(
        "--require-existing-world",
        action="store_true",
        help="fail unless this exact saved world exists and is loaded",
    )
    ap.add_argument("--seconds", type=float, default=45.0)
    ap.add_argument("--build", action="store_true")
    ap.add_argument("--no-fly", action="store_true")
    ap.add_argument("--strict-no-relocation", action="store_true",
                    help="disable native altitude resets and audit external position changes")
    ap.add_argument("--normal-shutdown", action="store_true",
                    help="exercise native desktop teardown and record resource retirement")
    ap.add_argument("--diagnostic-route", type=Path,
                    help="declarative native diagnostic bot waypoint route")
    ap.add_argument(
        "--no-hold-forward",
        action="store_true",
        help="arm the camera/teleport without pressing W; useful for static captures",
    )
    ap.add_argument(
        "--fly-stop",
        action="store_true",
        help="fly phase then release W for stop-recovery (AppRunner --fly-stop)",
    )
    ap.add_argument("--fly-phase-sec", type=float, default=50.0)
    ap.add_argument("--stop-phase-sec", type=float, default=50.0)
    ap.add_argument(
        "--reverse-course-after-sec",
        type=float,
        default=0.0,
        help="reverse autopilot heading after N seconds of flight, without teleport",
    )
    ap.add_argument(
        "--stop-after-blocked-sec",
        type=float,
        default=0.0,
        help="end the diagnostic flight after sustained collision/ground contact",
    )
    ap.add_argument(
        "--dive-phase-sec",
        type=float,
        default=0.0,
        help="after fly, before stop: pitch-down underwater (AppRunner --dive-phase)",
    )
    ap.add_argument(
        "--dive-pitch",
        type=float,
        default=-30.0,
        help="pitch degrees during dive phase (default -30)",
    )
    ap.add_argument("--idle-sec", type=float, default=8.0)
    ap.add_argument(
        "--warmup-sec",
        type=float,
        default=5.0,
        help="analyze skip of early periods (land-cruise raises to ≥20)",
    )
    ap.add_argument(
        "--sprint",
        action="store_true",
        help="hold sprint during fly (covers more chunks like manual)",
    )
    ap.add_argument(
        "--visible",
        action="store_true",
        help="show GLFW window (default hidden; GL context still exists hidden)",
    )
    ap.add_argument(
        "--resume",
        action="store_true",
        default=True,
        help="resume from save position (default; manual flight)",
    )
    ap.add_argument(
        "--teleport-cruise",
        action="store_true",
        help="teleport to fixed cruise start chunk (legacy auto west)",
    )
    ap.add_argument("--report", type=Path, default=BIN / "flight_sim_gate_report.json")
    ap.add_argument(
        "--artifact-root",
        type=Path,
        default=None,
        help="optional per-run root for app report, INFO/perf logs, and run artifacts",
    )
    metrics_group = ap.add_mutually_exclusive_group()
    metrics_group.add_argument(
        "--metrics",
        dest="metrics_enabled",
        action="store_true",
        help="enable FramePerf collection, perf JSONL output, host sampling, and metric gates",
    )
    metrics_group.add_argument(
        "--no-metrics",
        dest="metrics_enabled",
        action="store_false",
        help="disable FramePerf collection, perf JSONL output, and host sampling (default)",
    )
    ap.set_defaults(metrics_enabled=False)
    ap.add_argument(
        "--build-dir",
        type=Path,
        default=ROOT / "build" / ("desktop-msvc" if sys.platform == "win32" else "desktop-linux"),
    )
    ap.add_argument(
        "--update-best",
        action="store_true",
        help="copy report to west_best / stop_best when improved",
    )
    ap.add_argument(
        "--replay-manual",
        action="store_true",
        help="replay World_164 manual profile: resume save pos (no teleport), "
        "level pitch, hold-space altitude, fly-stop",
    )
    ap.add_argument(
        "--replay-manual-fly-heavy",
        action="store_true",
        help="replay-manual with fly-heavy timing: idle 20s, fly 120s, stop 30s "
        "(less stop share for mesh fly gates)",
    )
    ap.add_argument(
        "--segment-fly-only-analyze",
        action="store_true",
        help="pass --segment-fly-only to analyzer (ignore stop tail for fly medians)",
    )
    ap.add_argument(
        "--replay-edge",
        action="store_true",
        help="replay World_164 edge autofly route (-47,5): teleport-cruise + fly-stop",
    )
    ap.add_argument(
        "--land-cruise",
        action="store_true",
        help="inland land cruise (manual corridor ~-485,50): teleport + hold-space "
        "+ cruise-eye-y + fly-stop; analyze --manual-idle",
    )
    ap.add_argument(
        "--land-stand",
        action="store_true",
        help="inland land stand (manual 170154 forever-hole): short east fly then "
        "stop≥60s on one chunk; ARCH_D3_LAND miss_end/stale",
    )
    ap.add_argument(
        "--land-south",
        action="store_true",
        help="inland −Z stand (manual 190350): from (-483,54) yaw 270 short fly "
        "then stop≥60s; residual stale/void blacks east/north autofly miss",
    )
    ap.add_argument(
        "--land-south-short",
        action="store_true",
        help="manual 190350 mid-heal repro: same −Z corridor as land-south but "
        "stop≈10s (catches stale/void before long heal)",
    )
    ap.add_argument(
        "--cruise-cx",
        type=float,
        default=None,
        help="teleport cruise start chunk X (default: ocean -47 or land -485)",
    )
    ap.add_argument(
        "--cruise-cz",
        type=float,
        default=None,
        help="teleport cruise start chunk Z (default: ocean 5 or land 50)",
    )
    ap.add_argument(
        "--cruise-eye-y",
        type=float,
        default=None,
        help="absolute eye Y for land cruise (overrides sea+alt when set)",
    )
    ap.add_argument(
        "--product-start-position",
        nargs=3,
        type=float,
        metavar=("X", "Y", "Z"),
        default=(120.0, 56.0, 56.0),
        help="resume pin XYZ for product-174657 scenarios (default: 120 56 56)",
    )
    ap.add_argument(
        "--yaw",
        type=float,
        default=None,
        help="autopilot yaw degrees (default: exe 180 west)",
    )
    ap.add_argument(
        "--hold-space",
        action="store_true",
        help="hold Space while flying (climb / maintain altitude)",
    )
    ap.add_argument(
        "--level-forward",
        action="store_true",
        help="keep no-teleport flight horizontal while camera pitch controls the view",
    )
    ap.add_argument(
        "--min-alt-above-sea",
        type=float,
        default=None,
        help="AppRunner MinAltitudeAboveSea (ocean void telem needs ≤~12 so "
        "DarkFaceVoidNearN sphere 24m sees sea faces; default exe 28)",
    )
    ap.add_argument(
        "--pitch",
        type=float,
        default=None,
        help="autopilot pitch degrees (default: exe -2, replay-manual/land 0)",
    )
    ap.add_argument(
        "--process-timeout",
        type=float,
        default=0.0,
        help="max wall seconds for Cubatarium (0 = seconds + 120 grace)",
    )
    ap.add_argument(
        "--minimum-travel-blocks",
        type=float,
        default=0.0,
        help="fail analysis when focus travel is shorter than this distance",
    )
    ap.add_argument(
        "--phase-id",
        default="",
        help="optional label written to flight_sim_phase_history.jsonl",
    )
    ap.add_argument(
        "--skip-preflight",
        action="store_true",
        help="do not kill orphan Cubatarium before run (debug only)",
    )
    ap.add_argument(
        "--baseline-manual",
        default="",
        help="analyze --baseline-manual path for Era38 2x parity soft gate",
    )
    ap.add_argument(
        "--scenario",
        default="",
        choices=[
            "",
            "break-stand",
            "visual-blue",
            "visual-dig",
            "visual-flicker",
            "visual-edge",
            "land-cruise",
            "land-cruise-resume",
            "land-stand",
            "land-south",
            "land-south-short",
            "idle-clean",
            "idle-warm",
            "idle-edit-smoke",
            "fly-clean",
            "ocean-cruise",
            "ocean-cruise-enter",
            "ocean-cruise-stress",
            "ocean-cruise-short",
            "fz-validate",
            "fz-manual-parity",
            "fz-manual-plateau",
            "fz-manual-long",
            "fz-cold-enter",
            "fz-ne-frontier-stand",
            "fz-frontier-stand-resume",
            "fz-inring-cruise",
            "product-174657",
            "product-174657-dive",
            "product-174657-far",
        ],
        help="named scenario (... / product-174657 west G1 / dive / far distance stress)",
    )
    ap.add_argument("--break-phase-sec", type=float, default=20.0)
    ap.add_argument("--break-interval-sec", type=float, default=1.0)
    ap.add_argument("--yaw-sweep-sec", type=float, default=3.0)
    ap.add_argument(
        "--repeat",
        type=int,
        default=1,
        help="run scenario N times; write report, report_2..N, and report_agg.json",
    )
    args = ap.parse_args()
    if args.diagnostic_route:
        args.strict_no_relocation = True

    # Instrumented flight analysis is explicit; visible route runs default to
    # no FramePerf collection, perf disk output, or host-resource polling.
    metrics_enabled = args.metrics_enabled
    os.environ["CUBATARIUM_PERF_LOG"] = "1" if metrics_enabled else "0"
    artifact_root = args.artifact_root
    if artifact_root is not None:
        if not artifact_root.is_absolute():
            artifact_root = ROOT / artifact_root
        artifact_root.mkdir(parents=True, exist_ok=True)
        logs_dir = artifact_root / "logs"
        logs_dir.mkdir(parents=True, exist_ok=True)
        os.environ["CUBATARIUM_LOG_DIR"] = str(logs_dir)
        flight_report_path = artifact_root / "flight_sim_report.json"
    else:
        configured_logs = os.environ.get("CUBATARIUM_LOG_DIR", "").strip()
        logs_dir = Path(configured_logs) if configured_logs else BIN / "logs"
        if not logs_dir.is_absolute():
            logs_dir = BIN / logs_dir
        logs_dir = logs_dir.resolve()
        os.environ["CUBATARIUM_LOG_DIR"] = str(logs_dir)
        flight_report_path = BIN / "flight_sim_report.json"
    if os.environ.get("CUBA_FLIGHT_REQUIRE_EXISTING_WORLD", "").strip().lower() in (
        "1",
        "true",
        "yes",
        "on",
    ):
        args.require_existing_world = True

    if args.require_existing_world:
        requested_world_dir = BIN / "worlds" / args.world
        if not requested_world_dir.is_dir():
            raise SystemExit(
                "FAIL: --require-existing-world requested "
                f"{args.world!r}, but {requested_world_dir} does not exist"
            )
        if args.scenario in (
            "product-174657",
            "product-174657-dive",
            "product-174657-far",
        ) and not (requested_world_dir / "users.json").is_file():
            raise SystemExit(
                "FAIL: --require-existing-world needs users.json to pin the "
                f"product start position in {requested_world_dir}"
            )

    if args.scenario == "break-stand":
        args.world = args.world or "World_164"
        args.no_fly = True
        args.fly_stop = False
        args.resume = True
        args.teleport_cruise = False
        args.hold_space = False
        args.sprint = False
        if args.pitch is None:
            args.pitch = 55.0
        args.idle_sec = max(args.idle_sec, 8.0)
        min_break = args.idle_sec + args.break_phase_sec + 5.0
        if args.seconds < min_break:
            args.seconds = min_break

    if args.scenario == "visual-blue":
        # Resume near-sea World_164 focus; yaw sweep 0/90/180/270.
        args.world = args.world or "World_164"
        args.no_fly = True
        args.fly_stop = False
        args.resume = True
        args.teleport_cruise = False
        args.hold_space = False
        args.sprint = False
        if args.pitch is None:
            args.pitch = 0.0
        args.idle_sec = max(args.idle_sec, 5.0)
        min_blue = args.idle_sec + args.yaw_sweep_sec * 4.0 + 5.0
        if args.seconds < min_blue:
            args.seconds = min_blue

    if args.scenario == "visual-dig":
        args.world = args.world or "World_164"
        args.no_fly = True
        args.fly_stop = False
        args.resume = True
        args.teleport_cruise = False
        args.hold_space = False
        args.sprint = False
        if args.pitch is None:
            args.pitch = 55.0
        args.idle_sec = max(args.idle_sec, 8.0)
        args.break_phase_sec = max(args.break_phase_sec, 20.0)
        min_dig = args.idle_sec + args.break_phase_sec + 5.0
        if args.seconds < min_dig:
            args.seconds = min_dig

    if args.scenario == "visual-flicker":
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.teleport_cruise = True
        args.resume = False
        args.idle_sec = max(args.idle_sec, 8.0)
        args.fly_phase_sec = max(args.fly_phase_sec, 30.0)
        args.stop_phase_sec = max(args.stop_phase_sec, 20.0)

    if args.scenario == "visual-edge":
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.teleport_cruise = True
        args.resume = False
        args.idle_sec = max(args.idle_sec, 8.0)
        args.fly_phase_sec = max(args.fly_phase_sec, 45.0)
        args.stop_phase_sec = max(args.stop_phase_sec, 30.0)

    if args.scenario == "land-cruise":
        args.land_cruise = True
    if args.scenario == "land-cruise-resume":
        args.land_cruise_resume = True
    if args.scenario == "land-stand":
        args.land_stand = True
    if args.scenario == "land-south":
        args.land_south = True
    if args.scenario == "land-south-short":
        args.land_south_short = True

    if args.scenario == "idle-clean":
        # Clean idle perf: land −Z corridor, short fly, long stand (≥60s), no edit.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        if args.cruise_cx is None:
            args.cruise_cx = -483.0
        if args.cruise_cz is None:
            args.cruise_cz = 54.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 8.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 20.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 20.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 60.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 60.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.scenario == "idle-warm":
        # Debtful stand near manual focus (-482,72): longer fly accumulates remesh.
        args.world = args.world or "World_164"
        args.fly_stop = True
        if "--resume" in sys.argv:
            args.resume = True
            args.teleport_cruise = False
        else:
            args.resume = False
            args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            # South over land (same as land-cruise): yaw 270 gave opaque~4/blue.
            args.yaw = 90.0
        if args.cruise_cx is None:
            args.cruise_cx = -483.0
        if args.cruise_cz is None:
            args.cruise_cz = 54.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 8.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 40.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 40.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 60.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 60.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.scenario == "idle-edit-smoke":
        # Stand + forced dig pulse for control-lag / physics_block regression.
        args.world = args.world or "World_164"
        args.no_fly = True
        args.fly_stop = False
        args.resume = True
        args.teleport_cruise = False
        args.hold_space = False
        args.sprint = False
        if args.pitch is None:
            args.pitch = 55.0
        args.idle_sec = max(args.idle_sec, 15.0)
        args.break_phase_sec = max(args.break_phase_sec, 8.0)
        args.break_interval_sec = min(args.break_interval_sec, 1.0)
        # Idle → edit → post-edit stand (~30s) inside break window + tail.
        min_edit = args.idle_sec + args.break_phase_sec + 30.0 + 5.0
        if args.seconds < min_edit:
            args.seconds = min_edit
        args.warmup_sec = max(args.warmup_sec, 8.0)

    if args.scenario == "fly-clean":
        # Moving cruise stress: fly ≥40s; judge move-segment sync/wall, not stop.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        if args.cruise_cx is None:
            args.cruise_cx = -483.0
        if args.cruise_cz is None:
            args.cruise_cz = 54.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 8.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 40.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 40.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 20.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 15.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    def _apply_ocean_cruise_base():
        # Era31 void-debt parity: DarkFaceVoidNearN is a 24m sphere — sea+28 +
        # HoldSpace climb made autofly blind (void_max=0) while manual saw 774+.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.sprint = False
        args.hold_space = False
        if args.min_alt_above_sea is None:
            args.min_alt_above_sea = 10.0
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 180.0
        # Manual SoT corridor 122032/153653 (−550…−555, ~110), not (−525,100).
        if args.cruise_cx is None:
            args.cruise_cx = -550.0
        if args.cruise_cz is None:
            args.cruise_cz = 110.0

    if args.scenario == "ocean-cruise":
        # Ocean west cruise FillWater horizon heal stress (void/VB/fluid).
        # No cruise_eye_y — AppRunner sea+min_alt clamp.
        _apply_ocean_cruise_base()
        args.resume = False
        args.teleport_cruise = True
        args.idle_sec = max(args.idle_sec, 8.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 65.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 60.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 15.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 10.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.scenario == "ocean-cruise-enter":
        # Full enter path (no teleport) — reproduces manual residency buildup.
        _apply_ocean_cruise_base()
        args.resume = False
        args.teleport_cruise = False
        args.idle_sec = max(args.idle_sec, 45.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 65.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 60.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 15.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 10.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.scenario == "ocean-cruise-stress":
        # Cold teleport + short idle + sprint — void/holes parity with manual.
        # (Warm resume + idle≥12 + sea+28 hid void; OCEAN_CRUISE_STRESS DoD.)
        _apply_ocean_cruise_base()
        args.resume = False
        args.teleport_cruise = True
        args.sprint = True
        if "--idle-sec" not in sys.argv:
            args.idle_sec = 3.0
        else:
            args.idle_sec = max(args.idle_sec, 3.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 90.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 75.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 15.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 10.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        # Keep early void peak in fly segment (warmup 16 ate period 0–1).
        if "--warmup-sec" not in sys.argv:
            args.warmup_sec = 8.0
        else:
            args.warmup_sec = min(args.warmup_sec, 8.0)

    if args.scenario == "ocean-cruise-short":
        # Stop-debt snapshot (land_south_short lesson): shorter idle keeps void.
        _apply_ocean_cruise_base()
        args.resume = False
        args.teleport_cruise = True
        if "--idle-sec" not in sys.argv:
            args.idle_sec = 3.0
        else:
            args.idle_sec = max(args.idle_sec, 3.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 65.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 60.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 15.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 10.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.scenario in ("product-174657", "product-174657-dive", "product-174657-far"):
        # A36 S0 / A31 Gate 1: acceptance AF requires clean tree (override for local
        # experiments via CUBA_ALLOW_DIRTY_AF=1).
        allow_dirty = os.environ.get("CUBA_ALLOW_DIRTY_AF", "").strip().lower() in (
            "1",
            "true",
            "yes",
        )
        if not allow_dirty:
            try:
                from a21_run_manifest import _dirty_diff_hash

                dirty = _dirty_diff_hash()
                if dirty and dirty != "clean":
                    print(
                        f"FAIL: {args.scenario} requires dirty_diff_hash=clean "
                        f"(got {dirty[:12]}…); commit/stash or set "
                        "CUBA_ALLOW_DIRTY_AF=1",
                        file=sys.stderr,
                        flush=True,
                    )
                    return 2
            except Exception as exc:  # noqa: BLE001
                print(
                    f"WARN: could not verify dirty_diff_hash ({exc})",
                    flush=True,
                )
        # G1 product gate proxy: west 174657-class (yaw 180), not north replay-manual.
        # See bin/suite_reports/g1_a10_relight/autofly_vs_manual_diff.md
        # Pin resume locus to spawn-near (7,3) — drifted saves start mid-west and
        # under-stress (fog_rd collapse → false VB PASS). Match manual 080455
        # distance (~10 chunks west), not fly-heavy 120s to ocean.
        # product-174657-dive: same base + dive phase + underwater stop (SoT 210431).
        # product-174657-far: A31 distance stress — longer fly, still no-teleport.
        dive_scenario = args.scenario == "product-174657-dive"
        far_scenario = args.scenario == "product-174657-far"
        if not args.visible:
            if os.environ.get("CUBA_FLIGHT_REQUIRE_VISIBLE", "").strip() in (
                "1",
                "true",
                "TRUE",
                "yes",
                "YES",
            ):
                print(
                    f"FAIL: {args.scenario} requires --visible "
                    "(CUBA_FLIGHT_REQUIRE_VISIBLE=1)",
                    file=sys.stderr,
                    flush=True,
                )
                return 2
            print(
                f"WARN: {args.scenario} without --visible uses hidden GLFW; "
                "operator cannot eye the flight. Pass --visible for honest gates.",
                flush=True,
            )
        args.replay_manual = True
        args.replay_manual_fly_heavy = False
        if args.yaw is None:
            args.yaw = 180.0
        if not (args.phase_id or "").strip():
            if dive_scenario:
                args.phase_id = "product_174657_dive_v1"
            elif far_scenario:
                args.phase_id = "product_174657_far_v1"
            else:
                args.phase_id = "product_174657_proxy_v3"
        if args.teleport_cruise:
            print(
                f"WARN: {args.scenario} forces --no-teleport-cruise "
                "(west 174657-class resume proxy)",
                flush=True,
            )
            args.teleport_cruise = False
        if "--idle-sec" not in sys.argv:
            args.idle_sec = 15.0
        if "--fly-phase-sec" not in sys.argv:
            # Far: longer west cruise to stress distance (still no teleport).
            args.fly_phase_sec = 180.0 if far_scenario else 55.0
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 12.0 if dive_scenario else 20.0
        if dive_scenario and "--dive-phase-sec" not in sys.argv:
            args.dive_phase_sec = 12.0
        if dive_scenario and "--dive-pitch" not in sys.argv:
            args.dive_pitch = -30.0
        if far_scenario:
            # Keep longer fly from above; do not flip into generic fly-heavy bumps.
            args.replay_manual_fly_heavy = False
            if "--stop-after-blocked-sec" not in sys.argv:
                # A far route that has hit a persistent obstacle is no longer
                # measuring distance streaming. Stop early and preserve its
                # report instead of spending the remaining flight budget idle.
                args.stop_after_blocked_sec = 8.0
            # At normal speed (scale 1), 300s covered only 1696 blocks. The
            # far acceptance checkpoint is 8192 blocks; use a 30-minute default
            # with margin, without artificially accelerating camera movement.
            if "--fly-phase-sec" not in sys.argv:
                args.fly_phase_sec = max(args.fly_phase_sec, 1800.0)
            far_scale = os.environ.get("CUBA_FLIGHT_MOVE_SPEED_SCALE", "").strip()
            if not far_scale:
                # Keep visible diagnostic flights at normal camera speed. Far
                # distance must come from a longer run, not an artificial speed
                # multiplier that masks streaming/collision behavior.
                os.environ["CUBA_FLIGHT_MOVE_SPEED_SCALE"] = "1"
            # Far runs need headroom beyond default 600s soft_force timeout.
            if args.process_timeout <= 0.0:
                args.process_timeout = 900.0
        args.seconds = max(
            args.seconds,
            args.idle_sec
            + args.fly_phase_sec
            + args.dive_phase_sec
            + args.stop_phase_sec
            + 5.0,
        )
        if far_scenario:
            # args.seconds now includes the selected fly/stop phases. Apply
            # the wall-time grace after that expansion, or long explicit
            # far-flight phases are still cut off at the 900s base timeout.
            args.process_timeout = max(
                float(args.process_timeout),
                float(args.seconds) + 300.0,
            )
        # Focus (7,3) ≈ world (120, y, 56); pin eye Y to manual 122212/100645 (~56).
        users = BIN / "worlds" / args.world / "users.json"
        args._product174657_users_restore = None  # type: ignore[attr-defined]
        args._product174657_users_sha256_before = None  # type: ignore[attr-defined]
        if users.is_file():
            try:
                original_users = users.read_bytes()
                args._product174657_users_sha256_before = hashlib.sha256(
                    original_users
                ).hexdigest()  # type: ignore[attr-defined]
                data = json.loads(original_users.decode("utf-8"))
                user = data.get("Username") or data
                start_position = list(args.product_start_position)
                user["position"] = start_position
                user["yaw"] = 180.0
                user["pitch"] = 0.0
                pinned_users = json.dumps(data, indent=4) + "\n"
                users.write_text(pinned_users, encoding="utf-8")
                args._product174657_users_restore = (  # type: ignore[attr-defined]
                    users,
                    original_users,
                    pinned_users,
                )
                print(
                    f"INFO: {args.scenario} pinned {args.world} locus to "
                    f"{start_position} yaw180",
                    flush=True,
                )
            except (OSError, json.JSONDecodeError, TypeError, ValueError) as exc:
                print(f"WARN: {args.scenario} locus pin failed: {exc}", flush=True)
        # Fog pull-in collapses RD and masks west VB/missing (manual keeps fog~3–4).
        # Default AF pin OFF for dual-lane; sysreset / honest latch needs fog ON
        # (CUBA_FLIGHT_FOG_ON=1).
        cfg_path = BIN / "config.json"
        args._product174657_cfg_restore = None  # type: ignore[attr-defined]
        args._product174657_config_sha256_before = None  # type: ignore[attr-defined]
        args._product174657_config_sha256_effective = None  # type: ignore[attr-defined]
        args._product174657_light_settings = None  # type: ignore[attr-defined]
        force_fog_on = os.environ.get("CUBA_FLIGHT_FOG_ON", "").strip().lower() in (
            "1",
            "true",
            "yes",
            "on",
        )
        if cfg_path.is_file():
            try:
                original_config_bytes = cfg_path.read_bytes()
                args._product174657_config_sha256_before = hashlib.sha256(
                    original_config_bytes
                ).hexdigest()  # type: ignore[attr-defined]
                cfg = json.loads(original_config_bytes.decode("utf-8"))
                render = cfg.setdefault("render", {})
                prev_fog = render.get("fog_pull_in_enabled", True)
                args._product174657_cfg_restore = (cfg_path, prev_fog)  # type: ignore[attr-defined]
                if force_fog_on:
                    if prev_fog is not True:
                        render["fog_pull_in_enabled"] = True
                        cfg_path.write_text(
                            json.dumps(cfg, indent=4) + "\n", encoding="utf-8"
                        )
                    print(
                        f"INFO: {args.scenario} CUBA_FLIGHT_FOG_ON=1 -> "
                        f"fog_pull_in_enabled=true (was {prev_fog})",
                        flush=True,
                    )
                elif prev_fog is not False:
                    render["fog_pull_in_enabled"] = False
                    cfg_path.write_text(
                        json.dumps(cfg, indent=4) + "\n", encoding="utf-8"
                    )
                    print(
                        f"INFO: {args.scenario} set render.fog_pull_in_enabled=false "
                        f"(was {prev_fog})",
                        flush=True,
                    )
                effective_config_bytes = cfg_path.read_bytes()
                args._product174657_config_sha256_effective = hashlib.sha256(
                    effective_config_bytes
                ).hexdigest()  # type: ignore[attr-defined]
                args._product174657_light_settings = {  # type: ignore[attr-defined]
                    "render_distance_chunks": cfg.get("render_distance_chunks"),
                    "adaptive_render_distance": render.get(
                        "adaptive_render_distance"
                    ),
                    "fog_pull_in_enabled": render.get("fog_pull_in_enabled"),
                    "fog_rd_min": render.get("fog_rd_min"),
                    "distance_fog_start_ratio": render.get(
                        "distance_fog_start_ratio"
                    ),
                    "lighting_mode": render.get("lighting_mode"),
                }
            except (OSError, json.JSONDecodeError, TypeError, ValueError) as exc:
                print(f"WARN: {args.scenario} fog pin failed: {exc}", flush=True)

    if args.replay_manual_fly_heavy:
        args.replay_manual = True

    if args.replay_manual:
        # The historical replay profile defaults to World_164 through argparse,
        # but product diagnostics may explicitly select an isolated world.
        # Preserve that selection so cold-world runs cannot silently use the
        # warm baseline's users, chunks, and persistence cache.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = True
        # Resume save focus (manual 190126 / 192816 ~-484) — do NOT teleport to (-47,5).
        # --cruise-cx is ignored without teleport (AppRunner); pin requires land save.
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        # Default north (+Z) smoke; product-174657 sets yaw 180 (west) before this.
        if args.yaw is None:
            args.yaw = 90.0
        if args.scenario in (
            "product-174657",
            "product-174657-dive",
            "product-174657-far",
        ):
            # Eye-level west parity with manual 122212/100645.
            # HoldSpace climb made autofly Y ~76→300 and collapsed fog_rd/miss
            # class (same lesson as ocean-cruise HoldSpace blindness).
            # Without Space, free-move at y≈50 sticks in terrain (cold 124719:
            # focus stayed (7,3)). CruiseEyeY unlocks land-eye floor
            # (terrain+12 each frame, floor=CruiseEyeY, ceil=CruiseEyeY+16)
            # without Space climb or Y ratchet into altitude-blind.
            # Dive scenario: CruiseEyeY still used during fly; AppRunner disables
            # clamp during --dive-phase so pitch-down can reach underwater stop.
            args.hold_space = False
            if args.min_alt_above_sea is None:
                args.min_alt_above_sea = 0.0
            if args.cruise_eye_y is None:
                args.cruise_eye_y = 56.0
            if args.pitch is None:
                args.pitch = 0.0
            # Timings already set above (idle15/fly55|180/stop…); do not bump to
            # north smoke 45/90/90 or fly-heavy 20/120/30.
            pass
        elif args.replay_manual_fly_heavy:
            args.idle_sec = max(args.idle_sec, 20.0)
            args.fly_phase_sec = max(args.fly_phase_sec, 120.0)
            args.stop_phase_sec = max(args.stop_phase_sec, 30.0)
        else:
            args.idle_sec = max(args.idle_sec, 45.0)
            # Argparse default fly-phase=50 is too short at ~3 FPS (travel<3 → exit 1).
            if "--fly-phase-sec" not in sys.argv:
                args.fly_phase_sec = 90.0
            else:
                args.fly_phase_sec = max(args.fly_phase_sec, 45.0)
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)

    if args.land_cruise:
        # Inland corridor matching manual 084551…142306 (not ocean -47,5).
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            # South over land (L2): opaque_med~700. West (180) at eye-y 96
            # often sparse/blue_screen (L1/L3/L4 opaque_med~2–4).
            args.yaw = 90.0
        if args.cruise_cx is None:
            args.cruise_cx = -485.0
        if args.cruise_cz is None:
            args.cruise_cz = 50.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 8.0)
        args.fly_phase_sec = max(args.fly_phase_sec, 45.0)
        args.stop_phase_sec = max(args.stop_phase_sec, 45.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        # Skip cold-spawn miss in analyze (land_fix_P1e: miss=1 for ~12s at
        # teleport). Do not raise idle — longer idle raised wall/dirty (P1f).
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if getattr(args, "land_cruise_resume", False):
        # Era38 B1: gate of record — World_174 resume, no teleport, stand-before-fly.
        # Do NOT default cruise_eye_y (keep save height unless CLI set --cruise-eye-y).
        args.world = args.world or "World_174"
        args.fly_stop = True
        args.resume = True
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 90.0
        # Optional corridor hints only (no teleport); unused when teleport=False.
        if args.cruise_cx is None:
            args.cruise_cx = 2.0
        if args.cruise_cz is None:
            args.cruise_cz = -10.0
        args.idle_sec = max(args.idle_sec, 15.0)
        args.fly_phase_sec = max(args.fly_phase_sec, 45.0)
        args.stop_phase_sec = max(args.stop_phase_sec, 45.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.land_stand:
        # Forever-hole repro (manual 170154): short east fly then stand ≥60s.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            # East (−491→−484 in manual 170154).
            args.yaw = 0.0
        if args.cruise_cx is None:
            args.cruise_cx = -485.0
        if args.cruise_cz is None:
            args.cruise_cz = 50.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 8.0)
        args.fly_phase_sec = max(args.fly_phase_sec, 20.0)
        args.stop_phase_sec = max(args.stop_phase_sec, 60.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.land_south or args.land_south_short:
        # Manual 190350: (−483,54)→(−485,47) (−Z). Autofly yaw 90 = +Z (L2
        # "south"); yaw 270 = −Z to match that corridor / residual blacks.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        if args.cruise_cx is None:
            args.cruise_cx = -483.0
        if args.cruise_cz is None:
            args.cruise_cz = 54.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 8.0)
        # Argparse default fly-phase=50 stretches past the manual stand chunk;
        # keep short unless user overrode --fly-phase-sec.
        if "--fly-phase-sec" not in sys.argv:
            # short: ≥25s so chunks_traveled≥3 (fly20 sometimes only 2).
            args.fly_phase_sec = 25.0 if args.land_south_short else 20.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 20.0)
        if args.land_south_short:
            # Mid-heal snapshot (~manual 190350 ~8s stop). Shorter idle so
            # emerge/void debt still visible at stop (teleport+idle8 was too clean).
            if "--idle-sec" not in sys.argv:
                args.idle_sec = 3.0
            if "--stop-phase-sec" not in sys.argv:
                args.stop_phase_sec = 10.0
            else:
                args.stop_phase_sec = max(args.stop_phase_sec, 10.0)
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 60.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 16.0)

    if args.scenario == "fz-validate":
        # FZ2.2 manual parity: land-south corridor, extended fly+stop (~195s).
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        if args.cruise_cx is None:
            args.cruise_cx = -483.0
        if args.cruise_cz is None:
            args.cruise_cz = 54.0
        if args.cruise_eye_y is None:
            args.cruise_eye_y = 96.0
        args.idle_sec = max(args.idle_sec, 15.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 90.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 90.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 90.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-manual-parity":
        # FZ2.3 DoD: resume save, NO teleport — mimics manual land-south FZ flights.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = True
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        args.idle_sec = max(args.idle_sec, 45.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 90.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 90.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 90.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-manual-plateau":
        # FZ2.4 DoD: resume no-teleport; stop before steady drain masks PL plateau.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = True
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        args.idle_sec = max(args.idle_sec, 45.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 45.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 45.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 15.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 15.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-manual-long":
        # FZ2.4 C8 proxy: resume no-teleport; long fly+stop for drain + steady gates.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = True
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        args.idle_sec = max(args.idle_sec, 45.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 480.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 480.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 120.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 120.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-cold-enter":
        # FZ2.3 PL enter stress: cold load, NO teleport (ocean-cruise-enter model).
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        args.idle_sec = max(args.idle_sec, 45.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 90.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 90.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 90.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-ne-frontier-stand":
        # P14 SoftDefer thrash repro: World_164 cold spawn ~(118,86) (manual
        # 205739 stand locus, keep=169). fly_phase=0 + long stop — any NE fly
        # walks into ocean (keep~49) and invalidates SoftDefer standstill gates.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 270.0
        if "--idle-sec" not in sys.argv:
            args.idle_sec = 30.0
        else:
            args.idle_sec = max(args.idle_sec, 15.0)
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 0.0
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 120.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-frontier-stand-resume":
        # Isolate SoftDefer standstill: resume save should already be near
        # dense frontier (~118,86); short/no fly + long stop. Operator places
        # save or chains after fz-ne-frontier-stand.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = True
        args.teleport_cruise = False
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 10.0
        if "--idle-sec" not in sys.argv:
            args.idle_sec = 15.0
        if "--fly-phase-sec" not in sys.argv:
            args.fly_phase_sec = 10.0
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 90.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.scenario == "fz-inring-cruise":
        # P16 in-ring holes vs manual 221516 corridor (118,86)->(-31,58).
        # Cold World_164 save drifts after manuals; pin SoT locus via teleport.
        # Engine yaw: 180=west (-X), 270=south (-Z) — south from (-31,58) hits
        # ocean keep~49 (abort). Keep med must stay >=160 for hole audit.
        args.world = args.world or "World_164"
        args.fly_stop = True
        args.resume = False
        args.teleport_cruise = True
        if args.cruise_cx is None:
            args.cruise_cx = 118.0
        if args.cruise_cz is None:
            args.cruise_cz = 86.0
        args.sprint = False
        args.hold_space = True
        if args.pitch is None:
            args.pitch = 0.0
        if args.yaw is None:
            args.yaw = 180.0
        if "--idle-sec" not in sys.argv:
            args.idle_sec = 15.0
        else:
            args.idle_sec = max(args.idle_sec, 10.0)
        if "--fly-phase-sec" not in sys.argv:
            # Keep land corridor: 60s west from (118,86) often exits keep→49.
            args.fly_phase_sec = 35.0
        else:
            args.fly_phase_sec = max(args.fly_phase_sec, 20.0)
        if "--stop-phase-sec" not in sys.argv:
            args.stop_phase_sec = 120.0
        else:
            args.stop_phase_sec = max(args.stop_phase_sec, 90.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )
        args.warmup_sec = max(args.warmup_sec, 20.0)

    if args.replay_edge:
        args.world = "World_164"
        args.fly_stop = True
        args.teleport_cruise = True
        args.resume = False
        args.sprint = False
        args.hold_space = False
        if args.pitch is None:
            args.pitch = -2.0
        args.idle_sec = max(args.idle_sec, 8.0)
        args.fly_phase_sec = max(args.fly_phase_sec, 45.0)
        args.stop_phase_sec = max(args.stop_phase_sec, 60.0)
        args.seconds = max(
            args.seconds,
            args.idle_sec + args.fly_phase_sec + args.stop_phase_sec + 5.0,
        )

    phase_id = (args.phase_id or "").strip()
    if phase_id.startswith("mesh-") and args.teleport_cruise:
        raise SystemExit(
            "FAIL: teleport_cruise=true forbidden for mesh-* phase-id "
            f"({phase_id!r}); use no-teleport replay-manual harness"
        )
    if args.scenario == "product-174657" and args.teleport_cruise:
        raise SystemExit(
            "FAIL: teleport_cruise=true forbidden for product-174657 "
            "(west 174657-class resume proxy; use --no-teleport-cruise)"
        )

    # Phase 5.5 / 5.6 / 5.7: no-teleport gate; land-stand is teleport smoke only.
    report_name = str(args.report).replace("\\", "/").lower()
    phase55_gate = phase_id.startswith("phase55") or "/phase55_" in report_name
    phase56_gate = phase_id.startswith("phase56") or "/phase56_" in report_name
    phase57_gate = phase_id.startswith("phase57") or "/phase57_" in report_name
    phase_no_teleport_gate = phase55_gate or phase56_gate or phase57_gate
    if args.land_stand:
        print(
            "WARN: --land-stand forces teleport_cruise=True; "
            "not a Phase55/56/57 / mesh no-teleport gate",
            flush=True,
        )
    if phase_no_teleport_gate and args.teleport_cruise:
        gate_name = (
            "Phase57" if phase57_gate else ("Phase56" if phase56_gate else "Phase55")
        )
        raise SystemExit(
            f"FAIL: teleport_cruise=true forbidden for {gate_name} gate "
            f"(phase_id={phase_id!r} report={args.report}); "
            "use --replay-manual[-fly-heavy] or --scenario fz-cold-enter"
        )
    if phase_no_teleport_gate and args.land_stand:
        gate_name = (
            "Phase57" if phase57_gate else ("Phase56" if phase56_gate else "Phase55")
        )
        raise SystemExit(
            f"FAIL: --land-stand forbidden for {gate_name} gate "
            "(teleport smoke only; use no-teleport replay-manual)"
        )

    # Phase55/56 / soft_force@150s: bump default timeout when operator left 0.
    phase55_need_timeout = phase_no_teleport_gate or args.replay_manual or (
        args.scenario in ("fz-cold-enter", "fz-manual-parity", "fz-manual-long")
    )
    if phase55_need_timeout and args.process_timeout <= 0.0:
        args.process_timeout = 600.0
        print(
            "INFO: process-timeout defaulted to 600s "
            "(soft_force@150s + fly/stop; Phase55/56/57 / replay-manual / fz-cold-enter)",
            flush=True,
        )

    if not args.skip_preflight:
        print("preflight: checking Release executable and owned child processes", flush=True)
        preflight_cleanup()

    if args.build:
        # MSVC multi-config: Debug lands under build/*/Debug; flight-sim runs
        # bin/Cubatarium.exe which is Release/RelWithDebInfo RUNTIME_OUTPUT.
        cmd = [
            "cmake",
            "--build",
            str(args.build_dir),
            "--config",
            "Release",
            "--parallel",
            "8",
            "--target",
            "Cubatarium",
        ]
        print("building:", " ".join(cmd), flush=True)
        if not args.skip_preflight:
            preflight_cleanup()
        rc = subprocess.call(cmd)
        if rc != 0:
            return rc

    if not EXE.is_file():
        print(
            f"FAIL: missing Release {EXE} (Debug AF forbidden; "
            "cmake --build --config Release --target Cubatarium)",
            file=sys.stderr,
        )
        return 2

    if args.fly_stop:
        min_sec = (
            args.idle_sec
            + args.fly_phase_sec
            + args.dive_phase_sec
            + args.stop_phase_sec
            + 5.0
        )
        if args.seconds < min_sec:
            args.seconds = min_sec

    repeats = max(1, int(args.repeat or 1))
    base_report = args.report
    last_rc = 0
    run_reports: list[Path] = []

    for rep in range(1, repeats + 1):
        user_restore = getattr(args, "_product174657_users_restore", None)
        if user_restore:
            users_path, _original_users, pinned_users = user_restore
            try:
                # App shutdown persists the flight endpoint to users.json.
                # Re-pin before every repeat so each route starts identically.
                users_path.write_text(pinned_users, encoding="utf-8")
            except OSError as exc:
                print(
                    f"WARN: product-174657 user locus repin failed: {exc}",
                    flush=True,
                )
        if repeats > 1:
            if rep == 1:
                report_path = base_report
            else:
                stem = base_report.stem
                report_path = base_report.with_name(f"{stem}_{rep}{base_report.suffix}")
            args.report = report_path
            print(f"=== repeat {rep}/{repeats} → {report_path} ===", flush=True)
        else:
            report_path = base_report

        t0 = time.time()
        from a21_run_manifest import capture_source_identity

        run_source_identity = capture_source_identity()
        if not args.skip_preflight:
            kill_cubatarium_orphans()

        # A37 H0: stamp warm periods before spawn so FramePerfMonitor sees env.
        warm_protocol = os.environ.get("CUBA_WARM_PROTOCOL", "").strip()
        if float(getattr(args, "warmup_sec", 0) or 0) > 0 and (
            warm_protocol
            or "warm" in str(getattr(args, "report", "")).lower()
        ):
            os.environ.setdefault("CUBA_WARM_PROTOCOL", warm_protocol or "warmup_sec_stamp")
            os.environ["CUBA_FLIGHT_WARM"] = "1"

        sim_cmd = [
            str(resolve_exe()),
            "--flight-sim",
            "--world",
            args.world,
            "--seconds",
            str(args.seconds),
            "--report",
            str(flight_report_path),
        ]
        if args.strict_no_relocation:
            sim_cmd.append("--strict-no-relocation")
        if args.normal_shutdown or args.audio_check is not None:
            sim_cmd.append("--normal-shutdown")
        if args.diagnostic_route:
            sim_cmd.extend(["--diagnostic-route", str(args.diagnostic_route.resolve())])
        break_scenarios = ("break-stand", "visual-dig", "idle-edit-smoke")
        if args.scenario in break_scenarios:
            sim_cmd.append("--break-stand")
            sim_cmd.extend(["--break-phase", str(args.break_phase_sec)])
            sim_cmd.extend(["--break-interval", str(args.break_interval_sec)])
            sim_cmd.append("--no-fly")
            sim_cmd.append("--no-hold-forward")
        elif args.scenario == "visual-blue":
            sim_cmd.append("--yaw-sweep")
            sim_cmd.extend(["--yaw-sweep-sec", str(args.yaw_sweep_sec)])
            sim_cmd.append("--no-fly")
            sim_cmd.append("--no-hold-forward")
        elif args.no_fly:
            sim_cmd.append("--no-fly")
            sim_cmd.append("--no-hold-forward")
        elif args.no_hold_forward:
            sim_cmd.extend(["--fly", "--no-hold-forward"])
        else:
            sim_cmd.extend(["--fly", "--hold-forward"])
        if args.fly_stop and args.scenario not in (
            "break-stand",
            "visual-dig",
            "visual-blue",
            "idle-edit-smoke",
        ):
            sim_cmd.append("--fly-stop")
            sim_cmd.extend(["--fly-phase", str(args.fly_phase_sec)])
            sim_cmd.extend(["--stop-phase", str(args.stop_phase_sec)])
            if args.reverse_course_after_sec > 0.0:
                sim_cmd.extend(
                    ["--reverse-course-after", str(args.reverse_course_after_sec)]
                )
            if args.stop_after_blocked_sec > 0.0:
                sim_cmd.extend(
                    ["--stop-after-blocked", str(args.stop_after_blocked_sec)]
                )
            if args.dive_phase_sec > 0.0:
                sim_cmd.extend(["--dive-phase", str(args.dive_phase_sec)])
                sim_cmd.extend(["--dive-pitch", str(args.dive_pitch)])
        sim_cmd.extend(["--idle", str(args.idle_sec)])
        if args.sprint:
            sim_cmd.append("--sprint")
        if args.hold_space:
            sim_cmd.append("--hold-space")
        if args.level_forward:
            sim_cmd.append("--level-forward")
        if args.pitch is not None:
            sim_cmd.extend(["--pitch", str(args.pitch)])
        if args.yaw is not None:
            sim_cmd.extend(["--yaw", str(args.yaw)])
        if args.visible:
            sim_cmd.append("--visible")
        if args.teleport_cruise:
            sim_cmd.append("--teleport-cruise")
        else:
            sim_cmd.append("--no-teleport-cruise")
        if args.cruise_cx is not None:
            sim_cmd.extend(["--cruise-cx", str(args.cruise_cx)])
        if args.cruise_cz is not None:
            sim_cmd.extend(["--cruise-cz", str(args.cruise_cz)])
        if args.cruise_eye_y is not None:
            sim_cmd.extend(["--cruise-eye-y", str(args.cruise_eye_y)])
        if args.min_alt_above_sea is not None:
            sim_cmd.extend(["--min-alt-above-sea", str(args.min_alt_above_sea)])

        process_timeout = resolve_process_timeout(
            args.process_timeout, args.seconds, args.fly_stop, args.scenario)

        print("running:", " ".join(sim_cmd), flush=True)
        audio_dir = args.audio_check
        if audio_dir is not None:
            audio_dir.mkdir(parents=True, exist_ok=False)
        with muted_test_audio(BIN / "config.json", offline=audio_dir is not None):
            print("test audio: offline capture" if audio_dir else "test audio: disabled (master/music/ambient/sfx/ui); restoring after exit", flush=True)
            native_started_at = time.time()
            rc, runtime_resources = run_with_timeout(
                sim_cmd, BIN, process_timeout, sample_resources=metrics_enabled, audio_dir=audio_dir
            )
            native_finished_at = time.time()
        info_shards = owned_flight_info_logs(
            logs_dir, runtime_resources["process_pid"], native_started_at, native_finished_at
        )
        info_log = info_shards[-1] if info_shards else None
        runtime_resources["audio_disabled_for_test"] = audio_dir is None
        if audio_dir is not None:
            trace = (audio_dir / "events.tsv").read_text(encoding="utf-8").splitlines()
            summary = trace[-1].split("\t") if trace else []
            if (len(summary) != 5 or summary[0] != "end" or int(summary[1]) <= 0 or
                    not 0. < float(summary[2]) < 1. or summary[3:] != ["0", "0"] or
                    (audio_dir / "mix.wav").stat().st_size < 8 * int(summary[1])):
                raise RuntimeError(f"Invalid offline game mix: {summary!r}")
        runtime_resources_summary = {
            "audio_disabled_for_test": audio_dir is None,
            "available": runtime_resources.get("available"),
            "sample_count": runtime_resources.get("sample_count"),
            "host_cpu_percent": runtime_resources.get(
                "host_cpu_percent_summary"
            ),
            "app_cpu_machine_percent": runtime_resources.get(
                "app_cpu_machine_percent_summary"
            ),
            "other_cpu_machine_percent_estimate": runtime_resources.get(
                "other_cpu_machine_percent_estimate_summary"
            ),
            "app_rss_mb_max": runtime_resources.get("app_rss_mb_max"),
            "system_available_memory_mb_min": runtime_resources.get(
                "system_available_memory_mb_min"
            ),
            "timed_out": runtime_resources.get("timed_out"),
        }
        print(
            "runtime resources: "
            + json.dumps(runtime_resources_summary, ensure_ascii=False),
            flush=True,
        )
        hang_killed = rc == 124
        kill_cubatarium_orphans()

        perf = newest_perf(t0, logs_dir=logs_dir) if metrics_enabled else None
        if perf is None and metrics_enabled:
            flight_report = flight_report_path
            if flight_report.is_file():
                data = json.loads(flight_report.read_text(encoding="utf-8"))
                p = data.get("perf_jsonl") or ""
                if p and Path(p).is_file():
                    perf = Path(p)

        ana = 1
        if perf is None:
            if not metrics_enabled:
                flight_report = flight_report_path
                app_report = load_best(flight_report) or {}
                world_startup_identity = read_world_startup_identity(
                    str(args.world), flight_report, info_shards, native_started_at,
                    finished_at=native_finished_at,
                )
                from a21_run_manifest import build_run_manifest

                cold_warm = world_startup_identity.get("cache_mode", "unknown")
                run_manifest = build_run_manifest(
                    exe=resolve_exe(),
                    world=(world_startup_identity.get("runtime_world") or args.world),
                    scenario=args.scenario,
                    cold_warm=cold_warm,
                    route_hash=hashlib.sha256(
                        json.dumps(
                            build_flight_route_identity(args),
                            sort_keys=True,
                            separators=(",", ":"),
                        ).encode("utf-8")
                    ).hexdigest(),
                    source_identity=run_source_identity,
                    extra={
                        "route": build_flight_route_identity(args),
                        "requested_world": str(args.world),
                        "world_startup": world_startup_identity,
                        "frame_perf_enabled": False,
                        "host_resource_sampling_enabled": False,
                        "perf_jsonl": None,
                        "info_log": str(info_log) if info_log else None,
                        "application_report": str(flight_report),
                        "artifact_root": str(artifact_root) if artifact_root else None,
                        "analysis_status": "skipped_metrics_disabled",
                    },
                )
                app_report_ok = app_report.get("exit_code") == 0
                report_data = {
                    "schema": "flight_sim_uninstrumented_run.v1",
                    "phase_id": args.phase_id or "unspecified",
                    "scenario": args.scenario,
                    "world": args.world,
                    "process_pid": runtime_resources["process_pid"],
                    "process_rc": rc,
                    "hang_killed": hang_killed,
                    "process_success": rc == 0 and not hang_killed and app_report_ok,
                    "verdict": "not_evaluated_metrics_disabled",
                    "pass": None,
                    "route_observation": {
                        key: app_report.get(key)
                        for key in (
                            "loading_seen",
                            "ingame_frames",
                            "ingame_seconds_requested",
                            "start_focus",
                            "end_focus",
                            "chunks_traveled_cheb",
                            "collision_stop_triggered",
                        )
                    },
                    "world_startup": world_startup_identity,
                    "metrics": {
                        "frame_perf_collection": False,
                        "frame_perf_disk_logging": False,
                        "host_resource_sampling": False,
                        "perf_jsonl": None,
                    },
                    "runtime_resources": runtime_resources,
                    "run_manifest": run_manifest,
                }
                report_path.parent.mkdir(parents=True, exist_ok=True)
                report_path.write_text(
                    json.dumps(report_data, indent=2) + "\n", encoding="utf-8"
                )
                append_phase_history(
                    {
                        "phase": args.phase_id or "unspecified",
                        "rc": rc,
                        "hang_killed": hang_killed,
                        "perf": None,
                        "report": str(report_path),
                        "repeat": rep,
                        "metrics_disabled": True,
                    }
                )
                run_reports.append(report_path)
                last_rc = 0 if report_data["process_success"] else (3 if hang_killed else 1)
                print(
                    "metrics disabled: route was executed; diagnostic gates were not evaluated",
                    flush=True,
                )
                continue
            print("FAIL: no perf jsonl produced", file=sys.stderr)
            append_phase_history(
                {
                    "phase": args.phase_id or "unspecified",
                    "rc": rc,
                    "hang_killed": hang_killed,
                    "perf": None,
                    "report": str(report_path),
                    "repeat": rep,
                    "runtime_resources_summary": runtime_resources_summary,
                }
            )
            last_rc = 3 if hang_killed else 1
            if repeats == 1:
                return last_rc
            continue

        print(f"analyzing {perf}", flush=True)
        analyze_cmd = [
            sys.executable,
            str(ANALYZE),
            str(perf),
            "--report",
            str(report_path),
        ]
        if getattr(args, "segment_fly_only_analyze", False):
            analyze_cmd.append("--segment-fly-only")
        if (
            args.replay_manual
            or args.fly_stop
            or args.land_cruise
            or args.land_stand
            or args.land_south
            or args.land_south_short
            or args.scenario
            in (
                "idle-clean",
                "idle-warm",
                "idle-edit-smoke",
                "fly-clean",
                "ocean-cruise",
                "fz-validate",
                "fz-manual-parity",
                "fz-manual-plateau",
                "fz-manual-long",
                "fz-cold-enter",
                "fz-ne-frontier-stand",
                "fz-frontier-stand-resume",
                "fz-inring-cruise",
            )
            or (args.scenario or "").startswith("ocean-cruise")
        ):
            analyze_cmd.append("--manual-idle")
        if getattr(args, "warmup_sec", None) is not None:
            analyze_cmd.extend(["--warmup-sec", str(args.warmup_sec)])
        if getattr(args, "baseline_manual", None):
            analyze_cmd.extend(["--baseline-manual", str(args.baseline_manual)])
        ana = subprocess.call(analyze_cmd)
        world_startup_identity = read_world_startup_identity(
            str(args.world), flight_report_path, info_shards, native_started_at,
            finished_at=native_finished_at,
        )
        expected_start_focus = expected_product_start_focus(args)
        actual_start_focus = normalize_focus(
            world_startup_identity.get("start_focus")
        )
        product_start_focus_matches = (
            expected_start_focus is not None
            and actual_start_focus == expected_start_focus
        )
        annotate_report_run(report_path, hang_killed, rc, perf, info_log)
        # Phase55 fidelity: expose teleport flag for AnalyzePhase55Scorecard.
        if report_path.is_file():
            try:
                _ann = json.loads(report_path.read_text(encoding="utf-8"))
                _ann["teleport_cruise"] = bool(args.teleport_cruise)
                _ann["process_timeout_s"] = float(process_timeout)
                _ann["runtime_resources"] = runtime_resources
                _ann["process_pid"] = runtime_resources["process_pid"]
                # A21 P0.1: bind report to binary/world/route identity.
                try:
                    from a21_run_manifest import build_run_manifest

                    # A37 H0: warm only when explicit protocol + CUBA_FLIGHT_WARM stamp.
                    warm_env = os.environ.get("CUBA_FLIGHT_WARM", "").strip().lower() in (
                        "1",
                        "true",
                        "t",
                        "yes",
                    )
                    warm_claimed = (
                        float(getattr(args, "warmup_sec", 0) or 0) > 0
                        and (
                            warm_env
                            or os.environ.get("CUBA_WARM_PROTOCOL", "").strip() != ""
                        )
                    )
                    if warm_claimed and not warm_env:
                        os.environ["CUBA_FLIGHT_WARM"] = "1"
                        warm_env = True
                    if warm_claimed:
                        os.environ.setdefault("CUBA_WARM_PROTOCOL", "warmup_sec_stamp")
                    cold_warm = world_startup_identity["cache_mode"]
                    if cold_warm not in ("warm", "cold"):
                        cold_warm = "unknown"
                    _perf_runtime_identity = read_perf_runtime_identity(perf)
                    _flight_resolution = read_flight_report_resolution(
                        flight_report_path
                    )
                    if _flight_resolution:
                        os.environ["CUBA_RESOLUTION"] = (
                            f"{_flight_resolution[0]}x{_flight_resolution[1]}"
                        )
                    _ann["run_manifest"] = build_run_manifest(
                        exe=resolve_exe(),
                        world=(
                            world_startup_identity["runtime_world"]
                            or getattr(args, "world", None)
                        ),
                        scenario=getattr(args, "scenario", None),
                        cold_warm=cold_warm,
                        route_hash=hashlib.sha256(
                            json.dumps(
                                build_flight_route_identity(args),
                                sort_keys=True,
                                separators=(",", ":"),
                            ).encode("utf-8")
                        ).hexdigest(),
                        source_identity=run_source_identity,
                        extra={
                            "route": build_flight_route_identity(args),
                            "requested_world": str(args.world),
                            "world_startup": world_startup_identity,
                            "runtime_world": world_startup_identity["runtime_world"],
                            "runtime_world_matches_requested": world_startup_identity[
                                "runtime_world_matches_requested"
                            ],
                            "world_startup_operation": world_startup_identity[
                                "startup_operation"
                            ],
                            "world_storage_mode": world_startup_identity[
                                "storage_mode"
                            ],
                            "period_warmup_stamp": bool(warm_env),
                            "period_warmup_protocol": (
                                os.environ.get("CUBA_WARM_PROTOCOL")
                                if warm_env
                                else None
                            ),
                            "config_file_sha256_before": getattr(
                                args, "_product174657_config_sha256_before", None
                            ),
                            "config_file_sha256_effective": getattr(
                                args, "_product174657_config_sha256_effective", None
                            ),
                            "users_file_sha256_before": getattr(
                                args, "_product174657_users_sha256_before", None
                            ),
                            "light_distance_settings": getattr(
                                args, "_product174657_light_settings", None
                            )
                            or os.environ.get("CUBA_LIGHT_DISTANCE"),
                            "visual_black_trace": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE", ""
                            ).strip()
                            not in ("", "0"),
                            "focus_slice_trace_per_state": os.environ.get(
                                "CUBA_FOCUS_SLICE_TRACE_PER_STATE", "12"
                            ),
                            "visual_black_trace_focus_probes": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE_FOCUS_PROBES", ""
                            ).strip()
                            not in ("", "0"),
                            "visual_black_trace_dense_pixels": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE_DENSE_PIXELS", ""
                            ).strip()
                            not in ("", "0"),
                            "visual_pixel_probe_on_screen_ray": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE_PIXEL_ON_SCREEN_RAY", ""
                            ).strip()
                            not in ("", "0"),
                            "visual_pixel_probe_on_stalled_census": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE_PIXEL_ON_STALLED_CENSUS", ""
                            ).strip()
                            not in ("", "0"),
                            "visual_pixel_probe_min_x": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE_PIXEL_MIN_X"
                            ),
                            "visual_pixel_probe_max_x": os.environ.get(
                                "CUBA_VISUAL_BLACK_TRACE_PIXEL_MAX_X"
                            ),
                            "world_column_source_trace": os.environ.get(
                                "CUBA_WORLD_COLUMN_SOURCE_TRACE", ""
                            ).strip()
                            not in ("", "0"),
                            "relight_audit": os.environ.get(
                                "CUBATARIUM_RELIGHT_AUDIT", ""
                            ).strip().lower()
                            not in ("", "0", "false", "no", "off"),
                            "frame_capture_dir": os.environ.get(
                                "CUBA_FLIGHT_CAPTURE_DIR"
                            ),
                            "frame_capture_interval_sec": os.environ.get(
                                "CUBA_FLIGHT_CAPTURE_INTERVAL_SEC", "15"
                            ),
                            "frame_capture_min_x": os.environ.get(
                                "CUBA_FLIGHT_CAPTURE_MIN_X"
                            ),
                            "frame_capture_max_x": os.environ.get(
                                "CUBA_FLIGHT_CAPTURE_MAX_X"
                            ),
                            "frame_capture_front_after_swap": os.environ.get(
                                "CUBA_FLIGHT_CAPTURE_FRONT_AFTER_SWAP", ""
                            ).strip()
                            == "1",
                            **_perf_runtime_identity,
                            "perf_jsonl": str(perf) if perf else None,
                            "artifact_root": (
                                str(artifact_root) if artifact_root else None
                            ),
                            "artifact_paths": {
                                "control_report": str(report_path.resolve()),
                                "application_report": str(flight_report_path),
                                "logs_directory": str(logs_dir),
                                "perf_jsonl": str(perf) if perf else None,
                                "info_log": str(info_log) if info_log else None,
                                "captures_directory": os.environ.get(
                                    "CUBA_FLIGHT_CAPTURE_DIR"
                                ),
                            },
                            "frame_perf_enabled": metrics_enabled,
                            "host_resource_sampling_enabled": metrics_enabled,
                            "schema_perf": "perf_jsonl.v2",
                            "flight_move_speed_scale": os.environ.get(
                                "CUBA_FLIGHT_MOVE_SPEED_SCALE", "1"
                            ),
                        },
                    )
                    manifest_route = _ann["run_manifest"].get("route")
                    if (
                        isinstance(manifest_route, dict)
                        and expected_start_focus is not None
                    ):
                        manifest_route["product_start_focus_expected"] = (
                            expected_start_focus
                        )
                        manifest_route["product_start_focus_actual"] = (
                            actual_start_focus
                        )
                        manifest_route["product_start_focus_matches"] = (
                            product_start_focus_matches
                        )
                        manifest_route["product_start_position_pinned"] = bool(
                            getattr(args, "_product174657_users_restore", None)
                        ) and product_start_focus_matches
                    from a21_run_manifest import manifest_acceptance_ok

                    _ann["manifest_acceptance"] = manifest_acceptance_ok(
                        _ann["run_manifest"],
                        for_acceptance=args.scenario
                        in (
                            "product-174657",
                            "product-174657-dive",
                            "product-174657-far",
                        ),
                    )
                except Exception as _manifest_exc:  # noqa: BLE001
                    _ann["run_manifest_error"] = str(_manifest_exc)
                report_path.write_text(
                    json.dumps(_ann, indent=2) + "\n", encoding="utf-8"
                )
            except (json.JSONDecodeError, OSError):
                pass

        metrics_summary: dict = {}
        if report_path.is_file():
            run_reports.append(report_path)
            try:
                result = json.loads(report_path.read_text(encoding="utf-8"))
                result["world_startup"] = world_startup_identity
                if args.scenario in (
                    "product-174657",
                    "product-174657-dive",
                    "product-174657-far",
                ) and perf and Path(perf).is_file():
                    adequacy = compute_product_174657_proxy_adequacy(Path(perf))
                    adequacy["warm_period_stamp_mode"] = adequacy.get("cache_mode")
                    adequacy["cache_mode"] = world_startup_identity["cache_mode"]
                    adequacy["cache_mode_source"] = "WorldLoadPerf startup operation"
                    result["proxy_adequacy"] = adequacy
                    warm = "warm" in report_path.stem.lower()
                    stop_line = compute_dual_lane_stop_line(Path(perf), warm=warm)
                    result["dual_lane_stop_line"] = stop_line
                    result["dual_lane_stop_line_pass"] = stop_line.get(
                        "dual_lane_stop_line_pass"
                    )
                    result["dual_lane_stop_line_fails"] = stop_line.get(
                        "dual_lane_stop_line_fails"
                    )
                    eye_proxy = compute_eye_proxy_stop_line(Path(perf))
                    result["eye_proxy_stop_line"] = eye_proxy
                    result["eye_proxy_stop_line_pass"] = eye_proxy.get(
                        "eye_proxy_stop_line_pass"
                    )
                    result["eye_proxy_stop_line_fails"] = eye_proxy.get(
                        "eye_proxy_stop_line_fails"
                    )
                    a24_safety = compute_a24_safety_stop_line(Path(perf))
                    result["a24_safety_stop_line"] = a24_safety
                    result["a24_safety_stop_line_pass"] = a24_safety.get(
                        "a24_safety_stop_line_pass"
                    )
                    result["a24_safety_stop_line_fails"] = a24_safety.get(
                        "a24_safety_stop_line_fails"
                    )
                    if args.scenario == "product-174657-dive":
                        try:
                            import importlib.util

                            an_path = Path(__file__).resolve().parent / (
                                "analyze_stop_hang_dive.py"
                            )
                            spec = importlib.util.spec_from_file_location(
                                "analyze_stop_hang_dive", an_path
                            )
                            mod = importlib.util.module_from_spec(spec)
                            assert spec and spec.loader
                            spec.loader.exec_module(mod)
                            dive_an = mod.analyze_one(
                                Path(perf),
                                sea=62.0,
                                report=result,
                                label=args.scenario,
                            )
                            result["dive_stop_hang"] = dive_an
                            result["dive_stop_hang_untested"] = dive_an["coverage"][
                                "untested"
                            ]
                            result["dive_stop_hang_score"] = dive_an["score"]
                            print(
                                "product-174657-dive stop-hang: "
                                f"untested={dive_an['coverage']['untested']} "
                                f"score={dive_an['score']:.1f} "
                                f"stop_n={dive_an['segments']['stop_uw']['n']} "
                                f"wall={dive_an['segments']['stop_uw']['max_wall_ms']:.1f}",
                                flush=True,
                            )
                        except Exception as exc:  # noqa: BLE001
                            print(
                                f"WARN: dive stop-hang analyze failed: {exc}",
                                flush=True,
                            )
                    west = compute_west_route_coverage(Path(perf))
                    result["west_route_coverage"] = west
                    if args.minimum_travel_blocks > 0.0:
                        observed_blocks = west.get("far_distance_blocks")
                        route_complete = (
                            observed_blocks is not None
                            and float(observed_blocks) >= args.minimum_travel_blocks
                        )
                        result["route_completion"] = {
                            "minimum_travel_blocks": args.minimum_travel_blocks,
                            "observed_travel_blocks": observed_blocks,
                            "route_completion_pass": route_complete,
                            "route_completion_fails": (
                                []
                                if route_complete
                                else ["travel_distance_below_minimum"]
                            ),
                        }
                        result["route_completion_pass"] = route_complete
                        if not route_complete:
                            result["pass"] = False
                            print(
                                "flight-sim route completion: FAIL "
                                f"observed={observed_blocks} blocks "
                                f"required={args.minimum_travel_blocks}",
                                flush=True,
                            )
                    post_stop = compute_post_stop_convergence(result)
                    result["post_stop_convergence"] = post_stop
                    result["post_stop_convergence_pass"] = post_stop.get(
                        "post_stop_convergence_pass"
                    )
                    empty_world = compute_empty_world_stop_line(result)
                    result["empty_world_stop_line"] = empty_world
                    result["empty_world_stop_line_pass"] = empty_world.get(
                        "empty_world_stop_line_pass"
                    )
                    result["empty_world_stop_line_fails"] = empty_world.get(
                        "empty_world_stop_line_fails"
                    )
                    enter_dirty = compute_enter_dirty_residual_stop_line(result)
                    result["enter_dirty_residual_stop_line"] = enter_dirty
                    result["enter_dirty_residual_stop_line_pass"] = enter_dirty.get(
                        "enter_dirty_residual_stop_line_pass"
                    )
                    result["enter_dirty_residual_stop_line_fails"] = enter_dirty.get(
                        "enter_dirty_residual_stop_line_fails"
                    )
                    result["a31_progress_snapshot"] = compute_a31_progress_snapshot(
                        result, a24_safety, west
                    )
                    if expected_start_focus is not None:
                        result["product_start_focus_verification"] = {
                            "expected": expected_start_focus,
                            "actual": actual_start_focus,
                            "matches": product_start_focus_matches,
                            "users_file_pinned": bool(
                                getattr(args, "_product174657_users_restore", None)
                            ),
                        }
                        result["product_start_focus_integrity_pass"] = (
                            product_start_focus_matches
                        )
                    pad = result.get("proxy_adequacy") or {}
                    warm_replay_claimed = warm or args.require_existing_world
                    replay_fails: list[str] = []
                    if warm_replay_claimed:
                        if world_startup_identity["cache_mode"] != "warm":
                            replay_fails.append(
                                "warm_claimed_but_saved_terrain_not_loaded"
                            )
                        if not world_startup_identity[
                            "runtime_world_matches_requested"
                        ]:
                            replay_fails.append(
                                "runtime_world_does_not_match_requested_world"
                            )
                        if (
                            args.scenario
                            in (
                                "product-174657",
                                "product-174657-dive",
                                "product-174657-far",
                            )
                            and not getattr(
                                args, "_product174657_users_restore", None
                            )
                        ):
                            replay_fails.append(
                                "requested_product_start_position_not_pinned"
                            )
                        if (
                            expected_start_focus is not None
                            and not product_start_focus_matches
                        ):
                            replay_fails.append(
                                "runtime_start_focus_does_not_match_requested_position"
                            )
                    result["world_replay_integrity_pass"] = not replay_fails
                    result["world_replay_integrity_fails"] = replay_fails
                    if (
                        expected_start_focus is not None
                        and not product_start_focus_matches
                        and not warm_replay_claimed
                    ):
                        reason = (
                            "runtime_start_focus_does_not_match_requested_position"
                        )
                        result["pass"] = False
                        pad = dict(pad)
                        pad["start_focus_integrity_fail"] = True
                        pad["adequacy_pass"] = False
                        fails = list(pad.get("adequacy_fails") or [])
                        if reason not in fails:
                            fails.append(reason)
                        pad["adequacy_fails"] = fails
                        result["proxy_adequacy"] = pad
                        adequacy = pad
                    if replay_fails:
                        pad = dict(pad)
                        pad["warm_replay_integrity_fail"] = True
                        pad["adequacy_pass"] = False
                        fails = list(pad.get("adequacy_fails") or [])
                        pad["adequacy_fails"] = fails + replay_fails
                        result["proxy_adequacy"] = pad
                        adequacy = pad
                        result["pass"] = False
                        acceptance = result.get("manifest_acceptance")
                        if isinstance(acceptance, dict):
                            acceptance = dict(acceptance)
                            acceptance["manifest_acceptance_pass"] = False
                            acceptance_fails = list(
                                acceptance.get("manifest_acceptance_fails") or []
                            )
                            acceptance["manifest_acceptance_fails"] = (
                                acceptance_fails + replay_fails
                            )
                            result["manifest_acceptance"] = acceptance
                    if warm_replay_claimed:
                        print(
                            "flight-sim saved-world replay integrity: "
                            + ("PASS" if not replay_fails else "FAIL")
                            + f" {result['world_startup']}",
                            flush=True,
                        )
                    report_path.write_text(
                        json.dumps(result, indent=2) + "\n", encoding="utf-8"
                    )
                    print(
                        "product-174657 empty-world stop-line: "
                        + (
                            "PASS"
                            if empty_world.get("empty_world_stop_line_pass")
                            else "FAIL"
                        )
                        + f" {empty_world}",
                        flush=True,
                    )
                    print(
                        "product-174657 enter-dirty-residual stop-line: "
                        + (
                            "PASS"
                            if enter_dirty.get("enter_dirty_residual_stop_line_pass")
                            else "FAIL"
                        )
                        + f" {enter_dirty}",
                        flush=True,
                    )
                    print(
                        "product-174657 adequacy: "
                        + ("PASS" if adequacy.get("adequacy_pass") else "FAIL")
                        + f" {adequacy}",
                        flush=True,
                    )
                    print(
                        "product-174657 dual-lane stop-line: "
                        + (
                            "PASS"
                            if stop_line.get("dual_lane_stop_line_pass")
                            else "FAIL"
                        )
                        + f" {stop_line}",
                        flush=True,
                    )
                    print(
                        "product-174657 eye-proxy stop-line: "
                        + (
                            "PASS"
                            if eye_proxy.get("eye_proxy_stop_line_pass")
                            else "FAIL"
                        )
                        + f" {eye_proxy}",
                        flush=True,
                    )
                    print(
                        "product-174657 A24 safety stop-line: "
                        + (
                            "PASS"
                            if a24_safety.get("a24_safety_stop_line_pass")
                            else "FAIL"
                        )
                        + f" {a24_safety}",
                        flush=True,
                    )
                    print(
                        "product-174657 west-route coverage: "
                        + str(west.get("west_route_coverage"))
                        + f" {west}",
                        flush=True,
                    )
                metrics_summary = {
                    "pass": result.get("pass"),
                    "hang_killed": result.get("hang_killed"),
                    "gates_pass_count": gates_pass_count(result),
                    "gates_stop_pass_count": gates_stop_pass_count(result),
                    "metrics": {
                        k: (result.get("metrics") or {}).get(k)
                        for k in (
                            "pending_light_focus_med",
                            "post_stop_pending_med",
                            "post_stop_not_ready_end",
                            "mesh_radius_census_samples",
                            "mesh_radius_census_invalid_n",
                            "focus_missing_mesh_rd_max_run_periods",
                            "focus_missing_mesh_rd_plus_one_max_run_periods",
                            "focus_missing_mesh_unknown_max_run_periods",
                            "post_stop_mesh_radius_census_samples",
                            "post_stop_mesh_radius_census_invalid_n",
                            "post_stop_focus_visual_missing_mesh_rd_n_max",
                            "post_stop_focus_visual_missing_mesh_rd_plus_one_n_max",
                            "stop_not_ready_delta",
                            "post_stop_black_sticky_max",
                            "stop_wall_med",
                            "calm_stop_wall_med",
                            "calm_stop_emerge_med",
                            "calm_stop_stream_med",
                            "stop_mesh_prep_med",
                            "chunks_traveled",
                            "dominant_spike_class",
                            "dominant_heavy_spike_class",
                            "spike_max_world_extra",
                            "spike_world_extra_dominant_rate",
                            "break_complete_sum",
                            "break_inflight_race_sum",
                            "break_dark_face_sum",
                            "wall_ms_med",
                            "wall_ms_fly_med",
                            "tick_env_fly_max",
                            "world_extra_fly_max",
                        )
                    },
                    "soft": {
                        k: (result.get("soft") or {}).get(k)
                        for k in (
                            "dominant_spike_class",
                            "dominant_heavy_spike_class",
                            "soft_world_extra_ok",
                            "spike_bucket_counts",
                        )
                    },
                }
                if result.get("proxy_adequacy") is not None:
                    metrics_summary["proxy_adequacy"] = result["proxy_adequacy"]
                if result.get("route_completion") is not None:
                    metrics_summary["route_completion"] = result[
                        "route_completion"
                    ]
                    metrics_summary["route_completion_pass"] = result.get(
                        "route_completion_pass"
                    )
                if result.get("dual_lane_stop_line") is not None:
                    metrics_summary["dual_lane_stop_line"] = result[
                        "dual_lane_stop_line"
                    ]
                    metrics_summary["dual_lane_stop_line_pass"] = result.get(
                        "dual_lane_stop_line_pass"
                    )
                if result.get("eye_proxy_stop_line") is not None:
                    metrics_summary["eye_proxy_stop_line"] = result[
                        "eye_proxy_stop_line"
                    ]
                    metrics_summary["eye_proxy_stop_line_pass"] = result.get(
                        "eye_proxy_stop_line_pass"
                    )
                if result.get("a24_safety_stop_line") is not None:
                    metrics_summary["a24_safety_stop_line"] = result[
                        "a24_safety_stop_line"
                    ]
                    metrics_summary["a24_safety_stop_line_pass"] = result.get(
                        "a24_safety_stop_line_pass"
                    )
                if result.get("post_stop_convergence") is not None:
                    metrics_summary["post_stop_convergence"] = result[
                        "post_stop_convergence"
                    ]
                    metrics_summary["post_stop_convergence_pass"] = result.get(
                        "post_stop_convergence_pass"
                    )
                if result.get("empty_world_stop_line") is not None:
                    metrics_summary["empty_world_stop_line"] = result[
                        "empty_world_stop_line"
                    ]
                    metrics_summary["empty_world_stop_line_pass"] = result.get(
                        "empty_world_stop_line_pass"
                    )
                if result.get("enter_dirty_residual_stop_line") is not None:
                    metrics_summary["enter_dirty_residual_stop_line"] = result[
                        "enter_dirty_residual_stop_line"
                    ]
                    metrics_summary["enter_dirty_residual_stop_line_pass"] = (
                        result.get("enter_dirty_residual_stop_line_pass")
                    )
                if result.get("manifest_acceptance") is not None:
                    metrics_summary["manifest_acceptance"] = result[
                        "manifest_acceptance"
                    ]
                    metrics_summary["manifest_acceptance_pass"] = result[
                        "manifest_acceptance"
                    ].get("manifest_acceptance_pass")
                if result.get("a31_progress_snapshot") is not None:
                    metrics_summary["a31_progress_snapshot"] = result[
                        "a31_progress_snapshot"
                    ]
                if result.get("dive_stop_hang") is not None:
                    metrics_summary["dive_stop_hang"] = result["dive_stop_hang"]
                    metrics_summary["dive_stop_hang_untested"] = result.get(
                        "dive_stop_hang_untested"
                    )
                    metrics_summary["dive_stop_hang_score"] = result.get(
                        "dive_stop_hang_score"
                    )
                if args.update_best and not hang_killed:
                    if args.fly_stop:
                        best_path = BIN / "flight_sim_gate_report_stop_best.json"
                    else:
                        best_path = BIN / "flight_sim_gate_report_west_best.json"
                    best = load_best(best_path)
                    if is_better(result, best):
                        best_path.write_text(
                            report_path.read_text(encoding="utf-8"), encoding="utf-8"
                        )
                        print(f"updated best: {best_path}", flush=True)
            except (json.JSONDecodeError, OSError):
                pass

        append_phase_history(
            {
                "phase": args.phase_id or "unspecified",
                "rc": rc,
                "ana": ana,
                "hang_killed": hang_killed,
                "perf": str(perf),
                "report": str(report_path),
                "repeat": rep,
                "summary": metrics_summary,
                "runtime_resources_summary": runtime_resources_summary,
            }
        )

        if hang_killed:
            print("flight-sim process HANG-KILLED exit=124", file=sys.stderr)
            last_rc = 3
        elif rc != 0:
            print(f"flight-sim process exit={rc}", file=sys.stderr)
            last_rc = rc
        else:
            last_rc = ana
            if args.scenario in (
                "product-174657",
                "product-174657-dive",
                "product-174657-far",
            ) and metrics_summary.get(
                "proxy_adequacy"
            ):
                if not metrics_summary.get("empty_world_stop_line_pass", True):
                    print(
                        f"flight-sim empty-world stop-line FAIL for {args.scenario} "
                        f"(opaque_cmd_on==0 / creatures-only; "
                        f"{metrics_summary.get('empty_world_stop_line')})",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary.get(
                    "enter_dirty_residual_stop_line_pass", True
                ):
                    print(
                        f"flight-sim enter-dirty-residual stop-line FAIL for "
                        f"{args.scenario} "
                        f"{metrics_summary.get('enter_dirty_residual_stop_line')}",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary.get("manifest_acceptance_pass", True) and (
                    os.environ.get("CUBA_ALLOW_DIRTY_AF", "").strip().lower()
                    not in ("1", "true", "yes")
                ):
                    print(
                        f"flight-sim manifest acceptance FAIL for {args.scenario} "
                        f"{metrics_summary.get('manifest_acceptance')}",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary["proxy_adequacy"].get("adequacy_pass", False):
                    print(
                        f"flight-sim adequacy FAIL for {args.scenario} proxy",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary.get("dual_lane_stop_line_pass", True):
                    print(
                        f"flight-sim dual-lane stop-line FAIL for {args.scenario} "
                        "(adequacy alone is not merge-green)",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary.get("eye_proxy_stop_line_pass", True):
                    print(
                        f"flight-sim eye-proxy stop-line FAIL for {args.scenario} "
                        "(stale-visual thrash / holes blink; adequacy alone is not merge-green)",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary.get("a24_safety_stop_line_pass", True):
                    print(
                        f"flight-sim A24 safety stop-line FAIL for {args.scenario} "
                        "(whole-route holes / dirty_dropped; mid-stall diagnostic only; "
                        "operator_visual still required for merge_green)",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif not metrics_summary.get("post_stop_convergence_pass", True):
                    print(
                        f"flight-sim post-stop convergence FAIL for {args.scenario} "
                        f"{metrics_summary.get('post_stop_convergence')}",
                        file=sys.stderr,
                    )
                    last_rc = 2
                elif args.scenario == "product-174657-dive" and metrics_summary.get(
                    "dive_stop_hang_untested", False
                ):
                    print(
                        "flight-sim dive-stop UNTESTED "
                        "(need underwater stop_uw coverage)",
                        file=sys.stderr,
                    )
                    last_rc = 2

            if metrics_summary.get("route_completion_pass") is False:
                print(
                    "flight-sim route completion FAIL: "
                    f"{metrics_summary.get('route_completion')}",
                    file=sys.stderr,
                )
                last_rc = 2

    if repeats > 1 and run_reports and metrics_enabled:
        agg_path = base_report.with_name(f"{base_report.stem}_agg{base_report.suffix}")
        write_repeat_aggregate(run_reports, agg_path)
        print(f"wrote aggregate: {agg_path}", flush=True)

    restore = getattr(args, "_product174657_cfg_restore", None)
    if restore:
        cfg_path, prev_fog = restore
        try:
            cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
            # F1 SoT 185830: AF pins fog OFF for dual-lane; never leave operator
            # config fog OFF after the run (W1 latch needs fog ON). Exception:
            # explicit prev False + Performance/Fast quality profile.
            preset = str(
                cfg.get("render", {}).get("performance_preset", "")
            ).lower()
            keep_off = (
                prev_fog is False
                and preset in ("performance", "fast")
            )
            restore_fog = False if keep_off else True
            cfg.setdefault("render", {})["fog_pull_in_enabled"] = restore_fog
            cfg_path.write_text(json.dumps(cfg, indent=4) + "\n", encoding="utf-8")
            print(
                f"INFO: product-174657 restored render.fog_pull_in_enabled="
                f"{restore_fog} (prev={prev_fog}, preset={preset or 'n/a'})",
                flush=True,
            )
        except (OSError, json.JSONDecodeError, TypeError, ValueError) as exc:
            print(f"WARN: product-174657 fog restore failed: {exc}", flush=True)

    user_restore = getattr(args, "_product174657_users_restore", None)
    if user_restore:
        users_path, original_users, _pinned_users = user_restore
        try:
            # Preserve the operator's pre-flight user/world position. Streaming
            # chunk saves remain part of the experiment; only the test locus is
            # restored after the app has exited.
            users_path.write_bytes(original_users)
            print(
                f"INFO: product-174657 restored {args.world} users.json after run",
                flush=True,
            )
        except OSError as exc:
            print(f"WARN: product-174657 user restore failed: {exc}", flush=True)

    return last_rc


AGG_METRIC_KEYS = (
    "calm_stop_wall_med",
    "calm_stop_emerge_med",
    "calm_stop_stream_med",
    "calm_stop_phys_med",
    "stop_mesh_prep_med",
    "stop_wall_med",
    "wall_ms_med",
    "wall_ms_fly_med",
    "dirty_med",
    "post_stop_focus_dirty_med",
    "post_stop_black_sticky_max",
    "post_stop_missing_max",
    "physics_block_ms_p95",
    "chunks_traveled",
    "opaque_cmd_on_med",
)


def write_repeat_aggregate(reports: list[Path], out: Path) -> None:
    import statistics

    rows: list[dict] = []
    for p in reports:
        try:
            data = json.loads(p.read_text(encoding="utf-8"))
        except (json.JSONDecodeError, OSError):
            continue
        m = data.get("metrics") or {}
        rows.append(
            {
                "report": str(p),
                "pass": data.get("pass"),
                **{k: m.get(k) for k in AGG_METRIC_KEYS},
            }
        )
    agg: dict = {"n": len(rows), "runs": rows, "median": {}, "min": {}, "max": {}}
    for k in AGG_METRIC_KEYS:
        vals = [r[k] for r in rows if r.get(k) is not None]
        if not vals:
            continue
        agg["median"][k] = statistics.median(vals)
        agg["min"][k] = min(vals)
        agg["max"][k] = max(vals)
    out.write_text(json.dumps(agg, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    raise SystemExit(main())
