"""Write Windows version properties to the unsigned Actual Installer output."""
from __future__ import annotations

import ctypes
from pathlib import Path
import re
import struct
import tempfile


def _align(raw: bytes) -> bytes:
    return raw + bytes(-len(raw) % 4)


def _block(name, *, text=False, data=b"", children=b""):
    # VS_VERSIONINFO strings count UTF-16 code units, binary fields count bytes.
    size = len(data) // 2 if text else len(data)
    header = struct.pack("<HHH", 0, size, int(text)) + (name + "\0").encode("utf-16le")
    body = _align(header) + data
    if children:
        body = _align(body) + children
    return struct.pack("<H", len(body)) + body[2:]


def version_info(version, publisher, copyright_text):
    components = [int(n) for n in version.split(".")]
    if len(components) not in (3, 4) or any(not 0 <= n <= 65535 for n in components):
        raise ValueError(f"Incorrect Windows version {version}")
    major, minor, patch, revision = (components + [0])[:4]
    ms, ls = major << 16 | minor, patch << 16 | revision
    fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, ms, ls, ms, ls, 0x3F, 0, 0x40004, 1, 0, 0, 0)
    values = {"CompanyName": publisher, "FileVersion": version, "LegalCopyright": copyright_text,
              "ProductName": "Cubatarium", "ProductVersion": version}
    strings = b"".join(_align(_block(key, text=True, data=(value + "\0").encode("utf-16le")))
                       for key, value in values.items())
    table = _block("040904b0", text=True, children=strings)
    translation = _block("Translation", data=struct.pack("<HH", 1033, 1200))
    return _block("VS_VERSION_INFO", data=fixed, children=(
        _block("StringFileInfo", text=True, children=table) +
        _block("VarFileInfo", text=True, children=translation)))


def archive_offset(raw):
    """Actual Installer 10.7 stores its ZIP immediately after the PE sections."""
    pe, = struct.unpack_from("<I", raw, 60)
    if raw[:2] != b"MZ" or raw[pe:pe+4] != b"PE\0\0":
        raise ValueError("Not a Windows setup file")
    count, = struct.unpack_from("<H", raw, pe + 6)
    size, = struct.unpack_from("<H", raw, pe + 20)
    optional = pe + 24
    magic, = struct.unpack_from("<H", raw, optional)
    directory = optional + {0x10B: 96, 0x20B: 112}[magic]
    if any(struct.unpack_from("<2I", raw, directory + 8 * 4)):
        raise ValueError("Cannot stamp a signed setup file")
    sections = optional + size
    return max(sum(struct.unpack_from("<2I", raw, sections + i * 40 + 16)) for i in range(count))


def _write_version(path, data):
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    begin, update, finish = kernel.BeginUpdateResourceW, kernel.UpdateResourceW, kernel.EndUpdateResourceW
    ptr = ctypes.c_void_p
    begin.argtypes, begin.restype = [ctypes.c_wchar_p, ctypes.c_int], ptr
    update.argtypes = [ptr, ptr, ptr, ctypes.c_ushort, ctypes.c_char_p, ctypes.c_uint32]
    finish.argtypes = [ptr, ctypes.c_int]
    handle = begin(str(path), False)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    if not update(handle, 16, 1, 1033, data, len(data)):
        error = ctypes.get_last_error()
        finish(handle, True)
        raise ctypes.WinError(error)
    if not finish(handle, False):
        raise ctypes.WinError(ctypes.get_last_error())


def stamp(path, data):
    # Windows resource updates may drop trailing files. Work on a private copy
    # of the resource-bearing part and preserve the original ZIP and trailer.
    raw = path.read_bytes()
    offset = archive_offset(raw)
    if raw[offset:offset+4] != b"PK\x03\x04":
        raise ValueError("Unexpected Actual Installer archive layout")
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        staged = Path(tmp) / path.name
        staged.write_bytes(raw[:offset])
        _write_version(staged, data)
        header = staged.read_bytes()
        if len(header) != offset or archive_offset(header) != offset:
            raise ValueError("Setup resource changes would move the archive")
        with staged.open("ab") as output:
            output.write(raw[offset:])
        if staged.read_bytes()[offset:] != raw[offset:]:
            raise ValueError("Setup archive changed")
        staged.replace(path)


if __name__ == "__main__":
    folder = Path(__file__).resolve().parent
    project = (folder / "Cubatarium.aip").read_text(encoding="utf-8-sig")
    version, publisher, rights = (re.findall(rf"^{key}=(.+)$", project, re.MULTILINE)[0]
                                  for key in ("AppVersion", "CompanyName", "Copyright"))
    stamp(folder / f"Cubatarium-{version}.exe", version_info(version, publisher, rights))
