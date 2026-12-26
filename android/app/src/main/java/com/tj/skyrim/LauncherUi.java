package com.tj.skyrim;

import android.app.AlertDialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

/* Design tokens, geometric vector icons, and gamepad-first console widgets
 * for the Skyrim Fork handheld launcher (Nordic Obsidian & Forged Gold). */
public final class LauncherUi {
    // OLED-tuned Nordic Obsidian & Forged Gold palette (all text >= 4.5:1)
    public static final int COL_BG = Color.rgb(13, 15, 20);           // #0D0F14
    public static final int COL_RAIL = Color.rgb(19, 22, 30);         // #13161E
    public static final int COL_SURFACE = Color.rgb(24, 28, 37);      // #181C25
    public static final int COL_SURFACE_ALT = Color.rgb(31, 37, 50);  // #1F2532
    public static final int COL_SURFACE_HI = Color.rgb(42, 50, 66);   // #2A3242
    public static final int COL_BORDER = Color.rgb(39, 46, 61);       // #272E3D
    public static final int COL_BORDER_HI = Color.rgb(62, 73, 94);    // #3E495E
    public static final int COL_GOLD = Color.rgb(216, 179, 106);      // #D8B36A
    public static final int COL_GOLD_HI = Color.rgb(238, 210, 150);   // #EED296
    public static final int COL_GOLD_DIM = Color.rgb(42, 36, 26);     // #2A241A
    public static final int COL_ON_GOLD = Color.rgb(19, 16, 11);      // #13100B
    public static final int COL_TEXT = Color.rgb(240, 236, 227);      // #F0ECE3
    public static final int COL_SUBTEXT = Color.rgb(160, 169, 187);   // #A0A9BB
    public static final int COL_MUTED = Color.rgb(132, 142, 160);     // #848EA0 (>= 5.0:1 on surface)
    public static final int COL_OK = Color.rgb(122, 214, 140);        // #7AD68C
    public static final int COL_OK_BG = Color.rgb(24, 44, 30);        // #182C1E
    public static final int COL_WARN = Color.rgb(233, 189, 114);      // #E9BD72
    public static final int COL_WARN_BG = Color.rgb(49, 38, 21);      // #312615
    public static final int COL_ERR = Color.rgb(234, 117, 117);       // #EA7575
    public static final int COL_ERR_BG = Color.rgb(50, 26, 29);       // #321A1D
    public static final int COL_INFO = Color.rgb(136, 188, 238);      // #88BCEE
    public static final int COL_INFO_BG = Color.rgb(24, 37, 52);      // #182534

    public static final int ICON_PLAY = 0;
    public static final int ICON_SLIDERS = 1;
    public static final int ICON_LAYERS = 2;
    public static final int ICON_GAMEPAD = 3;
    public static final int ICON_ARCHIVE = 4;
    public static final int ICON_CREST = 5;
    public static final int ICON_BOLT = 6;
    public static final int ICON_TRASH = 7;
    public static final int ICON_FOLDER = 8;
    public static final int ICON_CHECK = 9;
    public static final int ICON_WARN = 10;

