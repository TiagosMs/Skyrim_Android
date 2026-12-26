package com.tj.skyrim;

import android.content.ContentResolver;
import android.content.Context;
import android.net.Uri;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONObject;

/* Session diagnostics (log.txt + last_exit.txt), shader cache maintenance,
 * storage breakdown calculator, and on-demand GitHub release checker. */
public final class DiagnosticsManager {
    private static final String REPO_LATEST_API =
            "https://api.github.com/repos/TiagosMs/Skyrim_Android/releases/latest";
    private static final Pattern WD_PAT = Pattern.compile("watchdog\\s+(\\d+)s:\\s+frames\\s+(\\d+)");
    private static final Pattern CPU_PAT = Pattern.compile("cpu:\\s+(\\d+)%");

    public static final class SessionReport {
        public boolean hasLog;
        public String gpuLine = "";
        public String swapchainSize = "";
        public String presentMode = "";
        public double avgFps = -1;
        public int lastCpuPct = -1;
        public int totalFrames;
        public int durationSec;
        public boolean kgslUnlocked;
        public boolean adpfOn;
        public boolean hwcUpscale;
        public String lastExitLine = "";
        public final List<String> alerts = new ArrayList<>();
    }

    public static final class StorageReport {
        public long gameBytes;
        public long modsBytes;
        public long savesBytes;
        public long cacheBytes;

        public long totalBytes() {
            return gameBytes + modsBytes + savesBytes + cacheBytes;
        }
    }

    public static final class UpdateInfo {
        public final String tag;
        public final String title;
        public final String url;
        public final String publishedAt;
        public final boolean isNewer;

        public UpdateInfo(String tag, String title, String url, String publishedAt, boolean isNewer) {
            this.tag = tag;
            this.title = title;
            this.url = url;
            this.publishedAt = publishedAt;
            this.isNewer = isNewer;
        }
    }

    public static SessionReport analyzeLastSession(File gameDir) {
        SessionReport rep = new SessionReport();
        if (gameDir == null || !gameDir.isDirectory()) return rep;

        File exitFile = new File(gameDir, "port/last_exit.txt");
        if (exitFile.isFile()) {
            try (BufferedReader r = new BufferedReader(new InputStreamReader(
                    new FileInputStream(exitFile), StandardCharsets.UTF_8))) {
                String line = r.readLine();
                if (line != null) rep.lastExitLine = line.trim();
            } catch (Exception ignored) {
            }
        }

        File logFile = new File(gameDir, "port/log.txt");
        if (!logFile.isFile()) return rep;
        rep.hasLog = true;

        int prevSec = -1, prevFrames = -1;
        double fpsSum = 0;
        int fpsSamples = 0;

        try (BufferedReader r = new BufferedReader(new InputStreamReader(
                new FileInputStream(logFile), StandardCharsets.UTF_8), 32768)) {
            String line;
            while ((line = r.readLine()) != null) {
                String trimmed = line.trim();
                if (trimmed.isEmpty()) continue;
                if (trimmed.contains("vulkan: custom driver active ->")
                        || trimmed.contains("vulkan: using system driver ->")) {
                    int arrow = trimmed.indexOf("->");
                    if (arrow > 0) rep.gpuLine = trimmed.substring(arrow + 2).trim();
                } else if (trimmed.contains("KGSL dynamic scaling unlocked")) {
                    rep.kgslUnlocked = true;
                    rep.adpfOn = trimmed.contains("ADPF=on");
                } else if (trimmed.contains("hwc: 0-ms hardware upscale enabled")) {
                    rep.hwcUpscale = true;
                } else if (trimmed.startsWith("info:") && trimmed.contains("Buffer size:")) {
                    int idx = trimmed.indexOf("Buffer size:");
                    rep.swapchainSize = trimmed.substring(idx + 12).trim();
                } else if (trimmed.startsWith("info:") && trimmed.contains("Present mode:")) {
                    int idx = trimmed.indexOf("Present mode:");
                    rep.presentMode = trimmed.substring(idx + 13).trim()
                            .replace("VK_PRESENT_MODE_", "").replace("_KHR", "");
                } else if (trimmed.startsWith("watchdog ")) {
                    Matcher m = WD_PAT.matcher(trimmed);
                    if (m.find()) {
                        int sec = Integer.parseInt(m.group(1));
                        int fr = Integer.parseInt(m.group(2));
                        rep.durationSec = sec;
                        rep.totalFrames = fr;
                        if (prevSec >= 0 && sec > prevSec && fr >= prevFrames) {
                            double fps = (fr - prevFrames) / (double) (sec - prevSec);
                            if (fps > 1.0 && fps <= 240.0) {
                                fpsSum += fps;
                                fpsSamples++;
                            }
                        }
                        prevSec = sec;
                        prevFrames = fr;
                    }
                } else if (trimmed.startsWith("cpu:")) {
                    Matcher m = CPU_PAT.matcher(trimmed);
                    if (m.find()) rep.lastCpuPct = Integer.parseInt(m.group(1));
                } else {
                    String lo = trimmed.toLowerCase(Locale.US);
                    if ((lo.startsWith("err:") || lo.contains("fatal") || lo.contains("deviceremoved")
                            || lo.contains("failed to ") || lo.startsWith("warn:  d3d9: vk_format"))
                            && rep.alerts.size() < 10) {
                        if (!rep.alerts.contains(trimmed)) rep.alerts.add(trimmed);
                    }
                }
            }
        } catch (Exception ignored) {
        }

        if (fpsSamples > 0) {
            rep.avgFps = fpsSum / fpsSamples;
        } else if (rep.durationSec > 0 && rep.totalFrames > 0) {
            rep.avgFps = rep.totalFrames / (double) rep.durationSec;
        }
        return rep;
    }

