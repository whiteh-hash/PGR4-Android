package dev.whiteh.pgr4;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.database.Cursor;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.TextView;

import java.util.ArrayDeque;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

/** Clean PGR4 entry screen. Only exposes actions that are implemented. */
public final class Pgr4LauncherActivity extends Activity {
    private static final int PICK_GAME_FOLDER = 4104;
    private static final String PREFS = "pgr4";
    private static final String KEY_GAME_TREE = "game_tree_uri";
    private static final String KEY_INTRO_VIDEO = "intro_video_uri";
    private static final int FLAGS = Intent.FLAG_GRANT_READ_URI_PERMISSION
            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION;
    private TextView folderStatus;
    private Button importButton;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setStatusBarColor(0xFF080B10);
        getWindow().setNavigationBarColor(0xFF080B10);
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LOW_PROFILE);
        setContentView(R.layout.activity_launcher);
        folderStatus = findViewById(R.id.folderStatus);
        importButton = findViewById(R.id.btnImport);
        importButton.setOnClickListener(v -> openFolderPicker());

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String saved = prefs.getString(KEY_GAME_TREE, null);
        if (saved == null) {
            // Migrate the folder link saved by pre-0.4 launcher versions.
            saved = getPreferences(MODE_PRIVATE).getString(KEY_GAME_TREE, null);
            if (saved != null) prefs.edit().putString(KEY_GAME_TREE, saved).apply();
        }
        if (saved != null) {
            folderStatus.setText("Carpeta guardada. Toca IMPORTAR JUEGO para volver a verificarla.");
        }
    }

    private void openFolderPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(FLAGS);
        startActivityForResult(intent, PICK_GAME_FOLDER);
    }

    @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_GAME_FOLDER || resultCode != RESULT_OK
                || data == null || data.getData() == null) return;
        Uri tree = data.getData();
        int granted = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        try { getContentResolver().takePersistableUriPermission(tree, granted); }
        catch (SecurityException ignored) { }

        importButton.setEnabled(false);
        folderStatus.setText("Analizando archivos de PGR4…");
        new Thread(() -> {
            Scan scan = scanTree(tree);
            // Cache the startup cinematic for the intro screen; a null value
            // clears a stale cache from a previous import.
            String introUri = scan.introDocId == null ? null
                    : DocumentsContract.buildDocumentUriUsingTree(tree, scan.introDocId).toString();
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(KEY_GAME_TREE, tree.toString())
                    .putString(KEY_INTRO_VIDEO, introUri)
                    .apply();
            runOnUiThread(() -> {
                importButton.setEnabled(true);
                StringBuilder sb = new StringBuilder();
                if (scan.xex) sb.append("✓ Copia detectada: default.xex\n");
                if (scan.update) sb.append("✓ Title Update detectado\n");
                if (scan.introName != null) sb.append("✓ Cinemática de inicio: ").append(scan.introName).append("\n");
                else if (scan.xmoSeen) sb.append("• Vídeos XMO del disco detectados; la cinemática de inicio necesita un intro.mp4 decodificado\n");
                if (!scan.xex) {
                    folderStatus.setText("No se encontró default.xex en esa carpeta. Selecciona la carpeta raíz que contiene los archivos extraídos de PGR4.");
                } else {
                    sb.append("\nLa carpeta quedó vinculada. El motor todavía necesita el módulo recompilado del juego para iniciar la carrera.");
                    folderStatus.setText(sb.toString());
                }
            });
        }, "pgr4-folder-scan").start();
    }

    private static final class Scan {
        boolean xex;
        boolean update;
        boolean xmoSeen;
        String introDocId;
        String introName;
    }

    /** One bounded walk of the tree: game copy, title update and startup cinematic. */
    private Scan scanTree(Uri tree) {
        Scan scan = new Scan();
        ArrayDeque<String> pending = new ArrayDeque<>();
        Set<String> visited = new HashSet<>();
        try {
            pending.add(DocumentsContract.getTreeDocumentId(tree));
            while (!pending.isEmpty() && visited.size() < 5000) {
                String id = pending.removeFirst();
                if (!visited.add(id)) continue;
                Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
                try (Cursor cursor = getContentResolver().query(children,
                        new String[]{DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                                DocumentsContract.Document.COLUMN_MIME_TYPE},
                        null, null, null)) {
                    if (cursor == null) continue;
                    while (cursor.moveToNext()) {
                        String childId = cursor.getString(0);
                        String name = cursor.getString(1);
                        String mime = cursor.getString(2);
                        if (name != null) {
                            String n = name.toLowerCase(Locale.ROOT);
                            if (n.equals("default.xex")) scan.xex = true;
                            if (n.contains("title update") || n.contains("titleupdate") || n.endsWith(".tu")) scan.update = true;
                            boolean playable = n.endsWith(".mp4") || n.endsWith(".webm");
                            boolean introLike = n.contains("intro") || n.contains("attract") || n.contains("cinema");
                            if (playable && introLike && scan.introDocId == null) {
                                scan.introDocId = childId;
                                scan.introName = name;
                            }
                            if (n.endsWith(".xmo") || n.endsWith(".xmop")) scan.xmoSeen = true;
                        }
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                            pending.addLast(childId);
                        }
                    }
                }
            }
        } catch (Exception ignored) { }
        return scan;
    }
}
