#!/usr/bin/env python3
"""Offline GLSL validation gate (G0): compile and link every shipped shader with glslang.

Covers
  * every file under shaders/ (desktop 330/430 core, GLES 300/310 es, compute),
    with the production section-light interface expanded exactly like
    SectionLightBindingTable::ExpandShaderInterface and the runtime preamble of
    the indexed desktop greedy pair; that preamble contract is re-read from
    ShaderManager.cpp on every run (check_shipping_preamble);
  * every runtime program: CreateShader/CreateFromFiles call sites in src/
    (outside src/Test) are resolved per build configuration -- desktop, and
    GLES/Android with paths mapped to shaders/gles/<basename> like
    ResolveShaderPath -- and linked with ``glslangValidator -l``; vertex and
    fragment literals passed together to CreateShaderFromStrings /
    CreateFromStrings or directly through glShaderSource (TextRenderer) are
    linked as well (best effort; unpaired ones are noted);
  * self-contained raw-string GLSL literals in src/ that start with ``#version``,
    and FaceMaskComputeSource assembled offline for desktop and GLES;
  * every other C++ string literal containing ``#version`` must be listed in
    KNOWN_ASSEMBLED by (file, line text); otherwise it is UNKNOWN and fails;
  * a reserved-word lint over all of the above, because some drivers accept
    reserved identifiers (``packed``, ``sample``...) that others reject
    (commit 4722e77bf fixed an NVIDIA-only failure of exactly this kind).

No GPU is needed. Exit code 0 = every covered shader compiles and is lint-clean,
every runtime program links, and nothing is UNKNOWN.
Usage: python -B tools/validate_shaders.py [--glslang PATH] [--json REPORT] [--jobs N]
"""
from __future__ import annotations

import argparse
import bisect
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field, replace
from functools import cached_property
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "shaders"
INTERFACE_RELATIVE = "src/Render/Lighting/SectionLightBindingTable.cpp"
INTERFACE_SOURCE = ROOT / INTERFACE_RELATIVE
INTERFACE_MARKER = "/* CUBATARIUM_SECTION_LIGHT_INTERFACE */"
SHADER_MANAGER = "src/Render/Engine/ShaderManager.cpp"
CPP_SUFFIXES = (".cpp", ".cc", ".cxx", ".h", ".hpp", ".inl")

# UShaderProgram::CreateFromFiles (desktop only) replaces the leading
# GREEDY_VERSION of the indexed greedy pair with GREEDY_VERSION plus
# GREEDY_DEFINE, provided both files start with it at byte 0. The same
# fshader_greedy is linked without it to vshader_packed_greedy and
# vshader_cross_instanced, and GLES never gets it. The QHD/packet preambles are
# env-gated diagnostics, not shipped. check_shipping_preamble() fails the gate
# when ShaderManager.cpp no longer matches this.
GREEDY_PAIR = ("vshader_greedy.glsl", "fshader_greedy.glsl")
GREEDY_VERSION = "#version 330 core"
GREEDY_DEFINE = "CUBA_GREEDY_SURFACE_POINT 1"
GREEDY_DEFINE_LINE = r'preamble += "\n#define CUBA_GREEDY_SURFACE_POINT 1";'

# Runtime-assembled sources that are not compiled offline, keyed by (file,
# stripped line text), with what covers them. A new or edited line is UNKNOWN.
KNOWN_ASSEMBLED = {
    (SHADER_MANAGER, 'const std::string version="#version 330 core";'):
        "greedy-pair version guard; preamble contract checked by check_shipping_preamble",
    (SHADER_MANAGER, r'std::string preamble = packet ? "#version 430 core\n#define CUBA_WEST_WET_PACKET 1"'):
        "env-gated West wet packet preamble (diagnostic)",
    (SHADER_MANAGER, 'preamble = "#version 430 core";'):
        "env-gated QHD fragment probe preamble (diagnostic)",
    ("src/Render/Lighting/BoundSectionLightProbe.h",
     r'compile(GL_VERTEX_SHADER, "#version 330 core\nvoid main(){vec2 "'):
        "env-gated diagnostic probe",
    ("src/Render/Lighting/BoundSectionLightProbe.h", r'std::string("#version 330 core\n") +'):
        "env-gated diagnostic probe",
    ("src/World/Lighting/GpuLightTransport.cpp", r'extension_source = "#version 330 core\n"'):
        "GL<4.3 ARB-extension rewrite of the covered 430 literal",
}

# FaceMaskComputeSource(gles) = version + raw literal + CubeFaceVisibilityGlsl()
# + raw literal; it is assembled offline (face_mask_units). FACE_MASK_DEFINES
# are the define() names CubeFaceVisibilityGlsl() emitted when that assembly was
# written; any other set fails the gate until the assembly is re-checked.
FACE_MASK_SOURCE = "src/Render/Mesh/FaceMaskComputeSource.h"
FACE_VISIBILITY_SOURCE = "src/World/Mesh/Contracts/CubeFaceVisibility.h"
FACE_MASK_DEFINES = frozenset({
    "FACE_HALO", "FACE_ID", "FACE_KNOWN", "FACE_TRANSPARENT", "FACE_SOLID",
    "FACE_CROSS", "FACE_CUTOUT", "FACE_FLUID", "FACE_ELIGIBLE",
})

# Any future exclusions need a reason. The two legacy fshader_mix_textures
# files have no #version, but glslang can still check them.
SKIP_FILES: dict[str, str] = {}

# Identifiers that are reserved in GLSL/ESSL and must never be used as names.
# Qualifier/keyword uses that are legal are excluded by RESERVED_ALLOWED_CONTEXT.
RESERVED_WORDS = {
    "packed", "sample", "input", "output", "filter", "common", "partition",
    "active", "superp", "asm", "class", "union", "enum", "typedef", "template",
    "this", "resource", "goto", "inline", "noinline", "public", "static",
    "extern", "external", "interface", "long", "short", "half", "fixed",
    "unsigned", "hvec2", "hvec3", "hvec4", "fvec2", "fvec3", "fvec4",
    "sizeof", "cast", "namespace", "using", "subroutine",
}
# Reserved words that become real keywords in desktop GLSL from this version
# (glslang then checks them itself); ES keeps them reserved.
RESERVED_UNTIL_DESKTOP = {"subroutine": 400}
# ``sample`` is a legal auxiliary qualifier in 4.00+/3.20 es; allow it only in
# front of an interpolation/auxiliary/precision qualifier sequence that ends in
# in/out. ``layout(packed)`` is a legal block layout.
_QUALIFIERS = r"(?:flat|smooth|noperspective|centroid|patch|invariant|precise|highp|mediump|lowp)"
RESERVED_ALLOWED_CONTEXT = [
    re.compile(rf"\bsample\s+(?:{_QUALIFIERS}\s+)*(?:in|out)\b"),
    re.compile(r"layout\s*\([^)]*\bpacked\b[^)]*\)"),
]
# Keywords of later GLSL/ESSL versions, as the (desktop, es) #version that made
# them keywords. glslang accepts most of them as plain identifiers in older
# versions, but drivers with one keyword table for all versions reject that, so
# they are flagged when used as identifiers (not as qualifiers or types) in
# shaders whose #version predates them. None: never a keyword in that profile
# but a layout-qualifier name like ``packed``; flagged as identifier everywhere.
VERSIONED_KEYWORDS = {
    "buffer": (430, 310), "shared": (430, 310),
    "coherent": (420, 310), "volatile": (420, 310), "restrict": (420, 310),
    "readonly": (420, 310), "writeonly": (420, 310), "atomic_uint": (420, 310),
    "precise": (400, 320), "patch": (400, 320),
    "row_major": (None, None),
}