    public static StorageReport measureStorage(Context ctx, File gameDir) {
        StorageReport rep = new StorageReport();
        if (gameDir != null && gameDir.isDirectory()) {
            File portDir = new File(gameDir, "port");
            File modsDir = new File(gameDir, "port/mods");
            File savesDir = SaveManager.savesDir(gameDir);

            // Base game files: root + Data/ (excluding port/)
            File[] rootKids = gameDir.listFiles();
            if (rootKids != null) {
                for (File f : rootKids) {
                    if (f.getName().equalsIgnoreCase("port")) continue;
                    rep.gameBytes += dirSize(f, 4);
                }
            }
            rep.modsBytes = dirSize(modsDir, 6);
            rep.savesBytes = dirSize(savesDir, 2);

            // Legacy dxvk-cache inside port/save/
            File saveRoot = new File(portDir, "save");
            File[] sr = saveRoot.listFiles();
            if (sr != null) {
                for (File f : sr) {
                    if (f.isFile() && f.getName().toLowerCase(Locale.US).endsWith(".dxvk-cache")) {
                        rep.cacheBytes += f.length();
                    }
                }
            }
        }
        if (ctx != null) {
            File nb = ctx.getNoBackupFilesDir();
            rep.cacheBytes += dirSize(new File(nb, "dxvk_cache"), 4);
            rep.cacheBytes += dirSize(new File(nb, "mesa_cache"), 4);
            rep.cacheBytes += dirSize(new File(ctx.getCacheDir(), "mesa_cache"), 4);
            rep.cacheBytes += dirSize(new File(ctx.getCacheDir(), "dxvk_cache"), 4);
        }
        return rep;
    }

    private static long dirSize(File f, int maxDepth) {
        if (f == null || !f.exists()) return 0;
        if (f.isFile()) return f.length();
        if (maxDepth <= 0) return 0;
        File[] kids = f.listFiles();
        if (kids == null) return 0;
        long total = 0;
        for (File k : kids) {
            if (k.isFile()) total += k.length();
            else if (k.isDirectory()) total += dirSize(k, maxDepth - 1);
        }
        return total;
    }

    public static long clearShaderCaches(Context ctx, File gameDir) {
        long freed = 0;
        if (ctx != null) {
            File nb = ctx.getNoBackupFilesDir();
            freed += deleteTreeAndCount(new File(nb, "dxvk_cache"));
            freed += deleteTreeAndCount(new File(nb, "mesa_cache"));
            freed += deleteTreeAndCount(new File(ctx.getCacheDir(), "mesa_cache"));
            freed += deleteTreeAndCount(new File(ctx.getCacheDir(), "dxvk_cache"));
        }
        if (gameDir != null && gameDir.isDirectory()) {
            File saveRoot = new File(gameDir, "port/save");
            File[] sr = saveRoot.listFiles();
            if (sr != null) {
                for (File f : sr) {
                    if (f.isFile() && f.getName().toLowerCase(Locale.US).endsWith(".dxvk-cache")) {
                        long sz = f.length();
                        if (f.delete()) freed += sz;
                    }
                }
            }
        }
        return freed;
    }

