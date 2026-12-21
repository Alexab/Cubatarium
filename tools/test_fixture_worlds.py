"""Pinned fixture worlds restore atomically and verify without touching bin/."""
import hashlib
import io
import json
import struct
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

import fixture_worlds
from fixture_worlds import block_fingerprint, world_fingerprint


class BlockFingerprintTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.world = Path(temp.name)
        (self.world / "chunks").mkdir()
        self.chunk = self.world / "chunks" / "-1_0_2.cchunk"

    def write(self, palette, index, length=4096, light=0):
        self.chunk.write_bytes(struct.pack("<4sBiiiHHHIHH", b"CCHK", 4, -1, 0, 2, 2,
                                           *palette, 1, length, index)
                               + struct.pack("<I", 4096) + bytes(4096)
                               + struct.pack("<I", 4096) + bytes([light]) * 4096 + bytes(10))

    def test_palette_order_and_light_do_not_hide_terrain_changes(self):
        self.write((0, 7), 1)
        before = block_fingerprint(self.world)
        complete = world_fingerprint(self.world)
        self.write((7, 0), 0, light=255)
        self.assertEqual(block_fingerprint(self.world), before)
        self.assertNotEqual(world_fingerprint(self.world), complete)
        self.write((0, 8), 1)
        self.assertNotEqual(block_fingerprint(self.world), before)

    def test_empty_corrupt_or_misaddressed_sections_do_not_pass(self):
        with self.assertRaises(ValueError):
            block_fingerprint(self.world)
        for index, length in [(2, 4096), (0, 0), (1, 4095), (1, 4097)]:
            self.write((0, 1), index, length)
            with self.assertRaises(ValueError):
                block_fingerprint(self.world)
        self.write((0, 1), 1)
        self.chunk.rename(self.chunk.with_name("0_0_2.cchunk"))
        with self.assertRaises(ValueError):
            block_fingerprint(self.world)


def staging_dirs(runtime):
    if not runtime.exists():
        return []
    return [p for p in runtime.iterdir() if p.name.startswith(fixture_worlds.STAGING_PREFIX)]


class ArchiveFixture:
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "src" / "Gate_A"
        (self.source / "chunks").mkdir(parents=True)
        (self.source / "world_data.json").write_text('{"world_name": "Gate_A"}', encoding="utf-8")
        (self.source / "chunks" / "0_0_0.cchunk").write_bytes(b"\x01\x02\x03")
        self.fingerprint = world_fingerprint(self.source)
        self.fixtures = self.root / "fixtures"
        self.fixtures.mkdir()
        self.manifest = self.fixtures / "manifest.json"
        self.archive = self.fixtures / "Gate_A.zip"
        self.entries = {"Gate_A/world_data.json": self.source / "world_data.json",
                        "Gate_A/chunks/0_0_0.cchunk": self.source / "chunks" / "0_0_0.cchunk"}
        self.write_archive(self.entries)
        self.runtime = self.root / "runtime"

    def write_archive(self, entries, fingerprint=None, archive=None, world="Gate_A", **extra):
        archive = archive or self.archive
        with zipfile.ZipFile(archive, "w") as bundle:
            for name, path in entries.items():
                # writestr keeps hostile names verbatim; write() would normalize them.
                bundle.writestr(name, path.read_bytes())
        record = {"world": world, "archive": archive.name,
                  "archive_sha256": fixture_worlds.digest(archive),
                  "world_fingerprint": fingerprint or self.fingerprint, **extra}
        self.write_manifest([record])
        return record

    def write_manifest(self, records):
        manifest = {"schema": fixture_worlds.MANIFEST_SCHEMA, "worlds": records}
        self.manifest.write_text(json.dumps(manifest), encoding="utf-8")

    def lfs_pointer(self, oid):
        return f"version https://git-lfs.github.com/spec/v1\noid sha256:{oid}\nsize 4242\n".encode()

    def restore(self):
        return fixture_worlds.materialize_world_archive(self.runtime, "Gate_A", self.archive)


