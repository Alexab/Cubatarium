"""Contract and coverage tests for the offline shader gate (no glslang or GPU)."""
import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import validate_shaders as vs


class ShaderTreeTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def file_units(self):
        return vs.collect_file_units("INTERFACE", self.root / "shaders", self.root)

    def programs(self, code):
        self.write("src/demo.cpp", code)
        return vs.collect_programs(vs.load_sources(self.root), "INTERFACE", self.root)


class ReservedWordLintTest(unittest.TestCase):
    def test_flags_reserved_identifiers(self):
        text = "#version 300 es\nvoid main() {\n  highp uint packed;\n  float sample = 1.0;\n}\n"
        findings = vs.reserved_word_findings(text)
        self.assertEqual(findings, ["line 3: reserved word 'packed'",
                                    "line 4: reserved word 'sample'"])

    def test_ignores_comments_and_legal_qualifiers(self):
        text = ("#version 430 core\n// packed light here\n/* sample */\n"
                "layout(packed) uniform Block { float x; };\nsample smooth in vec2 uv;\n"
                "sample out vec2 uv2;\nsubroutine void paint();\n"
                "uint packedLight;\n")
        self.assertEqual(vs.reserved_word_findings(text), [])

    def test_comments_separate_tokens_and_preserve_line_numbers(self):
        found = vs.reserved_word_findings("// /*\nuint/**/packed;\n/*\n*/ float filter;")
        self.assertEqual(found, ["line 2: reserved word 'packed'", "line 4: reserved word 'filter'"])

    def test_later_keywords_are_not_portable_identifiers(self):
        words = ("buffer precise patch coherent restrict readonly writeonly atomic_uint "
                 "shared volatile row_major subroutine").split()
        for version in ("330 core", "300 es"):
            for word in words:
                with self.subTest(version=version, word=word):
                    findings = vs.reserved_word_findings(f"#version {version}\nuint {word} = 0u;")
                    self.assertEqual(len(findings), 1)
                    self.assertIn(f"'{word}'", findings[0])

    def test_qualifiers_and_types_are_not_identifiers(self):
        body = ("layout(row_major) uniform B { mat4 model; };\n"
                "coherent restrict readonly buffer Data { uint id; };\n"
                "shared uint localCount;\nlayout(binding=0) uniform atomic_uint count;\n"
                "precise vec4 pos;\npatch out float radius;")
        for version in ("330 core", "430 core", "300 es", "310 es"):
            self.assertEqual(vs.reserved_word_findings(f"#version {version}\n{body}"), [])


class DefineInjectionTest(ShaderTreeTest):
    def test_defines_follow_version_line(self):
        out = vs.apply_greedy_preamble("#version 330 core\nvoid main(){}\n", ["A 1", "B 2"])
        self.assertEqual(out, "#version 330 core\n#define A 1\n#define B 2\nvoid main(){}\n")

    def test_both_files_need_the_exact_prefix_for_compilation_and_linking(self):
        vertex, fragment = ("shaders/" + name for name in vs.GREEDY_PAIR)
        for broken in (vertex, fragment):
            for path in (vertex, fragment):
                self.write(path, (" " if broken == path else "") + "#version 330 core\n")
            units, _, problems, warnings = self.file_units()
            self.assertFalse(problems)
            self.assertEqual(len(warnings), 1)
            self.assertEqual([u.defines for u in units], [[], []])
            programs, problems, _ = self.programs(f'CreateShader("pair", "{vertex}", "{fragment}");')
            self.assertFalse(problems)
            self.assertEqual([p.defines for p in programs], [[]])
        with self.assertRaises(ValueError):
            vs.apply_greedy_preamble("\ufeff#version 330 core\n", ["A 1"])


