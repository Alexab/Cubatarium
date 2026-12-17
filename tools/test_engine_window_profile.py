import json
from pathlib import Path
import tempfile
import unittest
from engine_window_profile import sample


class WindowProfileTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "window.jsonl"
        self.size = [2560, 1440]
        self.first = dict(frame=6, client=self.size, framebuffer=self.size,
                          viewport=[0, 0, *self.size], target=0, scale=[1.25, 1.25],
                          eye=[21, 64, -1], angles=[180, -25])

    def check(self, *rows):
        self.path.write_text("".join(json.dumps(row)+"\n" for row in rows))
        return sample(self.path, self.size)["status"]

    def test_exact(self):
        self.assertEqual(self.check(self.first, dict(self.first, frame=7), {"frames":2}), "PASS")
        self.assertEqual(sample(self.path, [1280,720])["status"], "FAIL")

    def test_changed_frame(self):
        for key, value in (("client",[1280,720]), ("framebuffer",[1280,720]),
                           ("viewport",[1,0,*self.size]), ("target",3), ("frame",8),
                           ("eye",[0,None,1]), ("angles",[float("inf"),1]), ("scale",[1,1])):
            with self.subTest(field=key):
                second = dict(self.first,frame=7)
                second[key] = value
                self.assertEqual(self.check(self.first, second, {"frames":2}), "FAIL")

    def test_missing_or_truncated(self):
        self.assertEqual(sample(self.path,self.size)["status"], "FAIL")
        for rows in ([self.first], [{"frames":0}], [self.first,{"frames":2}],
                     [self.first,{"frames":1},self.first], [None]):
            self.assertEqual(self.check(*rows), "FAIL")