class WorldArchiveFixtureTest(ArchiveFixture, unittest.TestCase):
    """Pinned gate worlds restore from LFS archives and never overwrite a save."""

    def test_restores_absent_world_and_reuses_identical_one(self):
        target = self.restore()
        self.assertEqual(target, self.runtime / "worlds" / "Gate_A")
        self.assertEqual(world_fingerprint(target), self.fingerprint)
        self.assertEqual([p.name for p in (self.runtime / "worlds").iterdir()], ["Gate_A"])
        self.assertEqual(sorted(p.name for p in self.runtime.iterdir()), ["worlds"])
        again = self.restore()
        self.assertEqual(again, target)

    def test_never_overwrites_a_different_world(self):
        target = self.runtime / "worlds" / "Gate_A"
        target.mkdir(parents=True)
        (target / "world_data.json").write_text('{"edited": true}', encoding="utf-8")
        with self.assertRaises(RuntimeError):
            self.restore()
        self.assertEqual((target / "world_data.json").read_text(encoding="utf-8"), '{"edited": true}')
        self.assertEqual(staging_dirs(self.runtime), [])

    def test_rejects_tampered_archive_and_wrong_world(self):
        with self.assertRaises(ValueError):
            fixture_worlds.materialize_world_archive(self.runtime, "Other", self.archive)
        for unsafe in ("../Gate_A", "Gate_A/sub", ".."):
            with self.subTest(world=unsafe), self.assertRaises(ValueError):
                fixture_worlds.materialize_world_archive(self.runtime, unsafe, self.archive)
        self.archive.write_bytes(self.archive.read_bytes() + b"tamper")
        with self.assertRaises(ValueError):
            self.restore()
        self.assertFalse((self.runtime / "worlds" / "Gate_A").exists())

    def test_rejects_unsafe_entries_and_fingerprint_mismatch(self):
        payload = self.root / "payload.bin"
        payload.write_bytes(b"x")
        self.write_archive({"../escape.bin": payload})
        with self.assertRaises(ValueError):
            self.restore()
        self.assertFalse((self.root / "escape.bin").exists())
        self.write_archive({"Gate_A/world_data.json": payload}, fingerprint="0" * 64)
        with self.assertRaises(RuntimeError):
            self.restore()
        self.assertFalse((self.runtime / "worlds" / "Gate_A").exists())
        self.assertEqual(list((self.runtime / "worlds").iterdir()), [])
        self.assertEqual(staging_dirs(self.runtime), [])

    def test_rejects_absolute_drive_parent_and_foreign_entries(self):
        payload = self.root / "payload.bin"
        payload.write_bytes(b"x")
        for name in ("/Gate_A/x.bin", "C:/Gate_A/x.bin", "Gate_A/../x.bin", "Gate_A/./x.bin",
                     "Gate_A//x.bin", "Other/x.bin", "Gate_A", "Gate_A/stream:x.bin"):
            with self.subTest(name=name):
                self.write_archive({**self.entries, name: payload})
                with self.assertRaisesRegex(ValueError, "unsafe or foreign"):
                    self.restore()
                self.assertEqual(list((self.runtime / "worlds").iterdir()), [])
                self.assertEqual(staging_dirs(self.runtime), [])

    def test_extraction_is_staged_beside_worlds_never_inside(self):
        seen = []
        extractall = zipfile.ZipFile.extractall

        def spy(bundle, path=None, members=None, pwd=None):
            seen.append(Path(path))
            # The game's world list must not see the partial copy.
            self.assertEqual(list((self.runtime / "worlds").iterdir()), [])
            return extractall(bundle, path, members, pwd)

        with patch.object(zipfile.ZipFile, "extractall", spy):
            target = self.restore()
        self.assertEqual(len(seen), 1)
        staging = seen[0]
        self.assertEqual(staging.parent, self.runtime)
        self.assertTrue(staging.name.startswith(".world-archive-staging-"))
        self.assertFalse(staging.resolve().is_relative_to((self.runtime / "worlds").resolve()))
        self.assertFalse(staging.exists())
        self.assertEqual(world_fingerprint(target), self.fingerprint)

    def test_staging_is_removed_when_extractall_fails(self):
        def partial(bundle, path=None, members=None, pwd=None):
            (Path(path) / "Gate_A").mkdir()
            (Path(path) / "Gate_A" / "world_data.json").write_bytes(b"{")
            raise OSError("disk full")

        with patch.object(zipfile.ZipFile, "extractall", partial):
            with self.assertRaisesRegex(OSError, "disk full"):
                self.restore()
        self.assertEqual(staging_dirs(self.runtime), [])
        self.assertEqual(list((self.runtime / "worlds").iterdir()), [])

    def test_staging_is_removed_when_rename_fails(self):
        with patch.object(Path, "rename", side_effect=PermissionError("locked by a scanner")) as rename:
            with self.assertRaisesRegex(PermissionError, "locked"):
                self.restore()
        rename.assert_called_once_with(self.runtime / "worlds" / "Gate_A")
        self.assertEqual(staging_dirs(self.runtime), [])
        self.assertEqual(list((self.runtime / "worlds").iterdir()), [])

    def test_staging_is_removed_when_fingerprinting_fails(self):
        with patch.object(fixture_worlds, "world_fingerprint", side_effect=ValueError("fixture symlinks")):
            with self.assertRaisesRegex(ValueError, "fixture symlinks"):
                self.restore()
        self.assertEqual(staging_dirs(self.runtime), [])
        self.assertEqual(list((self.runtime / "worlds").iterdir()), [])

    def test_world_created_during_extraction_is_never_overwritten(self):
        extractall = zipfile.ZipFile.extractall
        target = self.runtime / "worlds" / "Gate_A"

        def racing(bundle, path=None, members=None, pwd=None):
            target.mkdir()
            (target / "world_data.json").write_text('{"other": true}', encoding="utf-8")
            return extractall(bundle, path, members, pwd)

        with patch.object(zipfile.ZipFile, "extractall", racing):
            with self.assertRaisesRegex(RuntimeError, "never overwritten"):
                self.restore()
        self.assertEqual((target / "world_data.json").read_text(encoding="utf-8"), '{"other": true}')
        self.assertEqual(staging_dirs(self.runtime), [])

    def test_lfs_pointer_is_refused_before_extraction(self):
        record = json.loads(self.manifest.read_text(encoding="utf-8"))["worlds"][0]
        self.archive.write_bytes(self.lfs_pointer(record["archive_sha256"]))
        with self.assertRaisesRegex(fixture_worlds.LfsPointerError, "git lfs pull"):
            self.restore()
        self.assertFalse(self.runtime.exists())


