"""Release music must cover every default biome and keep the shipped levels."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from audio import music_pack


class MusicPackTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.music = self.root / "music"
        self.music.mkdir()
        self.pin = self.root / "music.json"
        self.manifest = self.root / "audio/music_manifest.json"
        self.manifest.parent.mkdir()
        biomes = self.root / "worldgen_packs/default/biomes"
        biomes.mkdir(parents=True)
        self.playlist = {"gain": 0.32, "crossfade_seconds": 3, "contexts": {}}
        self.registry = {"schema": music_pack.SCHEMA, "files": {}}
        for key in ["overworld"] + [f"biome_{i}" for i in range(17)]:
            if key != "overworld":
                (biomes / (key + ".json")).write_text(json.dumps({"id": key}))
            name = key + ".mp3"
            self.playlist["contexts"][key] = [name]
            (self.music / name).write_bytes(key.encode())
            self.registry["files"][name] = hashlib.sha256(key.encode()).hexdigest()

    def verify(self):
        self.manifest.write_text(json.dumps(self.playlist))
        self.pin.write_text(json.dumps(self.registry))
        return music_pack.verify(self.music, self.root, self.pin)

    def test_exact_inventory(self):
        self.assertEqual(self.verify(), sorted(self.registry["files"]))
        private = self.music / "private.mp3"
        private.write_bytes(b"personal")
        with self.assertRaisesRegex(ValueError, "inventory"):
            self.verify()
        private.unlink()
        (self.music / "overworld.mp3").unlink()
        with self.assertRaisesRegex(ValueError, "inventory"):
            self.verify()

    def test_changed_bytes_and_lfs_pointer(self):
        for data in (b"OVERWORLD", b"version https://git-lfs.github.com/spec/v1\n"):
            (self.music / "overworld.mp3").write_bytes(data)
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                self.verify()

    def test_duplicate_recording(self):
        files = self.registry["files"]
        files["overworld.mp3"] = files["biome_1.mp3"]
        with self.assertRaisesRegex(ValueError, "distinct"):
            self.verify()

    def test_wrong_biome_or_night_override(self):
        for key in ("night", "biome_0"):
            with patch.dict(self.playlist["contexts"], {key: ["overworld.mp3"]}):
                with self.assertRaisesRegex(ValueError, "biomes"):
                    self.verify()

    def test_wrong_levels(self):
        for key in ("gain", "crossfade_seconds"):
            with patch.dict(self.playlist, {key: 1.0}):
                with self.assertRaisesRegex(ValueError, "gain"):
                    self.verify()

    def test_install_preserves_personal_recordings(self):
        target = self.root / "local"
        names = self.verify()
        with patch.object(music_pack, "MUSIC", self.music), patch.object(music_pack, "verify", return_value=names):
            music_pack.install(target)
            music_pack.install(target)
            self.assertEqual(len(list(target.iterdir())), 18)
            local = target / "overworld.mp3"
            local.write_bytes(b"personal")
            with self.assertRaisesRegex(ValueError, "Keeping"):
                music_pack.install(target)
            self.assertEqual(local.read_bytes(), b"personal")


if __name__ == "__main__":
    unittest.main()
