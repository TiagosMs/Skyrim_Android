package com.tj.skyrim;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Point;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/* Tabbed landscape launcher for Skyrim (2011) on Android:
 * Left navigation rail (Play, Graphics, Mods, Controls) with full physical
 * gamepad navigation (LB/RB tabs, D-Pad/Stick focus, A select, Start play),
 * PE32 DRM-free copy support, TES4 mod manager & .zip importer, FPS HUD
 * settings, and live controller diagnostics. */
public class LauncherActivity extends Activity implements InputManager.InputDeviceListener {
    private static final int REQ_FOLDER = 1, REQ_PERM = 2, REQ_MOD = 3, REQ_MOD_FOLDER = 4,
            REQ_DRIVER_IMPORT = 5, REQ_DRIVER_EXPORT = 6;

    // Nordic Obsidian & Parchment Gold palette (all text >= 4.5:1 contrast)
    private static final int COL_BG = Color.rgb(17, 19, 23);          // #111317
    private static final int COL_RAIL = Color.rgb(23, 26, 33);        // #171A21
    private static final int COL_SURFACE = Color.rgb(26, 30, 38);     // #1A1E26
    private static final int COL_SURFACE_HI = Color.rgb(37, 43, 54);  // #252B36
    private static final int COL_BORDER = Color.rgb(42, 48, 60);      // #2A303C
    private static final int COL_GOLD = Color.rgb(212, 175, 106);     // #D4AF6A
    private static final int COL_GOLD_HI = Color.rgb(232, 197, 130);  // #E8C582
    private static final int COL_ON_GOLD = Color.rgb(19, 17, 14);     // #13110E
    private static final int COL_TEXT = Color.rgb(237, 232, 220);     // #EDE8DC
    private static final int COL_SUBTEXT = Color.rgb(157, 165, 180);  // #9DA5B4
    private static final int COL_OK = Color.rgb(126, 211, 137);       // #7ED389
    private static final int COL_WARN = Color.rgb(229, 192, 123);     // #E5C07B
    private static final int COL_ERR = Color.rgb(229, 115, 115);      // #E57373

    private static final int TAB_PLAY = 0, TAB_GRAPHICS = 1, TAB_MODS = 2, TAB_CONTROLS = 3;
    private static final String[] TAB_NAMES = {"Jogar", "Gráficos", "Mods", "Controles"};

    private static final String[] PRESETS = {"Baixo", "Médio", "Alto", "Ultra"};
    private static final String[] PRESET_FILES = {"low.ini", "medium.ini", "high.ini", "VeryHigh.ini"};
    private static final int[] MODE_HEIGHTS = {1080, 900, 720, 648, 576, 540, 480, 432, 360, 288, 270, 216, 180, 144, 108};
    private static final String[] ASPECTS = {"16:9", "16:10", "4:3", "21:9", "Tela cheia"};
    private static final int[][] ASPECT_V = {{16, 9}, {16, 10}, {4, 3}, {21, 9}, {0, 0}};
    private static final String[] AA = {"Desligado", "2x", "4x", "8x"};
    private static final int[] AA_V = {1, 2, 4, 8};
    private static final String[] ANISO = {"Desligado", "2x", "4x", "8x", "16x"};
    private static final int[] ANISO_V = {1, 2, 4, 8, 16};
    private static final String[] TEXQ = {"Baixa", "Média", "Alta"};
    private static final int[] TEXQ_V = {2, 1, 0};
    private static final String[] SHADOW = {"Desligadas", "Baixa", "Média", "Alta", "Ultra"};
    private static final int[] SHADOW_V = {0, 512, 1024, 2048, 4096};
    private static final String[] DECALS = {"Nenhum", "Baixo", "Médio", "Alto"};
    private static final int[] DECALS_V = {0, 100, 250, 1000};
    private static final String[] BLUR = {"Baixo", "Médio", "Alto"};
    private static final String[] FADE = {"Curto", "Médio", "Longo", "Muito longo"};
    private static final String[] FADE_V = {"2.5", "4.5", "6.5", "9.0"};
    private static final String[] FPS_MODES = {"Desligado", "FPS", "FPS + Frametime", "DXVK Completo"};
    private static final String[] FPS_CORNERS = {"Topo direita", "Topo esquerda", "Base direita", "Base esquerda"};
    private static final String[] FPS_LIMITS = {"Sem limite", "24 FPS", "30 FPS", "40 FPS", "45 FPS", "50 FPS", "60 FPS"};
    private static final int[] FPS_LIMIT_V = {0, 24, 30, 40, 45, 50, 60};
    private static final String[] DEADZONES = {"0%", "5%", "10%", "15%", "20%", "25%"};
    private static final int[] DEADZONE_V = {0, 5, 10, 15, 20, 25};

    private SharedPreferences prefs;
    private InputManager inputManager;
    private int currentTab = TAB_PLAY;
    private boolean pendingPick, pendingPlay, pendingModImport, pendingModFolderImport;
    private boolean importingMod;
    private boolean askedAllFiles;
    private boolean folderReady;
    private String detectedExeNote = "";

    private final Map<String, Spinner> spinners = new LinkedHashMap<>();
    private final Map<String, Switch> switches = new LinkedHashMap<>();
    private final LinearLayout[] tabButtons = new LinearLayout[4];
    private final TextView[] tabLabels = new TextView[4];
    private final TextView[] tabBadges = new TextView[4];
    private final View[] tabPages = new View[4];

    private Button playButton;
    private TextView folderText, folderStatus, summaryText, diagText;
    private Spinner driverSpinner;
    private TextView driverGpuText, driverMetaText, driverAlertText;
    private Button importDriverBtn, exportDriverBtn, deleteDriverBtn;
    private List<DriverManager.DriverInfo> drivers = new ArrayList<>();
    private boolean updatingDriverSpinner, busyDriver;
    private TextView modsSummaryText, modsAlertText;
    private LinearLayout modPackagesContainer, modsListContainer;
    private Button importModBtn, importModFolderBtn, disableHighResBtn;
    private TextView padStatusText, padLiveText;
    private List<ModManager.ModPackage> modPackages = new ArrayList<>();
    private List<ModManager.Plugin> plugins = new ArrayList<>();

    private int[] screen() {
        Point sz = new Point();
        getWindowManager().getDefaultDisplay().getRealSize(sz);
        return new int[]{Math.max(sz.x, sz.y), Math.min(sz.x, sz.y)};
    }

    private int[][] modes(int aspect) {
        int[] s = screen();
        int w = s[0], h = s[1];
        int an = ASPECT_V[aspect][0], ad = ASPECT_V[aspect][1];
        if (an == 0) { an = w; ad = h; }
        int top = (int) Math.min(h, (long) w * ad / an);
        ArrayList<int[]> l = new ArrayList<>();
        l.add(new int[]{(int) ((long) top * an / ad) & ~1, top});
        for (int mh : MODE_HEIGHTS)
            if (mh < top) l.add(new int[]{(int) ((long) mh * an / ad) & ~1, mh});
        return l.toArray(new int[0][]);
    }

    private static String[] modeNames(int[][] m) {
        String[] r = new String[m.length];
        for (int i = 0; i < m.length; i++) r[i] = m[i][0] + " x " + m[i][1];
        return r;
    }

    private int defaultMode(int[][] m) {
        for (int i = 0; i < m.length; i++) if (m[i][1] <= 540) return i;
        return m.length - 1;
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        prefs = getSharedPreferences("launcher", MODE_PRIVATE);
        inputManager = (InputManager) getSystemService(Context.INPUT_SERVICE);
        buildUi();
        selectTab(TAB_PLAY, false);
        refreshAll();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (inputManager != null) inputManager.registerInputDeviceListener(this, null);
        refreshAll();
    }

    @Override
    protected void onPause() {
        if (inputManager != null) inputManager.unregisterInputDeviceListener(this);
        super.onPause();
    }

    @Override public void onInputDeviceAdded(int id) { refreshControllers(); }
    @Override public void onInputDeviceRemoved(int id) { refreshControllers(); }
    @Override public void onInputDeviceChanged(int id) { refreshControllers(); }

