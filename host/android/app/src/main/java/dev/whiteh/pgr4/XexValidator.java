package dev.whiteh.pgr4;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * On-device XEX2 validator for the imported game copy.
 *
 * Parses the fixed header, the optional header table and the Execution Info
 * block exactly like the ReXGlue SDK does (include/rex/kernel/types/xex.h)
 * and like tools/prepare_game.py on the PC side:
 * title id, title version and base version. A patched XEX (Title Update
 * applied) reports version &gt; base version; the values shown in the launcher
 * come from the user's own files, never from placeholders.
 *
 * Regression note (0.7.2): the retail PGR4 disc XEX carries header_size
 * 0x3000 and its Execution Info block at offset 0x1764 — beyond the fixed
 * 0x800-byte read window this validator used before, which made every retail
 * dump fail with "bloque Execution Info inesperado". The window is now the
 * XEX's own header_size, and size-prefixed (low byte 0xFF) optional headers
 * are accepted like the PC-side parser does.
 */
public final class XexValidator {
    private XexValidator() {}

    /** Parsed fields of an XEX2 image. */
    public static final class Info {
        public final boolean ok;
        public final String error;
        public final String titleId;       // "%08X"
        public final String version;       // "2.0.17559.0"
        public final String baseVersion;   // "1.0.1.0"
        public final boolean patched;      // version > base version

        Info(String error) {
            this.ok = false; this.error = error;
            this.titleId = null; this.version = null; this.baseVersion = null;
            this.patched = false;
        }

        Info(String titleId, String version, String baseVersion, boolean patched) {
            this.ok = true; this.error = null;
            this.titleId = titleId; this.version = version; this.baseVersion = baseVersion;
            this.patched = patched;
        }
    }

    private static final int EXECUTION_INFO_KEY = 0x00040006;
    private static final int FIXED_HEADER = 0x20;
    /** Upper bound for the header read; real XEX2 headers stay well below this. */
    private static final int MAX_HEADER_BYTES = 0x10000;
    /** Execution Info block length in bytes (6 words: header_size/version/base/title/2 more). */
    private static final int EXECUTION_INFO_BYTES = 0x18;

    public static Info parse(File xexFile) {
        try (InputStream in = new FileInputStream(xexFile)) {
            byte[] fixed = new byte[FIXED_HEADER];
            int got = readFully(in, fixed, FIXED_HEADER);
            if (got < FIXED_HEADER) return parse(fixed, got);
            long headerSize = Integer.toUnsignedLong(be32(fixed, 0x08));
            if (headerSize < FIXED_HEADER || headerSize > MAX_HEADER_BYTES) {
                headerSize = MAX_HEADER_BYTES;
            }
            byte[] data = new byte[(int) headerSize];
            // keep the bytes already read, then fill the rest of the window
            System.arraycopy(fixed, 0, data, 0, FIXED_HEADER);
            int total = FIXED_HEADER + readFully(in, data, FIXED_HEADER, data.length - FIXED_HEADER);
            return parse(data, total);
        } catch (IOException e) {
            return new Info("lectura falló: " + e.getMessage());
        }
    }

    /** Reads exactly {@code want} bytes unless the stream ends first. */
    private static int readFully(InputStream in, byte[] buf, int want) throws IOException {
        return readFully(in, buf, 0, want);
    }

    private static int readFully(InputStream in, byte[] buf, int off, int want) throws IOException {
        int total = 0;
        while (total < want) {
            int n = in.read(buf, off + total, want - total);
            if (n < 0) break;
            total += n;
        }
        return total;
    }

    static Info parse(byte[] data, int length) {
        if (length < 0x20) return new Info("fichero demasiado corto para un XEX2");
        if (!(data[0] == 'X' && data[1] == 'E' && data[2] == 'X' && data[3] == '2')) {
            return new Info("no es una imagen XEX2 (magic "
                    + String.format("%02X%02X%02X%02X", data[0], data[1], data[2], data[3]) + ")");
        }
        int optCount = be32(data, 0x14);
        long tableEnd = 0x18 + 8L * optCount;
        if (tableEnd > length) return new Info("tabla de optional headers fuera de rango");
        int titleId = 0, version = 0, baseVersion = 0;
        boolean found = false;
        for (int i = 0; i < optCount; i++) {
            int key = be32(data, 0x18 + 8 * i);
            int word = be32(data, 0x18 + 8 * i + 4);
            int low = key & 0xFF;
            if (low == 0x00 || low == 0x01) continue; // inline
            int blockBytes;
            int offset;
            if (low == 0xFF) {
                // size-prefixed block: the first dword at the offset is the
                // block length in bytes, the data follows it
                offset = word + 4;
                blockBytes = be32(data, word);
            } else {
                offset = word;
                blockBytes = low * 4;
            }
            if (key == EXECUTION_INFO_KEY) {
                if (blockBytes < EXECUTION_INFO_BYTES || offset + EXECUTION_INFO_BYTES > length) {
                    return new Info("bloque Execution Info inesperado");
                }
                version = be32(data, offset + 0x04);
                baseVersion = be32(data, offset + 0x08);
                titleId = be32(data, offset + 0x0C);
                found = true;
            }
        }
        if (!found) return new Info("sin optional header Execution Info (0x00040006)");
        if (titleId == 0) return new Info("title id vacío en Execution Info");
        return new Info(String.format("%08X", titleId),
                versionText(version), versionText(baseVersion), version > baseVersion);
    }

    /** True when the first bytes look like an STFS content package (PIRS/CON/LIVE). */
    public static boolean looksLikeStfsPackage(byte[] head, int length) {
        if (length < 4) return false;
        return (head[0] == 'P' && head[1] == 'I' && head[2] == 'R' && head[3] == 'S')
                || (head[0] == 'C' && head[1] == 'O' && head[2] == 'N' && head[3] == ' ')
                || (head[0] == 'L' && head[1] == 'I' && head[2] == 'V' && head[3] == 'E');
    }

    private static int be32(byte[] b, int off) {
        return ((b[off] & 0xFF) << 24) | ((b[off + 1] & 0xFF) << 16)
                | ((b[off + 2] & 0xFF) << 8) | (b[off + 3] & 0xFF);
    }

    private static String versionText(int v) {
        int major = (v >>> 28) & 0xF;
        int minor = (v >>> 24) & 0xF;
        int build = (v >>> 8) & 0xFFFF;
        int qfe = v & 0xFF;
        return major + "." + minor + "." + build + "." + qfe;
    }
}
