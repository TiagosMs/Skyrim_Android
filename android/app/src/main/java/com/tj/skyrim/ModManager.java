package com.tj.skyrim;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/* Skyrim (2011) plugin (.esm / .esp) discovery, TES4 header parsing, load-order
 * management (Plugins.txt + loadorder.txt) and fast background .zip / loose-file /
 * folder mod importing. */
public final class ModManager {
    private static final List<String> CANONICAL_ORDER = Arrays.asList(
            "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm"
    );

    public interface ProgressCallback {
        void onProgress(String message);
    }

    public static final class ImportResult {
        public final String summary;
        public final List<String> addedPlugins;
        public ImportResult(String summary, List<String> addedPlugins) {
            this.summary = summary;
            this.addedPlugins = addedPlugins;
        }
    }

    public static final class Plugin {
        public final String fileName;
        public final long fileSize;
        public boolean enabled;
        public boolean isMaster;        // TES4 ESM flag (0x01) or .esm extension
        public boolean isOfficial;      // Base game / official DLC
        public boolean isLocked;        // Skyrim.esm cannot be disabled
        public boolean isHighResPack;   // HighResTexturePack01-03.esp
        public boolean hasBsa;          // Paired <basename>.bsa present in Data/
        public int formVersion;         // 43 = LE (2011), 44 = SE/AE
        public String author = "";
        public String description = "";
        public final List<String> masters = new ArrayList<>();
        public final List<String> missingMasters = new ArrayList<>();

        public Plugin(String fileName, long fileSize) {
            this.fileName = fileName;
            this.fileSize = fileSize;
            String lo = fileName.toLowerCase(Locale.US);
            this.isLocked = lo.equals("skyrim.esm");
            this.isHighResPack = lo.startsWith("highrestexturepack");
            this.isOfficial = CANONICAL_ORDER.contains(lo) || this.isHighResPack;
            this.isMaster = lo.endsWith(".esm");
        }
    }

