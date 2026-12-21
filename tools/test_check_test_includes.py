import tempfile
import unittest
from pathlib import Path

import check_test_includes


class TestIncludeBoundary(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def put(self, rel, source):
        file = self.root / rel
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(source, encoding="utf-8")

    def test_allowed_implementations_do_not_exempt_headers(self):
        for rel in ["Test/A.cpp", "App/QA/A.cpp", *check_test_includes.QA_SOURCES]:
            self.put(rel, '#include "Test/A.h"\n')
        self.assertEqual(check_test_includes.check(self.root, set()), [])
        self.put("App/QA/Public.h", '#include "Test/Leak.h"')
        self.assertEqual(list(check_test_includes.dependencies(self.root)),
                         [("App/QA/Public.h", "Test/Leak.h", 1)])

    def test_relative_paths_comments_and_raw_strings(self):
        self.put("App/Ui/Screen.hpp",
                 '// #include "Test/Fake.h"\n'
                 'auto doc = R"example(\n#include "Test/Example.h"\n)example";\n'
                 '/* #include "Test/Block.h" */\n'
                 ' # include /*reason*/ <../../Test/Probe.h>\n'
                 '#include "Test\\Native\\Capture.h"\n'
                 '#include "UI/Test.h"\n')
        self.assertEqual(list(check_test_includes.dependencies(self.root)), [
            ("App/Ui/Screen.hpp", "Test/Probe.h", 6),
            ("App/Ui/Screen.hpp", "Test/Native/Capture.h", 7),
        ])

    def test_only_exact_pairs_are_allowed_and_removals_expire(self):
        legacy = {("App/Old.cpp", "Test/Old.h")}
        self.put("App/Old.cpp", '#include "Test/Old.h"')
        self.assertEqual(check_test_includes.check(self.root, legacy), [])
        self.put("App/Old.cpp", '#include "Test/New.h"')
        self.put("App/New.cpp", '#include "Test/Old.h"')
        issues = check_test_includes.check(self.root, legacy)
        self.assertEqual(len(issues), 3)
        self.assertIn("obsolete", issues[-1])


if __name__ == "__main__":
    unittest.main()
