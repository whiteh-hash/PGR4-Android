import dev.whiteh.pgr4.XexValidator;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;

/**
 * Regression tests for the on-device XEX2 validator (pure Java, no Android
 * deps). CI runs them with javac + java; the fixtures are synthetic headers
 * built to mirror the real retail PGR4 disc XEX layout — no game data.
 *
 * Case 1 is the 0.7.2 regression: header_size 0x3000 with the Execution Info
 * block at offset 0x1764. The old fixed 0x800-byte read window could not
 * reach it and every retail dump failed with "bloque Execution Info
 * inesperado".
 */
public final class XexValidatorTest {
    private static int failures = 0;

    public static void main(String[] args) throws Exception {
        retailPgr4Layout();
        sizePrefixedOtherHeaders();
        legacySmallHeader();
        patchedVersusBase();
        rejectsNonXex();
        rejectsMissingExecutionInfo();
        rejectsTruncatedExecutionInfo();
        truncatedStreamStillParses();

        if (failures > 0) {
            System.out.println("XEX-VALIDATOR-TESTS: FAIL (" + failures + " assertion(s))");
            System.exit(1);
        }
        System.out.println("XEX-VALIDATOR-TESTS: PASS");
    }

    /** The real retail PGR4 disc XEX shape: 16 optional headers, big header. */
    private static void retailPgr4Layout() throws Exception {
        int headerSize = 0x3000;
        byte[] xex = new byte[headerSize + 64];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, headerSize);   // header_size
        put32(xex, 0x10, 0x98);         // security info right after the table
        put32(xex, 0x14, 16);           // 16 optional headers
        // entries 0/1/4 mirror the disc's size-prefixed (low byte 0xFF)
        // page-hash/resource headers: the walk must skip them gracefully
        put32(xex, 0x18 + 8 * 0, 0x000002FF);
        put32(xex, 0x18 + 8 * 0 + 4, 0x1644);
        put32(xex, 0x18 + 8 * 1, 0x000003FF);
        put32(xex, 0x18 + 8 * 1 + 4, 0x1668);
        put32(xex, 0x18 + 8 * 4, 0x000103FF);
        put32(xex, 0x18 + 8 * 4 + 4, 0x1690);
        // entry 11 mirrors the disc: key 0x00040006, low byte 6 (24-byte block)
        // placed after ~5.5 KB of page-hash data, at offset 0x1764
        put32(xex, 0x18 + 8 * 11, 0x00040006);
        put32(xex, 0x18 + 8 * 11 + 4, 0x1764);
        put32(xex, 0x1764, 0x18);       // execution info header_size
        put32(xex, 0x1764 + 0x04, 0x00000001); // version 0.0.0.1
        put32(xex, 0x1764 + 0x08, 0x00000001); // base version 0.0.0.1
        put32(xex, 0x1764 + 0x0C, 0x4D5307F9); // PGR4 title id

