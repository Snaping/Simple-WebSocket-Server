#ifndef SIMPLE_WEBSOCKET_SCOPE_RUNNER_HPP
#define SIMPLE_WEBSOCKET_SCOPE_RUNNER_HPP

#include <atomic>
#include <memory>

namespace SimpleWeb {

  /// Makes it possible to cancel handlers without stopping the I/O event loop.
  /// Uses a read-write lock pattern: continue_lock() acquires a shared lock,
  /// stop() blocks until all shared locks are released then prevents future locks.
  class ScopeRunner {
    std::atomic<long> count;

  public:
    class SharedLock {
      friend class ScopeRunner;
      std::atomic<long> &count;
      SharedLock(std::atomic<long> &count) noexcept : count(count) {}
      SharedLock &operator=(const SharedLock &) = delete;
      SharedLock(const SharedLock &) = delete;

    public:
      ~SharedLock() noexcept {
        count.fetch_sub(1);
      }
    };

    ScopeRunner() noexcept : count(0) {}

    /// Returns nullptr if scope should be exited, or a shared lock otherwise.
    std::unique_ptr<SharedLock> continue_lock() noexcept {
      long expected = count;
      while(expected >= 0 && !count.compare_exchange_weak(expected, expected + 1)) {
#ifdef __SSE2__
        _mm_pause();
#elif defined(_MSC_VER) && _MSC_VER >= 1800 && (defined(_M_X64) || defined(_M_IX86))
        _mm_pause();
#endif
      }

      if(expected < 0)
        return nullptr;
      else
        return std::unique_ptr<SharedLock>(new SharedLock(count));
    }

    /// Blocks until all shared locks are released, then prevents future shared locks.
    void stop() noexcept {
      long expected = 0;
      while(!count.compare_exchange_weak(expected, -1)) {
        if(expected < 0)
          return;
        expected = 0;
#ifdef __SSE2__
        _mm_pause();
#elif defined(_MSC_VER) && _MSC_VER >= 1800 && (defined(_M_X64) || defined(_M_IX86))
        _mm_pause();
#endif
      }
    }
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_SCOPE_RUNNER_HPP
