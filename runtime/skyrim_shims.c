/* Shims for imports Skyrim (TESV.exe 1.9.32) uses beyond the LEGO ports:
 * INI files (Get/WritePrivateProfile*), file times, misc kernel32/user32. */
#define _GNU_SOURCE
#include "rt.h"
#ifdef GAME_SKYRIM
#include "skyrim_build_defaults.h"
#endif
#include <ctype.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <sys/stat.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

/* ===================== INI files =====================
 * Parsed files are cached by host path and reloaded when their mtime or size
 * changes; Skyrim reads every setting with a separate call. */
typedef struct { char *sec, *key, *val; } IniEnt;
typedef struct IniFile {
    char winpath[512];
    char path[1024];
    int loaded;
    IniEnt *e;
    int n, cap;
    struct IniFile *next;
} IniFile;
static IniFile *g_inis;
static pthread_mutex_t g_ini_lock = PTHREAD_MUTEX_INITIALIZER;

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static void ini_free(IniFile *f) {
    for (int i = 0; i < f->n; i++) { free(f->e[i].sec); free(f->e[i].key); free(f->e[i].val); }
    free(f->e);
    f->e = NULL;
    f->n = f->cap = 0;
}

static void ini_add(IniFile *f, const char *sec, const char *key, const char *val) {
    if (f->n == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 64;
        f->e = realloc(f->e, sizeof(IniEnt) * f->cap);
    }
    f->e[f->n++] = (IniEnt){strdup(sec), key ? strdup(key) : NULL, val ? strdup(val) : NULL};
}

/* Section header entries have key == NULL, so empty sections are kept. */
static void ini_parse(IniFile *f) {
    ini_free(f);
    FILE *fp = fopen(f->path, "rb");
    if (!fp) return;
    char line[4096], sec[256] = "";
    while (fgets(line, sizeof line, fp)) {
        char *s = trim(line);
        if (!*s || *s == ';' || *s == '#') continue;
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (e) *e = 0;
            snprintf(sec, sizeof sec, "%s", trim(s + 1));
            ini_add(f, sec, NULL, NULL);
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        ini_add(f, sec, trim(s), trim(eq + 1));
    }
    fclose(fp);
}

static IniFile *ini_get(const char *winpath) {
    if (!winpath) return NULL;
    IniFile *f;
    for (f = g_inis; f; f = f->next)
        if (!strcasecmp(f->winpath, winpath)) return f;
    char host[1024];
    /* a bare name means the Windows directory; treat it as the game dir */
    if (!strchr(winpath, '\\') && !strchr(winpath, '/')) {
        snprintf(host, sizeof host, "%s/%s", g_game_dir, winpath);
    } else {
        rt_host_path(winpath, host, sizeof host);
    }
    for (f = g_inis; f; f = f->next) if (!strcmp(f->path, host)) return f;
    f = calloc(1, sizeof *f);
    snprintf(f->winpath, sizeof f->winpath, "%s", winpath);
    snprintf(f->path, sizeof f->path, "%s", host);
    f->next = g_inis;
    g_inis = f;
    struct stat st;
    if (stat(host, &st) == 0) ini_parse(f);
    f->loaded = 1;
    return f;
}

static const char *ini_find(IniFile *f, const char *sec, const char *key) {
    for (int i = 0; i < f->n; i++)
        if (f->e[i].key && !strcasecmp(f->e[i].sec, sec) && !strcasecmp(f->e[i].key, key)) return f->e[i].val;
    return NULL;
}

/* Copies a double-NUL list or a string into a guest buffer, Windows style:
 * returns chars written excluding the final NUL; truncates to size-1 (or
 * size-2 for lists). */
static uint32_t put_str(uint32_t buf, uint32_t size, const char *s, size_t len, int list) {
    if (!buf || !size) return 0;
    char *d = (char *)MEM + buf;
    if (!list) {
        if (len >= size) len = size - 1;
        memcpy(d, s, len);
        d[len] = 0;
        return (uint32_t)len;
    }
    if (size < 2) { d[0] = 0; return 0; }
    if (len + 1 > size) {  /* truncated list */
        len = size - 2;
        memcpy(d, s, len);
        d[len] = d[len + 1] = 0;
        return size - 2;
    }
    memcpy(d, s, len);
    d[len] = 0;
    return (uint32_t)(len ? len - 1 : 0);
}