_VERSION_DIRECTIVE = re.compile(r"#[ \t]*version\b")
VERSION = re.compile(r"\A\s*#[ \t]*version\s+(\d+)(\s+es)?")
_GLSL_VERSION = re.compile(r"^[ \t]*#[ \t]*version[ \t]+(\d+)(?:[ \t]+(es|core|compatibility))?", re.M)
_WORD = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
_LAYOUT = re.compile(r"\blayout\s*\([^)]*\)")
_GLOBAL_OUT = re.compile(
    r"\A\s*(?:layout\s*\([^)]*\)\s*|(?:flat|smooth|noperspective|centroid|sample|invariant|precise|"
    r"highp|mediump|lowp)\s+)*out\b")


@dataclass
class Unit:
    """One compilable shader text."""
    name: str
    stage: str
    text: str
    defines: list[str] = field(default_factory=list)


@dataclass
class Program:
    """One runtime vertex + fragment pair to link."""
    config: str     # desktop, gles, or desktop+gles for literal pairs seen in both
    kind: str       # files or literals
    vertex: str     # repository path, or file:line of a literal
    fragment: str
    defines: list[str] = field(default_factory=list)
    sites: list[str] = field(default_factory=list)
    vertex_text: str = ""
    fragment_text: str = ""

    @property
    def name(self) -> str:
        suffix = " [" + ", ".join(self.defines) + "]" if self.defines else ""
        return f"{self.config}: {self.vertex} + {self.fragment}{suffix}"


@dataclass
class Result:
    name: str
    stage: str
    ok: bool
    lint: list[str]
    log: str = ""


@dataclass
class Plan:
    """Everything the gate compiles, links or reports, before glslang runs."""
    units: list[Unit]
    programs: list[Program]
    skipped: dict[str, str]
    uncovered: dict[str, str]
    problems: dict[str, str]
    warnings: list[str]
    notes: dict[str, str]


# --- GLSL text --------------------------------------------------------------

def section_light_interface(source: Path = INTERFACE_SOURCE) -> str:
    text = source.read_text(encoding="utf-8")
    match = re.search(r'ShaderInterface\(\)\s*\{\s*return\s+R"glsl\((.*?)\)glsl";', text, re.S)
    if not match:
        raise RuntimeError(f"section-light interface literal not found in {source}")
    return match.group(1)


def expand_interface(text: str, interface: str) -> str:
    return text.replace(INTERFACE_MARKER, interface, 1)


_INCLUDE_LINE = re.compile(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"[ \t]*$')
INCLUDE_DIR_NAMES = frozenset({"common"})


def is_shader_include_file(path: Path, shaders: Path = SHADERS) -> bool:
    try:
        parts = path.relative_to(shaders).parts
    except ValueError:
        return False
    return len(parts) >= 2 and parts[0] in INCLUDE_DIR_NAMES


def expand_includes(path: Path, text: str, shaders: Path = SHADERS,
                    max_depth: int = 8, _stack: tuple[Path, ...] = ()) -> str:
    """Resolve #include "..." lines with the same rules as UShaderProgram::ReadFile."""
    resolved = path.resolve()
    if len(_stack) > max_depth:
        raise ValueError(f"include depth exceeded while expanding {path}")
    if resolved in _stack:
        raise ValueError(f"include cycle detected at {path}")
    next_stack = _stack + (resolved,)
    out_lines: list[str] = []
    for raw_line in text.splitlines(keepends=True):
        stripped = raw_line.rstrip("\r\n")
        match = _INCLUDE_LINE.match(stripped)
        if not match:
            out_lines.append(raw_line)
            continue
        inc = match.group(1)
        rel_inc = Path(inc)
        if not inc or rel_inc.is_absolute() or ".." in rel_inc.parts:
            raise ValueError(f'unsafe #include "{inc}" in {path}')
        candidates = [path.parent / rel_inc, shaders / rel_inc]
        target = next((c for c in candidates if c.is_file()), None)
        if target is None:
            raise ValueError(f'missing #include "{inc}" from {path}')
        child_text = target.read_text(encoding="utf-8")
        expanded_child = expand_includes(target, child_text, shaders, max_depth, next_stack)
        if expanded_child and not expanded_child.endswith("\n") and raw_line.endswith("\n"):
            expanded_child += "\n"
        out_lines.append(expanded_child)
    return "".join(out_lines)


def greedy_preamble_applies(vertex: str, fragment: str) -> bool:
    """CreateFromFiles' guard: both sources start at byte 0 with GREEDY_VERSION."""
    return vertex.startswith(GREEDY_VERSION) and fragment.startswith(GREEDY_VERSION)


def apply_greedy_preamble(text: str, defines: list[str]) -> str:
    """``source.replace(0, version.size(), preamble)``, exactly like CreateFromFiles."""
    if not text.startswith(GREEDY_VERSION):
        raise ValueError(f"the greedy preamble requires a leading '{GREEDY_VERSION}'")
    return GREEDY_VERSION + "".join("\n#define " + d for d in defines) + text[len(GREEDY_VERSION):]


def stage_for_file(path: Path) -> str | None:
    name = path.name.lower()
    if path.suffix == ".comp":
        return "comp"
    if path.suffix == ".vert" or name.startswith("vshader") or name.endswith("_v.glsl"):
        return "vert"
    if path.suffix == ".frag" or name.startswith("fshader") or name.endswith("_f.glsl"):
        return "frag"
    return None


def strip_comments(text: str) -> str:
    # A comment separates tokens. Deleting it would turn uint/**/packed
    # into uintpacked and silently bypass the portability check.
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: _blank(m.group(0)), text, flags=re.S)


def _blank(text: str) -> str:
    """Spaces of the same length, newlines kept (line numbers stay valid)."""
    return re.sub(r"[^\n]", " ", text)


def _blank_preprocessor(code: str) -> str:
    return re.sub(r"(?m)^[ \t]*#[^\n]*", lambda m: _blank(m.group(0)), code)


def _top_level_declarations(code: str) -> list[str]:
    """File-scope declarations: text outside braces, split at ';' and '{'."""
    declarations, current, braces, parens = [], [], 0, 0
    for char in code:
        if char == "{":
            if braces == 0:
                declarations.append("".join(current))
                current = []
            braces += 1
        elif char == "}":
            braces = max(0, braces - 1)
        elif braces == 0:
            parens += char == "("
            parens -= char == ")" and parens > 0
            if char == ";" and parens == 0:
                declarations.append("".join(current))
                current = []
            else:
                current.append(char)
    declarations.append("".join(current))
    return declarations


def stage_for_literal(text: str) -> str | None:
    """Stage from unambiguous evidence in comment-free code; None when missing or conflicting.

    gl_Position is vertex evidence; gl_FragColor/gl_FragData/gl_FragDepth/
    gl_FragCoord/discard and any file-scope ``out`` declaration are fragment
    evidence (a vertex shader's ``out`` varyings do not count once it writes
    gl_Position); local_size_* is compute evidence."""
    code = strip_comments(text)
    stages = set()
    if re.search(r"\blocal_size_[xyz]\b", code):
        stages.add("comp")
    writes_position = re.search(r"\bgl_Position\b", code) is not None
    if writes_position:
        stages.add("vert")
    if re.search(r"\b(?:gl_FragColor|gl_FragData|gl_FragDepth|gl_FragCoord|discard)\b", code):
        stages.add("frag")
    if not writes_position and any(
            _GLOBAL_OUT.match(d) for d in _top_level_declarations(_blank_preprocessor(code))):
        stages.add("frag")
    return stages.pop() if len(stages) == 1 else None