class ShaderIncludeTest(ShaderTreeTest):
    def test_expands_common_include_for_desktop_and_gles(self):
        self.write("shaders/common/helper.glsl", "float helperFn() { return 1.0; }\n")
        self.write("shaders/fshader_demo.glsl", '#version 330 core\n#include "common/helper.glsl"\nvoid main(){}\n')
        self.write("shaders/gles/fshader_demo.glsl", '#version 300 es\n#include "common/helper.glsl"\nvoid main(){}\n')
        units, _, problems, _ = self.file_units()
        self.assertFalse(problems)
        self.assertEqual([u.name for u in units], ["shaders/fshader_demo.glsl", "shaders/gles/fshader_demo.glsl"])
        for u in units:
            self.assertIn("float helperFn()", u.text)
            self.assertNotIn("#include", u.text)

    def test_missing_and_cyclic_includes_fail(self):
        self.write("shaders/fshader_missing.glsl", '#version 330 core\n#include "common/nope.glsl"\nvoid main(){}\n')
        _, _, problems, _ = self.file_units()
        self.assertIn("shaders/fshader_missing.glsl", problems)
        self.write("shaders/common/a.glsl", '#include "common/b.glsl"\n')
        self.write("shaders/common/b.glsl", '#include "common/a.glsl"\n')
        self.write("shaders/fshader_cycle.glsl", '#version 330 core\n#include "common/a.glsl"\nvoid main(){}\n')
        _, _, problems, _ = self.file_units()
        self.assertIn("shaders/fshader_cycle.glsl", problems)

    def test_parent_traversal_include_rejected(self):
        self.write("shaders/fshader_escape.glsl", '#version 330 core\n#include "../outside.glsl"\nvoid main(){}\n')
        _, _, problems, _ = self.file_units()
        self.assertIn("shaders/fshader_escape.glsl", problems)

    def test_preamble_cannot_silently_drift(self):
        manager = (vs.ROOT / vs.SHADER_MANAGER).read_text(encoding="utf-8")
        self.write(vs.SHADER_MANAGER, manager)
        self.assertEqual(vs.check_shipping_preamble(self.root), [])
        define = vs.GREEDY_DEFINE_LINE
        for before, after in (
                (define, ""),
                (define, define + "\n" + define),
                (define, define + "\n" + r'preamble += "\n#define EXTRA 1";'),
                (define, "if (unexpected)\n" + define),
                ("&& fragmentSource.rfind", "|| fragmentSource.rfind"),
                ("fragmentSource.replace(", "// fragmentSource.replace(")):
            with self.subTest(change=after):
                self.assertIn(before, manager)
                self.write(vs.SHADER_MANAGER, manager.replace(before, after))
                self.assertTrue(vs.check_shipping_preamble(self.root))


class StageInferenceTest(unittest.TestCase):
    def test_file_stages(self):
        self.assertEqual(vs.stage_for_file(Path("vshader_greedy.glsl")), "vert")
        self.assertEqual(vs.stage_for_file(Path("fshader_sky.glsl")), "frag")
        self.assertEqual(vs.stage_for_file(Path("gui_textured_v.glsl")), "vert")
        self.assertEqual(vs.stage_for_file(Path("item_surface.frag")), "frag")
        self.assertEqual(vs.stage_for_file(Path("fluid_column_scan.comp")), "comp")
        self.assertIsNone(vs.stage_for_file(Path("README.md")))

    def test_literal_stages(self):
        self.assertEqual(vs.stage_for_literal("layout(local_size_x=64) in; /* discard */"), "comp")
        self.assertEqual(vs.stage_for_literal("out vec2 uv; void main(){gl_Position=vec4(0);}"), "vert")
        for code in ("// gl_Position\nlayout(location=0) flat out highp vec4 color;",
                     "out vec4 color;", "void main(){discard;}", "gl_FragColor=x;", "gl_FragDepth=z;"):
            self.assertEqual(vs.stage_for_literal(code), "frag")

    def test_missing_and_conflicting_evidence_remain_unknown(self):
        for code in ("void helper(out vec4 value) {}", "/* gl_Position */ void main(){}",
                     "gl_Position = vec4(0); discard;", "layout(local_size_z=8) in; out vec4 color;"):
            self.assertIsNone(vs.stage_for_literal(code))