/* (app, key, default, buf, size, file) */
SHIM(GetPrivateProfileStringA) {
    const char *app = GSTR(ARG(0)), *key = GSTR(ARG(1)), *def = GSTR(ARG(2));
    uint32_t buf = ARG(3), size = ARG(4);
    pthread_mutex_lock(&g_ini_lock);
    IniFile *f = ini_get(GSTR(ARG(5)));
    uint32_t r;
    if (!app || !key) {
        /* list of sections, or of keys in a section */
        size_t cap = 4096, len = 0;
        char *tmp = malloc(cap);
        for (int i = 0; f && i < f->n; i++) {
            const char *item = NULL;
            if (!app && !f->e[i].key) item = f->e[i].sec;
            if (app && f->e[i].key && !strcasecmp(f->e[i].sec, app)) item = f->e[i].key;
            if (!item) continue;
            size_t l = strlen(item) + 1;
            if (len + l + 1 > cap) tmp = realloc(tmp, cap = (len + l + 1) * 2);
            memcpy(tmp + len, item, l);
            len += l;
        }
        tmp[len] = 0;
        r = put_str(buf, size, tmp, len + 1, 1);
        free(tmp);
    } else {
        const char *v = f ? ini_find(f, app, key) : NULL;
        if (!v) v = def ? def : "";
        r = put_str(buf, size, v, strlen(v), 0);
    }
    pthread_mutex_unlock(&g_ini_lock);
    RET(r, 6);
}

/* (app, key, default, file) */
SHIM(GetPrivateProfileIntA) {
    pthread_mutex_lock(&g_ini_lock);
    IniFile *f = ini_get(GSTR(ARG(3)));
    const char *v = f && ARG(0) && ARG(1) ? ini_find(f, GSTR(ARG(0)), GSTR(ARG(1))) : NULL;
    uint32_t r = v ? (uint32_t)strtol(v, NULL, 10) : ARG(2);
    pthread_mutex_unlock(&g_ini_lock);
    RET(r, 4);
}

static void ini_save(IniFile *f) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", f->path);
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", f->path);
    for (char *q = dir + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(dir, 0755); *q = '/'; }
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return;
    for (int i = 0; i < f->n; i++) {
        if (!f->e[i].key) fprintf(fp, "%s[%s]\r\n", i ? "\r\n" : "", f->e[i].sec);
        else fprintf(fp, "%s=%s\r\n", f->e[i].key, f->e[i].val);
    }
    fclose(fp);
    rename(tmp, f->path);
}

/* (app, key, value, file): key NULL deletes the section, value NULL the key. */
SHIM(WritePrivateProfileStringA) {
    const char *app = GSTR(ARG(0)), *key = GSTR(ARG(1)), *val = GSTR(ARG(2));
    if (!app) RET(1, 4);
    pthread_mutex_lock(&g_ini_lock);
    IniFile *f = ini_get(GSTR(ARG(3)));
    int last_in_sec = -1, have_sec = 0, done = 0;
    for (int i = 0; i < f->n; i++) {
        if (strcasecmp(f->e[i].sec, app)) continue;
        have_sec = 1;
        last_in_sec = i;
        if (!key) { free(f->e[i].sec); f->e[i].sec = strdup("\001DEL"); continue; }
        if (f->e[i].key && !strcasecmp(f->e[i].key, key)) {
            if (val) { free(f->e[i].val); f->e[i].val = strdup(val); }
            else { free(f->e[i].sec); f->e[i].sec = strdup("\001DEL"); }
            done = 1;
        }
    }
    if (key && val && !done) {
        if (!have_sec) { ini_add(f, app, NULL, NULL); ini_add(f, app, key, val); }
        else {
            ini_add(f, app, key, val);  /* append, then move after the section's last entry */
            IniEnt e = f->e[f->n - 1];
            memmove(&f->e[last_in_sec + 2], &f->e[last_in_sec + 1], sizeof(IniEnt) * (f->n - 2 - last_in_sec));
            f->e[last_in_sec + 1] = e;
        }
    }
    int w = 0;
    for (int i = 0; i < f->n; i++) {
        if (!strcmp(f->e[i].sec, "\001DEL")) { free(f->e[i].sec); free(f->e[i].key); free(f->e[i].val); }
        else f->e[w++] = f->e[i];
    }
    f->n = w;
    ini_save(f);
    pthread_mutex_unlock(&g_ini_lock);
    RET(1, 4);
}