    // ---- Full physical gamepad navigation across the launcher ----
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int kc = e.getKeyCode();
        if (isGamepadEvent(e)) {
            if (e.getAction() == KeyEvent.ACTION_DOWN) {
                updateLivePad("Botão: " + keyLabel(kc));
                if (kc == KeyEvent.KEYCODE_BUTTON_L1) {
                    selectTab((currentTab + 3) % 4, true);
                    return true;
                }
                if (kc == KeyEvent.KEYCODE_BUTTON_R1) {
                    selectTab((currentTab + 1) % 4, true);
                    return true;
                }
                if (kc == KeyEvent.KEYCODE_BUTTON_START && folderReady) {
                    play();
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(e);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if ((ev.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                && ev.getAction() == MotionEvent.ACTION_MOVE) {
            float lx = ev.getAxisValue(MotionEvent.AXIS_X);
            float ly = ev.getAxisValue(MotionEvent.AXIS_Y);
            float rx = ev.getAxisValue(MotionEvent.AXIS_Z);
            float ry = ev.getAxisValue(MotionEvent.AXIS_RZ);
            float lt = Math.max(ev.getAxisValue(MotionEvent.AXIS_LTRIGGER), ev.getAxisValue(MotionEvent.AXIS_BRAKE));
            float rt = Math.max(ev.getAxisValue(MotionEvent.AXIS_RTRIGGER), ev.getAxisValue(MotionEvent.AXIS_GAS));
            if (Math.abs(lx) > 0.2f || Math.abs(ly) > 0.2f || Math.abs(rx) > 0.2f
                    || Math.abs(ry) > 0.2f || lt > 0.1f || rt > 0.1f) {
                updateLivePad(String.format(Locale.US,
                        "Esq (%.2f, %.2f)  Dir (%.2f, %.2f)  LT %.0f%%  RT %.0f%%",
                        lx, ly, rx, ry, lt * 100f, rt * 100f));
            }
        }
        return super.dispatchGenericMotionEvent(ev);
    }

    private static boolean isGamepadEvent(KeyEvent e) {
        int src = e.getSource();
        return (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || KeyEvent.isGamepadButton(e.getKeyCode());
    }

    private static String keyLabel(int kc) {
        String s = KeyEvent.keyCodeToString(kc);
        return s.startsWith("KEYCODE_") ? s.substring(8) : s;
    }

    private void updateLivePad(String msg) {
        if (padLiveText != null) {
            padLiveText.setText("Última entrada: " + msg);
            padLiveText.setTextColor(COL_GOLD_HI);
        }
    }

    // ---- Drawing & styling helpers (zero dependencies, crisp focus rings) ----
    private int dp(int v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private Drawable rounded(int fill, int stroke, int strokeDp, int radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(dp(radiusDp));
        if (strokeDp > 0) d.setStroke(dp(strokeDp), stroke);
        return d;
    }

    private Drawable interactiveBg(int normalFill, int pressedFill, int radiusDp, boolean outlined) {
        StateListDrawable sld = new StateListDrawable();
        sld.addState(new int[]{-android.R.attr.state_enabled},
                rounded(Color.rgb(34, 38, 46), COL_BORDER, outlined ? 1 : 0, radiusDp));
        sld.addState(new int[]{android.R.attr.state_pressed},
                rounded(pressedFill, COL_GOLD_HI, 2, radiusDp));
        sld.addState(new int[]{android.R.attr.state_focused},
                rounded(pressedFill, COL_GOLD_HI, 2, radiusDp));
        sld.addState(new int[]{},
                rounded(normalFill, COL_BORDER, outlined ? 1 : 0, radiusDp));
        return sld;
    }

    private Drawable pillBg(int fill, int border) {
        return rounded(fill, border, 1, 999);
    }

    // Minimal 2dp-stroke geometric icon drawn on Canvas (consistent stroke, zero emojis)
    private Drawable tabIcon(int tabIdx, int color) {
        final int sz = dp(18);
        final float sw = dp(2);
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
                if (tabIdx == TAB_PLAY) {
                    Path path = new Path();
                    path.moveTo(s * 0.28f, s * 0.18f);
                    path.lineTo(s * 0.82f, s * 0.50f);
                    path.lineTo(s * 0.28f, s * 0.82f);
                    path.close();
                    c.drawPath(path, p);
                } else if (tabIdx == TAB_GRAPHICS) {
                    float[] ys = {s * 0.25f, s * 0.50f, s * 0.75f};
                    float[] ks = {s * 0.35f, s * 0.68f, s * 0.45f};
                    for (int i = 0; i < 3; i++) {
                        c.drawLine(s * 0.14f, ys[i], s * 0.86f, ys[i], p);
                        p.setStyle(Paint.Style.FILL);
                        c.drawCircle(ks[i], ys[i], sw * 1.15f, p);
                        p.setStyle(Paint.Style.STROKE);
                    }
                } else if (tabIdx == TAB_MODS) {
                    Path top = new Path();
                    top.moveTo(s * 0.50f, s * 0.16f);
                    top.lineTo(s * 0.86f, s * 0.36f);
                    top.lineTo(s * 0.50f, s * 0.56f);
                    top.lineTo(s * 0.14f, s * 0.36f);
                    top.close();
                    c.drawPath(top, p);
                    c.drawLine(s * 0.14f, s * 0.58f, s * 0.50f, s * 0.78f, p);
                    c.drawLine(s * 0.86f, s * 0.58f, s * 0.50f, s * 0.78f, p);
                } else {
                    RectF body = new RectF(s * 0.12f, s * 0.28f, s * 0.88f, s * 0.74f);
                    c.drawRoundRect(body, s * 0.22f, s * 0.22f, p);
                    c.drawLine(s * 0.26f, s * 0.51f, s * 0.42f, s * 0.51f, p);
                    c.drawLine(s * 0.34f, s * 0.43f, s * 0.34f, s * 0.59f, p);
                    p.setStyle(Paint.Style.FILL);
                    c.drawCircle(s * 0.64f, s * 0.56f, sw * 0.85f, p);
                    c.drawCircle(s * 0.74f, s * 0.46f, sw * 0.85f, p);
                    p.setStyle(Paint.Style.STROKE);
                }
            }
            @Override public int getIntrinsicWidth() { return sz; }
            @Override public int getIntrinsicHeight() { return sz; }
            @Override public void setAlpha(int a) { p.setAlpha(a); }
            @Override public void setColorFilter(ColorFilter cf) { p.setColorFilter(cf); }
            @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
        };
    }

    private TextView makeText(String s, int sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private LinearLayout makePanel(LinearLayout parent, String title) {
        if (title != null) {
            TextView h = makeText(title, 14, COL_GOLD, true);
            h.setPadding(dp(2), dp(14), 0, dp(6));
            parent.addView(h);
        }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(rounded(COL_SURFACE, COL_BORDER, 1, 14));
        box.setPadding(dp(16), dp(12), dp(16), dp(12));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);
        parent.addView(box, lp);
        return box;
    }

    private View makeDivider() {
        View d = new View(this);
        d.setBackgroundColor(COL_BORDER);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
        lp.topMargin = dp(4);
        lp.bottomMargin = dp(4);
        d.setLayoutParams(lp);
        return d;
    }

    private Button makeActionButton(String label, boolean primary) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, primary ? 15 : 13);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setTextColor(primary ? COL_ON_GOLD : COL_TEXT);
        b.setBackground(primary
                ? interactiveBg(COL_GOLD, COL_GOLD_HI, 12, false)
                : interactiveBg(COL_SURFACE_HI, Color.rgb(52, 60, 74), 10, true));
        b.setMinimumHeight(dp(48));
        b.setPadding(dp(14), dp(8), dp(14), dp(8));
        b.setFocusable(true);
        return b;
    }

    private Spinner addSpinnerRow(LinearLayout panel, String key, String label, String[] items, int def) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(48));
        TextView t = makeText(label, 14, COL_TEXT, false);
        row.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        Spinner s = new Spinner(this);
        s.setBackground(interactiveBg(COL_SURFACE_HI, Color.rgb(48, 56, 70), 8, true));
        s.setPadding(dp(10), dp(6), dp(10), dp(6));
        s.setMinimumHeight(dp(42));
        s.setFocusable(true);
        ArrayAdapter<String> a = new ArrayAdapter<String>(this, android.R.layout.simple_spinner_item, items) {
            @Override public View getView(int pos, View cv, ViewGroup p) {
                TextView tv = (TextView) super.getView(pos, cv, p);
                tv.setTextColor(COL_TEXT);
                tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
                return tv;
            }
            @Override public View getDropDownView(int pos, View cv, ViewGroup p) {
                TextView tv = (TextView) super.getDropDownView(pos, cv, p);
                tv.setTextColor(COL_TEXT);
                tv.setBackgroundColor(COL_SURFACE_HI);
                tv.setPadding(dp(14), dp(12), dp(14), dp(12));
                tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
                return tv;
            }
        };
        s.setAdapter(a);
        s.setSelection(Math.min(prefs.getInt(key, def), items.length - 1));
        row.addView(s, new LinearLayout.LayoutParams(dp(190), ViewGroup.LayoutParams.WRAP_CONTENT));
        panel.addView(row);
        spinners.put(key, s);
        return s;
    }

    private Switch addSwitchRow(LinearLayout panel, String key, String label, String subtitle, boolean def) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(48));
        row.setPadding(dp(4), dp(4), dp(4), dp(4));
        row.setBackground(interactiveBg(Color.TRANSPARENT, COL_SURFACE_HI, 8, false));
        row.setFocusable(true);

        LinearLayout texts = new LinearLayout(this);
        texts.setOrientation(LinearLayout.VERTICAL);
        texts.addView(makeText(label, 14, COL_TEXT, false));
        if (subtitle != null && !subtitle.isEmpty()) {
            texts.addView(makeText(subtitle, 12, COL_SUBTEXT, false));
        }
        row.addView(texts, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        Switch sw = new Switch(this);
        sw.setChecked(prefs.getBoolean(key, def));
        sw.setFocusable(false);
        row.setOnClickListener(v -> sw.setChecked(!sw.isChecked()));
        row.addView(sw);
        panel.addView(row);
        switches.put(key, sw);
        return sw;
    }

    // ---- Main UI scaffold: Left Navigation Rail + Right Scrollable Content ----
    private void buildUi() {
        LinearLayout shell = new LinearLayout(this);
        shell.setOrientation(LinearLayout.HORIZONTAL);
        shell.setBackgroundColor(COL_BG);
        if (Build.VERSION.SDK_INT >= 20) {
            shell.setOnApplyWindowInsetsListener((v, insets) -> {
                v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                        insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
                return insets;
            });
        }

        // Left navigation rail
        LinearLayout rail = new LinearLayout(this);
        rail.setOrientation(LinearLayout.VERTICAL);
        rail.setBackgroundColor(COL_RAIL);
        rail.setPadding(dp(12), dp(14), dp(12), dp(14));
        LinearLayout.LayoutParams railLp = new LinearLayout.LayoutParams(dp(196), ViewGroup.LayoutParams.MATCH_PARENT);
        shell.addView(rail, railLp);

        // Brand block
        TextView brand = makeText("Skyrim", 20, COL_TEXT, true);
        brand.setPadding(dp(8), 0, dp(8), 0);
        rail.addView(brand);
        TextView sub = makeText("1.9.32 · Fork Pessoal", 11, COL_SUBTEXT, false);
        sub.setPadding(dp(8), dp(1), dp(8), dp(14));
        rail.addView(sub);

        // Tab buttons
        for (int i = 0; i < 4; i++) {
            final int idx = i;
            LinearLayout btn = new LinearLayout(this);
            btn.setOrientation(LinearLayout.HORIZONTAL);
            btn.setGravity(Gravity.CENTER_VERTICAL);
            btn.setMinimumHeight(dp(48));
            btn.setPadding(dp(12), dp(8), dp(10), dp(8));
            btn.setFocusable(true);
            btn.setOnClickListener(v -> selectTab(idx, false));

            TextView lbl = makeText(TAB_NAMES[i], 14, COL_TEXT, true);
            lbl.setCompoundDrawablePadding(dp(10));
            lbl.setCompoundDrawablesWithIntrinsicBounds(tabIcon(i, COL_SUBTEXT), null, null, null);
            btn.addView(lbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

            TextView badge = makeText("", 11, COL_SUBTEXT, true);
            badge.setPadding(dp(7), dp(2), dp(7), dp(2));
            badge.setVisibility(View.GONE);
            btn.addView(badge);

            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            blp.bottomMargin = dp(4);
            rail.addView(btn, blp);
            tabButtons[i] = btn;
            tabLabels[i] = lbl;
            tabBadges[i] = badge;
        }

        // Push CTA to bottom
        rail.addView(new View(this), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        TextView hint = makeText("LB / RB: abas  ·  Start: jogar", 11, COL_SUBTEXT, false);
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(dp(4), dp(4), dp(4), dp(8));
        rail.addView(hint);

        playButton = makeActionButton("Jogar", true);
        playButton.setMinimumHeight(dp(50));
        playButton.setOnClickListener(v -> play());
        rail.addView(playButton, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // 1dp vertical separator between rail and content
        View sep = new View(this);
        sep.setBackgroundColor(COL_BORDER);
        shell.addView(sep, new LinearLayout.LayoutParams(dp(1), ViewGroup.LayoutParams.MATCH_PARENT));

        // Right content frame holding the 4 tab pages
        FrameLayout content = new FrameLayout(this);
        shell.addView(content, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));

        tabPages[TAB_PLAY] = buildPlayTab();
        tabPages[TAB_GRAPHICS] = buildGraphicsTab();
        tabPages[TAB_MODS] = buildModsTab();
        tabPages[TAB_CONTROLS] = buildControlsTab();
        for (View page : tabPages) {
            content.addView(page, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }
        setContentView(shell);
    }

    private ScrollView wrapScroll(LinearLayout root) {
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(22), dp(14), dp(22), dp(24));
        ScrollView sv = new ScrollView(this);
        sv.addView(root, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return sv;
    }

    private View buildPlayTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(makeText("Iniciar Skyrim", 20, COL_TEXT, true));

        LinearLayout folderPanel = makePanel(root, "Pasta do jogo");
        folderStatus = makeText("", 14, COL_OK, true);
        folderPanel.addView(folderStatus);
        folderText = makeText("", 12, COL_SUBTEXT, false);
        folderText.setPadding(0, dp(4), 0, dp(10));
        folderPanel.addView(folderText);

        Button pick = makeActionButton("Escolher pasta do Skyrim", false);
        pick.setOnClickListener(v -> {
            if (hasStorage()) openPicker();
            else { pendingPick = true; requestStorage(); }
        });
        folderPanel.addView(pick, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout summaryPanel = makePanel(root, "Resumo da sessão");
        summaryText = makeText("", 13, COL_TEXT, false);
        summaryText.setLineSpacing(dp(3), 1.0f);
        summaryPanel.addView(summaryText);

        LinearLayout diagPanel = makePanel(root, "Verificação do ambiente");
        diagText = makeText("", 12, COL_SUBTEXT, false);
        diagText.setLineSpacing(dp(3), 1.0f);
        diagPanel.addView(diagText);

        return wrapScroll(root);
    }

    private View buildGraphicsTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(makeText("Gráficos e desempenho", 20, COL_TEXT, true));

        LinearLayout displayPanel = makePanel(root, "Tela e desempenho");
        Spinner preset = addSpinnerRow(displayPanel, "preset", "Predefinição", PRESETS, 0);
        Spinner aspect = addSpinnerRow(displayPanel, "aspect", "Proporção", ASPECTS, 0);
        int[][] m = modes(aspect.getSelectedItemPosition());
        Spinner res = addSpinnerRow(displayPanel, "res", "Resolução", modeNames(m), defaultMode(m));
        aspect.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            boolean first = true;
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (first) { first = false; return; }
                int oldIdx = Math.max(0, res.getSelectedItemPosition());
                int[][] prevModes = modes(prefs.getInt("aspectShown", 0));
                int oldH = prevModes[Math.min(oldIdx, prevModes.length - 1)][1];
                int[][] nm = modes(pos);
                ArrayAdapter<String> a = new ArrayAdapter<String>(LauncherActivity.this,
                        android.R.layout.simple_spinner_item, modeNames(nm)) {
                    @Override public View getView(int p2, View cv, ViewGroup pr) {
                        TextView tv = (TextView) super.getView(p2, cv, pr);
                        tv.setTextColor(COL_TEXT);
                        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
                        return tv;
                    }
                    @Override public View getDropDownView(int p2, View cv, ViewGroup pr) {
                        TextView tv = (TextView) super.getDropDownView(p2, cv, pr);
                        tv.setTextColor(COL_TEXT);
                        tv.setBackgroundColor(COL_SURFACE_HI);
                        tv.setPadding(dp(14), dp(12), dp(14), dp(12));
                        return tv;
                    }
                };
                res.setAdapter(a);
                int pick = defaultMode(nm);
                for (int i = 0; i < nm.length; i++) if (nm[i][1] == oldH) pick = i;
                res.setSelection(pick);
                prefs.edit().putInt("aspectShown", pos).apply();
                refreshSummary();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        prefs.edit().putInt("aspectShown", aspect.getSelectedItemPosition()).apply();
        addSpinnerRow(displayPanel, "fps_limit", "Limite de FPS", FPS_LIMITS, 6);
        addSwitchRow(displayPanel, "vsync", "Sincronização vertical (VSync)", "Evita cortes na imagem", true);
        addSwitchRow(displayPanel, "fxaa", "FXAA", "Suavização leve pós-processada", false);
        addSwitchRow(displayPanel, "perf_60fps", "Perfil 60 FPS Mobile (SD865)",
                "Otimiza grama, árvores, reflexos d'água, partículas e cache de áudio para 60 FPS estáveis", true);

        LinearLayout driverPanel = makePanel(root, "Driver Vulkan (Adreno / Turnip)");
        driverGpuText = makeText("GPU: Driver do sistema (inicie o jogo uma vez para detectar)", 13, COL_TEXT, true);
        driverPanel.addView(driverGpuText);

        LinearLayout drvRow = new LinearLayout(this);
        drvRow.setOrientation(LinearLayout.HORIZONTAL);
        drvRow.setGravity(Gravity.CENTER_VERTICAL);
        drvRow.setPadding(0, dp(8), 0, dp(4));
        TextView drvLbl = makeText("Driver ativo", 14, COL_TEXT, false);
        drvRow.addView(drvLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        driverSpinner = new Spinner(this);
        driverSpinner.setFocusable(true);
        driverSpinner.setMinimumHeight(dp(44));
        driverSpinner.setBackground(interactiveBg(COL_SURFACE_HI, Color.rgb(48, 56, 70), 8, true));
        driverSpinner.setPadding(dp(10), dp(4), dp(10), dp(4));
        driverSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (updatingDriverSpinner) return;
                String chosenId = (pos > 0 && pos - 1 < drivers.size()) ? drivers.get(pos - 1).id : "";
                prefs.edit().putString("vulkan_driver", chosenId).apply();
                updateDriverSelectionDetails();
                refreshSummary();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        drvRow.addView(driverSpinner, new LinearLayout.LayoutParams(dp(240), ViewGroup.LayoutParams.WRAP_CONTENT));
        driverPanel.addView(drvRow);

        driverMetaText = makeText("Usa o driver Vulkan padrão do Android. Importe um pacote Turnip (.zip) para Snapdragon.",
                11, COL_SUBTEXT, false);
        driverMetaText.setPadding(0, dp(2), 0, dp(6));
        driverPanel.addView(driverMetaText);

        driverAlertText = makeText("", 12, COL_OK, false);
        driverAlertText.setPadding(0, dp(2), 0, dp(6));
        driverAlertText.setVisibility(View.GONE);
        driverPanel.addView(driverAlertText);

        LinearLayout drvActions = new LinearLayout(this);
        drvActions.setOrientation(LinearLayout.HORIZONTAL);
        drvActions.setPadding(0, dp(4), 0, dp(8));

        importDriverBtn = makeActionButton("Importar Turnip (.zip/.so)", true);
        importDriverBtn.setOnClickListener(v -> {
            if (busyDriver) return;
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, REQ_DRIVER_IMPORT);
        });
        LinearLayout.LayoutParams dlp1 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dlp1.rightMargin = dp(8);
        drvActions.addView(importDriverBtn, dlp1);

        exportDriverBtn = makeActionButton("Exportar (.zip)", false);
        exportDriverBtn.setOnClickListener(v -> {
            DriverManager.DriverInfo cur = selectedDriver();
            if (busyDriver || cur == null) return;
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/zip");
            i.putExtra(Intent.EXTRA_TITLE, cur.id + ".zip");
            startActivityForResult(i, REQ_DRIVER_EXPORT);
        });
        LinearLayout.LayoutParams dlp2 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dlp2.rightMargin = dp(8);
        drvActions.addView(exportDriverBtn, dlp2);

        deleteDriverBtn = makeActionButton("Remover", false);
        deleteDriverBtn.setTextColor(COL_ERR);
        deleteDriverBtn.setOnClickListener(v -> {
            DriverManager.DriverInfo cur = selectedDriver();
            if (busyDriver || cur == null) return;
            new AlertDialog.Builder(this)
                    .setTitle("Remover driver")
                    .setMessage("Remover '" + cur.name + "' do port?")
                    .setNegativeButton("Cancelar", null)
                    .setPositiveButton("Remover", (d, w) -> {
                        DriverManager.deleteDriver(this, cur.id);
                        prefs.edit().putString("vulkan_driver", "").apply();
                        driverAlertText.setText("Driver removido: " + cur.name);
                        driverAlertText.setTextColor(COL_SUBTEXT);
                        driverAlertText.setVisibility(View.VISIBLE);
                        refreshDrivers();
                        refreshSummary();
                    }).show();
        });
        drvActions.addView(deleteDriverBtn);
        driverPanel.addView(drvActions);

        addSwitchRow(driverPanel, "gpu_turbo", "Performance Hint Adreno (ADPF)",
                "Usa Android Performance Hint + clock dinâmico KGSL (evita trava em 305 MHz)", true);

        LinearLayout hudPanel = makePanel(root, "Contador de FPS");
        addSpinnerRow(hudPanel, "fps_mode", "Exibição na tela", FPS_MODES, 1);
        addSpinnerRow(hudPanel, "fps_corner", "Posição do contador", FPS_CORNERS, 0);

        LinearLayout qualityPanel = makePanel(root, "Qualidade visual");
        addSpinnerRow(qualityPanel, "aa", "Antialiasing (MSAA)", AA, 0);
        addSpinnerRow(qualityPanel, "aniso", "Filtro anisotrópico", ANISO, 0);
        addSpinnerRow(qualityPanel, "texq", "Qualidade de texturas", TEXQ, 1);
        addSpinnerRow(qualityPanel, "shadow", "Detalhe de sombras", SHADOW, 1);
        addSpinnerRow(qualityPanel, "decals", "Quantidade de decals", DECALS, 0);
        addSpinnerRow(qualityPanel, "blur", "Radial blur", BLUR, 0);
        addSpinnerRow(qualityPanel, "fade", "Distância de fade", FADE, 0);

        preset.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            boolean first = true;
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (first) { first = false; return; }
                applyPreset(pos);
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });

        return wrapScroll(root);
    }

    private View buildModsTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(makeText("Mods e ordem de carga", 20, COL_TEXT, true));

        LinearLayout headPanel = makePanel(root, "Gerenciador de plugins (.esm / .esp)");
        modsSummaryText = makeText("Escolha a pasta do jogo para carregar os plugins.", 13, COL_TEXT, false);
        headPanel.addView(modsSummaryText);
        modsAlertText = makeText("", 12, COL_WARN, false);
        modsAlertText.setPadding(0, dp(4), 0, dp(8));
        modsAlertText.setVisibility(View.GONE);
        headPanel.addView(modsAlertText);

        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setPadding(0, dp(8), 0, 0);

        importModBtn = makeActionButton("Importar .zip/.esp", true);
        importModBtn.setOnClickListener(v -> {
            if (importingMod) return;
            if (!hasStorage()) { pendingModImport = true; requestStorage(); return; }
            openModPicker();
        });
        LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp1.rightMargin = dp(8);
        actions.addView(importModBtn, lp1);

        importModFolderBtn = makeActionButton("Importar Pasta", false);
        importModFolderBtn.setOnClickListener(v -> {
            if (importingMod) return;
            if (!hasStorage()) { pendingModFolderImport = true; requestStorage(); return; }
            openModFolderPicker();
        });
        LinearLayout.LayoutParams lpf = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lpf.rightMargin = dp(8);
        actions.addView(importModFolderBtn, lpf);

        Button sortBtn = makeActionButton("Ordenar ESMs", false);
        sortBtn.setOnClickListener(v -> {
            ModManager.sortMastersFirst(plugins);
            persistMods();
            renderModsList();
        });
        LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp2.rightMargin = dp(8);
        actions.addView(sortBtn, lp2);

        disableHighResBtn = makeActionButton("Desativar HighRes", false);
        disableHighResBtn.setOnClickListener(v -> {
            for (ModManager.Plugin p : plugins) if (p.isHighResPack) p.enabled = false;
            persistMods();
            renderModsList();
        });
        actions.addView(disableHighResBtn);
        headPanel.addView(actions);

        modPackagesContainer = makePanel(root, "Mods instalados (ativar / desativar / prioridade)");
        modsListContainer = makePanel(root, "Plugins e ordem de carga (.esm / .esp)");
        return wrapScroll(root);
    }

    private View buildControlsTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(makeText("Controles e gamepad", 20, COL_TEXT, true));

        LinearLayout padPanel = makePanel(root, "Controle físico conectado");
        padStatusText = makeText("", 14, COL_TEXT, true);
        padPanel.addView(padStatusText);
        padLiveText = makeText("Pressione qualquer botão ou analógico do controle para testar ao vivo.", 12, COL_SUBTEXT, false);
        padLiveText.setPadding(0, dp(6), 0, 0);
        padPanel.addView(padLiveText);

        LinearLayout cfgPanel = makePanel(root, "Ajustes do controle");
        addSwitchRow(cfgPanel, "nintendo", "Layout Nintendo (trocar A/B e X/Y)",
                "Inverte botões frontais em controles estilo Switch/Nintendo", false);
        addSpinnerRow(cfgPanel, "deadzone", "Zona morta dos analógicos", DEADZONES, 2); // 10%
        addSwitchRow(cfgPanel, "invert_y", "Inverter eixo Y da câmera",
                "Inverte olhar para cima/baixo no analógico direito", false);
        addSwitchRow(cfgPanel, "rumble", "Vibração (Rumble)",
                "Feedback tátil no controle quando suportado", true);

        LinearLayout touchPanel = makePanel(root, "Controles na tela (Touch)");
        addSwitchRow(touchPanel, "touch", "Ativar overlay touch",
                "Botões virtuais e analógico na tela", true);
        addSwitchRow(touchPanel, "auto_hide_touch", "Ocultar touch ao usar controle físico",
                "Esconde botões virtuais automaticamente; tocar na tela reexibe", true);

        return wrapScroll(root);
    }

    private void selectTab(int idx, boolean focusContent) {
        currentTab = idx;
        for (int i = 0; i < 4; i++) {
            boolean active = (i == idx);
            tabPages[i].setVisibility(active ? View.VISIBLE : View.GONE);
            tabButtons[i].setBackground(interactiveBg(
                    active ? COL_SURFACE_HI : Color.TRANSPARENT, COL_SURFACE_HI, 12, active));
            tabLabels[i].setTextColor(active ? COL_GOLD_HI : COL_TEXT);
            tabLabels[i].setCompoundDrawablesWithIntrinsicBounds(
                    tabIcon(i, active ? COL_GOLD_HI : COL_SUBTEXT), null, null, null);
        }
        if (idx == TAB_MODS) renderModsList();
        if (idx == TAB_CONTROLS) refreshControllers();
        if (idx == TAB_PLAY) refreshSummary();
        if (focusContent) tabPages[idx].requestFocus();
    }

    private void applyPreset(int p) {
        int[] tex = {1, 1, 2, 2}, shadow = {1, 2, 3, 4}, decals = {0, 1, 2, 3}, blur = {0, 1, 2, 2},
                fade = {0, 1, 2, 3}, aa = {0, 0, 2, 3}, aniso = {0, 2, 3, 4};
        spinners.get("texq").setSelection(tex[p]);
        spinners.get("shadow").setSelection(shadow[p]);
        spinners.get("decals").setSelection(decals[p]);
        spinners.get("blur").setSelection(blur[p]);
        spinners.get("fade").setSelection(fade[p]);
        spinners.get("aa").setSelection(aa[p]);
        spinners.get("aniso").setSelection(aniso[p]);
        switches.get("fxaa").setChecked(false);
        prefs.edit().putInt("appliedPreset", -1).apply();
    }

    // ---- Storage & Pickers ----
    private boolean hasStorage() {
        return checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
                || (Build.VERSION.SDK_INT >= 30 && Environment.isExternalStorageManager());
    }

    private void requestStorage() {
        requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE,
                Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_PERM);
    }

    @Override
    public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        super.onRequestPermissionsResult(req, perms, res);
        if (req != REQ_PERM) return;
        boolean ok = hasStorage();
        if (ok && pendingPick) openPicker();
        if (ok && pendingPlay) play();
        if (ok && pendingModImport) openModPicker();
        if (ok && pendingModFolderImport) openModFolderPicker();
        pendingPick = pendingPlay = pendingModImport = pendingModFolderImport = false;
        refreshAll();
    }

    private boolean unreadable(List<String> bad) {
        for (String b : bad) if (b.startsWith("cannot read") || b.startsWith("sem permissão")) return true;
        return false;
    }

    private boolean hasAllFiles() {
        return Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager();
    }

    private void requestAllFiles() {
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    private void openPicker() {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_FOLDER);
    }

    private void openModPicker() {
        String folder = prefs.getString("folder", null);
        if (folder == null || !new File(folder).isDirectory()) {
            modsAlertText.setText("Escolha primeiro a pasta do Skyrim na aba Jogar.");
            modsAlertText.setTextColor(COL_ERR);
            modsAlertText.setVisibility(View.VISIBLE);
            return;
        }
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        i.setType("*/*");
        startActivityForResult(i, REQ_MOD);
    }

    private void openModFolderPicker() {
        String folder = prefs.getString("folder", null);
        if (folder == null || !new File(folder).isDirectory()) {
            modsAlertText.setText("Escolha primeiro a pasta do Skyrim na aba Jogar.");
            modsAlertText.setTextColor(COL_ERR);
            modsAlertText.setVisibility(View.VISIBLE);
            return;
        }
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_MOD_FOLDER);
    }

    private void setImportingState(boolean active, String msg, int color) {
        importingMod = active;
        if (importModBtn != null) importModBtn.setEnabled(!active);
        if (importModFolderBtn != null) importModFolderBtn.setEnabled(!active);
        if (playButton != null) playButton.setEnabled(!active && folderReady);
        if (msg != null) {
            modsAlertText.setText(msg);
            modsAlertText.setTextColor(color);
            modsAlertText.setVisibility(View.VISIBLE);
        }
    }

    private void startAsyncModImport(final Runnable task) {
        setImportingState(true, "Iniciando importação do mod...", COL_GOLD_HI);
        new Thread(() -> {
            try {
                task.run();
            } catch (final Throwable t) {
                runOnUiThread(() -> setImportingState(false,
                        "Falha ao importar mod: " + (t.getMessage() != null ? t.getMessage() : t.toString()), COL_ERR));
            }
        }, "mod-import").start();
    }

    private void finishModImport(final File gameDir, final ModManager.ImportResult r) {
        List<ModManager.ModPackage> pkgs = ModManager.scanModPackages(gameDir);
        for (ModManager.ModPackage mp : pkgs) {
            if (r.enabledModIds.contains(mp.id)) mp.enabled = true;
            else if (r.disabledModIds.contains(mp.id)) mp.enabled = false;
        }
        try { ModManager.saveModPackages(gameDir, pkgs); } catch (Exception ignored) {}

        List<ModManager.Plugin> scanned = ModManager.scanPlugins(gameDir, pkgs);
        if (!r.addedPlugins.isEmpty()) {
            for (ModManager.Plugin p : scanned) {
                for (String added : r.addedPlugins) {
                    if (p.fileName.equalsIgnoreCase(added)) p.enabled = true;
                }
            }
        }
        try { ModManager.saveLoadOrder(gameDir, scanned); } catch (Exception ignored) {}
        final List<ModManager.ModPackage> finalPkgs = pkgs;
        final List<ModManager.Plugin> finalList = scanned;
        runOnUiThread(() -> {
            modPackages = finalPkgs;
            plugins = finalList;
            setImportingState(false, "Importado: " + r.summary, COL_OK);
            renderModsList();
        });
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null) return;
        if (req == REQ_FOLDER) {
            if (data.getData() == null) return;
            String path = treeToPath(data.getData());
            if (path == null) {
                folderStatus.setText("Local inválido: selecione uma pasta no armazenamento interno ou cartão SD.");
                folderStatus.setTextColor(COL_ERR);
                return;
            }
            prefs.edit().putString("folder", path).apply();
            refreshAll();
            if (!askedAllFiles && !hasAllFiles() && unreadable(checkFolder(path))) {
                askedAllFiles = true;
                requestAllFiles();
            }
        } else if (req == REQ_MOD) {
            final String folder = prefs.getString("folder", null);
            if (folder == null) return;
            final List<Uri> uris = new ArrayList<>();
            if (data.getClipData() != null) {
                for (int i = 0; i < data.getClipData().getItemCount(); i++) {
                    Uri u = data.getClipData().getItemAt(i).getUri();
                    if (u != null) uris.add(u);
                }
            } else if (data.getData() != null) {
                uris.add(data.getData());
            }
            if (uris.isEmpty()) return;
            final File gameDir = new File(folder);
            startAsyncModImport(() -> {
                try {
                    ModManager.ImportResult r = ModManager.importModUris(getContentResolver(), uris, gameDir, getCacheDir(),
                            msg -> runOnUiThread(() -> {
                                modsAlertText.setText(msg);
                                modsAlertText.setTextColor(COL_GOLD_HI);
                                modsAlertText.setVisibility(View.VISIBLE);
                            }));
                    finishModImport(gameDir, r);
                } catch (final Exception ex) {
                    runOnUiThread(() -> setImportingState(false, "Falha ao importar mod: " + ex.getMessage(), COL_ERR));
                }
            });
        } else if (req == REQ_DRIVER_IMPORT) {
            final Uri uri = data.getData();
            if (uri == null) return;
            setDriverBusy(true, "Importando e validando driver Vulkan...", COL_GOLD_HI);
            new Thread(() -> {
                try {
                    final DriverManager.DriverInfo info = DriverManager.importDriverUri(
                            LauncherActivity.this, getContentResolver(), uri);
                    runOnUiThread(() -> {
                        prefs.edit().putString("vulkan_driver", info.id).apply();
                        setDriverBusy(false, "Driver instalado e selecionado: " + info.dropdownLabel(), COL_OK);
                        refreshDrivers();
                        refreshSummary();
                    });
                } catch (final Throwable t) {
                    runOnUiThread(() -> setDriverBusy(false,
                            "Erro ao importar driver: " + (t.getMessage() != null ? t.getMessage() : t.toString()),
                            COL_ERR));
                }
            }, "driver-import").start();
        } else if (req == REQ_DRIVER_EXPORT) {
            final Uri destUri = data.getData();
            final DriverManager.DriverInfo cur = selectedDriver();
            if (destUri == null || cur == null) return;
            setDriverBusy(true, "Exportando " + cur.name + "...", COL_GOLD_HI);
            new Thread(() -> {
                try {
                    final int count = DriverManager.exportDriverToUri(getContentResolver(), cur, destUri);
                    runOnUiThread(() -> setDriverBusy(false,
                            "Driver exportado (" + count + " arquivo(s)): " + cur.name, COL_OK));
                } catch (final Throwable t) {
                    runOnUiThread(() -> setDriverBusy(false,
                            "Erro ao exportar driver: " + (t.getMessage() != null ? t.getMessage() : t.toString()),
                            COL_ERR));
                }
            }, "driver-export").start();
        } else if (req == REQ_MOD_FOLDER) {
            if (data.getData() == null) return;
            final String folder = prefs.getString("folder", null);
            if (folder == null) return;
            final String srcPath = treeToPath(data.getData());
            if (srcPath == null) {
                modsAlertText.setText("Selecione uma pasta no armazenamento interno ou cartão SD.");
                modsAlertText.setTextColor(COL_ERR);
                modsAlertText.setVisibility(View.VISIBLE);
                return;
            }
            final File gameDir = new File(folder);
            final File srcDir = new File(srcPath);
            startAsyncModImport(() -> {
                try {
                    ModManager.ImportResult r = ModManager.importModFolder(srcDir, gameDir,
                            msg -> runOnUiThread(() -> {
                                modsAlertText.setText(msg);
                                modsAlertText.setTextColor(COL_GOLD_HI);
                                modsAlertText.setVisibility(View.VISIBLE);
                            }));
                    finishModImport(gameDir, r);
                } catch (final Exception ex) {
                    runOnUiThread(() -> setImportingState(false, "Falha ao importar pasta: " + ex.getMessage(), COL_ERR));
                }
            });
        }
    }

    private static String treeToPath(Uri tree) {
        String id;
        try { id = DocumentsContract.getTreeDocumentId(tree); } catch (Exception e) { return null; }
        int c = id.indexOf(':');
        if (c < 0) return null;
        String vol = id.substring(0, c), rel = id.substring(c + 1);
        String base = vol.equalsIgnoreCase("primary") ? Environment.getExternalStorageDirectory().getPath()
                : "/storage/" + vol;
        return rel.isEmpty() ? base : base + "/" + rel;
    }

    // ---- PE32 header validation (accepts personal/DRM-free & Steamless copies) ----
    private static File findCi(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File f = new File(dir, name);
        if (f.exists()) return f;
        String[] l = dir.list();
        if (l != null) for (String s : l) if (s.equalsIgnoreCase(name)) return new File(dir, s);
        return null;
    }

    private static File findDll(File dir, String name) {
        File f = findCi(dir, name);
        if (f != null && f.isFile()) return f;
        File redist = findCi(dir, "redist");
        if (redist != null && redist.isDirectory()) {
            f = findCi(redist, name);
            if (f != null && f.isFile()) return f;
        }
        return null;
    }

    private static final class PeInfo {
        boolean readable, validPe, is32, is64, hasBind;
        long timestamp, entry, imageSize;
    }

    private static int u16(byte[] b, int o) { return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8); }
    private static long u32(byte[] b, int o) {
        return (b[o] & 0xFFL) | ((b[o + 1] & 0xFFL) << 8)
                | ((b[o + 2] & 0xFFL) << 16) | ((b[o + 3] & 0xFFL) << 24);
    }

    private static PeInfo inspectPe(File f) {
        PeInfo p = new PeInfo();
        byte[] hdr = new byte[4096];
        int got = 0;
        try (java.io.InputStream in = new FileInputStream(f)) {
            while (got < hdr.length) {
                int n = in.read(hdr, got, hdr.length - got);
                if (n <= 0) break;
                got += n;
            }
        } catch (Exception e) {
            return p;
        }
        p.readable = true;
        if (got < 0x40 || hdr[0] != 'M' || hdr[1] != 'Z') return p;
        long peOffL = u32(hdr, 0x3C);
        if (peOffL < 0 || peOffL + 24 > got) return p;
        int pe = (int) peOffL;
        if (u32(hdr, pe) != 0x4550L) return p;
        p.validPe = true;
        int machine = u16(hdr, pe + 4), nsec = u16(hdr, pe + 6);
        p.timestamp = u32(hdr, pe + 8);
        int optsz = u16(hdr, pe + 20), opt = pe + 24;
        if (opt + optsz > got || optsz < 64) return p;
        int magic = u16(hdr, opt);
        p.is64 = (machine == 0x8664 || magic == 0x020B);
        p.is32 = (machine == 0x014C && magic == 0x010B);
        if (p.is32) {
            long epRva = u32(hdr, opt + 16), base = u32(hdr, opt + 28);
            p.entry = epRva != 0 ? base + epRva : 0;
            p.imageSize = u32(hdr, opt + 56);
        }
        int sec = opt + optsz;
        for (int i = 0; i < nsec && sec + 40 * (i + 1) <= got; i++) {
            int o = sec + 40 * i;
            if (hdr[o] == '.' && hdr[o + 1] == 'b' && hdr[o + 2] == 'i'
                    && hdr[o + 3] == 'n' && hdr[o + 4] == 'd' && hdr[o + 5] == 0) p.hasBind = true;
        }
        return p;
    }

    private List<String> checkFolder(String path) {
        detectedExeNote = "";
        List<String> bad = new ArrayList<>();
        if (path == null) { bad.add("nenhuma pasta selecionada"); return bad; }
        File d = new File(path);
        if (!d.isDirectory()) { bad.add("pasta não encontrada"); return bad; }
        File data = findCi(d, "Data");
        File esm = data != null ? findCi(data, "Skyrim.esm") : null;
        if (data == null) bad.add("pasta Data ausente");
        else if (esm == null) bad.add(data.canRead() ? "Data/Skyrim.esm ausente" : "sem permissão para ler Data/");
        else if (!esm.canRead()) bad.add("sem permissão para ler Data/Skyrim.esm");

        String[] candidates = {"TESV_unpacked.exe", "TESV.exe.unpacked.exe", "TESV.exe"};
        File chosenExe = null, boundExe = null, badArchExe = null, unreadableExe = null;
        PeInfo chosenPe = null;
        for (String name : candidates) {
            File f = findCi(d, name);
            if (f == null || !f.isFile()) continue;
            PeInfo pi = inspectPe(f);
            if (!pi.readable) { if (unreadableExe == null) unreadableExe = f; continue; }
            if (!pi.validPe || !pi.is32) { if (badArchExe == null) badArchExe = f; continue; }
            if (pi.hasBind) { if (boundExe == null) boundExe = f; continue; }
            chosenExe = f;
            chosenPe = pi;
            break;
        }
        if (chosenExe == null) {
            File se = findCi(d, "SkyrimSE.exe");
            if (se != null && se.isFile()) {
                bad.add("SkyrimSE.exe (64-bit Special/Anniversary Edition / GOG) incompatível — requer Skyrim 2011 32-bit (TESV.exe)");
            } else if (badArchExe != null) {
                bad.add(badArchExe.getName() + " não é um executável 32-bit x86");
            } else if (boundExe != null) {
                bad.add(boundExe.getName() + " protegido por SteamStub (.bind) — desempacote com Steamless ou use TESV.exe DRM-free");
            } else if (unreadableExe != null) {
                bad.add("sem permissão para ler " + unreadableExe.getName());
            } else {
                bad.add("TESV.exe (ou TESV_unpacked.exe) ausente");
            }
        } else {
            boolean match = chosenPe.entry == BuildConfig.EXPECTED_EXE_ENTRY
                    && chosenPe.timestamp == BuildConfig.EXPECTED_EXE_TIMESTAMP;
            detectedExeNote = match
                    ? chosenExe.getName() + " · 32-bit DRM-free (compatível com o build)"
                    : String.format(Locale.US, "%s · 32-bit alternativo (ep=0x%x ts=0x%x)",
                            chosenExe.getName(), chosenPe.entry, chosenPe.timestamp);
        }

        for (String n : new String[]{"d3dx9_42.dll", "X3DAudio1_7.dll", "binkw32.dll"}) {
            File dll = findDll(d, n);
            if (dll == null) bad.add(n + " (32-bit) ausente");
            else {
                PeInfo dp = inspectPe(dll);
                if (!dp.readable) bad.add("sem permissão para ler " + n);
                else if (!dp.validPe || !dp.is32) bad.add(n + " é 64-bit (substitua pela versão 32-bit x86)");
            }
        }
        return bad;
    }

    // ---- Refresh UI state ----
    private void refreshAll() {
        String path = prefs.getString("folder", null);
        folderText.setText(path == null
                ? "Nenhuma pasta selecionada. Escolha sua pasta do Skyrim (2011) com TESV.exe, Data/ e as 3 DLLs 32-bit."
                : path);
        List<String> bad = checkFolder(path);
        folderReady = bad.isEmpty();
        folderStatus.setText(folderReady ? "Pronto — " + detectedExeNote : "Pendências: " + String.join(" · ", bad));
        folderStatus.setTextColor(folderReady ? COL_OK : COL_ERR);
        playButton.setEnabled(folderReady && !importingMod);

        if (!importingMod) {
            if (path != null && new File(path).isDirectory()) {
                File gameDir = new File(path);
                modPackages = ModManager.scanModPackages(gameDir);
                plugins = ModManager.scanPlugins(gameDir, modPackages);
            } else {
                modPackages = new ArrayList<>();
                plugins = new ArrayList<>();
            }
            renderModsList();
        }
        refreshDrivers();
        refreshControllers();
        refreshSummary();
    }

    private DriverManager.DriverInfo selectedDriver() {
        String id = prefs.getString("vulkan_driver", "");
        if (id == null || id.isEmpty()) return null;
        for (DriverManager.DriverInfo d : drivers) {
            if (d.id.equals(id)) return d;
        }
        return null;
    }

    private void setDriverBusy(boolean active, String msg, int col) {
        busyDriver = active;
        if (importDriverBtn != null) importDriverBtn.setEnabled(!active);
        if (exportDriverBtn != null) exportDriverBtn.setEnabled(!active && selectedDriver() != null);
        if (deleteDriverBtn != null) deleteDriverBtn.setEnabled(!active && selectedDriver() != null);
        if (driverSpinner != null) driverSpinner.setEnabled(!active);
        if (msg != null && driverAlertText != null) {
            driverAlertText.setText(msg);
            driverAlertText.setTextColor(col);
            driverAlertText.setVisibility(View.VISIBLE);
        }
    }

    private void refreshDrivers() {
        if (driverSpinner == null) return;
        drivers = DriverManager.listDrivers(this);
        String savedId = prefs.getString("vulkan_driver", "");
        List<String> labels = new ArrayList<>();
        labels.add("Driver do sistema (Padrão)");
        int selIdx = 0;
        for (int i = 0; i < drivers.size(); i++) {
            DriverManager.DriverInfo d = drivers.get(i);
            labels.add(d.dropdownLabel());
            if (d.id.equals(savedId)) selIdx = i + 1;
        }
        if (selIdx == 0 && !savedId.isEmpty()) {
            prefs.edit().putString("vulkan_driver", "").apply();
        }
        updatingDriverSpinner = true;
        ArrayAdapter<String> adapter = new ArrayAdapter<String>(this,
                android.R.layout.simple_spinner_item, labels) {
            @Override public View getView(int p, View cv, ViewGroup pr) {
                TextView tv = (TextView) super.getView(p, cv, pr);
                tv.setTextColor(COL_TEXT);
                tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
                tv.setSingleLine(true);
                tv.setEllipsize(TextUtils.TruncateAt.END);
                return tv;
            }
            @Override public View getDropDownView(int p, View cv, ViewGroup pr) {
                TextView tv = (TextView) super.getDropDownView(p, cv, pr);
                tv.setTextColor(COL_TEXT);
                tv.setBackgroundColor(COL_SURFACE_HI);
                tv.setPadding(dp(14), dp(12), dp(14), dp(12));
                return tv;
            }
        };
        driverSpinner.setAdapter(adapter);
        driverSpinner.setSelection(selIdx);
        updatingDriverSpinner = false;

        String folder = prefs.getString("folder", null);
        DriverManager.GpuStatus st = folder != null
                ? DriverManager.readLastGpuStatus(new File(folder))
                : new DriverManager.GpuStatus("", "");
        if (st.detail.isEmpty()) {
            driverGpuText.setText("GPU detectada: inicie o jogo uma vez para identificar");
            driverGpuText.setTextColor(COL_SUBTEXT);
        } else if (st.mode.equals("custom")) {
            driverGpuText.setText("GPU ativa (Custom): " + st.detail);
            driverGpuText.setTextColor(COL_OK);
        } else if (st.mode.equals("fallback")) {
            driverGpuText.setText("GPU (Fallback): " + st.detail);
            driverGpuText.setTextColor(COL_WARN);
        } else {
            driverGpuText.setText("GPU ativa (Sistema): " + st.detail);
            driverGpuText.setTextColor(COL_TEXT);
        }
        updateDriverSelectionDetails();
    }

    private void updateDriverSelectionDetails() {
        DriverManager.DriverInfo cur = selectedDriver();
        if (cur == null) {
            driverMetaText.setText("Usando driver Vulkan padrão do Android. Importe um pacote AdrenoTools/Turnip (.zip) para maior eficiência no Snapdragon.");
            driverMetaText.setTextColor(COL_SUBTEXT);
            if (exportDriverBtn != null) exportDriverBtn.setEnabled(false);
            if (deleteDriverBtn != null) deleteDriverBtn.setEnabled(false);
        } else {
            String detail = cur.detailLine();
            if (!cur.description.isEmpty()) detail += "\n" + cur.description;
            driverMetaText.setText(detail);
            boolean apiWarn = cur.minApi > 0 && Build.VERSION.SDK_INT < cur.minApi;
            driverMetaText.setTextColor(apiWarn ? COL_WARN : COL_OK);
            if (exportDriverBtn != null) exportDriverBtn.setEnabled(!busyDriver);
            if (deleteDriverBtn != null) deleteDriverBtn.setEnabled(!busyDriver);
        }
    }

    private void refreshSummary() {
        int activePkgs = 0;
        for (ModManager.ModPackage mp : modPackages) if (mp.enabled) activePkgs++;
        int activeMods = 0;
        for (ModManager.Plugin p : plugins) if (p.enabled) activeMods++;
        int[][] m = modes(sel("aspect"));
        int[] mode = m[Math.min(sel("res"), m.length - 1)];
        List<String> pads = listGamepads();
        String padDesc = pads.isEmpty() ? "Touch / Nenhum controle conectado" : String.join(", ", pads);
        DriverManager.DriverInfo drv = selectedDriver();
        String drvDesc = drv == null ? "Sistema (Padrão)" : drv.dropdownLabel();
        if (chk("gpu_turbo", false)) drvDesc += " + Turbo";
        summaryText.setText(String.format(Locale.US,
                "Resolução: %dx%d (%s)  ·  Predefinição: %s\n"
                + "Driver Vulkan: %s\n"
                + "FPS: %s  ·  Limite: %s  ·  Mods: %d/%d  ·  Plugins: %d/%d\n"
                + "Controle: %s",
                mode[0], mode[1], ASPECTS[sel("aspect")], PRESETS[sel("preset")],
                drvDesc,
                FPS_MODES[sel("fps_mode")], FPS_LIMITS[sel("fps_limit")],
                activePkgs, modPackages.size(), activeMods, plugins.size(), padDesc));
        diagText.setText(folderReady
                ? "Executável PE32 validado · DLLs 32-bit OK · Vozes xWMA (WMAv2/WMAPro) · Overlay VFS de Mods ativo"
                : "Corrija as pendências acima para habilitar o botão Jogar.");

        // Update Mods badge on rail
        if (modPackages.isEmpty() && plugins.isEmpty()) {
            tabBadges[TAB_MODS].setVisibility(View.GONE);
        } else {
            tabBadges[TAB_MODS].setText(modPackages.isEmpty()
                    ? String.valueOf(activeMods)
                    : activePkgs + "+" + activeMods);
            tabBadges[TAB_MODS].setTextColor(COL_GOLD_HI);
            tabBadges[TAB_MODS].setBackground(pillBg(COL_SURFACE, COL_BORDER));
            tabBadges[TAB_MODS].setVisibility(View.VISIBLE);
        }
    }

    private List<String> listGamepads() {
        List<String> out = new ArrayList<>();
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            int src = d.getSources();
            boolean isPad = (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
            if (isPad && d.getName() != null && !out.contains(d.getName())) out.add(d.getName());
        }
        return out;
    }

    private void refreshControllers() {
        List<String> pads = listGamepads();
        if (pads.isEmpty()) {
            padStatusText.setText("Nenhum controle físico detectado");
            padStatusText.setTextColor(COL_SUBTEXT);
            tabBadges[TAB_CONTROLS].setVisibility(View.GONE);
        } else {
            padStatusText.setText("Conectado: " + String.join(" · ", pads));
            padStatusText.setTextColor(COL_OK);
            tabBadges[TAB_CONTROLS].setText("ON");
            tabBadges[TAB_CONTROLS].setTextColor(COL_OK);
            tabBadges[TAB_CONTROLS].setBackground(pillBg(Color.rgb(24, 42, 30), Color.rgb(52, 92, 60)));
            tabBadges[TAB_CONTROLS].setVisibility(View.VISIBLE);
        }
    }

    private void renderModsList() {
        if (modsListContainer == null || modPackagesContainer == null) return;

        // 1. Render installed mod packages (loose assets, dubbing, textures, UI, translations, .esp bundles)
        modPackagesContainer.removeAllViews();
        int activePkgs = 0;
        if (modPackages.isEmpty()) {
            modPackagesContainer.addView(makeText(
                    "Nenhum mod importado ainda. Use 'Importar .zip/.esp' ou 'Importar Pasta' acima — "
                    + "dublagens, traduções, cabelos, texturas e UI aparecem aqui para ativar/desativar sem alterar a pasta Data/.",
                    12, COL_SUBTEXT, false));
        } else {
            for (int i = 0; i < modPackages.size(); i++) {
                if (modPackages.get(i).enabled) activePkgs++;
                if (i > 0) modPackagesContainer.addView(makeDivider());
                modPackagesContainer.addView(buildModPackageRow(i, modPackages.get(i)));
            }
        }

        // 2. Render .esm/.esp plugins
        modsListContainer.removeAllViews();
        if (plugins.isEmpty()) {
            modsSummaryText.setText("Nenhum arquivo .esm ou .esp encontrado em Data/.");
            modsListContainer.addView(makeText("Escolha a pasta do Skyrim na aba Jogar.", 13, COL_SUBTEXT, false));
            disableHighResBtn.setVisibility(View.GONE);
            refreshSummary();
            return;
        }

        int active = 0, missingCount = 0, seCount = 0;
        boolean anyHighResActive = false;
        for (ModManager.Plugin p : plugins) {
            if (p.enabled) {
                active++;
                if (!p.missingMasters.isEmpty()) missingCount++;
                if (p.formVersion >= 44 && !p.isOfficial) seCount++;
                if (p.isHighResPack) anyHighResActive = true;
            }
        }
        disableHighResBtn.setVisibility(anyHighResActive ? View.VISIBLE : View.GONE);
        modsSummaryText.setText(String.format(Locale.US,
                "%d/%d mod(s) instalado(s) ativo(s)  ·  %d/%d plugin(s) (.esm/.esp) ativo(s)",
                activePkgs, modPackages.size(), active, plugins.size()));

        List<String> alerts = new ArrayList<>();
        if (missingCount > 0) alerts.add(missingCount + " plugin(s) com dependência (master) ausente ou fora de ordem");
        if (seCount > 0) alerts.add(seCount + " plugin(s) Form 44 (Special Edition) — podem causar crash em Skyrim 2011");
        if (anyHighResActive) alerts.add("HighResTexturePack ativo (~4,7 GB) — desative se ocorrer fechamento por RAM");
        if (!importingMod) {
            if (!alerts.isEmpty()) {
                modsAlertText.setText(String.join(" · ", alerts));
                modsAlertText.setTextColor(missingCount > 0 ? COL_ERR : COL_WARN);
                modsAlertText.setVisibility(View.VISIBLE);
            } else if (modsAlertText.getText().length() == 0 || !modsAlertText.getText().toString().startsWith("Importado:")) {
                modsAlertText.setVisibility(View.GONE);
            }
        }

        for (int i = 0; i < plugins.size(); i++) {
            if (i > 0) modsListContainer.addView(makeDivider());
            modsListContainer.addView(buildModRow(i, plugins.get(i)));
        }
        refreshSummary();
    }

    private View buildModPackageRow(final int index, final ModManager.ModPackage mp) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(54));
        row.setPadding(dp(4), dp(6), dp(4), dp(6));

        CheckBox cb = new CheckBox(this);
        cb.setChecked(mp.enabled);
        cb.setMinimumWidth(dp(48));
        cb.setMinimumHeight(dp(48));
        cb.setFocusable(true);
        cb.setOnCheckedChangeListener((btn, checked) -> {
            mp.enabled = checked;
            persistModPackagesAndRescan();
        });
        row.addView(cb);

        LinearLayout info = new LinearLayout(this);
        info.setOrientation(LinearLayout.VERTICAL);
        info.setPadding(dp(4), 0, dp(8), 0);

        LinearLayout titleLine = new LinearLayout(this);
        titleLine.setOrientation(LinearLayout.HORIZONTAL);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);

        TextView name = makeText(mp.displayName, 14, mp.enabled ? COL_TEXT : COL_SUBTEXT, mp.enabled);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        titleLine.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        for (String tag : mp.tags) {
            int col = tag.equals("Subpasta!") ? COL_WARN
                    : tag.equals("Plugin") ? COL_GOLD_HI
                    : tag.equals("Tradução") || tag.equals("Áudio/Vozes") ? COL_OK : COL_SUBTEXT;
            addPill(titleLine, tag, col, COL_SURFACE_HI);
        }
        info.addView(titleLine);

        StringBuilder sub = new StringBuilder();
        sub.append(mp.enabled ? "Ativo" : "Desativado");
        if (mp.fileCount > 0) sub.append(" · ").append(mp.fileCount).append(" arquivo(s)");
        if (!mp.pluginFiles.isEmpty()) sub.append(" · ").append(String.join(", ", mp.pluginFiles));
        TextView subTv = makeText(sub.toString(), 11, mp.enabled ? COL_SUBTEXT : Color.rgb(112, 118, 130), false);
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(subTv);
        row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        Button up = makeOrderBtn("↑", index > 0);
        up.setOnClickListener(v -> moveModPackage(index, index - 1));
        Button down = makeOrderBtn("↓", index < modPackages.size() - 1);
        down.setOnClickListener(v -> moveModPackage(index, index + 1));
        Button del = makeOrderBtn("×", true);
        del.setTextColor(COL_ERR);
        del.setOnClickListener(v -> confirmDeleteMod(mp));

        LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(dp(42), dp(44));
        ulp.rightMargin = dp(4);
        row.addView(up, ulp);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(42), dp(44));
        dlp.rightMargin = dp(4);
        row.addView(down, dlp);
        row.addView(del, new LinearLayout.LayoutParams(dp(42), dp(44)));
        return row;
    }

    private void moveModPackage(int from, int to) {
        if (from < 0 || to < 0 || from >= modPackages.size() || to >= modPackages.size()) return;
        ModManager.ModPackage mp = modPackages.remove(from);
        modPackages.add(to, mp);
        persistModPackagesAndRescan();
    }

    private void confirmDeleteMod(final ModManager.ModPackage mp) {
        new AlertDialog.Builder(this)
                .setTitle("Remover mod")
                .setMessage("Excluir '" + mp.displayName + "' de port/mods/? Os arquivos originais do jogo não serão afetados.")
                .setNegativeButton("Cancelar", null)
                .setPositiveButton("Remover", (d, w) -> {
                    final String folder = prefs.getString("folder", null);
                    if (folder == null) return;
                    final File gameDir = new File(folder);
                    startAsyncModImport(() -> {
                        runOnUiThread(() -> {
                            modsAlertText.setText("Removendo " + mp.displayName + "...");
                            modsAlertText.setTextColor(COL_WARN);
                            modsAlertText.setVisibility(View.VISIBLE);
                        });
                        ModManager.deleteModPackage(gameDir, mp.id);
                        List<ModManager.ModPackage> pkgs = ModManager.scanModPackages(gameDir);
                        try { ModManager.saveModPackages(gameDir, pkgs); } catch (Exception ignored) {}
                        List<ModManager.Plugin> scanned = ModManager.scanPlugins(gameDir, pkgs);
                        try { ModManager.saveLoadOrder(gameDir, scanned); } catch (Exception ignored) {}
                        runOnUiThread(() -> {
                            modPackages = pkgs;
                            plugins = scanned;
                            setImportingState(false, "Removido: " + mp.displayName, COL_SUBTEXT);
                            renderModsList();
                        });
                    });
                }).show();
    }

    private void persistModPackagesAndRescan() {
        String folder = prefs.getString("folder", null);
        if (folder == null) return;
        File gameDir = new File(folder);
        try {
            ModManager.saveModPackages(gameDir, modPackages);
            plugins = ModManager.scanPlugins(gameDir, modPackages);
            ModManager.saveLoadOrder(gameDir, plugins);
        } catch (Exception ignored) {
        }
        renderModsList();
    }

    private View buildModRow(final int index, final ModManager.Plugin p) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(52));
        row.setPadding(dp(4), dp(6), dp(4), dp(6));

        CheckBox cb = new CheckBox(this);
        cb.setChecked(p.enabled);
        cb.setEnabled(!p.isLocked);
        cb.setMinimumWidth(dp(48));
        cb.setMinimumHeight(dp(48));
        cb.setFocusable(true);
        cb.setOnCheckedChangeListener((btn, checked) -> {
            p.enabled = p.isLocked || checked;
            persistMods();
            renderModsList();
        });
        row.addView(cb);

        LinearLayout info = new LinearLayout(this);
        info.setOrientation(LinearLayout.VERTICAL);
        info.setPadding(dp(4), 0, dp(8), 0);

        LinearLayout titleLine = new LinearLayout(this);
        titleLine.setOrientation(LinearLayout.HORIZONTAL);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);

        TextView name = makeText(p.fileName, 14, p.enabled ? COL_TEXT : COL_SUBTEXT, p.isMaster || p.enabled);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        titleLine.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        addPill(titleLine, p.isMaster ? "ESM" : "ESP", p.isMaster ? COL_GOLD_HI : COL_SUBTEXT, COL_SURFACE_HI);
        if (p.hasBsa) addPill(titleLine, "BSA", COL_OK, Color.rgb(24, 38, 30));
        if (p.formVersion >= 44 && !p.isOfficial) addPill(titleLine, "SE!", COL_WARN, Color.rgb(48, 38, 22));
        info.addView(titleLine);

        StringBuilder sub = new StringBuilder();
        if (p.isLocked) sub.append("Base obrigatória");
        else if (!p.sourceMod.isEmpty()) sub.append("Mod: ").append(p.sourceMod);
        else if (p.isHighResPack) sub.append("Pacote de texturas HD oficial");
        else if (p.isOfficial) sub.append("Expansão / Update oficial");
        else if (!p.author.isEmpty()) sub.append("Por ").append(p.author);
        else sub.append(String.format(Locale.US, "%.1f KB", p.fileSize / 1024.0));

        if (!p.missingMasters.isEmpty()) {
            sub.append(" · FALTA: ").append(String.join(", ", p.missingMasters));
        }
        TextView subTv = makeText(sub.toString(), 11, p.missingMasters.isEmpty() ? COL_SUBTEXT : COL_ERR, false);
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(subTv);
        row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        // Up / Down load-order controls (44x44dp touch targets, skip Skyrim.esm at slot 0)
        if (!p.isLocked) {
            Button up = makeOrderBtn("↑", index > 1);
            up.setOnClickListener(v -> movePlugin(index, index - 1));
            Button down = makeOrderBtn("↓", index < plugins.size() - 1);
            down.setOnClickListener(v -> movePlugin(index, index + 1));
            LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(dp(44), dp(44));
            ulp.rightMargin = dp(4);
            row.addView(up, ulp);
            row.addView(down, new LinearLayout.LayoutParams(dp(44), dp(44)));
        }
        return row;
    }

    private void addPill(LinearLayout parent, String label, int textCol, int bgCol) {
        TextView tv = makeText(label, 10, textCol, true);
        tv.setBackground(pillBg(bgCol, COL_BORDER));
        tv.setPadding(dp(7), dp(2), dp(7), dp(2));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = dp(5);
        parent.addView(tv, lp);
    }

    private Button makeOrderBtn(String sym, boolean enabled) {
        Button b = new Button(this);
        b.setText(sym);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        b.setTextColor(enabled ? COL_TEXT : Color.rgb(80, 86, 98));
        b.setBackground(interactiveBg(COL_SURFACE_HI, Color.rgb(52, 60, 74), 8, true));
        b.setPadding(0, 0, 0, 0);
        b.setEnabled(enabled);
        b.setFocusable(enabled);
        return b;
    }

    private void movePlugin(int from, int to) {
        if (from <= 0 || to <= 0 || from >= plugins.size() || to >= plugins.size()) return;
        ModManager.Plugin p = plugins.remove(from);
        plugins.add(to, p);
        persistMods();
        renderModsList();
    }

    private void persistMods() {
        String folder = prefs.getString("folder", null);
        if (folder == null) return;
        try {
            ModManager.saveLoadOrder(new File(folder), plugins);
        } catch (Exception ignored) {
        }
    }

    // ---- Save settings & Launch ----
    private void saveChoices() {
        SharedPreferences.Editor e = prefs.edit();
        for (Map.Entry<String, Spinner> s : spinners.entrySet())
            e.putInt(s.getKey(), s.getValue().getSelectedItemPosition());
        for (Map.Entry<String, Switch> s : switches.entrySet())
            e.putBoolean(s.getKey(), s.getValue().isChecked());
        e.apply();
    }

    private int sel(String k) {
        Spinner s = spinners.get(k);
        return s == null ? 0 : Math.max(0, s.getSelectedItemPosition());
    }

    private boolean chk(String k, boolean def) {
        Switch s = switches.get(k);
        return s == null ? def : s.isChecked();
    }

    private void play() {
        if (!hasStorage()) { pendingPlay = true; requestStorage(); return; }
        saveChoices();
        String folder = prefs.getString("folder", null);
        File gameDir = new File(folder);
        File save = new File(gameDir, "port/save");
        File iniDir = new File(save, "Documents/My Games/Skyrim");
        iniDir.mkdirs();
        try {
            seedSkyrimIniIfMissing(gameDir, new File(iniDir, "Skyrim.ini"));
            writePrefs(gameDir, new File(iniDir, "SkyrimPrefs.ini"));
            ModManager.saveModPackages(gameDir, modPackages);
            ModManager.saveLoadOrder(gameDir, plugins);

            int[] av = ASPECT_V[sel("aspect")];
            writeFile(new File(save, "display.cfg"), av[0] + " " + av[1] + "\n");
            writeFile(new File(save, "touch.cfg"),
                    (chk("touch", true) ? "1" : "0") + " " + (chk("nintendo", false) ? "1" : "0") + "\n");
            writeFile(new File(save, "controller.cfg"),
                    DEADZONE_V[sel("deadzone")] + " "
                    + (chk("invert_y", false) ? "1" : "0") + " "
                    + (chk("rumble", true) ? "1" : "0") + " "
                    + (chk("auto_hide_touch", true) ? "1" : "0") + "\n");
            writeFile(new File(save, "hud.cfg"),
                    sel("fps_mode") + " " + sel("fps_corner") + " " + FPS_LIMIT_V[sel("fps_limit")] + "\n");
        } catch (Exception ex) {
            folderStatus.setText("Erro ao salvar configurações: " + ex.getMessage());
            folderStatus.setTextColor(COL_ERR);
            selectTab(TAB_PLAY, false);
            return;
        }
        Intent i = new Intent(this, SkyrimActivity.class);
        i.putExtra("game", folder);
        startActivity(i);
        finish();
    }

    private static void writeFile(File f, String content) throws Exception {
        try (Writer w = new OutputStreamWriter(new FileOutputStream(f))) {
            w.write(content);
        }
    }

    private void seedSkyrimIniIfMissing(File game, File out) {
        File existing = out.exists() ? out : findCi(out.getParentFile(), "Skyrim.ini");
        File target = existing != null ? existing : out;
        if (!target.exists()) {
            File def = findCi(game, "Skyrim_default.ini");
            if (def != null && def.isFile()) {
                try (FileInputStream in = new FileInputStream(def); FileOutputStream os = new FileOutputStream(target)) {
                    byte[] buf = new byte[16384];
                    for (int n; (n = in.read(buf)) > 0; ) os.write(buf, 0, n);
                } catch (Exception ignored) {
                }
            }
        }
        // Apply mobile 60 FPS Skyrim.ini optimizations non-destructively
        try {
            LinkedHashMap<String, LinkedHashMap<String, String>> ini = new LinkedHashMap<>();
            readIni(target, ini);
            boolean perf = chk("perf_60fps", true);
            // Larger audio cache avoids constant xWMA re-streaming/decoding churn
            put(ini, "Audio", "iAudioCacheSize", "8192");
            put(ini, "Audio", "uMaxSizeForCachedSound", "1048576");
            // Match Havok physics step to target FPS (0.0333 for rock-solid 30 FPS, 0.0166 for 60 FPS)
            int fpsTarget = FPS_LIMIT_V[Math.min(sel("fps_limit"), FPS_LIMIT_V.length - 1)];
            String havokStep = (fpsTarget > 0 && fpsTarget <= 55)
                    ? String.format(Locale.US, "%.4f", 1.0 / fpsTarget)
                    : "0.0166";
            put(ini, "HAVOK", "fMaxTime", havokStep);
            put(ini, "HAVOK", "fMaxTimeComplex", havokStep);
            put(ini, "General", "bUseThreadedParticleSystem", "1");
            put(ini, "General", "bUseThreadedMorpher", "1");
            put(ini, "General", "bUseThreadedMeshes", "1");
            put(ini, "General", "bUseThreadedTextures", "1");
            put(ini, "General", "bUseThreadedLOD", "1");
            put(ini, "Display", "iPresentInterval", chk("vsync", true) ? "1" : "0");
            if (perf) {
                // Cut grass overdraw 3x-4x & disable CPU vertex-skinned trees in forests
                put(ini, "Grass", "iMinGrassSize", "65");
                put(ini, "Grass", "iMaxGrassTypesPerTexure", "4");
                put(ini, "Display", "bRenderSkinnedTrees", "0");
                put(ini, "Trees", "bRenderSkinnedTrees", "0");
                put(ini, "Trees", "uiMaxSkinnedTreesToRender", "0");
                put(ini, "Display", "fUpdateBudget", "0.0");
            }
            writeIni(target, ini);
        } catch (Exception ignored) {
        }
    }

    private void writePrefs(File game, File out) throws Exception {
        LinkedHashMap<String, LinkedHashMap<String, String>> ini = new LinkedHashMap<>();
        readIni(out, ini);
        int curPreset = sel("preset");
        // Only merge preset template on first launch or when user explicitly changes Preset,
        // so manual user tweaks in SkyrimPrefs.ini are preserved across launches.
        if (!out.exists() || prefs.getInt("appliedPreset", -1) != curPreset) {
            File preset = findCi(game, PRESET_FILES[curPreset]);
            if (preset != null) readIni(preset, ini);
            prefs.edit().putInt("appliedPreset", curPreset).apply();
        }
        int[][] m = modes(sel("aspect"));
        int[] mode = m[Math.min(sel("res"), m.length - 1)];
        put(ini, "Display", "iSize W", Integer.toString(mode[0]));
        put(ini, "Display", "iSize H", Integer.toString(mode[1]));
        put(ini, "Display", "bFull Screen", "1");
        put(ini, "Display", "iMultiSample", Integer.toString(AA_V[sel("aa")]));
        put(ini, "Display", "iMaxAnisotropy", Integer.toString(ANISO_V[sel("aniso")]));
        put(ini, "Display", "iTexMipMapSkip", Integer.toString(TEXQ_V[sel("texq")]));
        int shIdx = Math.min(sel("shadow"), SHADOW_V.length - 1);
        int sh = SHADOW_V[shIdx];
        if (sh == 0) {
            put(ini, "Display", "bDrawShadows", "0");
            put(ini, "Display", "bDeferredShadows", "0");
            put(ini, "Display", "bDrawLandShadows", "0");
            put(ini, "Display", "bTreesReceiveShadows", "0");
            put(ini, "Display", "bShadowsOnGrass", "0");
            put(ini, "Display", "fShadowDistance", "0.0000");
            put(ini, "Display", "fInteriorShadowDistance", "0.0000");
            put(ini, "Display", "iShadowMapResolution", "256");
            put(ini, "Display", "iShadowMapResolutionPrimary", "256");
            put(ini, "Display", "iShadowMapResolutionSecondary", "256");
        } else {
            put(ini, "Display", "bDrawShadows", "1");
            put(ini, "Display", "iShadowMapResolution", Integer.toString(sh));
            put(ini, "Display", "iShadowMapResolutionPrimary", Integer.toString(sh));
            put(ini, "Display", "iShadowMapResolutionSecondary", Integer.toString(Math.max(512, sh / 2)));
            if (chk("perf_60fps", true)) {
                put(ini, "Display", "bShadowsOnGrass", "0");
                put(ini, "Display", "bTreesReceiveShadows", "0");
                put(ini, "Display", "bDrawLandShadows", "0");
                put(ini, "Display", "iBlurDeferredShadowMask", "0");
                put(ini, "Display", "fShadowDistance", sh <= 512 ? "2000.0000" : "3000.0000");
            }
        }
        if (chk("perf_60fps", true)) {
            // Avoid extra full-scene water reflection passes & cap spell/fire particle overdraw
            put(ini, "Water", "bReflectLODObjects", "0");
            put(ini, "Water", "bReflectLODLand", "0");
            put(ini, "Water", "bReflectLODTrees", "0");
            put(ini, "Water", "bReflectSky", "1");
            put(ini, "Water", "iWaterReflectWidth", "256");
            put(ini, "Water", "iWaterReflectHeight", "256");
            put(ini, "Particles", "iMaxDesired", "250");
        }
        int dec = DECALS_V[sel("decals")];
        put(ini, "Decals", "bDecals", dec > 0 ? "1" : "0");
        put(ini, "Decals", "bSkinnedDecals", dec > 0 ? "1" : "0");
        put(ini, "Decals", "uMaxDecals", Integer.toString(dec));
        put(ini, "Decals", "uMaxSkinDecals", Integer.toString(dec / 10));
        put(ini, "Display", "iMaxDecalsPerFrame", Integer.toString(dec / 10));
        put(ini, "Display", "iMaxSkinDecalsPerFrame", Integer.toString(dec / 40));
        put(ini, "Imagespace", "iRadialBlurLevel", Integer.toString(sel("blur")));
        String f = FADE_V[sel("fade")];
        put(ini, "LOD", "fLODFadeOutMultObjects", f);
        put(ini, "LOD", "fLODFadeOutMultItems", f);
        put(ini, "LOD", "fLODFadeOutMultActors", f);
        put(ini, "Display", "bFXAAEnabled", chk("fxaa", false) ? "1" : "0");
        put(ini, "Display", "iPresentInterval", chk("vsync", true) ? "1" : "0");
        put(ini, "MAIN", "bGamepadEnable", "1");
        put(ini, "Controls", "bGamePadRumble", chk("rumble", true) ? "1" : "0");
        put(ini, "Launcher", "bEnableFileSelection", "1");
        writeIni(out, ini);
    }

    private static void writeIni(File out, LinkedHashMap<String, LinkedHashMap<String, String>> ini) throws Exception {
        try (Writer wr = new OutputStreamWriter(new FileOutputStream(out))) {
            for (Map.Entry<String, LinkedHashMap<String, String>> s : ini.entrySet()) {
                wr.write("[" + s.getKey() + "]\r\n");
                for (Map.Entry<String, String> kv : s.getValue().entrySet())
                    wr.write(kv.getKey() + "=" + kv.getValue() + "\r\n");
                wr.write("\r\n");
            }
        }
    }

    private static void put(LinkedHashMap<String, LinkedHashMap<String, String>> ini, String sec, String k, String v) {
        String sk = sec;
        for (String s : ini.keySet()) if (s.equalsIgnoreCase(sec)) sk = s;
        LinkedHashMap<String, String> m = ini.get(sk);
        if (m == null) ini.put(sk, m = new LinkedHashMap<>());
        String kk = k;
        for (String s : m.keySet()) if (s.equalsIgnoreCase(k)) kk = s;
        m.put(kk, v);
    }

    private static void readIni(File f, LinkedHashMap<String, LinkedHashMap<String, String>> ini) {
        if (!f.exists()) return;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f)))) {
            String sec = "General", line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith(";") || line.startsWith("#")) continue;
                if (line.startsWith("[")) {
                    int e = line.indexOf(']');
                    sec = (e > 0 ? line.substring(1, e) : line.substring(1)).trim();
                    continue;
                }
                int eq = line.indexOf('=');
                if (eq > 0) put(ini, sec, line.substring(0, eq).trim(), line.substring(eq + 1).trim());
            }
        } catch (Exception ignored) {
        }
    }
}
