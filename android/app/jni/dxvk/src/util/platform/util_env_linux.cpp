#include "util_env.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <unistd.h>
#include <limits.h>

namespace dxvk::env {

  std::string getExePath() {
#ifdef __ANDROID__
    if (const char* overrideName = std::getenv("DXVK_EXE_NAME")) {
      if (*overrideName)
        return std::string("/skyrim/") + overrideName;
    }
#endif
    std::array<char, PATH_MAX> exePath = {};

    ssize_t count = readlink("/proc/self/exe", exePath.data(), exePath.size());
    if (count < 0)
      return "";

    return std::string(exePath.begin(), exePath.begin() + count);
  }
  
  
  void setThreadName(const std::string& name) {
  }


  bool createDirectory(const std::string& path) {
    return std::filesystem::create_directories(path);
  }

}