/* ===================== kernel32 ===================== */
SHIM(lstrcpyA) { strcpy((char *)MEM + ARG(0), GSTR(ARG(1))); RET(ARG(0), 2); }
SHIM(lstrcatA) { strcat((char *)MEM + ARG(0), GSTR(ARG(1))); RET(ARG(0), 2); }
SHIM(GetCurrentDirectoryA) {
    const char *d = GAME_WIN_DIR;
    uint32_t n = (uint32_t)strlen(d);
    if (ARG(0) <= n) RET(n + 1, 2);
    strcpy((char *)MEM + ARG(1), d);
    RET(n, 2);
}
SHIM(CompareFileTime) {
    uint64_t a = M32(ARG(0)) | (uint64_t)M32(ARG(0) + 4) << 32;
    uint64_t b = M32(ARG(1)) | (uint64_t)M32(ARG(1) + 4) << 32;
    RET(a < b ? 0xFFFFFFFFu : a > b, 2);
}
SHIM(LocalFileTimeToFileTime) {
    M32(ARG(1)) = M32(ARG(0));
    M32(ARG(1) + 4) = M32(ARG(0) + 4);
    RET(1, 2);
}
static void put_tm(uint32_t o, const struct tm *tm, int ms) {
    M16(o) = (uint16_t)(tm->tm_year + 1900);
    M16(o + 2) = (uint16_t)(tm->tm_mon + 1);
    M16(o + 4) = (uint16_t)tm->tm_wday;
    M16(o + 6) = (uint16_t)tm->tm_mday;
    M16(o + 8) = (uint16_t)tm->tm_hour;
    M16(o + 10) = (uint16_t)tm->tm_min;
    M16(o + 12) = (uint16_t)tm->tm_sec;
    M16(o + 14) = (uint16_t)ms;
}
SHIM(GetLocalTime) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tm;
    time_t t = tv.tv_sec;
    localtime_r(&t, &tm);
    put_tm(ARG(0), &tm, (int)(tv.tv_usec / 1000));
    RET(0, 1);
}
/* (tz, utc SYSTEMTIME*, local SYSTEMTIME*): keep UTC (no zone database needed). */
SHIM(SystemTimeToTzSpecificLocalTime) {
    memcpy(MEM + ARG(2), MEM + ARG(1), 16);
    RET(1, 3);
}
SHIM(GetFileTime) {
    /* (h, creation, access, write): handle -> fd is private to kernel32.c,
     * so report "now" for all three. */
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t ft = ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull;
    for (int i = 1; i <= 3; i++)
        if (ARG(i)) { M32(ARG(i)) = (uint32_t)ft; M32(ARG(i) + 4) = (uint32_t)(ft >> 32); }
    RET(1, 4);
}
SHIM(GetDriveTypeA) { RET(3, 1); }  /* DRIVE_FIXED */
SHIM(GetDiskFreeSpaceExA) {
    struct statvfs sv;
    uint64_t free_b = 8ull << 30, total = 32ull << 30;
    if (!statvfs(g_save_dir, &sv)) { free_b = (uint64_t)sv.f_bavail * sv.f_frsize; total = (uint64_t)sv.f_blocks * sv.f_frsize; }
    for (int i = 1; i <= 3; i++) {
        uint64_t v = i == 2 ? total : free_b;
        if (ARG(i)) { M32(ARG(i)) = (uint32_t)v; M32(ARG(i) + 4) = (uint32_t)(v >> 32); }
    }
    RET(1, 4);
}
SHIM(InterlockedExchangeAdd) { uint32_t r_ = __atomic_fetch_add((uint32_t *)(MEM + ARG(0)), ARG(1), __ATOMIC_SEQ_CST); RET(r_, 2); }
SHIM(SuspendThread) { RET(0, 1); }
SHIM(SetThreadIdealProcessor) { RET(0, 2); }
/* (addr, MEMORY_BASIC_INFORMATION*, len) */
SHIM(VirtualQuery) {
    uint32_t a = ARG(0) & ~0xFFFu, o = ARG(1);
    if (ARG(2) < 28) RET(0, 3);
    M32(o) = a;
    M32(o + 4) = a;
    M32(o + 8) = 4;          /* PAGE_READWRITE */
    M32(o + 12) = 0x1000;
    M32(o + 16) = 0x1000;    /* MEM_COMMIT */
    M32(o + 20) = 4;
    M32(o + 24) = 0x20000;   /* MEM_PRIVATE */
    RET(28, 3);
}
SHIM(PeekNamedPipe) { RET(0, 6); }
SHIM(GetComputerNameA) {
    uint32_t len = ARG(1);
    if (M32(len) < 7) { M32(len) = 7; RET(0, 2); }
    strcpy((char *)MEM + ARG(0), "ANDROID");
    M32(len) = 7;
    RET(1, 2);
}
SHIM(OpenEventA) { rt_set_last_error(c, 2); RET(0, 3); }
SHIM(OpenMutexA) { rt_set_last_error(c, 2); RET(0, 3); }
SHIM(GetThreadPriority) { RET(0, 1); }
SHIM(GetEnvironmentVariableA) { rt_set_last_error(c, 203); RET(0, 3); }  /* ERROR_ENVVAR_NOT_FOUND */
SHIM(GlobalMemoryStatusEx) {
    uint32_t p = ARG(0);
    M32(p) = 64;
    M32(p + 4) = 40;
    uint64_t v[] = {3ull << 30, 2ull << 30, 4ull << 30, 3ull << 30, 0xFFFE0000ull, 0xC0000000ull, 0};
    for (int i = 0; i < 7; i++) { M32(p + 8 + 8 * i) = (uint32_t)v[i]; M32(p + 12 + 8 * i) = (uint32_t)(v[i] >> 32); }
    RET(1, 1);
}

