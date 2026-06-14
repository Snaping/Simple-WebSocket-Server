#ifndef SIMPLE_WEBSOCKET_IO_TIMER_HPP
#define SIMPLE_WEBSOCKET_IO_TIMER_HPP

#include <chrono>
#include <functional>
#include <system_error>

namespace SimpleWeb {

  /// Abstract timer interface for timeout management.
  class IoTimer {
  public:
    virtual ~IoTimer() = default;

    /// Set the timer expiry relative to now.
    virtual void expires_after(std::chrono::steady_clock::duration expiry) = 0;

    /// Start an asynchronous wait. Callback receives error_code (cancelled = operation_aborted).
    virtual void async_wait(std::function<void(std::error_code)> callback) = 0;

    /// Cancel any outstanding asynchronous wait.
    virtual void cancel() = 0;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_IO_TIMER_HPP
