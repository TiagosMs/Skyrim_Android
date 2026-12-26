package com.tj.skyrim;

import android.content.ContentResolver;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/* Skyrim (2011) .ess binary save parser & backup manager.
 * Decodes the TESV_SAVEGAME header (character name, level, race, location,
 * play time, and embedded raw RGB24/RGBA32 screenshot thumbnail) and provides
 * safe .zip backup/restore and autosave cleanup. */
public final class SaveManager {
    private static final byte[] MAGIC = "TESV_SAVEGAME".getBytes(StandardCharsets.US_ASCII);

    public static final class SaveEntry {
        public final File file;
        public final String fileName;
        public final long fileSize;
        public final long lastModified;
        public final boolean isAutosave;
        public final boolean isQuicksave;
        public boolean headerValid;
        public int version;
        public int saveNumber;
        public String playerName = "";
        public int playerLevel;
        public String playerLocation = "";
        public String playTime = "";
        public String raceId = "";
        public String raceDisplay = "";
        public int shotWidth;
        public int shotHeight;
        public Bitmap thumbnail;

        public SaveEntry(File file) {
            this.file = file;
            this.fileName = file.getName();
            this.fileSize = file.length();
            this.lastModified = file.lastModified();
            String lo = fileName.toLowerCase(Locale.US);
            this.isAutosave = lo.startsWith("autosave");
            this.isQuicksave = lo.startsWith("quicksave");
        }

        public String displayTitle() {
            if (headerValid && !playerName.isEmpty()) {
                return playerName + " · Nv. " + playerLevel;
            }
            String n = fileName;
            if (n.toLowerCase(Locale.US).endsWith(".ess")) n = n.substring(0, n.length() - 4);
            return n;
        }

        public String displaySubtitle() {
            List<String> parts = new ArrayList<>();
            if (headerValid) {
                if (!playerLocation.isEmpty()) parts.add(playerLocation);
                if (!raceDisplay.isEmpty()) parts.add(raceDisplay);
                if (!playTime.isEmpty()) parts.add(playTime);
            }
            parts.add(formatDate(lastModified));
            parts.add(formatSize(fileSize));
            return joinMid(parts);
        }
    }

    public static File savesDir(File gameDir) {
        if (gameDir == null) return null;
        return new File(gameDir, "port/save/Documents/My Games/Skyrim/Saves");
    }

    public static List<SaveEntry> scanSaves(File gameDir, boolean decodeThumbnails, int maxThumbs) {
        List<SaveEntry> out = new ArrayList<>();
        File dir = savesDir(gameDir);
        if (dir == null || !dir.isDirectory()) return out;
        File[] files = dir.listFiles();
        if (files == null) return out;
        for (File f : files) {
            if (f.isFile() && f.getName().toLowerCase(Locale.US).endsWith(".ess")) {
                out.add(new SaveEntry(f));
            }
        }
        Collections.sort(out, (a, b) -> Long.compare(b.lastModified, a.lastModified));
        for (int i = 0; i < out.size(); i++) {
            boolean wantThumb = decodeThumbnails && (maxThumbs < 0 || i < maxThumbs);
            parseHeader(out.get(i), wantThumb);
        }
        return out;
    }

    public static SaveEntry loadLatestSave(File gameDir) {
        List<SaveEntry> list = scanSaves(gameDir, true, 1);
        return list.isEmpty() ? null : list.get(0);
    }

