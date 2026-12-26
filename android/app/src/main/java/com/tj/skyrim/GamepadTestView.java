package com.tj.skyrim;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.KeyEvent;
import android.view.View;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

/* Live visual gamepad diagnostics widget drawn directly on Canvas:
 * renders Left/Right analog sticks with a live Deadzone ring, LT/RT analog
 * trigger bars, and a real-time button press matrix (honoring Nintendo swap). */
public final class GamepadTestView extends View {
    private float lx, ly, rx, ry, lt, rt;
    private float deadzone = 0.10f;
    private boolean nintendoSwap;
    private final Set<Integer> pressedKeys = new HashSet<>();

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint numPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    public GamepadTestView(Context ctx) {
        super(ctx);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(LauncherUi.dp(ctx, 1));
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTypeface(Typeface.DEFAULT_BOLD);
        numPaint.setTextAlign(Paint.Align.CENTER);
        numPaint.setFontFeatureSettings("tnum");
    }

    public void setDeadzonePct(int pct) {
        deadzone = Math.max(0f, Math.min(0.40f, pct / 100f));
        invalidate();
    }

    public void setNintendoSwap(boolean swap) {
        nintendoSwap = swap;
        invalidate();
    }

    public void updateAxes(float lx, float ly, float rx, float ry, float lt, float rt) {
        this.lx = clamp(lx);
        this.ly = clamp(ly);
        this.rx = clamp(rx);
        this.ry = clamp(ry);
        this.lt = Math.max(0f, Math.min(1f, lt));
        this.rt = Math.max(0f, Math.min(1f, rt));
        invalidate();
    }

    public void updateKey(int keyCode, boolean down) {
        if (down) pressedKeys.add(keyCode);
        else pressedKeys.remove(keyCode);
        invalidate();
    }

    private static float clamp(float v) {
        return Math.max(-1f, Math.min(1f, v));
    }

    private float dp(float v) {
        return v * getResources().getDisplayMetrics().density;
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int w = MeasureSpec.getSize(widthMeasureSpec);
        int h = Math.round(dp(144));
        setMeasuredDimension(w, h);
    }

    @Override
    protected void onDraw(Canvas c) {
        float w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0) return;

        float stickR = Math.min(dp(42), h * 0.31f);
        float stickY = h * 0.47f;
        float leftStickX = stickR + dp(20);
        float rightStickX = leftStickX + stickR * 2f + dp(34);

        drawStick(c, leftStickX, stickY, stickR, lx, ly, "LS");
        drawStick(c, rightStickX, stickY, stickR, rx, ry, "RS");

        // Trigger bars (LT & RT) to the right of sticks
        float trigX = rightStickX + stickR + dp(28);
        float trigW = Math.min(dp(118), Math.max(dp(74), (w - trigX) * 0.34f));
        float barH = dp(12);
        drawTrigger(c, trigX, dp(22), trigW, barH, lt, "LT");
        drawTrigger(c, trigX, dp(64), trigW, barH, rt, "RT");

