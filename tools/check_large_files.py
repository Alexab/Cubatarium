"""G0: reject new Git blobs larger than 1 MB, including changes to legacy files.

Read the index so hydrated LFS files and untracked run artifacts never count.
The baseline pins both the repository path and the Git object ID from fb6bffde5.
"""
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BASELINE = ROOT / ".github" / "large-files.json"
MAX_BYTES = 1_000_000


def oversized(root):
    listing = subprocess.check_output(
        ["git", "ls-files", "--stage", "-z"], cwd=root)
    paths = {}
    for entry in listing.split(b"\0"):
        if not entry:
            continue
        meta, name = entry.split(b"\t", 1)
        mode, oid, stage = meta.split()
        if stage != b"0":
            raise ValueError(f"unmerged index entry {name!r}")
        if mode != b"160000":  # A gitlink refers to a separate repository.
            paths.setdefault(oid, []).append(name.decode("utf-8", "surrogateescape"))

    sizes = subprocess.check_output(
        ["git", "cat-file", "--batch-check"], cwd=root,
        input=b"".join(oid + b"\n" for oid in paths)).splitlines()
    if len(sizes) != len(paths):
        raise ValueError("incomplete Git object inventory")
    for oid, row in zip(paths, sizes):
        fields = row.split()
        if len(fields) != 3 or fields[:2] != [oid, b"blob"]:
            raise ValueError(f"expected a staged blob, got {row!r}")
        size = int(fields[2])
        if size > MAX_BYTES:
            for name in paths[oid]:
                yield name, oid.decode("ascii"), size


def check(root, baseline):
    return [(path, size) for path, oid, size in oversized(root)
            if baseline.get(path) != oid]


def main():
    try:
        problems = check(ROOT, json.loads(BASELINE.read_text(encoding="utf-8")))
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Git size check failed: {error}", file=sys.stderr)
        return 2
    for path, size in problems:
        print(f"{ascii(path)} exceeds {MAX_BYTES} bytes ({size}). "
              "Use Git LFS or external artifact storage.", file=sys.stderr)
    print(f"Git size check: {len(problems)} oversized additions or changes")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())