    private static int u16(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8);
    }

    private static int u32(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8)
                | ((b[o + 2] & 0xFF) << 16) | ((b[o + 3] & 0xFF) << 24);
    }

    private static int readFully(InputStream in, byte[] dst, int len) throws Exception {
        int off = 0;
        while (off < len) {
            int n = in.read(dst, off, len - off);
            if (n <= 0) break;
            off += n;
        }
        return off;
    }

    private static final class Reader {
        final byte[] buf;
        int pos;
        Reader(byte[] buf) { this.buf = buf; }
        boolean canRead(int n) { return pos + n <= buf.length; }
        int readU16() { int v = u16(buf, pos); pos += 2; return v; }
        int readU32() { int v = u32(buf, pos); pos += 4; return v; }
        void skip(int n) { pos += n; }
        String readWString() {
            if (!canRead(2)) return "";
            int len = readU16();
            if (len <= 0 || !canRead(len)) return "";
            String s = new String(buf, pos, len, StandardCharsets.UTF_8).trim();
            pos += len;
            return s;
        }
    }

    private static void parseHeader(SaveEntry entry, boolean decodeThumb) {
        try (InputStream in = new BufferedInputStream(new FileInputStream(entry.file), 65536)) {
            byte[] lead = new byte[17];
            if (readFully(in, lead, 17) < 17) return;
            for (int i = 0; i < MAGIC.length; i++) {
                if (lead[i] != MAGIC[i]) return;
            }
            int headerSize = u32(lead, 13);
            if (headerSize < 32 || headerSize > 65536) return;
            byte[] hdr = new byte[headerSize];
            if (readFully(in, hdr, headerSize) < headerSize) return;

            Reader r = new Reader(hdr);
            if (!r.canRead(8)) return;
            entry.version = r.readU32();
            entry.saveNumber = r.readU32();
            entry.playerName = r.readWString();
            if (!r.canRead(4)) return;
            entry.playerLevel = r.readU32();
            entry.playerLocation = r.readWString();
            entry.playTime = r.readWString();
            entry.raceId = r.readWString();
            entry.raceDisplay = friendlyRace(entry.raceId);
            if (!r.canRead(2 + 4 + 4 + 8 + 4 + 4)) return;
            r.skip(2 + 4 + 4 + 8); // sex, curExp, reqExp, filetime
            entry.shotWidth = r.readU32();
            entry.shotHeight = r.readU32();
            entry.headerValid = true;

            if (decodeThumb && entry.shotWidth >= 32 && entry.shotWidth <= 1024
                    && entry.shotHeight >= 32 && entry.shotHeight <= 1024) {
                int bpp = (entry.version >= 12) ? 4 : 3;
                long rawLenL = (long) entry.shotWidth * (long) entry.shotHeight * bpp;
                if (rawLenL > 0 && rawLenL <= 4L * 1024 * 1024) {
                    int rawLen = (int) rawLenL;
                    byte[] raw = new byte[rawLen];
                    if (readFully(in, raw, rawLen) == rawLen) {
                        int count = entry.shotWidth * entry.shotHeight;
                        int[] px = new int[count];
                        for (int i = 0, o = 0; i < count; i++, o += bpp) {
                            int red = raw[o] & 0xFF;
                            int grn = raw[o + 1] & 0xFF;
                            int blu = raw[o + 2] & 0xFF;
                            px[i] = Color.rgb(red, grn, blu);
                        }
                        entry.thumbnail = Bitmap.createBitmap(px, entry.shotWidth, entry.shotHeight,
                                Bitmap.Config.RGB_565);
                    }
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private static String friendlyRace(String raw) {
        if (raw == null || raw.isEmpty()) return "";
        String lo = raw.toLowerCase(Locale.US);
        if (lo.contains("nord")) return "Nórdico";
        if (lo.contains("imperial")) return "Imperial";
        if (lo.contains("breton")) return "Bretão";
        if (lo.contains("redguard")) return "Guarda Vermelho";
        if (lo.contains("highelf") || lo.contains("altmer")) return "Elfo Alto";
        if (lo.contains("darkelf") || lo.contains("dunmer")) return "Elfo Negro";
        if (lo.contains("woodelf") || lo.contains("bosmer")) return "Elfo da Floresta";
        if (lo.contains("orc") || lo.contains("orsimer")) return "Orc";
        if (lo.contains("khajiit")) return "Khajiit";
        if (lo.contains("argonian")) return "Argoniano";
        return raw.replace("Race", "").trim();
    }

    public static int backupSavesToUri(ContentResolver cr, File gameDir, Uri destUri) throws Exception {
        File dir = savesDir(gameDir);
        if (dir == null || !dir.isDirectory()) throw new IllegalStateException("Pasta de saves não encontrada.");
        File[] files = dir.listFiles();
        if (files == null || files.length == 0) throw new IllegalStateException("Nenhum save encontrado para backup.");
        int count = 0;
        byte[] buf = new byte[131072];
        try (ZipOutputStream zos = new ZipOutputStream(cr.openOutputStream(destUri))) {
            for (File f : files) {
                if (!f.isFile()) continue;
                String lo = f.getName().toLowerCase(Locale.US);
                if (!lo.endsWith(".ess") && !lo.endsWith(".skse")) continue;
                zos.putNextEntry(new ZipEntry(f.getName()));
                try (FileInputStream in = new FileInputStream(f)) {
                    for (int n; (n = in.read(buf)) > 0; ) zos.write(buf, 0, n);
                }
                zos.closeEntry();
                count++;
            }
        }
        if (count == 0) throw new IllegalStateException("Nenhum arquivo .ess encontrado.");
        return count;
    }

    public static int restoreSavesFromUri(ContentResolver cr, Uri srcUri, File gameDir) throws Exception {
        File dir = savesDir(gameDir);
        if (dir == null) throw new IllegalStateException("Pasta do jogo não selecionada.");
        dir.mkdirs();
        String canonDir = dir.getCanonicalPath() + File.separator;
        int restored = 0;
        byte[] buf = new byte[131072];
        try (InputStream raw = cr.openInputStream(srcUri)) {
            if (raw == null) throw new IllegalStateException("Não foi possível abrir o backup.");
            try (ZipInputStream zis = new ZipInputStream(new BufferedInputStream(raw, 65536))) {
                ZipEntry e;
                while ((e = zis.getNextEntry()) != null) {
                    if (e.isDirectory()) continue;
                    String baseName = new File(e.getName().replace('\\', '/')).getName();
                    String lo = baseName.toLowerCase(Locale.US);
                    if (!lo.endsWith(".ess") && !lo.endsWith(".skse")) continue;
                    File dst = new File(dir, baseName);
                    if (!dst.getCanonicalPath().startsWith(canonDir)) continue;
                    try (FileOutputStream out = new FileOutputStream(dst)) {
                        for (int n; (n = zis.read(buf)) > 0; ) out.write(buf, 0, n);
                    }
                    restored++;
                }
            }
        }
        if (restored == 0) throw new IllegalArgumentException("O ZIP não contém arquivos .ess do Skyrim.");
        return restored;
    }

    public static boolean deleteSave(SaveEntry entry) {
        if (entry == null || entry.file == null) return false;
        File bak = new File(entry.file.getParentFile(), entry.fileName + ".bak");
        if (bak.exists()) //noinspection ResultOfMethodCallIgnored
            bak.delete();
        return entry.file.delete();
    }

    public static final class CleanupResult {
        public final int removedCount;
        public final long freedBytes;
        public CleanupResult(int removedCount, long freedBytes) {
            this.removedCount = removedCount;
            this.freedBytes = freedBytes;
        }
    }

    public static CleanupResult cleanOldAutosaves(File gameDir, int keepNewest) {
        File dir = savesDir(gameDir);
        if (dir == null || !dir.isDirectory()) return new CleanupResult(0, 0);
        File[] files = dir.listFiles();
        if (files == null) return new CleanupResult(0, 0);
        List<File> autos = new ArrayList<>();
        List<File> baks = new ArrayList<>();
        for (File f : files) {
            if (!f.isFile()) continue;
            String lo = f.getName().toLowerCase(Locale.US);
            if (lo.startsWith("autosave") && lo.endsWith(".ess")) autos.add(f);
            else if (lo.endsWith(".ess.bak")) baks.add(f);
        }
        Collections.sort(autos, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
        int removed = 0;
        long freed = 0;
        for (int i = keepNewest; i < autos.size(); i++) {
            long sz = autos.get(i).length();
            if (autos.get(i).delete()) { removed++; freed += sz; }
        }
        for (File b : baks) {
            long sz = b.length();
            if (b.delete()) { removed++; freed += sz; }
        }
        return new CleanupResult(removed, freed);
    }

    public static String formatDate(long ms) {
        if (ms <= 0) return "";
        return new SimpleDateFormat("dd/MM HH:mm", Locale.getDefault()).format(new Date(ms));
    }

    public static String formatSize(long bytes) {
        if (bytes >= 1024L * 1024L * 1024L) {
            return String.format(Locale.US, "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
        }
        if (bytes >= 1024L * 1024L) {
            return String.format(Locale.US, "%.1f MB", bytes / (1024.0 * 1024.0));
        }
        if (bytes >= 1024L) {
            return String.format(Locale.US, "%.0f KB", bytes / 1024.0);
        }
        return bytes + " B";
    }

    private static String joinMid(List<String> parts) {
        StringBuilder sb = new StringBuilder();
        for (String p : parts) {
            if (p == null || p.isEmpty()) continue;
            if (sb.length() > 0) sb.append(" · ");
            sb.append(p);
        }
        return sb.toString();
    }
}
