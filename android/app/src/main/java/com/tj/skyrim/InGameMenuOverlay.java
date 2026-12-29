package com.tj.skyrim;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Point;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.Properties;

/* Nordic Obsidian & Forged Gold slide-over In-Game Quick Menu for SkyrimActivity.
 * Opens via Back key, Select+Start gamepad chord, or discreet floating MENU pill.
 * Supports instant live tweaks (FPS limit, SGSR v1, FPS HUD, Mute, Touch & Gamepad opts),
 * next-session INI tweaks (Resolution, Shadows, Grass, FOV, HWC, FP16, VSync),
 * quick actions (F5 Quicksave, F9 Quickload, Console ~), and safe Save + Return to Launcher. */
public final class InGameMenuOverlay {
    public interface Host {
        void onMenuVisibilityChanged(boolean open);
        void onApplyLiveSettings(int fpsLimit, int fpsMode, int fpsCorner,
                                 boolean sgsr, boolean muted,
                                 boolean touchOn, boolean autoHideTouch,
                                 boolean nintendo, int deadzonePct,
                                 boolean invertY, boolean rumble, boolean combos,
                                 boolean lockOn);
        void onQuickSave();
        void onQuickLoad();
        void onToggleConsole();
        void onExitToLauncher(boolean saveFirst, boolean restartAfter);
        float[] queryPerfStats();
    }

    private static final String[] FPS_LIMITS = {"Sem limite", "24 FPS", "30 FPS", "40 FPS", "45 FPS", "50 FPS", "60 FPS"};
    private static final int[] FPS_LIMIT_V = {0, 24, 30, 40, 45, 50, 60};
    private static final String[] FPS_MODES = {"Desligado", "FPS", "FPS + ms", "DXVK Completo"};
    private static final String[] FPS_CORNERS = {"Topo dir", "Topo esq", "Base dir", "Base esq"};
    private static final String[] DEADZONES = {"0%", "5%", "10%", "15%", "20%", "25%"};
    private static final int[] DEADZONE_V = {0, 5, 10, 15, 20, 25};
    private static final String[] SHADOWS = {"Desligadas", "Baixa (512)", "Média (1024)", "Alta (2048)", "Ultra (4096)"};
    private static final String[] CAM_PRESETS = {"Vanilla", "Witcher / Moderna", "God of War", "Souls / Elden"};
    private static final int[] MODE_HEIGHTS = {1080, 900, 720, 648, 576, 540, 480, 432, 360, 288, 270, 216};
    private static final int[][] ASPECT_V = {{16, 9}, {16, 10}, {4, 3}, {21, 9}, {0, 0}};

    private final Context ctx;
    private final Host host;
    private final SharedPreferences prefs;
    private final File gameDir;
    private final Handler ui = new Handler(Looper.getMainLooper());

    private final FrameLayout root;
    private final LinearLayout triggerPill;
    private final TextView toastBanner;
    private final FrameLayout modalLayer;
    private final View scrim;
    private final LinearLayout drawer;
    private final TextView perfPill;
    private final TextView sgsrNote;
    private Switch sgsrSwitch;
    private Switch hwcSwitch;
    private boolean syncingSwitches = false;
    private final Button restartBtn;
    private final Button resumeBtn;
    private final Button saveExitBtn;
    private final Button quitNoSaveBtn;

    // Live state
    private int fpsLimitIdx, fpsModeIdx, fpsCornerIdx, deadzoneIdx;
    private boolean sgsrOn, mutedOn, touchOn, autoHideTouch, nintendoOn, invertYOn, rumbleOn, combosOn, lockOn;
    // Next-session state
    private int aspectIdx, resIdx, shadowIdx, grassVal, fovVal, camPresetIdx;
    private boolean hwcOn, fp16On, vsyncOn;
    private final boolean initialHwcOn;
    private boolean restartDirty = false;
    private boolean open = false;
    private boolean exiting = false;
    private long lastStickNavMs = 0;

    private final Runnable perfTicker = new Runnable() {
        @Override public void run() {
            if (!open) return;
            float[] st = host.queryPerfStats();
            if (st != null && st.length >= 2 && st[0] > 0.5f) {
                perfPill.setText(String.format(Locale.US, "%.1f FPS · %.1f ms", st[0], st[1]));
            } else {
                perfPill.setText("v" + BuildConfig.VERSION_NAME);
            }
            ui.postDelayed(this, 500);
        }
    };