def glsl_version(text: str) -> tuple[int, bool]:
    """(#version number, is ES); a shader without #version is GLSL 1.10."""
    match = _GLSL_VERSION.search(strip_comments(text))
    if not match:
        return 110, False
    number = int(match.group(1))
    return number, match.group(2) == "es" or number == 100


def _used_as_identifier(code: str, match: re.Match) -> bool:
    before = code[:match.start()].rstrip()
    if before.endswith(".") or re.search(r"\bstruct$", before):
        return True
    after = code[match.end():].lstrip()[:1]
    return not (after.isalpha() or after == "_")


def reserved_word_findings(text: str) -> list[str]:
    version, es = glsl_version(text)
    code = _blank_preprocessor(strip_comments(text))
    for allowed in RESERVED_ALLOWED_CONTEXT:
        code = allowed.sub(lambda m: _blank(m.group(0)), code)
    layouts = [m.span() for m in _LAYOUT.finditer(code)]
    line_starts = [0] + [m.end() for m in re.finditer("\n", code)]
    profile = " es" if es else ""
    findings = []
    for match in _WORD.finditer(code):
        word = match.group(0)
        line = bisect.bisect_right(line_starts, match.start())
        if word in RESERVED_WORDS:
            if not es and version >= RESERVED_UNTIL_DESKTOP.get(word, 10 ** 6):
                continue
            findings.append(f"line {line}: reserved word '{word}'")
        elif word in VERSIONED_KEYWORDS:
            since = VERSIONED_KEYWORDS[word][1 if es else 0]
            if since is not None and version >= since:
                continue  # a keyword here: glslang rejects identifier uses itself
            if any(start <= match.start() < end for start, end in layouts):
                continue
            if _used_as_identifier(code, match):
                why = f"a keyword from #version {since}{profile}" if since else "a reserved layout qualifier"
                findings.append(f"line {line}: '{word}' used as an identifier ({why}; "
                                f"this shader is #version {version}{profile})")
    return findings


# --- C++ scanning -----------------------------------------------------------

@dataclass(frozen=True)
class Token:
    kind: str    # ident, op, other, number, string, raw, char, pp
    text: str    # exact source text
    start: int   # offset in the (newline-normalised) source
    line: int
    value: str = ""   # decoded contents of string/raw literals


_CPP_TOKEN = re.compile("|".join((
    r"(?P<space>\s+)",
    r"(?P<comment>//[^\n]*|/\*.*?\*/)",
    r'(?P<raw>(?:u8|[uUL])?R"(?P<delim>[^()\\\s]{0,16})\((?P<body>.*?)\)(?P=delim)")',
    r'(?P<string>(?:u8|[uUL])?"(?:[^"\\\n]|\\.)*")',
    r"(?P<char>(?:u8|[uUL])?'(?:[^'\\\n]|\\.)*')",
    r"(?P<number>\.?[0-9](?:[eEpP][+-]|[0-9A-Za-z_.'])*)",
    r"(?P<ident>[A-Za-z_][A-Za-z0-9_]*)",
    r"(?P<op>::|->|<<=|>>=|==|!=|<=|>=|&&|\|\||\+=|-=|\*=|/=|%=|&=|\|=|\^=|<<|>>|\+\+|--)",
    r"(?P<other>.)",
)), re.S)
_PP_LINE = re.compile(r"#(?:[^\n\\]|\\.)*", re.S)
_ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "a": "\a", "b": "\b", "f": "\f", "v": "\v", "\n": ""}
_OPEN = {"(": ")", "[": "]", "{": "}"}


def _decode_string(text: str) -> str:
    def escape(match: re.Match) -> str:
        code = match.group(1)
        if code[0] == "x":
            return chr(int(code[1:], 16))
        if code[0] in "01234567":
            return chr(int(code, 8))
        return _ESCAPES.get(code, code)
    return re.sub(r"\\(x[0-9A-Fa-f]+|[0-7]{1,3}|.)", escape, text[text.index('"') + 1:-1], flags=re.S)


def scan_cpp(text: str) -> list[Token]:
    """Tokens of C++ source; comments dropped, preprocessor lines kept as ``pp``."""
    tokens, position, line = [], 0, 1
    while position < len(text):
        match = _CPP_TOKEN.match(text, position)
        kind, source = match.lastgroup, match.group(0)
        if kind == "other" and source == "#" and not text[text.rfind("\n", 0, position) + 1:position].strip():
            match, kind = _PP_LINE.match(text, position), "pp"
            source = match.group(0)
        if kind not in ("space", "comment"):
            value = match.group("body") if kind == "raw" else _decode_string(source) if kind == "string" else ""
            tokens.append(Token(kind, source, position, line, value))
        line += source.count("\n")
        position = match.end()
    return tokens


def _is(token: Token, text: str) -> bool:
    return token.kind in ("other", "op") and token.text == text


def _pp_value(expression: str, macros: dict[str, bool]) -> bool | None:
    """Three-valued #if evaluation: None when it depends on unknown macros."""
    def macro(name: str) -> str:
        return ("1" if macros[name] else "0") if name in macros else "U"
    expression = re.sub(r"\bdefined\s*(?:\(\s*(\w+)\s*\)|(\w+))",
                        lambda m: macro(m.group(1) or m.group(2)), expression)
    expression = re.sub(r"\b[A-Za-z_]\w*\b", lambda m: macro(m.group(0)), expression)
    items = re.findall(r"&&|\|\||\w+|\S", expression)
    position = 0

    def unary():
        nonlocal position
        item = items[position]
        position += 1
        if item == "!":
            value = unary()
            return None if value is None else not value
        if item == "(":
            value = disjunction()
            if items[position] != ")":
                raise ValueError(expression)
            position += 1
            return value
        if item == "U":
            return None
        return int(item.rstrip("uUlL"), 0) != 0

    def conjunction():
        nonlocal position
        value = unary()
        while position < len(items) and items[position] == "&&":
            position += 1
            other = unary()
            value = False if False in (value, other) else None if None in (value, other) else True
        return value

    def disjunction():
        nonlocal position
        value = conjunction()
        while position < len(items) and items[position] == "||":
            position += 1
            other = conjunction()
            value = True if True in (value, other) else None if None in (value, other) else False
        return value

    try:
        value = disjunction()
        return value if position == len(items) else None
    except (IndexError, ValueError):
        return None


# Build configurations whose preprocessor branches select runtime programs.
CONFIGS = {
    "desktop": {"__ANDROID__": False, "CUBATARIUM_GLES": False},
    "gles": {"__ANDROID__": True, "CUBATARIUM_GLES": True},
}


def active_view(tokens: list[Token], macros: dict[str, bool]) -> list[Token]:
    """Tokens compiled in a configuration; branches on unknown macros are kept."""
    view, stack, active = [], [], True
    for token in tokens:
        if token.kind != "pp":
            if active:
                view.append(token)
            continue
        match = re.match(r"#\s*(\w*)(.*)", token.text, re.S)
        directive = match.group(1)
        rest = strip_comments(match.group(2).replace("\\\n", " ")).strip()
        if directive in ("if", "ifdef", "ifndef"):
            if directive != "if":
                name = (rest.split() or [""])[0]
                rest = f"defined({name})" if directive == "ifdef" else f"!defined({name})"
            value = _pp_value(rest, macros)
            stack.append([active, value])
            active = active and value is not False
        elif directive == "elif" and stack:
            parent, taken = stack[-1]
            if taken is True:
                active = False
            else:
                value = _pp_value(rest, macros)
                active = parent and value is not False
                stack[-1][1] = True if value is True else None if None in (value, taken) else False
        elif directive == "else" and stack:
            parent, taken = stack[-1]
            active = parent and taken is not True
            stack[-1][1] = True
        elif directive == "endif" and stack:
            active = stack.pop()[0]
    return view


