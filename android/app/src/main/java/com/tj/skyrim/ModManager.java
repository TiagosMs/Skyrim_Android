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

/* Virtual Mod Organizer (port/mods/<mod>/) + Skyrim (2011) plugin (.esm/.esp)
 * load-order manager. All imported mods (voices, textures, UI, translations,
 * hair, plugins) live isolated under port/mods/ and are toggled in 1 ms via
 * port/mods/mods.txt read by runtime/kernel32.c's VFS overlay. */
public final class ModManager {
    private static final List<String> CANONICAL_ORDER = Arrays.asList(
            "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm"
    );

    public interface ProgressCallback {
        void onProgress(String message);
    }

    public static final class ConflictDetail {
        public final String relPath;
        public final String winnerModName;
        public final String loserModName;
        public ConflictDetail(String relPath, String winnerModName, String loserModName) {
            this.relPath = relPath;
            this.winnerModName = winnerModName;
            this.loserModName = loserModName;
        }
    }

    public static final class ModPackage {
        public final String id;           // folder name inside port/mods/
        public String displayName;
        public boolean enabled;
        public int fileCount;
        public long sizeBytes = -1;       // computed asynchronously
        public int overwrittenCount;      // files overwritten by a higher-priority enabled mod
        public int overridesCount;        // files overwriting a lower-priority enabled mod
        public final List<ConflictDetail> conflictDetails = new ArrayList<>();
        public final List<String> tags = new ArrayList<>(); // Áudio, Texturas, Meshes, UI, Tradução, Plugins
        public final List<String> pluginFiles = new ArrayList<>();

        public ModPackage(String id) {
            this.id = id;
            this.displayName = id.replace('_', ' ');
        }
    }

    public static final class ImportResult {
        public final String summary;
        public final List<String> enabledModIds;
        public final List<String> disabledModIds;
        public final List<String> addedPlugins;
        public ImportResult(String summary, String modId, List<String> addedPlugins) {
            this(summary, Collections.singletonList(modId), Collections.emptyList(), addedPlugins);
        }
        public ImportResult(String summary, List<String> enabledModIds, List<String> disabledModIds,
                            List<String> addedPlugins) {
            this.summary = summary;
            this.enabledModIds = enabledModIds;
            this.disabledModIds = disabledModIds;
            this.addedPlugins = addedPlugins;
        }
    }

    public static final class Plugin {
        public final String fileName;
        public final long fileSize;
        public String sourceMod = "";   // empty = base Data/, otherwise mod display name
        public boolean enabled;
        public boolean isMaster;        // TES4 ESM flag (0x01) or .esm extension
        public boolean isOfficial;      // Base game / official DLC
        public boolean isLocked;        // Skyrim.esm cannot be disabled
        public boolean isHighResPack;   // HighResTexturePack01-03.esp
        public boolean hasBsa;          // Paired <basename>.bsa present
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

    public static File modsRoot(File gameDir) {
        return new File(gameDir, "port/mods");
    }

