#include <atomic>
#include <thread>
#ifdef __ANDROID__
#include <time.h>
#endif

#include "thread.h"
#include "util_env.h"
#include "util_fps_limiter.h"
#include "util_string.h"

#include "./log/log.h"

static std::atomic<int> g_live_fps_override{-1};

extern "C" __attribute__((visibility("default"))) void dxvk_set_target_fps(int fps) {
  if (fps < 0) fps = 0;
  if (fps > 240) fps = 240;
  g_live_fps_override.store(fps, std::memory_order_release);
}

namespace dxvk {
  
  FpsLimiter::FpsLimiter() {
    std::string env = env::getEnvVar("DXVK_FRAME_RATE");

    if (!env.empty()) {
      try {
        setTargetFrameRate(std::stod(env));
        m_envOverride = true;
      } catch (const std::invalid_argument&) {
        // no-op
      }
    }
  }


  FpsLimiter::~FpsLimiter() {

  }


  void FpsLimiter::setTargetFrameRate(double frameRate) {
    std::lock_guard<dxvk::mutex> lock(m_mutex);

    if (!m_envOverride) {
      m_targetInterval = frameRate > 0.0
        ? NtTimerDuration(int64_t(double(NtTimerDuration::period::den) / frameRate))
        : NtTimerDuration::zero();

      if (isEnabled() && !m_initialized)
        initialize();
    }
  }


  void FpsLimiter::setDisplayRefreshRate(double refreshRate) {
    std::lock_guard<dxvk::mutex> lock(m_mutex);

    m_refreshInterval = refreshRate > 0.0
      ? NtTimerDuration(int64_t(double(NtTimerDuration::period::den) / refreshRate))
      : NtTimerDuration::zero();
  }


  void FpsLimiter::delay(bool vsyncEnabled) {
    std::lock_guard<dxvk::mutex> lock(m_mutex);

    int liveFps = g_live_fps_override.load(std::memory_order_acquire);
    if (liveFps >= 0 && liveFps != m_appliedLiveFps) {
      m_appliedLiveFps = liveFps;
      m_targetInterval = liveFps > 0
        ? NtTimerDuration(int64_t(double(NtTimerDuration::period::den) / double(liveFps)))
        : NtTimerDuration::zero();
      m_deviation = NtTimerDuration::zero();
      if (isEnabled() && !m_initialized)
        initialize();
    }

    if (!isEnabled())
      return;

    // If the swap chain is known to have vsync enabled and the
    // refresh rate is similar to the target frame rate, disable
    // the limiter so it does not screw up frame times (avoids 60->30 FIFO phase drift).
    if (vsyncEnabled
#ifndef __ANDROID__
     && !m_envOverride
#endif
     && m_refreshInterval * 100 > m_targetInterval * 97)
      return;

    auto t0 = m_lastFrame;
    auto t1 = dxvk::high_resolution_clock::now();

    auto frameTime = std::chrono::duration_cast<NtTimerDuration>(t1 - t0);

    if (frameTime * 100 > m_targetInterval * 103 - m_deviation * 100) {
      // If we have a slow frame, reset the deviation since we
      // do not want to compensate for low performance later on
      m_deviation = NtTimerDuration::zero();
    } else {
      // Don't call sleep if the amount of time to sleep is shorter
      // than the time the function calls are likely going to take
      NtTimerDuration sleepDuration = m_targetInterval - m_deviation - frameTime;
      t1 = sleep(t1, sleepDuration);

      // Compensate for any sleep inaccuracies in the next frame, and
      // limit cumulative deviation in order to avoid stutter in case we
      // have a number of slow frames immediately followed by a fast one.
      frameTime = std::chrono::duration_cast<NtTimerDuration>(t1 - t0);
      m_deviation += frameTime - m_targetInterval;
      m_deviation = std::max(-m_targetInterval / 16, std::min(m_deviation, m_targetInterval / 16));
    }

    m_lastFrame = t1;
  }


