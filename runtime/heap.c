/* Guest heap (HeapAlloc/malloc) and VirtualAlloc region allocator.
 *
 * Heap: boundary-tag allocator with segregated free lists, living in
 * [GUEST_HEAP_BASE, GUEST_HEAP_END). Block layout (all guest memory):
 *   +0 prev block size | free bit (bit0 of +4)
 *   +4 this block size | flags
 *   +8 payload (16-byte aligned); free blocks store next/prev links here
 */
#include "rt.h"
#include <string.h>
#include <sys/mman.h>

#define HDR 8u
#define MINBLK 32u
#define NBINS 48
#define F_USED 1u
#define F_CACHED 2u
#define TC_MAX_CLASS 32  /* up to 512 bytes (32 * 16) */
#define TC_MAX_COUNT 24  /* max cached blocks per size class per thread */

static pthread_mutex_t g_heap_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_top = GUEST_HEAP_BASE + 8; /* first block header; payload 16-aligned */
static uint32_t g_last_block = 0;
static uint32_t g_bins[NBINS];
static uint64_t g_bin_mask;

/* Lock-free per-thread small-block slab cache: eliminates global g_heap_lock contention. */
typedef struct {
    uint32_t head[TC_MAX_CLASS + 1];
    uint8_t count[TC_MAX_CLASS + 1];
} ThreadHeapCache;
static __thread ThreadHeapCache t_hcache;

#define BSIZE(b) (M32((b) + 4) & ~15u)
#define BUSED(b) (M32((b) + 4) & F_USED)
#define BPREV(b) (M32(b))
#define NEXTF(b) M32((b) + 8)
#define PREVF(b) M32((b) + 12)

static int bin_of(uint32_t sz) {
    /* 16-byte classes up to 512, then logarithmic */
    if (sz <= 512) return (int)(sz >> 4);           /* 0..32 */
    int l = 31 - __builtin_clz(sz);                 /* 9.. */
    int b = 33 + (l - 9);
    return b < NBINS ? b : NBINS - 1;
}

static void unlink_free(uint32_t b) {
    uint32_t n = NEXTF(b), p = PREVF(b);
    if (p) NEXTF(p) = n;
    else {
        int k = bin_of(BSIZE(b));
        g_bins[k] = n;
        if (!n) g_bin_mask &= ~(1ull << k);
    }
    if (n) PREVF(n) = p;
}

static void link_free(uint32_t b) {
    int k = bin_of(BSIZE(b));
    NEXTF(b) = g_bins[k];
    PREVF(b) = 0;
    if (g_bins[k]) PREVF(g_bins[k]) = b;
    g_bins[k] = b;
    g_bin_mask |= (1ull << k);
}

static void set_block(uint32_t b, uint32_t size, int used) {
    M32(b + 4) = size | (used ? F_USED : 0);
    uint32_t nx = b + size;
    if (nx < g_top) M32(nx) = size;
}

uint32_t gmalloc(uint32_t n) {
    uint32_t need = (n + HDR + 15) & ~15u;
    if (need < MINBLK) need = MINBLK;
    if (n > 0x7FFFFFFF) return 0;
    if (need <= 512u) {
        uint32_t cls = need >> 4;
        uint32_t b = t_hcache.head[cls];
        if (__builtin_expect(b != 0, 1)) {
            t_hcache.head[cls] = NEXTF(b);
            t_hcache.count[cls]--;
            M32(b + 4) &= ~F_CACHED;
            return b + HDR;
        }
    }
    pthread_mutex_lock(&g_heap_lock);
    int k0 = bin_of(need);
    uint64_t avail = g_bin_mask & (~0ull << k0);
    while (avail) {
        int k = __builtin_ctzll(avail);
        avail &= avail - 1;
        for (uint32_t b = g_bins[k]; b; b = NEXTF(b)) {
            uint32_t sz = BSIZE(b);
            if (sz < need) continue;
            unlink_free(b);
            if (sz - need >= MINBLK) {
                set_block(b, need, 1);
                uint32_t r = b + need;
                M32(r) = need;
                set_block(r, sz - need, 0);
                if (g_last_block == b) g_last_block = r;
                link_free(r);
            } else {
                set_block(b, sz, 1);
            }
            pthread_mutex_unlock(&g_heap_lock);
            return b + HDR;
        }
    }
    if (g_top + need > GUEST_HEAP_END) {
        pthread_mutex_unlock(&g_heap_lock);
        LOG("guest heap exhausted (%u bytes requested)", n);
        return 0;
    }
    uint32_t b = g_top;
    M32(b) = g_last_block ? BSIZE(g_last_block) : 0;
    g_top += need;
    set_block(b, need, 1);
    g_last_block = b;
    pthread_mutex_unlock(&g_heap_lock);
    return b + HDR;
}

