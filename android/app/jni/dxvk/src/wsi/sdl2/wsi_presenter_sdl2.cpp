#include "../wsi_presenter.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#ifdef __ANDROID__
#include <SDL2/SDL_syswm.h>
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

  VkResult createSurface(
          HWND                hWindow,
    const Rc<vk::InstanceFn>& vki,
          VkSurfaceKHR*       pSurface) {
#ifdef __ANDROID__
    void* nativeWin = nullptr;
    NativeSurface ns;
    if (nativeSurface(hWindow, &ns)) {
      nativeWin = ns.window;
    } else {
      SDL_Window* window = fromHwnd(hWindow);
      SDL_SysWMinfo wmInfo;
      SDL_VERSION(&wmInfo.version);
      if (window && SDL_GetWindowWMInfo(window, &wmInfo))
        nativeWin = wmInfo.info.android.window;
    }
    if (!nativeWin)
      return VK_ERROR_SURFACE_LOST_KHR;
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