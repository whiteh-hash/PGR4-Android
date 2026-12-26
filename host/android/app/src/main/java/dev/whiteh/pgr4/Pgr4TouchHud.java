package dev.whiteh.pgr4;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.View;

/**
 * PGR4 touch HUD v2 (Gate C). Every touch feeds SDL's virtual gamepad:
 *
 *  - bottom-left drag pad: analog steering (LEFTX) with auto-centering on
 *    release; its vertical component drives LEFTY so the front-end menus
 *    can be navigated with up/down drags;
 *  - A/B/X/Y cluster: menu navigation (SDL_GamepadButton 0..3);
 *  - GAS / BRAKE: right/left trigger axes, HANDBRAKE: X (WEST), PAUSE: START;
 *  - HUD chip (top-left): hides the overlay for cinematics and replays;
 *    touches outside the chip fall through to the SDL surface.
 */
public final class Pgr4TouchHud extends View {
    /* SDL_GamepadButton values (stable SDL3 ABI) sent through nativeSetButton. */
    private static final int BTN_SOUTH = 0, BTN_EAST = 1, BTN_WEST = 2, BTN_NORTH = 3;

    private static final int NONE = 0, STEER = 1, GAS = 2, BRAKE = 3, HANDBRAKE = 4,
            PAUSE = 5, BTN_A = 6, BTN_B = 7, BTN_X = 8, BTN_Y = 9, HIDE = 10;

    private final Paint p = new Paint(3);
    private final SparseArray<Integer> pointers = new SparseArray<>();

    /* Analog steering: one drag pointer at a time, anchored where the finger
     * landed; full lock is reached after ~16% of the screen width. */
    private int steerPointerId = -1;
    private float steerAnchorX, steerAnchorY, steerValue, steerValueY;

    private boolean gas, brake, handbrake, btnA, btnB, btnX, btnY;
    private boolean visible = true;

    public Pgr4TouchHud(Context context) {
        super(context);
        setLayerType(View.LAYER_TYPE_HARDWARE, null);
        setFocusable(false);
    }

    private int zone(float x, float y) {
        float w = getWidth(), h = getHeight(), nx = x / w, ny = y / h;
        if (nx < .12f && ny < .17f) return HIDE;
        if (nx > .925f && ny < .19f) return PAUSE;
        if (nx <= .45f && ny > .55f) return STEER;
        if (nx > .85f && ny > .60f) return GAS;
        if (nx > .67f && nx <= .85f && ny > .76f) return BRAKE;
        if (nx > .67f && nx <= .85f && ny > .56f && ny <= .76f) return HANDBRAKE;
        /* A/B/X/Y diamond between the drag pad and the pedals. */
        if (inBox(nx, ny, .560f, .885f, .050f, .090f)) return BTN_A;
        if (inBox(nx, ny, .622f, .800f, .050f, .090f)) return BTN_B;
        if (inBox(nx, ny, .498f, .800f, .050f, .090f)) return BTN_X;
        if (inBox(nx, ny, .560f, .715f, .050f, .090f)) return BTN_Y;
        return NONE;
    }

    private static boolean inBox(float nx, float ny, float cx, float cy, float hx, float hy) {
        return Math.abs(nx - cx) <= hx && Math.abs(ny - cy) <= hy;
    }

    /** Gentle deadzone: stick jitter around the center stays centered. */
    private static float shaped(float v) {
        float a = Math.abs(v);
        if (a < .05f) return 0f;
        float sign = v > 0f ? 1f : -1f;
        return sign * Math.min(1f, (a - .05f) / .95f);
    }

    private void updateSteer(float x, float y) {
        float rangeX = Math.max(1f, getWidth() * .16f);
        float rangeY = Math.max(1f, getHeight() * .22f);
        steerValue = shaped((x - steerAnchorX) / rangeX);
        steerValueY = shaped((y - steerAnchorY) / rangeY);
    }

