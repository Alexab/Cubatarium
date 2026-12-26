"""Small portable-installer tests, no application or operating-system install."""

import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch
import zipfile

import check_portable as portable


class PortableInstallTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.exe = self.root / "sample"
        self.exe.write_bytes(b"fixture")
        self.output = self.root / "installed"
        self.inputs = {"bin/Cubatarium.exe": self.exe, "bin/config.json": portable.ROOT / "config.json.example"}
        self.archive = self.root / "payload.zip"
        with zipfile.ZipFile(self.archive, "x") as archive:
            for name, path in self.inputs.items():
                archive.write(path, name)

    def test_isolated_writable_install_and_no_reuse(self):
        with patch.object(portable, "release", return_value=portable.file_hash(self.exe)), \
                patch.object(portable, "expected_files", return_value=self.inputs), \
                patch.object(portable.stage.sound_pack, "check_installed") as verify_audio, \
                patch.object(portable.stage.music_pack, "verify") as verify_music:
            digest = portable.file_hash(self.archive)
            report = portable.install(self.archive, digest, self.output)
            self.assertTrue(report["writable"])
            self.assertEqual(report["native_setup"], "UNTESTED")
            verify_audio.assert_called_once_with(self.output / "bin/audio/sounds")
            verify_music.assert_called_once_with(self.output / "bin/audio/music", self.output / "bin/content")
            with self.assertRaises(FileExistsError):
                portable.install(self.archive, digest, self.output)

    def test_music_comes_from_release_assets(self):
        with patch.object(portable.subprocess, "check_output", return_value=b""), \
                patch.object(portable.stage.sound_pack, "check_installed", return_value=[]), \
                patch.object(portable.stage.music_pack, "verify", return_value=["beach.mp3"]):
            files = portable.expected_files()
        self.assertEqual(files["bin/audio/music/beach.mp3"], portable.ROOT / "packaging/audio/music/beach.mp3")

    def test_changed_transfer_does_not_create_folder(self):
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            portable.install(self.archive, "0" * 64, self.output)
        self.assertFalse(self.output.exists())

    def test_unlisted_member_rejected_before_extraction(self):
        with zipfile.ZipFile(self.archive, "a") as archive:
            archive.writestr("../outside", b"unlisted")
        with self.assertRaisesRegex(ValueError, "archive entries"):
            portable.extract(self.archive, self.output, self.inputs)
        self.assertFalse(self.output.exists())
        self.assertFalse((self.root / "outside").exists())

    def test_same_size_corruption_and_private_data_are_rejected(self):
        portable.extract(self.archive, self.output, self.inputs)
        (self.output / "bin/Cubatarium.exe").write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "differs from source"):
            portable.verify_files(self.output, self.inputs)
        (self.output / "bin/users.json").write_text("{}")
        with self.assertRaisesRegex(ValueError, "inventory"):
            portable.verify_files(self.output, self.inputs)


if __name__ == "__main__":
    unittest.main()
