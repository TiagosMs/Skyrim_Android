package com.tj.skyrim;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Point;
import android.graphics.Typeface;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.Editable;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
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

/* Console-grade 5-tab landscape handheld launcher for Skyrim (2011) on Android:
 * Play (latest .ess save hero), Graphics (1-click presets, < > steppers, Turnip,
 * Skyrim.ini FOV/Grass editor, collapsible Adreno/Turnip advanced flags),
 * Mods (VFS packages, conflict detector, disk sizes, TES4 master validation),
 * Controls (live Canvas gamepad tester + in-game Select combos), and
 * Saves & System (.ess thumbnails, zip backup/restore, log diagnostics, storage, updates). */
public class LauncherActivity extends Activity implements InputManager.InputDeviceListener {
    private static final int REQ_FOLDER = 1, REQ_PERM = 2, REQ_MOD = 3, REQ_MOD_FOLDER = 4,
            REQ_DRIVER_IMPORT = 5, REQ_DRIVER_EXPORT = 6,
            REQ_SAVE_BACKUP = 7, REQ_SAVE_RESTORE = 8, REQ_LOG_EXPORT = 9;

    private static final int TAB_PLAY = 0, TAB_GRAPHICS = 1, TAB_MODS = 2, TAB_CONTROLS = 3, TAB_SYSTEM = 4;
    private static final int TAB_COUNT = 5;
    private static final String[] TAB_NAMES = {"Jogar", "Gráficos", "Mods", "Controles", "Saves & Sistema"};
    private static final int[] TAB_ICONS = {
            LauncherUi.ICON_PLAY, LauncherUi.ICON_SLIDERS, LauncherUi.ICON_LAYERS,
            LauncherUi.ICON_GAMEPAD, LauncherUi.ICON_ARCHIVE
    };

    private static final String[] PRESETS = {"Baixo", "Médio", "Alto", "Ultra"};
    private static final String[] PRESET_FILES = {"low.ini", "medium.ini", "high.ini", "VeryHigh.ini"};
    private static final int[] MODE_HEIGHTS = {1080, 900, 720, 648, 576, 540, 480, 432, 360, 288, 270, 216};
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
    private static final String[] FPS_MODES = {"Desligado", "FPS", "FPS + ms", "DXVK Completo"};
    private static final String[] FPS_CORNERS = {"Topo direita", "Topo esquerda", "Base direita", "Base esquerda"};
    private static final String[] FPS_LIMITS = {"Sem limite", "24 FPS", "30 FPS", "40 FPS", "45 FPS", "50 FPS", "60 FPS"};
    private static final int[] FPS_LIMIT_V = {0, 24, 30, 40, 45, 50, 60};
    private static final String[] DEADZONES = {"0%", "5%", "10%", "15%", "20%", "25%"};
    private static final int[] DEADZONE_V = {0, 5, 10, 15, 20, 25};
    private static final String[] CAM_PRESETS = {
            "Vanilla (Original)", "Ação Moderna (Witcher)", "God of War (Ombro)", "Souls / Elden Ring"
    };

    private SharedPreferences prefs;
    private InputManager inputManager;
    private int currentTab = TAB_PLAY;
    private boolean pendingPick, pendingPlay, pendingModImport, pendingModFolderImport;
    private boolean importingMod, busyDriver, busySave;
    private boolean askedAllFiles, folderReady, advancedOpen;
    private String detectedExeNote = "";
    private String modSearchQuery = "";

    private final Map<String, LauncherUi.StepperRow> steppers = new LinkedHashMap<>();
    private final Map<String, Switch> switches = new LinkedHashMap<>();
    private final LinearLayout[] tabButtons = new LinearLayout[TAB_COUNT];
    private final TextView[] tabLabels = new TextView[TAB_COUNT];
    private final TextView[] tabBadges = new TextView[TAB_COUNT];
    private final View[] tabPages = new View[TAB_COUNT];
    private final LinearLayout[] presetCards = new LinearLayout[4];
    private LinearLayout hintBar;

    // Play tab views
    private Button playButton, heroPlayBtn;
    private ImageView heroThumb;
    private TextView heroTitle, heroSub, heroMeta;
    private LinearLayout heroPills;
    private TextView folderText, folderStatus, summaryText, diagText;

    // Graphics tab views
    private LauncherUi.StepperRow resStepper, aspectStepper, driverStepper;
    private LauncherUi.SliderRow fovSlider, grassSlider;
    private TextView driverGpuText, driverMetaText, driverAlertText;
    private Button importDriverBtn, exportDriverBtn, deleteDriverBtn, clearCacheGfxBtn;
    private LinearLayout advancedContainer;
    private TextView advancedToggleLabel;
    private List<DriverManager.DriverInfo> drivers = new ArrayList<>();

    // Mods tab views
    private TextView modsSummaryText, modsAlertText;
    private LinearLayout modPackagesContainer, modsListContainer;
    private Button importModBtn, importModFolderBtn, disableHighResBtn;
    private List<ModManager.ModPackage> modPackages = new ArrayList<>();
    private List<ModManager.Plugin> plugins = new ArrayList<>();
    private volatile int modScanGen;

    // Controls tab views
    private TextView padStatusText;
    private GamepadTestView gamepadView;

    // Saves & System tab views
    private TextView savesSummaryText, savesAlertText;
    private LinearLayout savesListContainer;
    private List<SaveManager.SaveEntry> saves = new ArrayList<>();
    private TextView sessionStatsText, sessionAlertsText;
    private LauncherUi.StorageBarView storageBar;
    private TextView storageLegendText, updateStatusText;
    private Button checkUpdateBtn;