    public static int dp(Context ctx, int v) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, v, ctx.getResources().getDisplayMetrics()));
    }

    public static Drawable rounded(Context ctx, int fill, int stroke, int strokeDp, int radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(dp(ctx, radiusDp));
        if (strokeDp > 0) d.setStroke(dp(ctx, strokeDp), stroke);
        return d;
    }

    public static Drawable interactiveBg(Context ctx, int normalFill, int focusFill,
                                         int radiusDp, boolean outlined) {
        StateListDrawable sld = new StateListDrawable();
        sld.addState(new int[]{-android.R.attr.state_enabled},
                rounded(ctx, Color.rgb(28, 32, 41), COL_BORDER, outlined ? 1 : 0, radiusDp));
        sld.addState(new int[]{android.R.attr.state_pressed},
                rounded(ctx, focusFill, COL_GOLD_HI, 2, radiusDp));
        sld.addState(new int[]{android.R.attr.state_focused},
                rounded(ctx, focusFill, COL_GOLD_HI, 2, radiusDp));
        sld.addState(new int[]{},
                rounded(ctx, normalFill, COL_BORDER, outlined ? 1 : 0, radiusDp));
        return sld;
    }

    public static Drawable selectableCardBg(Context ctx, boolean selected) {
        StateListDrawable sld = new StateListDrawable();
        int fill = selected ? COL_GOLD_DIM : COL_SURFACE_ALT;
        int border = selected ? COL_GOLD : COL_BORDER;
        sld.addState(new int[]{android.R.attr.state_pressed},
                rounded(ctx, COL_SURFACE_HI, COL_GOLD_HI, 2, 12));
        sld.addState(new int[]{android.R.attr.state_focused},
                rounded(ctx, selected ? COL_GOLD_DIM : COL_SURFACE_HI, COL_GOLD_HI, 2, 12));
        sld.addState(new int[]{},
                rounded(ctx, fill, border, selected ? 2 : 1, 12));
        return sld;
    }

    public static Drawable pillBg(Context ctx, int fill, int border) {
        return rounded(ctx, fill, border, 1, 999);
    }

    public static TextView text(Context ctx, String s, int sp, int color, boolean bold) {
        TextView t = new TextView(ctx);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    public static TextView numText(Context ctx, String s, int sp, int color, boolean bold) {
        TextView t = text(ctx, s, sp, color, bold);
        t.setFontFeatureSettings("tnum");
        return t;
    }

    public static TextView pill(Context ctx, String label, int textCol, int bgCol, int borderCol) {
        TextView tv = text(ctx, label, 10, textCol, true);
        tv.setFontFeatureSettings("tnum");
        tv.setBackground(pillBg(ctx, bgCol, borderCol));
        tv.setPadding(dp(ctx, 8), dp(ctx, 2), dp(ctx, 8), dp(ctx, 2));
        return tv;
    }

    public static View divider(Context ctx) {
        View d = new View(ctx);
        d.setBackgroundColor(COL_BORDER);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(ctx, 1));
        lp.topMargin = dp(ctx, 5);
        lp.bottomMargin = dp(ctx, 5);
        d.setLayoutParams(lp);
        return d;
    }

    public static LinearLayout panel(Context ctx, LinearLayout parent, String title) {
        if (title != null && !title.isEmpty()) {
            TextView h = text(ctx, title, 13, COL_GOLD, true);
            h.setPadding(dp(ctx, 2), dp(ctx, 16), 0, dp(ctx, 7));
            parent.addView(h);
        }
        LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(rounded(ctx, COL_SURFACE, COL_BORDER, 1, 14));
        box.setPadding(dp(ctx, 16), dp(ctx, 12), dp(ctx, 16), dp(ctx, 12));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(ctx, 6);
        parent.addView(box, lp);
        return box;
    }

    public static Button actionButton(Context ctx, String label, boolean primary) {
        Button b = new Button(ctx);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, primary ? 15 : 13);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setTextColor(primary ? COL_ON_GOLD : COL_TEXT);
        b.setBackground(primary
                ? interactiveBg(ctx, COL_GOLD, COL_GOLD_HI, 12, false)
                : interactiveBg(ctx, COL_SURFACE_ALT, COL_SURFACE_HI, 10, true));
        b.setMinimumHeight(dp(ctx, 48));
        b.setPadding(dp(ctx, 14), dp(ctx, 8), dp(ctx, 14), dp(ctx, 8));
        b.setFocusable(true);
        return b;
    }

    public static Button compactButton(Context ctx, String label, int textColor, boolean enabled) {
        Button b = new Button(ctx);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setTextColor(enabled ? textColor : COL_MUTED);
        b.setBackground(interactiveBg(ctx, COL_SURFACE_ALT, COL_SURFACE_HI, 8, true));
        b.setPadding(dp(ctx, 8), 0, dp(ctx, 8), 0);
        b.setEnabled(enabled);
        b.setFocusable(enabled);
        return b;
    }

    public static void tintSwitch(Switch sw) {
        int[][] states = new int[][]{{android.R.attr.state_checked}, {}};
        sw.setThumbTintList(new ColorStateList(states, new int[]{COL_GOLD_HI, COL_SUBTEXT}));
        sw.setTrackTintList(new ColorStateList(states, new int[]{Color.rgb(112, 92, 54), COL_SURFACE_HI}));
    }

    public static void tintCheckBox(android.widget.CheckBox cb) {
        int[][] states = new int[][]{{-android.R.attr.state_enabled}, {android.R.attr.state_checked}, {}};
        cb.setButtonTintList(new ColorStateList(states, new int[]{COL_MUTED, COL_GOLD, COL_SUBTEXT}));
    }

    public static Switch switchRow(Context ctx, LinearLayout panel, String label, String subtitle,
                                   boolean checked, OnBoolChange cb) {
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(ctx, 50));
        row.setPadding(dp(ctx, 6), dp(ctx, 6), dp(ctx, 6), dp(ctx, 6));
        row.setBackground(interactiveBg(ctx, Color.TRANSPARENT, COL_SURFACE_ALT, 10, false));
        row.setFocusable(true);

        LinearLayout texts = new LinearLayout(ctx);
        texts.setOrientation(LinearLayout.VERTICAL);
        texts.addView(text(ctx, label, 14, COL_TEXT, false));
        if (subtitle != null && !subtitle.isEmpty()) {
            TextView sub = text(ctx, subtitle, 12, COL_SUBTEXT, false);
            sub.setPadding(0, dp(ctx, 1), dp(ctx, 10), 0);
            texts.addView(sub);
        }
        row.addView(texts, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        Switch sw = new Switch(ctx);
        sw.setChecked(checked);
        sw.setFocusable(false);
        tintSwitch(sw);
        sw.setOnCheckedChangeListener((btn, isChecked) -> {
            if (cb != null) cb.onChange(isChecked);
        });
        row.setOnClickListener(v -> sw.setChecked(!sw.isChecked()));
        row.addView(sw);
        panel.addView(row);
        return sw;
    }

    public interface OnBoolChange { void onChange(boolean value); }
    public interface OnIntChange { void onChange(int index); }

    /* Console-grade horizontal "< Value >" selector:
     * D-Pad Left/Right steps values immediately; tap on center opens quick list when > 3 options. */
    public static final class StepperRow {
        public final LinearLayout root;
        private final Context ctx;
        private final TextView valueTv;
        private final TextView leftBtn, rightBtn;
        private final String label;
        private String[] items;
        private int selected;
        private OnIntChange listener;
        private boolean suppress;

        public StepperRow(Context ctx, String label, String subtitle, String[] items, int initial, OnIntChange cb) {
            this.ctx = ctx;
            this.label = label;
            this.items = items != null && items.length > 0 ? items : new String[]{"-"};
            this.selected = Math.max(0, Math.min(initial, this.items.length - 1));
            this.listener = cb;

            root = new LinearLayout(ctx);
            root.setOrientation(LinearLayout.HORIZONTAL);
            root.setGravity(Gravity.CENTER_VERTICAL);
            root.setMinimumHeight(dp(ctx, 50));
            root.setPadding(dp(ctx, 6), dp(ctx, 5), dp(ctx, 6), dp(ctx, 5));
            root.setBackground(interactiveBg(ctx, Color.TRANSPARENT, COL_SURFACE_ALT, 10, false));
            root.setFocusable(true);

            LinearLayout texts = new LinearLayout(ctx);
            texts.setOrientation(LinearLayout.VERTICAL);
            texts.addView(text(ctx, label, 14, COL_TEXT, false));
            if (subtitle != null && !subtitle.isEmpty()) {
                TextView sub = text(ctx, subtitle, 11, COL_SUBTEXT, false);
                sub.setPadding(0, dp(ctx, 1), dp(ctx, 8), 0);
                texts.addView(sub);
            }
            root.addView(texts, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

            LinearLayout ctrl = new LinearLayout(ctx);
            ctrl.setOrientation(LinearLayout.HORIZONTAL);
            ctrl.setGravity(Gravity.CENTER_VERTICAL);
            ctrl.setBackground(rounded(ctx, COL_SURFACE_ALT, COL_BORDER, 1, 10));
            ctrl.setMinimumHeight(dp(ctx, 42));

            leftBtn = text(ctx, "<", 15, COL_GOLD_HI, true);
            leftBtn.setGravity(Gravity.CENTER);
            leftBtn.setMinimumWidth(dp(ctx, 40));
            leftBtn.setMinimumHeight(dp(ctx, 42));
            leftBtn.setOnClickListener(v -> step(-1));
            ctrl.addView(leftBtn);

            valueTv = numText(ctx, this.items[this.selected], 13, COL_TEXT, true);
            valueTv.setGravity(Gravity.CENTER);
            valueTv.setSingleLine(true);
            valueTv.setEllipsize(TextUtils.TruncateAt.END);
            valueTv.setPadding(dp(ctx, 4), 0, dp(ctx, 4), 0);
            valueTv.setOnClickListener(v -> openListOrStep());
            ctrl.addView(valueTv, new LinearLayout.LayoutParams(dp(ctx, 146), ViewGroup.LayoutParams.WRAP_CONTENT));

            rightBtn = text(ctx, ">", 15, COL_GOLD_HI, true);
            rightBtn.setGravity(Gravity.CENTER);
            rightBtn.setMinimumWidth(dp(ctx, 40));
            rightBtn.setMinimumHeight(dp(ctx, 42));
            rightBtn.setOnClickListener(v -> step(1));
            ctrl.addView(rightBtn);

            root.addView(ctrl);
            root.setOnClickListener(v -> openListOrStep());
            root.setOnKeyListener((v, kc, ev) -> {
                if (ev.getAction() != KeyEvent.ACTION_DOWN) return false;
                if (kc == KeyEvent.KEYCODE_DPAD_LEFT) { step(-1); return true; }
                if (kc == KeyEvent.KEYCODE_DPAD_RIGHT) { step(1); return true; }
                return false;
            });
            updateDisplay();
        }

        private void openListOrStep() {
            if (!root.isEnabled() || items.length <= 1) return;
            if (items.length <= 3) {
                step(1);
                return;
            }
            new AlertDialog.Builder(ctx)
                    .setTitle(label)
                    .setSingleChoiceItems(items, selected, (d, which) -> {
                        d.dismiss();
                        setSelected(which, true);
                    })
                    .setNegativeButton("Fechar", null)
                    .show();
        }

        public void step(int delta) {
            if (!root.isEnabled() || items.length <= 1) return;
            int next = (selected + delta + items.length) % items.length;
            setSelected(next, true);
        }

        public void setItems(String[] newItems, int newIndex, boolean notify) {
            this.items = (newItems != null && newItems.length > 0) ? newItems : new String[]{"-"};
            setSelected(newIndex, notify);
        }

        public void setSelected(int idx, boolean notify) {
            int clamped = Math.max(0, Math.min(idx, items.length - 1));
            boolean changed = (clamped != selected);
            selected = clamped;
            updateDisplay();
            if (notify && changed && !suppress && listener != null) {
                listener.onChange(selected);
            }
        }

        public int getSelected() { return selected; }

        public void setEnabled(boolean en) {
            root.setEnabled(en);
            leftBtn.setEnabled(en);
            rightBtn.setEnabled(en);
            valueTv.setTextColor(en ? COL_TEXT : COL_MUTED);
        }

        public void setListener(OnIntChange cb) { this.listener = cb; }

        private void updateDisplay() {
            valueTv.setText(items[selected]);
            int arrowCol = items.length > 1 ? COL_GOLD_HI : COL_MUTED;
            leftBtn.setTextColor(arrowCol);
            rightBtn.setTextColor(arrowCol);
        }
    }

    /* Slider row with live tabular value readout + D-Pad Left/Right support. */
    public static final class SliderRow {
        public final LinearLayout root;
        private final SeekBar bar;
        private final TextView valTv;
        private final int minVal, stepVal;
        private final String suffix;
        private OnIntChange listener;

        public SliderRow(Context ctx, String label, String subtitle, int minVal, int maxVal,
                         int stepVal, int initial, String suffix, OnIntChange cb) {
            this.minVal = minVal;
            this.stepVal = Math.max(1, stepVal);
            this.suffix = suffix != null ? suffix : "";
            this.listener = cb;

            root = new LinearLayout(ctx);
            root.setOrientation(LinearLayout.VERTICAL);
            root.setPadding(dp(ctx, 6), dp(ctx, 6), dp(ctx, 6), dp(ctx, 6));
            root.setBackground(interactiveBg(ctx, Color.TRANSPARENT, COL_SURFACE_ALT, 10, false));
            root.setFocusable(true);

            LinearLayout top = new LinearLayout(ctx);
            top.setOrientation(LinearLayout.HORIZONTAL);
            top.setGravity(Gravity.CENTER_VERTICAL);
            top.addView(text(ctx, label, 14, COL_TEXT, false),
                    new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            valTv = numText(ctx, initial + this.suffix, 13, COL_GOLD_HI, true);
            top.addView(valTv);
            root.addView(top);

            if (subtitle != null && !subtitle.isEmpty()) {
                TextView sub = text(ctx, subtitle, 11, COL_SUBTEXT, false);
                sub.setPadding(0, dp(ctx, 1), 0, dp(ctx, 4));
                root.addView(sub);
            }

            int steps = Math.max(1, (maxVal - minVal) / this.stepVal);
            bar = new SeekBar(ctx);
            bar.setMax(steps);
            bar.setProgress(Math.max(0, Math.min(steps, (initial - minVal) / this.stepVal)));
            bar.setFocusable(false);
            bar.setThumbTintList(ColorStateList.valueOf(COL_GOLD_HI));
            bar.setProgressTintList(ColorStateList.valueOf(COL_GOLD));
            bar.setProgressBackgroundTintList(ColorStateList.valueOf(COL_BORDER_HI));
            bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
                @Override public void onProgressChanged(SeekBar sb, int p, boolean fromUser) {
                    int val = minVal + p * SliderRow.this.stepVal;
                    valTv.setText(val + SliderRow.this.suffix);
                    if (fromUser && listener != null) listener.onChange(val);
                }
                @Override public void onStartTrackingTouch(SeekBar sb) {}
                @Override public void onStopTrackingTouch(SeekBar sb) {}
            });
            root.addView(bar, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            root.setOnKeyListener((v, kc, ev) -> {
                if (ev.getAction() != KeyEvent.ACTION_DOWN) return false;
                if (kc == KeyEvent.KEYCODE_DPAD_LEFT) {
                    int np = Math.max(0, bar.getProgress() - 1);
                    bar.setProgress(np);
                    int val = minVal + np * this.stepVal;
                    valTv.setText(val + this.suffix);
                    if (listener != null) listener.onChange(val);
                    return true;
                }
                if (kc == KeyEvent.KEYCODE_DPAD_RIGHT) {
                    int np = Math.min(bar.getMax(), bar.getProgress() + 1);
                    bar.setProgress(np);
                    int val = minVal + np * this.stepVal;
                    valTv.setText(val + this.suffix);
                    if (listener != null) listener.onChange(val);
                    return true;
                }
                return false;
            });
        }

        public int getValue() {
            return minVal + bar.getProgress() * stepVal;
        }

        public void setValue(int val) {
            int p = Math.max(0, Math.min(bar.getMax(), (val - minVal) / stepVal));
            bar.setProgress(p);
            valTv.setText((minVal + p * stepVal) + suffix);
        }
    }

    /* Segmented proportional bar for storage breakdown (Game / Mods / Saves / Cache). */
    public static final class StorageBarView extends View {
        private long[] values = {1, 0, 0, 0};
        private final int[] colors = {COL_GOLD, COL_INFO, COL_OK, COL_WARN};
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();
        private final float radius;

        public StorageBarView(Context ctx) {
            super(ctx);
            radius = dp(ctx, 5);
        }

        public void setValues(long game, long mods, long saves, long cache) {
            values = new long[]{Math.max(0, game), Math.max(0, mods), Math.max(0, saves), Math.max(0, cache)};
            invalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight();
            if (w <= 0 || h <= 0) return;
            paint.setColor(COL_SURFACE_ALT);
            rect.set(0, 0, w, h);
            c.drawRoundRect(rect, radius, radius, paint);

            long sum = 0;
            for (long v : values) sum += v;
            if (sum <= 0) return;

            float x = 0;
            for (int i = 0; i < values.length; i++) {
                if (values[i] <= 0) continue;
                float seg = Math.max(dp(getContext(), 4), (float) (w * (values[i] / (double) sum)));
                if (x + seg > w) seg = w - x;
                paint.setColor(colors[i]);
                rect.set(x, 0, x + seg, h);
                c.drawRoundRect(rect, radius, radius, paint);
                x += seg + dp(getContext(), 2);
                if (x >= w) break;
            }
        }
    }

    /* Geometric console button cap ("A", "LB/RB", "Start") for the bottom hint bar. */
    public static LinearLayout hintItem(Context ctx, String keyCap, String action) {
        LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.HORIZONTAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(0, 0, dp(ctx, 14), 0);

        TextView cap = numText(ctx, keyCap, 10, COL_GOLD_HI, true);
        cap.setBackground(rounded(ctx, COL_SURFACE_ALT, COL_BORDER_HI, 1, 5));
        cap.setPadding(dp(ctx, 6), dp(ctx, 2), dp(ctx, 6), dp(ctx, 2));
        box.addView(cap);

        TextView lbl = text(ctx, action, 11, COL_SUBTEXT, false);
        lbl.setPadding(dp(ctx, 5), 0, 0, 0);
        box.addView(lbl);
        return box;
    }

    /* Consistent 2dp-stroke geometric Canvas vector icons (zero Unicode/emoji slop). */
    public static Drawable icon(Context ctx, final int id, int sizeDp, final int color) {
        final int sz = dp(ctx, sizeDp);
        final float sw = Math.max(1.5f, dp(ctx, 2) * (sizeDp / 18f));
        return new Drawable() {
            final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
            {
                p.setColor(color);
                p.setStyle(Paint.Style.STROKE);
                p.setStrokeWidth(sw);
                p.setStrokeCap(Paint.Cap.ROUND);
                p.setStrokeJoin(Paint.Join.ROUND);
            }
            @Override public void draw(Canvas c) {
                float s = sz;
                switch (id) {
                case ICON_PLAY: {
                    Path path = new Path();
                    path.moveTo(s * 0.28f, s * 0.18f);
                    path.lineTo(s * 0.82f, s * 0.50f);
                    path.lineTo(s * 0.28f, s * 0.82f);
                    path.close();
                    c.drawPath(path, p);
                    break;
                }
                case ICON_SLIDERS: {
                    float[] ys = {s * 0.25f, s * 0.50f, s * 0.75f};
                    float[] ks = {s * 0.35f, s * 0.68f, s * 0.45f};
                    for (int i = 0; i < 3; i++) {
                        c.drawLine(s * 0.14f, ys[i], s * 0.86f, ys[i], p);
                        p.setStyle(Paint.Style.FILL);
                        c.drawCircle(ks[i], ys[i], sw * 1.15f, p);
                        p.setStyle(Paint.Style.STROKE);
                    }
                    break;
                }
                case ICON_LAYERS: {
                    Path top = new Path();
                    top.moveTo(s * 0.50f, s * 0.16f);
                    top.lineTo(s * 0.86f, s * 0.36f);
                    top.lineTo(s * 0.50f, s * 0.56f);
                    top.lineTo(s * 0.14f, s * 0.36f);
                    top.close();
                    c.drawPath(top, p);
                    c.drawLine(s * 0.14f, s * 0.58f, s * 0.50f, s * 0.78f, p);
                    c.drawLine(s * 0.86f, s * 0.58f, s * 0.50f, s * 0.78f, p);
                    break;
                }
                case ICON_GAMEPAD: {
                    RectF body = new RectF(s * 0.12f, s * 0.28f, s * 0.88f, s * 0.74f);
                    c.drawRoundRect(body, s * 0.22f, s * 0.22f, p);
                    c.drawLine(s * 0.26f, s * 0.51f, s * 0.42f, s * 0.51f, p);
                    c.drawLine(s * 0.34f, s * 0.43f, s * 0.34f, s * 0.59f, p);
                    p.setStyle(Paint.Style.FILL);
                    c.drawCircle(s * 0.64f, s * 0.56f, sw * 0.85f, p);
                    c.drawCircle(s * 0.74f, s * 0.46f, sw * 0.85f, p);
                    p.setStyle(Paint.Style.STROKE);
                    break;
                }
                case ICON_ARCHIVE: {
                    RectF box = new RectF(s * 0.16f, s * 0.18f, s * 0.84f, s * 0.82f);
                    c.drawRoundRect(box, s * 0.12f, s * 0.12f, p);
                    c.drawLine(s * 0.16f, s * 0.40f, s * 0.84f, s * 0.40f, p);
                    c.drawLine(s * 0.38f, s * 0.58f, s * 0.62f, s * 0.58f, p);
                    break;
                }
                case ICON_CREST: {
                    // Geometric Nordic diamond crest
                    Path outer = new Path();
                    outer.moveTo(s * 0.50f, s * 0.08f);
                    outer.lineTo(s * 0.84f, s * 0.50f);
                    outer.lineTo(s * 0.50f, s * 0.92f);
                    outer.lineTo(s * 0.16f, s * 0.50f);
                    outer.close();
                    c.drawPath(outer, p);
                    c.drawLine(s * 0.50f, s * 0.24f, s * 0.50f, s * 0.76f, p);
                    c.drawLine(s * 0.34f, s * 0.50f, s * 0.66f, s * 0.50f, p);
                    break;
                }
                case ICON_BOLT: {
                    Path b = new Path();
                    b.moveTo(s * 0.56f, s * 0.12f);
                    b.lineTo(s * 0.24f, s * 0.54f);
                    b.lineTo(s * 0.50f, s * 0.54f);
                    b.lineTo(s * 0.44f, s * 0.88f);
                    b.lineTo(s * 0.76f, s * 0.46f);
                    b.lineTo(s * 0.50f, s * 0.46f);
                    b.close();
                    c.drawPath(b, p);
                    break;
                }
                default: {
                    c.drawCircle(s * 0.5f, s * 0.5f, s * 0.32f, p);
                    break;
                }
                }
            }
            @Override public int getIntrinsicWidth() { return sz; }
            @Override public int getIntrinsicHeight() { return sz; }
            @Override public void setAlpha(int a) { p.setAlpha(a); }
            @Override public void setColorFilter(ColorFilter cf) { p.setColorFilter(cf); }
            @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
        };
    }
}