/* ===================== user32 / gdi32 ===================== */
SHIM(GetAsyncKeyState) { RET(0, 1); }
SHIM(GetKeyState) { RET(0, 1); }
SHIM(SetWindowTextA) { RET(1, 2); }
SHIM(FindWindowA) { RET(0, 2); }
SHIM(SetWindowsHookExA) { RET(0x30001, 4); }
SHIM(CallNextHookEx) { RET(0, 4); }
SHIM(UnhookWindowsHookEx) { RET(1, 1); }
SHIM(GetDlgItem) { RET(0, 2); }
SHIM(EnumChildWindows) { RET(1, 3); }
SHIM(GetClassNameA) { if (ARG(2)) M8(ARG(1)) = 0; RET(0, 3); }
SHIM(GetWindowTextA) { if (ARG(2)) M8(ARG(1)) = 0; RET(0, 3); }
/* (vk, sc, keystate[256], wchar buf, n, flags), US layout. Shift comes from
 * the game's key state or ours (the phone keyboard holds it for capitals). */
extern int platform_shift_down(void);
SHIM(ToUnicode) {
    uint32_t vk = ARG(0), buf = ARG(3), n = ARG(4);
    uint16_t ch = 0;
    int shift = (ARG(2) && (M8(ARG(2) + 0x10) & 0x80)) || platform_shift_down();
    static const struct { uint8_t vk; char c, s; } oem[] = {
        {0xBA, ';', ':'}, {0xBB, '=', '+'}, {0xBC, ',', '<'}, {0xBD, '-', '_'}, {0xBE, '.', '>'},
        {0xBF, '/', '?'}, {0xC0, '`', '~'}, {0xDB, '[', '{'}, {0xDC, '\\', '|'}, {0xDD, ']', '}'},
        {0xDE, '\'', '"'},
    };
    if (vk >= 'A' && vk <= 'Z') ch = (uint16_t)(shift ? vk : vk + 32);
    else if (vk >= '0' && vk <= '9') ch = (uint16_t)(shift ? ")!@#$%^&*("[vk - '0'] : vk);
    else if (vk == 0x20 || vk == 0x0D || vk == 0x08) ch = (uint16_t)vk;
    else
        for (unsigned i = 0; i < sizeof oem / sizeof oem[0]; i++)
            if (oem[i].vk == vk) ch = (uint16_t)(shift ? oem[i].s : oem[i].c);
    if (!ch || !n) RET(0, 6);
    M16(buf) = ch;
    RET(1, 6);
}
SHIM(GetWindowInfo) {
    uint32_t p = ARG(1);
    memset(MEM + p + 4, 0, 56);
    M32(p) = 60;
    RET(1, 2);
}
SHIM(GetStockObject) { RET(0x50000 + ARG(0), 1); }

/* ===================== advapi32 / ole32 / d3d9 / d3dx9 NEON ===================== */
SHIM(RegCreateKeyExA) { if (ARG(7)) M32(ARG(7)) = 0x40001; if (ARG(8)) M32(ARG(8)) = 2; RET(0, 9); }
SHIM(CoTaskMemAlloc) { RET(gmalloc(ARG(0) ? ARG(0) : 1), 1); }
SHIM(CoTaskMemFree) { if (ARG(0)) gfree(ARG(0)); RET(0, 1); }
SHIM(D3DPERF_SetOptions) { RET(0, 1); }

/* Native ARM64 NEON implementations of TESV.exe's 9 d3dx9_42.dll math imports
 * (all safe for aliased out == in pointers; stdcall). */
static inline void d3dx_mul4x4(float out[16], const float a[16], const float b[16]) {
#if defined(__aarch64__)
    float32x4_t b0 = vld1q_f32(b + 0);
    float32x4_t b1 = vld1q_f32(b + 4);
    float32x4_t b2 = vld1q_f32(b + 8);
    float32x4_t b3 = vld1q_f32(b + 12);
    float32x4_t r[4];
    for (int i = 0; i < 4; i++) {
        float32x4_t ar = vld1q_f32(a + i * 4);
        float32x4_t acc = vmulq_laneq_f32(b0, ar, 0);
        acc = vfmaq_laneq_f32(acc, b1, ar, 1);
        acc = vfmaq_laneq_f32(acc, b2, ar, 2);
        acc = vfmaq_laneq_f32(acc, b3, ar, 3);
        r[i] = acc;
    }
    for (int i = 0; i < 4; i++) vst1q_f32(out + i * 4, r[i]);
#else
    float t[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            t[i * 4 + j] = a[i * 4 + 0] * b[0 + j] + a[i * 4 + 1] * b[4 + j]
                         + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(out, t, sizeof t);
#endif
}

SHIM(D3DXMatrixMultiply) {
    uint32_t out = ARG(0), m1 = ARG(1), m2 = ARG(2);
    float a[16], b[16], r[16];
    memcpy(a, MEM + m1, 64);
    memcpy(b, MEM + m2, 64);
    d3dx_mul4x4(r, a, b);
    memcpy(MEM + out, r, 64);
    RET(out, 3);
}

SHIM(D3DXMatrixMultiplyTranspose) {
    uint32_t out = ARG(0), m1 = ARG(1), m2 = ARG(2);
    float a[16], b[16], r[16], tr[16];
    memcpy(a, MEM + m1, 64);
    memcpy(b, MEM + m2, 64);
    d3dx_mul4x4(r, a, b);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) tr[i * 4 + j] = r[j * 4 + i];
    memcpy(MEM + out, tr, 64);
    RET(out, 3);
}

