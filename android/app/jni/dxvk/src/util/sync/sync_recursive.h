#pragma once

#include <atomic>
#include <cstdint>

#include "../com/com_include.h"
#include "../util_likely.h"

namespace dxvk::sync {

  /**
   * \brief Recursive spinlock
   * 
   * Implements a spinlock that can be acquired
   * by the same thread multiple times.
   * On AArch64, uses tpidr_el0 (1-cycle unique TLS pointer) and inline
   * fast paths to eliminate ~1.96B D3D9 LockDevice call/TLS transitions.
   */
  class RecursiveSpinlock {

  public:

#if defined(__aarch64__)
    inline void lock() {
      if (unlikely(!try_lock()))
        lock_slow();
    }

    inline void unlock() {
      if (likely(m_counter == 0))
        m_owner.store(0, std::memory_order_release);
      else
        m_counter -= 1;
    }

    inline bool try_lock() {
      uintptr_t threadId = currentThreadTag();
      uintptr_t expected = 0;

      if (likely(m_owner.compare_exchange_strong(
            expected, threadId, std::memory_order_acquire, std::memory_order_relaxed)))
        return true;

      if (likely(expected == threadId)) {
        m_counter += 1;
        return true;
      }

      return false;
    }
#else
    void lock();

    void unlock();

    bool try_lock();
#endif

  private:

#if defined(__aarch64__)
    static inline uintptr_t currentThreadTag() {
      uintptr_t v;
      __asm__("mrs %0, tpidr_el0" : "=r"(v));
      return v;
    }

    void lock_slow();

    std::atomic<uintptr_t> m_owner   = { 0u };
#else
    std::atomic<uint32_t>  m_owner   = { 0u };
#endif
    uint32_t               m_counter = { 0u };
    
  };

}
