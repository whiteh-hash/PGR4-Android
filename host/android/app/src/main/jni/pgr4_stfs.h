/*
 * PGR4 Android shell — STFS (XContent) reader + SHA-1 used by the on-device
 * Title Update staging (0.9.2-gateb-tu). Included verbatim by pgr4_shell.cpp
 * and by scripts/test_stfs_native.cpp, so the fixtures of tools/test_stfs.py
 * validate exactly the code that ships in libpgr4_shell.so.
 *
 * Offsets mirror tools/stfs.py (Xenia-derived layout, cross-checked against
 * real Microsoft-signed packages). Header-only, libc only.
 */
#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace pgr4_tu {

/* ---- SHA-1 (public-domain style, one implementation, no OpenSSL) ---- */
struct Sha1 {
    unsigned state[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu,
                         0x10325476u, 0xC3D2E1F0u};
    unsigned long long bits = 0;
    unsigned char buf[64];
    unsigned buflen = 0;

    void Block(const unsigned char* p)
    {
        unsigned w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (unsigned(p[4 * i]) << 24) | (unsigned(p[4 * i + 1]) << 16) |
                   (unsigned(p[4 * i + 2]) << 8) | unsigned(p[4 * i + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            const unsigned x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = (x << 1) | (x >> 31);
        }
        unsigned a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
        for (int i = 0; i < 80; ++i) {
            unsigned f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const unsigned tmp = ((a << 5) | (a >> 27)) + f + e + k + w[i];
            e = d;
            d = c;
            c = (b << 30) | (b >> 2);
            b = a;
            a = tmp;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
    }

    void Update(const unsigned char* p, unsigned n)
    {
        bits += (unsigned long long)n * 8u;
        while (n) {
            const unsigned room = 64u - buflen;
            const unsigned take = n < room ? n : room;
            std::memcpy(buf + buflen, p, take);
            buflen += take;
            p += take;
            n -= take;
            if (buflen == 64) {
                Block(buf);
                buflen = 0;
            }
        }
    }

    void Final(unsigned char out[20])
    {
        const unsigned long long saved = bits;
        const unsigned char one = 0x80;
        const unsigned char zero = 0;
        Update(&one, 1);
        while (buflen != 56) {
            Update(&zero, 1);
        }
        unsigned char len[8];
        for (int i = 0; i < 8; ++i) {
            len[i] = (unsigned char)(saved >> (56 - 8 * i));
        }
        Update(len, 8);
        for (int i = 0; i < 5; ++i) {
            out[4 * i] = (unsigned char)(state[i] >> 24);
            out[4 * i + 1] = (unsigned char)(state[i] >> 16);
            out[4 * i + 2] = (unsigned char)(state[i] >> 8);
            out[4 * i + 3] = (unsigned char)state[i];
        }
    }
};

/* ---- STFS volume reader over a FILE* (read-only packages: title updates) -- */

constexpr unsigned kStfsBlockSize = 0x1000;
constexpr unsigned kBlocksPerHashLevel0 = 170;
constexpr unsigned kBlocksPerHashLevel1 = 28900;

struct StfsEntry {
    std::string name;
    bool is_directory = false;
    bool contiguous = false;
    unsigned start_block = 0;
    unsigned allocated_blocks = 0;
    unsigned long long length = 0;
};

struct StfsPackage {
    FILE* f = nullptr;
    unsigned long long data_start = 0;
    bool read_only = true;
    bool root_active_index = false;
    unsigned file_table_block_count = 0;
    unsigned file_table_block = 0;
    unsigned total_block_count = 0;
    unsigned title_id = 0;
    unsigned version = 0;
    unsigned base_version = 0;
    unsigned entry_count = 0;

    bool ReadAt(unsigned long long off, void* dst, unsigned len) const
    {
        return f && std::fseek(f, static_cast<long>(off), SEEK_SET) == 0 &&
               std::fread(dst, 1, len, f) == len;
    }

    unsigned BlocksPerHashTable() const { return read_only ? 1u : 2u; }

    /* Physical file offset of a logical block (hash-table interleaved). */
    unsigned long long BlockToOffset(unsigned block_index) const
    {
        const unsigned bph = BlocksPerHashTable();
        unsigned base = kBlocksPerHashLevel0;
        unsigned block = block_index;
        for (int level = 0; level < 3; ++level) {
            block += ((block_index + base) / base) * bph;
            if (block_index < base) {
                break;
            }
            base *= kBlocksPerHashLevel0;
        }
        return data_start + (unsigned long long)block * kStfsBlockSize;
    }

    unsigned HashBlockNumber(unsigned block_index) const
    {
        const unsigned bph = BlocksPerHashTable();
        const unsigned step0 = kBlocksPerHashLevel0 + bph;
        if (block_index < kBlocksPerHashLevel0) {
            return 0;
        }
        unsigned block = (block_index / kBlocksPerHashLevel0) * step0;
        block += ((block_index / kBlocksPerHashLevel1) + 1) * bph;
        if (block_index < kBlocksPerHashLevel1) {
            return block;
        }
        return block + bph;
    }

    /* (sha1, info_raw) of the L0 hash entry covering block_index. */
    bool HashEntry(unsigned block_index, unsigned char sha1_out[20],
                   unsigned* info_out) const
    {
        const unsigned secondary = read_only ? 0u
            : (root_active_index ? kStfsBlockSize : 0u);
        const unsigned long long base = data_start
            + (unsigned long long)HashBlockNumber(block_index) * kStfsBlockSize
            + secondary
            + (unsigned long long)(block_index % kBlocksPerHashLevel0) * 0x18;
        unsigned char raw[0x18];
        if (!ReadAt(base, raw, sizeof(raw))) {
            return false;
        }
        std::memcpy(sha1_out, raw, 0x14);
        *info_out = (unsigned(raw[0x14]) << 24) | (unsigned(raw[0x15]) << 16) |
                    (unsigned(raw[0x16]) << 8) | unsigned(raw[0x17]);
        return true;
    }

    unsigned NextBlockOf(unsigned block_index) const
    {
        unsigned char sha[20];
        unsigned info = 0;
        if (!HashEntry(block_index, sha, &info)) {
            return 0xFFFFFFu;
        }
        return info & 0xFFFFFFu;
    }

    /* SHA-1 a data block against the package's own hash table. */
    bool VerifyBlock(unsigned block_index, unsigned char* block_buf) const
    {
        if (!ReadAt(BlockToOffset(block_index), block_buf, kStfsBlockSize)) {
            return false;
        }
        unsigned char sha[20];
        unsigned info = 0;
        if (!HashEntry(block_index, sha, &info)) {
            return false;
        }
        pgr4_tu::Sha1 ctx;
        ctx.Update(block_buf, kStfsBlockSize);
        unsigned char got[20];
        ctx.Final(got);
        return std::memcmp(got, sha, 20) == 0;
    }

    bool WalkFileTable(std::vector<StfsEntry>* out) const
    {
        unsigned block = file_table_block;
        const unsigned visits = file_table_block_count > 0 ? file_table_block_count : 1u;
        for (unsigned v = 0; v < visits; ++v) {
            unsigned char table[kStfsBlockSize];
            if (!ReadAt(BlockToOffset(block), table, kStfsBlockSize)) {
                return false;
            }
            for (unsigned i = 0; i < kStfsBlockSize / 0x40; ++i) {
                const unsigned char* raw = table + i * 0x40;
                const unsigned flags = raw[0x28];
                const unsigned name_len = flags & 0x3Fu;
                bool all_zero = true;
                for (unsigned j = 0; j < 0x29; ++j) {
                    if (raw[j] != 0) {
                        all_zero = false;
                        break;
                    }
                }
                if (name_len == 0 && all_zero) {
                    continue; /* unused slot */
                }
                StfsEntry entry;
                const unsigned name_cap = name_len < 40u ? name_len : 40u;
                entry.name.assign(reinterpret_cast<const char*>(raw), name_cap);
                entry.is_directory = (flags & 0x80u) != 0;
                entry.contiguous = (flags & 0x40u) != 0;
                entry.allocated_blocks = unsigned(raw[0x2C]) | (unsigned(raw[0x2D]) << 8) |
                                         (unsigned(raw[0x2E]) << 16);
                entry.start_block = unsigned(raw[0x2F]) | (unsigned(raw[0x30]) << 8) |
                                    (unsigned(raw[0x31]) << 16);
                entry.length = (unsigned long long)raw[0x34] << 24 |
                               (unsigned long long)raw[0x35] << 16 |
                               (unsigned long long)raw[0x36] << 8 | raw[0x37];
                out->push_back(std::move(entry));
            }
            const unsigned nxt = NextBlockOf(block);
            if (nxt == 0xFFFFFFu) {
                break;
            }
            block = nxt;
        }
        return true;
    }

    /* File bytes, contiguous or chain-walked, every block SHA-1 verified;
       written to out_path (tmp + rename so a failed run leaves no truncated
       XEX behind). */
    bool ExtractFile(const StfsEntry& entry, const std::string& out_path,
                     unsigned* verified_blocks, std::string* error)
    {
        if (entry.length == 0 || entry.length > (64ull << 20)) {
            *error = "tamaño de entrada fuera de rango";
            return false;
        }
        std::vector<unsigned> blocks;
        if (entry.contiguous) {
            for (unsigned b = 0; b < entry.allocated_blocks; ++b) {
                blocks.push_back(entry.start_block + b);
            }
        } else {
            unsigned cur = entry.start_block;
            for (unsigned b = 0; b < entry.allocated_blocks; ++b) {
                blocks.push_back(cur);
                const unsigned nxt = NextBlockOf(cur);
                if (nxt == 0xFFFFFFu) {
                    break;
                }
                cur = nxt;
            }
        }
        const std::string tmp_path = out_path + ".tmp";
        FILE* out = std::fopen(tmp_path.c_str(), "wb");
        if (!out) {
            *error = "no se creó " + tmp_path;
            return false;
        }
        unsigned char block_buf[kStfsBlockSize];
        unsigned long long remaining = entry.length;
        bool ok = true;
        for (unsigned bi : blocks) {
            if (!VerifyBlock(bi, block_buf)) {
                char errbuf[192];
                std::snprintf(errbuf, sizeof(errbuf),
                              "bloque %u con SHA-1 inválido (paquete corrupto o copia truncada)", bi);
                *error = errbuf;
                ok = false;
                break;
            }
            const unsigned long long take = remaining < kStfsBlockSize ? remaining : kStfsBlockSize;
            if (std::fwrite(block_buf, 1, take, out) != take) {
                *error = "escritura fallida en " + tmp_path;
                ok = false;
                break;
            }
            remaining -= take;
            ++(*verified_blocks);
        }
        std::fclose(out);
        if (ok && remaining != 0) {
            *error = "cadena de bloques más corta que la longitud declarada";
            ok = false;
        }
        if (!ok) {
            ::remove(tmp_path.c_str());
            return false;
        }
        ::remove(out_path.c_str());
        if (std::rename(tmp_path.c_str(), out_path.c_str()) != 0) {
            *error = "rename fallido";
            return false;
        }
        return true;
    }
};

/* Opens and validates the XContent header. Mirrors tools/stfs.py offsets:
 * header size 0x340, metadata 0x344, exec info 0x354, volume descriptor
 * 0x379 (length 0x24, STFS volume type 0). */
bool OpenPackage(const std::string& path, StfsPackage* pkg, std::string* error)
{
    pkg->f = std::fopen(path.c_str(), "rb");
    if (!pkg->f) {
        *error = "no se abrió " + path;
        return false;
    }
    unsigned char hdr[0x400];
    if (!pkg->ReadAt(0, hdr, sizeof(hdr))) {
        *error = "cabecera XContent ilegible";
        return false;
    }
    if (!(std::memcmp(hdr, "PIRS", 4) == 0 || std::memcmp(hdr, "CON ", 4) == 0 ||
          std::memcmp(hdr, "LIVE", 4) == 0)) {
        *error = "no es un paquete XContent (PIRS/CON/LIVE)";
        return false;
    }
    const unsigned header_size = (unsigned(hdr[0x340]) << 24) | (unsigned(hdr[0x341]) << 16) |
                                 (unsigned(hdr[0x342]) << 8) | unsigned(hdr[0x343]);
    pkg->data_start = ((header_size + kStfsBlockSize - 1) / kStfsBlockSize) * kStfsBlockSize;
    if (pkg->data_start == 0) {
        pkg->data_start = kStfsBlockSize;
    }
    pkg->version = (unsigned(hdr[0x358]) << 24) | (unsigned(hdr[0x359]) << 16) |
                   (unsigned(hdr[0x35A]) << 8) | unsigned(hdr[0x35B]);
    pkg->base_version = (unsigned(hdr[0x35C]) << 24) | (unsigned(hdr[0x35D]) << 16) |
                        (unsigned(hdr[0x35E]) << 8) | unsigned(hdr[0x35F]);
    pkg->title_id = (unsigned(hdr[0x360]) << 24) | (unsigned(hdr[0x361]) << 16) |
                    (unsigned(hdr[0x362]) << 8) | unsigned(hdr[0x363]);
    const unsigned d = 0x379;
    if (hdr[d] != 0x24) {
        *error = "descriptor de volumen STFS inválido";
        return false;
    }
    pkg->read_only = (hdr[d + 2] & 0x01u) != 0;
    pkg->root_active_index = (hdr[d + 2] & 0x02u) != 0;
    pkg->file_table_block_count = unsigned(hdr[d + 3]) | (unsigned(hdr[d + 4]) << 8);
    pkg->file_table_block = unsigned(hdr[d + 5]) | (unsigned(hdr[d + 6]) << 8) |
                            (unsigned(hdr[d + 7]) << 16);
    pkg->total_block_count = (unsigned(hdr[d + 28]) << 24) | (unsigned(hdr[d + 29]) << 16) |
                             (unsigned(hdr[d + 30]) << 8) | unsigned(hdr[d + 31]);
    const unsigned volume_type = (unsigned(hdr[d + 0x30]) << 24) | (unsigned(hdr[d + 0x31]) << 16) |
                                 (unsigned(hdr[d + 0x32]) << 8) | unsigned(hdr[d + 0x33]);
    if (volume_type != 0) {
        *error = "el paquete no es un volumen STFS (SVOD u otro)";
        return false;
    }
    return true;
}

void ClosePackage(StfsPackage* pkg)
{
    if (pkg->f) {
        std::fclose(pkg->f);
        pkg->f = nullptr;
    }
}

std::string VersionText(unsigned value)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (value >> 28) & 0xFu,
                  (value >> 24) & 0xFu, (value >> 8) & 0xFFFFu, value & 0xFFu);
    return buf;
}

std::string ToLowerCopy(std::string s)
{
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

}  // namespace pgr4_tu
