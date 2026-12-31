"""Exercise the actual trace/receipt/PNG join without an image stack or GPU."""
import contextlib
import io
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

from gate import compare_views as views


def write(path, value):
    path.write_text(json.dumps(value), encoding="utf-8")


def update(path, **changes):
    write(path, {**views.read(path), **changes})


def png(index):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress((b"\0" + bytes([index, 0, 0]) * 8) * 8)) + chunk(b"IEND", b""))


def make_run(folder, run_id, *, shift=0.0, rotation=0.0):
    (folder / "captures").mkdir(parents=True, exist_ok=True)
    stock = folder / "config.stock.json"
    write(stock, {"render_distance_chunks": 4})
    bot = folder / "bot-route.json"
    write(bot, dict(schema="diagnostic-flight-route.v1", purpose="round_trip",
                    waypoints=[dict(position=[x, 6, 0], inspect=i != 0)
                               for i, x in enumerate((0, -304, 0))]))
    world = next(r for r in views.load_manifest(views.DEFAULT_MANIFEST) if r["world"] == "Gate_Shore")
    fixture = "EngineSmoke_" + run_id * 32
    write(folder / "route.json", dict(
        schema="engine-smoke-route.v1", gate_flight=True, world_source=world["world"],
        inspection_receipt_schema="diagnostic-capture-receipt.v1",
        fixture_world=fixture, command=["runner", "--world", fixture],
        bot_route_sha256=views.digest(bot), source_world_sha256=world["world_fingerprint"],
        prepared_world_sha256=world["world_fingerprint"],
        stock_config_sha256=views.digest(stock), config_sha256=views.digest(stock)))
    write(folder / "flight_sim_report.json", dict(
        world=fixture, resolution=[8, 8],
        diagnostic_bot=dict(inspection_capture_requested_n=24, inspection_capture_queued_n=24)))
    trace = []
    for i in range(24):
        path = folder / "captures" / f"inspection_{i:04}.png"
        payload = png(i)
        path.write_bytes(payload)
        checksum = 14695981039346656037
        for byte in payload:
            checksum = ((checksum ^ byte) * 1099511628211) & ((1 << 64) - 1)
        pose = dict(capture_id=i, position=[(-304 if i < 12 else 0) + shift, 6, 0],
                    yaw=rotation + 90 * (i % 12 // 3), pitch=-45 + 45 * (i % 3))
        trace.append(json.dumps(dict(**pose, state="inspect", waypoints_visited=i // 12 + 1,
                                     capture_request=1, forward=0, up=0, down=0)))
        write(path.with_suffix(".png.json"), dict(
            **pose, schema="diagnostic-capture-receipt.v1", frame_sequence=10 + i, capture_index=i,
            source="GL_BACK", width=8, height=8, png=path.name, png_fnv1a64=f"{checksum:016x}"))
    (folder / "diagnostic_bot.jsonl").write_text("\n".join(trace), encoding="utf-8")


class CompareViewsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.a, self.b = Path(tmp.name) / "a", Path(tmp.name) / "b"
        make_run(self.a, "a")
        make_run(self.b, "b")
        self.limits = [0.9] * 24
        mock = patch.object(views, "image_ssim", return_value=0.9)
        self.score = mock.start()
        self.addCleanup(mock.stop)

    def cli(self, *args):
        output = io.StringIO()
        with patch.object(sys, "argv", ["compare_views", str(self.a), str(self.b), *args]), \
                contextlib.redirect_stdout(output):
            code = views.main()
        return code, json.loads(output.getvalue())

    def test_calibration_only_without_limits_even_at_perfect_score(self):
        self.score.return_value = 1.0
        code, result = self.cli()
        self.assertEqual((code, result["status"]), (2, "UNTESTED"))
        self.assertEqual([row["capture_id"] for row in result["views"]], list(range(24)))
        self.assertTrue(all(row["minimum"] is None for row in result["views"]))

    def test_every_view_must_reach_its_own_minimum(self):
        path = self.a.parent / "limits.json"
        write(path, self.limits)
        code, result = self.cli("--thresholds", str(path))
        self.assertEqual((code, result["status"]), (0, "PASS"))
        self.assertEqual(self.score.call_count, 24)
        self.limits[-1] = 0.91
        write(path, self.limits)
        code, result = self.cli("--thresholds", str(path))
        self.assertEqual((code, result["status"]), (1, "FAIL"))
        self.assertEqual(result["views"][-1]["minimum"], 0.91)

    def test_invalid_thresholds_cannot_bypass_cli(self):
        for bad in ([], self.limits * 2, *([v] + self.limits[1:] for v in
                    (True, "1", None, 0, -1, 1.1, float("nan"), float("inf")))):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, "24 minimum"):
                views.compare(self.a, self.b, bad)
        self.score.assert_not_called()

    def test_reject_same_run_including_copied_directory(self):
        with self.assertRaisesRegex(ValueError, "different runs"):
            views.compare(self.a, self.a, self.limits)
        copy = shutil.copytree(self.a, self.a.parent / "copy")
        with self.assertRaisesRegex(ValueError, "same run"):
            views.compare(self.a, copy, self.limits)

    def test_reject_foreign_report_or_viewport(self):
        report = self.b / "flight_sim_report.json"
        update(report, resolution=[10, 8])
        with self.assertRaisesRegex(ValueError, "viewport"):
            views.compare(self.a, self.b, self.limits)
        shutil.copyfile(self.a / report.name, report)
        with self.assertRaisesRegex(ValueError, "flight report"):
            views.compare(self.a, self.b, self.limits)

    def test_reject_missing_or_substituted_png_and_legacy_receipts(self):
        image = self.b / "captures" / "inspection_0023.png"
        original = image.read_bytes()
        image.unlink()
        with self.assertRaisesRegex(ValueError, "24 verified"):
            views.compare(self.a, self.b, self.limits)
        image.write_bytes(png(0))
        with self.assertRaisesRegex(ValueError, "24 verified"):
            views.compare(self.a, self.b, self.limits)
        image.write_bytes(original)
        update(self.b / "route.json", inspection_receipt_schema=None)
        with self.assertRaisesRegex(ValueError, "24 verified"):
            views.compare(self.a, self.b, self.limits)
        self.score.assert_not_called()

    def test_reject_forged_identity_or_different_route(self):
        route = self.b / "route.json"
        original = views.read(route)
        for key in ("source_world_sha256", "prepared_world_sha256", "stock_config_sha256",
                    "config_sha256", "bot_route_sha256"):
            write(route, {**original, key: "f" * 64})
            with self.subTest(key=key), self.assertRaises(ValueError):
                views.compare(self.a, self.b, self.limits)
        bot = self.b / "bot-route.json"
        update(bot, relative=True)
        write(route, {**original, "bot_route_sha256": views.digest(bot)})
        with self.assertRaisesRegex(ValueError, "route or stock"):
            views.compare(self.a, self.b, self.limits)

    def test_partial_export_for_calibration_only(self):
        (self.b / "config.stock.json").unlink()
        update(self.b / "route.json", gate_flight=False)
        self.assertEqual(views.compare(self.a, self.b)["status"], "UNTESTED")
        with self.assertRaises((ValueError, FileNotFoundError)):
            views.compare(self.a, self.b, self.limits)

    def test_permit_small_drift_and_wrap_yaw_reject_unrelated_views(self):
        make_run(self.b, "b", shift=0.25, rotation=359)
        result = views.compare(self.a, self.b, self.limits)
        self.assertEqual(result["status"], "PASS")
        self.assertEqual(result["views"][0]["position_delta_blocks"], 0.25)
        self.assertEqual(result["views"][0]["angle_delta_deg"], 1)
        for shift, rotation in ((2, 0), (0, 90)):
            make_run(self.b, "b", shift=shift, rotation=rotation)
            with self.subTest(shift=shift), self.assertRaisesRegex(ValueError, "camera"):
                views.compare(self.a, self.b, self.limits)

    def test_invalid_score_cannot_pass(self):
        for value in (float("nan"), float("inf"), 1.1):
            self.score.return_value = value
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "invalid SSIM"):
                views.compare(self.a, self.b, self.limits)


if __name__ == "__main__":
    unittest.main()