def _matching(view: list[Token], index: int) -> int | None:
    """Index of the bracket closing view[index]."""
    stack = []
    for position in range(index, len(view)):
        token = view[position]
        if token.kind != "other":
            continue
        if token.text in _OPEN:
            stack.append(_OPEN[token.text])
        elif token.text in ")]}":
            if not stack or stack.pop() != token.text:
                return None
            if not stack:
                return position
    return None


def _call_arguments(view: list[Token], index: int) -> list[list[Token]] | None:
    """Arguments of the call named by view[index]; None if it is not a call."""
    if index + 1 >= len(view) or not _is(view[index + 1], "("):
        return None
    close = _matching(view, index + 1)
    if close is None:
        return None
    arguments, current, depth = [], [], 0
    for token in view[index + 2:close]:
        if token.kind == "other" and token.text in _OPEN:
            depth += 1
        elif token.kind == "other" and token.text in ")]}":
            depth -= 1
        elif _is(token, ",") and depth == 0:
            arguments.append(current)
            current = []
            continue
        current.append(token)
    if current or arguments:
        arguments.append(current)
    return arguments


def _literal(tokens: list[Token]) -> tuple[str, Token] | None:
    """Value of an argument made only of (adjacent, concatenated) string literals."""
    if tokens and all(t.kind in ("string", "raw") for t in tokens):
        return "".join(t.value for t in tokens), tokens[0]
    return None


def _is_declaration(tokens: list[Token]) -> bool:
    """A parameter declaration (``const std::string &name``), not a call argument."""
    if any(t.kind == "ident" and t.text == "const" for t in tokens):
        return True
    return any(a.kind == "ident" and b.kind == "ident" for a, b in zip(tokens, tokens[1:])) or (
        len(tokens) >= 3 and tokens[-1].kind == "ident" and tokens[-2].text in ("&", "*", "&&")
        and tokens[-3].kind == "ident")


def _statements(view: list[Token], start: int, end: int) -> list[list[Token]]:
    """view[start:end] split at ';' outside brackets (lambda bodies stay whole)."""
    statements, current, depth = [], [], 0
    for token in view[start:end]:
        if token.kind == "other" and token.text in _OPEN:
            depth += 1
        elif token.kind == "other" and token.text in ")]}":
            depth -= 1
        if _is(token, ";") and depth == 0:
            statements.append(current)
            current = []
        else:
            current.append(token)
    if current:
        statements.append(current)
    return statements


def _function_body(view: list[Token], name: str) -> tuple[int, int, int] | None:
    """(name index, body start, body end) of the first definition of ``name(...) {``."""
    for index, token in enumerate(view):
        if token.kind != "ident" or token.text != name or index + 1 >= len(view) or \
                not _is(view[index + 1], "("):
            continue
        close = _matching(view, index + 1)
        if close is None:
            continue
        body = close + 1
        while body < len(view) and view[body].kind == "ident" and \
                view[body].text in ("const", "noexcept", "override", "final"):
            body += 1
        if body < len(view) and _is(view[body], "{"):
            end = _matching(view, body)
            if end is not None:
                return index, body + 1, end
    return None


@dataclass
class Source:
    rel: str
    text: str
    tokens: list[Token]

    @cached_property
    def lines(self) -> list[str]:
        return self.text.splitlines()


_SOURCE_MARKERS = ("CreateShader", "CreateFromStrings", "CreateFromFiles")


def load_sources(root: Path = ROOT) -> dict[str, Source]:
    """Production C++ (src/ outside src/Test) that may hold GLSL or program calls."""
    sources, src = {}, root / "src"
    for path in sorted(src.rglob("*")):
        if path.suffix not in CPP_SUFFIXES or not path.is_file() or \
                path.relative_to(src).parts[:1] == ("Test",):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if _VERSION_DIRECTIVE.search(text) or any(marker in text for marker in _SOURCE_MARKERS):
            rel = path.relative_to(root).as_posix()
            sources[rel] = Source(rel, text, scan_cpp(text))
    return sources


# --- shader files -----------------------------------------------------------

def shipping_variants(shaders: Path = SHADERS, root: Path = ROOT):
    """Define sets the desktop runtime compiles per file, plus warnings."""
    paths = [shaders / name for name in GREEDY_PAIR]
    if not all(path.is_file() for path in paths):
        return {}, []
    rels = [path.relative_to(root).as_posix() for path in paths]
    if greedy_preamble_applies(*(path.read_text(encoding="utf-8") for path in paths)):
        return {rels[0]: [[GREEDY_DEFINE]], rels[1]: [[], [GREEDY_DEFINE]]}, []
    return {}, [f"{rels[0]} + {rels[1]}: not both starting with '{GREEDY_VERSION}' at byte 0, so "
                f"the runtime skips {GREEDY_DEFINE.split()[0]}; compiled and linked plain"]


def collect_file_units(interface: str, shaders: Path = SHADERS, root: Path = ROOT):
    """(units, skipped, problems, warnings) for every file under shaders/."""
    variants, warnings = shipping_variants(shaders, root)
    units, skipped, problems = [], {}, {}
    for path in sorted(shaders.rglob("*")):
        if not path.is_file():
            continue
        if is_shader_include_file(path, shaders):
            continue
        rel = path.relative_to(root).as_posix()
        if rel in SKIP_FILES:
            skipped[rel] = SKIP_FILES[rel]
            continue
        stage = stage_for_file(path)
        if stage is None:
            problems[rel] = ("unrecognised shader stage: use .vert/.frag/.comp, vshader*/fshader*, "
                             "*_v.glsl/*_f.glsl, or list it in SKIP_FILES")
            continue
        try:
            raw = expand_includes(path, path.read_text(encoding="utf-8"), shaders)
        except ValueError as exc:
            problems[rel] = f"shader #include error: {exc}"
            continue
        text = expand_interface(raw, interface)
        for defines in variants.get(rel, [[]]):
            label = rel + (" [" + ", ".join(defines) + "]" if defines else "")
            source = apply_greedy_preamble(text, defines) if defines else text
            units.append(Unit(label, stage, source, list(defines)))
    if shaders.resolve() == SHADERS.resolve():
        warnings += [f"SKIP_FILES entry {rel} does not exist" for rel in sorted(set(SKIP_FILES) - set(skipped))]
    return units, skipped, problems, warnings


# --- ShaderManager preamble contract ---------------------------------------

_ASSIGNMENTS = ("=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=")


def _controlling_conditions(view: list[Token], start: int, end: int) -> dict[int, list[list[Token]]]:
    """Token index -> conditions of the if/else/loop/ternary that control it."""
    conditions: dict[int, list[list[Token]]] = {}

    def simple(index, active):
        depth, ternaries, begin = 0, [], {0: index}
        for position in range(index, end):
            token = view[position]
            punctuation = token.kind in ("other", "op")
            if punctuation and token.text in _OPEN:
                conditions[position] = active + [c for _, c in ternaries]
                depth += 1
                begin[depth] = position + 1
                continue
            if punctuation and token.text in ")]}":
                ternaries = [(d, c) for d, c in ternaries if d < depth]
                depth -= 1
            elif punctuation and token.text == ";" and depth <= 0:
                conditions[position] = active
                return position + 1
            elif punctuation and token.text == ",":
                ternaries = [(d, c) for d, c in ternaries if d < depth]
                begin[depth] = position + 1
            elif (punctuation and token.text in _ASSIGNMENTS) or (token.kind == "ident" and token.text == "return"):
                begin[depth] = position + 1
            elif punctuation and token.text == "?":
                ternaries.append((depth, view[begin.get(depth, index):position]))
            conditions[position] = active + [c for _, c in ternaries]
        return end

    def statement(index, active):
        token = view[index]
        if _is(token, "{"):
            close = _matching(view, index)
            close = end if close is None or close > end else close
            position = index + 1
            while position < close:
                position = statement(position, active)
            return close + 1
        if token.kind == "ident" and token.text in ("if", "while", "for", "switch"):
            opening = index + 1
            if opening < end and view[opening].text == "constexpr":
                opening += 1
            close = _matching(view, opening) if opening < end and _is(view[opening], "(") else None
            if close is None or close + 1 >= end:
                return simple(index, active)
            condition = view[opening + 1:close]
            for position in range(index, close + 1):
                conditions[position] = active
            position = statement(close + 1, active + [condition])
            if token.text == "if" and position < end and view[position].text == "else":
                conditions[position] = active
                position = statement(position + 1, active + [condition]) if position + 1 < end else end
            return position
        return simple(index, active)

    position = start
    while position < end:
        position = statement(position, [])
    return conditions