SHIM(D3DXMatrixTranspose) {
    uint32_t out = ARG(0), m = ARG(1);
    float a[16], tr[16];
    memcpy(a, MEM + m, 64);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) tr[i * 4 + j] = a[j * 4 + i];
    memcpy(MEM + out, tr, 64);
    RET(out, 2);
}

SHIM(D3DXMatrixInverse) {
    uint32_t out = ARG(0), pdet = ARG(1), pm = ARG(2);
    float m[16], inv[16];
    memcpy(m, MEM + pm, 64);
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (pdet) { memcpy(MEM + pdet, &det, 4); }
    if (det == 0.0f) RET(0, 3);
    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    float idet = 1.0f / det;
    for (int i = 0; i < 16; i++) inv[i] *= idet;
    memcpy(MEM + out, inv, 64);
    RET(out, 3);
}

SHIM(D3DXVec3TransformCoord) {
    uint32_t out = ARG(0), pv = ARG(1), pm = ARG(2);
    float v[3], m[16], r[3];
    memcpy(v, MEM + pv, 12);
    memcpy(m, MEM + pm, 64);
    float w = v[0]*m[3] + v[1]*m[7] + v[2]*m[11] + m[15];
    float iw = (w != 0.0f) ? (1.0f / w) : 0.0f;
    r[0] = (v[0]*m[0] + v[1]*m[4] + v[2]*m[8]  + m[12]) * iw;
    r[1] = (v[0]*m[1] + v[1]*m[5] + v[2]*m[9]  + m[13]) * iw;
    r[2] = (v[0]*m[2] + v[1]*m[6] + v[2]*m[10] + m[14]) * iw;
    memcpy(MEM + out, r, 12);
    RET(out, 3);
}

SHIM(D3DXVec3TransformNormal) {
    uint32_t out = ARG(0), pv = ARG(1), pm = ARG(2);
    float v[3], m[16], r[3];
    memcpy(v, MEM + pv, 12);
    memcpy(m, MEM + pm, 64);
    r[0] = v[0]*m[0] + v[1]*m[4] + v[2]*m[8];
    r[1] = v[0]*m[1] + v[1]*m[5] + v[2]*m[9];
    r[2] = v[0]*m[2] + v[1]*m[6] + v[2]*m[10];
    memcpy(MEM + out, r, 12);
    RET(out, 3);
}

SHIM(D3DXVec3Normalize) {
    uint32_t out = ARG(0), pv = ARG(1);
    float v[3], r[3] = {0, 0, 0};
    memcpy(v, MEM + pv, 12);
    float len = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (len > 0.0f) { float il = 1.0f / len; r[0] = v[0]*il; r[1] = v[1]*il; r[2] = v[2]*il; }
    memcpy(MEM + out, r, 12);
    RET(out, 2);
}