void gfree(uint32_t p) {
    if (!p) return;
    uint32_t b = p - HDR;
    uint32_t hdr = M32(b + 4);
    uint32_t sz0 = hdr & ~15u;
    if (__builtin_expect((hdr & (F_USED | F_CACHED)) == F_USED && sz0 <= 512u, 1)) {
        uint32_t cls = sz0 >> 4;
        if (t_hcache.count[cls] < TC_MAX_COUNT) {
            M32(b + 4) = hdr | F_CACHED;
            NEXTF(b) = t_hcache.head[cls];
            t_hcache.head[cls] = b;
            t_hcache.count[cls]++;
            return;
        }
    }
    if (hdr & F_CACHED) {
        LOG("double free of %08x (cached)", p);
        return;
    }
    pthread_mutex_lock(&g_heap_lock);
    if (!BUSED(b)) {
        pthread_mutex_unlock(&g_heap_lock);
        LOG("double free of %08x", p);
        return;
    }
    uint32_t sz = BSIZE(b);
    /* merge with next */
    uint32_t nx = b + sz;
    if (nx < g_top && !BUSED(nx)) {
        unlink_free(nx);
        if (g_last_block == nx) g_last_block = b;
        sz += BSIZE(nx);
    }
    /* merge with previous */
    if (b > GUEST_HEAP_BASE + 8 && BPREV(b)) {
        uint32_t pv = b - BPREV(b);
        if (!BUSED(pv)) {
            unlink_free(pv);
            if (g_last_block == b) g_last_block = pv;
            sz += BSIZE(pv);
            b = pv;
        }
    }
    if (b + sz == g_top) {
        /* give the tail back to the bump region */
        g_top = b;
        g_last_block = 0;
        if (b > GUEST_HEAP_BASE + 8 && BPREV(b)) g_last_block = b - BPREV(b);
        pthread_mutex_unlock(&g_heap_lock);
        return;
    }
    set_block(b, sz, 0);
    link_free(b);
    pthread_mutex_unlock(&g_heap_lock);
}

uint32_t gsize(uint32_t p) {
    return p ? BSIZE(p - HDR) - HDR : 0;
}

uint32_t grealloc(uint32_t p, uint32_t n) {
    if (!p) return gmalloc(n);
    uint32_t old = gsize(p);
    if (n <= old) return p;
    uint32_t q = gmalloc(n);
    if (!q) return 0;
    memcpy(MEM + q, MEM + p, old);
    gfree(p);
    return q;
}

uint32_t gstrdup(const char *s) {
    uint32_t n = (uint32_t)strlen(s) + 1;
    uint32_t p = gmalloc(n);
    memcpy(MEM + p, s, n);
    return p;
}

/* ---- VirtualAlloc: 64 KiB granularity, sorted region list (O(R) fit) ---- */
#define MAX_REGIONS 4096
static struct { uint32_t base, size; int freeing; } g_regions[MAX_REGIONS];
static int g_nregions;
static pthread_mutex_t g_va_lock = PTHREAD_MUTEX_INITIALIZER;

uint32_t gvalloc(uint32_t addr, uint32_t size) {
    size = (size + 0xFFFF) & ~0xFFFFu;
    pthread_mutex_lock(&g_va_lock);
    if (addr) {
        /* commit inside an existing reservation: already backed */
        for (int i = 0; i < g_nregions; i++)
            if (!g_regions[i].freeing && addr >= g_regions[i].base && addr < g_regions[i].base + g_regions[i].size) {
                pthread_mutex_unlock(&g_va_lock);
                return addr;
            }
    }
    uint32_t cand = GUEST_VA_BASE;
    int ins = 0;
    for (; ins < g_nregions; ins++) {
        if ((uint64_t)cand + size <= g_regions[ins].base) break;
        uint32_t e = g_regions[ins].base + g_regions[ins].size;
        if (cand < e) cand = e;
    }
    if ((uint64_t)cand + size > GUEST_VA_END || g_nregions == MAX_REGIONS) {
        pthread_mutex_unlock(&g_va_lock);
        return 0;
    }
    if (ins < g_nregions)
        memmove(&g_regions[ins + 1], &g_regions[ins], sizeof(g_regions[0]) * (size_t)(g_nregions - ins));
    g_regions[ins].base = cand;
    g_regions[ins].size = size;
    g_regions[ins].freeing = 0;
    g_nregions++;
    pthread_mutex_unlock(&g_va_lock);
    return cand; /* pages are zero: never touched, or dropped by gvfree */
}

void gvfree(uint32_t addr) {
    uint32_t sz = 0;
    pthread_mutex_lock(&g_va_lock);
    for (int i = 0; i < g_nregions; i++)
        if (g_regions[i].base == addr && !g_regions[i].freeing) {
            g_regions[i].freeing = 1;
            sz = g_regions[i].size;
            break;
        }
    pthread_mutex_unlock(&g_va_lock);
    if (!sz) return;
    /* Run madvise outside g_va_lock so TLB shootdowns don't serialize concurrent allocs */
    madvise(MEM + addr, sz, MADV_DONTNEED);
    pthread_mutex_lock(&g_va_lock);
    for (int i = 0; i < g_nregions; i++)
        if (g_regions[i].base == addr && g_regions[i].freeing) {
            if (i + 1 < g_nregions)
                memmove(&g_regions[i], &g_regions[i + 1], sizeof(g_regions[0]) * (size_t)(g_nregions - i - 1));
            g_nregions--;
            break;
        }
    pthread_mutex_unlock(&g_va_lock);
}