class VerifyManifestTest(ArchiveFixture, unittest.TestCase):
    def verify(self):
        return fixture_worlds.verify_manifest(self.manifest)

    def test_success_extracts_only_into_a_temporary_directory(self):
        seen = []
        extractall = zipfile.ZipFile.extractall

        def spy(bundle, path=None, members=None, pwd=None):
            seen.append(Path(path))
            return extractall(bundle, path, members, pwd)

        self.write_archive(self.entries, files=2, bytes=27)
        with patch.object(zipfile.ZipFile, "extractall", spy):
            results = self.verify()
        self.assertEqual([(r["archive"], r["world"], r["ok"]) for r in results], [("Gate_A.zip", "Gate_A", True)])
        self.assertIn("2 files, 27 bytes", results[0]["detail"])
        self.assertEqual(len(seen), 1)
        self.assertTrue(seen[0].resolve().is_relative_to(Path(tempfile.gettempdir()).resolve()))
        self.assertFalse(seen[0].exists())
        self.assertFalse(self.runtime.exists())
        self.assertEqual(sorted(p.name for p in self.fixtures.iterdir()), ["Gate_A.zip", "manifest.json"])

    def test_tampered_archive_fails(self):
        self.archive.write_bytes(self.archive.read_bytes() + b"tamper")
        [result] = self.verify()
        self.assertFalse(result["ok"])
        self.assertIn("pinned SHA-256", result["detail"])

    def test_wrong_fingerprint_fails(self):
        self.write_archive(self.entries, fingerprint="0" * 64)
        [result] = self.verify()
        self.assertFalse(result["ok"])
        self.assertIn("fingerprint " + self.fingerprint, result["detail"])

    def test_wrong_file_count_fails(self):
        self.write_archive(self.entries, files=3)
        [result] = self.verify()
        self.assertFalse(result["ok"])
        self.assertIn("has 2 files, manifest pins 3", result["detail"])

    def test_lfs_pointer_is_reported_clearly(self):
        record = json.loads(self.manifest.read_text(encoding="utf-8"))["worlds"][0]
        self.archive.write_bytes(self.lfs_pointer(record["archive_sha256"]))
        [result] = self.verify()
        self.assertFalse(result["ok"])
        self.assertIn("LfsPointerError", result["detail"])
        self.assertIn("un-fetched Git LFS pointer (its oid matches the pinned SHA-256)", result["detail"])
        self.assertIn('git lfs pull --include "', result["detail"])
        self.archive.write_bytes(self.lfs_pointer("f" * 64))
        [result] = self.verify()
        self.assertIn("its oid does not match", result["detail"])

    def test_every_record_is_checked_after_a_failure(self):
        good = self.write_archive(self.entries)
        missing = dict(good, world="Gate_B", archive="Gate_B.zip")
        unsafe = dict(good, world="Gate_C", archive="../Gate_A.zip")
        self.write_manifest([missing, unsafe, "not a record", good])
        results = self.verify()
        self.assertEqual([r["ok"] for r in results], [False, False, False, True])
        self.assertIn("pinned archive is missing", results[0]["detail"])
        self.assertIn("file name beside the manifest", results[1]["detail"])
        self.assertEqual(results[2]["archive"], "record 2")

    def test_intentional_generation_change_keeps_the_archived_terrain_pinned(self):
        old, new = "1" * 64, "2" * 64
        record = self.write_archive(self.entries, block_fingerprint=old)
        self.assertEqual(fixture_worlds.expected_generated_blocks(record), old)
        change = {"from": old, "to": new, "reason": "Fix river sealing"}
        record["generation_change"] = change
        fixture_worlds.check_record(record)
        self.assertEqual(fixture_worlds.expected_generated_blocks(record), new)
        self.assertEqual(record["block_fingerprint"], old)
        with patch.object(fixture_worlds, "block_fingerprint", return_value=new):
            with self.assertRaisesRegex(RuntimeError, "block fingerprint differs"):
                fixture_worlds.verify_archive(self.archive, record)

    def test_generation_change_rejects_stale_or_ambiguous_values(self):
        old, new = "1" * 64, "2" * 64
        record = self.write_archive(self.entries, block_fingerprint=old)
        valid = {"from": old, "to": new, "reason": "Fix river sealing"}
        for bad in (None, {}, dict(valid, to=old), dict(valid, to="bad"),
                    dict(valid, reason=" "), {**valid, "from": new}):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, "generation_change"):
                fixture_worlds.check_record(dict(record, generation_change=bad))
        del record["block_fingerprint"]
        with self.assertRaisesRegex(ValueError, "generation_change"):
            fixture_worlds.check_record(dict(record, generation_change=valid))

    def test_duplicate_records_fail(self):
        record = self.write_archive(self.entries)
        self.write_manifest([record, record])
        self.assertEqual([r["ok"] for r in self.verify()], [False, False])

    def test_cli_exit_codes(self):
        def run(*argv):
            out, err = io.StringIO(), io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                code = fixture_worlds.main(list(argv))
            return code, out.getvalue() + err.getvalue()

        code, output = run("--verify", "--manifest", str(self.manifest))
        self.assertEqual(code, 0, output)
        self.assertIn("PASS Gate_A.zip (Gate_A)", output)
        self.assertIn("1 verified, 0 failed", output)
        self.archive.write_bytes(self.lfs_pointer("0" * 64))
        code, output = run("--verify", "--manifest", str(self.manifest))
        self.assertEqual(code, 1)
        self.assertIn("FAIL Gate_A.zip (Gate_A): LfsPointerError", output)
        self.write_manifest([])
        code, output = run("--verify", "--manifest", str(self.manifest))
        self.assertEqual(code, 1)
        self.assertIn("pins no worlds", output)
        code, output = run("--verify", "--manifest", str(self.fixtures / "absent.json"))
        self.assertEqual(code, 1)
        with self.assertRaises(SystemExit) as stop:
            run("--manifest", str(self.manifest))
        self.assertEqual(stop.exception.code, 2)


