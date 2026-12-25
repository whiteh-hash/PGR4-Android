package dev.whiteh.pgr4;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Shader;
import android.graphics.LinearGradient;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import android.widget.VideoView;

import java.io.File;
import java.util.ArrayDeque;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

/**
 * Intro presentation with the ORIGINAL PGR4 title cinematic.
 *
 * On every open the activity first tries to play the game's own attract
 * cinematic from the user's copy of PGR4. The Xbox 360 disc stores its movies
 * as XMO containers (WMV9/VC-1 video + XMA audio); Android's media stack cannot
 * decode XMO, so the user stages a decoded MP4 instead. Accepted locations:
 *
 *   1. Android/data/dev.whiteh.pgr4/files/{intro.mp4, pgr4_intro.mp4,
 *      cinematic.mp4} or media|movies|video|videos/intro.mp4
 *   2. An intro/attract/cinematic-named MP4 inside the imported game folder
 *      (cached tree URI from the launcher import scan)
 *
 * Playback is fullscreen with tap-to-skip. On completion, error or skip the
 * view advances to the original animated branding and CONTINUAR/OMITIR opens
 * the launcher. When no cinematic is staged, the animated branding shows a
 * one-line hint on how to add it. No proprietary movie is bundled in the APK.
 */
public final class Pgr4IntroActivity extends Activity {
    private static final String PREFS = "pgr4";
    private static final String KEY_INTRO_VIDEO = "intro_video_uri";
    private static final String KEY_GAME_TREE = "game_tree_uri";
    private static final long MIN_VIDEO_BYTES = 262144;

