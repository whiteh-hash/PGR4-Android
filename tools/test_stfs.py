#!/usr/bin/env python3
"""Unit tests for tools/stfs.py (synthetic STFS packages only).

build_stfs() assembles a real STFS volume — XContent header, volume
descriptor, level-0 hash table with valid SHA-1s, file table and data
blocks — following the ReXGlue SDK's filesystem package reader
(include/rex/filesystem/stfs.h). The fixtures carry no game data.
"""
import hashlib
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stfs  # noqa: E402

BLOCK = stfs.STFS_BLOCK_SIZE


def build_stfs(files, title_id=0x4D5307F9, version=0x00000201,
               base_version=0x00000001, content_type=0x000B0000):
    """Assemble an STFS package. files: list of (name, content, contiguous).

    Layout (read-only format, one hash block per table):
      header block | L0 hash table slot | logical block 0 (file table) |
      logical blocks 1..N (file data)
    """
    # ---- allocate logical blocks: 0 is the file table, data follows
    placements = []  # (name, content, contiguous, [logical blocks])
    cursor = 1
    for name, content, contiguous in files:
        n = max(1, (len(content) + BLOCK - 1) // BLOCK)
        placements.append((name, content, contiguous, list(range(cursor, cursor + n))))
        cursor += n
    total_blocks = cursor  # file table + data blocks

    pkg = bytearray((1 + total_blocks + 1) * BLOCK)  # header, hash slot, blocks
    # ---- header block
    pkg[0x00:0x04] = b"PIRS"
    struct.pack_into(">I", pkg, 0x340, 0x1000)              # header_size
    struct.pack_into(">I", pkg, 0x344, content_type)        # content_type
    struct.pack_into(">I", pkg, 0x348, 1)                   # metadata_version
    struct.pack_into(">Q", pkg, 0x34C, sum(len(c) for _, c, _ in files))
    struct.pack_into(">I", pkg, 0x354, 0)                   # media id
    struct.pack_into(">I", pkg, 0x358, version)
    struct.pack_into(">I", pkg, 0x35C, base_version)
    struct.pack_into(">I", pkg, 0x360, title_id)
    pkg[0x364] = 2                                          # platform
    pkg[0x367] = 1                                          # disc count
    # ---- volume descriptor at 0x379
    d = 0x379
    pkg[d] = 0x24                                           # descriptor_length
    pkg[d + 1] = 0x00                                       # version
    pkg[d + 2] = 0x01                                       # flags: read-only
    struct.pack_into("<H", pkg, d + 3, 1)                   # file_table_block_count
    pkg[d + 5:d + 8] = bytes([0, 0, 0])                     # file_table_block = 0
    struct.pack_into(">I", pkg, d + 28, total_blocks)       # total_block_count
    struct.pack_into(">I", pkg, d + 32, 0)                  # free_block_count
    # volume_type = kSTFS (0) stays zeroed

    # ---- L0 hash table at the first slot after the header
    hash_off = BLOCK
    pkg[hash_off:hash_off + 4] = struct.pack(">I", min(total_blocks, 170))

    def logical_to_offset(b):
        # read-only format: one hash block precedes, so slot = b + 1 (b < 170)
        return (2 + b) * BLOCK

    # file table (logical block 0)
    table_off = logical_to_offset(0)
    for i, (name, content, contiguous, blocks) in enumerate(placements):
        e = table_off + i * 0x40
        pkg[e:e + len(name.encode())] = name.encode()
        flags = (0x40 if contiguous else 0x00) | len(name.encode())
        pkg[e + 0x28] = flags
        pkg[e + 0x29:e + 0x2C] = len(blocks).to_bytes(3, "little")   # valid
        pkg[e + 0x2C:e + 0x2F] = len(blocks).to_bytes(3, "little")   # allocated
        pkg[e + 0x2F:e + 0x32] = blocks[0].to_bytes(3, "little")     # start
        struct.pack_into(">H", pkg, e + 0x32, 0xFFFF)       # parent = root
        struct.pack_into(">I", pkg, e + 0x34, len(content))
    # data blocks + hash entries
    for name, content, contiguous, blocks in placements:
        chain = blocks if contiguous else blocks  # order == chain order
        for pos, b in enumerate(chain):
            off = logical_to_offset(b)
            pkg[off:off + BLOCK] = content[pos * BLOCK:(pos + 1) * BLOCK].ljust(BLOCK, b"\x00")
            nxt = chain[pos + 1] if pos + 1 < len(chain) else 0xFFFFFF
            info_raw = 0x80000000 | nxt                     # kInUse + next block
            he = hash_off + b * 0x18
            pkg[he:he + 0x14] = hashlib.sha1(pkg[off:off + BLOCK]).digest()
            struct.pack_into(">I", pkg, he + 0x14, info_raw)
    # hash entry for the file table block itself
    he = hash_off + 0
    pkg[he:he + 0x14] = hashlib.sha1(pkg[table_off:table_off + BLOCK]).digest()
    struct.pack_into(">I", pkg, he + 0x14, 0x80FFFFFF)
    return bytes(pkg)


def build_xex2_like(title_id=0x4D5307F9, version=0x00000201,
                    base_version=0x00000001) -> bytes:
    """A minimal but valid XEX2 header, used as TU payload in tests."""
    header = bytearray(0x100)
    header[0x00:0x04] = b"XEX2"
    struct.pack_into(">I", header, 0x08, 0x100)
    struct.pack_into(">I", header, 0x14, 1)
    struct.pack_into(">II", header, 0x18, 0x00040006, 0x40)
    struct.pack_into(">I", header, 0x40, 0x18)
    struct.pack_into(">I", header, 0x44, version)
    struct.pack_into(">I", header, 0x48, base_version)
    struct.pack_into(">I", header, 0x4C, title_id)
    return bytes(header)


def main() -> int:
    failures = []

    def check(cond, label, detail=""):
        print(("PASS " if cond else "FAIL ") + label + (f" — {detail}" if detail else ""))
        if not cond:
            failures.append(label)

    content_a = b"\xA1\xB2\xC3" * 500                # 1500 bytes, 1 block
    content_xex = bytes(range(256)) * 300            # 76800 bytes, 19 blocks
    content_d = b"delta-patch-payload-" * 900        # 16200 bytes, 4 blocks
    pkg_bytes = build_stfs([
        ("default.xex", content_xex, True),
        ("small.bin", content_a, True),
        ("2000001.xexp", content_d, False),
    ])
    pkg = stfs.StfsPackage(pkg_bytes)

    # 1. header + metadata fields
    check(pkg.magic == b"PIRS", "magic PIRS")
    check(pkg.header_size == 0x1000, "header size", hex(pkg.header_size))
    check(pkg.data_start == 0x1000, "data start", hex(pkg.data_start))
    check(pkg.execution_info.title_id == 0x4D5307F9, "metadata title id")
    check(pkg.execution_info.version_text == "0.0.2.1", "metadata version",
          pkg.execution_info.version_text)
    check(pkg.execution_info.base_version_text == "0.0.0.1", "metadata base version")
    check(pkg.read_only_format, "read-only format flag")
    check(pkg.file_table_block == 0, "file table at logical block 0")

    # 2. file table
    names = [f.name for f in pkg.files()]
    check(names == ["default.xex", "small.bin", "2000001.xexp"],
          "file table listing", str(names))
    check(pkg.find("DEFAULT.XEX") is not None, "case-insensitive lookup")
    check(pkg.find("default.xex").length == len(content_xex), "entry length")
    check(len(pkg.xexp_entries()) == 1, "xexp detection")

    # 3. extraction, contiguous and chained
    got = pkg.read_file(pkg.find("default.xex"))
    check(got == content_xex, "contiguous extraction matches")
    got = pkg.read_file(pkg.find("2000001.xexp"))
    check(got == content_d, "chained extraction matches")
    got = pkg.read_file(pkg.find("small.bin"))
    check(got == content_a, "single-block extraction matches")

    # 4. block hash verification
    ok, counted, bad = pkg.verify_blocks()
    check(ok and bad == [], "all block SHA-1s verify", f"{counted} blocks")

    # 5. tampering is caught by the package's own hash tables
    tampered = bytearray(pkg_bytes)
    tampered[pkg.data_start + (2 + 1) * BLOCK + 10] ^= 0xFF  # logical block 2
    bad_pkg = stfs.StfsPackage(bytes(tampered))
    ok, counted, bad = bad_pkg.verify_blocks()
    check(not ok and bad == [2], "tampered block detected", str(bad))

    # 6. garbage input raises
    try:
        stfs.StfsPackage(b"NOPE" + b"\x00" * 0x400)
        check(False, "non-XContent input raises")
    except stfs.StfsError:
        check(True, "non-XContent input raises")

    print("\nALL TESTS PASSED" if not failures else f"\n{len(failures)} FAILURES")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
