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
