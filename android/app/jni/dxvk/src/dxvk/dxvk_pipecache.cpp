#include "dxvk_pipecache.h"
#include "../util/log/log.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <vector>

namespace dxvk {

  static std::mutex g_pipeCacheLock;
  static DxvkPipelineCache* g_activePipeCache = nullptr;

  static std::string pipelineCacheFile() {
    const char* dir = std::getenv("SKYRIM_PIPELINE_CACHE_DIR");
    if (!dir || !*dir) dir = std::getenv("DXVK_STATE_CACHE_PATH");
    if (!dir || !*dir) return "";
    return std::string(dir) + "/vk_pipeline.cache";
  }

  DxvkPipelineCache::DxvkPipelineCache(
    const Rc<vk::DeviceFn>& vkd)
  : m_vkd(vkd) {
    std::vector<char> initialData;
#ifdef __ANDROID__
    std::string path = pipelineCacheFile();
    if (!path.empty()) {
      std::ifstream in(path, std::ios::binary | std::ios::ate);
      if (in.is_open()) {
        std::streamsize sz = in.tellg();
        if (sz > 0 && sz <= (64 << 20)) {
          initialData.resize(size_t(sz));
          in.seekg(0, std::ios::beg);
          if (!in.read(initialData.data(), sz))
            initialData.clear();
          else
            Logger::info(str::format("DXVK: Loaded VkPipelineCache (", sz / 1024, " KiB) from ", path));
        }
      }
    }
#endif
    VkPipelineCacheCreateInfo info;
    info.sType            = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.pNext            = nullptr;
    info.flags            = 0;
    info.initialDataSize  = initialData.size();
    info.pInitialData     = initialData.empty() ? nullptr : initialData.data();

    if (m_vkd->vkCreatePipelineCache(m_vkd->device(),
        &info, nullptr, &m_handle) != VK_SUCCESS) {
      info.initialDataSize = 0;
      info.pInitialData    = nullptr;
      if (m_vkd->vkCreatePipelineCache(m_vkd->device(),
          &info, nullptr, &m_handle) != VK_SUCCESS)
        throw DxvkError("DxvkPipelineCache: Failed to create cache");
    }

    std::lock_guard<std::mutex> lock(g_pipeCacheLock);
    g_activePipeCache = this;
  }


  void DxvkPipelineCache::saveToDisk() const {
#ifdef __ANDROID__
    std::lock_guard<std::mutex> lock(g_pipeCacheLock);
    std::string path = pipelineCacheFile();
    if (path.empty() || !m_handle) return;
    size_t sz = 0;
    if (m_vkd->vkGetPipelineCacheData(m_vkd->device(), m_handle, &sz, nullptr) != VK_SUCCESS || sz == 0 || sz > (64u << 20))
      return;
    std::vector<char> data(sz);
    if (m_vkd->vkGetPipelineCacheData(m_vkd->device(), m_handle, &sz, data.data()) != VK_SUCCESS || sz == 0)
      return;
    std::string tmp = path + ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (out.is_open() && out.write(data.data(), std::streamsize(sz))) {
      out.close();
      std::rename(tmp.c_str(), path.c_str());
      Logger::info(str::format("DXVK: Saved VkPipelineCache (", sz / 1024, " KiB) to ", path));
    }
#endif
  }


  DxvkPipelineCache::~DxvkPipelineCache() {
    saveToDisk();
    {
      std::lock_guard<std::mutex> lock(g_pipeCacheLock);
      if (g_activePipeCache == this)
        g_activePipeCache = nullptr;
    }
    m_vkd->vkDestroyPipelineCache(
      m_vkd->device(), m_handle, nullptr);
  }

}

extern "C" __attribute__((visibility("default"))) void dxvk_save_pipeline_cache(void) {
  dxvk::DxvkPipelineCache* cache = nullptr;
  {
    std::lock_guard<std::mutex> lock(dxvk::g_pipeCacheLock);
    cache = dxvk::g_activePipeCache;
  }
  if (cache)
    cache->saveToDisk();
}