SHIM(D3DXPlaneNormalize) {
    uint32_t out = ARG(0), pp = ARG(1);
    float p[4], r[4] = {0, 0, 0, 0};
    memcpy(p, MEM + pp, 16);
    float len = sqrtf(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
    if (len > 0.0f) { float il = 1.0f / len; r[0] = p[0]*il; r[1] = p[1]*il; r[2] = p[2]*il; r[3] = p[3]*il; }
    memcpy(MEM + out, r, 16);
    RET(out, 2);
}

SHIM(D3DXPlaneTransform) {
    uint32_t out = ARG(0), pp = ARG(1), pm = ARG(2);
    float p[4], m[16], r[4];
    memcpy(p, MEM + pp, 16);
    memcpy(m, MEM + pm, 64);
    r[0] = p[0]*m[0] + p[1]*m[4] + p[2]*m[8]  + p[3]*m[12];
    r[1] = p[0]*m[1] + p[1]*m[5] + p[2]*m[9]  + p[3]*m[13];
    r[2] = p[0]*m[2] + p[1]*m[6] + p[2]*m[10] + p[3]*m[14];
    r[3] = p[0]*m[3] + p[1]*m[7] + p[2]*m[11] + p[3]*m[15];
    memcpy(MEM + out, r, 16);
    RET(out, 3);
}

static const ShimDef defs[] = {
#define K(n) {"KERNEL32.dll", #n, shim_##n},
#define U(n) {"USER32.dll", #n, shim_##n},
#define X(n) {"d3dx9_42.dll", #n, shim_##n},
    K(GetPrivateProfileStringA) K(GetPrivateProfileIntA) K(WritePrivateProfileStringA)
    K(lstrcpyA) K(lstrcatA) K(GetCurrentDirectoryA) K(CompareFileTime) K(LocalFileTimeToFileTime)
    K(GetLocalTime) K(SystemTimeToTzSpecificLocalTime) K(GetFileTime) K(GetDriveTypeA)
    K(GetDiskFreeSpaceExA) K(InterlockedExchangeAdd) K(SuspendThread) K(SetThreadIdealProcessor)
    K(VirtualQuery) K(PeekNamedPipe) K(GetComputerNameA)
    K(OpenEventA) K(OpenMutexA) K(GlobalMemoryStatusEx) K(GetThreadPriority) K(GetEnvironmentVariableA)
    U(GetAsyncKeyState) U(GetKeyState) U(SetWindowTextA) U(FindWindowA) U(SetWindowsHookExA)
    U(CallNextHookEx) U(UnhookWindowsHookEx) U(GetDlgItem) U(EnumChildWindows) U(GetClassNameA)
    U(GetWindowTextA) U(ToUnicode) U(GetWindowInfo)
    X(D3DXMatrixMultiply) X(D3DXMatrixMultiplyTranspose) X(D3DXMatrixTranspose) X(D3DXMatrixInverse)
    X(D3DXVec3TransformCoord) X(D3DXVec3TransformNormal) X(D3DXVec3Normalize)
    X(D3DXPlaneNormalize) X(D3DXPlaneTransform)
    {"GDI32.dll", "GetStockObject", shim_GetStockObject},
    {"ADVAPI32.dll", "RegCreateKeyExA", shim_RegCreateKeyExA},
    {"ole32.dll", "CoTaskMemAlloc", shim_CoTaskMemAlloc},
    {"ole32.dll", "CoTaskMemFree", shim_CoTaskMemFree},
    {"d3d9.dll", "D3DPERF_SetOptions", shim_D3DPERF_SetOptions},
#undef K
#undef U
#undef X
    {NULL, NULL, NULL}
};

/* First run: SkyrimPrefs.ini starts from the install's low.ini preset (the
 * launcher normally writes it), full screen at the window's size. Low is the
 * phone default; later runs keep whatever the player changed. */
static void ini_set(IniFile *f, const char *sec, const char *key, const char *val) {
    for (int i = 0; i < f->n; i++)
        if (f->e[i].key && !strcasecmp(f->e[i].sec, sec) && !strcasecmp(f->e[i].key, key)) {
            free(f->e[i].val);
            f->e[i].val = strdup(val);
            return;
        }
    int have = 0;
    for (int i = 0; i < f->n; i++) if (!f->e[i].key && !strcasecmp(f->e[i].sec, sec)) have = 1;
    if (!have) ini_add(f, sec, NULL, NULL);
    ini_add(f, sec, key, val);  /* order inside a section does not matter to the game */
}
void skyrim_seed_prefs(int w, int h) {
    const char *prefs = "C:\\Users\\Player\\Documents\\My Games\\Skyrim\\SkyrimPrefs.ini";
    char host[1024];
    if (rt_host_path(prefs, host, sizeof host)) return;
    pthread_mutex_lock(&g_ini_lock);
    IniFile *f = ini_get(prefs);
    char low[1024];
    snprintf(low, sizeof low, "%s/low.ini", g_game_dir);
    IniFile src = {0};
    snprintf(src.path, sizeof src.path, "%s", low);
    ini_parse(&src);
    for (int i = 0; i < src.n; i++)
        if (src.e[i].key) ini_set(f, src.e[i].sec, src.e[i].key, src.e[i].val);
    ini_free(&src);
    char v[16];
    snprintf(v, sizeof v, "%d", w);
    ini_set(f, "Display", "iSize W", v);
    snprintf(v, sizeof v, "%d", h);
    ini_set(f, "Display", "iSize H", v);
    ini_set(f, "Display", "bFull Screen", "1");
    ini_set(f, "Display", "iPresentInterval", "1");
    ini_set(f, "MAIN", "bGamepadEnable", "1");
    ini_save(f);
    pthread_mutex_unlock(&g_ini_lock);
    LOG("seeded %s (low preset, %dx%d)", host, w, h);
}

void skyrim_shims_init(void) {
    rt_register_shims(defs);
    /* X3DAudio1_7 imports msvcrt's _adjust_fdiv (Pentium FDIV flag): 0 */
    uint32_t p = gmalloc(4);
    M32(p) = 0;
    rt_register_data("msvcrt.dll", "_adjust_fdiv", p);
}

/* ===================== Native ARM64 HLE overrides (TESV.exe 1.9.32.0.8) =====================
 * Intercepts hot statically-linked zlib 1.2.3 (BSA & savegame decompression/compression)
 * and static MSVC CRT memset/memcpy/memmove directly via HOST_OVERRIDES_SKYRIM in lift.py. */
#if defined(GAME_SKYRIM) && (SKYRIM_BUILD_PE_TIMESTAMP == 0x51437CE5u)
#define ZSLOT_MAGIC 0x5A4C0000u
#define ZSLOT_MAX   512
typedef struct {
    int used;
    int is_deflate;
    z_stream zs;
} HostZSlot;
static HostZSlot g_zslots[ZSLOT_MAX];
static pthread_mutex_t g_zlock = PTHREAD_MUTEX_INITIALIZER;

static int zslot_alloc(int is_deflate) {
    pthread_mutex_lock(&g_zlock);
    for (int i = 1; i < ZSLOT_MAX; i++) {
        if (!g_zslots[i].used) {
            memset(&g_zslots[i], 0, sizeof g_zslots[i]);
            g_zslots[i].used = 1;
            g_zslots[i].is_deflate = is_deflate;
            pthread_mutex_unlock(&g_zlock);
            return i;
        }
    }
    pthread_mutex_unlock(&g_zlock);
    return -1;
}

static HostZSlot *zslot_get(uint32_t strm, int expect_deflate) {
    if (!strm) return NULL;
    uint32_t tag = M32(strm + 0x1Cu);
    if ((tag & 0xFFFF0000u) != ZSLOT_MAGIC) return NULL;
    uint32_t idx = tag & 0xFFFFu;
    if (idx == 0 || idx >= ZSLOT_MAX) return NULL;
    HostZSlot *s = &g_zslots[idx];
    if (!s->used || s->is_deflate != expect_deflate) return NULL;
    return s;
}

static uint32_t hle_inflate_init2(uint32_t strm, int wbits, uint32_t ver_ptr, int stream_size) {
    if (!ver_ptr || M8(ver_ptr) != '1' || stream_size != 56) return (uint32_t)Z_VERSION_ERROR;
    if (!strm) return (uint32_t)Z_STREAM_ERROR;
    int idx = zslot_alloc(0);
    if (idx < 0) return (uint32_t)Z_MEM_ERROR;
    HostZSlot *s = &g_zslots[idx];
    int rc = inflateInit2(&s->zs, wbits);
    if (rc != Z_OK) {
        pthread_mutex_lock(&g_zlock);
        s->used = 0;
        pthread_mutex_unlock(&g_zlock);
        return (uint32_t)rc;
    }
    M32(strm + 0x08u) = 0;
    M32(strm + 0x14u) = 0;
    M32(strm + 0x18u) = 0;
    M32(strm + 0x1Cu) = ZSLOT_MAGIC | (uint32_t)idx;
    M32(strm + 0x2Cu) = 0;
    M32(strm + 0x30u) = 1;
    return (uint32_t)Z_OK;
}

static uint32_t hle_deflate_init2(uint32_t strm, int level, int method, int wbits, int mem_level,
                                  int strategy, uint32_t ver_ptr, int stream_size) {
    if (!ver_ptr || M8(ver_ptr) != '1' || stream_size != 56) return (uint32_t)Z_VERSION_ERROR;
    if (!strm) return (uint32_t)Z_STREAM_ERROR;
    int idx = zslot_alloc(1);
    if (idx < 0) return (uint32_t)Z_MEM_ERROR;
    HostZSlot *s = &g_zslots[idx];
    int rc = deflateInit2(&s->zs, level, method, wbits, mem_level, strategy);
    if (rc != Z_OK) {
        pthread_mutex_lock(&g_zlock);
        s->used = 0;
        pthread_mutex_unlock(&g_zlock);
        return (uint32_t)rc;
    }
    M32(strm + 0x08u) = 0;
    M32(strm + 0x14u) = 0;
    M32(strm + 0x18u) = 0;
    M32(strm + 0x1Cu) = ZSLOT_MAGIC | (uint32_t)idx;
    M32(strm + 0x2Cu) = 0;
    M32(strm + 0x30u) = 1;
    return (uint32_t)Z_OK;
}

/* inflateReset(z_stream *strm) */
void f_91A580(CPU *c) {
    uint32_t strm = ARG(0);
    HostZSlot *s = zslot_get(strm, 0);
    if (!s) RETC((uint32_t)Z_STREAM_ERROR);
    int rc = inflateReset(&s->zs);
    if (rc == Z_OK) {
        M32(strm + 0x08u) = 0;
        M32(strm + 0x14u) = 0;
        M32(strm + 0x18u) = 0;
        M32(strm + 0x30u) = 1;
    }
    RETC((uint32_t)rc);
}

/* inflateInit2_(z_stream *strm, int windowBits, const char *version, int stream_size) */
void f_91A5E0(CPU *c) {
    RETC(hle_inflate_init2(ARG(0), (int)ARG(1), ARG(2), (int)ARG(3)));
}

/* inflateInit_(z_stream *strm, const char *version, int stream_size) */
void f_91A6B0(CPU *c) {
    RETC(hle_inflate_init2(ARG(0), MAX_WBITS, ARG(1), (int)ARG(2)));
}

/* inflate(z_stream *strm, int flush) */
void f_91A7C0(CPU *c) {
    uint32_t strm = ARG(0);
    int flush = (int)ARG(1);
    HostZSlot *s = zslot_get(strm, 0);
    if (!s) RETC((uint32_t)Z_STREAM_ERROR);
    uint32_t g_in = M32(strm + 0x00u), a_in = M32(strm + 0x04u);
    uint32_t g_out = M32(strm + 0x0Cu), a_out = M32(strm + 0x10u);
    s->zs.next_in = (g_in && a_in) ? (Bytef *)(MEM + g_in) : Z_NULL;
    s->zs.avail_in = a_in;
    s->zs.next_out = (g_out && a_out) ? (Bytef *)(MEM + g_out) : Z_NULL;
    s->zs.avail_out = a_out;
    int rc = inflate(&s->zs, flush);
    uint32_t used_in = a_in - s->zs.avail_in;
    uint32_t used_out = a_out - s->zs.avail_out;
    if (g_in) M32(strm + 0x00u) = g_in + used_in;
    M32(strm + 0x04u) = s->zs.avail_in;
    M32(strm + 0x08u) = (uint32_t)s->zs.total_in;
    if (g_out) M32(strm + 0x0Cu) = g_out + used_out;
    M32(strm + 0x10u) = s->zs.avail_out;
    M32(strm + 0x14u) = (uint32_t)s->zs.total_out;
    M32(strm + 0x2Cu) = (uint32_t)s->zs.data_type;
    M32(strm + 0x30u) = (uint32_t)s->zs.adler;
    RETC((uint32_t)rc);
}

/* inflateEnd(z_stream *strm) */
void f_91BDC0(CPU *c) {
    uint32_t strm = ARG(0);
    HostZSlot *s = zslot_get(strm, 0);
    if (!s) RETC((uint32_t)Z_STREAM_ERROR);
    int rc = inflateEnd(&s->zs);
    M32(strm + 0x1Cu) = 0;
    pthread_mutex_lock(&g_zlock);
    s->used = 0;
    pthread_mutex_unlock(&g_zlock);
    RETC((uint32_t)rc);
}

/* deflateInit2_(strm, level, method, wbits, memLevel, strategy, version, stream_size) */
void f_91D5F0(CPU *c) {
    RETC(hle_deflate_init2(ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3),
                           (int)ARG(4), (int)ARG(5), ARG(6), (int)ARG(7)));
}