    private final Runnable hideToast = new Runnable() {
        @Override public void run() { toastBanner.setVisibility(View.GONE); }
    };

    public InGameMenuOverlay(Context ctx, ViewGroup parent, File gameDir, Host host) {
        this.ctx = ctx;
        this.host = host;
        this.gameDir = gameDir;
        this.prefs = ctx.getSharedPreferences("launcher", Context.MODE_PRIVATE);

        // Load current settings from launcher prefs
        fpsLimitIdx = clamp(prefs.getInt("fps_limit", 2), 0, FPS_LIMITS.length - 1);
        fpsModeIdx = clamp(prefs.getInt("fps_mode", 1), 0, FPS_MODES.length - 1);
        fpsCornerIdx = clamp(prefs.getInt("fps_corner", 0), 0, FPS_CORNERS.length - 1);
        sgsrOn = prefs.getBoolean("adv_sgsr", false);
        mutedOn = false;
        touchOn = prefs.getBoolean("touch", true);
        autoHideTouch = prefs.getBoolean("auto_hide_touch", true);
        nintendoOn = prefs.getBoolean("nintendo", false);
        deadzoneIdx = clamp(prefs.getInt("deadzone", 2), 0, DEADZONES.length - 1);
        invertYOn = prefs.getBoolean("invert_y", false);
        rumbleOn = prefs.getBoolean("rumble", true);
        combosOn = prefs.getBoolean("pad_combos", true);
        lockOn = prefs.getBoolean("lockon", true);

        aspectIdx = clamp(prefs.getInt("aspect", 0), 0, ASPECT_V.length - 1);
        int[][] availModes = computeModes(aspectIdx);
        resIdx = clamp(prefs.getInt("res", findModeForHeight(availModes, 720)), 0, availModes.length - 1);
        shadowIdx = clamp(prefs.getInt("shadow", 2), 0, SHADOWS.length - 1);
        grassVal = clamp(prefs.getInt("ini_grass", 65), 20, 100);
        fovVal = clamp(prefs.getInt("ini_fov", 80), 65, 110);
        camPresetIdx = clamp(prefs.getInt("cam_preset", 1), 0, CAM_PRESETS.length - 1);
        hwcOn = prefs.getBoolean("adv_hwc", true);
        initialHwcOn = hwcOn;
        fp16On = prefs.getBoolean("adv_fp16", true);
        vsyncOn = prefs.getBoolean("vsync", false);

        root = new FrameLayout(ctx);
        root.setLayoutParams(new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // 1) Subtle floating MENU pill (offset right of the D3D9 top-left keyboard icon,
        //    staying clear of both the Skyrim compass at top-center and FPS HUD at top-right)
        triggerPill = new LinearLayout(ctx);
        triggerPill.setOrientation(LinearLayout.HORIZONTAL);
        triggerPill.setGravity(Gravity.CENTER_VERTICAL);
        triggerPill.setPadding(dp(10), dp(6), dp(12), dp(6));
        triggerPill.setBackground(LauncherUi.rounded(ctx, Color.argb(175, 19, 22, 30), LauncherUi.COL_BORDER_HI, 1, 999));
        triggerPill.setAlpha(0.55f);
        triggerPill.setFocusable(false);
        ImageView trigIcon = new ImageView(ctx);
        trigIcon.setImageDrawable(LauncherUi.icon(ctx, LauncherUi.ICON_SLIDERS, 14, LauncherUi.COL_GOLD_HI));
        triggerPill.addView(trigIcon, new LinearLayout.LayoutParams(dp(14), dp(14)));
        TextView trigTxt = LauncherUi.text(ctx, "MENU", 11, LauncherUi.COL_TEXT, true);
        trigTxt.setPadding(dp(6), 0, 0, 0);
        triggerPill.addView(trigTxt);
        triggerPill.setOnClickListener(v -> setOpen(true));
        FrameLayout.LayoutParams tlp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.START);
        tlp.topMargin = dp(10);
        tlp.leftMargin = dp(86);
        root.addView(triggerPill, tlp);

        // 2) Non-blocking status toast banner (top-center, used for Quicksave / Exit status)
        toastBanner = LauncherUi.text(ctx, "", 13, LauncherUi.COL_TEXT, true);
        toastBanner.setBackground(LauncherUi.rounded(ctx, Color.argb(235, 19, 22, 30), LauncherUi.COL_GOLD, 1, 999));
        toastBanner.setPadding(dp(16), dp(8), dp(16), dp(8));
        toastBanner.setVisibility(View.GONE);
        FrameLayout.LayoutParams blp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        blp.topMargin = dp(14);
        root.addView(toastBanner, blp);

        // 3) Modal overlay layer (scrim + right slide-over drawer)
        modalLayer = new FrameLayout(ctx);
        modalLayer.setVisibility(View.GONE);
        modalLayer.setClickable(true);
        modalLayer.setFocusable(false);

        scrim = new View(ctx);
        scrim.setBackgroundColor(Color.argb(176, 6, 8, 12));
        scrim.setOnClickListener(v -> { if (!exiting) setOpen(false); });
        modalLayer.addView(scrim, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        DisplayMetrics dm = ctx.getResources().getDisplayMetrics();
        int drawerW = Math.min(dp(430), Math.max(dp(340), (int) (dm.widthPixels * 0.62f)));

        drawer = new LinearLayout(ctx);
        drawer.setOrientation(LinearLayout.VERTICAL);
        drawer.setBackgroundColor(LauncherUi.COL_BG);
        drawer.setClickable(true);
        drawer.setPadding(dp(16), dp(14), dp(16), dp(12));

        // ---- Drawer Header ----
        LinearLayout header = new LinearLayout(ctx);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(0, 0, 0, dp(8));

        LinearLayout titleCol = new LinearLayout(ctx);
        titleCol.setOrientation(LinearLayout.VERTICAL);
        titleCol.addView(LauncherUi.text(ctx, "Menu Rápido", 18, LauncherUi.COL_TEXT, true));
        TextView hintSub = LauncherUi.text(ctx, "Select+Start / Voltar · B fecha", 11, LauncherUi.COL_SUBTEXT, false);
        titleCol.addView(hintSub);
        header.addView(titleCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        perfPill = LauncherUi.pill(ctx, "v" + BuildConfig.VERSION_NAME,
                LauncherUi.COL_GOLD_HI, LauncherUi.COL_GOLD_DIM, LauncherUi.COL_GOLD);
        header.addView(perfPill);
        drawer.addView(header);

        // ---- Quick Actions Row (Quicksave / Quickload / Console) ----
        LinearLayout quickRow = new LinearLayout(ctx);
        quickRow.setOrientation(LinearLayout.HORIZONTAL);
        quickRow.setPadding(0, 0, 0, dp(8));

        Button qSave = makeQuickBtn("Salvar (F5)", LauncherUi.COL_OK);
        qSave.setOnClickListener(v -> {
            setOpen(false);
            host.onQuickSave();
            showToast("Quicksave enviado (F5)", 2200);
        });
        Button qLoad = makeQuickBtn("Carregar (F9)", LauncherUi.COL_INFO);
        qLoad.setOnClickListener(v -> {
            setOpen(false);
            host.onQuickLoad();
            showToast("Quickload enviado (F9)", 2000);
        });
        Button qCons = makeQuickBtn("Console (~)", LauncherUi.COL_GOLD_HI);
        qCons.setOnClickListener(v -> {
            setOpen(false);
            host.onToggleConsole();
        });
        addWeighted(quickRow, qSave, 6);
        addWeighted(quickRow, qLoad, 6);
        addWeighted(quickRow, qCons, 0);
        drawer.addView(quickRow);

        // ---- Scrollable Settings Body ----
        ScrollView scroll = new ScrollView(ctx);
        scroll.setVerticalScrollBarEnabled(true);
        LinearLayout body = new LinearLayout(ctx);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, dp(2), dp(8));

        // Section 1: Instant Live Video & Performance
        LinearLayout livePanel = LauncherUi.panel(ctx, body, "Vídeo e desempenho (tempo real)");

        LauncherUi.StepperRow fpsStep = new LauncherUi.StepperRow(
                ctx, "Limite de FPS", "Aplica na hora (30/40/60)", FPS_LIMITS, fpsLimitIdx, idx -> {
            fpsLimitIdx = idx;
            applyAndPersistLive();
        });
        livePanel.addView(fpsStep.root);
        livePanel.addView(LauncherUi.divider(ctx));

        sgsrSwitch = LauncherUi.switchRow(ctx, livePanel, "Qualcomm SGSR v1",
                "Upscale nítido 1-pass na GPU", sgsrOn, val -> {
            if (syncingSwitches) return;
            sgsrOn = val;
            if (val && hwcOn) {
                hwcOn = false;
                if (hwcSwitch != null) {
                    syncingSwitches = true;
                    hwcSwitch.setChecked(false);
                    syncingSwitches = false;
                }
                markRestartNeeded();
            }
            applyAndPersistLive();
            updateSgsrNote();
        });
        sgsrNote = LauncherUi.text(ctx,
                "HWC ativo nesta sessão: clique em 'Salvar e Reiniciar' abaixo para SGSR atuar em 1080p.",
                11, LauncherUi.COL_WARN, false);
        sgsrNote.setPadding(dp(6), 0, dp(6), dp(6));
        sgsrNote.setVisibility(View.GONE);
        livePanel.addView(sgsrNote);
        livePanel.addView(LauncherUi.divider(ctx));

        LauncherUi.StepperRow hudStep = new LauncherUi.StepperRow(
                ctx, "Contador de FPS", null, FPS_MODES, fpsModeIdx, idx -> {
            fpsModeIdx = idx;
            applyAndPersistLive();
        });
        livePanel.addView(hudStep.root);

        LauncherUi.StepperRow cornerStep = new LauncherUi.StepperRow(
                ctx, "Posição do FPS", null, FPS_CORNERS, fpsCornerIdx, idx -> {
            fpsCornerIdx = idx;
            applyAndPersistLive();
        });
        livePanel.addView(cornerStep.root);
        livePanel.addView(LauncherUi.divider(ctx));

        LauncherUi.switchRow(ctx, livePanel, "Silenciar áudio",
                "Mudo instantâneo sem pausar a engine", mutedOn, val -> {
            mutedOn = val;
            applyAndPersistLive();
        });

        // Section 2: Instant Live Controls
        LinearLayout ctrlPanel = LauncherUi.panel(ctx, body, "Controles (tempo real)");
        LauncherUi.switchRow(ctx, ctrlPanel, "Lock-On Dark Souls (R3)",
                "R3 trava no inimigo · Stick direito troca de alvo", lockOn, val -> {
            lockOn = val;
            applyAndPersistLive();
        });
        LauncherUi.switchRow(ctx, ctrlPanel, "Controles touch na tela", null, touchOn, val -> {
            touchOn = val;
            applyAndPersistLive();
        });
        LauncherUi.switchRow(ctx, ctrlPanel, "Ocultar touch com controle", null, autoHideTouch, val -> {
            autoHideTouch = val;
            applyAndPersistLive();
        });
        LauncherUi.switchRow(ctx, ctrlPanel, "Layout Nintendo (A↔B / X↔Y)", null, nintendoOn, val -> {
            nintendoOn = val;
            applyAndPersistLive();
        });
        LauncherUi.StepperRow dzStep = new LauncherUi.StepperRow(
                ctx, "Zona morta analógicos", null, DEADZONES, deadzoneIdx, idx -> {
            deadzoneIdx = idx;
            applyAndPersistLive();
        });
        ctrlPanel.addView(dzStep.root);
        LauncherUi.switchRow(ctx, ctrlPanel, "Inverter eixo Y (câmera)", null, invertYOn, val -> {
            invertYOn = val;
            applyAndPersistLive();
        });
        LauncherUi.switchRow(ctx, ctrlPanel, "Vibração (Rumble)", null, rumbleOn, val -> {
            rumbleOn = val;
            applyAndPersistLive();
        });
        LauncherUi.switchRow(ctx, ctrlPanel, "Atalhos Select+Botão",
                "LB salvar · RB carregar · Y FPS · X console", combosOn, val -> {
            combosOn = val;
            applyAndPersistLive();
        });

        // Section 3: Next-Session Graphics & INI
        LinearLayout nextPanel = LauncherUi.panel(ctx, body, "Próxima sessão (salva no Launcher)");
        String[] modeLabels = new String[availModes.length];
        for (int i = 0; i < availModes.length; i++) modeLabels[i] = availModes[i][0] + " × " + availModes[i][1];

        LauncherUi.StepperRow resStep = new LauncherUi.StepperRow(
                ctx, "Resolução interna", "Aplica ao reiniciar", modeLabels, resIdx, idx -> {
            resIdx = idx;
            markRestartNeeded();
        });
        nextPanel.addView(resStep.root);

        LauncherUi.StepperRow shStep = new LauncherUi.StepperRow(
                ctx, "Sombras", "Aplica ao reiniciar", SHADOWS, shadowIdx, idx -> {
            shadowIdx = idx;
            markRestartNeeded();
        });
        nextPanel.addView(shStep.root);

        LauncherUi.SliderRow grassSlider = new LauncherUi.SliderRow(
                ctx, "Espaçamento da grama", "Maior = menos peso na GPU (65–85)",
                20, 100, 5, grassVal, "", val -> {
            grassVal = val;
            markRestartNeeded();
        });
        nextPanel.addView(grassSlider.root);

        LauncherUi.SliderRow fovSlider = new LauncherUi.SliderRow(
                ctx, "Campo de visão (FOV)", "Aplica ao reiniciar",
                65, 110, 5, fovVal, "°", val -> {
            fovVal = val;
            markRestartNeeded();
        });
        nextPanel.addView(fovSlider.root);

        LauncherUi.StepperRow camStep = new LauncherUi.StepperRow(
                ctx, "Câmera 3ª Pessoa", "Witcher / God of War / Souls (ao reiniciar)",
                CAM_PRESETS, camPresetIdx, idx -> {
            camPresetIdx = idx;
            markRestartNeeded();
        });
        nextPanel.addView(camStep.root);

        hwcSwitch = LauncherUi.switchRow(ctx, nextPanel, "Upscale HWC (0 ms)",
                "Desative ao usar SGSR v1", hwcOn, val -> {
            if (syncingSwitches) return;
            hwcOn = val;
            if (val && sgsrOn) {
                sgsrOn = false;
                if (sgsrSwitch != null) {
                    syncingSwitches = true;
                    sgsrSwitch.setChecked(false);
                    syncingSwitches = false;
                }
                applyAndPersistLive();
                updateSgsrNote();
            }
            markRestartNeeded();
        });
        LauncherUi.switchRow(ctx, nextPanel, "Shaders FP16 (Adreno)", null, fp16On, val -> {
            fp16On = val;
            markRestartNeeded();
        });
        LauncherUi.switchRow(ctx, nextPanel, "VSync (FIFO)", null, vsyncOn, val -> {
            vsyncOn = val;
            markRestartNeeded();
        });

        restartBtn = LauncherUi.actionButton(ctx, "Salvar e Reiniciar Jogo", false);
        restartBtn.setTextColor(LauncherUi.COL_GOLD_HI);
        restartBtn.setVisibility(View.GONE);
        restartBtn.setOnClickListener(v -> beginExit(true, true));
        LinearLayout.LayoutParams rblp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rblp.topMargin = dp(8);
        nextPanel.addView(restartBtn, rblp);

        scroll.addView(body);
        drawer.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        // ---- Fixed Footer (Always reachable: Resume + Save & Exit to Launcher) ----
        drawer.addView(LauncherUi.divider(ctx));

        resumeBtn = LauncherUi.actionButton(ctx, "Voltar ao Jogo", true);
        resumeBtn.setMinimumHeight(dp(44));
        resumeBtn.setOnClickListener(v -> setOpen(false));
        LinearLayout.LayoutParams flp1 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        flp1.topMargin = dp(4);
        flp1.bottomMargin = dp(6);
        drawer.addView(resumeBtn, flp1);

        LinearLayout exitRow = new LinearLayout(ctx);
        exitRow.setOrientation(LinearLayout.HORIZONTAL);

        saveExitBtn = LauncherUi.actionButton(ctx, "Salvar e Sair p/ Launcher", false);
        saveExitBtn.setMinimumHeight(dp(44));
        saveExitBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        saveExitBtn.setTextColor(LauncherUi.COL_OK);
        saveExitBtn.setBackground(LauncherUi.interactiveBg(ctx, LauncherUi.COL_OK_BG,
                Color.rgb(34, 62, 42), 10, true));
        saveExitBtn.setOnClickListener(v -> beginExit(true, false));

        quitNoSaveBtn = LauncherUi.actionButton(ctx, "Sair s/ Salvar", false);
        quitNoSaveBtn.setMinimumHeight(dp(44));
        quitNoSaveBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        quitNoSaveBtn.setTextColor(LauncherUi.COL_ERR);
        quitNoSaveBtn.setOnClickListener(v -> beginExit(false, false));

        LinearLayout.LayoutParams lpSave = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.55f);
        lpSave.rightMargin = dp(6);
        exitRow.addView(saveExitBtn, lpSave);
        exitRow.addView(quitNoSaveBtn, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f));
        drawer.addView(exitRow);

