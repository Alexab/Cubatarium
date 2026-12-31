"""Exercise the G0 size check against a real index without touching the checkout."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from check_large_files import MAX_BYTES, check


class GitSizeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.git("init", "--quiet")

    def git(self, *args, data=None):
        return subprocess.check_output(["git", *args], input=data, cwd=self.root)

    def stage(self, path, data):
        oid = self.git("hash-object", "-w", "--stdin", data=data).decode().strip()
        self.git("update-index", "--add", "--cacheinfo", "100644", oid, path)
        return oid

    def test_limit_counts_staged_bytes(self):
        self.stage("allowed", b"a" * MAX_BYTES)
        self.stage("папка/a b.dat", b"b" * (MAX_BYTES + 1))
        self.assertEqual(check(self.root, {}), [("папка/a b.dat", MAX_BYTES + 1)])

    def test_legacy_exception_is_for_one_path_and_revision(self):
        large = b"a" * (MAX_BYTES + 1)
        original = self.stage("old.bin", large)
        baseline = {"old.bin": original}
        self.assertEqual(check(self.root, baseline), [])
        self.stage("copy.bin", large)
        self.assertEqual(check(self.root, baseline), [("copy.bin", len(large))])
        self.stage("old.bin", b"b" * len(large))
        self.assertCountEqual(check(self.root, baseline),
                              [("old.bin", len(large)), ("copy.bin", len(large))])

    def test_hydrated_pointer_and_external_evidence(self):
        pointer = (b"version https://git-lfs.github.com/spec/v1\noid sha256:" +
                   b"0" * 64 + b"\nsize 2000000\n")
        self.stage("world.zip", pointer)
        for name in ("world.zip", "untracked.log"):
            (self.root / name).write_bytes(b"x" * (MAX_BYTES + 1))
        self.assertEqual(check(self.root, {}), [])

    def test_missing_object_is_a_check_failure(self):
        oid = self.stage("reference", b"x")
        missing = "a" * len(oid)
        self.git("update-index", "--add", "--cacheinfo", "100644", missing, "broken")
        with self.assertRaises(ValueError):
            check(self.root, {})


if __name__ == "__main__":
    unittest.main()