        // Bumpers & system buttons under triggers
        float sysY = dp(104);
        float capW = (trigW - dp(6)) / 2f;
        drawCap(c, trigX, sysY, capW, dp(26), "LB", pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_L1));
        drawCap(c, trigX + capW + dp(6), sysY, capW, dp(26), "RB", pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_R1));

        // Face buttons & Start/Select on the right half
        float faceAreaX = trigX + trigW + dp(24);
        float faceAreaW = w - faceAreaX - dp(12);
        if (faceAreaW > dp(80)) {
            float btnR = dp(15);
            float fcx = faceAreaX + faceAreaW * 0.42f;
            float fcy = dp(58);
            float spread = dp(26);

            boolean aDown = pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_A);
            boolean bDown = pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_B);
            boolean xDown = pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_X);
            boolean yDown = pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_Y);
            String lblBottom = nintendoSwap ? "B" : "A";
            String lblRight = nintendoSwap ? "A" : "B";
            String lblLeft = nintendoSwap ? "Y" : "X";
            String lblTop = nintendoSwap ? "X" : "Y";

            drawFaceBtn(c, fcx, fcy + spread, btnR, lblBottom, aDown);
            drawFaceBtn(c, fcx + spread, fcy, btnR, lblRight, bDown);
            drawFaceBtn(c, fcx - spread, fcy, btnR, lblLeft, xDown);
            drawFaceBtn(c, fcx, fcy - spread, btnR, lblTop, yDown);

            // Back / Start / L3 / R3 pills along bottom right
            float pillW = Math.min(dp(56), (faceAreaW - dp(8)) / 2f);
            float pillX = faceAreaX + Math.max(0, (faceAreaW - (pillW * 2f + dp(8))) / 2f);
            drawCap(c, pillX, dp(104), pillW, dp(26), "SEL",
                    pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_SELECT)
                            || pressedKeys.contains(KeyEvent.KEYCODE_BACK));
            drawCap(c, pillX + pillW + dp(8), dp(104), pillW, dp(26), "STA",
                    pressedKeys.contains(KeyEvent.KEYCODE_BUTTON_START));
        }
    }

    private void drawStick(Canvas c, float cx, float cy, float r, float x, float y, String tag) {
        // Outer pad
        fillPaint.setColor(LauncherUi.COL_SURFACE_ALT);
        c.drawCircle(cx, cy, r, fillPaint);
        strokePaint.setColor(LauncherUi.COL_BORDER_HI);
        strokePaint.setStrokeWidth(dp(1.2f));
        c.drawCircle(cx, cy, r, strokePaint);

        // Crosshair
        strokePaint.setColor(LauncherUi.COL_BORDER);
        strokePaint.setStrokeWidth(dp(1));
        c.drawLine(cx - r * 0.82f, cy, cx + r * 0.82f, cy, strokePaint);
        c.drawLine(cx, cy - r * 0.82f, cx, cy + r * 0.82f, strokePaint);

        // Deadzone ring (always clearly visible around center dot when > 0%)
        if (deadzone > 0.005f) {
            float dzR = Math.max(dp(7.5f), r * deadzone);
            fillPaint.setColor(LauncherUi.COL_WARN_BG);
            c.drawCircle(cx, cy, dzR, fillPaint);
            strokePaint.setColor(LauncherUi.COL_WARN);
            strokePaint.setStrokeWidth(dp(1.4f));
            c.drawCircle(cx, cy, dzR, strokePaint);
        }

        // Stick dot (clamped inside circle)
        float mag = (float) Math.hypot(x, y);
        float dx = mag > 1f ? x / mag : x;
        float dy = mag > 1f ? y / mag : y;
        boolean outsideDz = mag > deadzone;
        float px = cx + dx * (r - dp(6));
        float py = cy + dy * (r - dp(6));
        fillPaint.setColor(outsideDz ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_TEXT);
        c.drawCircle(px, py, dp(4.2f), fillPaint);

        // Numeric coordinates below
        numPaint.setTextSize(dp(10.5f));
        numPaint.setColor(outsideDz ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_SUBTEXT);
        c.drawText(String.format(Locale.US, "%s %.2f, %.2f", tag, x, y), cx, cy + r + dp(16), numPaint);
    }

    private void drawTrigger(Canvas c, float x, float y, float w, float h, float val, String label) {
        numPaint.setTextSize(dp(11));
        numPaint.setTextAlign(Paint.Align.LEFT);
        numPaint.setColor(val > 0.05f ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_SUBTEXT);
        c.drawText(String.format(Locale.US, "%s  %.0f%%", label, val * 100f), x, y - dp(4), numPaint);
        numPaint.setTextAlign(Paint.Align.CENTER);

        fillPaint.setColor(LauncherUi.COL_SURFACE_ALT);
        rect.set(x, y, x + w, y + h);
        c.drawRoundRect(rect, dp(5), dp(5), fillPaint);
        strokePaint.setColor(LauncherUi.COL_BORDER);
        c.drawRoundRect(rect, dp(5), dp(5), strokePaint);

        if (val > 0.01f) {
            fillPaint.setColor(LauncherUi.COL_GOLD);
            rect.set(x, y, x + Math.max(dp(6), w * val), y + h);
            c.drawRoundRect(rect, dp(5), dp(5), fillPaint);
        }
    }

    private void drawFaceBtn(Canvas c, float cx, float cy, float r, String label, boolean active) {
        fillPaint.setColor(active ? LauncherUi.COL_GOLD : LauncherUi.COL_SURFACE_ALT);
        c.drawCircle(cx, cy, r, fillPaint);
        strokePaint.setColor(active ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_BORDER_HI);
        strokePaint.setStrokeWidth(dp(active ? 1.8f : 1f));
        c.drawCircle(cx, cy, r, strokePaint);

        textPaint.setTextSize(dp(11.5f));
        textPaint.setColor(active ? LauncherUi.COL_ON_GOLD : LauncherUi.COL_TEXT);
        float baseline = cy - (textPaint.descent() + textPaint.ascent()) / 2f;
        c.drawText(label, cx, baseline, textPaint);
    }

    private void drawCap(Canvas c, float x, float y, float w, float h, String label, boolean active) {
        fillPaint.setColor(active ? LauncherUi.COL_GOLD : LauncherUi.COL_SURFACE_ALT);
        rect.set(x, y, x + w, y + h);
        c.drawRoundRect(rect, dp(7), dp(7), fillPaint);
        strokePaint.setColor(active ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_BORDER_HI);
        strokePaint.setStrokeWidth(dp(active ? 1.8f : 1f));
        c.drawRoundRect(rect, dp(7), dp(7), strokePaint);

        textPaint.setTextSize(dp(11));
        textPaint.setColor(active ? LauncherUi.COL_ON_GOLD : LauncherUi.COL_SUBTEXT);
        float baseline = y + h / 2f - (textPaint.descent() + textPaint.ascent()) / 2f;
        c.drawText(label, x + w / 2f, baseline, textPaint);
    }
}