    private int dp(int v) { return LauncherUi.dp(this, v); }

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
        for (int i = 0; i < m.length; i++) r[i] = m[i][0] + " × " + m[i][1];
        return r;
    }

    private int findModeForHeight(int[][] m, int targetH) {
        int best = m.length - 1;
        for (int i = 0; i < m.length; i++) {
            if (m[i][1] == targetH) return i;
            if (m[i][1] <= targetH) { best = i; break; }
        }
        return best;
    }

    private final Runnable delayedRestartRunnable = this::play;

    private void scheduleCleanRestart() {
        View decor = getWindow().getDecorView();
        decor.removeCallbacks(delayedRestartRunnable);
        // Wait for isolated :game process to self-terminate (~180 ms) before spawning fresh :game
        decor.postDelayed(delayedRestartRunnable, 650);
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        prefs = getSharedPreferences("launcher", MODE_PRIVATE);
        if (!prefs.getBoolean("migrated_r11_off_v24", false)) {
            prefs.edit().putBoolean("adv_r11g11b10f", false).putBoolean("migrated_r11_off_v24", true).apply();
        }
        boolean autoRestart = applyIngameSyncIfPresent();
        inputManager = (InputManager) getSystemService(Context.INPUT_SERVICE);
        buildUi();
        selectTab(TAB_PLAY, false);
        refreshAll();
        if (autoRestart || getIntent().getBooleanExtra("restart_game", false)) {
            getIntent().removeExtra("restart_game");
            scheduleCleanRestart();
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        boolean autoRestart = applyIngameSyncIfPresent();
        syncUiFromPrefs();
        refreshAll();
        if (autoRestart || (intent != null && intent.getBooleanExtra("restart_game", false))) {
            if (intent != null) intent.removeExtra("restart_game");
            scheduleCleanRestart();
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (inputManager != null) inputManager.registerInputDeviceListener(this, null);
        if (applyIngameSyncIfPresent()) {
            syncUiFromPrefs();
            scheduleCleanRestart();
        } else {
            syncUiFromPrefs();
        }
        refreshAll();
    }

    /* Reads <game>/port/save/ingame_sync.properties written by the isolated :game process
     * so all live and next-session tweaks made inside the In-Game Menu persist cleanly. */
    private boolean applyIngameSyncIfPresent() {
        String folder = prefs.getString("folder", null);
        if (folder == null || folder.isEmpty()) return false;
        File syncFile = new File(new File(folder, "port/save"), "ingame_sync.properties");
        if (!syncFile.isFile()) return false;
        boolean wantRestart = false;
        try {
            java.util.Properties p = new java.util.Properties();
            try (FileInputStream in = new FileInputStream(syncFile)) {
                p.load(in);
            }
            SharedPreferences.Editor e = prefs.edit();
            String[] intKeys = {"fps_limit", "fps_mode", "fps_corner", "deadzone", "res", "shadow", "ini_grass", "ini_fov", "cam_preset"};
            for (String k : intKeys) {
                String v = p.getProperty(k);
                if (v != null) {
                    try { e.putInt(k, Integer.parseInt(v.trim())); } catch (NumberFormatException ignored) {}
                }
            }
            String[] boolKeys = {"adv_sgsr", "touch", "auto_hide_touch", "nintendo", "invert_y", "rumble",
                    "pad_combos", "lockon", "adv_hwc", "adv_fp16", "vsync"};
            for (String k : boolKeys) {
                String v = p.getProperty(k);
                if (v != null) e.putBoolean(k, Boolean.parseBoolean(v.trim()));
            }
            e.putInt("profile_card", -1);
            e.commit();
            wantRestart = "1".equals(p.getProperty("restart_game"));
        } catch (Throwable ignored) {
        } finally {
            //noinspection ResultOfMethodCallIgnored
            syncFile.delete();
        }
        return wantRestart;
    }

    private void syncUiFromPrefs() {
        for (Map.Entry<String, LauncherUi.StepperRow> en : steppers.entrySet()) {
            String k = en.getKey();
            if (prefs.contains(k)) en.getValue().setSelected(prefs.getInt(k, en.getValue().getSelected()), false);
        }
        for (Map.Entry<String, Switch> en : switches.entrySet()) {
            String k = en.getKey();
            if (prefs.contains(k)) en.getValue().setChecked(prefs.getBoolean(k, en.getValue().isChecked()));
        }
        if (fovSlider != null && prefs.contains("ini_fov")) fovSlider.setValue(prefs.getInt("ini_fov", 80));
        if (grassSlider != null && prefs.contains("ini_grass")) grassSlider.setValue(prefs.getInt("ini_grass", 65));
        refreshPresetCardHighlight();
    }

    @Override
    protected void onPause() {
        saveChoices();
        if (inputManager != null) inputManager.unregisterInputDeviceListener(this);
        super.onPause();
    }

    @Override
    public void onBackPressed() {
        if (currentTab != TAB_PLAY) {
            selectTab(TAB_PLAY, true);
            return;
        }
        super.onBackPressed();
    }

    @Override public void onInputDeviceAdded(int id) { runOnUiThread(this::refreshControllers); }
    @Override public void onInputDeviceRemoved(int id) { runOnUiThread(this::refreshControllers); }
    @Override public void onInputDeviceChanged(int id) { runOnUiThread(this::refreshControllers); }

    // ---- Full physical gamepad navigation & live tester feed ----
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int kc = e.getKeyCode();
        if (isGamepadEvent(e)) {
            boolean down = (e.getAction() == KeyEvent.ACTION_DOWN);
            if (gamepadView != null && (down || e.getAction() == KeyEvent.ACTION_UP)) {
                gamepadView.updateKey(kc, down);
            }
            if (down) {
                if (kc == KeyEvent.KEYCODE_BUTTON_L1) {
                    selectTab((currentTab + TAB_COUNT - 1) % TAB_COUNT, true);
                    return true;
                }
                if (kc == KeyEvent.KEYCODE_BUTTON_R1) {
                    selectTab((currentTab + 1) % TAB_COUNT, true);
                    return true;
                }
                if (kc == KeyEvent.KEYCODE_BUTTON_START && folderReady && !importingMod) {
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
                && ev.getAction() == MotionEvent.ACTION_MOVE && gamepadView != null) {
            float lx = ev.getAxisValue(MotionEvent.AXIS_X);
            float ly = ev.getAxisValue(MotionEvent.AXIS_Y);
            float rx = ev.getAxisValue(MotionEvent.AXIS_Z);
            float ry = ev.getAxisValue(MotionEvent.AXIS_RZ);
            float lt = Math.max(ev.getAxisValue(MotionEvent.AXIS_LTRIGGER), ev.getAxisValue(MotionEvent.AXIS_BRAKE));
            float rt = Math.max(ev.getAxisValue(MotionEvent.AXIS_RTRIGGER), ev.getAxisValue(MotionEvent.AXIS_GAS));
            gamepadView.updateAxes(lx, ly, rx, ry, lt, rt);
        }
        return super.dispatchGenericMotionEvent(ev);
    }

    private static boolean isGamepadEvent(KeyEvent e) {
        int src = e.getSource();
        return (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || KeyEvent.isGamepadButton(e.getKeyCode());
    }

    // ---- Main Console Shell: Left Rail + Right Content + Bottom Hint Bar ----
    private void buildUi() {
        LinearLayout shell = new LinearLayout(this);
        shell.setOrientation(LinearLayout.HORIZONTAL);
        shell.setBackgroundColor(LauncherUi.COL_BG);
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
        rail.setBackgroundColor(LauncherUi.COL_RAIL);
        rail.setPadding(dp(12), dp(14), dp(12), dp(12));
        shell.addView(rail, new LinearLayout.LayoutParams(dp(206), ViewGroup.LayoutParams.MATCH_PARENT));

        // Brand header with geometric Nordic diamond crest
        LinearLayout brandRow = new LinearLayout(this);
        brandRow.setOrientation(LinearLayout.HORIZONTAL);
        brandRow.setGravity(Gravity.CENTER_VERTICAL);
        brandRow.setPadding(dp(6), 0, dp(4), dp(12));
        ImageView crest = new ImageView(this);
        crest.setImageDrawable(LauncherUi.icon(this, LauncherUi.ICON_CREST, 26, LauncherUi.COL_GOLD));
        brandRow.addView(crest, new LinearLayout.LayoutParams(dp(28), dp(28)));

        LinearLayout brandTexts = new LinearLayout(this);
        brandTexts.setOrientation(LinearLayout.VERTICAL);
        brandTexts.setPadding(dp(9), 0, 0, 0);
        brandTexts.addView(LauncherUi.text(this, "Skyrim", 19, LauncherUi.COL_TEXT, true));
        brandTexts.addView(LauncherUi.numText(this, "1.9.32 · v" + BuildConfig.VERSION_NAME, 10,
                LauncherUi.COL_SUBTEXT, false));
        brandRow.addView(brandTexts);
        rail.addView(brandRow);

        // 5 Nav destinations
        for (int i = 0; i < TAB_COUNT; i++) {
            final int idx = i;
            LinearLayout btn = new LinearLayout(this);
            btn.setOrientation(LinearLayout.HORIZONTAL);
            btn.setGravity(Gravity.CENTER_VERTICAL);
            btn.setMinimumHeight(dp(48));
            btn.setPadding(dp(11), dp(8), dp(9), dp(8));
            btn.setFocusable(true);
            btn.setOnClickListener(v -> selectTab(idx, false));

            TextView lbl = LauncherUi.text(this, TAB_NAMES[i], 13, LauncherUi.COL_TEXT, true);
            lbl.setSingleLine(true);
            lbl.setEllipsize(TextUtils.TruncateAt.END);
            lbl.setCompoundDrawablePadding(dp(10));
            lbl.setCompoundDrawablesWithIntrinsicBounds(
                    LauncherUi.icon(this, TAB_ICONS[i], 17, LauncherUi.COL_SUBTEXT), null, null, null);
            btn.addView(lbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

            TextView badge = LauncherUi.numText(this, "", 10, LauncherUi.COL_SUBTEXT, true);
            badge.setPadding(dp(6), dp(2), dp(6), dp(2));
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

        rail.addView(new View(this), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        playButton = LauncherUi.actionButton(this, "Jogar", true);
        playButton.setMinimumHeight(dp(50));
        playButton.setOnClickListener(v -> play());
        rail.addView(playButton, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Vertical hairline divider
        View vsep = new View(this);
        vsep.setBackgroundColor(LauncherUi.COL_BORDER);
        shell.addView(vsep, new LinearLayout.LayoutParams(dp(1), ViewGroup.LayoutParams.MATCH_PARENT));

        // Right column: scrollable tab page + pinned bottom controller hint bar
        LinearLayout rightCol = new LinearLayout(this);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        shell.addView(rightCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));

        FrameLayout content = new FrameLayout(this);
        rightCol.addView(content, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        tabPages[TAB_PLAY] = buildPlayTab();
        tabPages[TAB_GRAPHICS] = buildGraphicsTab();
        tabPages[TAB_MODS] = buildModsTab();
        tabPages[TAB_CONTROLS] = buildControlsTab();
        tabPages[TAB_SYSTEM] = buildSavesSystemTab();
        for (View page : tabPages) {
            content.addView(page, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }

        // Bottom console hint bar
        View hsep = new View(this);
        hsep.setBackgroundColor(LauncherUi.COL_BORDER);
        rightCol.addView(hsep, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        hintBar = new LinearLayout(this);
        hintBar.setOrientation(LinearLayout.HORIZONTAL);
        hintBar.setGravity(Gravity.CENTER_VERTICAL);
        hintBar.setBackgroundColor(LauncherUi.COL_RAIL);
        hintBar.setPadding(dp(18), dp(6), dp(18), dp(6));
        rightCol.addView(hintBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36)));

        setContentView(shell);
    }

    private ScrollView wrapScroll(LinearLayout root) {
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(14), dp(20), dp(22));
        ScrollView sv = new ScrollView(this);
        sv.setVerticalScrollBarEnabled(true);
        sv.addView(root, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return sv;
    }

    private void updateHintBar(int tabIdx) {
        if (hintBar == null) return;
        hintBar.removeAllViews();
        hintBar.addView(LauncherUi.hintItem(this, "LB / RB", "Abas"));
        hintBar.addView(LauncherUi.hintItem(this, "D-Pad", "Navegar"));
        if (tabIdx == TAB_GRAPHICS || tabIdx == TAB_CONTROLS) {
            hintBar.addView(LauncherUi.hintItem(this, "< / >", "Ajustar"));
        }
        hintBar.addView(LauncherUi.hintItem(this, "A", "Selecionar"));
        if (tabIdx != TAB_PLAY) {
            hintBar.addView(LauncherUi.hintItem(this, "B", "Início"));
        }
        hintBar.addView(LauncherUi.hintItem(this, "Start", "Jogar"));
    }

    // =========================================================================
    // TAB 1: JOGAR (Continue Save Hero + Folder + Session Summary)
    // =========================================================================
    private View buildPlayTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(LauncherUi.text(this, "Iniciar Skyrim", 20, LauncherUi.COL_TEXT, true));

        // Hero Continue Card (shows real .ess screenshot thumbnail when available)
        LinearLayout hero = LauncherUi.panel(this, root, null);
        ((LinearLayout.LayoutParams) hero.getLayoutParams()).topMargin = dp(10);
        hero.setOrientation(LinearLayout.HORIZONTAL);
        hero.setGravity(Gravity.CENTER_VERTICAL);
        hero.setPadding(dp(14), dp(14), dp(16), dp(14));

        FrameLayout thumbWrap = new FrameLayout(this);
        thumbWrap.setBackground(LauncherUi.rounded(this, LauncherUi.COL_SURFACE_ALT, LauncherUi.COL_BORDER_HI, 1, 10));
        thumbWrap.setClipToOutline(true);
        heroThumb = new ImageView(this);
        heroThumb.setScaleType(ImageView.ScaleType.CENTER_CROP);
        thumbWrap.addView(heroThumb, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(dp(208), dp(117));
        tlp.rightMargin = dp(16);
        hero.addView(thumbWrap, tlp);

        LinearLayout heroInfo = new LinearLayout(this);
        heroInfo.setOrientation(LinearLayout.VERTICAL);

        heroTitle = LauncherUi.text(this, "Pronto para jogar", 17, LauncherUi.COL_TEXT, true);
        heroTitle.setSingleLine(true);
        heroTitle.setEllipsize(TextUtils.TruncateAt.END);
        heroInfo.addView(heroTitle);

        heroSub = LauncherUi.text(this, "Nenhum save encontrado ainda", 12, LauncherUi.COL_SUBTEXT, false);
        heroSub.setPadding(0, dp(3), 0, dp(6));
        heroInfo.addView(heroSub);

        heroPills = new LinearLayout(this);
        heroPills.setOrientation(LinearLayout.HORIZONTAL);
        heroPills.setPadding(0, 0, 0, dp(8));
        heroInfo.addView(heroPills);

        heroMeta = LauncherUi.text(this, "", 11, LauncherUi.COL_MUTED, false);
        heroMeta.setPadding(0, 0, 0, dp(8));
        heroInfo.addView(heroMeta);

        LinearLayout heroBtns = new LinearLayout(this);
        heroBtns.setOrientation(LinearLayout.HORIZONTAL);
        heroBtns.setBaselineAligned(false);
        heroBtns.setGravity(Gravity.CENTER_VERTICAL);
        heroPlayBtn = LauncherUi.actionButton(this, "Continuar aventura", true);
        heroPlayBtn.setMinimumHeight(dp(44));
        heroPlayBtn.setOnClickListener(v -> play());
        addRowButton(heroBtns, heroPlayBtn, 8);

        Button savesJumpBtn = LauncherUi.actionButton(this, "Saves & Backup", false);
        savesJumpBtn.setMinimumHeight(dp(44));
        savesJumpBtn.setOnClickListener(v -> selectTab(TAB_SYSTEM, true));
        addRowButton(heroBtns, savesJumpBtn, 0);
        heroInfo.addView(heroBtns);

        hero.addView(heroInfo, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        // Game folder panel
        LinearLayout folderPanel = LauncherUi.panel(this, root, "Pasta do jogo");
        folderStatus = LauncherUi.text(this, "", 14, LauncherUi.COL_OK, true);
        folderPanel.addView(folderStatus);
        folderText = LauncherUi.text(this, "", 12, LauncherUi.COL_SUBTEXT, false);
        folderText.setPadding(0, dp(4), 0, dp(10));
        folderPanel.addView(folderText);

        Button pick = LauncherUi.actionButton(this, "Escolher pasta do Skyrim", false);
        pick.setOnClickListener(v -> {
            if (hasStorage()) openPicker();
            else { pendingPick = true; requestStorage(); }
        });
        folderPanel.addView(pick, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Session summary panel
        LinearLayout summaryPanel = LauncherUi.panel(this, root, "Resumo da sessão");
        summaryText = LauncherUi.numText(this, "", 13, LauncherUi.COL_TEXT, false);
        summaryText.setLineSpacing(dp(4), 1.0f);
        summaryPanel.addView(summaryText);
        summaryPanel.addView(LauncherUi.divider(this));
        diagText = LauncherUi.text(this, "", 12, LauncherUi.COL_SUBTEXT, false);
        summaryPanel.addView(diagText);

        return wrapScroll(root);
    }

    // =========================================================================
    // TAB 2: GRÁFICOS (Preset Cards + Steppers + Turnip + INI + Advanced)
    // =========================================================================
    private View buildGraphicsTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(LauncherUi.text(this, "Gráficos e desempenho", 20, LauncherUi.COL_TEXT, true));

        // 4 One-click Performance Preset Cards
        TextView pLbl = LauncherUi.text(this, "Perfis rápidos (Adreno 650 / Snapdragon)", 13, LauncherUi.COL_GOLD, true);
        pLbl.setPadding(dp(2), dp(12), 0, dp(7));
        root.addView(pLbl);

        LinearLayout presetRow = new LinearLayout(this);
        presetRow.setOrientation(LinearLayout.HORIZONTAL);
        String[][] pDefs = {
                {"Bateria 30", "540p · 30 FPS", "Menor calor e máxima autonomia"},
                {"Equilibrado 30", "720p · 30 FPS", "Recomendado · HWC + FP16 · 30 cravados"},
                {"Qualidade 30", "720p SGSR · 30 FPS", "SGSR v1 1080p + sombras e distância altos"},
                {"60 FPS Turbo", "540p SGSR · 60 FPS", "SGSR v1 + sombras 512 + grama 85 (Adreno)"}
        };
        for (int i = 0; i < 4; i++) {
            final int idx = i;
            LinearLayout card = new LinearLayout(this);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setPadding(dp(11), dp(10), dp(11), dp(10));
            card.setFocusable(true);
            card.setMinimumHeight(dp(84));
            card.setOnClickListener(v -> applyQuickProfile(idx));

            card.addView(LauncherUi.text(this, pDefs[i][0], 13, LauncherUi.COL_TEXT, true));
            TextView tag = LauncherUi.numText(this, pDefs[i][1], 11, LauncherUi.COL_GOLD_HI, true);
            tag.setPadding(0, dp(3), 0, dp(3));
            card.addView(tag);
            TextView desc = LauncherUi.text(this, pDefs[i][2], 10, LauncherUi.COL_SUBTEXT, false);
            card.addView(desc);

            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            if (i < 3) clp.rightMargin = dp(8);
            presetRow.addView(card, clp);
            presetCards[i] = card;
        }
        root.addView(presetRow, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        refreshPresetCardHighlight();

        // Display & Frame pacing panel
        LinearLayout displayPanel = LauncherUi.panel(this, root, "Tela e cadência de quadros");
        aspectStepper = addStepper(displayPanel, "aspect", "Proporção", null, ASPECTS, 0, pos -> {
            int oldIdx = resStepper != null ? resStepper.getSelected() : 0;
            int[][] prevModes = modes(prefs.getInt("aspectShown", 0));
            int oldH = prevModes[Math.min(oldIdx, prevModes.length - 1)][1];
            int[][] nm = modes(pos);
            int pick = findModeForHeight(nm, oldH);
            if (resStepper != null) resStepper.setItems(modeNames(nm), pick, false);
            prefs.edit().putInt("aspectShown", pos).putInt("res", pick).apply();
            markCustomProfile();
            refreshSummary();
        });
        int[][] curModes = modes(aspectStepper.getSelected());
        int defRes = findModeForHeight(curModes, 720);
        resStepper = addStepper(displayPanel, "res", "Resolução interna",
                "720p com HWC faz upscale para 1080p em 0 ms na GPU", modeNames(curModes), defRes, pos -> {
                    markCustomProfile();
                    refreshSummary();
                });
        prefs.edit().putInt("aspectShown", aspectStepper.getSelected()).apply();

        addStepper(displayPanel, "fps_limit", "Limite de FPS",
                "30 FPS trava divisão exata 4:1 em telas 120 Hz + Havok 0.0333", FPS_LIMITS, 2, pos -> {
                    markCustomProfile();
                    refreshSummary();
                });
        addStepper(displayPanel, "fps_mode", "Contador de FPS na tela", null, FPS_MODES, 1, pos -> refreshSummary());
        addStepper(displayPanel, "fps_corner", "Posição do contador", null, FPS_CORNERS, 0, null);

        // Vulkan Driver panel
        LinearLayout driverPanel = LauncherUi.panel(this, root, "Driver Vulkan (Adreno / Turnip)");
        driverGpuText = LauncherUi.text(this, "GPU: inicie o jogo uma vez para detectar", 13, LauncherUi.COL_TEXT, true);
        driverPanel.addView(driverGpuText);

        driverStepper = new LauncherUi.StepperRow(this, "Driver ativo", null,
                new String[]{"Sistema (Padrão)"}, 0, pos -> {
            String chosenId = (pos > 0 && pos - 1 < drivers.size()) ? drivers.get(pos - 1).id : "";
            prefs.edit().putString("vulkan_driver", chosenId).apply();
            updateDriverSelectionDetails();
            refreshSummary();
        });
        driverPanel.addView(driverStepper.root);

        driverMetaText = LauncherUi.text(this, "", 11, LauncherUi.COL_SUBTEXT, false);
        driverMetaText.setPadding(dp(6), dp(2), dp(6), dp(6));
        driverPanel.addView(driverMetaText);

        driverAlertText = LauncherUi.text(this, "", 12, LauncherUi.COL_OK, false);
        driverAlertText.setPadding(dp(6), dp(2), dp(6), dp(6));
        driverAlertText.setVisibility(View.GONE);
        driverPanel.addView(driverAlertText);

        LinearLayout drvBtns = new LinearLayout(this);
        drvBtns.setOrientation(LinearLayout.HORIZONTAL);
        drvBtns.setBaselineAligned(false);
        drvBtns.setGravity(Gravity.CENTER_VERTICAL);
        drvBtns.setPadding(0, dp(4), 0, dp(2));

        importDriverBtn = LauncherUi.actionButton(this, "Importar Turnip", true);
        importDriverBtn.setOnClickListener(v -> {
            if (busyDriver) return;
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, REQ_DRIVER_IMPORT);
        });
        addRowButton(drvBtns, importDriverBtn, 8);

        exportDriverBtn = LauncherUi.actionButton(this, "Exportar .zip", false);
        exportDriverBtn.setOnClickListener(v -> {
            DriverManager.DriverInfo cur = selectedDriver();
            if (busyDriver || cur == null) return;
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/zip");
            i.putExtra(Intent.EXTRA_TITLE, cur.id + ".zip");
            startActivityForResult(i, REQ_DRIVER_EXPORT);
        });
        addRowButton(drvBtns, exportDriverBtn, 8);

        deleteDriverBtn = LauncherUi.actionButton(this, "Remover", false);
        deleteDriverBtn.setTextColor(LauncherUi.COL_ERR);
        deleteDriverBtn.setOnClickListener(v -> confirmDeleteDriver());
        addRowButton(drvBtns, deleteDriverBtn, 8);

        clearCacheGfxBtn = LauncherUi.actionButton(this, "Limpar Shaders", false);
        clearCacheGfxBtn.setOnClickListener(v -> clearShadersAsync(true));
        addRowButton(drvBtns, clearCacheGfxBtn, 0);
        driverPanel.addView(drvBtns);

        // Quality & Skyrim.ini Quick Editor panel
        LinearLayout qualPanel = LauncherUi.panel(this, root, "Qualidade visual e Skyrim.ini");
        addStepper(qualPanel, "preset", "Template INI base", null, PRESETS, 1, pos -> {
            applyIniTemplate(pos);
            markCustomProfile();
            refreshSummary();
        });
        addStepper(qualPanel, "texq", "Qualidade de texturas", null, TEXQ, 1, p -> markCustomProfile());
        addStepper(qualPanel, "shadow", "Detalhe de sombras", null, SHADOW, 2, p -> markCustomProfile());
        addStepper(qualPanel, "aniso", "Filtro anisotrópico", null, ANISO, 2, p -> markCustomProfile());
        addStepper(qualPanel, "aa", "Antialiasing (MSAA)", null, AA, 0, p -> markCustomProfile());
        addStepper(qualPanel, "decals", "Decals", null, DECALS, 1, p -> markCustomProfile());
        addStepper(qualPanel, "blur", "Radial blur", null, BLUR, 1, p -> markCustomProfile());
        addStepper(qualPanel, "fade", "Distância de fade (NPCs/objetos)", null, FADE, 1, p -> markCustomProfile());

        qualPanel.addView(LauncherUi.divider(this));
        addStepper(qualPanel, "cam_preset", "Câmera 3ª Pessoa",
                "Enquadramento sobre o ombro no Skyrim.ini (0 FPS)", CAM_PRESETS, 1, null);
        fovSlider = new LauncherUi.SliderRow(this, "Campo de visão (FOV)",
                "Ajusta fDefaultWorldFOV e fDefault1stPersonFOV no Skyrim.ini",
                65, 105, 5, prefs.getInt("ini_fov", 80), "°",
                val -> prefs.edit().putInt("ini_fov", val).apply());
        qualPanel.addView(fovSlider.root);

        grassSlider = new LauncherUi.SliderRow(this, "Espaçamento da grama (iMinGrassSize)",
                "Valor maior = menos overdraw na GPU (recomendado 60–75)",
                20, 100, 5, prefs.getInt("ini_grass", 65), "",
                val -> prefs.edit().putInt("ini_grass", val).apply());
        qualPanel.addView(grassSlider.root);

        addSwitch(qualPanel, "fxaa", "FXAA", "Suavização pós-processada leve", false, null);
        addSwitch(qualPanel, "ini_skip_intro", "Pular intro da Bethesda",
                "Inicia direto no menu principal (sIntroSequence vazio)", true, null);
        addSwitch(qualPanel, "perf_60fps", "Otimizações Mobile (SD865 / Adreno)",
                "Desativa árvores com skinning CPU, reflexos pesados d'água e limita partículas", true, null);

        Button resetIniBtn = LauncherUi.actionButton(this, "Restaurar INI padrão", false);
        resetIniBtn.setOnClickListener(v -> confirmResetIni());
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.topMargin = dp(8);
        qualPanel.addView(resetIniBtn, rlp);

        // Collapsible Advanced Adreno / Turnip panel
        LinearLayout advHeader = LauncherUi.panel(this, root, null);
        ((LinearLayout.LayoutParams) advHeader.getLayoutParams()).topMargin = dp(12);
        LinearLayout advToggle = new LinearLayout(this);
        advToggle.setOrientation(LinearLayout.HORIZONTAL);
        advToggle.setGravity(Gravity.CENTER_VERTICAL);
        advToggle.setMinimumHeight(dp(46));
        advToggle.setPadding(dp(4), dp(4), dp(4), dp(4));
        advToggle.setBackground(LauncherUi.interactiveBg(this, Color.TRANSPARENT, LauncherUi.COL_SURFACE_ALT, 8, false));
        advToggle.setFocusable(true);

        advancedToggleLabel = LauncherUi.text(this, "Avançado — Adreno 650 / Turnip  ▸", 14, LauncherUi.COL_GOLD, true);
        advToggle.addView(advancedToggleLabel, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        advToggle.addView(LauncherUi.text(this, "Toque para expandir", 11, LauncherUi.COL_SUBTEXT, false));
        advHeader.addView(advToggle);

        advancedContainer = new LinearLayout(this);
        advancedContainer.setOrientation(LinearLayout.VERTICAL);
        advancedContainer.setVisibility(View.GONE);
        advancedContainer.addView(LauncherUi.divider(this));
        addSwitch(advancedContainer, "adv_hwc", "Upscaling Hardware HWC (0 ms)",
                "Usa compositor MDP do Snapdragon para escalar 720p -> 1080p sem custo de GPU", true,
                val -> { if (val) setSwitch("adv_sgsr", false); refreshSummary(); });
        addSwitch(advancedContainer, "adv_sgsr", "Qualcomm SGSR v1 (Upscaler Nitidez)",
                "Shader edge-aware 1-pass (Adreno): nitidez próxima a 1080p rodando em 540p/720p (~0.4 ms)", false,
                val -> { if (val) setSwitch("adv_hwc", false); refreshSummary(); });
        addSwitch(advancedContainer, "adv_r11g11b10f", "HDR Compacto R11G11B10F (Exp.)",
                "Experimental: remove canal Alpha/Sign do HDR (ganho <1 FPS; pode causar rastro azul ao atacar)", false, null);
        addSwitch(advancedContainer, "adv_fp16", "Shaders FP16 (RelaxedPrecision)",
                "Executa ALU segura de Pixel Shaders em meia precisão (2× throughput no Adreno)", true, null);
        addSwitch(advancedContainer, "gpu_turbo", "Performance Hint Adreno (ADPF)",
                "Reporta tempo de quadro ao Android + mantém clock KGSL dinâmico destravado", true,
                val -> refreshSummary());
        addSwitch(advancedContainer, "vsync", "Sincronização vertical (VSync)",
                "Desligado usa MAILBOX sem tearing e sem quedas 60→30", false, null);
        addSwitch(advancedContainer, "adv_tu_noconform", "Turnip Fast-Path (TU_DEBUG=noconform)",
                "Ativa caminho rápido no Mesa Turnip para melhor taxa de quadros", true, null);
        advHeader.addView(advancedContainer);

        advToggle.setOnClickListener(v -> {
            advancedOpen = !advancedOpen;
            advancedContainer.setVisibility(advancedOpen ? View.VISIBLE : View.GONE);
            advancedToggleLabel.setText(advancedOpen
                    ? "Avançado — Adreno 650 / Turnip  ▾"
                    : "Avançado — Adreno 650 / Turnip  ▸");
        });

        return wrapScroll(root);
    }

    // =========================================================================
    // TAB 3: MODS (Search + Conflict Detector + Sizes + Load Order + Masters)
    // =========================================================================
    private View buildModsTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(LauncherUi.text(this, "Mods e ordem de carga", 20, LauncherUi.COL_TEXT, true));

        LinearLayout headPanel = LauncherUi.panel(this, root, "Gerenciador VFS e plugins (.esm / .esp)");
        modsSummaryText = LauncherUi.numText(this, "Escolha a pasta do jogo para carregar os mods.", 13,
                LauncherUi.COL_TEXT, false);
        headPanel.addView(modsSummaryText);
        modsAlertText = LauncherUi.text(this, "", 12, LauncherUi.COL_WARN, false);
        modsAlertText.setPadding(0, dp(4), 0, dp(6));
        modsAlertText.setVisibility(View.GONE);
        headPanel.addView(modsAlertText);

        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setBaselineAligned(false);
        actions.setGravity(Gravity.CENTER_VERTICAL);
        actions.setPadding(0, dp(6), 0, dp(10));

        importModBtn = LauncherUi.actionButton(this, "Importar .zip/.esp", true);
        importModBtn.setOnClickListener(v -> {
            if (importingMod) return;
            if (!hasStorage()) { pendingModImport = true; requestStorage(); return; }
            openModPicker();
        });
        addRowButton(actions, importModBtn, 8);

        importModFolderBtn = LauncherUi.actionButton(this, "Importar Pasta", false);
        importModFolderBtn.setOnClickListener(v -> {
            if (importingMod) return;
            if (!hasStorage()) { pendingModFolderImport = true; requestStorage(); return; }
            openModFolderPicker();
        });
        addRowButton(actions, importModFolderBtn, 8);

        Button sortBtn = LauncherUi.actionButton(this, "Ordenar ESMs", false);
        sortBtn.setOnClickListener(v -> {
            ModManager.sortMastersFirst(plugins);
            persistMods();
            renderModsList();
        });
        addRowButton(actions, sortBtn, 8);

        disableHighResBtn = LauncherUi.actionButton(this, "Desativar HighRes", false);
        disableHighResBtn.setOnClickListener(v -> {
            for (ModManager.Plugin p : plugins) if (p.isHighResPack) p.enabled = false;
            persistMods();
            renderModsList();
        });
        addRowButton(actions, disableHighResBtn, 0);
        headPanel.addView(actions);

        // Search filter input
        EditText search = new EditText(this);
        search.setHint("Filtrar mods ou plugins...");
        search.setHintTextColor(LauncherUi.COL_MUTED);
        search.setTextColor(LauncherUi.COL_TEXT);
        search.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        search.setSingleLine(true);
        search.setBackground(LauncherUi.interactiveBg(this, LauncherUi.COL_SURFACE_ALT,
                LauncherUi.COL_SURFACE_HI, 10, true));
        search.setPadding(dp(12), dp(10), dp(12), dp(10));
        search.setMinimumHeight(dp(44));
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                modSearchQuery = s != null ? s.toString().trim().toLowerCase(Locale.US) : "";
                renderModsList();
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        headPanel.addView(search, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        modPackagesContainer = LauncherUi.panel(this, root, "Mods instalados (embaixo = maior prioridade)");
        modsListContainer = LauncherUi.panel(this, root, "Plugins e ordem de carga (.esm / .esp)");
        return wrapScroll(root);
    }

    // =========================================================================
    // TAB 4: CONTROLES (Live Gamepad Tester + Tuning + In-Game Combos)
    // =========================================================================
    private View buildControlsTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(LauncherUi.text(this, "Controles e atalhos", 20, LauncherUi.COL_TEXT, true));

        LinearLayout padPanel = LauncherUi.panel(this, root, "Testador de controle ao vivo");
        padStatusText = LauncherUi.text(this, "", 13, LauncherUi.COL_TEXT, true);
        padStatusText.setPadding(0, 0, 0, dp(6));
        padPanel.addView(padStatusText);

        gamepadView = new GamepadTestView(this);
        gamepadView.setDeadzonePct(DEADZONE_V[Math.min(prefs.getInt("deadzone", 2), DEADZONE_V.length - 1)]);
        gamepadView.setNintendoSwap(prefs.getBoolean("nintendo", false));
        padPanel.addView(gamepadView, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout cfgPanel = LauncherUi.panel(this, root, "Ajustes do gamepad e touch");
        addStepper(cfgPanel, "deadzone", "Zona morta dos analógicos",
                "Círculo âmbar no testador acima mostra a área morta ativa", DEADZONES, 2, pos -> {
                    if (gamepadView != null) gamepadView.setDeadzonePct(DEADZONE_V[pos]);
                });
        addSwitch(cfgPanel, "nintendo", "Layout Nintendo (trocar A/B e X/Y)",
                "Inverte botões frontais para controles estilo Switch", false, val -> {
                    if (gamepadView != null) gamepadView.setNintendoSwap(val);
                });
        addSwitch(cfgPanel, "invert_y", "Inverter eixo Y da câmera",
                "Inverte olhar para cima/baixo no analógico direito", false, null);
        addSwitch(cfgPanel, "rumble", "Vibração (Rumble)",
                "Feedback tátil no controle quando suportado", true, null);
        cfgPanel.addView(LauncherUi.divider(this));
        addSwitch(cfgPanel, "touch", "Ativar overlay touch",
                "Botões virtuais e analógico na tela", true, null);
        addSwitch(cfgPanel, "auto_hide_touch", "Ocultar touch ao usar controle físico",
                "Esconde botões virtuais automaticamente; tocar na tela reexibe", true, null);

        LinearLayout comboPanel = LauncherUi.panel(this, root, "Lock-On & Atalhos rápidos in-game");
        addSwitch(comboPanel, "lockon", "Lock-On Dark Souls (R3)",
                "Clique no analógico direito (R3) trava no inimigo; stick direito troca de alvo", true, null);
        addSwitch(comboPanel, "pad_combos", "Ativar combos com Select",
                "Segure Select + botão abaixo durante o jogo para ações instantâneas", true, null);
        comboPanel.addView(LauncherUi.divider(this));
        addComboInfoRow(comboPanel, "R3 / Stick Dir", "Travar/Destravar inimigo · Trocar alvo (Lock-On)");
        addComboInfoRow(comboPanel, "Select + Start", "Abrir/Fechar Menu Rápido In-Game");
        addComboInfoRow(comboPanel, "Select + LB", "Quicksave (F5)");
        addComboInfoRow(comboPanel, "Select + RB", "Quickload (F9)");
        addComboInfoRow(comboPanel, "Select + Y", "Alternar contador de FPS (Off / FPS / FPS + ms)");
        addComboInfoRow(comboPanel, "Select + X", "Abrir Console (~) + Teclado virtual");

        return wrapScroll(root);
    }

    private void addComboInfoRow(LinearLayout panel, String combo, String desc) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(4), dp(5), dp(4), dp(5));

        TextView cap = LauncherUi.numText(this, combo, 11, LauncherUi.COL_GOLD_HI, true);
        cap.setBackground(LauncherUi.rounded(this, LauncherUi.COL_SURFACE_ALT, LauncherUi.COL_BORDER_HI, 1, 6));
        cap.setPadding(dp(8), dp(3), dp(8), dp(3));
        cap.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(dp(106), ViewGroup.LayoutParams.WRAP_CONTENT);
        clp.rightMargin = dp(12);
        row.addView(cap, clp);

        row.addView(LauncherUi.text(this, desc, 13, LauncherUi.COL_TEXT, false));
        panel.addView(row);
    }

    // =========================================================================
    // TAB 5: SAVES & SISTEMA (Saves w/ Thumbnails + Diagnostics + Storage + Updates)
    // =========================================================================
    private View buildSavesSystemTab() {
        LinearLayout root = new LinearLayout(this);
        root.addView(LauncherUi.text(this, "Saves e diagnóstico do sistema", 20, LauncherUi.COL_TEXT, true));

        // Saves manager panel
        LinearLayout savesHead = LauncherUi.panel(this, root, "Gerenciador de saves (.ess)");
        savesSummaryText = LauncherUi.numText(this, "Carregando saves...", 13, LauncherUi.COL_TEXT, false);
        savesHead.addView(savesSummaryText);
        savesAlertText = LauncherUi.text(this, "", 12, LauncherUi.COL_OK, false);
        savesAlertText.setPadding(0, dp(4), 0, dp(4));
        savesAlertText.setVisibility(View.GONE);
        savesHead.addView(savesAlertText);

        LinearLayout saveBtns = new LinearLayout(this);
        saveBtns.setOrientation(LinearLayout.HORIZONTAL);
        saveBtns.setBaselineAligned(false);
        saveBtns.setGravity(Gravity.CENTER_VERTICAL);
        saveBtns.setPadding(0, dp(8), 0, dp(6));

        Button backupBtn = LauncherUi.actionButton(this, "Backup (.zip)", true);
        backupBtn.setOnClickListener(v -> {
            if (busySave || !folderReady) return;
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/zip");
            i.putExtra(Intent.EXTRA_TITLE, "skyrim_saves_backup.zip");
            startActivityForResult(i, REQ_SAVE_BACKUP);
        });
        addRowButton(saveBtns, backupBtn, 8);

        Button restoreBtn = LauncherUi.actionButton(this, "Restaurar (.zip)", false);
        restoreBtn.setOnClickListener(v -> {
            if (busySave || !folderReady) return;
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, REQ_SAVE_RESTORE);
        });
        addRowButton(saveBtns, restoreBtn, 8);

        Button cleanAutoBtn = LauncherUi.actionButton(this, "Limpar Autosaves", false);
        cleanAutoBtn.setOnClickListener(v -> confirmCleanAutosaves());
        addRowButton(saveBtns, cleanAutoBtn, 0);
        savesHead.addView(saveBtns);

        savesHead.addView(LauncherUi.divider(this));
        savesListContainer = new LinearLayout(this);
        savesListContainer.setOrientation(LinearLayout.VERTICAL);
        savesHead.addView(savesListContainer);

        // Session diagnostics panel
        LinearLayout diagPanel = LauncherUi.panel(this, root, "Diagnóstico da última sessão (log.txt)");
        sessionStatsText = LauncherUi.numText(this, "Inicie o jogo uma vez para coletar telemetria.", 13,
                LauncherUi.COL_TEXT, false);
        sessionStatsText.setLineSpacing(dp(4), 1.0f);
        diagPanel.addView(sessionStatsText);

        sessionAlertsText = LauncherUi.text(this, "", 11, LauncherUi.COL_WARN, false);
        sessionAlertsText.setPadding(0, dp(8), 0, dp(6));
        sessionAlertsText.setVisibility(View.GONE);
        diagPanel.addView(sessionAlertsText);

        Button exportLogBtn = LauncherUi.actionButton(this, "Exportar log.txt", false);
        exportLogBtn.setOnClickListener(v -> {
            if (!folderReady) return;
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("text/plain");
            i.putExtra(Intent.EXTRA_TITLE, "skyrim_port_log.txt");
            startActivityForResult(i, REQ_LOG_EXPORT);
        });
        LinearLayout.LayoutParams elp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        elp.topMargin = dp(8);
        diagPanel.addView(exportLogBtn, elp);

        // Storage & Updates panel
        LinearLayout sysPanel = LauncherUi.panel(this, root, "Armazenamento e atualizações");
        storageBar = new LauncherUi.StorageBarView(this);
        LinearLayout.LayoutParams sblp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(12));
        sblp.bottomMargin = dp(8);
        sysPanel.addView(storageBar, sblp);

        storageLegendText = LauncherUi.numText(this, "Calculando uso de disco...", 12, LauncherUi.COL_SUBTEXT, false);
        storageLegendText.setLineSpacing(dp(3), 1.0f);
        sysPanel.addView(storageLegendText);

        LinearLayout sysBtns = new LinearLayout(this);
        sysBtns.setOrientation(LinearLayout.HORIZONTAL);
        sysBtns.setBaselineAligned(false);
        sysBtns.setGravity(Gravity.CENTER_VERTICAL);
        sysBtns.setPadding(0, dp(10), 0, dp(4));

        Button clearCacheBtn = LauncherUi.actionButton(this, "Limpar Cache de Shaders", false);
        clearCacheBtn.setOnClickListener(v -> clearShadersAsync(false));
        addRowButton(sysBtns, clearCacheBtn, 8);

        checkUpdateBtn = LauncherUi.actionButton(this, "Verificar Atualizações (GitHub)", false);
        checkUpdateBtn.setOnClickListener(v -> checkGithubUpdateAsync());
        addRowButton(sysBtns, checkUpdateBtn, 0);
        sysPanel.addView(sysBtns);

        updateStatusText = LauncherUi.text(this, "", 12, LauncherUi.COL_SUBTEXT, false);
        updateStatusText.setPadding(0, dp(6), 0, 0);
        updateStatusText.setVisibility(View.GONE);
        sysPanel.addView(updateStatusText);

        return wrapScroll(root);
    }

    // ---- Widget registration helpers ----
    private LauncherUi.StepperRow addStepper(LinearLayout panel, String key, String label, String subtitle,
                                             String[] items, int def, LauncherUi.OnIntChange cb) {
        int saved = Math.max(0, Math.min(prefs.getInt(key, def), items.length - 1));
        LauncherUi.StepperRow row = new LauncherUi.StepperRow(this, label, subtitle, items, saved, idx -> {
            prefs.edit().putInt(key, idx).apply();
            if (cb != null) cb.onChange(idx);
        });
        panel.addView(row.root);
        steppers.put(key, row);
        return row;
    }

    private Switch addSwitch(LinearLayout panel, String key, String label, String subtitle,
                             boolean def, LauncherUi.OnBoolChange cb) {
        boolean saved = prefs.getBoolean(key, def);
        Switch sw = LauncherUi.switchRow(this, panel, label, subtitle, saved, val -> {
            prefs.edit().putBoolean(key, val).apply();
            if (cb != null) cb.onChange(val);
        });
        switches.put(key, sw);
        return sw;
    }

    private void addRowButton(LinearLayout row, View btn, int marginRightDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = dp(marginRightDp);
        row.addView(btn, lp);
    }

    // ---- Tab switching ----
    private void selectTab(int idx, boolean focusContent) {
        currentTab = idx;
        for (int i = 0; i < TAB_COUNT; i++) {
            boolean active = (i == idx);
            tabPages[i].setVisibility(active ? View.VISIBLE : View.GONE);
            tabButtons[i].setBackground(LauncherUi.interactiveBg(this,
                    active ? LauncherUi.COL_GOLD_DIM : Color.TRANSPARENT,
                    LauncherUi.COL_SURFACE_HI, 12, active));
            tabLabels[i].setTextColor(active ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_TEXT);
            tabLabels[i].setCompoundDrawablesWithIntrinsicBounds(
                    LauncherUi.icon(this, TAB_ICONS[i], 17, active ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_SUBTEXT),
                    null, null, null);
        }
        updateHintBar(idx);
        if (idx == TAB_PLAY) refreshSummary();
        if (idx == TAB_MODS) renderModsList();
        if (idx == TAB_CONTROLS) refreshControllers();
        if (idx == TAB_SYSTEM) refreshSystemTabAsync();
        if (focusContent) {
            if (idx == TAB_MODS && importModBtn != null) importModBtn.requestFocus();
            else tabPages[idx].requestFocus();
        }
    }

    // ---- Quick Profiles & Presets ----
    private void applyQuickProfile(int idx) {
        int[][] curModes = modes(sel("aspect"));
        int hTarget = (idx == 0 || idx == 3) ? 540 : 720;
        int resIdx = findModeForHeight(curModes, hTarget);
        setStepper("res", resIdx);
        setStepper("fps_limit", idx == 3 ? 6 : 2); // 60 FPS (2:1 @ 120 Hz) vs 30 FPS (4:1)
        setSwitch("vsync", false);
        setSwitch("adv_hwc", idx <= 1);
        setSwitch("adv_sgsr", idx >= 2); // Qualcomm SGSR v1 for Qualidade 30 & 60 FPS Turbo
        setSwitch("adv_r11g11b10f", false);
        setSwitch("adv_fp16", true);
        setSwitch("gpu_turbo", true);
        setSwitch("perf_60fps", true);

        if (idx == 0) { // Bateria 30
            setStepper("preset", 0);
            setStepper("texq", 1); setStepper("shadow", 1); setStepper("aniso", 0);
            setStepper("aa", 0); setStepper("decals", 0); setStepper("blur", 0); setStepper("fade", 0);
            setSwitch("fxaa", false);
            if (grassSlider != null) grassSlider.setValue(75);
            prefs.edit().putInt("ini_grass", 75).apply();
        } else if (idx == 1) { // Equilibrado 30 (default Adreno 650 sweet spot)
            setStepper("preset", 1);
            setStepper("texq", 1); setStepper("shadow", 2); setStepper("aniso", 2);
            setStepper("aa", 0); setStepper("decals", 1); setStepper("blur", 1); setStepper("fade", 1);
            setSwitch("fxaa", false);
            if (grassSlider != null) grassSlider.setValue(65);
            prefs.edit().putInt("ini_grass", 65).apply();
        } else if (idx == 2) { // Qualidade 30 (720p + SGSR v1 -> 1080p)
            setStepper("preset", 2);
            setStepper("texq", 2); setStepper("shadow", 3); setStepper("aniso", 3);
            setStepper("aa", 0); setStepper("decals", 2); setStepper("blur", 1); setStepper("fade", 2);
            setSwitch("fxaa", true);
            if (grassSlider != null) grassSlider.setValue(50);
            prefs.edit().putInt("ini_grass", 50).apply();
        } else { // 60 FPS Turbo (540p + SGSR v1 -> 1080p, Adreno 650 max framerate)
            setStepper("preset", 0);
            setStepper("texq", 1); setStepper("shadow", 1); setStepper("aniso", 1);
            setStepper("aa", 0); setStepper("decals", 0); setStepper("blur", 0); setStepper("fade", 0);
            setSwitch("fxaa", false);
            if (grassSlider != null) grassSlider.setValue(85);
            prefs.edit().putInt("ini_grass", 85).apply();
        }
        prefs.edit().putInt("profile_card", idx).putInt("appliedPreset", -1).apply();
        saveChoices();
        refreshPresetCardHighlight();
        refreshSummary();
    }

    private void applyIniTemplate(int p) {
        int[] tex = {1, 1, 2, 2}, shadow = {1, 2, 3, 4}, decals = {0, 1, 2, 3}, blur = {0, 1, 2, 2},
                fade = {0, 1, 2, 3}, aa = {0, 0, 2, 3}, aniso = {0, 2, 3, 4};
        setStepper("texq", tex[p]);
        setStepper("shadow", shadow[p]);
        setStepper("decals", decals[p]);
        setStepper("blur", blur[p]);
        setStepper("fade", fade[p]);
        setStepper("aa", aa[p]);
        setStepper("aniso", aniso[p]);
        setSwitch("fxaa", false);
        prefs.edit().putInt("appliedPreset", -1).apply();
    }

    private void markCustomProfile() {
        prefs.edit().putInt("profile_card", -1).apply();
        refreshPresetCardHighlight();
    }

    private void refreshPresetCardHighlight() {
        int cur = prefs.getInt("profile_card", 1);
        for (int i = 0; i < presetCards.length; i++) {
            if (presetCards[i] != null) {
                presetCards[i].setBackground(LauncherUi.selectableCardBg(this, cur == i));
            }
        }
    }

    private void setStepper(String key, int idx) {
        LauncherUi.StepperRow s = steppers.get(key);
        if (s != null) s.setSelected(idx, false);
        prefs.edit().putInt(key, idx).apply();
    }

    private void setSwitch(String key, boolean val) {
        Switch sw = switches.get(key);
        if (sw != null) sw.setChecked(val);
        prefs.edit().putBoolean(key, val).apply();
    }

    private void confirmResetIni() {
        new AlertDialog.Builder(this)
                .setTitle("Restaurar INI padrão")
                .setMessage("Recriar Skyrim.ini e SkyrimPrefs.ini com o perfil Equilibrado 30 FPS (FOV 80°, grama 65)?")
                .setNegativeButton("Cancelar", null)
                .setPositiveButton("Restaurar", (d, w) -> {
                    String folder = prefs.getString("folder", null);
                    if (folder != null) {
                        File iniDir = new File(folder, "port/save/Documents/My Games/Skyrim");
                        new File(iniDir, "Skyrim.ini").delete();
                        new File(iniDir, "SkyrimPrefs.ini").delete();
                    }
                    if (fovSlider != null) fovSlider.setValue(80);
                    prefs.edit().putInt("ini_fov", 80).apply();
                    setSwitch("ini_skip_intro", true);
                    applyQuickProfile(1);
                }).show();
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
            showModAlert("Escolha primeiro a pasta do Skyrim na aba Jogar.", LauncherUi.COL_ERR);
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
            showModAlert("Escolha primeiro a pasta do Skyrim na aba Jogar.", LauncherUi.COL_ERR);
            return;
        }
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_MOD_FOLDER);
    }

    private void showModAlert(String msg, int color) {
        if (modsAlertText == null) return;
        modsAlertText.setText(msg);
        modsAlertText.setTextColor(color);
        modsAlertText.setVisibility(View.VISIBLE);
    }

    private void setImportingState(boolean active, String msg, int color) {
        importingMod = active;
        if (importModBtn != null) importModBtn.setEnabled(!active);
        if (importModFolderBtn != null) importModFolderBtn.setEnabled(!active);
        if (playButton != null) playButton.setEnabled(!active && folderReady);
        if (heroPlayBtn != null) heroPlayBtn.setEnabled(!active && folderReady);
        if (msg != null) showModAlert(msg, color);
    }

    private void startAsyncModImport(final Runnable task) {
        setImportingState(true, "Iniciando importação do mod...", LauncherUi.COL_GOLD_HI);
        new Thread(() -> {
            try {
                task.run();
            } catch (final Throwable t) {
                runOnUiThread(() -> setImportingState(false,
                        "Falha ao importar mod: " + (t.getMessage() != null ? t.getMessage() : t.toString()),
                        LauncherUi.COL_ERR));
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
            setImportingState(false, "Importado: " + r.summary, LauncherUi.COL_OK);
            renderModsList();
            triggerAsyncModAnalysis(gameDir);
        });
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null) return;
        final String folder = prefs.getString("folder", null);
        if (req == REQ_FOLDER) {
            if (data.getData() == null) return;
            String path = treeToPath(data.getData());
            if (path == null) {
                folderStatus.setText("Local inválido: selecione uma pasta no armazenamento interno ou cartão SD.");
                folderStatus.setTextColor(LauncherUi.COL_ERR);
                return;
            }
            prefs.edit().putString("folder", path).apply();
            refreshAll();
            if (!askedAllFiles && !hasAllFiles() && unreadable(checkFolder(path))) {
                askedAllFiles = true;
                requestAllFiles();
            }
        } else if (req == REQ_MOD && folder != null) {
            final List<Uri> uris = new ArrayList<>();
            if (data.getClipData() != null) {
                for (int i = 0; i < data.getClipData().getItemCount(); i++) {
                    Uri u = data.getClipData().getItemAt(i).getUri();
                    if (u != null) uris.add(u);
                }
            } else if (data.getData() != null) uris.add(data.getData());
            if (uris.isEmpty()) return;
            final File gameDir = new File(folder);
            startAsyncModImport(() -> {
                try {
                    ModManager.ImportResult r = ModManager.importModUris(getContentResolver(), uris, gameDir, getCacheDir(),
                            msg -> runOnUiThread(() -> showModAlert(msg, LauncherUi.COL_GOLD_HI)));
                    finishModImport(gameDir, r);
                } catch (final Exception ex) {
                    runOnUiThread(() -> setImportingState(false, "Falha ao importar mod: " + ex.getMessage(), LauncherUi.COL_ERR));
                }
            });
        } else if (req == REQ_MOD_FOLDER && folder != null && data.getData() != null) {
            final String srcPath = treeToPath(data.getData());
            if (srcPath == null) {
                showModAlert("Selecione uma pasta no armazenamento interno ou cartão SD.", LauncherUi.COL_ERR);
                return;
            }
            final File gameDir = new File(folder);
            final File srcDir = new File(srcPath);
            startAsyncModImport(() -> {
                try {
                    ModManager.ImportResult r = ModManager.importModFolder(srcDir, gameDir,
                            msg -> runOnUiThread(() -> showModAlert(msg, LauncherUi.COL_GOLD_HI)));
                    finishModImport(gameDir, r);
                } catch (final Exception ex) {
                    runOnUiThread(() -> setImportingState(false, "Falha ao importar pasta: " + ex.getMessage(), LauncherUi.COL_ERR));
                }
            });
        } else if (req == REQ_DRIVER_IMPORT && data.getData() != null) {
            final Uri uri = data.getData();
            setDriverBusy(true, "Importando e validando driver Vulkan...", LauncherUi.COL_GOLD_HI);
            new Thread(() -> {
                try {
                    final DriverManager.DriverInfo info = DriverManager.importDriverUri(
                            LauncherActivity.this, getContentResolver(), uri);
                    runOnUiThread(() -> {
                        prefs.edit().putString("vulkan_driver", info.id).apply();
                        setDriverBusy(false, "Driver instalado e selecionado: " + info.dropdownLabel(), LauncherUi.COL_OK);
                        refreshDrivers();
                        refreshSummary();
                    });
                } catch (final Throwable t) {
                    runOnUiThread(() -> setDriverBusy(false,
                            "Erro ao importar driver: " + (t.getMessage() != null ? t.getMessage() : t.toString()),
                            LauncherUi.COL_ERR));
                }
            }, "driver-import").start();
        } else if (req == REQ_DRIVER_EXPORT && data.getData() != null) {
            final Uri destUri = data.getData();
            final DriverManager.DriverInfo cur = selectedDriver();
            if (cur == null) return;
            setDriverBusy(true, "Exportando " + cur.name + "...", LauncherUi.COL_GOLD_HI);
            new Thread(() -> {
                try {
                    final int count = DriverManager.exportDriverToUri(getContentResolver(), cur, destUri);
                    runOnUiThread(() -> setDriverBusy(false,
                            "Driver exportado (" + count + " arquivo(s)): " + cur.name, LauncherUi.COL_OK));
                } catch (final Throwable t) {
                    runOnUiThread(() -> setDriverBusy(false,
                            "Erro ao exportar driver: " + (t.getMessage() != null ? t.getMessage() : t.toString()),
                            LauncherUi.COL_ERR));
                }
            }, "driver-export").start();
        } else if (req == REQ_SAVE_BACKUP && folder != null && data.getData() != null) {
            final Uri destUri = data.getData();
            busySave = true;
            showSaveAlert("Compactando saves...", LauncherUi.COL_GOLD_HI);
            new Thread(() -> {
                try {
                    final int n = SaveManager.backupSavesToUri(getContentResolver(), new File(folder), destUri);
                    runOnUiThread(() -> {
                        busySave = false;
                        showSaveAlert("Backup concluído: " + n + " arquivo(s) salvos.", LauncherUi.COL_OK);
                    });
                } catch (final Throwable t) {
                    runOnUiThread(() -> {
                        busySave = false;
                        showSaveAlert("Erro no backup: " + t.getMessage(), LauncherUi.COL_ERR);
                    });
                }
            }, "save-backup").start();
        } else if (req == REQ_SAVE_RESTORE && folder != null && data.getData() != null) {
            final Uri srcUri = data.getData();
            busySave = true;
            showSaveAlert("Restaurando saves...", LauncherUi.COL_GOLD_HI);
            new Thread(() -> {
                try {
                    final int n = SaveManager.restoreSavesFromUri(getContentResolver(), srcUri, new File(folder));
                    runOnUiThread(() -> {
                        busySave = false;
                        showSaveAlert("Restaurado: " + n + " save(s) copiado(s).", LauncherUi.COL_OK);
                        refreshSavesAndHeroAsync();
                        refreshSystemTabAsync();
                    });
                } catch (final Throwable t) {
                    runOnUiThread(() -> {
                        busySave = false;
                        showSaveAlert("Erro ao restaurar: " + t.getMessage(), LauncherUi.COL_ERR);
                    });
                }
            }, "save-restore").start();
        } else if (req == REQ_LOG_EXPORT && folder != null && data.getData() != null) {
            final Uri destUri = data.getData();
            new Thread(() -> {
                try {
                    final long bytes = DiagnosticsManager.exportLogToUri(getContentResolver(), new File(folder), destUri);
                    runOnUiThread(() -> {
                        sessionAlertsText.setText("Log exportado com sucesso (" + SaveManager.formatSize(bytes) + ").");
                        sessionAlertsText.setTextColor(LauncherUi.COL_OK);
                        sessionAlertsText.setVisibility(View.VISIBLE);
                    });
                } catch (final Throwable t) {
                    runOnUiThread(() -> {
                        sessionAlertsText.setText("Erro ao exportar log: " + t.getMessage());
                        sessionAlertsText.setTextColor(LauncherUi.COL_ERR);
                        sessionAlertsText.setVisibility(View.VISIBLE);
                    });
                }
            }, "log-export").start();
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

    // ---- PE32 header validation ----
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
                bad.add("SkyrimSE.exe (64-bit) incompatível — requer Skyrim 2011 32-bit (TESV.exe)");
            } else if (badArchExe != null) {
                bad.add(badArchExe.getName() + " não é um executável 32-bit x86");
            } else if (boundExe != null) {
                bad.add(boundExe.getName() + " protegido por SteamStub (.bind) — use Steamless ou cópia DRM-free");
            } else if (unreadableExe != null) {
                bad.add("sem permissão para ler " + unreadableExe.getName());
            } else {
                bad.add("TESV.exe ausente");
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
                else if (!dp.validPe || !dp.is32) bad.add(n + " é 64-bit (substitua pela versão 32-bit)");
            }
        }
        return bad;
    }

    // ---- Refresh UI & Async loaders ----
    private void refreshAll() {
        String path = prefs.getString("folder", null);
        folderText.setText(path == null
                ? "Nenhuma pasta selecionada. Escolha sua pasta do Skyrim (2011) com TESV.exe, Data/ e as 3 DLLs 32-bit."
                : path);
        List<String> bad = checkFolder(path);
        folderReady = bad.isEmpty();
        folderStatus.setText(folderReady ? "Pronto — " + detectedExeNote : "Pendências: " + String.join(" · ", bad));
        folderStatus.setTextColor(folderReady ? LauncherUi.COL_OK : LauncherUi.COL_ERR);
        playButton.setEnabled(folderReady && !importingMod);
        if (heroPlayBtn != null) heroPlayBtn.setEnabled(folderReady && !importingMod);

        if (!importingMod) {
            if (path != null && new File(path).isDirectory()) {
                File gameDir = new File(path);
                modPackages = ModManager.scanModPackages(gameDir);
                plugins = ModManager.scanPlugins(gameDir, modPackages);
                triggerAsyncModAnalysis(gameDir);
            } else {
                modPackages = new ArrayList<>();
                plugins = new ArrayList<>();
            }
            renderModsList();
        }
        refreshDrivers();
        refreshControllers();
        refreshSummary();
        refreshSavesAndHeroAsync();
        if (currentTab == TAB_SYSTEM) refreshSystemTabAsync();
    }

    private void triggerAsyncModAnalysis(final File gameDir) {
        final int gen = ++modScanGen;
        final List<ModManager.ModPackage> snap = new ArrayList<>(modPackages);
        new Thread(() -> {
            ModManager.analyzeModConflictsAndSizes(gameDir, snap);
            runOnUiThread(() -> {
                if (gen == modScanGen) renderModsList();
            });
        }, "mod-conflicts").start();
    }

    private void refreshSavesAndHeroAsync() {
        final String path = prefs.getString("folder", null);
        if (path == null || !new File(path).isDirectory()) {
            saves = new ArrayList<>();
            updateHeroFromSaves();
            renderSavesList();
            return;
        }
        final File gameDir = new File(path);
        new Thread(() -> {
            final List<SaveManager.SaveEntry> scanned = SaveManager.scanSaves(gameDir, true, 16);
            runOnUiThread(() -> {
                saves = scanned;
                updateHeroFromSaves();
                renderSavesList();
                if (saves.isEmpty()) {
                    tabBadges[TAB_SYSTEM].setVisibility(View.GONE);
                } else {
                    tabBadges[TAB_SYSTEM].setText(String.valueOf(saves.size()));
                    tabBadges[TAB_SYSTEM].setTextColor(LauncherUi.COL_INFO);
                    tabBadges[TAB_SYSTEM].setBackground(LauncherUi.pillBg(this,
                            LauncherUi.COL_INFO_BG, LauncherUi.COL_BORDER));
                    tabBadges[TAB_SYSTEM].setVisibility(View.VISIBLE);
                }
            });
        }, "saves-scan").start();
    }

    private void updateHeroFromSaves() {
        if (heroTitle == null) return;
        SaveManager.SaveEntry latest = saves.isEmpty() ? null : saves.get(0);
        if (latest != null && latest.thumbnail != null) {
            heroThumb.setScaleType(ImageView.ScaleType.CENTER_CROP);
            heroThumb.setPadding(0, 0, 0, 0);
            heroThumb.setImageBitmap(latest.thumbnail);
        } else {
            heroThumb.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
            heroThumb.setPadding(dp(44), dp(24), dp(44), dp(24));
            heroThumb.setImageDrawable(LauncherUi.icon(this, LauncherUi.ICON_CREST, 54, LauncherUi.COL_GOLD));
        }

        if (latest != null) {
            heroTitle.setText("Continuar — " + latest.displayTitle());
            heroSub.setText(latest.displaySubtitle());
            heroMeta.setText(saves.size() + " save(s) encontrado(s) · último: " + latest.fileName);
            heroPlayBtn.setText("Continuar aventura");
        } else {
            heroTitle.setText(folderReady ? "Pronto para iniciar Skyrim" : "Configure a pasta do jogo");
            heroSub.setText(folderReady
                    ? "Nenhum save .ess encontrado ainda — inicie um novo jogo."
                    : "Selecione a pasta com TESV.exe (32-bit) e Data/ abaixo.");
            heroMeta.setText("");
            heroPlayBtn.setText("Iniciar jogo");
        }

        heroPills.removeAllViews();
        int[][] m = modes(sel("aspect"));
        int[] mode = m[Math.min(sel("res"), m.length - 1)];
        addHeroPill(mode[0] + "×" + mode[1], LauncherUi.COL_GOLD_HI, LauncherUi.COL_GOLD_DIM);
        int fl = FPS_LIMIT_V[Math.min(sel("fps_limit"), FPS_LIMIT_V.length - 1)];
        addHeroPill(fl > 0 ? fl + " FPS" : "Sem limite", LauncherUi.COL_OK, LauncherUi.COL_OK_BG);
        if (chk("adv_sgsr", false)) addHeroPill("SGSR", LauncherUi.COL_INFO, LauncherUi.COL_INFO_BG);
        else if (chk("adv_hwc", true)) addHeroPill("HWC", LauncherUi.COL_INFO, LauncherUi.COL_INFO_BG);
        if (chk("gpu_turbo", true)) addHeroPill("ADPF", LauncherUi.COL_INFO, LauncherUi.COL_INFO_BG);
        DriverManager.DriverInfo drv = selectedDriver();
        addHeroPill(drv == null ? "Adreno" : "Turnip", LauncherUi.COL_TEXT, LauncherUi.COL_SURFACE_ALT);
    }

    private void addHeroPill(String label, int fg, int bg) {
        TextView tv = LauncherUi.pill(this, label, fg, bg, LauncherUi.COL_BORDER);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = dp(6);
        heroPills.addView(tv, lp);
    }

    // ---- Drivers & Shader Cache ----
    private DriverManager.DriverInfo selectedDriver() {
        String id = prefs.getString("vulkan_driver", "");
        if (id == null || id.isEmpty()) return null;
        for (DriverManager.DriverInfo d : drivers) if (d.id.equals(id)) return d;
        return null;
    }

    private void setDriverBusy(boolean active, String msg, int col) {
        busyDriver = active;
        if (importDriverBtn != null) importDriverBtn.setEnabled(!active);
        if (exportDriverBtn != null) exportDriverBtn.setEnabled(!active && selectedDriver() != null);
        if (deleteDriverBtn != null) deleteDriverBtn.setEnabled(!active && selectedDriver() != null);
        if (clearCacheGfxBtn != null) clearCacheGfxBtn.setEnabled(!active);
        if (driverStepper != null) driverStepper.setEnabled(!active);
        if (msg != null && driverAlertText != null) {
            driverAlertText.setText(msg);
            driverAlertText.setTextColor(col);
            driverAlertText.setVisibility(View.VISIBLE);
        }
    }

    private void refreshDrivers() {
        if (driverStepper == null) return;
        drivers = DriverManager.listDrivers(this);
        String savedId = prefs.getString("vulkan_driver", "");
        String[] labels = new String[drivers.size() + 1];
        labels[0] = "Sistema (Padrão)";
        int selIdx = 0;
        for (int i = 0; i < drivers.size(); i++) {
            DriverManager.DriverInfo d = drivers.get(i);
            labels[i + 1] = d.dropdownLabel();
            if (d.id.equals(savedId)) selIdx = i + 1;
        }
        if (selIdx == 0 && !savedId.isEmpty()) {
            prefs.edit().putString("vulkan_driver", "").apply();
        }
        driverStepper.setItems(labels, selIdx, false);

        String folder = prefs.getString("folder", null);
        DriverManager.GpuStatus st = folder != null
                ? DriverManager.readLastGpuStatus(new File(folder))
                : new DriverManager.GpuStatus("", "");
        if (st.detail.isEmpty()) {
            driverGpuText.setText("GPU detectada: inicie o jogo uma vez para identificar");
            driverGpuText.setTextColor(LauncherUi.COL_SUBTEXT);
        } else if (st.mode.equals("custom")) {
            driverGpuText.setText("GPU ativa (Custom): " + st.detail);
            driverGpuText.setTextColor(LauncherUi.COL_OK);
        } else if (st.mode.equals("fallback")) {
            driverGpuText.setText("GPU (Fallback): " + st.detail);
            driverGpuText.setTextColor(LauncherUi.COL_WARN);
        } else {
            driverGpuText.setText("GPU ativa (Sistema): " + st.detail);
            driverGpuText.setTextColor(LauncherUi.COL_TEXT);
        }
        updateDriverSelectionDetails();
    }

    private void updateDriverSelectionDetails() {
        DriverManager.DriverInfo cur = selectedDriver();
        if (cur == null) {
            driverMetaText.setText("Usando driver Vulkan nativo do sistema (Adreno). Importe um pacote Turnip (.zip) para testar alternativas.");
            driverMetaText.setTextColor(LauncherUi.COL_SUBTEXT);
            if (exportDriverBtn != null) exportDriverBtn.setEnabled(false);
            if (deleteDriverBtn != null) deleteDriverBtn.setEnabled(false);
        } else {
            String detail = cur.detailLine();
            if (!cur.description.isEmpty()) detail += "\n" + cur.description;
            driverMetaText.setText(detail);
            boolean apiWarn = cur.minApi > 0 && Build.VERSION.SDK_INT < cur.minApi;
            driverMetaText.setTextColor(apiWarn ? LauncherUi.COL_WARN : LauncherUi.COL_OK);
            if (exportDriverBtn != null) exportDriverBtn.setEnabled(!busyDriver);
            if (deleteDriverBtn != null) deleteDriverBtn.setEnabled(!busyDriver);
        }
    }

    private void confirmDeleteDriver() {
        DriverManager.DriverInfo cur = selectedDriver();
        if (busyDriver || cur == null) return;
        new AlertDialog.Builder(this)
                .setTitle("Remover driver")
                .setMessage("Remover '" + cur.name + "' e seu cache de shaders?")
                .setNegativeButton("Cancelar", null)
                .setPositiveButton("Remover", (d, w) -> {
                    DriverManager.deleteDriver(this, cur.id);
                    prefs.edit().putString("vulkan_driver", "").apply();
                    driverAlertText.setText("Driver removido: " + cur.name);
                    driverAlertText.setTextColor(LauncherUi.COL_SUBTEXT);
                    driverAlertText.setVisibility(View.VISIBLE);
                    refreshDrivers();
                    refreshSummary();
                }).show();
    }

    private void clearShadersAsync(final boolean fromGraphicsTab) {
        final String folder = prefs.getString("folder", null);
        final File gameDir = folder != null ? new File(folder) : null;
        new Thread(() -> {
            final long freed = DiagnosticsManager.clearShaderCaches(LauncherActivity.this, gameDir);
            runOnUiThread(() -> {
                String msg = freed > 0
                        ? "Cache de shaders limpo (" + SaveManager.formatSize(freed) + " liberados)."
                        : "Cache de shaders já está vazio.";
                if (fromGraphicsTab && driverAlertText != null) {
                    driverAlertText.setText(msg);
                    driverAlertText.setTextColor(LauncherUi.COL_OK);
                    driverAlertText.setVisibility(View.VISIBLE);
                } else if (updateStatusText != null) {
                    updateStatusText.setText(msg);
                    updateStatusText.setTextColor(LauncherUi.COL_OK);
                    updateStatusText.setVisibility(View.VISIBLE);
                }
                if (currentTab == TAB_SYSTEM) refreshSystemTabAsync();
            });
        }, "clear-shaders").start();
    }

    // ---- Summary & Controllers ----
    private void refreshSummary() {
        int activePkgs = 0;
        for (ModManager.ModPackage mp : modPackages) if (mp.enabled) activePkgs++;
        int activeMods = 0;
        for (ModManager.Plugin p : plugins) if (p.enabled) activeMods++;
        int[][] m = modes(sel("aspect"));
        int[] mode = m[Math.min(sel("res"), m.length - 1)];
        List<String> pads = listGamepads();
        String padDesc = pads.isEmpty() ? "Touch / Nenhum controle físico" : String.join(", ", pads);
        DriverManager.DriverInfo drv = selectedDriver();
        String drvDesc = drv == null ? "Sistema (Adreno)" : drv.dropdownLabel();
        if (chk("gpu_turbo", true)) drvDesc += " · ADPF";

        String upDesc = chk("adv_sgsr", false) ? "SGSR" : (chk("adv_hwc", true) ? "HWC" : "OFF");
        summaryText.setText(String.format(Locale.US,
                "Vídeo: %d×%d (%s) · %s · Limite: %s · FOV %d°\n"
                + "Vulkan: %s · Upscale: %s · R11G11B10F: %s · FP16: %s\n"
                + "Mods: %d/%d ativos · Plugins: %d/%d · Controle: %s",
                mode[0], mode[1], ASPECTS[sel("aspect")], PRESETS[sel("preset")],
                FPS_LIMITS[sel("fps_limit")], prefs.getInt("ini_fov", 80),
                drvDesc,
                upDesc,
                chk("adv_r11g11b10f", false) ? "ON" : "OFF",
                chk("adv_fp16", true) ? "ON" : "OFF",
                activePkgs, modPackages.size(), activeMods, plugins.size(), padDesc));
        diagText.setText(folderReady
                ? "PE32 validado · DLLs 32-bit OK · NEON SSE/d3dx9 · Vozes xWMA · VFS Mods ativo"
                : "Corrija as pendências acima para habilitar o botão Jogar.");

        updateHeroFromSaves();

        if (modPackages.isEmpty() && plugins.isEmpty()) {
            tabBadges[TAB_MODS].setVisibility(View.GONE);
        } else {
            tabBadges[TAB_MODS].setText(modPackages.isEmpty()
                    ? String.valueOf(activeMods)
                    : activePkgs + "+" + activeMods);
            tabBadges[TAB_MODS].setTextColor(LauncherUi.COL_GOLD_HI);
            tabBadges[TAB_MODS].setBackground(LauncherUi.pillBg(this, LauncherUi.COL_SURFACE, LauncherUi.COL_BORDER));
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
            padStatusText.setText("Nenhum controle físico detectado — conecte via USB/Bluetooth ou use controles integrados.");
            padStatusText.setTextColor(LauncherUi.COL_SUBTEXT);
            tabBadges[TAB_CONTROLS].setVisibility(View.GONE);
        } else {
            padStatusText.setText("Conectado: " + String.join(" · ", pads));
            padStatusText.setTextColor(LauncherUi.COL_OK);
            tabBadges[TAB_CONTROLS].setText("ON");
            tabBadges[TAB_CONTROLS].setTextColor(LauncherUi.COL_OK);
            tabBadges[TAB_CONTROLS].setBackground(LauncherUi.pillBg(this,
                    LauncherUi.COL_OK_BG, Color.rgb(52, 92, 60)));
            tabBadges[TAB_CONTROLS].setVisibility(View.VISIBLE);
        }
    }

    // ---- Mods List Rendering (with Conflicts, Sizes & Search Filter) ----
    private void renderModsList() {
        if (modsListContainer == null || modPackagesContainer == null) return;

        modPackagesContainer.removeAllViews();
        int activePkgs = 0, conflictPkgs = 0, shownPkgs = 0;
        for (ModManager.ModPackage mp : modPackages) {
            if (mp.enabled) {
                activePkgs++;
                if (mp.overwrittenCount > 0) conflictPkgs++;
            }
        }
        if (modPackages.isEmpty()) {
            modPackagesContainer.addView(LauncherUi.text(this,
                    "Nenhum mod importado ainda. Use 'Importar .zip/.esp' ou 'Importar Pasta' acima — "
                    + "dublagens, traduções, texturas e UI ficam isolados em port/mods/ sem alterar Data/.",
                    12, LauncherUi.COL_SUBTEXT, false));
        } else {
            for (int i = 0; i < modPackages.size(); i++) {
                ModManager.ModPackage mp = modPackages.get(i);
                if (!modSearchQuery.isEmpty()
                        && !mp.displayName.toLowerCase(Locale.US).contains(modSearchQuery)
                        && !mp.id.toLowerCase(Locale.US).contains(modSearchQuery)) continue;
                if (shownPkgs > 0) modPackagesContainer.addView(LauncherUi.divider(this));
                modPackagesContainer.addView(buildModPackageRow(i, mp));
                shownPkgs++;
            }
            if (shownPkgs == 0) {
                modPackagesContainer.addView(LauncherUi.text(this, "Nenhum pacote corresponde ao filtro.",
                        12, LauncherUi.COL_SUBTEXT, false));
            }
        }

        modsListContainer.removeAllViews();
        if (plugins.isEmpty()) {
            modsSummaryText.setText("Nenhum arquivo .esm ou .esp encontrado em Data/.");
            modsListContainer.addView(LauncherUi.text(this, "Escolha a pasta do Skyrim na aba Jogar.",
                    13, LauncherUi.COL_SUBTEXT, false));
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
                "%d/%d mod(s) ativo(s) · %d/%d plugin(s) (.esm/.esp) ativo(s)%s",
                activePkgs, modPackages.size(), active, plugins.size(),
                conflictPkgs > 0 ? " · " + conflictPkgs + " com conflito" : ""));

        List<String> alerts = new ArrayList<>();
        if (missingCount > 0) alerts.add(missingCount + " plugin(s) com master ausente ou fora de ordem");
        if (seCount > 0) alerts.add(seCount + " plugin(s) Form 44 (Special Edition) — podem causar crash");
        if (conflictPkgs > 0) alerts.add(conflictPkgs + " mod(s) têm arquivos sobrescritos (toque no aviso para ver detalhes)");
        if (anyHighResActive) alerts.add("HighResTexturePack ativo (~4,7 GB) — desative se faltar RAM");
        if (!importingMod) {
            if (!alerts.isEmpty()) {
                showModAlert(String.join(" · ", alerts), missingCount > 0 ? LauncherUi.COL_ERR : LauncherUi.COL_WARN);
            } else if (modsAlertText.getText().length() == 0 || !modsAlertText.getText().toString().startsWith("Importado:")) {
                modsAlertText.setVisibility(View.GONE);
            }
        }

        int shownPlg = 0;
        for (int i = 0; i < plugins.size(); i++) {
            ModManager.Plugin p = plugins.get(i);
            if (!modSearchQuery.isEmpty() && !p.fileName.toLowerCase(Locale.US).contains(modSearchQuery)
                    && !p.sourceMod.toLowerCase(Locale.US).contains(modSearchQuery)) continue;
            if (shownPlg > 0) modsListContainer.addView(LauncherUi.divider(this));
            modsListContainer.addView(buildModRow(i, p));
            shownPlg++;
        }
        if (shownPlg == 0) {
            modsListContainer.addView(LauncherUi.text(this, "Nenhum plugin corresponde ao filtro.",
                    12, LauncherUi.COL_SUBTEXT, false));
        }
        refreshSummary();
    }

    private View buildModPackageRow(final int index, final ModManager.ModPackage mp) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(56));
        row.setPadding(dp(2), dp(6), dp(2), dp(6));

        CheckBox cb = new CheckBox(this);
        cb.setChecked(mp.enabled);
        LauncherUi.tintCheckBox(cb);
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

        TextView name = LauncherUi.text(this, mp.displayName, 14,
                mp.enabled ? LauncherUi.COL_TEXT : LauncherUi.COL_SUBTEXT, mp.enabled);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        titleLine.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        if (mp.enabled && mp.overwrittenCount > 0) {
            TextView cp = LauncherUi.pill(this, "Conflito (" + mp.overwrittenCount + ")",
                    LauncherUi.COL_WARN, LauncherUi.COL_WARN_BG, LauncherUi.COL_WARN);
            cp.setOnClickListener(v -> showConflictDialog(mp));
            LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            plp.leftMargin = dp(5);
            titleLine.addView(cp, plp);
        } else if (mp.enabled && mp.overridesCount > 0) {
            TextView cp = LauncherUi.pill(this, "Vence (" + mp.overridesCount + ")",
                    LauncherUi.COL_INFO, LauncherUi.COL_INFO_BG, LauncherUi.COL_BORDER_HI);
            cp.setOnClickListener(v -> showConflictDialog(mp));
            LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            plp.leftMargin = dp(5);
            titleLine.addView(cp, plp);
        }
        for (String tag : mp.tags) {
            int col = tag.equals("Subpasta!") ? LauncherUi.COL_WARN
                    : tag.equals("Plugin") ? LauncherUi.COL_GOLD_HI
                    : (tag.equals("Tradução") || tag.equals("Áudio/Vozes")) ? LauncherUi.COL_OK : LauncherUi.COL_SUBTEXT;
            TextView tv = LauncherUi.pill(this, tag, col, LauncherUi.COL_SURFACE_ALT, LauncherUi.COL_BORDER);
            LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            plp.leftMargin = dp(5);
            titleLine.addView(tv, plp);
        }
        info.addView(titleLine);

        StringBuilder sub = new StringBuilder();
        sub.append(mp.enabled ? "Ativo · #" + (index + 1) : "Desativado");
        if (mp.sizeBytes >= 0) sub.append(" · ").append(SaveManager.formatSize(mp.sizeBytes));
        if (mp.fileCount > 0) sub.append(" · ").append(mp.fileCount).append(" arq.");
        if (!mp.pluginFiles.isEmpty()) sub.append(" · ").append(String.join(", ", mp.pluginFiles));
        TextView subTv = LauncherUi.numText(this, sub.toString(), 11,
                mp.enabled ? LauncherUi.COL_SUBTEXT : LauncherUi.COL_MUTED, false);
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(subTv);
        if (!mp.conflictDetails.isEmpty()) {
            info.setOnClickListener(v -> showConflictDialog(mp));
        }
        row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        Button up = LauncherUi.compactButton(this, "↑", LauncherUi.COL_TEXT, index > 0);
        up.setOnClickListener(v -> moveModPackage(index, index - 1));
        Button down = LauncherUi.compactButton(this, "↓", LauncherUi.COL_TEXT, index < modPackages.size() - 1);
        down.setOnClickListener(v -> moveModPackage(index, index + 1));
        Button del = LauncherUi.compactButton(this, "×", LauncherUi.COL_ERR, true);
        del.setOnClickListener(v -> confirmDeleteMod(mp));

        addOrderBtn(row, up, 4);
        addOrderBtn(row, down, 4);
        addOrderBtn(row, del, 0);
        return row;
    }

    private void addOrderBtn(LinearLayout row, Button b, int marginRightDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(44), dp(44));
        lp.rightMargin = dp(marginRightDp);
        row.addView(b, lp);
    }

    private void showConflictDialog(ModManager.ModPackage mp) {
        StringBuilder sb = new StringBuilder();
        sb.append("Ordem de prioridade: mods mais abaixo na lista vencem conflitos.\n\n");
        for (ModManager.ConflictDetail c : mp.conflictDetails) {
            sb.append("• ").append(c.relPath).append("\n  Vence: ").append(c.winnerModName)
              .append("  (sobrescreve ").append(c.loserModName).append(")\n");
        }
        if (mp.overwrittenCount + mp.overridesCount > mp.conflictDetails.size()) {
            sb.append("\n... e mais ").append((mp.overwrittenCount + mp.overridesCount) - mp.conflictDetails.size())
              .append(" arquivo(s).");
        }
        new AlertDialog.Builder(this)
                .setTitle("Conflitos — " + mp.displayName)
                .setMessage(sb.toString())
                .setPositiveButton("OK", null)
                .show();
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
                        runOnUiThread(() -> showModAlert("Removendo " + mp.displayName + "...", LauncherUi.COL_WARN));
                        ModManager.deleteModPackage(gameDir, mp.id);
                        List<ModManager.ModPackage> pkgs = ModManager.scanModPackages(gameDir);
                        try { ModManager.saveModPackages(gameDir, pkgs); } catch (Exception ignored) {}
                        List<ModManager.Plugin> scanned = ModManager.scanPlugins(gameDir, pkgs);
                        try { ModManager.saveLoadOrder(gameDir, scanned); } catch (Exception ignored) {}
                        runOnUiThread(() -> {
                            modPackages = pkgs;
                            plugins = scanned;
                            setImportingState(false, "Removido: " + mp.displayName, LauncherUi.COL_SUBTEXT);
                            renderModsList();
                            triggerAsyncModAnalysis(gameDir);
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
        triggerAsyncModAnalysis(gameDir);
    }

    private View buildModRow(final int index, final ModManager.Plugin p) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(54));
        row.setPadding(dp(2), dp(6), dp(2), dp(6));

        CheckBox cb = new CheckBox(this);
        cb.setChecked(p.enabled);
        cb.setEnabled(!p.isLocked);
        LauncherUi.tintCheckBox(cb);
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

        TextView name = LauncherUi.text(this, p.fileName, 14,
                p.enabled ? LauncherUi.COL_TEXT : LauncherUi.COL_SUBTEXT, p.isMaster || p.enabled);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        titleLine.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        addInlinePill(titleLine, p.isMaster ? "ESM" : "ESP",
                p.isMaster ? LauncherUi.COL_GOLD_HI : LauncherUi.COL_SUBTEXT, LauncherUi.COL_SURFACE_ALT);
        if (p.hasBsa) addInlinePill(titleLine, "BSA", LauncherUi.COL_OK, LauncherUi.COL_OK_BG);
        if (p.formVersion >= 44 && !p.isOfficial) addInlinePill(titleLine, "SE!", LauncherUi.COL_WARN, LauncherUi.COL_WARN_BG);
        if (!p.missingMasters.isEmpty()) addInlinePill(titleLine, "MASTER!", LauncherUi.COL_ERR, LauncherUi.COL_ERR_BG);
        info.addView(titleLine);

        StringBuilder sub = new StringBuilder();
        if (p.isLocked) sub.append("Base obrigatória");
        else if (!p.sourceMod.isEmpty()) sub.append("Mod: ").append(p.sourceMod);
        else if (p.isHighResPack) sub.append("Pacote de texturas HD oficial");
        else if (p.isOfficial) sub.append("Expansão / Update oficial");
        else if (!p.author.isEmpty()) sub.append("Por ").append(p.author);
        else sub.append(SaveManager.formatSize(p.fileSize));

        if (!p.missingMasters.isEmpty()) {
            sub.append(" · FALTA: ").append(String.join(", ", p.missingMasters));
        }
        TextView subTv = LauncherUi.text(this, sub.toString(), 11,
                p.missingMasters.isEmpty() ? LauncherUi.COL_SUBTEXT : LauncherUi.COL_ERR, false);
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(subTv);
        row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        if (!p.isLocked) {
            Button up = LauncherUi.compactButton(this, "↑", LauncherUi.COL_TEXT, index > 1);
            up.setOnClickListener(v -> movePlugin(index, index - 1));
            Button down = LauncherUi.compactButton(this, "↓", LauncherUi.COL_TEXT, index < plugins.size() - 1);
            down.setOnClickListener(v -> movePlugin(index, index + 1));
            addOrderBtn(row, up, 4);
            addOrderBtn(row, down, 0);
        }
        return row;
    }

    private void addInlinePill(LinearLayout parent, String label, int fg, int bg) {
        TextView tv = LauncherUi.pill(this, label, fg, bg, LauncherUi.COL_BORDER);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = dp(5);
        parent.addView(tv, lp);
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
        try { ModManager.saveLoadOrder(new File(folder), plugins); } catch (Exception ignored) {}
    }

    // ---- Saves & System Tab Refresh ----
    private void showSaveAlert(String msg, int color) {
        if (savesAlertText == null) return;
        savesAlertText.setText(msg);
        savesAlertText.setTextColor(color);
        savesAlertText.setVisibility(View.VISIBLE);
    }

    private void renderSavesList() {
        if (savesListContainer == null) return;
        savesListContainer.removeAllViews();
        if (saves.isEmpty()) {
            savesSummaryText.setText("Nenhum save .ess encontrado.");
            savesListContainer.addView(LauncherUi.text(this,
                    "Os saves aparecerão aqui com miniatura assim que você salvar no jogo ou restaurar um backup .zip.",
                    12, LauncherUi.COL_SUBTEXT, false));
            return;
        }
        long totalBytes = 0;
        for (SaveManager.SaveEntry s : saves) totalBytes += s.fileSize;
        savesSummaryText.setText(String.format(Locale.US, "%d save(s) · %s total",
                saves.size(), SaveManager.formatSize(totalBytes)));

        for (int i = 0; i < saves.size(); i++) {
            final SaveManager.SaveEntry s = saves.get(i);
            if (i > 0) savesListContainer.addView(LauncherUi.divider(this));

            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(2), dp(6), dp(2), dp(6));

            FrameLayout tw = new FrameLayout(this);
            tw.setBackground(LauncherUi.rounded(this, LauncherUi.COL_SURFACE_ALT, LauncherUi.COL_BORDER, 1, 8));
            tw.setClipToOutline(true);
            ImageView iv = new ImageView(this);
            if (s.thumbnail != null) {
                iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
                iv.setImageBitmap(s.thumbnail);
            } else {
                iv.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
                iv.setImageDrawable(LauncherUi.icon(this, LauncherUi.ICON_CREST, 26, LauncherUi.COL_MUTED));
            }
            tw.addView(iv, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(dp(106), dp(60));
            tlp.rightMargin = dp(12);
            row.addView(tw, tlp);

            LinearLayout info = new LinearLayout(this);
            info.setOrientation(LinearLayout.VERTICAL);
            LinearLayout top = new LinearLayout(this);
            top.setOrientation(LinearLayout.HORIZONTAL);
            top.setGravity(Gravity.CENTER_VERTICAL);

            TextView title = LauncherUi.text(this, s.displayTitle(), 14, LauncherUi.COL_TEXT, true);
            title.setSingleLine(true);
            title.setEllipsize(TextUtils.TruncateAt.END);
            top.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            if (s.isAutosave) addInlinePill(top, "AUTO", LauncherUi.COL_INFO, LauncherUi.COL_INFO_BG);
            else if (s.isQuicksave) addInlinePill(top, "QUICK", LauncherUi.COL_GOLD_HI, LauncherUi.COL_GOLD_DIM);
            info.addView(top);

            TextView sub = LauncherUi.numText(this, s.displaySubtitle(), 11, LauncherUi.COL_SUBTEXT, false);
            sub.setSingleLine(true);
            sub.setEllipsize(TextUtils.TruncateAt.END);
            sub.setPadding(0, dp(2), 0, dp(2));
            info.addView(sub);

            TextView fn = LauncherUi.text(this, s.fileName, 10, LauncherUi.COL_MUTED, false);
            fn.setSingleLine(true);
            fn.setEllipsize(TextUtils.TruncateAt.END);
            info.addView(fn);
            row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

            Button del = LauncherUi.compactButton(this, "×", LauncherUi.COL_ERR, true);
            del.setOnClickListener(v -> confirmDeleteSave(s));
            LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(44), dp(44));
            dlp.leftMargin = dp(8);
            row.addView(del, dlp);
            savesListContainer.addView(row);
        }
    }

    private void confirmDeleteSave(final SaveManager.SaveEntry s) {
        new AlertDialog.Builder(this)
                .setTitle("Excluir save")
                .setMessage("Excluir permanentemente '" + s.fileName + "'?")
                .setNegativeButton("Cancelar", null)
                .setPositiveButton("Excluir", (d, w) -> {
                    SaveManager.deleteSave(s);
                    showSaveAlert("Excluído: " + s.fileName, LauncherUi.COL_SUBTEXT);
                    refreshSavesAndHeroAsync();
                    refreshSystemTabAsync();
                }).show();
    }

    private void confirmCleanAutosaves() {
        final String folder = prefs.getString("folder", null);
        if (folder == null) return;
        new AlertDialog.Builder(this)
                .setTitle("Limpar autosaves antigos")
                .setMessage("Manter os 3 autosaves mais recentes e remover autosaves antigos + arquivos .bak?")
                .setNegativeButton("Cancelar", null)
                .setPositiveButton("Limpar", (d, w) -> {
                    SaveManager.CleanupResult r = SaveManager.cleanOldAutosaves(new File(folder), 3);
                    showSaveAlert(r.removedCount > 0
                            ? "Removidos " + r.removedCount + " arquivo(s) (" + SaveManager.formatSize(r.freedBytes) + " liberados)."
                            : "Nenhum autosave antigo ou .bak para limpar.", LauncherUi.COL_OK);
                    refreshSavesAndHeroAsync();
                    refreshSystemTabAsync();
                }).show();
    }

    private void refreshSystemTabAsync() {
        final String folder = prefs.getString("folder", null);
        final File gameDir = folder != null ? new File(folder) : null;
        new Thread(() -> {
            final DiagnosticsManager.SessionReport ses = DiagnosticsManager.analyzeLastSession(gameDir);
            final DiagnosticsManager.StorageReport sto = DiagnosticsManager.measureStorage(LauncherActivity.this, gameDir);
            runOnUiThread(() -> {
                if (!ses.hasLog) {
                    sessionStatsText.setText("Nenhum port/log.txt encontrado ainda. Inicie o jogo uma vez para gerar telemetria.");
                    sessionAlertsText.setVisibility(View.GONE);
                } else {
                    StringBuilder sb = new StringBuilder();
                    sb.append("Driver/GPU: ").append(ses.gpuLine.isEmpty() ? "—" : ses.gpuLine).append("\n");
                    sb.append("Swapchain: ").append(ses.swapchainSize.isEmpty() ? "—" : ses.swapchainSize);
                    if (!ses.presentMode.isEmpty()) sb.append(" · ").append(ses.presentMode);
                    if (ses.hwcUpscale) sb.append(" · HWC 0ms");
                    if (ses.adpfOn) sb.append(" · ADPF");
                    if (ses.kgslUnlocked) sb.append(" · KGSL dinâmico");
                    sb.append("\n");
                    if (ses.avgFps > 0) {
                        sb.append(String.format(Locale.US, "FPS médio (watchdog): %.1f FPS (%d quadros em %ds)",
                                ses.avgFps, ses.totalFrames, ses.durationSec));
                    } else {
                        sb.append("Quadros registrados: ").append(ses.totalFrames);
                    }
                    if (ses.lastCpuPct >= 0) sb.append(" · CPU total: ").append(ses.lastCpuPct).append("%");
                    if (!ses.lastExitLine.isEmpty()) sb.append("\nÚltima saída: ").append(ses.lastExitLine);
                    sessionStatsText.setText(sb.toString());

                    if (!ses.alerts.isEmpty()) {
                        sessionAlertsText.setText("Avisos/erros recentes:\n• " + String.join("\n• ", ses.alerts));
                        sessionAlertsText.setTextColor(LauncherUi.COL_WARN);
                        sessionAlertsText.setVisibility(View.VISIBLE);
                    } else {
                        sessionAlertsText.setText("Sem erros críticos registrados na última sessão.");
                        sessionAlertsText.setTextColor(LauncherUi.COL_OK);
                        sessionAlertsText.setVisibility(View.VISIBLE);
                    }
                }

                storageBar.setValues(sto.gameBytes, sto.modsBytes, sto.savesBytes, sto.cacheBytes);
                storageLegendText.setText(String.format(Locale.US,
                        "Jogo: %s  ·  Mods: %s  ·  Saves: %s  ·  Cache Shaders: %s\nTotal usado: %s",
                        SaveManager.formatSize(sto.gameBytes),
                        SaveManager.formatSize(sto.modsBytes),
                        SaveManager.formatSize(sto.savesBytes),
                        SaveManager.formatSize(sto.cacheBytes),
                        SaveManager.formatSize(sto.totalBytes())));
            });
        }, "sys-diag").start();
    }

    private void checkGithubUpdateAsync() {
        checkUpdateBtn.setEnabled(false);
        updateStatusText.setText("Consultando GitHub (TiagosMs/Skyrim_Android)...");
        updateStatusText.setTextColor(LauncherUi.COL_GOLD_HI);
        updateStatusText.setVisibility(View.VISIBLE);
        new Thread(() -> {
            try {
                final DiagnosticsManager.UpdateInfo info = DiagnosticsManager.checkGithubUpdate(BuildConfig.VERSION_NAME);
                runOnUiThread(() -> {
                    checkUpdateBtn.setEnabled(true);
                    if (info.tag.isEmpty()) {
                        updateStatusText.setText(info.title + " (atual: v" + BuildConfig.VERSION_NAME + ")");
                        updateStatusText.setTextColor(LauncherUi.COL_SUBTEXT);
                    } else if (info.isNewer) {
                        updateStatusText.setText("Nova versão disponível: " + info.tag + " (" + info.publishedAt + ") — toque para abrir");
                        updateStatusText.setTextColor(LauncherUi.COL_OK);
                        updateStatusText.setOnClickListener(v -> startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(info.url))));
                    } else {
                        updateStatusText.setText("Você já está na versão mais recente (" + info.tag + ").");
                        updateStatusText.setTextColor(LauncherUi.COL_OK);
                    }
                });
            } catch (final Throwable t) {
                runOnUiThread(() -> {
                    checkUpdateBtn.setEnabled(true);
                    updateStatusText.setText("Não foi possível checar atualizações: "
                            + (t.getMessage() != null ? t.getMessage() : "sem conexão"));
                    updateStatusText.setTextColor(LauncherUi.COL_WARN);
                });
            }
        }, "gh-update").start();
    }

    // ---- Save choices & Launch ----
    private void saveChoices() { saveChoices(false); }

    private void saveChoices(boolean sync) {
        SharedPreferences.Editor e = prefs.edit();
        for (Map.Entry<String, LauncherUi.StepperRow> s : steppers.entrySet())
            e.putInt(s.getKey(), s.getValue().getSelected());
        for (Map.Entry<String, Switch> s : switches.entrySet())
            e.putBoolean(s.getKey(), s.getValue().isChecked());
        if (fovSlider != null) e.putInt("ini_fov", fovSlider.getValue());
        if (grassSlider != null) e.putInt("ini_grass", grassSlider.getValue());
        if (sync) e.commit();
        else e.apply();
    }

    private int sel(String k) {
        LauncherUi.StepperRow s = steppers.get(k);
        return s == null ? prefs.getInt(k, 0) : Math.max(0, s.getSelected());
    }

    private boolean chk(String k, boolean def) {
        Switch s = switches.get(k);
        return s == null ? prefs.getBoolean(k, def) : s.isChecked();
    }

    private void play() {
        if (!hasStorage()) { pendingPlay = true; requestStorage(); return; }
        saveChoices(true);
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
                    + (chk("auto_hide_touch", true) ? "1" : "0") + " "
                    + (chk("pad_combos", true) ? "1" : "0") + " "
                    + (chk("lockon", true) ? "1" : "0") + "\n");
            writeFile(new File(save, "hud.cfg"),
                    sel("fps_mode") + " " + sel("fps_corner") + " " + FPS_LIMIT_V[sel("fps_limit")] + "\n");
        } catch (Exception ex) {
            folderStatus.setText("Erro ao salvar configurações: " + ex.getMessage());
            folderStatus.setTextColor(LauncherUi.COL_ERR);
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
        try {
            LinkedHashMap<String, LinkedHashMap<String, String>> ini = new LinkedHashMap<>();
            readIni(target, ini);
            boolean perf = chk("perf_60fps", true);
            put(ini, "Audio", "iAudioCacheSize", "8192");
            put(ini, "Audio", "uMaxSizeForCachedSound", "1048576");

            // Match Havok physics step to target FPS (0.0333 for rock-solid 30 FPS, 0.0166 for 60 FPS)
            int fpsTarget = FPS_LIMIT_V[Math.min(sel("fps_limit"), FPS_LIMIT_V.length - 1)];
            String havokStep = (fpsTarget > 0 && fpsTarget <= 55)
                    ? String.format(Locale.US, "%.4f", 1.0 / fpsTarget)
                    : "0.0166";
            put(ini, "HAVOK", "fMaxTime", havokStep);
            put(ini, "HAVOK", "fMaxTimeComplex", havokStep);

            // Quick INI tweaks (FOV, grass density, skip intro)
            String fovStr = String.format(Locale.US, "%.1f", (float) prefs.getInt("ini_fov", 80));
            put(ini, "Display", "fDefaultWorldFOV", fovStr);
            put(ini, "Display", "fDefault1stPersonFOV", fovStr);
            put(ini, "General", "fDefaultFOV", fovStr);
            put(ini, "General", "sIntroSequence", chk("ini_skip_intro", true) ? "" : "BGS_LOGO.BIK");

            put(ini, "General", "bUseThreadedParticleSystem", "1");
            put(ini, "General", "bUseThreadedMorpher", "1");
            put(ini, "General", "bUseThreadedMeshes", "1");
            put(ini, "General", "bUseThreadedTextures", "1");
            put(ini, "General", "bUseThreadedLOD", "1");
            put(ini, "General", "bPreemptivelyUnloadCells", "0");
            put(ini, "General", "uExterior Cell Buffer", "36");
            put(ini, "General", "uInterior Cell Buffer", "6");
            put(ini, "BackgroundLoad", "bBackgroundLoadLipFiles", "1");
            put(ini, "BackgroundLoad", "bLoadBackgroundFaceGen", "1");
            put(ini, "BackgroundLoad", "bUseMultiThreadedFaceGen", "1");
            put(ini, "BackgroundLoad", "bUseMultiThreadedTrees", "1");
            put(ini, "BackgroundLoad", "bBackgroundCellLoads", "1");
            put(ini, "BackgroundLoad", "bSelectivePurgeUnusedOnFastTravel", "1");
            put(ini, "Display", "iPresentInterval", chk("vsync", false) ? "1" : "0");
            put(ini, "Grass", "iMinGrassSize", Integer.toString(prefs.getInt("ini_grass", 65)));
            // 3rd-person modern camera preset (0=Vanilla, 1=Witcher, 2=God of War, 3=Souls)
            int camPreset = prefs.getInt("cam_preset", 1);
            if (camPreset == 0) {
                ini.remove("Camera");
            } else {
                String px, pz, cpx, cpz, cay, hpx, hpz, minD, maxD, fade;
                if (camPreset == 2) { // God of War / Close Over-the-Shoulder
                    px = "34.0"; pz = "-10.0"; cpx = "36.0"; cpz = "-8.0"; cay = "-15.0";
                    hpx = "34.0"; hpz = "8.0"; minD = "85.0"; maxD = "320.0"; fade = "12.0";
                } else if (camPreset == 3) { // Souls / Elden Ring Pulled-Back
                    px = "10.0"; pz = "4.0"; cpx = "0.0"; cpz = "10.0"; cay = "-85.0";
                    hpx = "15.0"; hpz = "15.0"; minD = "130.0"; maxD = "520.0"; fade = "22.0";
                } else { // 1: Modern Action / Witcher (Default)
                    px = "24.0"; pz = "-6.0"; cpx = "26.0"; cpz = "-4.0"; cay = "-50.0";
                    hpx = "30.0"; hpz = "10.0"; minD = "115.0"; maxD = "420.0"; fade = "18.0";
                }
                put(ini, "Camera", "fOverShoulderPosX", px);
                put(ini, "Camera", "fOverShoulderPosZ", pz);
                put(ini, "Camera", "fOverShoulderCombatPosX", cpx);
                put(ini, "Camera", "fOverShoulderCombatPosZ", cpz);
                put(ini, "Camera", "fOverShoulderCombatAddY", cay);
                put(ini, "Camera", "fOverShoulderHorsePosX", hpx);
                put(ini, "Camera", "fOverShoulderHorsePosZ", hpz);
                put(ini, "Camera", "fVanityModeMinDist", minD);
                put(ini, "Camera", "fVanityModeMaxDist", maxD);
                put(ini, "Camera", "fMouseWheelZoomSpeed", "10.0");
                put(ini, "Camera", "fActorFadeOutLimit", fade);
                put(ini, "Camera", "bDisableAutoVanityMode", "1");
                put(ini, "Combat", "f1PArrowTiltUpAngle", "0.7");
                put(ini, "Combat", "f3PArrowTiltUpAngle", "0.7");
                put(ini, "Combat", "f1PBoltTiltUpAngle", "0.7");
                put(ini, "Combat", "f3PBoltTiltUpAngle", "0.7");
            }
            if (perf) {
                put(ini, "Grass", "iMaxGrassTypesPerTexure", "4");
                put(ini, "Display", "bRenderSkinnedTrees", "0");
                put(ini, "Trees", "bRenderSkinnedTrees", "0");
                put(ini, "Trees", "uiMaxSkinnedTreesToRender", "0");
            }
            writeIni(target, ini);
        } catch (Exception ignored) {
        }
    }

    private void writePrefs(File game, File out) throws Exception {
        LinkedHashMap<String, LinkedHashMap<String, String>> ini = new LinkedHashMap<>();
        readIni(out, ini);
        int curPreset = sel("preset");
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
            int fpsTarget = FPS_LIMIT_V[Math.min(sel("fps_limit"), FPS_LIMIT_V.length - 1)];
            boolean highFps = (fpsTarget == 0 || fpsTarget >= 55);
            put(ini, "Water", "bReflectLODObjects", "0");
            put(ini, "Water", "bReflectLODLand", "0");
            put(ini, "Water", "bReflectLODTrees", "0");
            put(ini, "Water", "bReflectSky", highFps ? "0" : "1");
            put(ini, "Water", "iWaterReflectWidth", "256");
            put(ini, "Water", "iWaterReflectHeight", "256");
            put(ini, "Particles", "iMaxDesired", highFps ? "150" : "250");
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
        put(ini, "Display", "iPresentInterval", chk("vsync", false) ? "1" : "0");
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
