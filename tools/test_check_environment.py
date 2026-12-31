import unittest

import check_environment as lint


class EnvironmentLint(unittest.TestCase):
    def setUp(self):
        self.entry = '    {"CUBA_TRACE", Kind::Trace}, // reads=1\n'
        self.code = 'if (std::getenv("CUBA_TRACE")) run();'

    def issues(self, code, registry=None):
        return lint.check(self.entry if registry is None else registry, [("src/x.cpp", code)], {})

    def test_existing_read_and_comments(self):
        self.assertEqual(self.issues(self.code + '''
            // getenv("CUBA_SHADOW")
            /* std::getenv("CUBA_EXTRA") */
            auto example = R"x(getenv("CUBA_EXTRA"))x";
            auto text = "getenv(\\"CUBA_EXTRA\\")";
        '''), [])

    def test_extra_access_to_registered_variable(self):
        self.assertTrue(self.issues(self.code + '::getenv /* gap */ (\n"CUBA_TRACE");'))
        self.assertTrue(self.issues(self.code + 'getenv(key);'))
        self.assertTrue(self.issues(self.code + 'auto n = GetEnvironmentVariableW(L"CUBA_TRACE", p, s);'))
        self.assertTrue(self.issues(self.code + '_dupenv_s(&p, &sz, "CUBA_TRACE");'))

    def test_shared_reader_requires_registration(self):
        code = self.code + 'IsEnvironmentFlagEnabled("CUBATARIUM_NEW");'
        self.assertTrue(self.issues(code))
        entry = '    {"CUBATARIUM_NEW", Kind::Behavior}, // reads=0\n'
        self.assertEqual(self.issues(code, self.entry + entry), [])

    def test_duplicate_unused_malformed_or_stale_allowance(self):
        self.assertTrue(self.issues(self.code, self.entry * 2))
        self.assertTrue(self.issues("", self.entry))
        self.assertTrue(self.issues(self.code, self.entry.replace("Trace", "Unknown")))
        self.assertTrue(self.issues('IsEnvironmentFlagEnabled("CUBA_TRACE");'))


if __name__ == "__main__":
    unittest.main()