def _environment_names(view: list[Token], start: int, end: int) -> set[str]:
    """Names assigned, directly or transitively, from std::getenv in view[start:end]."""
    assignments = []
    for index in range(start + 1, end):
        if not (_is(view[index], "=") and view[index - 1].kind == "ident"):
            continue
        expression, depth = [], 0
        for token in view[index + 1:end]:
            if token.kind == "other" and token.text in _OPEN:
                depth += 1
            elif token.kind == "other" and token.text in ")]}":
                depth -= 1
                if depth < 0:
                    break
            elif token.kind == "other" and token.text in (";", ",") and depth == 0:
                break
            expression.append(token)
        assignments.append((view[index - 1].text, expression))
    names, changed = set(), True
    while changed:
        changed = False
        for name, expression in assignments:
            if name not in names and _mentions_environment(expression, names):
                names.add(name)
                changed = True
    return names


def _mentions_environment(tokens: list[Token], names: set[str]) -> bool:
    return any(t.kind == "ident" and (t.text == "getenv" or t.text in names) for t in tokens)


def _assigned_literal(view: list[Token], start: int, end: int, name: str) -> str | None:
    for index in range(start, end - 2):
        if view[index].kind == "ident" and view[index].text == name and _is(view[index + 1], "="):
            literal = _literal(list(_take_strings(view, index + 2)))
            if literal:
                return literal[0]
    return None


def _take_strings(view: list[Token], index: int):
    while index < len(view) and view[index].kind in ("string", "raw"):
        yield view[index]
        index += 1


def check_shipping_preamble(root: Path = ROOT) -> list[str]:
    """Problems if CreateFromFiles no longer applies exactly the preamble mirrored here:
    one unconditional ``#define CUBA_GREEDY_SURFACE_POINT 1`` (desktop only, for the
    greedy pair starting with GREEDY_VERSION) and every other #define env-gated."""
    path = root / SHADER_MANAGER
    if not path.is_file():
        return [f"{SHADER_MANAGER} not found"]
    text = path.read_text(encoding="utf-8", errors="replace")
    lines, tokens, problems = text.splitlines(), scan_cpp(text), []
    count = sum(line.strip() == GREEDY_DEFINE_LINE for line in lines)
    if count != 1:
        problems.append(f"expected exactly one line '{GREEDY_DEFINE_LINE}', found {count}")
    desktop = active_view(tokens, CONFIGS["desktop"])
    found = _function_body(desktop, "CreateFromFiles")
    if found is None:
        return problems + ["UShaderProgram::CreateFromFiles definition not found"]
    _, start, end = found
    conditions = _controlling_conditions(desktop, start, end)
    environment = _environment_names(desktop, start, end)
    greedy = []
    for index in range(start, end):
        token = desktop[index]
        if token.kind not in ("string", "raw") or "#define" not in token.value:
            continue
        if any(_mentions_environment(c, environment) for c in conditions.get(index, [])):
            continue
        line = lines[token.line - 1].strip()
        if line == GREEDY_DEFINE_LINE:
            greedy.append(index)
        else:
            problems.append(f"line {token.line}: #define appended outside the env-gated branches: {line}")
    if len(greedy) != 1:
        problems.append(f"expected one unconditional greedy define in CreateFromFiles, found {len(greedy)}")
    else:
        # Both tests must be conjunctive. Checking for a set of names alone
        # misses || in place of &&, a dropped second rfind, or an extra guard.
        guards = ["".join(t.text for t in condition) for condition in conditions.get(greedy[0], [])]
        if guards != [f'basename(vertexPath)=="{GREEDY_PAIR[0]}"&&basename(fragmentPath)=="{GREEDY_PAIR[1]}"',
                      'vertexSource.rfind(version,0)==0&&fragmentSource.rfind(version,0)==0']:
            problems.append("greedy filename or version guards changed; re-check the shipping variants")
        if _assigned_literal(desktop, start, end, "version") != GREEDY_VERSION:
            problems.append(f"the greedy preamble no longer requires '{GREEDY_VERSION}'")
        gles = {t.start for t in active_view(tokens, CONFIGS["gles"])}
        if desktop[greedy[0]].start in gles:
            problems.append("the greedy define is no longer desktop-only")
    body = "".join(t.text for t in desktop[start:end])
    for source in ("vertexSource", "fragmentSource"):
        if f"{source}.replace(0,version.size(),preamble);" not in body:
            problems.append(f"'{source}.replace(0,version.size(),preamble)' not found: the preamble "
                            "no longer replaces the leading #version")
    inside = {t.start for t in desktop[start:end]}
    for token in tokens:
        if token.kind in ("string", "raw") and "#define" in token.value and token.start not in inside and \
                not (token.kind == "raw" and VERSION.match(token.value)):
            problems.append(f"line {token.line}: #define literal outside CreateFromFiles' desktop branch: "
                            f"{lines[token.line - 1].strip()}")
    return problems


# --- embedded GLSL ------------------------------------------------------------

def _const_value(expression: str) -> int | None:
    match = re.fullmatch(r"\s*(0[xX][0-9A-Fa-f]+|\d+)[uUlL]*\s*(?:<<\s*(\d+)[uUlL]*\s*)?", expression)
    if not match:
        return None
    number = match.group(1)
    value = int(number, 16) if number[:2] in ("0x", "0X") else int(number)
    return value << int(match.group(2)) if match.group(2) else value