    private void refreshControls() {
        gas = brake = handbrake = btnA = btnB = btnX = btnY = false;
        for (int i = 0; i < pointers.size(); i++) {
            switch (pointers.valueAt(i)) {
                case GAS: gas = true; break;
                case BRAKE: brake = true; break;
                case HANDBRAKE: handbrake = true; break;
                case BTN_A: btnA = true; break;
                case BTN_B: btnB = true; break;
                case BTN_X: btnX = true; break;
                case BTN_Y: btnY = true; break;
                default: break;
            }
        }
        boolean steering = steerPointerId >= 0;
        Pgr4Activity.nativeSetSteer(steering ? steerValue : 0f);
        Pgr4Activity.nativeSetSteerY(steering ? steerValueY : 0f);
        Pgr4Activity.nativeSetThrottle(gas ? 1f : 0f);
        Pgr4Activity.nativeSetBrake(brake ? 1f : 0f);
        Pgr4Activity.nativeSetHandbrake(handbrake);
        Pgr4Activity.nativeSetButton(BTN_SOUTH, btnA);
        Pgr4Activity.nativeSetButton(BTN_EAST, btnB);
        Pgr4Activity.nativeSetButton(BTN_WEST, btnX);
        Pgr4Activity.nativeSetButton(BTN_NORTH, btnY);
        invalidate();
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        int action = e.getActionMasked(), index = e.getActionIndex();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            int id = e.getPointerId(index);
            int z = zone(e.getX(index), e.getY(index));
            if (z == NONE || (!visible && z != HIDE)) return false;
            if (z == STEER) {
                if (steerPointerId >= 0) return false;  /* one drag pad at a time */
                steerPointerId = id;
                steerAnchorX = e.getX(index);
                steerAnchorY = e.getY(index);
                steerValue = steerValueY = 0f;
            }
            pointers.put(id, z);
            if (z == PAUSE) Pgr4Activity.nativeSetPause(true);
            if (z == HIDE) visible = !visible;
            refreshControls();
            return true;
        }
        if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < e.getPointerCount(); i++) {
                int id = e.getPointerId(i);
                int tracked = pointers.indexOfKey(id) >= 0 ? pointers.get(id) : NONE;
                if (tracked == STEER && id == steerPointerId) {
                    /* Drag slides never re-zone the pad: the analog value is
                     * relative to the anchor, wherever the finger goes. */
                    updateSteer(e.getX(i), e.getY(i));
                } else if (tracked != NONE && tracked != PAUSE) {
                    pointers.put(id, zone(e.getX(i), e.getY(i)));
                }
            }
            refreshControls();
            return true;
        }
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            int id = e.getPointerId(index);
            int z = pointers.get(id, NONE);
            pointers.remove(id);
            if (id == steerPointerId) {
                steerPointerId = -1;
                steerValue = steerValueY = 0f;
            }
            if (z == PAUSE) Pgr4Activity.nativeSetPause(false);
            refreshControls();
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL) {
            pointers.clear();
            steerPointerId = -1;
            steerValue = steerValueY = 0f;
            Pgr4Activity.nativeSetSteer(0f);
            Pgr4Activity.nativeSetSteerY(0f);
            Pgr4Activity.nativeSetThrottle(0f);
            Pgr4Activity.nativeSetBrake(0f);
            Pgr4Activity.nativeSetHandbrake(false);
            Pgr4Activity.nativeSetPause(false);
            Pgr4Activity.nativeSetButton(BTN_SOUTH, false);
            Pgr4Activity.nativeSetButton(BTN_EAST, false);
            Pgr4Activity.nativeSetButton(BTN_WEST, false);
            Pgr4Activity.nativeSetButton(BTN_NORTH, false);
            refreshControls();
            return true;
        }
        return visible;
    }

    private void panel(Canvas c, float x, float y, float w, float h, String label, boolean active) {
        p.setColor(active ? 0xCCB72D35 : 0x88303B49);
        c.drawRoundRect(new RectF(x, y, x + w, y + h), h * .22f, h * .22f, p);
        p.setColor(0x99FFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2f);
        c.drawRoundRect(new RectF(x, y, x + w, y + h), h * .22f, h * .22f, p);
        p.setStyle(Paint.Style.FILL);
        p.setColor(0xFFFFFFFF); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(h * .27f); c.drawText(label, x + w / 2f, y + h * .57f, p);
    }

    private void roundButton(Canvas c, float cxNorm, float cyNorm, float rNorm,
                             String label, int color, boolean active) {
        float w = getWidth(), h = getHeight();
        float cx = cxNorm * w, cy = cyNorm * h, r = rNorm * w;
        p.setColor(active ? (0xD0000000 | (color & 0x00FFFFFF)) : 0x88303B49);
        c.drawCircle(cx, cy, r, p);
        p.setColor(active ? color : 0x66FFFFFF);
        p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2.5f);
        c.drawCircle(cx, cy, r, p);
        p.setStyle(Paint.Style.FILL);
        p.setColor(0xFFFFFFFF); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(r * .85f);
        c.drawText(label, cx, cy + r * .32f, p);
    }

    private void drawSteerPad(Canvas c) {
        float w = getWidth(), h = getHeight();
        float baseR = w * .075f;
        float cx, cy;
        if (steerPointerId >= 0) {
            cx = steerAnchorX;
            cy = steerAnchorY;
        } else {
            cx = w * .225f;
            cy = h * .80f;
        }
        p.setColor(0x66080B10);
        c.drawCircle(cx, cy, baseR, p);
        p.setColor(0x99FFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(3f);
        c.drawCircle(cx, cy, baseR, p);
        c.drawLine(cx - baseR, cy, cx + baseR, cy, p);
        p.setStyle(Paint.Style.FILL);
        p.setColor(0xCCB72D35);
        c.drawCircle(cx + steerValue * baseR, cy + steerValueY * baseR * .6f, baseR * .38f, p);
        p.setColor(0xFFBFC8D2); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(baseR * .30f);
        c.drawText("GIRO", cx, cy - baseR - h * .012f, p);
    }

    private void drawHideChip(Canvas c) {
        float w = getWidth(), h = getHeight();
        float x = w * .035f, y = h * .035f, cw = w * .085f, ch = h * .12f;
        p.setColor(0x66303B49);
        c.drawRoundRect(new RectF(x, y, x + cw, y + ch), ch * .3f, ch * .3f, p);
        p.setColor(0x99FFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2f);
        c.drawRoundRect(new RectF(x, y, x + cw, y + ch), ch * .3f, ch * .3f, p);
        p.setStyle(Paint.Style.FILL);
        p.setColor(0xFFFFFFFF); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(ch * .50f);
        c.drawText("HUD", x + cw / 2f, y + ch * .64f, p);
    }

    @Override protected void onDraw(Canvas c) {
        super.onDraw(c);
        if (!visible) {
            drawHideChip(c);
            return;
        }
        float w = getWidth(), h = getHeight();
        // Compact race telemetry header; live speed is deliberately not fabricated.
        p.setColor(0xAA080B10); c.drawRoundRect(new RectF(w * .405f, h * .035f, w * .595f, h * .17f), 18, 18, p);
        p.setColor(0xFFFFFFFF); p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(h * .052f); c.drawText("--", w * .5f, h * .105f, p);
        p.setColor(0xFFBFC8D2); p.setTextSize(h * .018f); c.drawText("KM/H", w * .5f, h * .145f, p);

        drawSteerPad(c);
        panel(c, w * .855f, h * .65f, w * .115f, h * .28f, "GAS", gas);
        panel(c, w * .695f, h * .79f, w * .13f, h * .14f, "BRAKE", brake);
        panel(c, w * .695f, h * .61f, w * .13f, h * .14f, "HANDBRAKE", handbrake);
        roundButton(c, .560f, .885f, .042f, "A", 0x63D64C, btnA);
        roundButton(c, .622f, .800f, .042f, "B", 0xE5484D, btnB);
        roundButton(c, .498f, .800f, .042f, "X", 0x4B9EF5, btnX);
        roundButton(c, .560f, .715f, .042f, "Y", 0xF2C14E, btnY);
        panel(c, w * .925f, h * .035f, w * .055f, h * .12f, "II", false);
        drawHideChip(c);
        p.setColor(0x99FFFFFF); p.setTextSize(h * .017f); p.setTextAlign(Paint.Align.CENTER);
        c.drawText("TOUCH CONTROLS", w * .5f, h * .965f, p);
    }
}