    private static int u16(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8);
    }

    private static int u32(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8)
                | ((b[o + 2] & 0xFF) << 16) | ((b[o + 3] & 0xFF) << 24);
    }

    private static String zstr(byte[] b, int o, int len) {
        int end = o + len;
        while (end > o && b[end - 1] == 0) end--;
        return new String(b, o, Math.max(0, end - o), StandardCharsets.ISO_8859_1).trim();
    }

    /* Reads only the leading TES4 header record to extract ESM flag, Form version,
     * author (CNAM), description (SNAM) and master dependencies (MAST). */
    private static void parseTes4Header(File f, Plugin p) {
        try (InputStream in = new FileInputStream(f)) {
            byte[] hdr = new byte[24];
            if (readFully(in, hdr, 24) < 24) return;
            if (hdr[0] != 'T' || hdr[1] != 'E' || hdr[2] != 'S' || hdr[3] != '4') return;
            int dataSize = u32(hdr, 4);
            int flags = u32(hdr, 8);
            p.isMaster = p.isMaster || ((flags & 0x01) != 0);
            p.formVersion = u16(hdr, 20);
            if (dataSize <= 0 || dataSize > 512 * 1024) dataSize = Math.min(Math.max(dataSize, 0), 64 * 1024);
            byte[] body = new byte[dataSize];
            int got = readFully(in, body, dataSize);
            int pos = 0;
            while (pos + 6 <= got) {
                String tag = new String(body, pos, 4, StandardCharsets.US_ASCII);
                int subLen = u16(body, pos + 4);
                pos += 6;
                if (pos + subLen > got) break;
                if (tag.equals("MAST")) {
                    String m = zstr(body, pos, subLen);
                    if (!m.isEmpty()) p.masters.add(m);
                } else if (tag.equals("CNAM") && p.author.isEmpty()) {
                    p.author = zstr(body, pos, subLen);
                } else if (tag.equals("SNAM") && p.description.isEmpty()) {
                    p.description = zstr(body, pos, subLen);
                }
                pos += subLen;
            }
        } catch (Exception ignored) {
        }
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

    private static File findCi(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File f = new File(dir, name);
        if (f.exists()) return f;
        String[] list = dir.list();
        if (list != null) {
            for (String s : list) if (s.equalsIgnoreCase(name)) return new File(dir, s);
        }
        return null;
    }

    private static List<String> readLines(File f) {
        List<String> out = new ArrayList<>();
        if (f == null || !f.isFile()) return out;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#") || line.startsWith(";")) continue;
                if (line.startsWith("*")) line = line.substring(1).trim();
                if (!line.isEmpty()) out.add(line);
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    private static File pluginsFile(File gameDir, boolean localAppData, String fileName) {
        String rel = localAppData ? "port/save/AppData/Local/Skyrim" : "port/save/Documents/Skyrim";
        return new File(new File(gameDir, rel), fileName);
    }

    public static List<Plugin> scanPlugins(File gameDir) {
        List<Plugin> result = new ArrayList<>();
        if (gameDir == null || !gameDir.isDirectory()) return result;
        File dataDir = findCi(gameDir, "Data");
        if (dataDir == null || !dataDir.isDirectory()) return result;
        File[] files = dataDir.listFiles();
        if (files == null) return result;

        Set<String> bsaBases = new HashSet<>();
        Map<String, Plugin> byLower = new LinkedHashMap<>();
        for (File f : files) {
            if (!f.isFile()) continue;
            String name = f.getName();
            String lo = name.toLowerCase(Locale.US);
            if (lo.endsWith(".bsa")) {
                bsaBases.add(lo.substring(0, lo.length() - 4));
            } else if (lo.endsWith(".esm") || lo.endsWith(".esp")) {
                Plugin p = new Plugin(name, f.length());
                parseTes4Header(f, p);
                byLower.put(lo, p);
            }
        }
        for (Plugin p : byLower.values()) {
            String base = p.fileName.substring(0, p.fileName.length() - 4).toLowerCase(Locale.US);
            p.hasBsa = bsaBases.contains(base);
        }

        File activeFile = findCi(new File(gameDir, "port/save/AppData/Local/Skyrim"), "Plugins.txt");
        if (activeFile == null) activeFile = findCi(new File(gameDir, "port/save/Documents/Skyrim"), "Plugins.txt");
        File orderFile = findCi(new File(gameDir, "port/save/AppData/Local/Skyrim"), "loadorder.txt");
        if (orderFile == null) orderFile = findCi(new File(gameDir, "port/save/Documents/Skyrim"), "loadorder.txt");

        List<String> savedActive = readLines(activeFile);
        List<String> savedOrder = readLines(orderFile);
        Set<String> activeSet = new HashSet<>();
        for (String s : savedActive) activeSet.add(s.toLowerCase(Locale.US));

        boolean hadPluginsFile = activeFile != null && activeFile.isFile() && !savedActive.isEmpty();

        Set<String> placed = new HashSet<>();
        for (String s : savedOrder) {
            String lo = s.toLowerCase(Locale.US);
            Plugin p = byLower.get(lo);
            if (p != null && placed.add(lo)) result.add(p);
        }
        for (String s : savedActive) {
            String lo = s.toLowerCase(Locale.US);
            Plugin p = byLower.get(lo);
            if (p != null && placed.add(lo)) result.add(p);
        }
        List<Plugin> remaining = new ArrayList<>();
        for (Map.Entry<String, Plugin> e : byLower.entrySet()) {
            if (!placed.contains(e.getKey())) remaining.add(e.getValue());
        }
        Collections.sort(remaining, (a, b) -> compareCanonical(a, b));
        result.addAll(remaining);

        for (Plugin p : result) {
            String lo = p.fileName.toLowerCase(Locale.US);
            if (p.isLocked) {
                p.enabled = true;
            } else if (hadPluginsFile) {
                p.enabled = activeSet.contains(lo);
            } else {
                p.enabled = CANONICAL_ORDER.contains(lo);
            }
        }
        for (int i = 1; i < result.size(); i++) {
            if (result.get(i).isLocked) {
                Plugin sky = result.remove(i);
                result.add(0, sky);
                break;
            }
        }
        validateMasters(result);
        return result;
    }

    private static int compareCanonical(Plugin a, Plugin b) {
        if (a.isMaster != b.isMaster) return a.isMaster ? -1 : 1;
        int ca = CANONICAL_ORDER.indexOf(a.fileName.toLowerCase(Locale.US));
        int cb = CANONICAL_ORDER.indexOf(b.fileName.toLowerCase(Locale.US));
        if (ca >= 0 && cb >= 0) return Integer.compare(ca, cb);
        if (ca >= 0) return -1;
        if (cb >= 0) return 1;
        return a.fileName.compareToIgnoreCase(b.fileName);
    }

    public static void sortMastersFirst(List<Plugin> list) {
        List<Plugin> masters = new ArrayList<>();
        List<Plugin> esps = new ArrayList<>();
        for (Plugin p : list) {
            if (p.isMaster) masters.add(p);
            else esps.add(p);
        }
        Collections.sort(masters, (a, b) -> compareCanonical(a, b));
        list.clear();
        list.addAll(masters);
        list.addAll(esps);
        validateMasters(list);
    }

    public static void validateMasters(List<Plugin> list) {
        Map<String, Integer> idxMap = new HashMap<>();
        for (int i = 0; i < list.size(); i++) {
            idxMap.put(list.get(i).fileName.toLowerCase(Locale.US), i);
        }
        for (int i = 0; i < list.size(); i++) {
            Plugin p = list.get(i);
            p.missingMasters.clear();
            for (String m : p.masters) {
                Integer mi = idxMap.get(m.toLowerCase(Locale.US));
                if (mi == null) {
                    p.missingMasters.add(m + " (ausente)");
                } else if (!list.get(mi).enabled && p.enabled) {
                    p.missingMasters.add(m + " (desativado)");
                } else if (mi > i && p.enabled) {
                    p.missingMasters.add(m + " (abaixo na ordem)");
                }
            }
        }
    }

    public static void saveLoadOrder(File gameDir, List<Plugin> list) throws Exception {
        if (gameDir == null) return;
        validateMasters(list);
        StringBuilder active = new StringBuilder();
        StringBuilder order = new StringBuilder();
        for (Plugin p : list) {
            order.append(p.fileName).append("\r\n");
            if (p.enabled || p.isLocked) active.append(p.fileName).append("\r\n");
        }
        for (boolean local : new boolean[]{true, false}) {
            File pf = pluginsFile(gameDir, local, "Plugins.txt");
            File lf = pluginsFile(gameDir, local, "loadorder.txt");
            File parent = pf.getParentFile();
            if (parent != null) parent.mkdirs();
            writeUtf8(pf, active.toString());
            writeUtf8(lf, order.toString());
        }
    }

    private static void writeUtf8(File f, String content) throws Exception {
        try (Writer w = new OutputStreamWriter(new FileOutputStream(f), StandardCharsets.UTF_8)) {
            w.write(content);
        }
    }

    private static void report(ProgressCallback cb, String msg) {
        if (cb != null) cb.onProgress(msg);
    }

    /* Imports one or more URIs (.zip, .esp, .esm, .bsa) into <game>/Data/ using a
     * background-safe single-pass ZipFile extraction (zero double decompression). */
    public static ImportResult importModUris(ContentResolver cr, List<Uri> uris, File gameDir,
                                             File cacheDir, ProgressCallback cb) throws Exception {
        File dataDir = findCi(gameDir, "Data");
        if (dataDir == null) {
            dataDir = new File(gameDir, "Data");
            dataDir.mkdirs();
        }
        List<String> addedPlugins = new ArrayList<>();
        List<String> notes = new ArrayList<>();
        for (int i = 0; i < uris.size(); i++) {
            Uri uri = uris.get(i);
            String name = queryDisplayName(cr, uri);
            if (name == null || name.isEmpty()) name = "mod_" + (i + 1);
            String lo = name.toLowerCase(Locale.US);
            if (lo.endsWith(".7z") || lo.endsWith(".rar")) {
                throw new IllegalArgumentException(name + ": formato .7z/.rar não suportado nativamente no Android. "
                        + "Extraia com ZArchiver e use 'Importar Pasta' ou converta para .zip.");
            }
            if (lo.endsWith(".esp") || lo.endsWith(".esm") || lo.endsWith(".bsa")) {
                report(cb, "Copiando " + name + "...");
                File dst = new File(dataDir, new File(name).getName());
                try (InputStream in = cr.openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(dst)) {
                    if (in == null) throw new IllegalStateException("Não foi possível abrir " + name);
                    copyStream(in, out);
                }
                if (lo.endsWith(".esp") || lo.endsWith(".esm")) addedPlugins.add(dst.getName());
                notes.add(dst.getName());
            } else {
                // Treat as ZIP (verify magic bytes before unpacking)
                ImportResult r = extractModZip(cr, uri, dataDir, cacheDir, name, cb);
                addedPlugins.addAll(r.addedPlugins);
                notes.add(r.summary);
            }
        }
        return new ImportResult(String.join(" · ", notes), addedPlugins);
    }

    /* Imports an already-extracted mod folder (e.g. extracted via ZArchiver) into Data/. */
    public static ImportResult importModFolder(File srcDir, File gameDir, ProgressCallback cb) throws Exception {
        if (srcDir == null || !srcDir.isDirectory()) {
            throw new IllegalArgumentException("Pasta do mod não encontrada.");
        }
        File dataDir = findCi(gameDir, "Data");
        if (dataDir == null) {
            dataDir = new File(gameDir, "Data");
            dataDir.mkdirs();
        }
        // If the chosen folder contains a nested Data/ subfolder, copy from inside it
        File innerData = findCi(srcDir, "Data");
        File root = (innerData != null && innerData.isDirectory()) ? innerData : srcDir;

        List<File> files = new ArrayList<>();
        collectFiles(root, files);
        if (files.isEmpty()) throw new IllegalArgumentException("Pasta vazia: " + srcDir.getName());

        String basePath = root.getCanonicalPath();
        if (!basePath.endsWith(File.separator)) basePath += File.separator;
        String canonData = dataDir.getCanonicalPath() + File.separator;

        int copied = 0;
        List<String> addedPlugins = new ArrayList<>();
        long lastReport = 0;
        for (File f : files) {
            String full = f.getCanonicalPath();
            if (!full.startsWith(basePath)) continue;
            String rel = full.substring(basePath.length());
            String rlo = rel.replace('\\', '/').toLowerCase(Locale.US);
            if (rlo.startsWith("fomod/") || rlo.startsWith("__macosx/")) continue;

            File dst = new File(dataDir, rel);
            if (!dst.getCanonicalPath().startsWith(canonData)) continue;
            File parent = dst.getParentFile();
            if (parent != null) parent.mkdirs();
            try (FileInputStream in = new FileInputStream(f); FileOutputStream out = new FileOutputStream(dst)) {
                copyStream(in, out);
            }
            copied++;
            if (!rlo.contains("/") && (rlo.endsWith(".esp") || rlo.endsWith(".esm"))) {
                addedPlugins.add(dst.getName());
            }
            long now = System.currentTimeMillis();
            if (now - lastReport > 250 || copied == files.size()) {
                lastReport = now;
                report(cb, String.format(Locale.US, "Copiando pasta (%d/%d): %s", copied, files.size(), dst.getName()));
            }
        }
        String sum = String.format(Locale.US, "%s: %d arquivo(s) copiado(s) (%d plugin)",
                srcDir.getName(), copied, addedPlugins.size());
        return new ImportResult(sum, addedPlugins);
    }

    private static void collectFiles(File dir, List<File> out) {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            if (f.isDirectory()) collectFiles(f, out);
            else if (f.isFile()) out.add(f);
        }
    }

    private static ImportResult extractModZip(ContentResolver cr, Uri uri, File dataDir,
                                              File cacheDir, String zipName, ProgressCallback cb) throws Exception {
        File tmpZip = new File(cacheDir, "mod_import_" + System.currentTimeMillis() + ".zip");
        try {
            report(cb, "Lendo " + zipName + "...");
            byte[] magic = new byte[6];
            int magicGot = 0;
            try (InputStream raw = cr.openInputStream(uri);
                 FileOutputStream out = new FileOutputStream(tmpZip)) {
                if (raw == null) throw new IllegalStateException("Não foi possível abrir " + zipName);
                byte[] buf = new byte[262144];
                long totalBytes = 0;
                long lastReport = 0;
                int n;
                while ((n = raw.read(buf)) > 0) {
                    if (magicGot < magic.length) {
                        int cp = Math.min(magic.length - magicGot, n);
                        System.arraycopy(buf, 0, magic, magicGot, cp);
                        magicGot += cp;
                        if (magicGot >= 4) {
                            if (magic[0] == '7' && magic[1] == 'z' && (magic[2] & 0xFF) == 0xBC && (magic[3] & 0xFF) == 0xAF) {
                                throw new IllegalArgumentException(zipName + " é um arquivo 7-Zip (.7z). Extraia com ZArchiver e use 'Importar Pasta'.");
                            }
                            if (magic[0] == 'R' && magic[1] == 'a' && magic[2] == 'r' && magic[3] == '!') {
                                throw new IllegalArgumentException(zipName + " é um arquivo RAR (.rar). Extraia com ZArchiver e use 'Importar Pasta'.");
                            }
                            if (magic[0] != 'P' || magic[1] != 'K') {
                                throw new IllegalArgumentException(zipName + " não é um arquivo ZIP válido (use .zip, .esp, .esm, .bsa ou 'Importar Pasta').");
                            }
                        }
                    }
                    out.write(buf, 0, n);
                    totalBytes += n;
                    long now = System.currentTimeMillis();
                    if (now - lastReport > 300) {
                        lastReport = now;
                        report(cb, String.format(Locale.US, "Preparando %s (%.1f MB)...", zipName, totalBytes / (1024.0 * 1024.0)));
                    }
                }
            }

            List<String> addedPlugins = new ArrayList<>();
            int extracted = 0;
            try (ZipFile zf = new ZipFile(tmpZip)) {
                // Instant Central Directory scan (no decompression!)
                List<ZipEntry> fileEntries = new ArrayList<>();
                List<String> names = new ArrayList<>();
                Enumeration<? extends ZipEntry> en = zf.entries();
                while (en.hasMoreElements()) {
                    ZipEntry e = en.nextElement();
                    if (!e.isDirectory()) {
                        fileEntries.add(e);
                        names.add(e.getName().replace('\\', '/'));
                    }
                }
                if (fileEntries.isEmpty()) throw new IllegalArgumentException("Arquivo ZIP vazio: " + zipName);

                String stripPrefix = detectDataPrefix(names);
                String canonData = dataDir.getCanonicalPath() + File.separator;
                byte[] buf = new byte[262144];
                long lastReport = 0;

                for (int i = 0; i < fileEntries.size(); i++) {
                    ZipEntry e = fileEntries.get(i);
                    String rel = e.getName().replace('\\', '/');
                    while (rel.startsWith("/")) rel = rel.substring(1);
                    if (!stripPrefix.isEmpty()) {
                        if (!rel.regionMatches(true, 0, stripPrefix, 0, stripPrefix.length())) continue;
                        rel = rel.substring(stripPrefix.length());
                    }
                    if (rel.isEmpty() || rel.contains("..")) continue;
                    String rlo = rel.toLowerCase(Locale.US);
                    if (rlo.startsWith("__macosx/") || rlo.startsWith("fomod/")) continue;

                    File dst = new File(dataDir, rel);
                    if (!dst.getCanonicalPath().startsWith(canonData)) continue;
                    File parent = dst.getParentFile();
                    if (parent != null) parent.mkdirs();
                    try (InputStream zin = new BufferedInputStream(zf.getInputStream(e), 65536);
                         FileOutputStream out = new FileOutputStream(dst)) {
                        int n;
                        while ((n = zin.read(buf)) > 0) out.write(buf, 0, n);
                    }
                    extracted++;
                    if (!rlo.contains("/") && (rlo.endsWith(".esp") || rlo.endsWith(".esm"))) {
                        addedPlugins.add(dst.getName());
                    }
                    long now = System.currentTimeMillis();
                    if (now - lastReport > 250 || i == fileEntries.size() - 1) {
                        lastReport = now;
                        report(cb, String.format(Locale.US, "Extraindo (%d/%d): %s",
                                i + 1, fileEntries.size(), dst.getName()));
                    }
                }
            }
            String sum = String.format(Locale.US, "%s: %d arquivo(s) extraído(s) (%d plugin)",
                    zipName, extracted, addedPlugins.size());
            return new ImportResult(sum, addedPlugins);
        } finally {
            //noinspection ResultOfMethodCallIgnored
            tmpZip.delete();
        }
    }

    private static String detectDataPrefix(List<String> entries) {
        for (String e : entries) {
            String lo = e.toLowerCase(Locale.US);
            if (lo.startsWith("data/")) return e.substring(0, 5);
            int idx = lo.indexOf("/data/");
            if (idx > 0) return e.substring(0, idx + 6);
        }
        String common = null;
        for (String e : entries) {
            int slash = e.indexOf('/');
            if (slash <= 0) return "";
            String top = e.substring(0, slash + 1);
            if (top.equalsIgnoreCase("meshes/") || top.equalsIgnoreCase("textures/")
                    || top.equalsIgnoreCase("sound/") || top.equalsIgnoreCase("scripts/")
                    || top.equalsIgnoreCase("interface/") || top.equalsIgnoreCase("strings/")
                    || top.equalsIgnoreCase("seq/") || top.equalsIgnoreCase("skse/")) {
                return "";
            }
            if (common == null) common = top;
            else if (!common.equalsIgnoreCase(top)) return "";
        }
        return common != null ? common : "";
    }

    private static void copyStream(InputStream in, FileOutputStream out) throws Exception {
        byte[] buf = new byte[262144];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
    }

    private static String queryDisplayName(ContentResolver cr, Uri uri) {
        try (Cursor c = cr.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {
        }
        String p = uri.getLastPathSegment();
        return p != null ? new File(p).getName() : null;
    }
}