def cube_face_visibility_glsl(root: Path = ROOT) -> tuple[str, list[str], list[str]]:
    """Offline CubeFaceVisibilityGlsl(): (GLSL, define() names in order, problems).

    Each define("NAME", kConst) becomes ``const uint NAME = <n>u;`` with the parsed
    constant, or a distinct placeholder when the constant is not a simple literal."""
    path = root / FACE_VISIBILITY_SOURCE
    if not path.is_file():
        return "", [], [f"{FACE_VISIBILITY_SOURCE} not found"]
    text = path.read_text(encoding="utf-8", errors="replace")
    constants = {m.group(1): m.group(2) for m in
                 re.finditer(r"\bconstexpr\s+[\w:]+\s+(\w+)\s*=\s*([^;]+);", strip_comments(text))}
    view = active_view(scan_cpp(text), CONFIGS["desktop"])
    found = _function_body(view, "CubeFaceVisibilityGlsl")
    if found is None:
        return "", [], ["CubeFaceVisibilityGlsl() definition not found"]
    _, start, end = found
    code, names, problems, accumulator, emitter = [], [], [], None, None
    for statement in _statements(view, start, end):
        texts = [t.text for t in statement]
        strings = [t for t in statement if t.kind in ("string", "raw")]
        if len(texts) == 4 and texts[:3] == ["std", "::", "string"]:
            accumulator = texts[3]
        elif "=" in texts and texts.index("=") > 0 and texts[texts.index("=") + 1:][:1] == ["["]:
            emitter = texts[texts.index("=") - 1]
            if [t.value for t in strings] != ["const uint ", " = ", "u;\n"]:
                problems.append("define() no longer emits 'const uint NAME = <value>u;'")
        elif emitter and texts[:2] == [emitter, "("] and texts[-1] == ")" and len(statement) >= 6 \
                and statement[2].kind == "string" and texts[3] == ",":
            name, argument = statement[2].value, statement[4:-1]
            value = None
            if len(argument) == 1 and argument[0].kind == "ident":
                value = _const_value(constants.get(argument[0].text, ""))
            elif len(argument) == 1 and argument[0].kind == "number":
                value = _const_value(argument[0].text)
            if value is None:
                value = 0x5A000000 + len(names)   # distinct placeholder
            names.append(name)
            code.append(f"const uint {name} = {value}u;\n")
        elif accumulator and texts[:2] == [accumulator, "+="] and len(strings) == len(statement) - 2:
            code.append("".join(t.value for t in strings))
        elif texts != ["return", accumulator]:
            problems.append(f"unrecognised statement in CubeFaceVisibilityGlsl(): {' '.join(texts)[:100]}")
    if len(names) != len(set(names)) or set(names) != FACE_MASK_DEFINES:
        added, removed = sorted(set(names) - FACE_MASK_DEFINES), sorted(FACE_MASK_DEFINES - set(names))
        problems.append(f"define() names changed (added {added}, removed {removed}, {len(names)} calls); "
                        "re-check the offline assembly and update FACE_MASK_DEFINES")
    return "".join(code), names, problems


def _split_plus(tokens: list[Token]) -> list[list[Token]]:
    parts, current, depth = [], [], 0
    for token in tokens:
        if token.kind == "other" and token.text in _OPEN:
            depth += 1
        elif token.kind == "other" and token.text in ")]}":
            depth -= 1
        if _is(token, "+") and depth == 0:
            parts.append(current)
            current = []
        else:
            current.append(token)
    parts.append(current)
    return parts


def face_mask_units(root: Path = ROOT) -> tuple[list[Unit], set[tuple[str, int]], list[str]]:
    """FaceMaskComputeSource(false/true) assembled offline as desktop and GLES compute units,
    the (file, offset) of the #version literals that covers, and problems."""
    path = root / FACE_MASK_SOURCE
    if not path.is_file():
        return [], set(), [f"{FACE_MASK_SOURCE} not found"]
    view = active_view(scan_cpp(path.read_text(encoding="utf-8", errors="replace")), CONFIGS["desktop"])
    found = _function_body(view, "FaceMaskComputeSource")
    if found is None:
        return [], set(), ["FaceMaskComputeSource() definition not found"]
    index, start, end = found
    parameters = view[index + 2:_matching(view, index + 1)]
    flag = parameters[-1].text if parameters and parameters[-1].kind == "ident" else None
    cube, _, problems = cube_face_visibility_glsl(root)
    variables, consumed, terms = {}, set(), None
    for statement in _statements(view, start, end):
        texts = [t.text for t in statement]
        if texts[:1] == ["return"]:
            terms = _split_plus(statement[1:])
            continue
        if "=" in texts and "?" in texts and ":" in texts:
            equals, question, colon = texts.index("="), texts.index("?"), texts.index(":")
            condition, yes, no = statement[equals + 1:question], statement[question + 1:colon], statement[colon + 1:]
            if [t.text for t in condition] == [flag] and _literal(yes) and _literal(no):
                variables[texts[equals - 1]] = {True: _literal(yes)[0], False: _literal(no)[0]}
                consumed |= {(FACE_MASK_SOURCE, t.start) for t in yes + no}
                continue
        problems.append(f"unrecognised statement in FaceMaskComputeSource(): {' '.join(texts)[:100]}")
    if terms is None:
        problems.append("FaceMaskComputeSource() return statement not found")
    units = []
    for gles in (False, True):
        pieces = []
        for term in terms or []:
            texts = [t.text for t in term]
            literal = _literal(term)
            if len(term) == 1 and texts[0] in variables:
                pieces.append(variables[texts[0]][gles])
            elif literal:
                pieces.append(literal[0])
            elif texts[:4] == ["std", "::", "string", "("] and texts[-1] == ")" and _literal(term[4:-1]):
                pieces.append(_literal(term[4:-1])[0])
            elif texts == ["CubeFaceVisibilityGlsl", "(", ")"]:
                pieces.append(cube)
            else:
                problems.append(f"unrecognised term in FaceMaskComputeSource(): {' '.join(texts)[:100]}")
        units.append(Unit(f"{FACE_MASK_SOURCE} [{'gles' if gles else 'desktop'}]", "comp", "".join(pieces)))
    problems = list(dict.fromkeys(problems))
    return ([], set(), problems) if problems else (units, consumed, [])


def _string_tokens(source: Source):
    """Include strings inside C++ macros, otherwise opaque to active_view."""
    for token in source.tokens:
        if token.kind in ("string", "raw"):
            yield token
        elif token.kind == "pp" and _VERSION_DIRECTIVE.search(token.text):
            for nested in scan_cpp(token.text[1:]):
                if nested.kind in ("string", "raw"):
                    yield replace(nested, start=token.start + 1 + nested.start, line=token.line + nested.line - 1)


def collect_literal_units(root: Path = ROOT, sources: dict[str, Source] | None = None,
                          consumed: set[tuple[str, int]] = frozenset()):
    """Self-contained raw ``#version`` literals in production C++, and every other
    string literal containing ``#version`` (KNOWN_ASSEMBLED reason or UNKNOWN)."""
    sources = load_sources(root) if sources is None else sources
    units, uncovered = [], {}
    for rel, source in sorted(sources.items()):
        for token in _string_tokens(source):
            if not _VERSION_DIRECTIVE.search(token.value) or (rel, token.start) in consumed:
                continue
            marker = _VERSION_DIRECTIVE.search(token.text)
            line = token.line + (token.text.count("\n", 0, marker.start()) if marker else 0)
            if token.kind == "raw":
                if not VERSION.match(token.value):
                    uncovered[f"{rel}:{line}"] = "UNKNOWN raw literal: contains #version but does not start with it"
                    continue
                stage = stage_for_literal(token.value)
                if stage is None:
                    uncovered[f"{rel}:{token.line}"] = ("UNKNOWN stage: no unambiguous vertex/fragment/compute "
                                                        "evidence in this #version literal")
                    continue
                units.append(Unit(f"{rel}:{token.line}", stage, token.value))
                continue
            text = source.lines[line - 1].strip() if line <= len(source.lines) else ""
            uncovered[f"{rel}:{line}"] = KNOWN_ASSEMBLED.get(
                (rel, text), "UNKNOWN assembled source: add a variant or a KNOWN_ASSEMBLED reason")
    return units, uncovered


# --- runtime programs ---------------------------------------------------------

FILE_PROGRAM_APIS = {"CreateShader": 3, "CreateFromFiles": 2}
LITERAL_PROGRAM_APIS = {"CreateShaderFromStrings": 3, "CreateFromStrings": 2}


def runtime_shader_path(path: str, config: str) -> str:
    """UShaderProgram::ReadFile's ResolveShaderPath: GLES reads shaders/gles/<basename>."""
    return "shaders/gles/" + path.rsplit("/", 1)[-1] if config == "gles" else path


