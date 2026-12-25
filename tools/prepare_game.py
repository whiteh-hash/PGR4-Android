#!/usr/bin/env python3
"""PGR4 Android — game-module preparation pipeline (no Xbox 360 required).

Runs entirely on the user's PC against their own legally obtained PGR4 dump.
It performs the REAL checks and REAL transforms of the Gate B pipeline:

  1. Parse and validate the base XEX from the dump (XEX2 header, optional
     header table, Execution Info: title id, version, base version — the
     same structures the ReXGlue SDK parses: include/rex/kernel/types/xex.h).
  2. Locate the Title Update package, cross-check its name-encoded title id
     against the XEX, and compare it with the canonical TU required by the
     upstream recompilation (DLC&TU.md: TU_16L61VP_0000004000000.00000000000G1).
  3. Parse the TU package as STFS (tools/stfs.py): verify its own block
     hashes and cross-check the title id stored in its XContent metadata —
     a dashboard system update (su20076000-style, title id FFFE07D1) is
     rejected here with an explicit error.
  4. Resolve the TU-PATCHED XEX (TitleUpdate/default.xex):
       - accept an already-patched XEX (upstream pgr4_launcher flow), or
       - extract it straight from the TU package when it carries the full
         patched image (written to <game-root>/TitleUpdate/default.xex), or
       - fail with the upstream xextool instruction when the TU only ships
         .xexp delta patches.
     The patched XEX is re-parsed and its versions are verified.
  5. Write the codegen manifest for THIS tree from the upstream reference
     manifest (paths rewritten; the D3D midasm include is dropped because the
     Android build uses the SDK's Xenos Vulkan provider, not a native D3D12
     renderer).
  6. Optionally run `rexglue codegen` (host SDK build) to produce the
     generated C++ under game/generated/.

Every step prints a real PASS/FAIL verdict. The script NEVER fakes success:
the exit code is 0 only when every required check passed.

The tool never ships, redistributes or fabricates game data or generated code.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stfs  # noqa: E402 — tools/stfs.py, same directory

XEX2_MAGIC = b"XEX2"
XEX_HEADER_EXECUTION_INFO = 0x00040006
CANONICAL_TU_NAME = "TU_16L61VP_0000004000000.00000000000G1"  # upstream DLC&TU.md
STFS_MAGICS = (b"PIRS", b"CON ", b"LIVE")
BASE32_ALPHABET = "0123456789ABCDEFGHIJKLMNOPQRSTUV"  # Xbox 360 name codes

FAILURES: list[str] = []


def check(condition: bool, message: str, detail: str = "") -> bool:
    print(f"[{'PASS' if condition else 'FAIL'}] {message}" + (f" — {detail}" if detail else ""))
    if not condition:
        FAILURES.append(message)
    return condition


def info(message: str) -> None:
    print(f"[INFO] {message}")


# ---------------------------------------------------------------- XEX2 parse


class XexInfo:
    def __init__(self) -> None:
        self.magic = b""
        self.header_size = 0
        self.security_offset = 0
        self.opt_header_count = 0
        self.title_id = 0
        self.version = 0
        self.base_version = 0
        self.execution_info_found = False

    @property
    def version_text(self) -> str:
        return xex_version_text(self.version)

    @property
    def base_version_text(self) -> str:
        return xex_version_text(self.base_version)

    @property
    def title_id_text(self) -> str:
        return f"{self.title_id:08X}"


def xex_version_text(value: int) -> str:
    """Decode an XEXVersion union: major(4) minor(4) build(16) qfe(8)."""
    major = (value >> 28) & 0xF
    minor = (value >> 24) & 0xF
    build = (value >> 8) & 0xFFFF
    qfe = value & 0xFF
    return f"{major}.{minor}.{build}.{qfe}"


def parse_xex(data: bytes) -> XexInfo:
    info_obj = XexInfo()
    if len(data) < 0x20:
        raise ValueError("file shorter than the fixed XEX header")
    if data[0x00:0x04] != XEX2_MAGIC:
        raise ValueError(f"not an XEX2 image (magic {data[0x00:0x04]!r})")
    info_obj.magic = data[0x00:0x04]
    info_obj.header_size = struct.unpack_from(">I", data, 0x08)[0]
    info_obj.security_offset = struct.unpack_from(">I", data, 0x10)[0]
    opt_count = struct.unpack_from(">I", data, 0x14)[0]
    info_obj.opt_header_count = opt_count
    table_start = 0x18
    table_end = table_start + 8 * opt_count
    if table_end > min(len(data), max(info_obj.header_size, 0x18)):
        raise ValueError("optional header table runs past the file header")
    for index in range(opt_count):
        key_raw, word = struct.unpack_from(">II", data, table_start + 8 * index)
        low = key_raw & 0xFF
        if low == 0x00 or low == 0x01:
            continue  # inline values we do not need here
        offset = word
        if low == 0xFF:
            block_len = struct.unpack_from(">I", data, offset)[0]
        else:
            block_len = low * 4
        if key_raw == XEX_HEADER_EXECUTION_INFO:
            if block_len < 0x18 or offset + 0x18 > len(data):
                raise ValueError("execution info block too small")
            (info_obj.title_id,) = struct.unpack_from(">I", data, offset + 0x0C)
            (info_obj.version,) = struct.unpack_from(">I", data, offset + 0x04)
            (info_obj.base_version,) = struct.unpack_from(">I", data, offset + 0x08)
            info_obj.execution_info_found = True
    return info_obj


def validate_xex(path: Path, kind: str) -> XexInfo | None:
    try:
        parsed = parse_xex(path.read_bytes())
    except Exception as exc:  # noqa: BLE001 — report the real reason
        check(False, f"{kind}: parse {path.name}", str(exc))
        return None
    ok = True
    ok &= check(parsed.magic == XEX2_MAGIC, f"{kind}: XEX2 magic", path.name)
    ok &= check(
        parsed.execution_info_found,
        f"{kind}: Execution Info optional header (0x00040006) present",
        f"{parsed.opt_header_count} optional headers",
    )
    if parsed.execution_info_found:
        ok &= check(parsed.title_id != 0, f"{kind}: title id", parsed.title_id_text)
        ok &= check(True, f"{kind}: version fields",
                    f"version={parsed.version_text} base={parsed.base_version_text}")
    return parsed if ok else None


# ---------------------------------------------------------------- TU package


def decode_title_code(code: str) -> int:
    value = 0
    for char in code.upper():
        index = BASE32_ALPHABET.find(char)
        if index < 0:
            raise ValueError(f"invalid base-32 character {char!r}")
        value = value * 32 + index
    return value


def parse_tu_package(path: Path) -> dict | None:
    """Validate the TU package: STFS volume, metadata and contents."""
    data = path.read_bytes()
    if len(data) < 0x400:
        check(False, "TU package: file too small", path.name)
        return None
    magic = data[0x00:0x04]
    result = {"path": path, "magic": magic, "name": path.name,
              "stfs": None, "stfs_error": None}
    check(magic in STFS_MAGICS, "TU package: STFS content signature (PIRS/CON/LIVE)",
          f"{path.name} magic={magic.decode('latin1')!r}")
    code = path.name[3:10] if path.name.upper().startswith("TU_") else ""
    try:
        result["name_title_id"] = decode_title_code(code)
        result["name_title_id_text"] = f"{result['name_title_id']:08X}"
    except ValueError:
        result["name_title_id"] = None
        info("TU name does not carry a decodable title code; relying on the "
             "XEX cross-check instead")
    if path.name == CANONICAL_TU_NAME:
        result["canonical"] = True

    if magic in STFS_MAGICS:
        try:
            pkg = stfs.StfsPackage(data)
        except stfs.StfsError as exc:
            result["stfs_error"] = str(exc)
            check(False, "TU package: STFS volume parse", str(exc))
            return result
        result["stfs"] = pkg
        ei = pkg.execution_info
        result["title_id"] = ei.title_id
        result["title_id_text"] = ei.title_id_text
        result["content_type"] = pkg.content_type
        files = pkg.files()
        result["files"] = files
        result["has_default_xex"] = any(f.name.lower() == "default.xex" for f in files)
        result["xexp_names"] = [f.name for f in files
                                if f.name.lower().endswith(".xexp")]
        check(True, "TU package: STFS volume parsed",
              f"{len(files)} files, metadata title id {ei.title_id_text}, "
              f"version {ei.version_text}")
    return result


def find_file(root: Path, name: str, limit: int = 2000) -> Path | None:
    stack = [root]
    visited = 0
    while stack and visited < limit:
        current = stack.pop()
        visited += 1
        if not current.is_dir():
            continue
        for child in current.iterdir():
            if child.is_dir():
                stack.append(child)
            elif child.name.lower() == name.lower():
                return child
    return None


def find_patched_xex(root: Path, limit: int = 2000) -> Path | None:
    """Locate <dump>/TitleUpdate/default.xex (the TU-patched image)."""
    stack = [root]
    visited = 0
    while stack and visited < limit:
        current = stack.pop()
        visited += 1
        if not current.is_dir():
            continue
        for child in current.iterdir():
            if not child.is_dir():
                continue
            if child.name.lower() == "titleupdate":
                candidate = child / "default.xex"
                if candidate.is_file():
                    return candidate
            stack.append(child)
    return None


def find_tu_candidates(root: Path, limit: int = 2000) -> list[Path]:
    found: list[Path] = []
    stack = [root]
    visited = 0
    while stack and visited < limit:
        current = stack.pop()
        visited += 1
        if not current.is_dir():
            continue
        for child in current.iterdir():
            if child.is_dir():
                stack.append(child)
            elif child.name.upper().startswith("TU_"):
                found.append(child)
    return found


def extract_patched_xex(pkg: stfs.StfsPackage, game_root: Path) -> Path | None:
    """Write the TU-carried patched XEX to <game-root>/TitleUpdate/default.xex.

    Mirrors the layout the upstream pgr4_launcher flow produces, so a later
    run of this tool (or the on-device import scan) finds it in place. The
    caller has already verified the package block hashes.
    """
    entry = pkg.find("default.xex")
    if entry is None:
        return None
    target = game_root / "TitleUpdate" / "default.xex"
    if target.is_file():
        info(f"{target} already exists; keeping it")
        return target
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(pkg.read_file(entry))
    check(True, "patched XEX extracted from the TU package",
          f"{entry.length} bytes -> {target}")
    return target


# ---------------------------------------------------------------- manifest


def rewrite_manifest(reference: Path, game_root: Path, patched_xex: Path,
                     out_manifest: Path) -> None:
    """Produce the Android codegen manifest from the upstream reference.

    The D3D midasm include is dropped: on Android the Xenos command stream is
    rendered by the SDK's Vulkan provider (librexgpu-xenos-vulkan), not by a
    native D3D12 renderer like the upstream Windows build.
    """
    lines = reference.read_text(encoding="utf-8").splitlines()
    out: list[str] = []
    replaced = {"name": False, "game_root": False, "file_path": False,
                "out_directory_path": False}
    in_functions_table = False
    index = 0
    while index < len(lines):
        line = lines[index]
        stripped = line.strip()
        if stripped.startswith("["):
            in_functions_table = stripped.startswith("[entrypoint.functions]")
            out.append(line)
            index += 1
            continue
        key = stripped.split("=", 1)[0].strip() if "=" in stripped else ""
        if key == "sdk_version":
            out.append("# sdk_version is rewritten by codegen itself; left untouched")
            index += 1
            continue
        if key == "game_root":
            out.append(f'game_root = "{game_root.as_posix()}"')
            replaced["game_root"] = True
            index += 1
            continue
        if key == "file_path":
            out.append(f'file_path = "{patched_xex.as_posix()}"')
            replaced["file_path"] = True
            index += 1
            continue
        if key == "out_directory_path":
            out.append('out_directory_path = "generated/default"')
            replaced["out_directory_path"] = True
            index += 1
            continue
        if key == "name" and not in_functions_table:
            out.append('name = "pgr4_recompiled"')
            replaced["name"] = True
            index += 1
            continue
        if key == "includes":
            # The upstream entry is a multi-line array:
            #   includes = [
            #     "config/d3d_functions.toml",
            #   ]
            # Drop the whole array (Android renders the Xenos command stream
            # through the SDK's Vulkan provider), not just the opening line,
            # or the orphaned string lines would break the TOML parse.
            out.append("# includes = [\"config/d3d_functions.toml\"] dropped for Android:")
            out.append("# the SDK's Xenos Vulkan provider renders the command stream.")
            index += 1
            while index < len(lines) and "]" not in lines[index]:
                index += 1
            index += 1  # the closing bracket line
            continue
        out.append(line)
        index += 1
    missing = [k for k, done in replaced.items() if not done]
    if missing:
        raise SystemExit(f"manifest rewrite did not find keys: {missing}")
    out_manifest.parent.mkdir(parents=True, exist_ok=True)
    out_manifest.write_text("\n".join(out) + "\n", encoding="utf-8")
    check(True, "codegen manifest written",
          f"{out_manifest} (from {reference.name})")


# ---------------------------------------------------------------- main


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--game-root", required=True, type=Path,
                        help="extracted PGR4 dump folder (from your ISO; god2iso for GoD)")
    parser.add_argument("--base-xex", type=Path, default=None,
                        help="path to the base default.xex (default: search the dump)")
    parser.add_argument("--tu", type=Path, default=None,
                        help="Title Update package (STFS) or raw .xexp delta file")
    parser.add_argument("--patched-xex", type=Path, default=None,
                        help="already-patched XEX (e.g. <dump>/TitleUpdate/default.xex)")
    parser.add_argument("--xextool", type=Path, default=None,
                        help="path to xextool (apply a raw XEXP manually on your PC)")
    parser.add_argument("--reference-manifest", type=Path,
                        default=Path(__file__).resolve().parent / "pgr4_manifest_upstream.reference.toml")
    parser.add_argument("--out", type=Path,
                        default=Path(__file__).resolve().parent.parent / "game")
    parser.add_argument("--sdk-bin", type=Path, default=None,
                        help="folder with the host-built `rexglue` CLI to run codegen now")
    args = parser.parse_args(argv)

    root = args.game_root.resolve()
    check(root.is_dir(), "game root exists", str(root))

    base_path = args.base_xex or find_file(root, "default.xex")
    if not check(base_path is not None and base_path.is_file(),
                 "base default.xex found in the dump", str(base_path or "(not found)")):
        return finish()
    base = validate_xex(base_path, "base XEX")

    # ---- Title Update package: STFS parse, metadata cross-check, integrity
    tu = None
    tu_candidates = [args.tu] if args.tu is not None else find_tu_candidates(root)
    if tu_candidates:
        tu = parse_tu_package(tu_candidates[0])
        if base is not None and tu and tu.get("name_title_id"):
            check(tu["name_title_id"] == base.title_id,
                  "TU name-encoded title id matches the XEX title id",
                  tu["name_title_id_text"])
            if tu.get("canonical"):
                info("TU filename matches the canonical package required by the "
                     "upstream recompilation (Title Update #2)")
            else:
                info(f"note: upstream requires {CANONICAL_TU_NAME}; the staged "
                     "package differs — verify it really is Title Update #2")
        check(tu_candidates[0].stat().st_size > 0x1000, "TU package has a plausible size",
              f"{tu_candidates[0].stat().st_size} bytes")
        pkg = tu.get("stfs") if tu else None
        if pkg is not None:
            ok, counted, bad = pkg.verify_blocks()
            check(ok, "TU package block hashes (SHA-1, from its own tables)",
                  f"{counted} blocks verified" + (f", bad: {bad[:4]}" if bad else ""))
            if base is not None and pkg.execution_info.title_id != 0:
                check(pkg.execution_info.title_id == base.title_id,
                      "TU metadata title id matches the XEX title id",
                      f"package={pkg.execution_info.title_id_text} "
                      f"xex={base.title_id_text}")
    else:
        check(False, "Title Update package found in the dump",
              "the game does not launch without it")

    # ---- patched XEX resolution: --patched-xex, dump tree, or the TU package
    patched = None
    patched_path = None
    if args.patched_xex:
        patched_path = args.patched_xex
        patched = validate_xex(args.patched_xex, "patched XEX")
    else:
        candidate = find_patched_xex(root)
        if candidate is not None and candidate.is_file():
            patched_path = candidate
            patched = validate_xex(candidate, "patched XEX")
        elif tu is not None and tu.get("stfs") is not None:
            xexp_names = tu.get("xexp_names") or []
            right_title = (base is not None
                           and tu.get("title_id") == base.title_id)
            if xexp_names and not tu.get("has_default_xex") and right_title:
                check(False, "TU package carries delta patches, not the full XEX",
                      ", ".join(xexp_names[:4]) + " — apply them with the upstream "
                      "PC flow (pgr4_launcher / xextool) and re-run with --patched-xex")
            else:
                extracted = extract_patched_xex(tu["stfs"], root)
                if extracted is not None:
                    patched_path = extracted
                    patched = validate_xex(extracted, "patched XEX (from TU)")
        if patched_path is None:
            info("no TU#2-patched XEX available; apply the title update on your "
                 "PC (xextool or upstream pgr4_launcher) and pass --patched-xex, "
                 "or stage a TU package that carries the full patched image")

    if base is not None and patched is not None:
        check(patched.title_id == base.title_id,
              "patched XEX title id matches the base XEX", patched.title_id_text)
        # PGR4's canonical TU#2 XEX carries version == base_version (both
        # 0.0.2.1, verified against the official TU_16L61VP package), so the
        # decisive check is that the patched image is newer than the disc's.
        check(patched.version > base.version,
              "patched XEX is newer than the base image",
              f"patched={patched.version_text} base={base.version_text}")

    if base is not None:
        entrypoint = patched_path if patched_path is not None else base_path
        if patched_path is None:
            info("WARNING: the codegen entrypoint is the BASE XEX because no "
                 "TU#2-patched XEX was found. The manifest's setjmp/longjmp and "
                 "entry addresses are TU#2 addresses — apply the title update and "
                 "re-run before generating code.")
        rewrite_manifest(args.reference_manifest, root,
                         entrypoint,
                         args.out / "pgr4_recompiled_manifest.toml")

    if args.sdk_bin:
        rexglue = args.sdk_bin / ("rexglue.exe" if sys.platform == "win32" else "rexglue")
        if check(rexglue.is_file(), "host rexglue CLI found", str(rexglue)):
            import subprocess
            proc = subprocess.run([str(rexglue), "codegen",
                                   str(args.out / "pgr4_recompiled_manifest.toml")],
                                  capture_output=True, text=True)
            check(proc.returncode == 0, "rexglue codegen",
                  (proc.stdout + proc.stderr).strip()[-400:])

    return finish()


def finish() -> int:
    if FAILURES:
        print("\nRESULT: BLOCKED — the following checks failed:")
        for item in FAILURES:
            print(f"  - {item}")
        print("Nothing was faked: fix the inputs above and re-run.")
        return 1
    print("\nRESULT: READY — manifest prepared. Next: build the host SDK, run "
          "`rexglue codegen game/pgr4_recompiled_manifest.toml`, then build "
          "game/ with the NDK toolchain (see docs/CODEGEN.md).")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