        FrameLayout.LayoutParams dlp = new FrameLayout.LayoutParams(
                drawerW, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.END);
        modalLayer.addView(drawer, dlp);
        root.addView(modalLayer, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        parent.addView(root);
        updateSgsrNote();
    }

    public boolean isOpen() { return open; }
    public boolean isExiting() { return exiting; }

    public void toggle() {
        if (exiting) return;
        setOpen(!open);
    }

    public void setOpen(boolean show) {
        if (exiting && show) return;
        if (open == show) return;
        open = show;
        host.onMenuVisibilityChanged(show);
        if (show) {
            triggerPill.setVisibility(View.GONE);
            modalLayer.setVisibility(View.VISIBLE);
            drawer.setTranslationX(drawer.getWidth() > 0 ? drawer.getWidth() : dp(420));
            drawer.animate().translationX(0f).setDuration(180)
                    .setInterpolator(new DecelerateInterpolator()).start();
            scrim.setAlpha(0f);
            scrim.animate().alpha(1f).setDuration(160).start();
            ui.removeCallbacks(perfTicker);
            ui.post(perfTicker);
            resumeBtn.post(resumeBtn::requestFocus);
        } else {
            ui.removeCallbacks(perfTicker);
            modalLayer.setVisibility(View.GONE);
            triggerPill.setVisibility(View.VISIBLE);
        }
    }