        File f = tempFile(xex);
        XexValidator.Info info = XexValidator.parse(f);
        check(info.ok, "retail layout parses: " + info.error);
        check("4D5307F9".equals(info.titleId), "title id", info.titleId);
        check("0.0.0.1".equals(info.version), "version", info.version);
        check("0.0.0.1".equals(info.baseVersion), "base version", info.baseVersion);
        check(!info.patched, "disc XEX is not flagged patched");
    }

    /** Other size-prefixed (low byte 0xFF) headers must not disturb the walk. */
    private static void sizePrefixedOtherHeaders() throws Exception {
        byte[] xex = new byte[0x400];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, xex.length);
        put32(xex, 0x14, 2);
        put32(xex, 0x18, 0x000402FF);   // resource header, size-prefixed
        put32(xex, 0x1C, 0x130);
        put32(xex, 0x130, 0x20);        // its block length dword (harmless filler)
        put32(xex, 0x20, 0x00040006);   // execution info, fixed 24-byte block
        put32(xex, 0x24, 0x170);
        put32(xex, 0x170, 0x18);
        put32(xex, 0x170 + 0x04, 0x20449701); // 2.0.17559.1
        put32(xex, 0x170 + 0x08, 0x00000201); // 0.0.2.1
        put32(xex, 0x170 + 0x0C, 0x4D5307F9);

        XexValidator.Info info = XexValidator.parse(tempFile(xex));
        check(info.ok, "size-prefixed neighbours skipped: " + info.error);
        check("2.0.17559.1".equals(info.version), "version", info.version);
        check("4D5307F9".equals(info.titleId), "title id", info.titleId);
        check(info.patched, "version > base version flags patched");
    }

    /** Classic small header: execution info right after a 4-entry table. */
    private static void legacySmallHeader() throws Exception {
        byte[] xex = new byte[0x400];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, xex.length);
        put32(xex, 0x14, 4);
        put32(xex, 0x18 + 8 * 3, 0x00040006);
        put32(xex, 0x18 + 8 * 3 + 4, 0x138);
        put32(xex, 0x138, 0x18);
        put32(xex, 0x138 + 0x04, 0x00000001);
        put32(xex, 0x138 + 0x08, 0x00000001);
        put32(xex, 0x138 + 0x0C, 0x4D5307F9);

        XexValidator.Info info = XexValidator.parse(tempFile(xex));
        check(info.ok, "legacy layout still parses: " + info.error);
        check("4D5307F9".equals(info.titleId), "title id", info.titleId);
    }

    /** TU2-patched shape: version 0.0.2.1 over base 0.0.0.1. */
    private static void patchedVersusBase() throws Exception {
        byte[] xex = new byte[0x400];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, xex.length);
        put32(xex, 0x14, 1);
        put32(xex, 0x18, 0x00040006);
        put32(xex, 0x1C, 0x118);
        put32(xex, 0x118, 0x18);
        put32(xex, 0x118 + 0x04, 0x00000201);
        put32(xex, 0x118 + 0x08, 0x00000001);
        put32(xex, 0x118 + 0x0C, 0x4D5307F9);

        XexValidator.Info info = XexValidator.parse(tempFile(xex));
        check(info.ok, "patched shape parses: " + info.error);
        check("0.0.2.1".equals(info.version), "version", info.version);
        check(info.patched, "patched over the disc base");
    }

    private static void rejectsNonXex() throws Exception {
        byte[] junk = new byte[0x100];
        junk[0] = 'P'; junk[1] = 'I'; junk[2] = 'R'; junk[3] = 'S';
        XexValidator.Info info = XexValidator.parse(tempFile(junk));
        check(!info.ok, "PIRS package is not an XEX2");
        check(info.error != null && info.error.contains("no es una imagen XEX2"),
                "error mentions the magic", info.error);
    }

    private static void rejectsMissingExecutionInfo() throws Exception {
        byte[] xex = new byte[0x400];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, xex.length);
        put32(xex, 0x14, 0);
        XexValidator.Info info = XexValidator.parse(tempFile(xex));
        check(!info.ok, "header without Execution Info is rejected");
    }

    /** Execution Info block truncated (the old 0x800-byte window bug). */
    private static void rejectsTruncatedExecutionInfo() throws Exception {
        byte[] xex = new byte[0x150];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, 0x3000);       // claims a header larger than the file
        put32(xex, 0x14, 1);
        put32(xex, 0x18, 0x00040006);
        put32(xex, 0x1C, 0x148);        // block would need bytes up to 0x160
        XexValidator.Info info = XexValidator.parse(tempFile(xex));
        check(!info.ok, "truncated Execution Info block is rejected");
        check(info.error.contains("bloque Execution Info"), "error text", info.error);
    }

    /** The stream may end before header_size; the parse must still work. */
    private static void truncatedStreamStillParses() throws Exception {
        byte[] xex = new byte[0x400];
        put(xex, 0, new byte[]{'X', 'E', 'X', '2'});
        put32(xex, 0x08, 0x3000);       // claims a huge header
        put32(xex, 0x14, 1);
        put32(xex, 0x18, 0x00040006);
        put32(xex, 0x1C, 0x138);
        put32(xex, 0x138, 0x18);
        put32(xex, 0x138 + 0x04, 0x00000001);
        put32(xex, 0x138 + 0x08, 0x00000001);
        put32(xex, 0x138 + 0x0C, 0x4D5307F9);
        byte[] truncated = new byte[0x150];
        System.arraycopy(xex, 0, truncated, 0, truncated.length);

        XexValidator.Info info = XexValidator.parse(tempFile(truncated));
        check(info.ok, "truncated file still yields Execution Info: " + info.error);
    }

    // ------------------------------------------------------------ helpers

    private static File tempFile(byte[] content) throws IOException {
        File f = Files.createTempFile("pgr4-xex-test", ".bin").toFile();
        f.deleteOnExit();
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write(content);
        }
        return f;
    }

    private static void put(byte[] dst, int off, byte[] src) {
        System.arraycopy(src, 0, dst, off, src.length);
    }

    private static void put32(byte[] dst, int off, int value) {
        dst[off] = (byte) (value >>> 24);
        dst[off + 1] = (byte) (value >>> 16);
        dst[off + 2] = (byte) (value >>> 8);
        dst[off + 3] = (byte) value;
    }

    private static void check(boolean ok, String what) {
        check(ok, what, null);
    }

    private static void check(boolean ok, String what, String detail) {
        if (ok) {
            System.out.println("PASS " + what);
        } else {
            failures++;
            System.out.println("FAIL " + what + (detail != null ? " — " + detail : ""));
        }
    }
}