class CoverageContractTest(ShaderTreeTest):
    def test_unrecognised_file_stage_is_a_failure(self):
        self.write("shaders/nested/surface.glsl", "void main() {}")
        units, skipped, problems, _ = self.file_units()
        self.assertFalse(units)
        self.assertFalse(skipped)
        self.assertIn("shaders/nested/surface.glsl", problems)

    def test_known_assembly_exempts_one_exact_line_only(self):
        known = 'const std::string version="#version 330 core";'
        self.write(vs.SHADER_MANAGER, "\n".join((
            "  " + known,
            known.replace("330", "430"),
            'auto shader = R"glsl(#version 330 core\nout vec4 c; // ")"\n)glsl";',
            r'auto a = "prefix\n#version 330 core\n";',
            'auto b = R"tag(prefix #version 330 core)tag";',
            'auto c = R"(#version 330 core\nvoid main() {})";',
            '#define D "# version 330 core"',
            '// "#version 440 core"',
        )))
        units, uncovered = vs.collect_literal_units(self.root)
        self.assertEqual([u.stage for u in units], ["frag"])
        self.assertEqual(uncovered[f"{vs.SHADER_MANAGER}:1"], vs.KNOWN_ASSEMBLED[vs.SHADER_MANAGER, known])
        self.assertEqual({name for name, why in uncovered.items() if why.startswith("UNKNOWN")},
                         {f"{vs.SHADER_MANAGER}:{n}" for n in (2, 6, 7, 8, 10)})

    def test_face_mask_matches_both_versions_and_detects_constant_drift(self):
        for path in (vs.FACE_MASK_SOURCE, vs.FACE_VISIBILITY_SOURCE):
            self.write(path, (vs.ROOT / path).read_text(encoding="utf-8"))
        units, consumed, problems = vs.face_mask_units(self.root)
        self.assertFalse(problems)
        self.assertEqual([u.stage for u in units], ["comp", "comp"])
        self.assertTrue(units[0].text.startswith("#version 430\n"))
        self.assertTrue(units[1].text.startswith("#version 310 es\nprecision highp float;\nprecision highp int;\n"))
        for unit in units:
            self.assertIn("const uint FACE_KNOWN = 65536u;", unit.text)
            self.assertIn("uint cubeFaceDecision(", unit.text)
            self.assertIn("void main()", unit.text)
        self.assertEqual(vs.collect_literal_units(self.root, consumed=consumed), ([], {}))
        source = (self.root / vs.FACE_VISIBILITY_SOURCE).read_text(encoding="utf-8")
        self.write(vs.FACE_VISIBILITY_SOURCE, source.replace('"FACE_HALO"', '"FACE_PAD"'))
        units, consumed, problems = vs.face_mask_units(self.root)
        self.assertFalse(units)
        self.assertFalse(consumed)
        self.assertTrue(any("FACE_PAD" in p for p in problems))


class RuntimeProgramTest(ShaderTreeTest):
    def test_paths_follow_the_platform_branch_and_greedy_transform(self):
        for path in ("vshader_greedy.glsl", "fshader_greedy.glsl", "alternate.vert",
                     "gles/vshader_greedy.glsl", "gles/fshader_greedy.glsl", "gles/alternate.frag"):
            self.write("shaders/" + path, "#version 330 core\n" + vs.INTERFACE_MARKER)
        programs, problems, notes = self.programs("""
            manager->CreateShader("indexed", "shaders/vshader_greedy.glsl", "shaders/fshader_greedy.glsl");
            program.CreateFromFiles(
            #if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
                "shaders/vshader_greedy.glsl", "shaders/alternate.frag");
            #else
                "shaders/alternate.vert", "shaders/fshader_greedy.glsl");
            #endif
        """)
        self.assertFalse(problems or notes)
        self.assertEqual({(p.vertex, p.fragment) for p in programs}, {
            ("shaders/vshader_greedy.glsl", "shaders/fshader_greedy.glsl"),
            ("shaders/alternate.vert", "shaders/fshader_greedy.glsl"),
            ("shaders/gles/vshader_greedy.glsl", "shaders/gles/fshader_greedy.glsl"),
            ("shaders/gles/vshader_greedy.glsl", "shaders/gles/alternate.frag"),
        })
        for p in programs:
            for stage in (p.vertex_text, p.fragment_text):
                self.assertIn("INTERFACE", stage)
                self.assertEqual("#define " + vs.GREEDY_DEFINE in stage, p.vertex == "shaders/vshader_greedy.glsl")

    def test_link_literal_pairs_and_report_unresolved_arguments(self):
        programs, problems, notes = self.programs('''
            const char *vert() { return R"glsl(#version 330 core
            void main(){gl_Position=vec4(1);})glsl"; }
            void render() {
              const char *frag = R"(#version 330 core
              out vec4 fc; void main(){fc=vec4(1);})";
              manager.CreateShaderFromStrings("x", vert(), frag);
              other.CreateFromStrings(vert(), unknown());
            }
        ''')
        self.assertFalse(problems)
        self.assertEqual([p.config for p in programs], ["desktop+gles"])
        self.assertIn("gl_Position", programs[0].vertex_text)
        self.assertIn("out vec4 fc", programs[0].fragment_text)
        self.assertTrue(any("UNPAIRED" in n for n in notes.values()))

    def test_direct_gl_link_uses_attached_literals_without_injection(self):
        programs, problems, notes = self.programs('''
            const char *vert = R"(#version 330 core
            void main(){gl_Position=vec4(1);})";
            const char *frag = R"(#version 330 core
            /* CUBATARIUM_SECTION_LIGHT_INTERFACE */
            out vec4 fc; void main(){fc=vec4(1);})";
            glShaderSource(v, 1, &vert, NULL);
            glShaderSource(f, 1, &frag, nullptr);
            glAttachShader(text, f);
            glAttachShader(text, v);
            glLinkProgram(text);
        ''')
        self.assertFalse(problems or notes)
        self.assertEqual([p.config for p in programs], ["desktop+gles"])
        self.assertIn("gl_Position", programs[0].vertex_text)
        self.assertIn(vs.INTERFACE_MARKER, programs[0].fragment_text)

    def test_link_failure_fails_the_gate_and_appears_in_report(self):
        report = self.root / "report.json"
        program = vs.Program("desktop", "files", "a.vert", "b.frag")
        work = vs.Plan([], [program], {}, {}, {}, [], {})
        with patch.object(vs, "plan", return_value=work), \
                patch.object(vs, "find_glslang", return_value="glslang"), \
                patch.object(vs, "_run", return_value=(1, "type mismatch")) as run, \
                contextlib.redirect_stdout(io.StringIO()):
            result = vs.main(["--json", str(report)])
        self.assertEqual(run.call_args.args[0][:2], ["glslang", "-l"])
        self.assertEqual(result, 1)
        summary = json.loads(report.read_text(encoding="utf-8"))
        self.assertEqual(summary["status"], "FAIL")
        self.assertEqual(summary["results"][0]["log"], "type mismatch")


