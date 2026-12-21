"""The pinned sound pack must match the manifest the game reads."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("sound_pack", ROOT / "tools/audio/sound_pack.py")
sound_pack = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sound_pack)


class SoundPackTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.pack = self.root / "pack"
        self.source = self.root / "source"
        self.sounds = self.root / "sounds.json"
        self.declare("a/1.wav", "b/2.wav")
        for name, data in (("a/1.wav", b"first"), ("b/2.wav", b"second")):
            path = self.source / name
            path.parent.mkdir(parents=True)
            path.write_bytes(data)

    def declare(self, *files):
        self.sounds.write_text(json.dumps({"sets": [{"name": "x", "files": list(files)}]}),
                               encoding="utf-8")

    def build(self):
        return sound_pack.build(self.source, self.pack, self.sounds)

    def test_round_trip_is_reproducible(self):
        first = self.build()
        self.assertEqual(first, self.build())
        self.assertEqual(first, sound_pack.verify(self.pack, self.sounds))
        target = self.root / "installed"
        self.assertEqual(2, sound_pack.install(target, self.pack, self.sounds))
        self.assertEqual(0, sound_pack.install(target, self.pack, self.sounds))
        self.assertEqual(["a/1.wav", "b/2.wav"],
                         sound_pack.check_installed(target, self.pack, self.sounds))

    def test_missing_or_changed_clip_blocks_a_release(self):
        self.build()
        target = self.root / "installed"
        with self.assertRaisesRegex(ValueError, "2 of 2"):
            sound_pack.check_installed(target, self.pack, self.sounds)
        sound_pack.install(target, self.pack, self.sounds)
        (target / "a/1.wav").write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "1 of 2"):
            sound_pack.check_installed(target, self.pack, self.sounds)

    def test_install_keeps_a_different_local_clip(self):
        self.build()
        target = self.root / "installed/a/1.wav"
        target.parent.mkdir(parents=True)
        target.write_bytes(b"mine")
        with self.assertRaisesRegex(ValueError, "--replace"):
            sound_pack.install(self.root / "installed", self.pack, self.sounds)
        self.assertEqual(b"mine", target.read_bytes())
        self.assertFalse((self.root / "installed/b").exists())
        sound_pack.install(self.root / "installed", self.pack, self.sounds, replace=True)
        self.assertEqual(b"first", target.read_bytes())

    def test_new_set_needs_a_recording(self):
        self.build()
        self.declare("a/1.wav", "b/2.wav", "c/3.wav")
        with self.assertRaisesRegex(ValueError, "c/3.wav"):
            sound_pack.verify(self.pack, self.sounds)

    def test_rejects_unsafe_paths_and_changed_archive(self):
        for name in ("../x.wav", "/x.wav", "C:/x.wav", "a\\x.wav"):
            with self.subTest(name=name):
                self.declare(name)
                with self.assertRaisesRegex(ValueError, "unsafe"):
                    sound_pack.declared_files(self.sounds)
        self.declare("a/1.wav", "b/2.wav")
        self.build()
        with (self.pack / "sounds.zip").open("ab") as archive:
            archive.write(b"x")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            sound_pack.verify(self.pack, self.sounds)


if __name__ == "__main__":
    unittest.main()