    public static void ensureNoMedia(File dir) {
        if (dir == null) return;
        try {
            dir.mkdirs();
            File nm = new File(dir, ".nomedia");
            if (!nm.exists()) nm.createNewFile();
        } catch (Exception ignored) {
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

    private static int readFully(InputStream in, byte[] dst, int len) throws Exception {
        int off = 0;
        while (off < len) {
            int n = in.read(dst, off, len - off);
            if (n <= 0) break;
            off += n;
        }
        return off;
    }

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

    private static void writeUtf8(File f, String content) throws Exception {
        File parent = f.getParentFile();
        if (parent != null) parent.mkdirs();
        try (Writer w = new OutputStreamWriter(new FileOutputStream(f), StandardCharsets.UTF_8)) {
            w.write(content);
        }
    }

    private static String sanitizeModId(String raw) {
        String base = raw;
        int dot = base.lastIndexOf('.');
        if (dot > 0) {
            String ext = base.substring(dot).toLowerCase(Locale.US);
            if (ext.equals(".zip") || ext.equals(".esp") || ext.equals(".esm") || ext.equals(".bsa")) {
                base = base.substring(0, dot);
            }
        }
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < base.length() && sb.length() < 48; i++) {
            char c = base.charAt(i);
            if (Character.isLetterOrDigit(c) || c == '-' || c == '_') sb.append(c);
            else if (c == ' ' || c == '.') sb.append('_');
        }
        String out = sb.toString().replaceAll("_+", "_").replaceAll("^_|_$", "");
        return out.isEmpty() ? "mod_" + System.currentTimeMillis() : out;
    }

    /* Instant O(1) migration of previously loose-extracted non-vanilla Data/sound/
     * (e.g. a PT-BR dubbing mod imported before VFS) into port/mods/Dublagem_Vozes/. */
    public static void migrateLegacyLooseMods(File gameDir) {
        if (gameDir == null || !gameDir.isDirectory()) return;
        File dataDir = findCi(gameDir, "Data");
        if (dataDir == null || !dataDir.isDirectory()) return;
        File looseSound = findCi(dataDir, "sound");
        if (looseSound == null || !looseSound.isDirectory()) return;
        File root = modsRoot(gameDir);
        File targetMod = new File(root, "Dublagem_Vozes");
        if (targetMod.exists()) return;
        targetMod.mkdirs();
        File dstSound = new File(targetMod, "sound");
        if (looseSound.renameTo(dstSound)) {
            try {
                writeModMeta(targetMod, "Dublagem / Vozes (Data/sound)", -1);
                List<ModPackage> pkgs = scanModPackages(gameDir);
                for (ModPackage mp : pkgs) if (mp.id.equals("Dublagem_Vozes")) mp.enabled = true;
                saveModPackages(gameDir, pkgs);
            } catch (Exception ignored) {
            }
        }
    }

    private static void writeModMeta(File modDir, String displayName, int fileCount) {
        try {
            StringBuilder sb = new StringBuilder();
            sb.append("name=").append(displayName).append("\n");
            if (fileCount >= 0) sb.append("files=").append(fileCount).append("\n");
            writeUtf8(new File(modDir, ".modmeta"), sb.toString());
        } catch (Exception ignored) {
        }
    }

    private static void inspectModPackage(File dir, ModPackage mp) {
        File meta = new File(dir, ".modmeta");
        if (meta.isFile()) {
            for (String line : readLines(meta)) {
                int eq = line.indexOf('=');
                if (eq <= 0) continue;
                String k = line.substring(0, eq).trim();
                String v = line.substring(eq + 1).trim();
                if (k.equals("name") && !v.isEmpty()) mp.displayName = v;
                else if (k.equals("files")) {
                    try { mp.fileCount = Integer.parseInt(v); } catch (Exception ignored) {}
                }
            }
        }
        File[] top = dir.listFiles();
        if (top == null) return;
        Set<String> tagSet = new HashSet<>();
        for (File f : top) {
            String lo = f.getName().toLowerCase(Locale.US);
            if (lo.equals(".modmeta")) continue;
            if (f.isDirectory()) {
                if (lo.equals("sound") || lo.equals("music")) tagSet.add("Áudio/Vozes");
                else if (lo.equals("textures")) tagSet.add("Texturas");
                else if (lo.equals("meshes")) tagSet.add("Meshes");
                else if (lo.equals("interface")) tagSet.add("UI");
                else if (lo.equals("strings")) tagSet.add("Tradução");
                else if (lo.equals("scripts")) tagSet.add("Scripts");
            } else if (f.isFile()) {
                if (lo.endsWith(".esp") || lo.endsWith(".esm")) {
                    mp.pluginFiles.add(f.getName());
                    tagSet.add("Plugin");
                } else if (lo.endsWith(".bsa")) {
                    tagSet.add("BSA");
                }
            }
        }
        if (tagSet.isEmpty()) tagSet.add("Subpasta!");
        mp.tags.clear();
        mp.tags.addAll(tagSet);
        Collections.sort(mp.tags);
    }

    /* Lists all mod packages under port/mods/ with enabled state from port/mods/mods.txt. */
    public static List<ModPackage> scanModPackages(File gameDir) {
        List<ModPackage> out = new ArrayList<>();
        if (gameDir == null || !gameDir.isDirectory()) return out;
        File root = modsRoot(gameDir);
        if (!root.isDirectory()) return out;

        File[] children = root.listFiles();
        if (children == null) return out;
        Map<String, File> dirs = new LinkedHashMap<>();
        for (File f : children) {
            if (f.isDirectory() && !f.getName().startsWith(".")) dirs.put(f.getName(), f);
        }

        // Read saved priority & enabled state from port/mods/mods.txt (+name or -name)
        Set<String> placed = new HashSet<>();
        File listFile = new File(root, "mods.txt");
        if (listFile.isFile()) {
            try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(listFile), StandardCharsets.UTF_8))) {
                String line;
                while ((line = r.readLine()) != null) {
                    line = line.trim();
                    if (line.length() < 2) continue;
                    char prefix = line.charAt(0);
                    if (prefix != '+' && prefix != '-') continue;
                    String id = line.substring(1).trim();
                    File d = dirs.get(id);
                    if (d != null && placed.add(id)) {
                        ModPackage mp = new ModPackage(id);
                        mp.enabled = (prefix == '+');
                        inspectModPackage(d, mp);
                        out.add(mp);
                    }
                }
            } catch (Exception ignored) {
            }
        }

