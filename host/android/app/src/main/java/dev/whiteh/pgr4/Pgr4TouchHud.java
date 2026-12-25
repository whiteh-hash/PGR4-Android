package dev.whiteh.pgr4;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.View;

/** Competitive Immersive PGR4 touch HUD. Touches feed SDL's virtual gamepad. */
public final class Pgr4TouchHud extends View {
    private static final int NONE=0, LEFT=1, RIGHT=2, GAS=3, BRAKE=4, HANDBRAKE=5, PAUSE=6;
    private final Paint p = new Paint(3);
    private final SparseArray<Integer> pointers = new SparseArray<>();
    private boolean left, right, gas, brake, handbrake;
    private boolean visible = true;

    public Pgr4TouchHud(Context context) {
        super(context);
        setLayerType(View.LAYER_TYPE_HARDWARE, null);
        setFocusable(false);
    }

    private int zone(float x, float y) {
        float w=getWidth(), h=getHeight(), nx=x/w, ny=y/h;
        if (nx>.925f && ny<.19f) return PAUSE;
        if (nx<.20f && ny>.66f) return LEFT;
        if (nx>=.20f && nx<.38f && ny>.66f) return RIGHT;
        if (nx>.84f && ny>.60f) return GAS;
        if (nx>.66f && nx<=.84f && ny>.76f) return BRAKE;
        if (nx>.66f && nx<=.84f && ny>.57f && ny<=.76f) return HANDBRAKE;
        return NONE;
    }

    private void refreshControls() {
        left=right=gas=brake=handbrake=false;
        for(int i=0;i<pointers.size();i++) {
            switch(pointers.valueAt(i)) {
                case LEFT: left=true; break;
                case RIGHT: right=true; break;
                case GAS: gas=true; break;
                case BRAKE: brake=true; break;
                case HANDBRAKE: handbrake=true; break;
            }
        }
        Pgr4Activity.nativeSetSteer(left == right ? 0f : (left ? -1f : 1f));
        Pgr4Activity.nativeSetThrottle(gas ? 1f : 0f);
        Pgr4Activity.nativeSetBrake(brake ? 1f : 0f);
        Pgr4Activity.nativeSetHandbrake(handbrake);
        invalidate();
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if(!visible) return false;
        int action=e.getActionMasked(), index=e.getActionIndex();
        if(action==MotionEvent.ACTION_DOWN || action==MotionEvent.ACTION_POINTER_DOWN) {
            int id=e.getPointerId(index), z=zone(e.getX(index),e.getY(index));
            if(z==NONE) return false;
            pointers.put(id,z);
            if(z==PAUSE) Pgr4Activity.nativeSetPause(true);
            refreshControls();
            return true;
        }
        if(action==MotionEvent.ACTION_MOVE) {
            for(int i=0;i<e.getPointerCount();i++) {
                int id=e.getPointerId(i);
                if(pointers.indexOfKey(id)>=0) { int old=pointers.get(id); if(old!=PAUSE) pointers.put(id,zone(e.getX(i),e.getY(i))); }
            }
            refreshControls();
            return true;
        }
        if(action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_POINTER_UP) {
            int id=e.getPointerId(index), z=pointers.get(id, zone(e.getX(index),e.getY(index)));
            if(z==PAUSE) Pgr4Activity.nativeSetPause(false);
            pointers.remove(id);
            refreshControls();
            return true;
        }
        if(action==MotionEvent.ACTION_CANCEL) {
            pointers.clear();
            Pgr4Activity.nativeSetSteer(0f);
            Pgr4Activity.nativeSetThrottle(0f);
            Pgr4Activity.nativeSetBrake(0f);
            Pgr4Activity.nativeSetHandbrake(false);
            Pgr4Activity.nativeSetPause(false);
            refreshControls();
            return true;
        }
        return true;
    }

    private void panel(Canvas c,float x,float y,float w,float h,String label,boolean active) {
        p.setColor(active ? 0xCCB72D35 : 0x88303B49);
        c.drawRoundRect(new RectF(x,y,x+w,y+h),h*.22f,h*.22f,p);
        p.setColor(0x99FFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2f);
        c.drawRoundRect(new RectF(x,y,x+w,y+h),h*.22f,h*.22f,p); p.setStyle(Paint.Style.FILL);
        p.setColor(0xFFFFFFFF); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed",Typeface.BOLD));
        p.setTextSize(h*.27f); c.drawText(label,x+w/2f,y+h*.57f,p);
    }

    @Override protected void onDraw(Canvas c) {
        super.onDraw(c);
        if(!visible) return;
        float w=getWidth(),h=getHeight();
        // Compact race telemetry header; live speed is deliberately not fabricated.
        p.setColor(0xAA080B10); c.drawRoundRect(new RectF(w*.405f,h*.035f,w*.595f,h*.17f),18,18,p);
        p.setColor(0xFFFFFFFF); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed",Typeface.BOLD));
        p.setTextSize(h*.052f); c.drawText("--",w*.5f,h*.105f,p);
        p.setColor(0xFFBFC8D2); p.setTextSize(h*.018f); c.drawText("KM/H",w*.5f,h*.145f,p);
        p.setColor(0xAA080B10); c.drawRoundRect(new RectF(w*.035f,h*.035f,w*.15f,h*.16f),14,14,p);
        p.setColor(0xFFE5EAF0); p.setTextSize(h*.022f); c.drawText("PGR4",w*.092f,h*.085f,p);
        p.setColor(0xFFB72D35); c.drawRect(w*.055f,h*.105f,w*.13f,h*.115f,p);
        panel(c,w*.055f,h*.69f,w*.13f,h*.24f,"◀",left);
        panel(c,w*.205f,h*.69f,w*.13f,h*.24f,"▶",right);
        panel(c,w*.855f,h*.65f,w*.115f,h*.28f,"GAS",gas);
        panel(c,w*.695f,h*.79f,w*.13f,h*.14f,"BRAKE",brake);
        panel(c,w*.695f,h*.61f,w*.13f,h*.14f,"HANDBRAKE",handbrake);
        panel(c,w*.925f,h*.035f,w*.055f,h*.12f,"Ⅱ",false);
        p.setColor(0x99FFFFFF); p.setTextSize(h*.017f); p.setTextAlign(Paint.Align.CENTER);
        c.drawText("TOUCH CONTROLS",w*.5f,h*.965f,p);
    }
}
