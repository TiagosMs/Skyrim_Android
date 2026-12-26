#include "../wsi_presenter.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#ifdef __ANDROID__
#include <SDL2/SDL_syswm.h>
#include <cstdlib>
#include <dlfcn.h>
#endif

#include <wsi/native_wsi.h>

#include "wsi_native_surface.h"

#ifdef __ANDROID__
// VK_KHR_android_surface by hand: the NDK's vulkan_android.h is newer than
// dxvk's Vulkan headers.
namespace {
  struct AndroidSurfaceCreateInfo {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           window;
  };
  typedef VkResult (VKAPI_PTR *PFN_CreateAndroidSurface)(
    VkInstance, const AndroidSurfaceCreateInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);
}
#endif

namespace dxvk::wsi {

#ifdef __ANDROID__
  void* getNativeWindow(HWND hWindow) {
    NativeSurface ns;
    if (nativeSurface(hWindow, &ns))
      return ns.window;
    SDL_Window* window = fromHwnd(hWindow);
    SDL_SysWMinfo wmInfo;
    SDL_VERSION(&wmInfo.version);
    if (window && SDL_GetWindowWMInfo(window, &wmInfo))
      return wmInfo.info.android.window;
    return nullptr;
  }
#endif

  VkResult createSurface(
          HWND                hWindow,
    const Rc<vk::InstanceFn>& vki,
          VkSurfaceKHR*       pSurface) {
#ifdef __ANDROID__
    NativeSurface ns;
    bool isCustomSurface = nativeSurface(hWindow, &ns);
    void* nativeWin = isCustomSurface ? ns.window : getNativeWindow(hWindow);
    if (!nativeWin)
      return VK_ERROR_SURFACE_LOST_KHR;

    // Re-apply HWC hardware-upscale buffer geometry and SurfaceFlinger frame rate
    // whenever a new ANativeWindow is created (including after Android sleep/resume).
    if (!isCustomSurface) {
      if (const char* hw = std::getenv("SKY_HWC_W")) {
        if (const char* hh = std::getenv("SKY_HWC_H")) {
          int iw = std::atoi(hw), ih = std::atoi(hh);
          if (iw >= 320 && ih >= 240) {
            using PFN_SetGeom = int32_t (*)(void*, int32_t, int32_t, int32_t);
            static PFN_SetGeom pSetGeom =
                reinterpret_cast<PFN_SetGeom>(dlsym(RTLD_DEFAULT, "ANativeWindow_setBuffersGeometry"));
            if (pSetGeom)
              pSetGeom(nativeWin, iw, ih, 0);
          }
        }
      }
      if (const char* fr = std::getenv("DXVK_FRAME_RATE")) {
        int fps = std::atoi(fr);
        if (fps > 0 && fps <= 144) {
          using PFN_SetFrameRate = int32_t (*)(void*, float, int8_t);
          static PFN_SetFrameRate pSetFrameRate =
              reinterpret_cast<PFN_SetFrameRate>(dlsym(RTLD_DEFAULT, "ANativeWindow_setFrameRate"));
          if (pSetFrameRate)
            pSetFrameRate(nativeWin, float(fps), 1);
        }
      }
    }

    auto create = reinterpret_cast<PFN_CreateAndroidSurface>(
      vki->sym("vkCreateAndroidSurfaceKHR"));
    if (!create)
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    AndroidSurfaceCreateInfo info = { VkStructureType(1000008000), nullptr, 0, nativeWin };
    return create(vki->instance(), &info, nullptr, pSurface);
#else
    SDL_Window* window = fromHwnd(hWindow);

    return SDL_Vulkan_CreateSurface(window, vki->instance(), pSurface)
         ? VK_SUCCESS
         : VK_ERROR_OUT_OF_HOST_MEMORY;
#endif
  }

}