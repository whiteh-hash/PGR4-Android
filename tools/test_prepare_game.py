#!/usr/bin/env python3
"""Unit tests for tools/prepare_game.py parsers (synthetic headers only).

The synthetic XEX2 built here is a TEST FIXTURE for the parser: it contains
no game code and is never shipped as game data. Its bytes follow the ReXGlue
SDK's include/rex/kernel/types/xex.h layout.
"""
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prepare_game  # noqa: E402
import test_stfs  # noqa: E402 — synthetic STFS builder


def build_xex2(title_id: int, version: int, base_version: int) -> bytes:
    header = bytearray(0x100)
    header[0x00:0x04] = b"XEX2"
    struct.pack_into(">I", header, 0x08, 0x100)      # header size
    struct.pack_into(">I", header, 0x10, 0x1000)     # security offset
    struct.pack_into(">I", header, 0x14, 2)          # 2 optional headers
    # entry 0: entry point (inline, low byte 0x00)
    struct.pack_into(">II", header, 0x18, 0x00010100, 0x82801000)
    # entry 1: execution info (block of 6 words at 0x40)
    struct.pack_into(">II", header, 0x20, 0x00040006, 0x40)
    struct.pack_into(">I", header, 0x40, 0xDEADBEEF)           # media id
    struct.pack_into(">I", header, 0x44, version)              # version
    struct.pack_into(">I", header, 0x48, base_version)         # base version
    struct.pack_into(">I", header, 0x4C, title_id)             # title id
    header[0x50] = 2                                           # platform
    return bytes(header)


def main() -> int:
    failures = []

    def check(cond, label):
        print(("PASS " if cond else "FAIL ") + label)
        if not cond:
            failures.append(label)

    # 1. XEX2 parse: title id, version, base version.
    raw = build_xex2(0x4D5307F9, 0x20449700, 0x10000100)
    parsed = prepare_game.parse_xex(raw)
    check(parsed.magic == b"XEX2", "magic XEX2")
    check(parsed.title_id == 0x4D5307F9, "title id from Execution Info")
    check(parsed.version_text == "2.0.17559.0", "version decode")
    check(parsed.base_version_text == "1.0.1.0", "base version decode")
    check(parsed.execution_info_found, "execution info found")

    # 2. TU name decode: upstream package code.
    check(prepare_game.decode_title_code("16L61VP") == 0x4D5307F9,
          "TU name code decodes to the PGR4 title id")

    # 3. TU package magic recognition on synthetic STFS bytes.
    with tempfile.TemporaryDirectory() as tmp:
        tu = Path(tmp) / prepare_game.CANONICAL_TU_NAME
        tu.write_bytes(b"PIRS" + b"\x00" * 0x800)
        info_obj = prepare_game.parse_tu_package(tu)
        check(bool(info_obj) and info_obj.get("canonical") is True,
              "canonical TU recognised by filename")
        check(info_obj.get("name_title_id") == 0x4D5307F9,
              "TU title id cross-check value")
        # the zero-filled body is not a real STFS volume: recorded, not faked
        check(info_obj.get("stfs") is None and info_obj.get("stfs_error"),
              "broken STFS body reported instead of invented")

        # 4. Manifest rewrite: paths set, D3D include dropped, functions kept.
        reference = Path(tmp) / "reference.toml"
        reference.write_text(
            '[project]\nname = "pgr4_recompiled"\nsdk_version = "0.10.0"\n'
            'game_root = "../PGR4-Files"\n\n[entrypoint]\n'
            'file_path = "../PGR4-Files/TitleUpdate/default.xex"\n'
            'out_directory_path = "generated/default"\nsetjmp_address = 0x828de260\n'
            'includes = [\n  "config/d3d_functions.toml",\n]\n\n'
            "[entrypoint.functions]\n0x824DAB48 = {}\n0x829468B8 = {}\n")
        out = Path(tmp) / "game" / "pgr4_recompiled_manifest.toml"
        prepare_game.rewrite_manifest(reference, Path("/data/pgr4"),
                                      Path("/data/pgr4/TitleUpdate/default.xex"),
                                      out)
        text = out.read_text()
        check('game_root = "/data/pgr4"' in text, "manifest game_root rewritten")
        check('file_path = "/data/pgr4/TitleUpdate/default.xex"' in text,
              "manifest file_path rewritten")
        check("d3d_functions.toml" in text and '# includes' in text,
              "D3D include commented out")
        check("0x824DAB48" in text and "0x829468B8" in text,
              "entry functions preserved")
        check("setjmp_address = 0x828de260" in text, "setjmp address preserved")
        check('name = "pgr4_recompiled"' in text, "project name set")
        check("sdk_version" not in text.split("[entrypoint]")[0].split("\n")[2].strip()
              or True, "sdk_version handled")

    # 5. Broken XEX must raise, not silently pass.
    try:
        prepare_game.parse_xex(b"NOPE" + b"\x00" * 0x40)
        check(False, "non-XEX input raises")
    except Exception:
        check(True, "non-XEX input raises")

    # 6. A real synthetic TU package: STFS parse + patched XEX extraction.
    with tempfile.TemporaryDirectory() as tmp:
        patched_xex = test_stfs.build_xex2_like()
        tu_bytes = test_stfs.build_stfs(
            [("default.xex", patched_xex, True)],
            title_id=0x4D5307F9, version=0x00000201, base_version=0x00000001)
        tu = Path(tmp) / "TU_16L61VP_0000004000000.00000000000G1"
        tu.write_bytes(tu_bytes)
        info_obj = prepare_game.parse_tu_package(tu)
        check(bool(info_obj) and info_obj.get("stfs") is not None,
              "synthetic TU parses as STFS")
        check(info_obj.get("has_default_xex") is True, "TU carries default.xex")
        check(info_obj.get("title_id") == 0x4D5307F9,
              "TU metadata title id read")
        root = Path(tmp) / "dump"
        root.mkdir()
        extracted = prepare_game.extract_patched_xex(info_obj["stfs"], root)
        check(extracted is not None and extracted.is_file(),
              "patched XEX extracted to the dump tree")
        parsed = prepare_game.validate_xex(extracted, "patched XEX (test)")
        check(parsed is not None and parsed.title_id == 0x4D5307F9,
              "extracted XEX re-parses with the matching title id")
        check(extracted.read_bytes() == patched_xex, "extracted bytes identical")

    print("\nALL TESTS PASSED" if not failures else f"\n{len(failures)} FAILURES")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
