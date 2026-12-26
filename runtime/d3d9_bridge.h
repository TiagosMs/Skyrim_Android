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
void *com_host(uint32_t guest);
uint32_t com_wrap(void *host, int iface);
void com_QueryInterface(CPU *c);
void com_AddRef(CPU *c);
void com_Release(CPU *c);
uint32_t d3d9_wrap(void *host, int iface);
int d3d9_iface_from_iid(const GUID &iid);

template <class T, class R, class... P, class... A>
static inline R bridge_call(T *self, R (STDMETHODCALLTYPE T::*m)(P...), A... a) {
    return (self->*m)(((P)(a))...);
}

extern int g_d3d_trace, g_bisect;
bool d3d_skip_draw(void);
void d3d_trace(CPU *c, const char *name, int nargs);

/* Per-device shadow state cache: skips redundant Skyrim Set* COM/DXVK calls in ~3 ns. */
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
    uint32_t ptr_valid = 0; /* bit 0=ib, 1=vdecl, 2=vs, 3=ps */
    void *ib = nullptr;
    void *vdecl = nullptr;
    void *vs = nullptr;
    void *ps = nullptr;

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
            ptr_valid = 0;
            local_gen = g;
        }
        return true;
    }
};
extern D3D9StateCache g_d3d9_sc;

extern "C" {
void *platform_window(void);
void platform_present_hook(void);
void rt_adpf_report_frame(int target_fps);
}