/* deflateInit_(strm, level, version, stream_size) */
void f_91D810(CPU *c) {
    RETC(hle_deflate_init2(ARG(0), (int)ARG(1), Z_DEFLATED, MAX_WBITS, 8,
                           Z_DEFAULT_STRATEGY, ARG(2), (int)ARG(3)));
}

/* deflate(z_stream *strm, int flush) */
void f_91BE90(CPU *c) {
    uint32_t strm = ARG(0);
    int flush = (int)ARG(1);
    HostZSlot *s = zslot_get(strm, 1);
    if (!s) RETC((uint32_t)Z_STREAM_ERROR);
    uint32_t g_in = M32(strm + 0x00u), a_in = M32(strm + 0x04u);
    uint32_t g_out = M32(strm + 0x0Cu), a_out = M32(strm + 0x10u);
    s->zs.next_in = (g_in && a_in) ? (Bytef *)(MEM + g_in) : Z_NULL;
    s->zs.avail_in = a_in;
    s->zs.next_out = (g_out && a_out) ? (Bytef *)(MEM + g_out) : Z_NULL;
    s->zs.avail_out = a_out;
    int rc = deflate(&s->zs, flush);
    uint32_t used_in = a_in - s->zs.avail_in;
    uint32_t used_out = a_out - s->zs.avail_out;
    if (g_in) M32(strm + 0x00u) = g_in + used_in;
    M32(strm + 0x04u) = s->zs.avail_in;
    M32(strm + 0x08u) = (uint32_t)s->zs.total_in;
    if (g_out) M32(strm + 0x0Cu) = g_out + used_out;
    M32(strm + 0x10u) = s->zs.avail_out;
    M32(strm + 0x14u) = (uint32_t)s->zs.total_out;
    M32(strm + 0x2Cu) = (uint32_t)s->zs.data_type;
    M32(strm + 0x30u) = (uint32_t)s->zs.adler;
    RETC((uint32_t)rc);
}

