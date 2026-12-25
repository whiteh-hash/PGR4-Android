"""STFS (Secure Transacted File System) package reader for the Gate B pipeline.

Reads the XContent packages that carry Xbox 360 title updates (PIRS/CON/LIVE):
volume descriptor, file table and file extraction, with block-level SHA-1
verification against the package's own hash tables.

Layout source of truth: the ReXGlue SDK's filesystem package reader
(include/rex/filesystem/stfs.h + src/filesystem/stfs.cpp), which is derived
from Xenia's stfs_xbox implementation (BSD-3, Ben Vanik / Tom Clay). Every
offset used here was cross-checked against real Microsoft-signed packages.
Pure stdlib, no game data — it only reads what the user hands it.
"""
from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass
from pathlib import Path

STFS_BLOCK_SIZE = 0x1000
BLOCKS_PER_HASH_LEVEL0 = 170
BLOCKS_PER_HASH_LEVEL1 = 28900
STFS_MAGIC = (b"PIRS", b"CON ", b"LIVE")

XCONTENT_METADATA_OFFSET = 0x344
# metadata: content_type(4) metadata_version(4) content_size(8)
#           execution_info(0x18) console_id(5) profile_id(8) -> 0x35 bytes
VOLUME_DESCRIPTOR_OFFSET = XCONTENT_METADATA_OFFSET + 0x35  # 0x379
HEADER_SIZE_OFFSET = 0x340


class StfsError(ValueError):
    """Raised for packages that are not a readable STFS volume."""


@dataclass
class StfsEntry:
    name: str
    is_directory: bool
    contiguous: bool
    start_block: int
    allocated_blocks: int
    valid_blocks: int
    length: int
    directory_index: int


@dataclass
class StfsExecutionInfo:
    media_id: int
    version: int
    base_version: int
    title_id: int
    disc_number: int
    disc_count: int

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
    major = (value >> 28) & 0xF
    minor = (value >> 24) & 0xF
    build = (value >> 8) & 0xFFFF
    qfe = value & 0xFF
    return f"{major}.{minor}.{build}.{qfe}"