def _find_declaration(view: list[Token], index: int, name: str):
    """Nearest visible declaration of ``name`` before view[index]: ('literal', text,
    token), ('parameter',), ('expression',) or None. Closed sibling blocks are skipped."""
    unmatched = 0
    for position in range(index - 1, -1, -1):
        token = view[position]
        if _is(token, "}"):
            unmatched += 1
        elif _is(token, "{"):
            unmatched = max(0, unmatched - 1)
        elif not unmatched and token.kind == "ident" and token.text == name and position + 1 < len(view):
            after = view[position + 1]
            if _is(after, "="):
                strings = list(_take_strings(view, position + 2))
                end = position + 2 + len(strings)
                if strings and end < len(view) and view[end].text in (";", ","):
                    return "literal", *_literal(strings)
                return ("expression",)
            if after.text in (",", ")") and position and (
                    view[position - 1].kind == "ident" or view[position - 1].text in ("&", "*", "&&")):
                return ("parameter",)
    return None


def _find_returned_literal(view: list[Token], name: str) -> tuple[str, Token] | None:
    """Literal returned by the body ``name() { return "..."; }`` in the same file."""
    for index, token in enumerate(view):
        if token.kind != "ident" or token.text != name or index + 2 >= len(view) or \
                not _is(view[index + 1], "(") or not _is(view[index + 2], ")"):
            continue
        body = index + 3
        while body < len(view) and view[body].kind == "ident" and view[body].text in ("const", "noexcept"):
            body += 1
        if body + 1 < len(view) and _is(view[body], "{") and view[body + 1].text == "return":
            strings = list(_take_strings(view, body + 2))
            after = body + 2 + len(strings)
            if strings and after + 1 < len(view) and _is(view[after], ";") and _is(view[after + 1], "}"):
                return _literal(strings)
    return None


def _resolve_source(view: list[Token], index: int, argument: list[Token]):
    """(text, literal token) of a shader-source argument, 'parameter' when it only
    forwards a parameter of the enclosing function, or None."""
    literal = _literal(argument)
    if literal:
        return literal
    if len(argument) == 1 and argument[0].kind == "ident":
        found = _find_declaration(view, index, argument[0].text)
        if found and found[0] == "literal":
            return found[1], found[2]
        return "parameter" if found and found[0] == "parameter" else None
    if len(argument) == 3 and argument[0].kind == "ident" and _is(argument[1], "(") and _is(argument[2], ")"):
        return _find_returned_literal(view, argument[0].text)
    return None


def _direct_literal_pairs(view: list[Token]):
    """Direct GL calls like TextRenderer's (no UShaderProgram interface expansion).

    Only follow a single literal source supplied by address and attached to
    a named program. Compute shaders and unresolved diagnostics stay separate.
    """
    shaders, attachments = {}, {}
    for index, token in enumerate(view):
        if token.text not in ("glShaderSource", "glAttachShader", "glLinkProgram"):
            continue
        args = _call_arguments(view, index)
        if not args or len(args[0]) != 1 or args[0][0].kind != "ident":
            continue
        name = args[0][0].text
        if token.text == "glShaderSource":
            shaders.pop(name, None)
            if (len(args) == 4 and [t.text for t in args[1]] == ["1"] and len(args[2]) == 2
                    and _is(args[2][0], "&") and [t.text for t in args[3]] in (["NULL"], ["nullptr"])):
                source = _resolve_source(view, index, args[2][1:])
                if isinstance(source, tuple):
                    shaders[name] = source
        elif token.text == "glAttachShader" and len(args) == 2 and len(args[1]) == 1:
            attachments.setdefault(name, []).append(args[1][0].text)
        elif token.text == "glLinkProgram":
            names = attachments.pop(name, [])
            if len(names) == 2 and all(s in shaders for s in names):
                by_stage = {stage_for_literal(shaders[s][0]): shaders[s] for s in names}
                if "vert" in by_stage and "frag" in by_stage:
                    yield token.line, (by_stage["vert"], by_stage["frag"])


def collect_programs(sources: dict[str, Source], interface: str, root: Path = ROOT):
    """(programs, problems, notes) for every runtime vertex+fragment program."""
    programs: dict[tuple, Program] = {}
    problems, notes = {}, {}
    for rel, source in sorted(sources.items()):
        for config, macros in CONFIGS.items():
            view = active_view(source.tokens, macros)
            if "glLinkProgram" in source.text:
                for line, pair in _direct_literal_pairs(view):
                    _record_literal_pair(programs, config, f"{rel}:{line}", rel, pair)
            for index, token in enumerate(view):
                api = token.text
                if token.kind != "ident" or api not in FILE_PROGRAM_APIS and api not in LITERAL_PROGRAM_APIS:
                    continue
                if index and _is(view[index - 1], "::"):
                    continue   # definition
                site, arity = f"{rel}:{token.line}", FILE_PROGRAM_APIS.get(api) or LITERAL_PROGRAM_APIS[api]
                arguments = _call_arguments(view, index)
                if arguments is None:
                    if index + 1 < len(view) and _is(view[index + 1], "("):
                        problems[f"{site} {api}"] = "UNKNOWN program call: unbalanced arguments"
                    continue
                if not arguments or any(_is_declaration(a) for a in arguments):
                    continue   # declaration, or UTextRenderer::CreateShader()
                if len(arguments) != arity:
                    problems[f"{site} {api}"] = (f"UNKNOWN program call: expected {arity} arguments, "
                                                 f"found {len(arguments)}")
                    continue
                if api in FILE_PROGRAM_APIS:
                    _add_file_program(programs, problems, notes, root, interface, config, site, api,
                                      view, index, arguments[-2:])
                else:
                    _add_literal_program(programs, notes, interface, config, site, api, view, index,
                                         arguments[-2:], rel)
    return list(programs.values()), problems, notes


def _add_file_program(programs, problems, notes, root, interface, config, site, api, view, index, arguments):
    paths = [_literal(argument) for argument in arguments]
    if any(path is None for path in paths):
        if all(path or _resolve_source(view, index, argument) == "parameter"
               for path, argument in zip(paths, arguments)):
            return   # forwarding layer (UShaderManager::CreateShader)
        problems[f"{site} {api}"] = "UNKNOWN program call: shader paths are not string literals"
        return
    vertex, fragment = (runtime_shader_path(path[0], config) for path in paths)
    missing = [path for path in (vertex, fragment) if not (root / path).is_file()]
    if missing:
        if config == "gles":
            notes[f"{site} [gles]"] = f"GLES counterpart missing ({', '.join(missing)}); not linked for GLES"
        else:
            problems[f"{site} {api}"] = f"desktop program references missing shader file(s): {', '.join(missing)}"
        return
    key = ("files", config, vertex, fragment)
    if key not in programs:
        try:
            vertex_text = expand_includes(root / vertex, (root / vertex).read_text(encoding="utf-8"), root / "shaders")
            fragment_text = expand_includes(root / fragment, (root / fragment).read_text(encoding="utf-8"), root / "shaders")
        except ValueError as exc:
            problems[f"{site} {api}"] = f"shader #include error: {exc}"
            return
        defines = []
        if config == "desktop" and (Path(vertex).name, Path(fragment).name) == GREEDY_PAIR and \
                greedy_preamble_applies(vertex_text, fragment_text):
            defines = [GREEDY_DEFINE]
            vertex_text = apply_greedy_preamble(vertex_text, defines)
            fragment_text = apply_greedy_preamble(fragment_text, defines)
        programs[key] = Program(config, "files", vertex, fragment, defines, [],
                                expand_interface(vertex_text, interface), expand_interface(fragment_text, interface))
    if site not in programs[key].sites:
        programs[key].sites.append(site)


