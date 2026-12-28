package com.tj.skyrim;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.provider.OpenableColumns;
import android.system.Os;
import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;
import org.json.JSONObject;

/* Manages custom Adreno / Mesa Turnip Vulkan driver packages (AdrenoTools ADPKG .zip or raw .so)
 * stored in internal app storage (<filesDir>/drivers/<id>/) so Android's linker allows dlopen. */
public final class DriverManager {
    public static final class DriverInfo {
        public final String id;
        public final String name;
        public final String description;
        public final String author;
        public final String vendor;
        public final String driverVersion;
        public final String packageVersion;
        public final int minApi;
        public final String libraryName;
        public final String dirPath; // always ends with '/'

        public DriverInfo(String id, String name, String description, String author, String vendor,
                          String driverVersion, String packageVersion, int minApi,
                          String libraryName, String dirPath) {
            this.id = id;
            this.name = name;
            this.description = description;
            this.author = author;
            this.vendor = vendor;
            this.driverVersion = driverVersion;
            this.packageVersion = packageVersion;
            this.minApi = minApi;
            this.libraryName = libraryName;
            this.dirPath = dirPath.endsWith("/") ? dirPath : (dirPath + "/");
        }

        public String dropdownLabel() {
            if (!driverVersion.isEmpty() && !name.contains(driverVersion)) {
                return name + " (" + driverVersion + ")";
            }
            return name;
        }

        public String detailLine() {
            StringBuilder sb = new StringBuilder();
            if (!vendor.isEmpty()) sb.append(vendor);
            if (!driverVersion.isEmpty()) {
                if (sb.length() > 0) sb.append(" · ");
                sb.append("v").append(driverVersion);
            }
            if (!author.isEmpty()) {
                if (sb.length() > 0) sb.append(" · ");
                sb.append("por ").append(author);
            }
            if (sb.length() > 0) sb.append(" · ");
            sb.append(libraryName);
            if (minApi > 0 && Build.VERSION.SDK_INT < minApi) {
                sb.append(" · AVISO: requer Android API ").append(minApi)
                  .append(" (atual ").append(Build.VERSION.SDK_INT).append(")");
            }
            return sb.toString();
        }
    }

    public static final class GpuStatus {
        public final String mode;   // "custom", "system", "fallback", or ""
        public final String detail;
        public GpuStatus(String mode, String detail) {
            this.mode = mode;
            this.detail = detail;
        }
    }

    public static File driversRoot(Context ctx) {
        return new File(ctx.getFilesDir(), "drivers");
    }

    public static List<DriverInfo> listDrivers(Context ctx) {
        List<DriverInfo> out = new ArrayList<>();
        File root = driversRoot(ctx);
        if (!root.isDirectory()) return out;
        File[] dirs = root.listFiles();
        if (dirs == null) return out;
        for (File d : dirs) {
            if (!d.isDirectory() || d.getName().startsWith(".")) continue;
            DriverInfo info = readDriverDir(d);
            if (info != null) out.add(info);
        }
        Collections.sort(out, (a, b) -> a.name.compareToIgnoreCase(b.name));
        return out;
    }

    public static DriverInfo findDriver(Context ctx, String id) {
        if (id == null || id.isEmpty() || id.contains("..") || id.contains("/")) return null;
        File dir = new File(driversRoot(ctx), id);
        return dir.isDirectory() ? readDriverDir(dir) : null;
    }

    private static DriverInfo readDriverDir(File dir) {
        File metaFile = new File(dir, "meta.json");
        String name = dir.getName().replace('_', ' ');
        String desc = "", author = "", vendor = "", drvVer = "", pkgVer = "", libName = "";
        int minApi = 0;

        if (metaFile.isFile()) {
            try {
                JSONObject j = new JSONObject(readUtf8(metaFile));
                name = j.optString("name", name).trim();
                desc = j.optString("description", "").trim();
                author = j.optString("author", "").trim();
                vendor = j.optString("vendor", "").trim();
                drvVer = j.optString("driverVersion", "").trim();
                pkgVer = j.optString("packageVersion", "").trim();
                minApi = j.optInt("minApi", 0);
                libName = j.optString("libraryName", "").trim();
            } catch (Exception ignored) {
            }
        }
        if (libName.isEmpty()) libName = detectMainSo(dir);
        if (libName.isEmpty()) return null;
        File libFile = new File(dir, libName);
        if (!libFile.isFile()) return null;
        if (name.isEmpty()) name = libName;
        return new DriverInfo(dir.getName(), name, desc, author, vendor, drvVer, pkgVer, minApi,
                libName, dir.getAbsolutePath() + "/");
    }

