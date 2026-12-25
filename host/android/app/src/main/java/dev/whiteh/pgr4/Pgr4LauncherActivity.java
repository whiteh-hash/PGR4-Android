package dev.whiteh.pgr4;

import android.app.Activity;
import android.content.Intent;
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
import java.util.Set;

/** Clean PGR4 entry screen. Only exposes actions that are implemented. */
public final class Pgr4LauncherActivity extends Activity {
    private static final int PICK_GAME_FOLDER = 4104;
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

        String saved = getPreferences(MODE_PRIVATE).getString("game_tree_uri", null);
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
        getPreferences(MODE_PRIVATE).edit().putString("game_tree_uri", tree.toString()).apply();

        importButton.setEnabled(false);
        folderStatus.setText("Analizando archivos de PGR4…");
        new Thread(() -> {
            boolean xex = findFile(tree, "default.xex");
            boolean update = findTitleUpdate(tree);
            runOnUiThread(() -> {
                importButton.setEnabled(true);
                if (xex) {
                    folderStatus.setText("✓ Copia detectada: default.xex"
                            + (update ? "\n✓ Title Update detectado" : "")
                            + "\n\nLa carpeta quedó vinculada. El motor todavía necesita el módulo recompilado del juego para iniciar la carrera.");
                } else {
                    folderStatus.setText("No se encontró default.xex en esa carpeta. Selecciona la carpeta raíz que contiene los archivos extraídos de PGR4.");
                }
            });
        }, "pgr4-folder-scan").start();
    }

    private boolean findFile(Uri tree, String target) {
        return scan(tree, name -> target.equalsIgnoreCase(name));
    }

    private boolean findTitleUpdate(Uri tree) {
        return scan(tree, name -> {
            String n = name.toLowerCase(java.util.Locale.ROOT);
            return n.contains("title update") || n.contains("titleupdate") || n.endsWith(".tu");
        });
    }

    private interface NameMatch { boolean matches(String name); }

    private boolean scan(Uri tree, NameMatch match) {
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
                        if (name != null && match.matches(name)) return true;
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                            pending.addLast(childId);
                        }
                    }
                }
            }
        } catch (Exception ignored) { }
        return false;
    }
}