    private static long deleteTreeAndCount(File f) {
        if (f == null || !f.exists()) return 0;
        if (f.isFile()) {
            long sz = f.length();
            return f.delete() ? sz : 0;
        }
        long sum = 0;
        File[] kids = f.listFiles();
        if (kids != null) {
            for (File k : kids) sum += deleteTreeAndCount(k);
        }
        //noinspection ResultOfMethodCallIgnored
        f.delete();
        return sum;
    }

    public static long exportLogToUri(ContentResolver cr, File gameDir, Uri destUri) throws Exception {
        if (gameDir == null) throw new IllegalStateException("Pasta do jogo não selecionada.");
        File logFile = new File(gameDir, "port/log.txt");
        File exitFile = new File(gameDir, "port/last_exit.txt");
        if (!logFile.isFile() && !exitFile.isFile()) {
            throw new IllegalStateException("Nenhum log encontrado ainda. Inicie o jogo uma vez primeiro.");
        }
        long written = 0;
        byte[] buf = new byte[65536];
        try (OutputStream out = cr.openOutputStream(destUri)) {
            if (out == null) throw new IllegalStateException("Não foi possível criar arquivo de destino.");
            if (exitFile.isFile()) {
                byte[] hdr = "=== LAST EXIT ===\n".getBytes(StandardCharsets.UTF_8);
                out.write(hdr);
                written += hdr.length;
                try (FileInputStream in = new FileInputStream(exitFile)) {
                    for (int n; (n = in.read(buf)) > 0; ) { out.write(buf, 0, n); written += n; }
                }
                byte[] sep = "\n=== LOG.TXT ===\n".getBytes(StandardCharsets.UTF_8);
                out.write(sep);
                written += sep.length;
            }
            if (logFile.isFile()) {
                try (FileInputStream in = new FileInputStream(logFile)) {
                    for (int n; (n = in.read(buf)) > 0; ) { out.write(buf, 0, n); written += n; }
                }
            }
        }
        return written;
    }

    public static UpdateInfo checkGithubUpdate(String currentVersion) throws Exception {
        HttpURLConnection conn = (HttpURLConnection) new URL(REPO_LATEST_API).openConnection();
        conn.setConnectTimeout(8000);
        conn.setReadTimeout(8000);
        conn.setRequestProperty("Accept", "application/vnd.github+json");
        conn.setRequestProperty("User-Agent", "SkyrimFork-Android/" + currentVersion);
        int code = conn.getResponseCode();
        if (code == 404) {
            return new UpdateInfo("", "Nenhuma release publicada ainda",
                    "https://github.com/TiagosMs/Skyrim_Android", "", false);
        }
        if (code != 200) {
            throw new IllegalStateException("HTTP " + code + " ao consultar GitHub.");
        }
        StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(conn.getInputStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) sb.append(line);
        } finally {
            conn.disconnect();
        }
        JSONObject o = new JSONObject(sb.toString());
        String tag = o.optString("tag_name", "").trim();
        String name = o.optString("name", tag).trim();
        String url = o.optString("html_url", "https://github.com/TiagosMs/Skyrim_Android/releases");
        String pub = o.optString("published_at", "");
        if (pub.length() >= 10) pub = pub.substring(0, 10);
        boolean newer = !tag.isEmpty() && !normalizeVer(tag).equals(normalizeVer(currentVersion));
        return new UpdateInfo(tag, name, url, pub, newer);
    }

    private static String normalizeVer(String v) {
        if (v == null) return "";
        String s = v.trim().toLowerCase(Locale.US);
        if (s.startsWith("v")) s = s.substring(1);
        int dash = s.indexOf('-');
        if (dash > 0) s = s.substring(0, dash);
        return s;
    }
}