        // Add any newly discovered folders as enabled at the bottom
        List<String> extra = new ArrayList<>();
        for (String id : dirs.keySet()) if (!placed.contains(id)) extra.add(id);
        Collections.sort(extra, String.CASE_INSENSITIVE_ORDER);
        for (String id : extra) {
            ModPackage mp = new ModPackage(id);
            mp.enabled = true;
            inspectModPackage(dirs.get(id), mp);
            out.add(mp);
        }
        return out;
    }

    public static void saveModPackages(File gameDir, List<ModPackage> pkgs) throws Exception {
        if (gameDir == null) return;
        ensureNoMedia(modsRoot(gameDir));
        StringBuilder sb = new StringBuilder();
        for (ModPackage mp : pkgs) {
            sb.append(mp.enabled ? '+' : '-').append(mp.id).append("\n");
        }
        writeUtf8(new File(modsRoot(gameDir), "mods.txt"), sb.toString());
    }

    public static void deleteModPackage(File gameDir, String modId) {
        if (gameDir == null || modId == null || modId.contains("..") || modId.contains("/")) return;
        deleteRecursive(new File(modsRoot(gameDir), modId));
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) deleteRecursive(k);
        }
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }

    private static File pluginsFile(File gameDir, boolean localAppData, String fileName) {
        String rel = localAppData ? "port/save/AppData/Local/Skyrim" : "port/save/Documents/Skyrim";
        return new File(new File(gameDir, rel), fileName);
    }

    /* Scans .esm/.esp from vanilla Data/ PLUS all currently ENABLED mod packages. */
    public static List<Plugin> scanPlugins(File gameDir, List<ModPackage> modPackages) {
        List<Plugin> result = new ArrayList<>();
        if (gameDir == null || !gameDir.isDirectory()) return result;

        Set<String> bsaBases = new HashSet<>();
        Map<String, Plugin> byLower = new LinkedHashMap<>();

        // 1. Base Data/
        File dataDir = findCi(gameDir, "Data");
        if (dataDir != null && dataDir.isDirectory()) {
            scanPluginDir(dataDir, "", bsaBases, byLower);
        }
        // 2. Active mod packages (in priority order; later overrides earlier)
        if (modPackages != null) {
            File root = modsRoot(gameDir);
            for (ModPackage mp : modPackages) {
                if (!mp.enabled) continue;
                File mdir = new File(root, mp.id);
                if (mdir.isDirectory()) scanPluginDir(mdir, mp.displayName, bsaBases, byLower);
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
                // New plugins coming from an enabled mod default to ON if never seen in loadorder
                boolean wasInOrder = false;
                for (String s : savedOrder) if (s.equalsIgnoreCase(p.fileName)) { wasInOrder = true; break; }
                p.enabled = activeSet.contains(lo) || (!wasInOrder && !p.sourceMod.isEmpty());
            } else {
                p.enabled = CANONICAL_ORDER.contains(lo) || !p.sourceMod.isEmpty();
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

    private static void scanPluginDir(File dir, String sourceMod, Set<String> bsaBases, Map<String, Plugin> byLower) {
        File[] files = dir.listFiles();
        if (files == null) return;
        for (File f : files) {
            if (!f.isFile()) continue;
            String name = f.getName();
            String lo = name.toLowerCase(Locale.US);
            if (lo.endsWith(".bsa")) {
                bsaBases.add(lo.substring(0, lo.length() - 4));
            } else if (lo.endsWith(".esm") || lo.endsWith(".esp")) {
                Plugin p = new Plugin(name, f.length());
                p.sourceMod = sourceMod;
                parseTes4Header(f, p);
                byLower.put(lo, p);
            }
        }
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
            writeUtf8(pf, active.toString());
            writeUtf8(lf, order.toString());
        }
    }

    private static void report(ProgressCallback cb, String msg) {
        if (cb != null) cb.onProgress(msg);
    }

    /* Imports .zip or loose .esp/.esm/.bsa into an isolated folder under port/mods/<modId>/ */
    public static ImportResult importModUris(ContentResolver cr, List<Uri> uris, File gameDir,
                                             File cacheDir, ProgressCallback cb) throws Exception {
        File root = modsRoot(gameDir);
        ensureNoMedia(root);

        String firstName = queryDisplayName(cr, uris.get(0));
        if (firstName == null || firstName.isEmpty()) firstName = "mod_" + System.currentTimeMillis();
        String firstLo = firstName.toLowerCase(Locale.US);

        // Single .zip -> its own named mod package (or split FOMOD variants)
        if (uris.size() == 1 && !firstLo.endsWith(".esp") && !firstLo.endsWith(".esm") && !firstLo.endsWith(".bsa")) {
            if (firstLo.endsWith(".7z") || firstLo.endsWith(".rar")) {
                throw new IllegalArgumentException(firstName + ": formato .7z/.rar não suportado nativamente. "
                        + "Extraia com ZArchiver e use 'Importar Pasta'.");
            }
            String modId = sanitizeModId(firstName);
            return extractModZip(cr, uris.get(0), root, cacheDir, firstName, modId, cb);
        }

        // One or more loose files (.esp + .bsa, etc.) -> grouped into a mod package named after first plugin
        String pkgTitle = firstName;
        for (Uri u : uris) {
            String n = queryDisplayName(cr, u);
            if (n != null && (n.toLowerCase(Locale.US).endsWith(".esp") || n.toLowerCase(Locale.US).endsWith(".esm"))) {
                pkgTitle = n;
                break;
            }
        }
        String modId = sanitizeModId(pkgTitle);
        File modDir = new File(root, modId);
        modDir.mkdirs();

        List<String> addedPlugins = new ArrayList<>();
        List<String> enabledIds = new ArrayList<>();
        List<String> disabledIds = new ArrayList<>();
        enabledIds.add(modId);
        int count = 0;
        for (int i = 0; i < uris.size(); i++) {
            Uri uri = uris.get(i);
            String name = queryDisplayName(cr, uri);
            if (name == null || name.isEmpty()) name = "arquivo_" + (i + 1);
            String lo = name.toLowerCase(Locale.US);
            if (lo.endsWith(".7z") || lo.endsWith(".rar")) {
                throw new IllegalArgumentException(name + ": extraia com ZArchiver e use 'Importar Pasta'.");
            }
            if (lo.endsWith(".zip")) {
                ImportResult r = extractModZip(cr, uri, root, cacheDir, name, sanitizeModId(name), cb);
                addedPlugins.addAll(r.addedPlugins);
                enabledIds.addAll(r.enabledModIds);
                disabledIds.addAll(r.disabledModIds);
                count++;
                continue;
            }
            report(cb, "Copiando " + name + "...");
            File dst = new File(modDir, new File(name).getName());
            try (InputStream in = cr.openInputStream(uri);
                 FileOutputStream out = new FileOutputStream(dst)) {
                if (in == null) throw new IllegalStateException("Não foi possível abrir " + name);
                copyStream(in, out);
            }
            count++;
            if (lo.endsWith(".esp") || lo.endsWith(".esm")) addedPlugins.add(dst.getName());
        }
        writeModMeta(modDir, modId.replace('_', ' '), count);
        return new ImportResult(modId.replace('_', ' ') + ": " + count + " arquivo(s)",
                enabledIds, disabledIds, addedPlugins);
    }

    /* Imports an already-extracted mod folder into port/mods/<modId>/ */
    public static ImportResult importModFolder(File srcDir, File gameDir, ProgressCallback cb) throws Exception {
        if (srcDir == null || !srcDir.isDirectory()) {
            throw new IllegalArgumentException("Pasta do mod não encontrada.");
        }
        File innerData = findCi(srcDir, "Data");
        File root = (innerData != null && innerData.isDirectory()) ? innerData : srcDir;

        List<File> files = new ArrayList<>();
        collectFiles(root, files);
        if (files.isEmpty()) throw new IllegalArgumentException("Pasta vazia: " + srcDir.getName());

        String modId = sanitizeModId(srcDir.getName());
        ensureNoMedia(modsRoot(gameDir));
        File modDir = new File(modsRoot(gameDir), modId);
        modDir.mkdirs();

        String basePath = root.getCanonicalPath();
        if (!basePath.endsWith(File.separator)) basePath += File.separator;
        String canonMod = modDir.getCanonicalPath() + File.separator;

        int copied = 0;
        List<String> addedPlugins = new ArrayList<>();
        long lastReport = 0;
        for (File f : files) {
            String full = f.getCanonicalPath();
            if (!full.startsWith(basePath)) continue;
            String rel = full.substring(basePath.length());
            String rlo = rel.replace('\\', '/').toLowerCase(Locale.US);
            if (rlo.startsWith("fomod/") || rlo.startsWith("__macosx/")) continue;

            File dst = new File(modDir, rel);
            if (!dst.getCanonicalPath().startsWith(canonMod)) continue;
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
        writeModMeta(modDir, srcDir.getName(), copied);
        String sum = String.format(Locale.US, "%s: %d arquivo(s) instalado(s)", srcDir.getName(), copied);
        return new ImportResult(sum, modId, addedPlugins);
    }

    private static void collectFiles(File dir, List<File> out) {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            if (f.isDirectory()) collectFiles(f, out);
            else if (f.isFile()) out.add(f);
        }
    }

    private static ImportResult extractModZip(ContentResolver cr, Uri uri, File modsRootDir,
                                              File cacheDir, String zipName, String modId,
                                              ProgressCallback cb) throws Exception {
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
                                throw new IllegalArgumentException(zipName + " é 7-Zip (.7z). Extraia com ZArchiver e use 'Importar Pasta'.");
                            }
                            if (magic[0] == 'R' && magic[1] == 'a' && magic[2] == 'r' && magic[3] == '!') {
                                throw new IllegalArgumentException(zipName + " é RAR (.rar). Extraia com ZArchiver e use 'Importar Pasta'.");
                            }
                            if (magic[0] != 'P' || magic[1] != 'K') {
                                throw new IllegalArgumentException(zipName + " não é um ZIP válido (use .zip, .esp, .esm, .bsa ou 'Importar Pasta').");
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

            String display = zipName.toLowerCase(Locale.US).endsWith(".zip")
                    ? zipName.substring(0, zipName.length() - 4) : zipName;
            List<String> addedPlugins = new ArrayList<>();
            List<String> enabledIds = new ArrayList<>();
            List<String> disabledIds = new ArrayList<>();
            int totalExtracted = 0;

            try (ZipFile zf = new ZipFile(tmpZip)) {
                List<ZipEntry> fileEntries = new ArrayList<>();
                List<String> names = new ArrayList<>();
                Enumeration<? extends ZipEntry> en = zf.entries();
                while (en.hasMoreElements()) {
                    ZipEntry e = en.nextElement();
                    if (!e.isDirectory()) {
                        fileEntries.add(e);
                        String nm = e.getName().replace('\\', '/');
                        while (nm.startsWith("/")) nm = nm.substring(1);
                        names.add(nm);
                    }
                }
                if (fileEntries.isEmpty()) throw new IllegalArgumentException("Arquivo ZIP vazio: " + zipName);

                LinkedHashMap<String, String> variants = detectVariantPrefixes(names);
                byte[] buf = new byte[262144];

                if (variants.size() >= 2) {
                    // Multi-option / FOMOD archive: install each valid variant as a toggleable package
                    int vIdx = 0;
                    for (Map.Entry<String, String> ve : variants.entrySet()) {
                        String vLabel = ve.getKey();
                        String vPrefix = ve.getValue();
                        String vId = sanitizeModId(modId + "_" + vLabel);
                        File vDir = new File(modsRootDir, vId);
                        vDir.mkdirs();
                        int count = extractPrefixEntries(zf, fileEntries, names, vPrefix, vDir,
                                vLabel, buf, addedPlugins, cb);
                        writeModMeta(vDir, display + " (" + vLabel + ")", count);
                        totalExtracted += count;
                        String vlo = vLabel.toLowerCase(Locale.US);
                        boolean autoEnable = (vIdx == 0) || vlo.startsWith("00") || vlo.contains("core") || vlo.contains("main");
                        if (autoEnable) enabledIds.add(vId);
                        else disabledIds.add(vId);
                        vIdx++;
                    }
                    String sum = String.format(Locale.US, "%s: %d opções instaladas (%s) — ative a desejada na lista",
                            display, variants.size(), String.join(", ", variants.keySet()));
                    return new ImportResult(sum, enabledIds, disabledIds, addedPlugins);
                }

                String stripPrefix = variants.size() == 1
                        ? variants.values().iterator().next()
                        : detectDataPrefix(names);
                File modDir = new File(modsRootDir, modId);
                modDir.mkdirs();
                totalExtracted = extractPrefixEntries(zf, fileEntries, names, stripPrefix, modDir,
                        display, buf, addedPlugins, cb);
                writeModMeta(modDir, display, totalExtracted);
                enabledIds.add(modId);
            }
            String sum = String.format(Locale.US, "%s: %d arquivo(s) instalado(s)", display, totalExtracted);
            return new ImportResult(sum, enabledIds, disabledIds, addedPlugins);
        } finally {
            //noinspection ResultOfMethodCallIgnored
            tmpZip.delete();
        }
    }

    private static int extractPrefixEntries(ZipFile zf, List<ZipEntry> fileEntries, List<String> names,
                                            String stripPrefix, File modDir, String label,
                                            byte[] buf, List<String> addedPlugins,
                                            ProgressCallback cb) throws Exception {
        String canonMod = modDir.getCanonicalPath() + File.separator;
        int extracted = 0;
        long lastReport = 0;
        for (int i = 0; i < fileEntries.size(); i++) {
            String rel = names.get(i);
            if (!stripPrefix.isEmpty()) {
                if (!rel.regionMatches(true, 0, stripPrefix, 0, stripPrefix.length())) continue;
                rel = rel.substring(stripPrefix.length());
            }
            if (rel.isEmpty() || rel.contains("..")) continue;
            String rlo = rel.toLowerCase(Locale.US);
            if (rlo.startsWith("__macosx/") || rlo.startsWith("fomod/")) continue;

            File dst = new File(modDir, rel);
            if (!dst.getCanonicalPath().startsWith(canonMod)) continue;
            File parent = dst.getParentFile();
            if (parent != null) parent.mkdirs();
            try (InputStream zin = new BufferedInputStream(zf.getInputStream(fileEntries.get(i)), 65536);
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
                report(cb, String.format(Locale.US, "Extraindo %s (%d): %s", label, extracted, dst.getName()));
            }
        }
        return extracted;
    }

    private static boolean isSkyrimAssetRel(String rel) {
        String lo = rel.toLowerCase(Locale.US);
        if (!lo.contains("/")) {
            return lo.endsWith(".esp") || lo.endsWith(".esm") || lo.endsWith(".bsa");
        }
        return lo.startsWith("meshes/") || lo.startsWith("textures/") || lo.startsWith("sound/")
                || lo.startsWith("music/") || lo.startsWith("scripts/") || lo.startsWith("interface/")
                || lo.startsWith("strings/") || lo.startsWith("seq/") || lo.startsWith("skse/")
                || lo.startsWith("lodsettings/") || lo.startsWith("grass/") || lo.startsWith("shadersfx/")
                || lo.startsWith("video/");
    }

    /* Detects FOMOD / multi-option top-level subfolders (e.g. DRACONATO/, DRAGONBORN/, 00 Core/)
     * or a single wrapper folder containing Data/ or Skyrim assets alongside loose READMEs/fomod/. */
    private static LinkedHashMap<String, String> detectVariantPrefixes(List<String> entries) {
        LinkedHashMap<String, String> out = new LinkedHashMap<>();
        for (String e : entries) {
            String lo = e.toLowerCase(Locale.US);
            if (lo.startsWith("__macosx/") || lo.startsWith("fomod/")) continue;
            if (lo.startsWith("data/") || isSkyrimAssetRel(e)) return out; // already rooted at top
        }
        LinkedHashMap<String, List<String>> byTop = new LinkedHashMap<>();
        for (String e : entries) {
            String lo = e.toLowerCase(Locale.US);
            if (lo.startsWith("__macosx/") || lo.startsWith("fomod/")) continue;
            int slash = e.indexOf('/');
            if (slash <= 0) continue; // ignore loose README.txt / screenshots at zip root
            String top = e.substring(0, slash);
            List<String> sub = byTop.get(top);
            if (sub == null) byTop.put(top, sub = new ArrayList<>());
            sub.add(e.substring(slash + 1));
        }
        for (Map.Entry<String, List<String>> entry : byTop.entrySet()) {
            String top = entry.getKey();
            boolean hasData = false, hasDirect = false;
            for (String s : entry.getValue()) {
                String slo = s.toLowerCase(Locale.US);
                if (slo.startsWith("data/")) { hasData = true; break; }
                if (isSkyrimAssetRel(s)) hasDirect = true;
            }
            if (hasData) out.put(top, top + "/Data/");
            else if (hasDirect) out.put(top, top + "/");
        }
        return out;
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
            String lo = e.toLowerCase(Locale.US);
            if (lo.startsWith("__macosx/") || lo.startsWith("fomod/")) continue;
            int slash = e.indexOf('/');
            if (slash <= 0) return "";
            String top = e.substring(0, slash + 1);
            if (isSkyrimAssetRel(e)) return "";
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

    /* Computes disk usage for all mod packages and detects asset file conflicts
     * among enabled packages (later in list = higher priority = wins overwrite).
     * Run off the UI thread. */
    public static void analyzeModConflictsAndSizes(File gameDir, List<ModPackage> pkgs) {
        if (gameDir == null || pkgs == null || pkgs.isEmpty()) return;
        File root = modsRoot(gameDir);
        if (!root.isDirectory()) return;

        // Clear previous analysis
        for (ModPackage mp : pkgs) {
            mp.overwrittenCount = 0;
            mp.overridesCount = 0;
            mp.conflictDetails.clear();
        }

        // Map lowercase relPath -> index of last enabled mod that provides it
        Map<String, Integer> ownerIdx = new HashMap<>(4096);
        for (int idx = 0; idx < pkgs.size(); idx++) {
            ModPackage mp = pkgs.get(idx);
            File dir = new File(root, mp.id);
            if (!dir.isDirectory()) {
                mp.sizeBytes = 0;
                continue;
            }
            long[] stats = new long[2]; // [0]=bytes, [1]=files
            walkModForStatsAndConflicts(dir, "", idx, mp.enabled, pkgs, ownerIdx, stats, 0);
            mp.sizeBytes = stats[0];
            if (mp.fileCount <= 0 && stats[1] > 0) mp.fileCount = (int) stats[1];
        }
    }

    private static void walkModForStatsAndConflicts(File dir, String relPrefix, int modIdx, boolean enabled,
                                                    List<ModPackage> pkgs, Map<String, Integer> ownerIdx,
                                                    long[] stats, int depth) {
        if (depth > 10) return;
        File[] kids = dir.listFiles();
        if (kids == null) return;
        for (File f : kids) {
            String name = f.getName();
            if (name.equals(".modmeta") || name.equals(".nomedia")) continue;
            if (f.isDirectory()) {
                String nextPrefix = relPrefix.isEmpty() ? name.toLowerCase(Locale.US)
                        : relPrefix + "/" + name.toLowerCase(Locale.US);
                walkModForStatsAndConflicts(f, nextPrefix, modIdx, enabled, pkgs, ownerIdx, stats, depth + 1);
            } else if (f.isFile()) {
                stats[0] += f.length();
                stats[1] += 1;
                if (enabled) {
                    String key = relPrefix.isEmpty() ? name.toLowerCase(Locale.US)
                            : relPrefix + "/" + name.toLowerCase(Locale.US);
                    Integer prevIdx = ownerIdx.put(key, modIdx);
                    if (prevIdx != null && prevIdx != modIdx) {
                        ModPackage loser = pkgs.get(prevIdx);
                        ModPackage winner = pkgs.get(modIdx);
                        loser.overwrittenCount++;
                        winner.overridesCount++;
                        if (loser.conflictDetails.size() < 24) {
                            loser.conflictDetails.add(new ConflictDetail(key, winner.displayName, loser.displayName));
                        }
                        if (winner.conflictDetails.size() < 24) {
                            winner.conflictDetails.add(new ConflictDetail(key, winner.displayName, loser.displayName));
                        }
                    }
                }
            }
        }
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
