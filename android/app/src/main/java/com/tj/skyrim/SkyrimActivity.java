package com.tj.skyrim;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.app.Presentation;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.system.Os;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import java.io.File;
import java.io.FileWriter;
import java.util.Date;
import java.util.List;
import org.libsdl.app.SDLActivity;

public class SkyrimActivity extends SDLActivity implements InGameMenuOverlay.Host {
    private InGameMenuOverlay quickMenu;
    private File gameDir;
    private final Handler uiHandler = new Handler(Looper.getMainLooper());

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "dxvk_d3d9", "main" };
    }

    /* argv[1] = game folder, argv[2] = save folder, from the launcher. */
    @Override
    protected String[] getArguments() {
        String game = getIntent().getStringExtra("game");
        return game == null ? new String[0] : new String[] { game };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        saveLastExit();
        String gamePath = getIntent().getStringExtra("game");
        gameDir = (gamePath != null && !gamePath.isEmpty()) ? new File(gamePath) : null;

        SharedPreferences prefs = getSharedPreferences("launcher", MODE_PRIVATE);
        if (!prefs.getBoolean("migrated_r11_off_v24", false)) {
            prefs.edit().putBoolean("adv_r11g11b10f", false).putBoolean("migrated_r11_off_v24", true).apply();
        }
        try {
            boolean vsync = prefs.getBoolean("vsync", false);
            Os.setenv("SKY_VSYNC", vsync ? "1" : "0", true);
        } catch (Throwable ignored) {
        }
        DriverManager.applyDriverEnv(this,
                prefs.getString("vulkan_driver", ""),
                prefs.getBoolean("gpu_turbo", true),
                prefs.getBoolean("adv_hwc", true),
                prefs.getBoolean("adv_sgsr", false),
                prefs.getBoolean("adv_r11g11b10f", false),
                prefs.getBoolean("adv_fp16", true),
                prefs.getBoolean("adv_tu_noconform", true));
        super.onCreate(savedInstanceState);
        if (!mBrokenLibraries) {
            try { nativeBindActivity(); } catch (Throwable ignored) {}
            if (mLayout != null) {
                quickMenu = new InGameMenuOverlay(this, mLayout, gameDir, this);
            }
        }
        if (BuildConfig.DUAL) startHudScreen();
    }

    @Override
    protected void onDestroy() {
        if (!mBrokenLibraries) {
            try { nativeUnbindActivity(); } catch (Throwable ignored) {}
        }
        if (hudScreen != null) { hudScreen.dismiss(); hudScreen = null; }
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        if (quickMenu != null) {
            quickMenu.toggle();
            return;
        }
        super.onBackPressed();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (quickMenu != null) {
            if (quickMenu.isOpen()) {
                return quickMenu.handleKeyEvent(event);
            }
            if (event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
                if (event.getAction() == KeyEvent.ACTION_UP) quickMenu.toggle();
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if (quickMenu != null && quickMenu.isOpen()) {
            return quickMenu.handleMotionEvent(ev);
        }
        return super.dispatchGenericMotionEvent(ev);
    }

    /* Invoked from native runtime (input.c Select+Start chord) on any thread. */
    public void onNativeToggleMenu() {
        uiHandler.post(() -> {
            if (quickMenu != null) quickMenu.toggle();
        });
    }

    // ---- InGameMenuOverlay.Host ----
    @Override
    public void onMenuVisibilityChanged(boolean open) {
        if (!mBrokenLibraries) {
            try { nativeSetMenuOpen(open); } catch (Throwable ignored) {}
        }
    }

    @Override
    public void onApplyLiveSettings(int fpsLimit, int fpsMode, int fpsCorner,
                                    boolean sgsr, boolean muted,
                                    boolean touchOn, boolean autoHideTouch,
                                    boolean nintendo, int deadzonePct,
                                    boolean invertY, boolean rumble, boolean combos,
                                    boolean lockOn) {
        if (!mBrokenLibraries) {
            try {
                nativeApplyLiveSettings(fpsLimit, fpsMode, fpsCorner, sgsr, muted,
                        touchOn, autoHideTouch, nintendo, deadzonePct, invertY, rumble, combos, lockOn);
            } catch (Throwable ignored) {}
        }
    }

    @Override
    public void onQuickSave() {
        if (!mBrokenLibraries) {
            try { nativeTriggerQuickSave(); } catch (Throwable ignored) {}
        }
    }

    @Override
    public void onQuickLoad() {
        if (!mBrokenLibraries) {
            try { nativeTriggerQuickLoad(); } catch (Throwable ignored) {}
        }
    }

    @Override
    public void onToggleConsole() {
        if (!mBrokenLibraries) {
            try { nativeToggleConsole(); } catch (Throwable ignored) {}
        }
    }

    @Override
    public float[] queryPerfStats() {
        if (mBrokenLibraries) return null;
        try { return nativeGetPerfStats(); } catch (Throwable ignored) { return null; }
    }

    @Override
    public void onExitToLauncher(boolean saveFirst, boolean restartAfter) {
        new Thread(() -> {
            if (saveFirst && !mBrokenLibraries) {
                long before = latestSaveMtime(gameDir);
                try { nativeTriggerQuickSave(); } catch (Throwable ignored) {}
                long deadline = System.currentTimeMillis() + 3500L;
                boolean saved = false;
                while (System.currentTimeMillis() < deadline) {
                    try { Thread.sleep(150); } catch (InterruptedException ignored) { break; }
                    if (latestSaveMtime(gameDir) > before) {
                        saved = true;
                        // Give Skyrim 400 ms to finish closing and flushing the .ess file
                        try { Thread.sleep(400); } catch (InterruptedException ignored) {}
                        break;
                    }
                }
                final String msg = saved ? "Save concluído · Voltando ao Launcher..."
                                         : "Voltando ao Launcher...";
                uiHandler.post(() -> { if (quickMenu != null) quickMenu.showToast(msg, 0); });
            }
            if (!mBrokenLibraries) {
                try { nativePrepareExit(); } catch (Throwable ignored) {}
            }
            uiHandler.post(() -> {
                Intent i = new Intent(SkyrimActivity.this, LauncherActivity.class);
                i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                i.putExtra("from_game", true);
                i.putExtra("restart_game", restartAfter);
                startActivity(i);
                finish();
                // Terminate only this isolated :game process so next launch starts clean
                uiHandler.postDelayed(() -> Process.killProcess(Process.myPid()), 180);
            });
        }, "game-exit").start();
    }

    private static long latestSaveMtime(File dir) {
        File saves = SaveManager.savesDir(dir);
        if (saves == null || !saves.isDirectory()) return 0L;
        File[] files = saves.listFiles();
        if (files == null) return 0L;
        long max = 0L;
        for (File f : files) {
            if (f.isFile() && f.getName().toLowerCase().endsWith(".ess")) {
                long m = f.lastModified();
                if (m > max) max = m;
            }
        }
        return max;
    }

    // ---- Native JNI hooks (runtime/ingame_menu.cpp & runtime/hud_screen.cpp) ----
    private native void nativeBindActivity();
    private native void nativeUnbindActivity();
    private static native void nativeSetMenuOpen(boolean open);
    private static native void nativeApplyLiveSettings(
            int fpsLimit, int fpsMode, int fpsCorner,
            boolean sgsr, boolean muted,
            boolean touchOn, boolean autoHideTouch,
            boolean nintendo, int deadzonePct,
            boolean invertY, boolean rumble, boolean combos, boolean lockOn);
    private static native void nativeTriggerQuickSave();
    private static native void nativeTriggerQuickLoad();
    private static native void nativeToggleConsole();
    private static native void nativePrepareExit();
    private static native float[] nativeGetPerfStats();
    static native void nativeHudSurface(android.view.Surface surface);

    // ---- Dual build: the HUD on the second display (runtime/hud_screen.cpp) ----
    private Presentation hudScreen;
    private DisplayManager displays;

    private void startHudScreen() {
        displays = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        displays.registerDisplayListener(new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int id) { showHudScreen(); }
            @Override public void onDisplayRemoved(int id) {
                if (hudScreen != null && hudScreen.getDisplay().getDisplayId() == id) {
                    hudScreen.dismiss();
                    hudScreen = null;
                }
            }
            @Override public void onDisplayChanged(int id) {}
        }, new Handler(Looper.getMainLooper()));
        showHudScreen();
    }

    private Display secondDisplay() {
        Display[] p = displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
        for (Display d : p) if (d.getDisplayId() != Display.DEFAULT_DISPLAY) return d;
        for (Display d : displays.getDisplays()) if (d.getDisplayId() != Display.DEFAULT_DISPLAY) return d;
        return null;
    }

    private void showHudScreen() {
        if (hudScreen != null) return;
        Display d = secondDisplay();
        if (d == null) return;
        try {
            hudScreen = new Presentation(this, d);
            SurfaceView view = new SurfaceView(hudScreen.getContext());
            view.setBackgroundColor(Color.TRANSPARENT);
            view.getHolder().addCallback(new SurfaceHolder.Callback() {
                @Override public void surfaceCreated(SurfaceHolder h) {}
                @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int hgt) {
                    if (mBrokenLibraries) return;
                    nativeHudSurface(h.getSurface());
                }
                @Override public void surfaceDestroyed(SurfaceHolder h) {
                    if (mBrokenLibraries) return;
                    nativeHudSurface(null);
                }
            });
            hudScreen.setContentView(view);
            // the game keeps the input focus
            hudScreen.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                    | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            hudScreen.show();
        } catch (Exception e) {
            hudScreen = null;
        }
    }

    /* Why the previous run ended (crash, low memory kill, ...), kept in
     * files/last_exit.txt since log.txt is replaced on every launch. */
    private void saveLastExit() {
        if (Build.VERSION.SDK_INT < 30) return;
        try {
            ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
            List<ApplicationExitInfo> l = am.getHistoricalProcessExitReasons(null, 0, 3);
            String game = getIntent().getStringExtra("game");
            File dir = game != null ? new File(game, "port") : null;
            if (dir != null) dir.mkdirs();
            if (l.isEmpty() || dir == null) return;
            try (FileWriter w = new FileWriter(new File(dir, "last_exit.txt"))) {
                for (ApplicationExitInfo e : l) {
                    w.write(new Date(e.getTimestamp()) + ": reason " + reasonName(e.getReason())
                            + " status " + e.getStatus() + " importance " + e.getImportance()
                            + " pss " + e.getPss() / 1024 + "MB rss " + e.getRss() / 1024 + "MB"
                            + " desc " + e.getDescription() + "\n");
                }
                ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
                am.getMemoryInfo(mi);
                w.write("device RAM " + mi.totalMem / (1 << 20) + "MB, available now " + mi.availMem / (1 << 20)
                        + "MB, low-memory threshold " + mi.threshold / (1 << 20) + "MB\n");
            }
        } catch (Exception ignored) {
        }
    }

    private static String reasonName(int r) {
        switch (r) {
        case ApplicationExitInfo.REASON_LOW_MEMORY: return "LOW_MEMORY";
        case ApplicationExitInfo.REASON_CRASH: return "CRASH_JAVA";
        case ApplicationExitInfo.REASON_CRASH_NATIVE: return "CRASH_NATIVE";
        case ApplicationExitInfo.REASON_SIGNALED: return "SIGNALED";
        case ApplicationExitInfo.REASON_ANR: return "ANR";
        case ApplicationExitInfo.REASON_EXIT_SELF: return "EXIT_SELF";
        case ApplicationExitInfo.REASON_USER_REQUESTED: return "USER_REQUESTED";
        case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "EXCESSIVE_RESOURCE_USAGE";
        case ApplicationExitInfo.REASON_OTHER: return "OTHER";
        default: return "code " + r;
        }
    }
}
