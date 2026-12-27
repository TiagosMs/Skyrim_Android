/* Custom Adreno / Mesa Turnip Vulkan driver loader for Android via libadrenotools.
 * Probes the loaded driver before handing vkGetInstanceProcAddr to DXVK and falls
 * back automatically to system libvulkan.so if the custom driver cannot initialize. */
#include "rt.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __ANDROID__
#include <dlfcn.h>
#include <pthread.h>
#include <string>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <adrenotools/driver.h>

extern "C" void dxvk_set_vulkan_loader(PFN_vkGetInstanceProcAddr fn);

namespace {
std::string ensure_trailing_slash(const char *p) {
    if (!p || !*p) return "";
    std::string s(p);
    if (s.back() != '/') s.push_back('/');
    return s;
}

bool probe_vulkan(PFN_vkGetInstanceProcAddr gipa, char *desc, size_t descsz) {
    if (!gipa) return false;
    auto pCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
    if (!pCreateInstance) return false;

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "SkyrimProbe";
    app.apiVersion = VK_MAKE_VERSION(1, 1, 0);

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;

    VkInstance inst = VK_NULL_HANDLE;
    VkResult res = pCreateInstance(&ci, nullptr, &inst);
    if (res != VK_SUCCESS || !inst) {
        LOG("vulkan probe: vkCreateInstance failed (%d)", (int)res);
        return false;
    }

    auto pDestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
    auto pEnumDevs = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
    auto pGetProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));

    bool ok = false;
    uint32_t count = 0;
    if (pEnumDevs && pGetProps && pEnumDevs(inst, &count, nullptr) == VK_SUCCESS && count > 0) {
        VkPhysicalDevice dev = VK_NULL_HANDLE;
        uint32_t one = 1;
        if (pEnumDevs(inst, &one, &dev) == VK_SUCCESS && dev != VK_NULL_HANDLE) {
            VkPhysicalDeviceProperties props{};
            pGetProps(dev, &props);
            uint32_t api = props.apiVersion;
            snprintf(desc, descsz, "%s · Vulkan %u.%u.%u",
                     props.deviceName,
                     VK_VERSION_MAJOR(api), VK_VERSION_MINOR(api), VK_VERSION_PATCH(api));
            ok = true;
        }
    } else {
        LOG("vulkan probe: vkEnumeratePhysicalDevices returned %u device(s)", count);
    }

    if (pDestroyInstance) pDestroyInstance(inst, nullptr);
    return ok;
}

void write_gpu_status(const char *save_dir, const char *mode, const char *detail) {
    if (!save_dir || !*save_dir) return;
    char path[1100];
    snprintf(path, sizeof path, "%s/last_gpu.txt", save_dir);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%s\n%s\n", mode, detail ? detail : "");
    fclose(f);
}
int read_sysfs_int(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int v = -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

void restore_turbo_on_exit(void) {
    adrenotools_set_turbo(false);
}

/* Android Performance Hint API (ADPF, API 31+) loaded dynamically via dlsym
 * so minSdk stays 28 while Snapdragon 865 / Android 12-14 PowerHAL receives
 * exact frame-duration hints (33.33 ms for 30 FPS) without freezing KGSL. */
struct APerformanceHintManager;
struct APerformanceHintSession;
using PFN_GetMgr       = APerformanceHintManager* (*)();
using PFN_CreateSess   = APerformanceHintSession* (*)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
using PFN_ReportActual = int (*)(APerformanceHintSession*, int64_t);
using PFN_UpdateTarget = int (*)(APerformanceHintSession*, int64_t);
using PFN_CloseSess    = void (*)(APerformanceHintSession*);

static APerformanceHintSession *g_adpf_sess = nullptr;
static PFN_ReportActual         g_adpf_report = nullptr;
static PFN_UpdateTarget         g_adpf_update = nullptr;
static int64_t                  g_adpf_target_ns = 0;
static int64_t                  g_adpf_last_present_ns = 0;
static bool                     g_adpf_tried = false;
static bool                     g_adpf_enabled = true;

static int64_t mono_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}
} // namespace

extern "C" void rt_adpf_report_frame(int target_fps) {
    if (!g_adpf_enabled) return;
    int64_t now = mono_ns();
    int64_t want_ns = (target_fps > 0 && target_fps <= 240)
        ? (1000000000LL / target_fps)
        : 8333333LL; /* unlocked FPS -> 120 Hz budget so ADPF boosts Prime + Big clocks */
    if (!g_adpf_tried) {
        g_adpf_tried = true;
        void *lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            auto pGetMgr = reinterpret_cast<PFN_GetMgr>(dlsym(lib, "APerformanceHint_getManager"));
            auto pCreate = reinterpret_cast<PFN_CreateSess>(dlsym(lib, "APerformanceHint_createSession"));
            g_adpf_report = reinterpret_cast<PFN_ReportActual>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
            g_adpf_update = reinterpret_cast<PFN_UpdateTarget>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
            if (pGetMgr && pCreate && g_adpf_report) {
                APerformanceHintManager *mgr = pGetMgr();
                if (mgr) {
                    int32_t tid = (int32_t)gettid();
                    g_adpf_sess = pCreate(mgr, &tid, 1, want_ns);
                    g_adpf_target_ns = want_ns;
                    if (g_adpf_sess)
                        LOG("adpf: PerformanceHint session active (tid=%d, target=%.2f ms)",
                            tid, (double)want_ns / 1e6);
                }
            }
        }
        g_adpf_last_present_ns = now;
        return;
    }
    if (g_adpf_sess && g_adpf_report) {
        if (want_ns != g_adpf_target_ns && g_adpf_update) {
            g_adpf_update(g_adpf_sess, want_ns);
            g_adpf_target_ns = want_ns;
        }
        int64_t dt = now - g_adpf_last_present_ns;
        if (dt > 1000000LL && dt < 250000000LL)
            g_adpf_report(g_adpf_sess, dt);
    }
    g_adpf_last_present_ns = now;
}