  FpsLimiter::TimePoint FpsLimiter::sleep(TimePoint t0, NtTimerDuration duration) {
    if (duration <= NtTimerDuration::zero())
      return t0;

    // On wine, we can rely on NtDelayExecution waiting for more or
    // less exactly the desired amount of time, and we want to avoid
    // spamming QueryPerformanceCounter for performance reasons.
    // On Windows, we busy-wait for the last couple of milliseconds
    // since sleeping is highly inaccurate and inconsistent.
    NtTimerDuration sleepThreshold = m_sleepThreshold;

#ifndef __ANDROID__
    if (m_sleepGranularity != NtTimerDuration::zero())
      sleepThreshold += duration / 6;
#endif

    NtTimerDuration remaining = duration;
    TimePoint t1 = t0;

    while (remaining > sleepThreshold) {
      NtTimerDuration sleepDuration = remaining - sleepThreshold;

      if (NtDelayExecution) {
        LARGE_INTEGER ticks;
        ticks.QuadPart = -sleepDuration.count();

        NtDelayExecution(FALSE, &ticks);
      } else {
#ifdef __ANDROID__
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        int64_t addNs = std::chrono::duration_cast<std::chrono::nanoseconds>(sleepDuration).count();
        int64_t totalNs = (int64_t)ts.tv_nsec + addNs;
        ts.tv_sec += totalNs / 1000000000LL;
        ts.tv_nsec = totalNs % 1000000000LL;
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
#else
        std::this_thread::sleep_for(sleepDuration);
#endif
      }

      t1 = dxvk::high_resolution_clock::now();
      remaining -= std::chrono::duration_cast<NtTimerDuration>(t1 - t0);
      t0 = t1;
    }

    // Busy-wait until we have slept long enough
    while (remaining > NtTimerDuration::zero()) {
#if defined(__aarch64__)
      __asm__ volatile("yield");
#endif
      t1 = dxvk::high_resolution_clock::now();
      remaining -= std::chrono::duration_cast<NtTimerDuration>(t1 - t0);
      t0 = t1;
    }

    return t1;
  }


  void FpsLimiter::initialize() {
#ifdef _WIN32
    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");

    if (ntdll) {
      NtDelayExecution = reinterpret_cast<NtDelayExecutionProc>(
        ::GetProcAddress(ntdll, "NtDelayExecution"));
      auto NtQueryTimerResolution = reinterpret_cast<NtQueryTimerResolutionProc>(
        ::GetProcAddress(ntdll, "NtQueryTimerResolution"));
      auto NtSetTimerResolution = reinterpret_cast<NtSetTimerResolutionProc>(
        ::GetProcAddress(ntdll, "NtSetTimerResolution"));

      ULONG min, max, cur;

      // Wine's implementation of these functions is a stub as of 6.10, which is fine
      // since it uses select() in NtDelayExecution. This is only relevant for Windows.
      if (NtQueryTimerResolution && !NtQueryTimerResolution(&min, &max, &cur)) {
        m_sleepGranularity = NtTimerDuration(cur);

        if (NtSetTimerResolution && !NtSetTimerResolution(max, TRUE, &cur)) {
          Logger::info(str::format("Setting timer interval to ", (double(max) / 10.0), " us"));
          m_sleepGranularity = NtTimerDuration(max);
        }
      }
    } else
#endif
    {
#ifdef __ANDROID__
      // Precision console frame pacer using TIMER_ABSTIME: sleep until 350 us before deadline,
      // then short ARM64 yield spin for +/-0.15 ms straight 30.0 FPS frametimes.
      m_sleepGranularity = NtTimerDuration(1000);
      m_sleepThreshold = NtTimerDuration(3500);
#else
      // Assume 1ms sleep granularity by default
      m_sleepGranularity = NtTimerDuration(10000);
      m_sleepThreshold = 4 * m_sleepGranularity;
#endif
    }

    m_lastFrame = dxvk::high_resolution_clock::now();
    m_initialized = true;
  }

}