    private Frame root;
    private LinearLayout content;
    private TextView hint;
    private VideoView video;
    private volatile boolean advanced = false;
    private volatile boolean xmoSeen = false;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().setStatusBarColor(Color.BLACK);
        getWindow().setNavigationBarColor(Color.BLACK);
        root = new Frame(this);
        root.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                new int[]{Color.rgb(5,9,14),Color.rgb(18,23,30),Color.rgb(5,7,10)}));
        setContentView(root);
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER);
        content.setPadding(dp(28),dp(18),dp(28),dp(22));
        root.addView(content,new FrameLayout.LayoutParams(-1,-1));
        ImageView mark = new ImageView(this);
        mark.setImageResource(R.drawable.pgr4_cover);
        mark.setAdjustViewBounds(true);
        mark.setScaleType(ImageView.ScaleType.FIT_CENTER);
        content.addView(mark,new LinearLayout.LayoutParams(dp(230),dp(230)));
        TextView kicker = label("PROJECT GOTHAM RACING 4",12,0xFFDEE2E8,true);
        content.addView(kicker);
        TextView line = label("THE CITY IS YOUR CIRCUIT",22,Color.WHITE,false);
        line.setTypeface(Typeface.create("sans-serif-condensed",Typeface.BOLD));
        line.setPadding(0,dp(14),0,dp(24));
        content.addView(line);
        content.addView(label("ANDROID EDITION  •  ARM64",10,0xFF97A0AB,true));
        Button go = new Button(this);
        go.setText("CONTINUAR");
        go.setTextColor(Color.WHITE);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFFC62832); bg.setCornerRadius(dp(5)); go.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(230),dp(52));
        lp.topMargin=dp(34); content.addView(go,lp);
        go.setOnClickListener(v -> openLauncher());
        TextView skip=label("OMITIR INTRODUCCIÓN",11,0xFFA5ACB5,true);
        skip.setPadding(0,dp(18),0,dp(8)); content.addView(skip);
        skip.setOnClickListener(v -> openLauncher());
        hint=label("",9,0xFF6E7681,true);
        hint.setLetterSpacing(0.06f);
        hint.setPadding(0,dp(10),0,0); hint.setVisibility(View.GONE);
        content.addView(hint);

        new Thread(() -> {
            final Object src = resolveCinematic();
            runOnUiThread(() -> {
                if (advanced) return;
                if (src != null) playCinematic(src);
                else showHint(xmoSeen);
            });
        }, "pgr4-intro-scan").start();
    }

    /** Locates the original cinematic; returns a File or Uri, or null. */
    private Object resolveCinematic() {
        File base = getExternalFilesDir(null);
        if (base != null) {
            String[] candidates = {"intro.mp4", "pgr4_intro.mp4", "cinematic.mp4",
                    "media/intro.mp4", "movies/intro.mp4",
                    "video/intro.mp4", "videos/intro.mp4"};
            for (String c : candidates) {
                File f = new File(base, c);
                if (f.isFile() && f.canRead() && f.length() > MIN_VIDEO_BYTES) return f;
            }
        }
        String cached = getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_INTRO_VIDEO, null);
        if (cached != null && !cached.isEmpty()) return Uri.parse(cached);

        String treeStr = getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_GAME_TREE, null);
        if (treeStr == null || treeStr.isEmpty()) {
            // Legacy folder link saved by pre-0.4 launcher versions.
            treeStr = getSharedPreferences("Pgr4LauncherActivity", MODE_PRIVATE).getString(KEY_GAME_TREE, null);
        }
        if (treeStr != null && !treeStr.isEmpty()) {
            TreeScan scan = scanTree(Uri.parse(treeStr));
            xmoSeen = scan.xmoSeen;
            if (scan.introDocId != null) {
                Uri doc = DocumentsContract.buildDocumentUriUsingTree(Uri.parse(treeStr), scan.introDocId);
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                        .putString(KEY_INTRO_VIDEO, doc.toString()).apply();
                return doc;
            }
        }
        return null;
    }

    private static final class TreeScan { String introDocId; boolean xmoSeen; }

    /** Bounded breadth-first walk of the game folder (SAF tree). */
    private TreeScan scanTree(Uri tree) {
        TreeScan scan = new TreeScan();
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
                            boolean playable = n.endsWith(".mp4") || n.endsWith(".webm");
                            boolean introLike = n.contains("intro") || n.contains("attract")
                                    || n.contains("cinema");
                            if (playable && introLike && scan.introDocId == null) scan.introDocId = childId;
                            if (n.endsWith(".xmo") || n.endsWith(".xmop")) scan.xmoSeen = true;
                        }
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) pending.addLast(childId);
                    }
                }
            }
        } catch (Exception ignored) { }
        return scan;
    }

    private void playCinematic(Object src) {
        if (advanced) return;
        hint.setVisibility(View.GONE);
        content.setVisibility(View.GONE);
        video = new VideoView(this);
        video.setZOrderOnTop(true);
        root.addView(video, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        video.setOnClickListener(v -> endCinematic());
        video.setOnCompletionListener(mp -> endCinematic());
        video.setOnErrorListener((mp, what, extra) -> {
            endCinematic();
            hint.setText("NO SE PUDO REPRODUCIR LA CINEMÁTICA • RECODIFICA A MP4 (H.264 + AAC)");
            hint.setVisibility(View.VISIBLE);
            return true;
        });
        if (src instanceof File) video.setVideoPath(((File) src).getAbsolutePath());
        else video.setVideoURI((Uri) src);
        video.start();
        Toast.makeText(this, "TOCA LA PANTALLA PARA OMITIR", Toast.LENGTH_SHORT).show();
    }

    private void endCinematic() {
        if (advanced) return;
        advanced = true;
        if (video != null) {
            video.stopPlayback();
            root.removeView(video);
            video = null;
        }
        content.setVisibility(View.VISIBLE);
    }

    private void showHint(boolean originalMoviesFound) {
        if (advanced) return;
        hint.setText(originalMoviesFound
                ? "CINEMÁTICA ORIGINAL DETECTADA EN EL DISCO (XMO) • DECODIFÍCALA A MP4 Y CÓPIALA COMO intro.mp4 EN Android/data/dev.whiteh.pgr4/files"
                : "PARA LA CINEMÁTICA ORIGINAL: COPIA intro.mp4 EN Android/data/dev.whiteh.pgr4/files O JUNTO A LOS DATOS DEL JUEGO");
        hint.setVisibility(View.VISIBLE);
    }

    private void openLauncher() {
        advanced = true;
        if (video != null) video.stopPlayback();
        startActivity(new Intent(this, Pgr4LauncherActivity.class));
        finish();
    }

    @Override protected void onDestroy() {
        advanced = true;
        if (video != null) video.stopPlayback();
        super.onDestroy();
    }

    private TextView label(String s,int size,int color,boolean spaced){
        TextView t=new TextView(this); t.setText(s); t.setTextColor(color); t.setTextSize(size);
        t.setGravity(Gravity.CENTER); if(spaced)t.setLetterSpacing(0.18f); return t;
    }

    private int dp(float v){return (int)(v*getResources().getDisplayMetrics().density+0.5f);}

    private static final class Frame extends FrameLayout{
        private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final long start=SystemClock.uptimeMillis();
        Frame(Activity a){super(a);setWillNotDraw(false);}
        @Override protected void onDraw(Canvas c){
            super.onDraw(c); float w=getWidth(),h=getHeight(),t=((SystemClock.uptimeMillis()-start)%2600)/2600f;
            p.setShader(new LinearGradient(0,0,w,h,Color.TRANSPARENT,0x553E4958,Shader.TileMode.CLAMP));
            c.drawRect(0,0,w,h,p);p.setShader(null);
            for(int i=0;i<7;i++){float y=h*(0.12f+i*0.125f),x=((t*1.7f+i*0.19f)%1.4f)*w-w*0.35f;
                p.setColor(i%3==0?0x99D12D36:0x445E6C7B);p.setStrokeWidth(i%3==0?2.4f:1.1f);
                c.drawLine(x,y,x+w*0.24f,y-h*0.035f,p);}
            postInvalidateDelayed(32);
        }
    }
}
