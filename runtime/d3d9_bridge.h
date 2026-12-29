// Shared declarations for the guest<->host Direct3D 9 bridge (C++ side).
#pragma once
#include <d3d9.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <pthread.h>

extern "C" {
#include "rt.h"
}
#include "d3d9_ifaces.h"

// Guest COM objects: { vtable, host id }, vtables are arrays of thunks.
void com_register_iface(int iface, const char *name, const ShimFn *fns, int n);
constexpr uint32_t COM_OBJ_CHUNK_BITS = 12;
constexpr uint32_t COM_OBJ_CHUNK_SIZE = 1u << COM_OBJ_CHUNK_BITS;
constexpr uint32_t COM_OBJ_MAX_CHUNKS = 128;
extern std::atomic<std::atomic<void *> *> g_com_obj_chunks[COM_OBJ_MAX_CHUNKS];

/* Inlined lock-free O(1) COM handle lookup (was #6 CPU hotspot across 10M+ D3D9 calls). */
static inline void *com_host(uint32_t g) {
    if (!g) return nullptr;
    uint32_t id = M32(g + 4);
    uint32_t ci = id >> COM_OBJ_CHUNK_BITS;
    if (__builtin_expect(ci >= COM_OBJ_MAX_CHUNKS, 0)) rt_fatal("bad guest COM object %08x", g);
    auto *chunk = g_com_obj_chunks[ci].load(std::memory_order_acquire);
    if (__builtin_expect(!chunk, 0)) rt_fatal("bad guest COM object %08x", g);
    return chunk[id & (COM_OBJ_CHUNK_SIZE - 1)].load(std::memory_order_relaxed);
}
uint32_t com_wrap(void *host, int iface);
void com_QueryInterface(CPU *c);
void com_AddRef(CPU *c);
void com_Release(CPU *c);
uint32_t d3d9_wrap(void *host, int iface);
void d3d9_register_buf_size(uint32_t g, uint32_t size);
int d3d9_iface_from_iid(const GUID &iid);

template <class T, class R, class... P, class... A>
static inline R bridge_call(T *self, R (STDMETHODCALLTYPE T::*m)(P...), A... a) {
    return (self->*m)(((P)(a))...);
}

extern int g_d3d_trace, g_bisect;
bool d3d_skip_draw(void);
void d3d_trace(CPU *c, const char *name, int nargs);

/* Per-device shadow state cache: skips redundant Skyrim Set* & shader constant COM/DXVK calls in ~3 ns. */
struct D3D9StateCache {
    std::atomic<uint32_t> gen{1};
    std::atomic<bool> recording{false};
    std::atomic<bool> has_owner{false};
    pthread_t owner{};
    IDirect3DDevice9 *dev = nullptr;
    uint32_t local_gen = 0;
    uint32_t rs_valid[8]{};
    DWORD rs_val[256]{};
    uint32_t samp_valid[16]{};
    DWORD samp_val[16][16]{};
    uint32_t tex_valid = 0;
    void *tex_val[16]{};
    uint32_t stream_valid = 0;
    struct { void *vb; UINT off; UINT stride; } stream_val[16]{};
    uint32_t stream_freq_valid = 0;
    UINT stream_freq_val[16]{};
    uint32_t tss_valid[8]{};
    DWORD tss_val[8][32]{};
    bool vp_valid = false;
    D3DVIEWPORT9 vp_val{};
    bool sc_valid = false;
    RECT sc_val{};
    uint32_t ptr_valid = 0; /* bit 0=ib, 1=vdecl, 2=vs, 3=ps */
    void *ib = nullptr;
    void *vdecl = nullptr;
    void *vs = nullptr;
    void *ps = nullptr;
    /* Shader float/int/bool constant shadow cache: avoids redundant DXVK buffer & descriptor churn. */
    uint32_t vs_cf_valid[8]{};
    alignas(16) uint32_t vs_cf[256][4]{};
    uint32_t ps_cf_valid[7]{};
    alignas(16) uint32_t ps_cf[224][4]{};
    uint32_t vs_ci_valid = 0;
    alignas(16) uint32_t vs_ci[16][4]{};
    uint32_t ps_ci_valid = 0;
    alignas(16) uint32_t ps_ci[16][4]{};
    uint32_t vs_cb_valid = 0;
    uint32_t vs_cb_val = 0;
    uint32_t ps_cb_valid = 0;
    uint32_t ps_cb_val = 0;

    inline void invalidate() { gen.fetch_add(1, std::memory_order_release); }
    inline void bind_owner(IDirect3DDevice9 *d) {
        dev = d;
        owner = pthread_self();
        has_owner.store(true, std::memory_order_release);
        invalidate();
    }
    inline bool begin_owner_check(IDirect3DDevice9 *self) {
        if (__builtin_expect(g_d3d_trace || recording.load(std::memory_order_relaxed), 0))
            return false;
        if (__builtin_expect(!has_owner.load(std::memory_order_acquire) || self != dev ||
                             !pthread_equal(pthread_self(), owner), 0)) {
            invalidate();
            return false;
        }
        uint32_t g = gen.load(std::memory_order_acquire);
        if (__builtin_expect(g != local_gen, 0)) {
            memset(rs_valid, 0, sizeof rs_valid);
            memset(samp_valid, 0, sizeof samp_valid);
            tex_valid = 0;
            stream_valid = 0;
            stream_freq_valid = 0;
            memset(tss_valid, 0, sizeof tss_valid);
            vp_valid = false;
            sc_valid = false;
            ptr_valid = 0;
            memset(vs_cf_valid, 0, sizeof vs_cf_valid);
            memset(ps_cf_valid, 0, sizeof ps_cf_valid);
            vs_ci_valid = 0;
            ps_ci_valid = 0;
            vs_cb_valid = 0;
            ps_cb_valid = 0;
            local_gen = g;
        }
        return true;
    }

    static inline bool cb_range_same(uint32_t valid, uint32_t vals, uint32_t start, uint32_t count, const BOOL *src) {
        uint32_t mask = ((1u << count) - 1u) << start;
        if ((valid & mask) != mask) return false;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t bit = 1u << (start + i);
            if (((vals & bit) != 0) != (src[i] != 0)) return false;
        }
        return true;
    }

    static inline void cb_range_store(uint32_t &valid, uint32_t &vals, uint32_t start, uint32_t count, const BOOL *src) {
        for (uint32_t i = 0; i < count; i++) {
            uint32_t bit = 1u << (start + i);
            valid |= bit;
            if (src[i]) vals |= bit; else vals &= ~bit;
        }
    }

    static inline bool cf_range_same(const uint32_t *valid, const uint32_t (*vals)[4],
                                     uint32_t start, uint32_t count, const void *src) {
        for (uint32_t i = 0; i < count; i++) {
            uint32_t r = start + i;
            if (!(valid[r >> 5] & (1u << (r & 31)))) return false;
        }
        return memcmp(&vals[start][0], src, (size_t)count * 16) == 0;
    }

    static inline void cf_range_store(uint32_t *valid, uint32_t (*vals)[4],
                                      uint32_t start, uint32_t count, const void *src) {
        memcpy(&vals[start][0], src, (size_t)count * 16);
        for (uint32_t i = 0; i < count; i++) {
            uint32_t r = start + i;
            valid[r >> 5] |= (1u << (r & 31));
        }
    }
};
extern D3D9StateCache g_d3d9_sc;

extern "C" {
void *platform_window(void);
void platform_present_hook(void);
void rt_adpf_report_frame(int target_fps);
}