    public void showToast(String msg, int durationMs) {
        ui.removeCallbacks(hideToast);
        toastBanner.setText(msg);
        toastBanner.setVisibility(View.VISIBLE);
        if (durationMs > 0) ui.postDelayed(hideToast, durationMs);
    }

    public boolean handleKeyEvent(KeyEvent e) {
        if (!open) return false;
        int kc = e.getKeyCode();
        int act = e.getAction();
        if (kc == KeyEvent.KEYCODE_BACK || kc == KeyEvent.KEYCODE_BUTTON_B || kc == KeyEvent.KEYCODE_ESCAPE) {
            if (act == KeyEvent.ACTION_UP && !exiting) setOpen(false);
            return true;
        }
        if (kc == KeyEvent.KEYCODE_BUTTON_A) {
            KeyEvent mapped = new KeyEvent(e.getDownTime(), e.getEventTime(), act,
                    KeyEvent.KEYCODE_DPAD_CENTER, e.getRepeatCount(), e.getMetaState(),
                    e.getDeviceId(), e.getScanCode(), e.getFlags(), e.getSource());
            modalLayer.dispatchKeyEvent(mapped);
            return true;
        }
        if (kc == KeyEvent.KEYCODE_DPAD_UP || kc == KeyEvent.KEYCODE_DPAD_DOWN ||
            kc == KeyEvent.KEYCODE_DPAD_LEFT || kc == KeyEvent.KEYCODE_DPAD_RIGHT ||
            kc == KeyEvent.KEYCODE_DPAD_CENTER || kc == KeyEvent.KEYCODE_ENTER) {
            modalLayer.dispatchKeyEvent(e);
            return true;
        }
        // Consume all other gamepad buttons while menu is open
        int src = e.getSource();
        if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
            return true;
        }
        return false;
    }

    public boolean handleMotionEvent(MotionEvent ev) {
        if (!open) return false;
        if ((ev.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK)
            return false;
        long now = android.os.SystemClock.uptimeMillis();
        if (now - lastStickNavMs < 170) return true;
        float hx = ev.getAxisValue(MotionEvent.AXIS_HAT_X);
        float hy = ev.getAxisValue(MotionEvent.AXIS_HAT_Y);
        float lx = ev.getAxisValue(MotionEvent.AXIS_X);
        float ly = ev.getAxisValue(MotionEvent.AXIS_Y);
        float ax = Math.abs(hx) > 0.5f ? hx : lx;
        float ay = Math.abs(hy) > 0.5f ? hy : ly;
        int key = 0;
        if (ay < -0.6f) key = KeyEvent.KEYCODE_DPAD_UP;
        else if (ay > 0.6f) key = KeyEvent.KEYCODE_DPAD_DOWN;
        else if (ax < -0.6f) key = KeyEvent.KEYCODE_DPAD_LEFT;
        else if (ax > 0.6f) key = KeyEvent.KEYCODE_DPAD_RIGHT;
        if (key != 0) {
            lastStickNavMs = now;
            modalLayer.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, key));
            modalLayer.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP, key));
        }
        return true;
    }

    private void beginExit(boolean saveFirst, boolean restartAfter) {
        if (exiting) return;
        exiting = true;
        open = false;
        ui.removeCallbacks(perfTicker);
        modalLayer.setVisibility(View.GONE);
        triggerPill.setVisibility(View.GONE);
        host.onMenuVisibilityChanged(false);
        writeSyncProperties(restartAfter);
        showToast(saveFirst ? "Salvando jogo (Quicksave F5)..." : "Voltando ao Launcher...", 0);
        host.onExitToLauncher(saveFirst, restartAfter);
    }

    private void applyAndPersistLive() {
        int fpsLimit = FPS_LIMIT_V[fpsLimitIdx];
        int dzPct = DEADZONE_V[deadzoneIdx];
        host.onApplyLiveSettings(fpsLimit, fpsModeIdx, fpsCornerIdx,
                sgsrOn, mutedOn, touchOn, autoHideTouch,
                nintendoOn, dzPct, invertYOn, rumbleOn, combosOn, lockOn);
        persistConfigs(false);
    }

    private void markRestartNeeded() {
        restartDirty = true;
        restartBtn.setVisibility(View.VISIBLE);
        persistConfigs(false);
    }

    private void updateSgsrNote() {
        sgsrNote.setVisibility((sgsrOn && initialHwcOn) ? View.VISIBLE : View.GONE);
    }

    private void persistConfigs(boolean restartAfter) {
        prefs.edit()
                .putInt("fps_limit", fpsLimitIdx)
                .putInt("fps_mode", fpsModeIdx)
                .putInt("fps_corner", fpsCornerIdx)
                .putBoolean("adv_sgsr", sgsrOn)
                .putBoolean("touch", touchOn)
                .putBoolean("auto_hide_touch", autoHideTouch)
                .putBoolean("nintendo", nintendoOn)
                .putInt("deadzone", deadzoneIdx)
                .putBoolean("invert_y", invertYOn)
                .putBoolean("rumble", rumbleOn)
                .putBoolean("pad_combos", combosOn)
                .putBoolean("lockon", lockOn)
                .putInt("res", resIdx)
                .putInt("shadow", shadowIdx)
                .putInt("ini_grass", grassVal)
                .putInt("ini_fov", fovVal)
                .putInt("cam_preset", camPresetIdx)
                .putBoolean("adv_hwc", hwcOn)
                .putBoolean("adv_fp16", fp16On)
                .putBoolean("vsync", vsyncOn)
                .putInt("profile_card", -1)
                .commit();

        if (gameDir == null) return;
        File save = new File(gameDir, "port/save");
        save.mkdirs();
        writeText(new File(save, "touch.cfg"), (touchOn ? "1" : "0") + " " + (nintendoOn ? "1" : "0") + "\n");
        writeText(new File(save, "controller.cfg"),
                DEADZONE_V[deadzoneIdx] + " " + (invertYOn ? "1" : "0") + " " + (rumbleOn ? "1" : "0")
                        + " " + (autoHideTouch ? "1" : "0") + " " + (combosOn ? "1" : "0")
                        + " " + (lockOn ? "1" : "0") + "\n");
        writeText(new File(save, "hud.cfg"),
                fpsModeIdx + " " + fpsCornerIdx + " " + FPS_LIMIT_V[fpsLimitIdx] + "\n");
        writeSyncProperties(restartAfter);
    }

    public void writeSyncProperties(boolean restartAfter) {
        if (gameDir == null) return;
        File save = new File(gameDir, "port/save");
        save.mkdirs();
        Properties p = new Properties();
        p.setProperty("fps_limit", Integer.toString(fpsLimitIdx));
        p.setProperty("fps_mode", Integer.toString(fpsModeIdx));
        p.setProperty("fps_corner", Integer.toString(fpsCornerIdx));
        p.setProperty("adv_sgsr", Boolean.toString(sgsrOn));
        p.setProperty("touch", Boolean.toString(touchOn));
        p.setProperty("auto_hide_touch", Boolean.toString(autoHideTouch));
        p.setProperty("nintendo", Boolean.toString(nintendoOn));
        p.setProperty("deadzone", Integer.toString(deadzoneIdx));
        p.setProperty("invert_y", Boolean.toString(invertYOn));
        p.setProperty("rumble", Boolean.toString(rumbleOn));
        p.setProperty("pad_combos", Boolean.toString(combosOn));
        p.setProperty("lockon", Boolean.toString(lockOn));
        p.setProperty("res", Integer.toString(resIdx));
        p.setProperty("shadow", Integer.toString(shadowIdx));
        p.setProperty("ini_grass", Integer.toString(grassVal));
        p.setProperty("ini_fov", Integer.toString(fovVal));
        p.setProperty("cam_preset", Integer.toString(camPresetIdx));
        p.setProperty("adv_hwc", Boolean.toString(hwcOn));
        p.setProperty("adv_fp16", Boolean.toString(fp16On));
        p.setProperty("vsync", Boolean.toString(vsyncOn));
        p.setProperty("restart_game", restartAfter ? "1" : "0");
        File f = new File(save, "ingame_sync.properties");
        try (FileOutputStream fos = new FileOutputStream(f)) {
            p.store(fos, "in-game menu sync");
            fos.getFD().sync();
        } catch (Throwable ignored) {
        }
    }

    private Button makeQuickBtn(String label, int textCol) {
        Button b = new Button(ctx);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setTextColor(textCol);
        b.setBackground(LauncherUi.interactiveBg(ctx, LauncherUi.COL_SURFACE, LauncherUi.COL_SURFACE_HI, 10, true));
        b.setMinimumHeight(dp(40));
        b.setPadding(dp(8), dp(4), dp(8), dp(4));
        b.setFocusable(true);
        return b;
    }

    private void addWeighted(LinearLayout row, View v, int rightMarginDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        if (rightMarginDp > 0) lp.rightMargin = dp(rightMarginDp);
        row.addView(v, lp);
    }

    private int[][] computeModes(int aspect) {
        int w, h;
        WindowManager wm = (WindowManager) ctx.getSystemService(Context.WINDOW_SERVICE);
        if (wm != null && wm.getDefaultDisplay() != null) {
            Point sz = new Point();
            wm.getDefaultDisplay().getRealSize(sz);
            w = Math.max(sz.x, sz.y);
            h = Math.min(sz.x, sz.y);
        } else {
            DisplayMetrics dm = ctx.getResources().getDisplayMetrics();
            w = Math.max(dm.widthPixels, dm.heightPixels);
            h = Math.min(dm.widthPixels, dm.heightPixels);
        }
        int an = ASPECT_V[aspect][0], ad = ASPECT_V[aspect][1];
        if (an == 0) { an = w; ad = h; }
        int top = (int) Math.min(h, (long) w * ad / an);
        java.util.ArrayList<int[]> l = new java.util.ArrayList<>();
        l.add(new int[]{(int) ((long) top * an / ad) & ~1, top});
        for (int mh : MODE_HEIGHTS) if (mh < top) l.add(new int[]{(int) ((long) mh * an / ad) & ~1, mh});
        return l.toArray(new int[0][]);
    }

    private static int findModeForHeight(int[][] m, int targetH) {
        for (int i = 0; i < m.length; i++) if (m[i][1] <= targetH) return i;
        return m.length - 1;
    }

    private static void writeText(File f, String content) {
        try (Writer w = new OutputStreamWriter(new FileOutputStream(f), StandardCharsets.UTF_8)) {
            w.write(content);
        } catch (Throwable ignored) {
        }
    }

    private int dp(int v) { return LauncherUi.dp(ctx, v); }
    private static int clamp(int v, int lo, int hi) { return Math.max(lo, Math.min(hi, v)); }
}