    private static String detectMainSo(File dir) {
        File[] files = dir.listFiles();
        if (files == null) return "";
        String fallback = "";
        for (File f : files) {
            if (!f.isFile()) continue;
            String n = f.getName();
            String lo = n.toLowerCase(Locale.US);
            if (!lo.endsWith(".so")) continue;
            if (lo.startsWith("vulkan.") || lo.contains("freedreno") || lo.contains("turnip")) {
                return n;
            }
            if (fallback.isEmpty()) fallback = n;
        }
        return fallback;
    }

    /* Imports an AdrenoTools .zip/.adpkg package or raw arm64-v8a Vulkan .so into internal storage. */
    public static DriverInfo importDriverUri(Context ctx, ContentResolver cr, Uri uri) throws Exception {
        String displayName = queryDisplayName(cr, uri);
        if (displayName == null || displayName.isEmpty()) {
            displayName = "turnip_" + System.currentTimeMillis() + ".zip";
        }
        String lo = displayName.toLowerCase(Locale.US);
        if (lo.endsWith(".7z") || lo.endsWith(".rar")) {
            throw new IllegalArgumentException(displayName + ": formato .7z/.rar não suportado. Use o .zip oficial do Turnip ou extraia o .so.");
        }

        File tmp = new File(ctx.getCacheDir(), "drv_import_" + System.currentTimeMillis());
        byte[] magic = new byte[20];
        int magicGot = 0;
        try {
            try (InputStream in = cr.openInputStream(uri);
                 FileOutputStream out = new FileOutputStream(tmp)) {
                if (in == null) throw new IllegalStateException("Não foi possível abrir " + displayName);
                byte[] buf = new byte[131072];
                int n;
                while ((n = in.read(buf)) > 0) {
                    if (magicGot < magic.length) {
                        int cp = Math.min(magic.length - magicGot, n);
                        System.arraycopy(buf, 0, magic, magicGot, cp);
                        magicGot += cp;
                    }
                    out.write(buf, 0, n);
                }
            }
            if (magicGot < 4) throw new IllegalArgumentException("Arquivo vazio ou inválido.");

            boolean isZip = (magic[0] == 'P' && magic[1] == 'K');
            boolean isElf = (magic[0] == 0x7F && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F');
            if (!isZip && !isElf) {
                throw new IllegalArgumentException(displayName + " não é um pacote .zip Turnip nem uma biblioteca .so válida.");
            }

            File root = driversRoot(ctx);
            root.mkdirs();

            if (isElf) {
                validateArm64Elf(magic, magicGot, displayName);
                String soName = new File(displayName).getName();
                if (!soName.toLowerCase(Locale.US).endsWith(".so")) soName += ".so";
                String id = uniqueId(root, sanitizeId(soName));
                File dstDir = new File(root, id);
                dstDir.mkdirs();
                try {
                    File dstSo = new File(dstDir, soName);
                    copyFile(tmp, dstSo);
                    makeExecutable(dstSo);
                    JSONObject meta = new JSONObject();
                    meta.put("schemaVersion", 1);
                    meta.put("name", stripExt(soName));
                    meta.put("vendor", "Custom");
                    meta.put("author", "Local");
                    meta.put("driverVersion", "");
                    meta.put("packageVersion", "1");
                    meta.put("minApi", 28);
                    meta.put("libraryName", soName);
                    writeUtf8(new File(dstDir, "meta.json"), meta.toString(2));
                    DriverInfo info = readDriverDir(dstDir);
                    if (info == null) throw new IllegalStateException("Falha ao registrar driver .so.");
                    return info;
                } catch (Exception ex) {
                    deleteRecursive(dstDir);
                    throw ex;
                }
            }

            // ZIP / ADPKG package
            File staging = new File(root, ".staging_" + System.currentTimeMillis());
            staging.mkdirs();
            try {
                int soCount = 0;
                String metaJsonRaw = null;
                try (ZipFile zf = new ZipFile(tmp)) {
                    Enumeration<? extends ZipEntry> en = zf.entries();
                    byte[] buf = new byte[131072];
                    while (en.hasMoreElements()) {
                        ZipEntry e = en.nextElement();
                        if (e.isDirectory()) continue;
                        String rawName = e.getName().replace('\\', '/');
                        if (rawName.contains("..")) continue;
                        String base = new File(rawName).getName();
                        String blo = base.toLowerCase(Locale.US);
                        if (blo.equals("meta.json")) {
                            File dst = new File(staging, "meta.json");
                            try (InputStream zin = new BufferedInputStream(zf.getInputStream(e));
                                 FileOutputStream out = new FileOutputStream(dst)) {
                                int n;
                                while ((n = zin.read(buf)) > 0) out.write(buf, 0, n);
                            }
                            metaJsonRaw = readUtf8(dst);
                        } else if (blo.endsWith(".so")) {
                            File dst = new File(staging, base);
                            try (InputStream zin = new BufferedInputStream(zf.getInputStream(e));
                                 FileOutputStream out = new FileOutputStream(dst)) {
                                int n;
                                while ((n = zin.read(buf)) > 0) out.write(buf, 0, n);
                            }
                            makeExecutable(dst);
                            soCount++;
                        }
                    }
                }
                if (soCount == 0) {
                    throw new IllegalArgumentException("Nenhum arquivo .so encontrado em " + displayName);
                }

                String libName = "";
                String drvName = stripExt(displayName);
                if (metaJsonRaw != null) {
                    try {
                        JSONObject j = new JSONObject(metaJsonRaw);
                        libName = j.optString("libraryName", "").trim();
                        String n = j.optString("name", "").trim();
                        if (!n.isEmpty()) drvName = n;
                    } catch (Exception ignored) {
                    }
                }
                if (libName.isEmpty() || !new File(staging, libName).isFile()) {
                    libName = detectMainSo(staging);
                }
                File mainSo = new File(staging, libName);
                if (!mainSo.isFile()) {
                    throw new IllegalArgumentException("Biblioteca principal do driver não encontrada no pacote.");
                }
                validateArm64ElfFile(mainSo);

                if (metaJsonRaw == null) {
                    JSONObject meta = new JSONObject();
                    meta.put("schemaVersion", 1);
                    meta.put("name", drvName);
                    meta.put("vendor", "Mesa");
                    meta.put("author", "");
                    meta.put("driverVersion", "");
                    meta.put("packageVersion", "1");
                    meta.put("minApi", 28);
                    meta.put("libraryName", libName);
                    writeUtf8(new File(staging, "meta.json"), meta.toString(2));
                }

                String id = uniqueId(root, sanitizeId(drvName));
                File finalDir = new File(root, id);
                if (!staging.renameTo(finalDir)) {
                    throw new IllegalStateException("Não foi possível mover o driver para " + finalDir.getName());
                }
                DriverInfo info = readDriverDir(finalDir);
                if (info == null) throw new IllegalStateException("Falha ao ler metadados do driver importado.");
                return info;
            } catch (Exception ex) {
                deleteRecursive(staging);
                throw ex;
            }
        } finally {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
        }
    }

    /* Exports an installed driver directory back to a standard AdrenoTools .zip archive. */
    public static int exportDriverToUri(ContentResolver cr, DriverInfo driver, Uri destUri) throws Exception {
        File dir = new File(driver.dirPath);
        File[] files = dir.listFiles();
        if (files == null || files.length == 0) {
            throw new IllegalStateException("Pasta do driver vazia.");
        }
        int count = 0;
        try (OutputStream raw = cr.openOutputStream(destUri);
             ZipOutputStream zos = new ZipOutputStream(new BufferedOutputStream(raw, 131072))) {
            byte[] buf = new byte[131072];
            for (File f : files) {
                if (!f.isFile()) continue;
                ZipEntry ze = new ZipEntry(f.getName());
                zos.putNextEntry(ze);
                try (FileInputStream in = new FileInputStream(f)) {
                    int n;
                    while ((n = in.read(buf)) > 0) zos.write(buf, 0, n);
                }
                zos.closeEntry();
                count++;
            }
        }
        return count;
    }

    public static void deleteDriver(Context ctx, String id) {
        if (id == null || id.isEmpty() || id.contains("..") || id.contains("/")) return;
        deleteRecursive(new File(driversRoot(ctx), id));
        deleteRecursive(new File(new File(ctx.getCacheDir(), "mesa_cache"), id));
        deleteRecursive(new File(new File(ctx.getNoBackupFilesDir(), "mesa_cache"), id));
        deleteRecursive(new File(new File(ctx.getNoBackupFilesDir(), "dxvk_cache"), id));
    }

    /* Applies environment variables before native libs start Vulkan / DXVK in SkyrimActivity. */
    public static void applyDriverEnv(Context ctx, String selectedId, boolean turbo) {
        applyDriverEnv(ctx, selectedId, turbo, true, false, false, true, true);
    }

    public static void applyDriverEnv(Context ctx, String selectedId, boolean turbo,
                                      boolean hwcUpscale, boolean sgsrUpscale, boolean hdrR11G11B10F,
                                      boolean fp16Ps, boolean tuNoconform) {
        try {
            String hookDir = ctx.getApplicationInfo().nativeLibraryDir;
            if (!hookDir.endsWith("/")) hookDir += "/";
            File tmpDir = new File(ctx.getCacheDir(), "adreno_tmp");
            tmpDir.mkdirs();
            String tmpPath = tmpDir.getAbsolutePath();
            if (!tmpPath.endsWith("/")) tmpPath += "/";

            Os.setenv("SKYRIM_HOOK_LIB_DIR", hookDir, true);
            Os.setenv("SKYRIM_TMP_LIB_DIR", tmpPath, true);
            Os.setenv("LLVM_PROFILE_FILE", new File(ctx.getCacheDir(), "sky_%m_%p.profraw").getAbsolutePath(), true);
            Os.setenv("SKYRIM_ADRENO_TURBO", turbo ? "1" : "0", true);
            Os.setenv("DXVK_EXE_NAME", "TESV.exe", true);
            // Adreno 650 TBDR optimizations (controlled from Launcher Advanced section)
            Os.setenv("SKY_HDR_R11G11B10F", hdrR11G11B10F ? "1" : "0", true);
            Os.setenv("SKY_FP16_PS", fp16Ps ? "1" : "0", true);
            Os.setenv("SKY_UPSCALE_SGSR", sgsrUpscale ? "1" : "0", true);
            Os.setenv("SKY_HWC_UPSCALE", (hwcUpscale && !sgsrUpscale) ? "1" : "0", true);

            DriverInfo drv = findDriver(ctx, selectedId);
            String cacheTag = (drv != null) ? drv.id : "system";
            File persistRoot = ctx.getNoBackupFilesDir();
            // One-time shader cache reset when DXVK FP16/HDR shader ABI changes
            File abiStamp = new File(persistRoot, "shader_abi_v24.ok");
            if (!abiStamp.isFile()) {
                deleteRecursive(new File(persistRoot, "dxvk_cache"));
                deleteRecursive(new File(persistRoot, "mesa_cache"));
                deleteRecursive(new File(ctx.getCacheDir(), "dxvk_cache"));
                deleteRecursive(new File(ctx.getCacheDir(), "mesa_cache"));
                try { abiStamp.createNewFile(); } catch (Throwable ignored2) {}
            }
            File dxvkCache = new File(new File(persistRoot, "dxvk_cache"), cacheTag);
            dxvkCache.mkdirs();
            bootstrapPrewarmedCache(ctx, dxvkCache);
            Os.setenv("DXVK_STATE_CACHE_PATH", dxvkCache.getAbsolutePath(), true);
            Os.setenv("SKYRIM_PIPELINE_CACHE_DIR", dxvkCache.getAbsolutePath(), true);

            if (drv != null) {
                Os.setenv("SKYRIM_CUSTOM_DRIVER_DIR", drv.dirPath, true);
                Os.setenv("SKYRIM_CUSTOM_DRIVER_NAME", drv.libraryName, true);
                File mesaCache = new File(new File(persistRoot, "mesa_cache"), drv.id);
                mesaCache.mkdirs();
                Os.setenv("MESA_SHADER_CACHE_DIR", mesaCache.getAbsolutePath(), true);
                Os.setenv("MESA_SHADER_CACHE_DISABLE", "false", true);
                Os.setenv("MESA_SHADER_CACHE_MAX_SIZE", "512M", true);
                Os.setenv("MESA_DISK_CACHE_SINGLE_FILE", "1", true);
                if (tuNoconform) Os.setenv("TU_DEBUG", "noconform", true);
                else Os.unsetenv("TU_DEBUG");
                Os.setenv("MESA_VK_WSI_PRESENT_MODE", "mailbox", true);
            } else {
                Os.unsetenv("SKYRIM_CUSTOM_DRIVER_DIR");
                Os.unsetenv("SKYRIM_CUSTOM_DRIVER_NAME");
                Os.unsetenv("MESA_SHADER_CACHE_DIR");
                Os.unsetenv("TU_DEBUG");
                Os.unsetenv("MESA_DISK_CACHE_SINGLE_FILE");
                Os.unsetenv("MESA_VK_WSI_PRESENT_MODE");
            }
        } catch (Throwable ignored) {
        }
    }

    private static void bootstrapPrewarmedCache(Context ctx, File dxvkCacheDir) {
        File dst = new File(dxvkCacheDir, "TESV.exe.dxvk-cache");
        if (dst.isFile() && dst.length() > 64) return;
        File tmp = new File(dxvkCacheDir, "TESV.exe.dxvk-cache.tmp");
        try (InputStream in = ctx.getAssets().open("skyrim.dxvk-cache");
             FileOutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[131072];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            out.getFD().sync();
        } catch (Throwable ignored) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return;
        }
        if (!tmp.renameTo(dst)) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
        }
    }

    public static GpuStatus readLastGpuStatus(File gameDir) {
        if (gameDir == null) return new GpuStatus("", "");
        File f = new File(gameDir, "port/save/last_gpu.txt");
        if (!f.isFile()) return new GpuStatus("", "");
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String mode = r.readLine();
            String detail = r.readLine();
            return new GpuStatus(mode != null ? mode.trim() : "", detail != null ? detail.trim() : "");
        } catch (Exception e) {
            return new GpuStatus("", "");
        }
    }

    private static void validateArm64ElfFile(File f) throws Exception {
        byte[] hdr = new byte[20];
        int got = 0;
        try (FileInputStream in = new FileInputStream(f)) {
            while (got < hdr.length) {
                int n = in.read(hdr, got, hdr.length - got);
                if (n <= 0) break;
                got += n;
            }
        }
        validateArm64Elf(hdr, got, f.getName());
    }

    private static void validateArm64Elf(byte[] hdr, int got, String name) {
        if (got < 20 || hdr[0] != 0x7F || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') {
            throw new IllegalArgumentException(name + " não é um binário ELF válido.");
        }
        int elfClass = hdr[4] & 0xFF; // 2 = ELF64
        int machine = (hdr[18] & 0xFF) | ((hdr[19] & 0xFF) << 8); // 183 = EM_AARCH64
        if (elfClass != 2 || machine != 183) {
            throw new IllegalArgumentException(name + " não é arm64-v8a (64-bit ARM). Baixe a versão arm64 do Turnip.");
        }
    }

    private static void makeExecutable(File f) {
        //noinspection ResultOfMethodCallIgnored
        f.setReadable(true, false);
        //noinspection ResultOfMethodCallIgnored
        f.setExecutable(true, false);
    }

    private static String stripExt(String name) {
        int dot = name.lastIndexOf('.');
        return dot > 0 ? name.substring(0, dot) : name;
    }

    private static String sanitizeId(String raw) {
        String base = stripExt(raw);
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < base.length() && sb.length() < 44; i++) {
            char c = base.charAt(i);
            if (Character.isLetterOrDigit(c) || c == '-' || c == '_') sb.append(c);
            else if (c == ' ' || c == '.') sb.append('_');
        }
        String out = sb.toString().replaceAll("_+", "_").replaceAll("^_|_$", "");
        return out.isEmpty() ? "driver_" + System.currentTimeMillis() : out;
    }

    private static String uniqueId(File root, String base) {
        if (!new File(root, base).exists()) return base;
        for (int i = 2; i < 100; i++) {
            String cand = base + "_" + i;
            if (!new File(root, cand).exists()) return cand;
        }
        return base + "_" + System.currentTimeMillis();
    }

    private static void copyFile(File src, File dst) throws Exception {
        try (FileInputStream in = new FileInputStream(src);
             FileOutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[131072];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private static String readUtf8(File f) throws Exception {
        byte[] data = new byte[(int) Math.min(f.length(), 256 * 1024)];
        int off = 0;
        try (FileInputStream in = new FileInputStream(f)) {
            while (off < data.length) {
                int n = in.read(data, off, data.length - off);
                if (n <= 0) break;
                off += n;
            }
        }
        return new String(data, 0, off, StandardCharsets.UTF_8);
    }

    private static void writeUtf8(File f, String content) throws Exception {
        try (Writer w = new OutputStreamWriter(new FileOutputStream(f), StandardCharsets.UTF_8)) {
            w.write(content);
        }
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

    private static String queryDisplayName(ContentResolver cr, Uri uri) {
        try (Cursor c = cr.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {
        }
        String p = uri.getLastPathSegment();
        return p != null ? new File(p).getName() : null;
    }
}
