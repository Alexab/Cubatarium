#!/usr/bin/env python3
"""Pinned fixture worlds: fingerprint, verify and restore saved-world archives.

tests/fixtures/worlds/manifest.json pins every archive by SHA-256 and the world
it contains by world_fingerprint(). Verification extracts each archive into a
private temporary directory and never touches bin/. A restore stages the
extraction outside <runtime>/worlds and renames the finished tree into place,
so the game's world list never sees a partial copy.

    python -B tools/fixture_worlds.py --verify [--manifest tests/fixtures/worlds/manifest.json]

Standard library only, so the verifier also runs on Linux CI.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import struct
import sys
import tempfile
import uuid
import zipfile

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MANIFEST = ROOT / "tests" / "fixtures" / "worlds" / "manifest.json"
MANIFEST_SCHEMA = "cubatarium.fixture_worlds.v1"
# Sibling of <runtime>/worlds: same volume, invisible to the game's world list.
STAGING_PREFIX = ".world-archive-staging-"
# Git LFS pointer files are small text files that start with this line.
LFS_POINTER_PREFIX = b"version https://git-lfs.github.com/spec/"
LFS_POINTER_LIMIT = 1024


def digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as source:
        for data in iter(lambda: source.read(1 << 20), b""):
            h.update(data)
    return h.hexdigest()


def world_fingerprint(world: Path) -> str:
    """Include chunk payloads and relative names, not timestamps or directory order.

    For every regular file, in sorted(world.rglob("*")) order, the hash takes the
    UTF-8 relative POSIX path, a NUL byte and the file's raw SHA-256 (32 bytes).
    Directories contribute nothing, so empty directories are invisible.

    Ordering is pathlib's: paths compare component by component, not as joined
    strings ("a/b" sorts before "a.b" although "/" > "."). On Windows the
    components compare case-insensitively (PureWindowsPath lowercases them); on
    POSIX they compare by code point. The fingerprint is therefore identical on
    both only while sibling names keep their relative order under lowercasing.
    Saved worlds satisfy that: their names use digits, "-", "_", "." and
    lowercase ASCII. The pinned fingerprints were computed on Windows; a tree
    with mixed-case sibling names may fingerprint differently on Linux, which
    fails closed as a mismatch.
    """
    h = hashlib.sha256()
    for path in sorted(world.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"fixture symlinks are not supported: {path}")
        if path.is_file():
            h.update(path.relative_to(world).as_posix().encode("utf-8") + b"\0")
            h.update(bytes.fromhex(digest(path)))
    return h.hexdigest()


def block_fingerprint(world: Path) -> str:
    """Hash section coordinates and decoded IDs, independently of lighting and weather.

    The binary v4 save stores little-endian IDs in a palette and run-length
    encodes its indices. Different palette orders must describe the same terrain.
    The archive's separate world_fingerprint still covers *all* stored bytes.
    """
    chunks = sorted((world / "chunks").glob("*.cchunk"))
    if not chunks:
        raise ValueError(f"{world} has no binary chunks")
    result = hashlib.sha256()
    for path in chunks:
        data = path.read_bytes()
        if len(data) < 19 or data[:5] != b"CCHK\x04":
            raise ValueError(f"expected a v4 binary chunk: {path}")
        x, y, z, count = struct.unpack_from("<iiiH", data, 5)
        end = 19 + 2 * count
        if path.stem != f"{x}_{y}_{z}" or not 1 <= count <= 4097 or end + 4 > len(data):
            raise ValueError(f"invalid coordinates or palette: {path}")
        runs, = struct.unpack_from("<I", data, end)
        if not 1 <= runs <= 4096 or end + 4 + 4 * runs > len(data):
            raise ValueError(f"invalid run count: {path}")
        result.update(data[5:17])
        cells = 0
        for length, index in struct.iter_unpack("<HH", data[end + 4:end + 4 + 4 * runs]):
            cells += length
            if not length or cells > 4096 or index >= count:
                raise ValueError(f"invalid block run: {path}")
            offset = 19 + 2 * index
            result.update(data[offset:offset + 2] * length)
        if cells != 4096:
            raise ValueError(f"incomplete block runs: {path}")
    return result.hexdigest()


class LfsPointerError(ValueError):
    """The archive is a Git LFS pointer whose content was never fetched."""


def lfs_pointer_oid(path: Path) -> str | None:
    """Return the sha256 oid of a Git LFS pointer file ("" if it names none), else None."""
    if path.stat().st_size >= LFS_POINTER_LIMIT:
        return None
    payload = path.read_bytes()
    if not payload.startswith(LFS_POINTER_PREFIX):
        return None
    for line in payload.decode("utf-8", "replace").splitlines():
        if line.startswith("oid sha256:"):
            return line[len("oid sha256:"):].strip()
    return ""


def repo_relative(path: Path) -> str:
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return path.as_posix()


def check_archive_bytes(archive: Path, record: dict) -> None:
    """Fail clearly on a missing archive or an un-fetched LFS pointer, then pin its SHA-256."""
    if not archive.is_file():
        raise FileNotFoundError(f"pinned archive is missing: {archive}")
    oid = lfs_pointer_oid(archive)
    if oid is not None:
        pinned = "matches" if oid == record["archive_sha256"] else "does not match"
        raise LfsPointerError(
            f"{archive.name} is an un-fetched Git LFS pointer (its oid {pinned} the pinned SHA-256), "
            f'not the archive; fetch it with: git lfs pull --include "{repo_relative(archive)}"')
    if digest(archive) != record["archive_sha256"]:
        raise ValueError(f"{archive.name} does not match its pinned SHA-256 {record['archive_sha256']}")


def check_world_name(name) -> str:
    """A world is one direct child of <runtime>/worlds (the isolated_fixture rule)."""
    if (not isinstance(name, str) or not name or name in (".", "..")
            or not all(c.isalnum() or c in "_.-" for c in name)):
        raise ValueError(f"world must be a single saved-world directory name: {name!r}")
    return name


def is_sha256(value) -> bool:
    return isinstance(value, str) and len(value) == 64 and all(c in "0123456789abcdef" for c in value)


def load_manifest(manifest: Path) -> list:
    document = json.loads(manifest.read_text(encoding="utf-8"))
    if not isinstance(document, dict) or document.get("schema", MANIFEST_SCHEMA) != MANIFEST_SCHEMA:
        raise ValueError(f"{manifest} is not a {MANIFEST_SCHEMA} manifest")
    records = document.get("worlds", [])
    if not isinstance(records, list):
        raise ValueError(f"{manifest} must list its worlds")
    return records


def expected_generated_blocks(record: dict) -> str:
    """Return one exact seed expectation while keeping the archived terrain pinned."""
    archived = record["block_fingerprint"]
    if "generation_change" not in record:
        return archived
    change = record["generation_change"]
    if (not isinstance(change, dict) or change.get("from") != archived
            or not is_sha256(change.get("to")) or change["to"] == archived
            or not isinstance(change.get("reason"), str) or not change["reason"].strip()):
        raise ValueError(f"{record['archive']} has an invalid generation_change")
    return change["to"]


def check_record(record) -> dict:
    """Validate one manifest record; archive names stay beside the manifest."""
    if not isinstance(record, dict):
        raise ValueError("manifest world records must be objects")
    label = record.get("archive") or "a manifest record"
    for key in ("world", "archive", "archive_sha256", "world_fingerprint"):
        if not isinstance(record.get(key), str) or not record[key]:
            raise ValueError(f"manifest record for {label} lacks {key}")
    archive = record["archive"]
    if (PurePosixPath(archive.replace("\\", "/")).name != archive
            or archive in (".", "..") or ":" in archive):
        raise ValueError(f"manifest archive must be a file name beside the manifest: {archive!r}")
    check_world_name(record["world"])
    for key in ("archive_sha256", "world_fingerprint"):
        if not is_sha256(record[key]):
            raise ValueError(f"manifest record for {archive} has a malformed {key}")
    if "block_fingerprint" in record and not is_sha256(record["block_fingerprint"]):
        raise ValueError(f"manifest record for {archive} has a malformed block_fingerprint")
    if "generation_change" in record:
        if "block_fingerprint" not in record:
            raise ValueError(f"{archive} generation_change requires an archived block_fingerprint")
        expected_generated_blocks(record)
    for key in ("files", "bytes"):
        if key in record and (type(record[key]) is not int or record[key] < 0):
            raise ValueError(f"manifest record for {archive} has a malformed {key}")
    return record


def archive_manifest_entry(archive: Path, manifest: Path | None = None) -> dict:
    """Return the manifest record that pins a fixture archive by name."""
    manifest = manifest or archive.parent / "manifest.json"
    matches = [r for r in load_manifest(manifest)
               if isinstance(r, dict) and r.get("archive") == archive.name]
    if len(matches) != 1:
        raise ValueError(f"{archive.name} must have exactly one record in {manifest}")
    return check_record(matches[0])


def check_member(info: zipfile.ZipInfo, world_name: str) -> None:
    """Accept only relative entries inside the single top-level world folder."""
    posix = info.filename.replace("\\", "/")
    parts = (posix[:-1] if posix.endswith("/") else posix).split("/")
    # An empty first part is an absolute path; ":" covers drive letters and streams.
    if (parts[0] != world_name or any(p in ("", ".", "..") or ":" in p for p in parts)
            or (len(parts) == 1 and not info.is_dir())):
        raise ValueError(f"unsafe or foreign archive entry: {info.filename!r}")


def extract_world(archive: Path, world_name: str, destination: Path) -> Path:
    """Extract a checked archive below destination and return its world folder."""
    with zipfile.ZipFile(archive) as bundle:
        for info in bundle.infolist():
            check_member(info, world_name)
        bundle.extractall(destination)
    extracted = destination / world_name
    if extracted.is_symlink() or not extracted.is_dir():
        raise RuntimeError(f"{archive.name} does not contain the {world_name} folder")
    return extracted


def tree_totals(world: Path) -> tuple[int, int]:
    files = [p for p in world.rglob("*") if p.is_file()]
    return len(files), sum(p.stat().st_size for p in files)


def materialize_world_archive(runtime: Path, world_name: str, archive: Path,
                              manifest: Path | None = None) -> Path:
    """Ensure runtime/worlds/<world_name> equals the pinned fixture archive.

    The archive and the extracted tree are both checked against the manifest.
    An existing world directory is reused only when its fingerprint matches;
    a different directory is never overwritten.

    Extraction is staged in runtime/.world-archive-staging-<uuid>, outside the
    worlds/ list the game scans but on the same volume, and only the verified
    tree is renamed into worlds/. Path.rename never falls back to a copy, so a
    cross-volume layout fails instead of exposing a partial world. The staging
    directory is removed on every path, including extraction, fingerprint and
    rename failures. Callers that could race the game or another smoke runner
    must hold the .engine-smoke.lock lease (engine_smoke_run.run does).
    """
    check_world_name(world_name)
    record = archive_manifest_entry(archive, manifest)
    if record["world"] != world_name:
        raise ValueError(f"{archive.name} pins world {record['world']}, not {world_name}")
    check_archive_bytes(archive, record)
    worlds = runtime / "worlds"
    target = worlds / world_name
    if target.is_symlink():
        raise RuntimeError(f"{target} is a link; it is never replaced")
    if target.exists():
        if world_fingerprint(target) != record["world_fingerprint"]:
            raise RuntimeError(f"{target} differs from {archive.name}; move it aside, it is never overwritten")
        return target
    worlds.mkdir(parents=True, exist_ok=True)
    staging = runtime / f"{STAGING_PREFIX}{uuid.uuid4().hex}"
    staging.mkdir()
    try:
        extracted = extract_world(archive, world_name, staging)
        if world_fingerprint(extracted) != record["world_fingerprint"]:
            raise RuntimeError(f"extracted {world_name} does not match its pinned fingerprint")
        if target.exists() or target.is_symlink():
            raise RuntimeError(f"{target} appeared during extraction; it is never overwritten")
        extracted.rename(target)
    finally:
        shutil.rmtree(staging)
    return target


def verify_archive(archive: Path, record: dict) -> tuple[int, int]:
    """Check one archive and its extracted world in a private temporary directory."""
    check_archive_bytes(archive, record)
    with tempfile.TemporaryDirectory(prefix="cubatarium-fixture-verify-",
                                     ignore_cleanup_errors=True) as temp:
        extracted = extract_world(archive, record["world"], Path(temp))
        fingerprint = world_fingerprint(extracted)
        if fingerprint != record["world_fingerprint"]:
            raise RuntimeError(f"extracted {record['world']} fingerprint {fingerprint} "
                               f"does not match the pinned {record['world_fingerprint']}")
        if "block_fingerprint" in record:
            if block_fingerprint(extracted) != record["block_fingerprint"]:
                raise RuntimeError(f"{record['world']} block fingerprint differs from the manifest")
            metadata = json.loads((extracted / "world_data.json").read_text(encoding="utf-8"))
            env = metadata["environment"]
            if (metadata["world_seed"] != record["seed"] or
                    metadata["procedural"]["generator"] != record["generator"] or
                    env["time_frozen"] is not True or env["time_of_day"] != 0.25):
                raise RuntimeError(f"{record['world']} seed, generator or frozen daylight mismatch")
        files, size = tree_totals(extracted)
    for key, actual in (("files", files), ("bytes", size)):
        if key in record and record[key] != actual:
            raise RuntimeError(f"extracted {record['world']} has {actual} {key}, manifest pins {record[key]}")
    return files, size


def verify_manifest(manifest_path: Path) -> list[dict]:
    """Check every record's archive SHA-256 and extracted world fingerprint.

    Archives resolve beside the manifest and are extracted only into temporary
    directories; bin/ is never touched. Every record is checked even after a
    failure. Returns one {"archive", "world", "ok", "detail"} dict per record;
    an unreadable or empty manifest raises OSError or ValueError.
    """
    manifest_path = Path(manifest_path)
    records = load_manifest(manifest_path)
    if not records:
        raise ValueError(f"{manifest_path} pins no worlds")
    objects = [r for r in records if isinstance(r, dict)]
    archives = Counter(r["archive"] for r in objects if isinstance(r.get("archive"), str))
    worlds = Counter(r["world"] for r in objects if isinstance(r.get("world"), str))
    results = []
    for index, record in enumerate(records):
        named = record if isinstance(record, dict) else {}
        result = {"archive": named.get("archive") or f"record {index}",
                  "world": named.get("world"), "ok": False, "detail": ""}
        try:
            check_record(record)
            if archives[record["archive"]] != 1 or worlds[record["world"]] != 1:
                raise ValueError("each archive and world must be pinned by exactly one record")
            files, size = verify_archive(manifest_path.parent / record["archive"], record)
            result.update(ok=True, detail=f"SHA-256 {record['archive_sha256']}, fingerprint "
                                          f"{record['world_fingerprint']}, {files} files, {size} bytes")
        except Exception as error:  # report every record; any failure is a FAIL
            result["detail"] = f"{type(error).__name__}: {error}"
        results.append(result)
    return results


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify the pinned fixture-world archives.")
    parser.add_argument("--verify", action="store_true",
                        help="check every archive SHA-256 and extracted world fingerprint")
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST,
                        help="fixture manifest (default: tests/fixtures/worlds/manifest.json)")
    args = parser.parse_args(argv)
    if not args.verify:
        parser.error("nothing to do; pass --verify")
    try:
        results = verify_manifest(args.manifest)
    except (OSError, ValueError) as error:
        print(f"FAIL {args.manifest}: {error}", file=sys.stderr)
        return 1
    for result in results:
        status = "PASS" if result["ok"] else "FAIL"
        print(f"{status} {result['archive']} ({result['world']}): {result['detail']}")
    failed = sum(not result["ok"] for result in results)
    print(f"fixture worlds: {len(results) - failed} verified, {failed} failed in {args.manifest}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