class StfsPackage:
    """Read-only view over an STFS/XContent package."""

    def __init__(self, data: bytes) -> None:
        self.data = data
        if len(data) < 0x400:
            raise StfsError("file shorter than an XContent header")
        self.magic = data[0x00:0x04]
        if self.magic not in STFS_MAGIC:
            raise StfsError(f"not an XContent package (magic {self.magic!r})")
        self.header_size = struct.unpack_from(">I", data, HEADER_SIZE_OFFSET)[0]
        self._data_start = ((self.header_size + STFS_BLOCK_SIZE - 1)
                            // STFS_BLOCK_SIZE) * STFS_BLOCK_SIZE
        if self._data_start == 0:
            self._data_start = STFS_BLOCK_SIZE

        meta = XCONTENT_METADATA_OFFSET
        self.content_type = struct.unpack_from(">I", data, meta)[0]
        self.metadata_version = struct.unpack_from(">I", data, meta + 0x04)[0]
        self.content_size = struct.unpack_from(">Q", data, meta + 0x08)[0]

        exec_off = meta + 0x10
        self.execution_info = StfsExecutionInfo(
            media_id=struct.unpack_from(">I", data, exec_off)[0],
            version=struct.unpack_from(">I", data, exec_off + 0x04)[0],
            base_version=struct.unpack_from(">I", data, exec_off + 0x08)[0],
            title_id=struct.unpack_from(">I", data, exec_off + 0x0C)[0],
            disc_number=data[exec_off + 0x12],
            disc_count=data[exec_off + 0x13],
        )

        d = VOLUME_DESCRIPTOR_OFFSET
        self.descriptor_length = data[d]
        self.descriptor_version = data[d + 1]
        self.descriptor_flags = data[d + 2]
        self.read_only_format = bool(self.descriptor_flags & 0x01)
        self.root_active_index = bool(self.descriptor_flags & 0x02)
        self.file_table_block_count = struct.unpack_from("<H", data, d + 3)[0]
        self.file_table_block = _load_uint24_le(data, d + 5)
        self.top_hash_table_hash = data[d + 8:d + 8 + 0x14]
        self.total_block_count = struct.unpack_from(">I", data, d + 28)[0]
        self.free_block_count = struct.unpack_from(">I", data, d + 32)[0]
        if self.descriptor_length != 0x24:
            raise StfsError(
                f"STFS volume descriptor length {self.descriptor_length:#x} != 0x24")
        if self.volume_type != 0:
            raise StfsError("package is not an STFS volume (SVOD or unknown)")
        self._blocks_per_hash_table = 1 if self.read_only_format else 2
        self._entries: list[StfsEntry] | None = None

    @classmethod
    def from_file(cls, path: Path) -> "StfsPackage":
        return cls(Path(path).read_bytes())

    # ------------------------------------------------------------ geometry

    @property
    def data_start(self) -> int:
        return self._data_start

    @property
    def volume_type(self) -> int:
        # metadata: volume_type sits after the descriptor + data file fields
        return struct.unpack_from(">I", self.data, VOLUME_DESCRIPTOR_OFFSET + 0x30)[0]

    def _block_step(self) -> tuple[int, int]:
        bph = self._blocks_per_hash_table
        return (BLOCKS_PER_HASH_LEVEL0 + bph,
                BLOCKS_PER_HASH_LEVEL1 + (BLOCKS_PER_HASH_LEVEL0 + 1) * bph)

    def block_to_offset(self, block_index: int) -> int:
        """Physical file offset of a logical block (hash-table interleaved)."""
        bph = self._blocks_per_hash_table
        base, block = BLOCKS_PER_HASH_LEVEL0, block_index
        for _level in range(3):
            block += ((block_index + base) // base) * bph
            if block_index < base:
                break
            base *= BLOCKS_PER_HASH_LEVEL0
        return self._data_start + (block * STFS_BLOCK_SIZE)

    def hash_block_number(self, block_index: int, level: int = 0) -> int:
        bph = self._blocks_per_hash_table
        step0, step1 = self._block_step()
        if level == 0:
            if block_index < BLOCKS_PER_HASH_LEVEL0:
                return 0
            block = (block_index // BLOCKS_PER_HASH_LEVEL0) * step0
            block += ((block_index // BLOCKS_PER_HASH_LEVEL1) + 1) * bph
            if block_index < BLOCKS_PER_HASH_LEVEL1:
                return block
            return block + bph
        if level == 1:
            if block_index < BLOCKS_PER_HASH_LEVEL1:
                return step0
            return ((block_index // BLOCKS_PER_HASH_LEVEL1) * step1) + bph
        return step1

    def _hash_entry_offset(self, block_index: int) -> int:
        # Writable packages back every hash table with two blocks; which of
        # the two is active is decided by the parent table's active-index bit.
        # Title updates are read-only (single backing block), which is the
        # pipeline's case; writable packages fall back to the root index.
        if self.read_only_format:
            secondary = 0
        else:
            secondary = STFS_BLOCK_SIZE if self.root_active_index else 0
        base = (self._data_start
                + self.hash_block_number(block_index, 0) * STFS_BLOCK_SIZE
                + secondary)
        return base + (block_index % BLOCKS_PER_HASH_LEVEL0) * 0x18

    def hash_entry(self, block_index: int) -> tuple[bytes, int]:
        """(sha1, info_raw) of the L0 hash entry covering block_index."""
        off = self._hash_entry_offset(block_index)
        raw = self.data[off:off + 0x18]
        if len(raw) < 0x18:
            raise StfsError(f"hash entry for block {block_index} outside the package")
        return raw[:0x14], struct.unpack_from(">I", raw, 0x14)[0]

    def next_block_of(self, block_index: int) -> int:
        return self.hash_entry(block_index)[1] & 0xFFFFFF

    # ------------------------------------------------------------ integrity

    def verify_blocks(self, max_blocks: int | None = None) -> tuple[bool, int, list[int]]:
        """SHA-1 the data blocks against the package's own hash tables.

        Returns (all_ok, checked, bad_block_indices).
        """
        count = self.total_block_count if max_blocks is None else min(
            max_blocks, self.total_block_count)
        bad: list[int] = []
        for bi in range(count):
            off = self.block_to_offset(bi)
            chunk = self.data[off:off + STFS_BLOCK_SIZE]
            if len(chunk) < STFS_BLOCK_SIZE:
                bad.append(bi)
                continue
            expected, _info = self.hash_entry(bi)
            if hashlib.sha1(chunk).digest() != expected:
                bad.append(bi)
        return (not bad, count, bad)

    # ------------------------------------------------------------ file table

    def entries(self) -> list[StfsEntry]:
        if self._entries is None:
            self._entries = self._read_file_table()
        return self._entries

    def files(self) -> list[StfsEntry]:
        return [e for e in self.entries() if not e.is_directory and e.length > 0]

    def _read_file_table(self) -> list[StfsEntry]:
        out: list[StfsEntry] = []
        # block 0 is a valid table block (real packages point at it), so the
        # loop guard is the visited count plus the 0xFFFFFF chain terminator
        block = self.file_table_block
        visits = max(self.file_table_block_count, 1)
        for _ in range(visits):
            off = self.block_to_offset(block)
            table = self.data[off:off + STFS_BLOCK_SIZE]
            if len(table) < STFS_BLOCK_SIZE:
                raise StfsError(f"file table block {block} outside the package")
            for i in range(STFS_BLOCK_SIZE // 0x40):
                raw = table[i * 0x40:(i + 1) * 0x40]
                flags = raw[0x28]
                name_len = flags & 0x3F
                if name_len == 0 and all(c == 0 for c in raw[:0x29]):
                    continue  # unused slot
                out.append(StfsEntry(
                    name=raw[:40].split(b"\x00")[0].decode("latin1"),
                    is_directory=bool(flags & 0x80),
                    contiguous=bool(flags & 0x40),
                    start_block=_load_uint24_le(raw, 0x2F),
                    allocated_blocks=_load_uint24_le(raw, 0x2C),
                    valid_blocks=_load_uint24_le(raw, 0x29),
                    length=struct.unpack_from(">I", raw, 0x34)[0],
                    directory_index=struct.unpack_from(">H", raw, 0x32)[0],
                ))
            nxt = self.next_block_of(block)
            if nxt == 0xFFFFFF:
                break
            block = nxt
        return out

    # ------------------------------------------------------------ extraction

    def read_file(self, entry: StfsEntry) -> bytes:
        """File bytes, contiguous or chain-walked through the hash tables."""
        if entry.start_block == 0 and entry.allocated_blocks == 0:
            return b""
        blocks: list[int] = []
        if entry.contiguous:
            blocks = list(range(entry.start_block,
                                entry.start_block + entry.allocated_blocks))
        else:
            cur = entry.start_block
            for _ in range(entry.allocated_blocks):
                blocks.append(cur)
                nxt = self.next_block_of(cur)
                if nxt == 0xFFFFFF:
                    break
                cur = nxt
        buf = bytearray()
        for bi in blocks:
            off = self.block_to_offset(bi)
            buf += self.data[off:off + STFS_BLOCK_SIZE]
        return bytes(buf[:entry.length])

    def find(self, name: str) -> StfsEntry | None:
        target = name.lower()
        for e in self.files():
            if e.name.lower() == target:
                return e
        return None

    def xexp_entries(self) -> list[StfsEntry]:
        return [e for e in self.files() if e.name.lower().endswith(".xexp")]


def _load_uint24_le(data: bytes, off: int) -> int:
    return data[off] | (data[off + 1] << 8) | (data[off + 2] << 16)