class FingerprintTest(unittest.TestCase):
    def test_algorithm_is_pinned(self):
        with tempfile.TemporaryDirectory() as temp:
            world = Path(temp) / "World"
            (world / "chunks" / "empty").mkdir(parents=True)
            (world / "world_data.json").write_bytes(b"{}")
            (world / "chunks" / "-1_0_2.cchunk").write_bytes(b"chunk")
            (world / "chunks.json").write_bytes(b"[]")
            expected = hashlib.sha256()
            # Component order: "chunks/..." precedes "chunks.json"; directories add nothing.
            for name, payload in (("chunks/-1_0_2.cchunk", b"chunk"), ("chunks.json", b"[]"),
                                  ("world_data.json", b"{}")):
                expected.update(name.encode("utf-8") + b"\0" + hashlib.sha256(payload).digest())
            self.assertEqual(world_fingerprint(world), expected.hexdigest())


class ReExportTest(unittest.TestCase):
    def test_engine_smoke_run_reexports_the_same_functions(self):
        import engine_smoke_run
        for name in ("digest", "world_fingerprint", "archive_manifest_entry", "materialize_world_archive"):
            with self.subTest(name=name):
                self.assertIs(getattr(engine_smoke_run, name), getattr(fixture_worlds, name))


class RepositoryManifestTest(unittest.TestCase):
    def test_records_are_well_formed_and_archives_present(self):
        records = fixture_worlds.load_manifest(fixture_worlds.DEFAULT_MANIFEST)
        self.assertTrue(records)
        for record in records:
            with self.subTest(archive=record.get("archive")):
                fixture_worlds.check_record(record)
                # Either fetched content or an LFS pointer; --verify checks the bytes.
                self.assertTrue((fixture_worlds.DEFAULT_MANIFEST.parent / record["archive"]).is_file())


if __name__ == "__main__":
    unittest.main()
