"""Read sealed S6.03 inputs and keep replay copies inside the current worktree."""

from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess


BUILD = "build/desktop-msvc"

def primary_checkout(root):
    common = subprocess.check_output(
        ["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
        cwd=root, env=os.environ.copy(), text=True).strip()
    return Path(common).parent


def load_json(path, digest):
    raw = path.read_bytes()
    if sha256(raw).hexdigest() != digest:
        raise ValueError(f"archived input differs from its sealed bytes: {path.name}")
    return json.loads(raw)


def scratch_build(root):
    build = (root / BUILD).resolve()
    if not build.is_relative_to(root):
        raise ValueError("the replay build directory escapes the worktree")
    build.mkdir(parents=True, exist_ok=True)
    return build