class RepositoryCoverageTest(unittest.TestCase):
    """The production interface literal and every shader file stay discoverable."""

    @classmethod
    def setUpClass(cls):
        cls.work = vs.plan()

    def test_interface_is_extracted_and_expands_marker(self):
        interface = vs.section_light_interface()
        self.assertIn("bool sectionLightFetch(", interface)
        expanded = vs.expand_interface("a\n" + vs.INTERFACE_MARKER + "\nb", interface)
        self.assertNotIn(vs.INTERFACE_MARKER, expanded)

    def test_every_shader_file_is_compiled_or_explicitly_skipped(self):
        units, skipped = self.work.units, self.work.skipped
        self.assertLessEqual(skipped.keys(), vs.SKIP_FILES.keys())
        names = {u.name.split(" [")[0] for u in units}
        included_rel_paths = set()
        for path in vs.SHADERS.rglob("*"):
            if path.is_file() and not vs.is_shader_include_file(path, vs.SHADERS):
                for line in path.read_text(encoding="utf-8").splitlines():
                    match = vs._INCLUDE_LINE.match(line)
                    if match:
                        inc = match.group(1)
                        for cand in (path.parent / inc, vs.SHADERS / inc):
                            if cand.is_file():
                                included_rel_paths.add(cand.relative_to(vs.ROOT).as_posix())
                                break
        for path in vs.SHADERS.rglob("*"):
            if path.is_file():
                rel = path.relative_to(vs.ROOT).as_posix()
                if vs.is_shader_include_file(path, vs.SHADERS):
                    self.assertIn(rel, included_rel_paths, f"orphan shader include: {rel}")
                else:
                    self.assertTrue(rel in names or rel in skipped, rel)
        variants = [u.defines for u in units if u.name.startswith("shaders/fshader_greedy.glsl")]
        self.assertEqual(variants, [[], [vs.GREEDY_DEFINE]])

    def test_no_unknown_assembled_sources(self):
        self.assertFalse(self.work.problems, self.work.problems)
        unknown = [n for n, reason in self.work.uncovered.items() if reason.startswith("UNKNOWN")]
        self.assertEqual(unknown, [])

    def test_runtime_programs_include_shared_fragment_and_paired_literals(self):
        programs = self.work.programs
        self.assertEqual({p.config for p in programs if "TextRenderer.cpp:" in p.vertex}, {"desktop", "gles"})
        self.assertTrue(any("GeometryEngine.cpp:" in p.vertex and p.kind == "literals" for p in programs))
        self.assertEqual({p.vertex for p in programs if p.fragment == "shaders/fshader_greedy.glsl"},
                         {"shaders/" + name for name in
                          ("vshader_greedy.glsl", "vshader_packed_greedy.glsl", "vshader_cross_instanced.glsl")})
        self.assertTrue(any(p.fragment == "shaders/gles/fshader_instanced_face.glsl" for p in programs))


if __name__ == "__main__":
    unittest.main()
