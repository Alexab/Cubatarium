"""The Windows installer and CI must enforce the same stock settings."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("installer_stage", ROOT / "packaging/windows/installer/stage.py")
stage = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stage)


class ShippingConfigTest(unittest.TestCase):
    def test_published_defaults(self):
        stage.check_stock_config(ROOT / "config.json.example")

    def test_release_metadata(self):
        actual = stage.check_release_inputs()
        self.assertRegex(actual, r"^[0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?$")

    def test_invalid_installer_identity(self):
        project = (stage.OUT.parent / "Cubatarium.aip").read_text(encoding="utf-8-sig")
        license_text = (ROOT / "LICENSE").read_text(encoding="utf-8")
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        for key in ("CompanyName", "Copyright", "AppVersion", "GetCopyrightFromExe", "ShowPublisher"):
            with self.subTest(key=key):
                for broken in (project.replace(f"\n{key}=", f"\n{key}=bad"), project + f"\n{key}=\n"):
                    with self.assertRaisesRegex(ValueError, key):
                        stage.check_project(broken, license_text, cmake)

    def test_rejects_overrides_and_unsafe_defaults(self):
        changes = [
            ("render", "distance_fog_end_margin_blocks", 12),
            ("render", "distance_fog_start_ratio", 0.55),
            ("render", "distance_fog", False),
            ("render", "face_quads", False),
            ("render", "greedy_meshing", False),
            ("render", "batch_cache", False),
            ("render", "frustum_culling", False),
            ("ui", "show_performance", True),
            ("ui", "show_performance", 0),
            ("", "render_distance_chunks", 8),
        ]
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "config.json"
            for section, key, value in changes:
                with self.subTest(key=key, value=value):
                    config = json.loads((ROOT / "config.json.example").read_text(encoding="utf-8"))
                    (config[section] if section else config)[key] = value
                    path.write_text(json.dumps(config), encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, key):
                        stage.check_stock_config(path)


stamp_spec = importlib.util.spec_from_file_location("stamp_setup", stage.OUT.parent / "stamp_setup.py")
stamp = importlib.util.module_from_spec(stamp_spec)
stamp_spec.loader.exec_module(stamp)


class SetupMetadataTest(unittest.TestCase):
    def installer(self, path, *, signed=False):
        import struct
        header = bytearray(1024)
        header[:2] = b"MZ"
        struct.pack_into("<I", header, 60, 128)
        header[128:132] = b"PE\0\0"
        struct.pack_into("<H", header, 134, 1)
        struct.pack_into("<H", header, 148, 240)
        struct.pack_into("<H", header, 152, 0x20B)
        struct.pack_into("<2I", header, 152+240+16, 512, 512)
        if signed:
            struct.pack_into("<2I", header, 152+112+32, 1024, 8)
        path.write_bytes(header + b"PK\x03\x04test package\0trailer")
        return path.read_bytes()

    def test_exact_offset_and_contents(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "setup.exe"
            original = self.installer(path)
            def update(staged, data):
                with staged.open("r+b") as output:
                    output.seek(512)
                    output.write(data)
            with patch.object(stamp, "_write_version", update):
                stamp.stamp(path, b"version")
            self.assertEqual(path.read_bytes(), original[:512] + b"version" + original[519:])

    def test_never_moves_payload_or_replaces_signed_setup(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "setup.exe"
            original = self.installer(path)
            def grow(staged, data):
                staged.write_bytes(staged.read_bytes() + bytes(512))
            with patch.object(stamp, "_write_version", grow), self.assertRaisesRegex(ValueError, "move"):
                stamp.stamp(path, b"version")
            self.assertEqual(path.read_bytes(), original)
            original = self.installer(path, signed=True)
            with self.assertRaisesRegex(ValueError, "signed"):
                stamp.stamp(path, b"version")
            self.assertEqual(path.read_bytes(), original)

    def test_numeric_version(self):
        import struct
        raw = stamp.version_info("0.0.5", "Publisher", "Copyright")
        self.assertIn(struct.pack("<II", 0, 5 << 16), raw)
        self.assertIn("Publisher\0".encode("utf-16le"), raw)
        self.assertEqual(struct.unpack_from("<H", raw)[0], len(raw))
        with self.assertRaises(ValueError):
            stamp.version_info("1.2.3.65536", "Publisher", "Copyright")
