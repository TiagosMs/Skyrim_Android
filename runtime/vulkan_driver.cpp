/* Custom Adreno / Mesa Turnip Vulkan driver loader for Android via libadrenotools.
 * Probes the loaded driver before handing vkGetInstanceProcAddr to DXVK and falls
 * back automatically to system libvulkan.so if the custom driver cannot initialize. */
#include "rt.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __ANDROID__
#include <dlfcn.h>
#include <string>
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
} // namespace

extern "C" void rt_init_vulkan_driver(const char *save_dir) {
    const char *turbo = getenv("SKYRIM_ADRENO_TURBO");
    if (turbo && atoi(turbo) != 0) {
        adrenotools_set_turbo(true);
        usleep(15000);
        int cur = read_sysfs_int("/sys/class/kgsl/kgsl-3d0/clock_mhz");
        int minc = read_sysfs_int("/sys/class/kgsl/kgsl-3d0/min_clock_mhz");
        int maxc = read_sysfs_int("/sys/class/kgsl/kgsl-3d0/max_clock_mhz");
        if (cur > 0 && minc > 0 && cur <= minc + 20) {
            /* On some Snapdragon kernels (e.g. MANGMI Pocket_Max SD865), KGSL_PROP_PWRCTRL=0
             * disables devfreq while stuck at idle min clock (305 MHz) instead of boosting! */
            adrenotools_set_turbo(false);
            LOG("vulkan: Adreno turbo froze GPU at %d MHz (min=%d max=%d) — reverted to dynamic KGSL scaling",
                cur, minc, maxc);
        } else {
            atexit(restore_turbo_on_exit);
            LOG("vulkan: Adreno GPU turbo mode enabled (%d MHz / max %d MHz)", cur, maxc);
        }
    } else {
        /* Always clear any sticky kernel-wide KGSL_PROP_PWRCTRL=0 state left by prior runs. */
        adrenotools_set_turbo(false);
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
