package dev.whiteh.pgr4;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;

import java.io.File;
import java.io.BufferedReader;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;
import java.util.ArrayDeque;
import java.util.HashSet;
import java.util.Set;

/**
 * PGR4 Recomp launcher — the app opens here.
 *
 * Native Android UI (same pattern as the other ReXGlue Android ports:
 * launcher with settings, then the SDL activity runs the game). Shows the
 * Gate A system status live (SDL3, Vulkan, ReXGlue runtime, game code) via
 * JNI probes in libpgr4_shell.so, persistent options, and the log of the
 * last run. INICIAR opens the SDL shell: a quick Vulkan surface smoke while
 * no game code is staged, or the title itself (Gate B) when it is.
 */
public class Pgr4LauncherActivity extends Activity {
    private static final String PREFS = "pgr4_settings";

    private LinearLayout statusContainer;
    private TextView gameHint;
    private TextView tvVersion;
    private TextView folderHint;
    private static final int PICK_GAME_FOLDER = 4104;
    private volatile boolean checking = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_launcher);

        statusContainer = findViewById(R.id.statusContainer);
        gameHint = findViewById(R.id.gameHint);
        tvVersion = findViewById(R.id.tvVersion);
        folderHint = findViewById(R.id.folderHint);
        final Button btnImport = findViewById(R.id.btnImport);
        btnImport.setOnClickListener(v -> {
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            pick.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(pick, PICK_GAME_FOLDER);
        });
        String savedTree = getPreferences(MODE_PRIVATE).getString("game_tree_uri", null);
        if (savedTree != null) folderHint.setText("Carpeta guardada: " + Uri.parse(savedTree).getLastPathSegment()
                + "\nVuelve a seleccionarla para verificar sus archivos.");
        final Button btnCheck = findViewById(R.id.btnCheck);
        final Button btnStart = findViewById(R.id.btnStart);
        btnStart.setText("PRUEBA DEL RUNTIME");
        final Button btnLog = findViewById(R.id.btnLog);
        final Spinner spScale = findViewById(R.id.spScale);
        final Spinner spFps = findViewById(R.id.spFps);
        final Switch swTextures = findViewById(R.id.swTextures);

        String versionName = "?";
        try {
            versionName = getPackageManager()
                    .getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception ignored) {
        }
        tvVersion.setText("versión " + versionName + " · whiteh-hash/PGR4-Android");

        final List<String> scale_items = new ArrayList<>();
        scale_items.add("50%");
        scale_items.add("75%");
        scale_items.add("100%");
        final List<String> fps_items = new ArrayList<>();
        fps_items.add("Auto");
        fps_items.add("30");
        fps_items.add("60");
        wireSpinner(spScale, scale_items, "scale", 2);
        wireSpinner(spFps, fps_items, "fps_limit", 0);
        final SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        swTextures.setChecked(prefs.getBoolean("half_textures", false));
        swTextures.setOnCheckedChangeListener((buttonView, isChecked) ->
                prefs.edit().putBoolean("half_textures", isChecked).apply());

        btnCheck.setOnClickListener(v -> runChecks());
        btnStart.setText("PRUEBA DEL RUNTIME");
        btnStart.setOnClickListener(v ->
                startActivity(new Intent(this, Pgr4Activity.class)));
        btnLog.setOnClickListener(v -> showLogDialog());

        runChecks();
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Returning from the SDL shell refreshes the verdict in the UI.
        runChecks();
    }

    private void wireSpinner(Spinner spinner, List<String> items, String key, int defaultIndex) {
        final ArrayAdapter<String> adapter = new ArrayAdapter<>(this,
                android.R.layout.simple_spinner_item, items);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinner.setAdapter(adapter);
        final SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        spinner.setSelection(prefs.getInt(key, defaultIndex));
        spinner.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(android.widget.AdapterView<?> parent,
                                       android.view.View view, int position, long id) {
                prefs.edit().putInt(key, position).apply();
            }

            @Override
            public void onNothingSelected(android.widget.AdapterView<?> parent) {
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_GAME_FOLDER || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        Uri tree = data.getData();
        final int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        try { getContentResolver().takePersistableUriPermission(tree, flags); } catch (Exception ignored) {}
        getPreferences(MODE_PRIVATE).edit().putString("game_tree_uri", tree.toString()).apply();
        folderHint.setText("Revisando carpeta seleccionada...");
        new Thread(() -> {
            boolean xex = containsFileNamed(tree, "default.xex");
            boolean update = containsTitleUpdate(tree);
            runOnUiThread(() -> folderHint.setText(
                    "Carpeta: " + tree.getLastPathSegment() + "\\n"
                    + (xex ? "✓ default.xex encontrado" : "✕ No se encontró default.xex") + "\\n"
                    + (update ? "✓ Posible Title Update encontrado" : "⚠ No se detectó Title Update") + "\\n"
                    + "La selección queda guardada. Esta versión aún requiere generar libpgr4_recompiled.so: elegir un XEX no lo recompila automáticamente."));
        }).start();
    }

    private boolean containsFileNamed(Uri tree, String expected) {
        return scanTree(tree, expected, false);
    }
    private boolean containsTitleUpdate(Uri tree) {
        return scanTree(tree, "", true);
    }
    private boolean scanTree(Uri tree, String expected, boolean updateSearch) {
        ArrayDeque<String> pending = new ArrayDeque<>();
        Set<String> seen = new HashSet<>();
        try {
            pending.add(DocumentsContract.getTreeDocumentId(tree));
            while (!pending.isEmpty() && seen.size() < 5000) {
                String id = pending.removeFirst();
                if (!seen.add(id)) continue;
                Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
                try (Cursor c = getContentResolver().query(children,
                        new String[]{DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                                DocumentsContract.Document.COLUMN_MIME_TYPE}, null, null, null)) {
                    if (c == null) continue;
                    while (c.moveToNext()) {
                        String childId = c.getString(0);
                        String name = c.getString(1);
                        String mime = c.getString(2);
                        if (name != null && ((!updateSearch && expected.equalsIgnoreCase(name))
                                || (updateSearch && (name.toLowerCase().contains("title update")
                                || name.toLowerCase().contains("titleupdate")
                                || name.toLowerCase().endsWith(".tu"))))) return true;
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) pending.addLast(childId);
                    }
                }
            }
        } catch (Exception ignored) {}
        return false;
    }

    /* ---- system status ---- */

    private int stateColor(String state) {
        switch (state) {
            case "ok":
                return getColor(R.color.launcher_ok);
            case "fail":
                return getColor(R.color.launcher_fail);
            case "absent":
                return getColor(R.color.launcher_warn);
            default:
                return getColor(R.color.launcher_pending);
        }
    }

    private void clearStatus() {
        statusContainer.removeAllViews();
    }

    private void addStatusRow(String name, String state, String detail) {
        final LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        final GradientDrawable dot = new GradientDrawable();
        dot.setShape(GradientDrawable.OVAL);
        dot.setColor(stateColor(state));
        dot.setSize(28, 28);
        final android.view.View dotView = new android.view.View(this);
        dotView.setBackground(dot);
        final LinearLayout.LayoutParams dotParams = new LinearLayout.LayoutParams(28, 28);
        dotParams.rightMargin = (int) (12 * getResources().getDisplayMetrics().density);
        dotView.setLayoutParams(dotParams);
        row.addView(dotView);

        final LinearLayout textCol = new LinearLayout(this);
        textCol.setOrientation(LinearLayout.VERTICAL);
        final TextView nameView = new TextView(this);
        nameView.setText(name);
        nameView.setTextColor(getColor(R.color.launcher_text));
        nameView.setTextSize(14);
        nameView.setTypeface(null, android.graphics.Typeface.BOLD);
        final TextView detailView = new TextView(this);
        detailView.setText(detail);
        detailView.setTextColor(getColor(R.color.launcher_text_dim));
        detailView.setTextSize(12);
        textCol.addView(nameView);
        textCol.addView(detailView);
        row.addView(textCol);

        statusContainer.addView(row);
    }

    private void showPending() {
        clearStatus();
        addStatusRow("Comprobando sistema...", "pending", "probes JNI en libpgr4_shell.so");
    }

    private void runChecks() {
        if (checking) {
            return;
        }
        checking = true;
        showPending();
        final String libDir = getApplicationInfo().nativeLibraryDir;
        new Thread(() -> {
            final String sdl = NativeGate.sdlStatus();
            final String vulkan = NativeGate.vulkanStatus();
            final String runtime = NativeGate.runtimeStatus(libDir);
            final String game = NativeGate.gameStatus(libDir);
            runOnUiThread(() -> {
                checking = false;
                clearStatus();
                applyRow("Host SDL3", sdl);
                applyRow("Vulkan", vulkan);
                applyRow("Runtime ReXGlue", runtime);
                applyRow("Código del juego", game);
                final String[] gameParts = game.split("\\|", 2);
                if ("ok".equals(gameParts[0])) {
                    gameHint.setText("Código del juego presente. INICIAR arranca el título "
                            + "(Gate B): rex::app::TitleApp con tu imagen y Title Update #2.");
                }
            });
        }).start();
    }

    /** Parses "<state>|<detail>" into a row; malformed strings stay neutral. */
    private void applyRow(String name, String status) {
        final String[] parts = status.split("\\|", 2);
        final String state = parts[0];
        final String detail = parts.length > 1 ? parts[1] : status;
        addStatusRow(name, state, detail);
    }

    /* ---- in-app log ---- */

    private void showLogDialog() {
        final File report = new File(getFilesDir(), "gate_report.txt");
        final StringBuilder text = new StringBuilder();
        if (report.exists()) {
            try (BufferedReader reader = new BufferedReader(new FileReader(report))) {
                String line;
                while ((line = reader.readLine()) != null) {
                    text.append(line).append('\n');
                }
            } catch (Exception ignored) {
            }
        }
        String shown = text.length() > 0
                ? text.toString()
                : "Aún no hay ejecuciones registradas. Pulsa INICIAR una vez.";
        final TextView view = new TextView(this);
        view.setText(shown);
        view.setTextColor(getColor(R.color.launcher_text));
        view.setTextSize(11);
        view.setTypeface(android.graphics.Typeface.MONOSPACE);
        view.setPadding(48, 40, 48, 24);
        final ScrollView scroll = new ScrollView(this);
        scroll.addView(view);
        new AlertDialog.Builder(this)
                .setTitle("Registro (gate_report.txt)")
                .setView(scroll)
                .setPositiveButton("Cerrar", null)
                .show();
    }
}
