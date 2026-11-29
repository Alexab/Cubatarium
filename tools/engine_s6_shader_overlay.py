"""Shared reversible shader file overlay for the isolated S6.03 smoke lease."""

from contextlib import contextmanager
from hashlib import sha256
import json
from pathlib import Path
from tempfile import NamedTemporaryFile


SHADER = "shaders/fshader_greedy.glsl"


def digest(payload):
    return sha256(payload).hexdigest()


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def replace_bytes(path, payload):
    pending = None
    try:
        with NamedTemporaryFile(dir=path.parent, prefix=".s6-03-", delete=False) as temp:
            pending = Path(temp.name)
            temp.write(payload)
        pending.replace(path)
    finally:
        if pending is not None:
            pending.unlink(missing_ok=True)


@contextmanager
def runtime_shader_overlay(root, runtime, artifacts, phase, select_shader, receipt, variant):
    """Enter and restore while the caller holds the isolated config and world lease."""
    path = runtime / SHADER
    if path.resolve() != root / "bin" / SHADER:
        raise ValueError("expected an ordinary isolated shader file")
    tracked = root / SHADER
    original = path.read_bytes()
    if original != tracked.read_bytes():
        raise ValueError("runtime fragment shader differs from the tracked shader")
    active = select_shader(original)
    changed = active != original
    if changed:
        (artifacts / "fshader_greedy.original.glsl").write_bytes(original)
        (artifacts / variant).write_bytes(active)
    installed = False
    try:
        if changed:
            replace_bytes(path, active)
        if path.read_bytes() != active:
            raise ValueError("the phase shader was not installed")
        installed = True
        yield
    finally:
        before = None
        try:
            before = path.read_bytes()
        finally:
            if changed and before != original:
                replace_bytes(path, original)
        restored = path.read_bytes()
        tracked_after = tracked.read_bytes()
        write_json(artifacts / receipt, dict(
            phase=phase, source=digest(original), installed=digest(active),
            before_rollback=None if before is None else digest(before),
            restored=digest(restored), tracked_after=digest(tracked_after)))
        if restored != original or tracked_after != original:
            raise ValueError("runtime shader byte-exact rollback failed")
        if before != active and (installed or before != original):
            raise ValueError("runtime shader identity changed during the phase")