extern "C" void rt_init_vulkan_driver(const char *save_dir) {
    const char *turbo = getenv("SKYRIM_ADRENO_TURBO");
    g_adpf_enabled = (!turbo || atoi(turbo) != 0);
    const char *force_kgsl = getenv("SKYRIM_FORCE_KGSL_PWRCTRL");
    /* On Snapdragon 865 handheld kernels (e.g. MANGMI Pocket_Max), KGSL_PROP_PWRCTRL=0
     * momentarily pulses 800 MHz then disables msm-adreno-tz devfreq and freezes the GPU
     * permanently at 305 MHz (idle min clock). Always restore PWRCTRL=1 (dynamic scaling)
     * unless SKYRIM_FORCE_KGSL_PWRCTRL=1 is explicitly requested, and use ADPF instead. */
    if (force_kgsl && atoi(force_kgsl) != 0) {
        adrenotools_set_turbo(true);
        atexit(restore_turbo_on_exit);
        LOG("vulkan: forced KGSL_PROP_PWRCTRL=0");
    } else {
        adrenotools_set_turbo(false);
        int cur = read_sysfs_int("/sys/class/kgsl/kgsl-3d0/clock_mhz");
        int maxc = read_sysfs_int("/sys/class/kgsl/kgsl-3d0/max_clock_mhz");
        LOG("vulkan: KGSL dynamic scaling unlocked (cur=%d MHz, max=%d MHz, ADPF=%s)",
            cur, maxc, g_adpf_enabled ? "on" : "off");
    }

    const char *hook_env = getenv("SKYRIM_HOOK_LIB_DIR");
    const char *tmp_env  = getenv("SKYRIM_TMP_LIB_DIR");
    const char *drv_env  = getenv("SKYRIM_CUSTOM_DRIVER_DIR");
    const char *name_env = getenv("SKYRIM_CUSTOM_DRIVER_NAME");

    bool tried_custom = false;
    std::string fail_reason;

    if (drv_env && *drv_env && name_env && *name_env && hook_env && *hook_env) {
        tried_custom = true;
        std::string hook_dir = ensure_trailing_slash(hook_env);
        std::string drv_dir  = ensure_trailing_slash(drv_env);
        std::string tmp_dir  = ensure_trailing_slash(tmp_env);
        LOG("vulkan: loading custom driver '%s' from %s (hooks: %s)",
            name_env, drv_dir.c_str(), hook_dir.c_str());

        void *vk_handle = adrenotools_open_libvulkan(
            RTLD_NOW,
            ADRENOTOOLS_DRIVER_CUSTOM,
            tmp_dir.empty() ? nullptr : tmp_dir.c_str(),
            hook_dir.c_str(),
            drv_dir.c_str(),
            name_env,
            nullptr,
            nullptr);

        if (!vk_handle) {
            fail_reason = std::string("adrenotools_open_libvulkan falhou para ") + name_env;
            LOG("vulkan: %s", fail_reason.c_str());
        } else {
            auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vk_handle, "vkGetInstanceProcAddr"));
            char gpu_desc[256] = "";
            if (probe_vulkan(gipa, gpu_desc, sizeof gpu_desc)) {
                dxvk_set_vulkan_loader(gipa);
                LOG("vulkan: custom driver active -> %s", gpu_desc);
                write_gpu_status(save_dir, "custom", gpu_desc);
                return;
            }
            fail_reason = std::string("driver ") + name_env + " não inicializou GPU Vulkan";
            LOG("vulkan: %s — falling back to system driver", fail_reason.c_str());
        }
    }

    dxvk_set_vulkan_loader(nullptr);
    char sys_desc[256] = "Driver do sistema";
    void *sys_lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (sys_lib) {
        auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(sys_lib, "vkGetInstanceProcAddr"));
        probe_vulkan(gipa, sys_desc, sizeof sys_desc);
    }
    LOG("vulkan: using system driver -> %s", sys_desc);
    if (tried_custom) {
        std::string combined = std::string(sys_desc) + " (fallback: " + fail_reason + ")";
        write_gpu_status(save_dir, "fallback", combined.c_str());
    } else {
        write_gpu_status(save_dir, "system", sys_desc);
    }
}
#else
extern "C" void rt_init_vulkan_driver(const char *save_dir) {
    (void)save_dir;
}
#endif