/* deflateEnd(z_stream *strm) */
void f_91C670(CPU *c) {
    uint32_t strm = ARG(0);
    HostZSlot *s = zslot_get(strm, 1);
    if (!s) RETC((uint32_t)Z_STREAM_ERROR);
    int rc = deflateEnd(&s->zs);
    M32(strm + 0x1Cu) = 0;
    pthread_mutex_lock(&g_zlock);
    s->used = 0;
    pthread_mutex_unlock(&g_zlock);
    RETC((uint32_t)rc);
}

/* Static MSVC CRT memset / memcpy / memmove (1,260+ direct call sites in TESV.exe) */
void f_F52240(CPU *c) {
    uint32_t dst = ARG(0), val = ARG(1), n = ARG(2);
    if (n) memset(MEM + dst, (int)(val & 0xFFu), n);
    RETC(dst);
}

void f_F52E30(CPU *c) {
    uint32_t dst = ARG(0), src = ARG(1), n = ARG(2);
    if (n) memmove(MEM + dst, MEM + src, n);
    RETC(dst);
}

void f_F537F0(CPU *c) {
    uint32_t dst = ARG(0), src = ARG(1), n = ARG(2);
    if (n) memmove(MEM + dst, MEM + src, n);
    RETC(dst);
}
#endif
