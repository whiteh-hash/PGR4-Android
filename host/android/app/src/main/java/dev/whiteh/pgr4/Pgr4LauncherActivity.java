package dev.whiteh.pgr4;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.database.Cursor;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.InputStream;
import java.io.FileOutputStream;
import java.util.ArrayDeque;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** PGR4 launcher: imports the user's own game files into SDL's private data root. */
public final class Pgr4LauncherActivity extends Activity {
    private static final int PICK_GAME_FOLDER = 4104;
    private static final int PICK_GPU_DRIVER = 4105;
    private static final String PREFS = "pgr4";
    private static final String KEY_GAME_TREE = "game_tree_uri";
    private static final String KEY_INTRO_VIDEO = "intro_video_uri";
    private static final int FLAGS = Intent.FLAG_GRANT_READ_URI_PERMISSION
            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION;
    private TextView folderStatus;
    private Button importButton;
    private Button playButton;
    private Button gpuButton;
    private Button logButton;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setStatusBarColor(0xFF080B10);
        getWindow().setNavigationBarColor(0xFF080B10);
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LOW_PROFILE);
        setContentView(R.layout.activity_launcher);
        folderStatus = findViewById(R.id.folderStatus);
        importButton = findViewById(R.id.btnImport);
        playButton = findViewById(R.id.btnPlay);
        gpuButton = findViewById(R.id.btnGpu);
        logButton = findViewById(R.id.btnLog);
        importButton.setOnClickListener(v -> openFolderPicker());
        playButton.setOnClickListener(v -> startGameIfReady());
        gpuButton.setOnClickListener(v -> showGpuDriverDialog());
        logButton.setOnClickListener(v -> showLogDialog());

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String saved = prefs.getString(KEY_GAME_TREE, null);
        if (saved != null) folderStatus.setText("Carpeta vinculada. IMPORTAR JUEGO copia los archivos al almacenamiento del motor.");
        refreshPlayState();
        showCrashNotice();
    }

    @Override protected void onResume() {
        super.onResume();
        refreshPlayState();
        showCrashNotice();
    }

    /** Visible warning when the LAST Gate B session died on a fatal signal:
     * the run that ends in a crash never gets its "title session ended"
     * verdict line, so a CRASH block after the newest launch header is the
     * signature. VER LOG shows the module + backtrace block. */
    private void showCrashNotice() {
        String tail = tailOf(new File(getFilesDir(), "gate_report.txt"), 256 * 1024);
        int last = tail.lastIndexOf("---- lanzamiento");
        if (last < 0) return;
        if (tail.indexOf("PGR4SMOKE: CRASH signal", last) >= 0) {
            folderStatus.setText("La última sesión Gate B terminó en CRASH (señal fatal).\n"
                    + "Abre VER LOG: el bloque '---- CRASH ----' trae la señal, el módulo y el backtrace.");
        }
    }

    private static String tailOf(File file, int maxBytes) {
        try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(file, "r")) {
            long len = raf.length();
            int n = (int) Math.min(maxBytes, len);
            raf.seek(len - n);
            byte[] buf = new byte[n];
            raf.readFully(buf);
            return new String(buf, StandardCharsets.UTF_8);
        } catch (Exception e) {
            return "";
        }
    }

    /** Newest *.log file under dir (one level), or null. The SDK keeps its
     *  own logger file under {app.root}/logs (app.h log_root; app.root is
     *  SDL_GetPrefPath). That file holds the Init/LaunchTitle failure lines
     *  that never reach stderr or SDL_Log, so VER LOG surfaces its tail. */
    private static File newestLogIn(File dir) {
        File[] files = dir.listFiles(
                (d, name) -> name.toLowerCase(Locale.ROOT).endsWith(".log"));
        if (files == null) return null;
        File newest = null;
        for (File f : files) {
            if (newest == null || f.lastModified() > newest.lastModified()) newest = f;
        }
        return newest;
    }


    private void showGpuDriverDialog() {
        new AlertDialog.Builder(this)
                .setTitle("Controlador gráfico")
                .setMessage("Seleccionado: " + GpuDriverManager.label(this)
                        + "\\nLos controladores personalizados requieren reiniciar PGR4.")
                .setPositiveButton("IMPORTAR ZIP TURNIP", (d, w) -> {
                    Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    pick.addCategory(Intent.CATEGORY_OPENABLE);
                    pick.setType("application/zip");
                    startActivityForResult(pick, PICK_GPU_DRIVER);
                })
                .setNeutralButton("USAR SYSTEM", (d, w) -> {
                    GpuDriverManager.useSystem(this);
                    folderStatus.setText("Controlador gráfico: System. Se aplicará al próximo inicio.");
                })
                .setNegativeButton("CERRAR", null)
                .show();
    }

    private void openFolderPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(FLAGS);
        startActivityForResult(intent, PICK_GAME_FOLDER);
    }

    @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == PICK_GPU_DRIVER && resultCode == RESULT_OK && data != null && data.getData() != null) {
            Uri archive = data.getData();
            gpuButton.setEnabled(false);
            folderStatus.setText("Validando e instalando el paquete Vulkan ARM64…");
            new Thread(() -> {
                String result = GpuDriverManager.importZip(this, archive);
                runOnUiThread(() -> {
                    gpuButton.setEnabled(true);
                    folderStatus.setText(result + "\\nControlador seleccionado: " + GpuDriverManager.label(this));
                });
            }, "pgr4-gpu-driver-import").start();
            return;
        }
        if (requestCode != PICK_GAME_FOLDER || resultCode != RESULT_OK
                || data == null || data.getData() == null) return;
        Uri tree = data.getData();
        int granted = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        try { getContentResolver().takePersistableUriPermission(tree, granted); }
        catch (SecurityException ignored) { }

        importButton.setEnabled(false);
        playButton.setEnabled(false);
        folderStatus.setText("Importando la copia al almacenamiento privado del motor… No cierres la aplicación.");
        new Thread(() -> {
            ImportResult result = importTree(tree);
            String introUri = result.introDocId == null ? null
                    : DocumentsContract.buildDocumentUriUsingTree(tree, result.introDocId).toString();
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(KEY_GAME_TREE, tree.toString())
                    .putString(KEY_INTRO_VIDEO, introUri)
                    .putBoolean("game_data_imported", result.success)
                    .putBoolean("game_has_xex", result.xex)
                    .putBoolean("game_has_update", result.update)
                    .apply();
            runOnUiThread(() -> {
                importButton.setEnabled(true);
                StringBuilder status = new StringBuilder();
                if (result.success) status.append("✓ Archivos copiados al directorio del motor\n");
                else status.append("✕ Importación incompleta: ").append(result.error).append("\n");
                status.append(result.xex ? "✓ default.xex detectado\n" : "✕ default.xex no encontrado\n");
                status.append(result.update ? "✓ Title Update detectado\n" : "✕ Title Update no detectado\n");
                status.append("Archivos copiados: ").append(result.files).append("\n");
                status.append("Tamaño: ").append(result.bytes / (1024L * 1024L)).append(" MB\n");
                if (result.xexTitleId != null) {
                    status.append("XEX: Title ID ").append(result.xexTitleId)
                            .append(", versión ").append(result.xexVersion)
                            .append(" (base ").append(result.xexBaseVersion).append(")")
                            .append(result.xexPatched
                                    ? " — Title Update aplicado\n"
                                    : " — XEX base sin parchear: el módulo del juego se genera desde el XEX con TU aplicado (docs/CODEGEN.md)\n");
                } else if (result.xexError != null) {
                    status.append("XEX: ").append(result.xexError).append("\n");
                }
                if (result.tuName != null) {
                    status.append("Title Update: ").append(result.tuName)
                            .append(result.tuStfs ? " (paquete STFS firmado por Microsoft)\n" : "\n");
                }
                status.append("El código recompilado del juego también debe estar instalado para habilitar JUGAR.");
                folderStatus.setText(status.toString());
                refreshPlayState();
            });
        }, "pgr4-import-copy").start();
    }

    private static final class ImportResult {
        boolean success, xex, update;
        int files;
        long bytes;
        String error = "error de lectura";
        String introDocId;
        String xexRelative;
        String xexTitleId, xexVersion, xexBaseVersion, xexError;
        boolean xexPatched;
        String tuName;
        boolean tuStfs;
    }
    private static final class Node {
        final String id, relative;
        Node(String id, String relative) { this.id = id; this.relative = relative; }
    }

    /** Copies every selected file, retaining the source directory structure. */
    private ImportResult importTree(Uri tree) {
        ImportResult result = new ImportResult();
        File external = getExternalFilesDir(null);
        File target = external == null ? null : new File(external, "whiteh/pgr4-android");
        if (target == null) { result.error = "almacenamiento privado no disponible"; return result; }
        ArrayDeque<Node> pending = new ArrayDeque<>();
        Set<String> visited = new HashSet<>();
        try {
            pending.add(new Node(DocumentsContract.getTreeDocumentId(tree), ""));
            while (!pending.isEmpty() && visited.size() < 10000) {
                Node node = pending.removeFirst();
                if (!visited.add(node.id)) continue;
                Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, node.id);
                try (Cursor cursor = getContentResolver().query(children,
                        new String[]{DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                                DocumentsContract.Document.COLUMN_MIME_TYPE}, null, null, null)) {
                    if (cursor == null) throw new IllegalStateException("el proveedor SAF no respondió");
                    while (cursor.moveToNext()) {
                        String childId = cursor.getString(0);
                        String name = cursor.getString(1);
                        String mime = cursor.getString(2);
                        if (name == null || name.equals(".") || name.equals("..") || name.contains("/")) continue;
                        String lower = name.toLowerCase(Locale.ROOT);
                        String relative = node.relative.isEmpty() ? name : node.relative + File.separator + name;
                        File out = new File(target, relative);
                        if (!out.getCanonicalPath().startsWith(target.getCanonicalPath() + File.separator))
                            throw new SecurityException("ruta de archivo no válida");
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                            if (!out.exists() && !out.mkdirs()) throw new IllegalStateException("no se pudo crear " + relative);
                            pending.addLast(new Node(childId, relative));
                        } else {
                            File parent = out.getParentFile();
                            if (parent != null && !parent.exists() && !parent.mkdirs())
                                throw new IllegalStateException("no se pudo crear la carpeta " + relative);
                            Uri doc = DocumentsContract.buildDocumentUriUsingTree(tree, childId);
                            try (InputStream in = getContentResolver().openInputStream(doc);
                                 FileOutputStream stream = new FileOutputStream(out)) {
                                if (in == null) throw new IllegalStateException("archivo ilegible: " + relative);
                                byte[] head = new byte[4];
                                int headN = in.read(head);
                                if (headN == 4) {
                                    stream.write(head, 0, 4);
                                    result.bytes += 4;
                                }
                                if (lower.startsWith("tu_")) {
                                    result.tuName = name;
                                    result.tuStfs = XexValidator.looksLikeStfsPackage(head, headN);
                                    /* A TU_ package is a valid update source now: the shell
                                     * stages TitleUpdate/default.xex from it at boot
                                     * (0.9.2-gateb-tu, on-device STFS extraction). */
                                    result.update = true;
                                }
                                byte[] buffer = new byte[1024 * 256];
                                int n;
                                while ((n = in.read(buffer)) != -1) { stream.write(buffer, 0, n); result.bytes += n; }
                            }
                            result.files++;
                            if (lower.equals("default.xex")) {
                                result.xex = true;
                                result.xexRelative = relative;
                            }
                            if (lower.contains("title update") || lower.contains("titleupdate")
                                    || lower.endsWith(".tu") || lower.endsWith(".titleupdate")) result.update = true;
                            if (result.introDocId == null && (lower.endsWith(".mp4") || lower.endsWith(".webm"))
                                    && (lower.contains("intro") || lower.contains("attract") || lower.contains("cinema"))) {
                                result.introDocId = childId;
                            }
                        }
                    }
                }
            }
            if (!pending.isEmpty()) throw new IllegalStateException("la carpeta supera el límite de 10.000 elementos");
            if (!result.xex) throw new IllegalStateException("no se encontró default.xex");
            if (!result.update) throw new IllegalStateException("no se encontró el Title Update requerido");
            if (result.xexRelative != null) {
                XexValidator.Info xex = XexValidator.parse(new File(target, result.xexRelative));
                if (xex.ok) {
                    result.xexTitleId = xex.titleId;
                    result.xexVersion = xex.version;
                    result.xexBaseVersion = xex.baseVersion;
                    result.xexPatched = xex.patched;
                } else {
                    result.xexError = xex.error;
                }
            }
            result.success = true;
            result.error = "";
        } catch (Exception e) {
            result.error = e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage();
        }
        return result;
    }

    private void refreshPlayState() {
        boolean imported = getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean("game_data_imported", false);
        String game = NativeGate.gameStatus(getApplicationInfo().nativeLibraryDir);
        boolean ready = imported && game != null && game.startsWith("ok|");
        playButton.setEnabled(ready);
        playButton.setText(ready ? "JUGAR PGR4" : "JUGAR • REQUIERE CÓDIGO DEL JUEGO");
    }

    /** Last lines of the in-app report: verdicts + mirrored SDK/SDL_Log lines,
     *  plus the tail of the process stderr mirror (stderr.log) when present.
     *  This is how Gate B failures are diagnosed without adb: C asserts, fortify
     *  checks and runtime fprintf(stderr, ...) failures are invisible on Android
     *  otherwise. */
    private void showLogDialog() {
        List<String> lines = new ArrayList<>();
        File report = new File(getFilesDir(), "gate_report.txt");
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(
                new FileInputStream(report), StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) lines.add(line);
        } catch (Exception e) {
            lines.add("(sin reporte todavía: " + e.getClass().getSimpleName() + ")");
            lines.add("Pulsa JUGAR PGR4 una vez y vuelve a VER LOG.");
        }
        String stderrTail = tailOf(new File(getFilesDir(), "stderr.log"), 16 * 1024);
        if (!stderrTail.trim().isEmpty()) {
            lines.add("");
            lines.add("---- stderr del proceso (stderr.log) ----");
            for (String line : stderrTail.split("\n")) lines.add(line);
        }
        String stdoutTail = tailOf(new File(getFilesDir(), "stdout.log"), 16 * 1024);
        if (!stdoutTail.trim().isEmpty()) {
            lines.add("");
            lines.add("---- stdout del proceso (stdout.log) ----");
            for (String line : stdoutTail.split("\n")) lines.add(line);
        }
        File sdkLog = newestLogIn(new File(getFilesDir(), "logs"));
        if (sdkLog == null) {
            sdkLog = newestLogIn(new File(getFilesDir(), "whiteh/pgr4-android/logs"));
        }
        if (sdkLog != null) {
            String sdkTail = tailOf(sdkLog, 16 * 1024);
            if (!sdkTail.trim().isEmpty()) {
                lines.add("");
                lines.add("---- log del SDK (" + sdkLog.getName() + ") ----");
                for (String line : sdkTail.split("\n")) lines.add(line);
            }
        }
        final int maxLines = 400;
        int from = Math.max(0, lines.size() - maxLines);
        StringBuilder body = new StringBuilder();
        if (from > 0) body.append("… (últimas ").append(maxLines).append(" líneas de ")
                .append(lines.size()).append(")\n\n");
        for (int i = from; i < lines.size(); i++) {
            body.append(lines.get(i)).append('\n');
        }
        TextView logView = new TextView(this);
        logView.setText(body.length() == 0 ? "(reporte vacío)" : body.toString());
        logView.setTextIsSelectable(true);
        logView.setTypeface(android.graphics.Typeface.MONOSPACE);
        logView.setTextSize(11f);
        logView.setTextColor(0xFFD8DEE6);
        logView.setBackgroundColor(0xFF0E1319);
        logView.setPadding(24, 24, 24, 24);
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(logView);
        new AlertDialog.Builder(this)
                .setTitle("Reporte del motor (gate_report.txt)")
                .setView(scroll)
                .setPositiveButton("CERRAR", null)
                .show();
    }

    private void startGameIfReady() {
        refreshPlayState();
        if (!playButton.isEnabled()) {
            Toast.makeText(this, "Faltan los datos importados o libpgr4_recompiled.so. No se iniciará el runtime de prueba.", Toast.LENGTH_LONG).show();
            return;
        }
        startActivity(new Intent(this, Pgr4Activity.class));
    }
}
