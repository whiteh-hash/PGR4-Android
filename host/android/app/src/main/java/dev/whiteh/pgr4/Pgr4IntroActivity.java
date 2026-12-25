package dev.whiteh.pgr4;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Shader;
import android.graphics.LinearGradient;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Original animated intro presentation; no proprietary game movie is bundled. */
public final class Pgr4IntroActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().setStatusBarColor(Color.BLACK);
        getWindow().setNavigationBarColor(Color.BLACK);
        Frame root = new Frame(this);
        root.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                new int[]{Color.rgb(5,9,14),Color.rgb(18,23,30),Color.rgb(5,7,10)}));
        setContentView(root);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setGravity(Gravity.CENTER);
        content.setPadding(dp(28),dp(18),dp(28),dp(22));
        root.addView(content,new Frame.LayoutParams(-1,-1));
        ImageView mark = new ImageView(this);
        mark.setImageResource(R.drawable.pgr4_logo);
        mark.setAdjustViewBounds(true);
        mark.setScaleType(ImageView.ScaleType.FIT_CENTER);
        content.addView(mark,new LinearLayout.LayoutParams(dp(260),dp(150)));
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
    }
    private TextView label(String s,int size,int color,boolean spaced){
        TextView t=new TextView(this); t.setText(s); t.setTextColor(color); t.setTextSize(size);
        t.setGravity(Gravity.CENTER); if(spaced)t.setLetterSpacing(0.18f); return t;
    }
    private void openLauncher(){startActivity(new Intent(this,Pgr4LauncherActivity.class));finish();}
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