def _add_literal_program(programs, notes, interface, config, site, api, view, index, arguments, rel):
    resolved = [_resolve_source(view, index, argument) for argument in arguments]
    if "parameter" in resolved:
        return   # forwarding layer (UShaderManager::CreateShaderFromStrings)
    if any(item is None for item in resolved):
        stages = [s for s, item in zip(("vertex", "fragment"), resolved) if item is None]
        notes[f"{site} {api}"] = (f"UNPAIRED literal program: {' and '.join(stages)} source is not a "
                                  "string literal in scope (best effort); not linked")
        return
    pair = [(expand_interface(text, interface), token) for text, token in resolved]
    _record_literal_pair(programs, config, site, rel, pair)


def _record_literal_pair(programs, config, site, rel, pair):
    (vertex_text, vertex_token), (fragment_text, fragment_token) = pair
    vertex, fragment = f"{rel}:{vertex_token.line}", f"{rel}:{fragment_token.line}"
    key = ("literals", rel, vertex_token.start, fragment_token.start)
    if key not in programs:
        programs[key] = Program(config, "literals", vertex, fragment, [], [], vertex_text, fragment_text)
    program = programs[key]
    if config not in program.config.split("+"):
        program.config += "+" + config
    if site not in program.sites:
        program.sites.append(site)


# --- plan / run -------------------------------------------------------------

def plan(root: Path = ROOT, interface: str | None = None) -> Plan:
    """Collect every unit and program and every contract problem (no glslang)."""
    if interface is None:
        interface = section_light_interface(root / INTERFACE_RELATIVE)
    units, skipped, problems, warnings = collect_file_units(interface, root / "shaders", root)
    face_units, consumed, face_problems = face_mask_units(root)
    if face_problems:
        problems[f"{FACE_MASK_SOURCE} [offline assembly]"] = "UNKNOWN: " + "; ".join(face_problems)
    preamble_problems = check_shipping_preamble(root)
    if preamble_problems:
        problems[f"{SHADER_MANAGER} [greedy preamble]"] = "UNKNOWN: " + "; ".join(preamble_problems)
    sources = load_sources(root)
    literal_units, uncovered = collect_literal_units(root, sources, consumed)
    programs, program_problems, notes = collect_programs(sources, interface, root)
    problems.update(program_problems)
    for rel, line in KNOWN_ASSEMBLED:
        if (root / rel).is_file() and (rel not in sources or
                                       line not in {text.strip() for text in sources[rel].lines}):
            warnings.append(f"KNOWN_ASSEMBLED entry no longer matches any source line: {rel}: {line}")
    paired = {name for p in programs if p.kind == "literals" for name in (p.vertex, p.fragment)}
    for unit in literal_units:
        if unit.stage in ("vert", "frag") and unit.name not in paired:
            notes[unit.name] = f"UNPAIRED {unit.stage} literal: compiled alone, no runtime link partner resolved"
    return Plan(units + face_units + literal_units, sorted(programs, key=lambda p: (p.kind, p.name)),
                skipped, uncovered, problems, warnings, notes)


def _safe(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9_.-]", "_", name)[-80:]


def _run(command: list[str]) -> tuple[int, str]:
    run = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return run.returncode, (run.stdout + run.stderr).strip()


def compile_unit(glslang: str, unit: Unit, workdir: Path) -> Result:
    lint = reserved_word_findings(unit.text)
    source = Path(tempfile.mkdtemp(dir=workdir)) / (_safe(unit.name) + "." + unit.stage)
    source.write_text(unit.text, encoding="utf-8")
    code, log = _run([glslang, "-S", unit.stage, str(source)])
    return Result(unit.name, unit.stage, code == 0 and not lint, lint, "" if code == 0 else log)


def link_program(glslang: str, program: Program, workdir: Path) -> Result:
    """``glslangValidator -l vertex.vert fragment.frag``: compile both stages and link."""
    folder = Path(tempfile.mkdtemp(dir=workdir))
    vertex = folder / (_safe(Path(program.vertex).name) + ".vert")
    fragment = folder / (_safe(Path(program.fragment).name) + ".frag")
    vertex.write_text(program.vertex_text, encoding="utf-8")
    fragment.write_text(program.fragment_text, encoding="utf-8")
    code, log = _run([glslang, "-l", str(vertex), str(fragment)])
    return Result(program.name, "link", code == 0, [], "" if code == 0 else log)


def find_glslang(explicit: str | None) -> str:
    candidates = [explicit, shutil.which("glslangValidator"), shutil.which("glslang")]
    sdk = os.environ.get("VULKAN_SDK")
    if sdk:
        candidates += [str(Path(sdk) / "Bin" / "glslangValidator.exe"),
                       str(Path(sdk) / "bin" / "glslangValidator")]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return candidate
    raise SystemExit("glslangValidator not found: install the Vulkan SDK or pass --glslang")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--glslang", help="path to glslangValidator")
    parser.add_argument("--json", type=Path, help="write a machine-readable report")
    parser.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 1),
                        help="parallel glslang processes (default: up to 8)")
    args = parser.parse_args(argv)
    glslang = find_glslang(args.glslang)
    work = plan()
    with tempfile.TemporaryDirectory(prefix="cuba-shaders-") as temp, \
            ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        compiled = list(pool.map(lambda unit: compile_unit(glslang, unit, Path(temp)), work.units))
        linked = list(pool.map(lambda program: link_program(glslang, program, Path(temp)), work.programs))
    sites = {p.name: p.sites for p in work.programs}
    for r in compiled + linked:
        print(f"{'PASS' if r.ok else 'FAIL'}  {r.stage:4}  {r.name}")
        for finding in r.lint:
            print(f"        lint: {finding}")
        if r.log:
            if r.stage == "link":
                print("        used by: " + ", ".join(sites.get(r.name, [])))
            print("        " + r.log.replace("\n", "\n        "))
    for name, reason in sorted(work.skipped.items()):
        print(f"SKIP        {name}: {reason}")
    for name, reason in sorted(work.uncovered.items()):
        print(f"UNCOVERED   {name}: {reason}")
    for name, reason in sorted(work.problems.items()):
        print(f"FAIL        {name}: {reason}")
    for warning in work.warnings:
        print(f"WARN        {warning}")
    for name, note in sorted(work.notes.items()):
        print(f"NOTE        {name}: {note}")
    failed = [r for r in compiled if not r.ok]
    unlinked = [r for r in linked if not r.ok]
    unknown = sorted(n for n, reason in work.uncovered.items() if reason.startswith("UNKNOWN"))
    status = "FAIL" if failed or unlinked or unknown or work.problems else "PASS"
    print(f"\n{len(compiled) - len(failed)}/{len(compiled)} shaders pass; "
          f"{len(linked) - len(unlinked)}/{len(linked)} programs link; "
          f"{len(work.skipped)} skipped; {len(work.uncovered)} embedded sources not compiled offline"
          + (f"; {len(unknown)} UNKNOWN assembled sources" if unknown else "")
          + (f"; {len(work.problems)} contract failures" if work.problems else "")
          + (f"; {len(work.warnings)} warnings" if work.warnings else "")
          + f"; {status}")
    if args.json:
        args.json.write_text(json.dumps({
            "glslang": glslang,
            "results": [r.__dict__ for r in compiled + linked],
            "programs": [{"name": p.name, "config": p.config, "kind": p.kind, "vertex": p.vertex,
                          "fragment": p.fragment, "defines": p.defines, "sites": p.sites}
                         for p in work.programs],
            "skipped": work.skipped, "uncovered": work.uncovered, "problems": work.problems,
            "warnings": work.warnings, "notes": work.notes,
            "status": status}, indent=2) + "\n", encoding="utf-8")
    return 1 if status == "FAIL" else 0


if __name__ == "__main__":
    sys.exit(main())
