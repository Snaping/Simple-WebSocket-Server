#ifndef SIMPLE_WEBSOCKET_SESSION_MANAGER_HPP
#define SIMPLE_WEBSOCKET_SESSION_MANAGER_HPP

#include "simple_websocket/io/io_timer.hpp"
#include "simple_websocket/websocket_connection.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace SimpleWeb {

  class IoContext;

  /// Centralized registry for active WebSocket connections.
  ///
  /// Provides:
  /// - Connection registration/unregistration
  /// - Lookup by ID or enumeration of all connections
  /// - Optional idle connection monitoring (periodic timer scan)
  /// - Graceful shutdown (close frames + grace period + force close)
  class SessionManager {
  public:
    explicit SessionManager(IoContext *io_context = nullptr);
    ~SessionManager();

    /// Register a connection (called on connection_open).
    void register_connection(std::shared_ptr<WebSocketConnection> conn);

    /// Unregister a connection (called on connection_close/error).
    void unregister_connection(std::uint64_t id);

    /// Get a connection by ID.
    std::shared_ptr<WebSocketConnection> get(std::uint64_t id) const;

    /// Get all active connections.
    std::vector<std::shared_ptr<WebSocketConnection>> get_all() const;

    /// Get the number of active connections.
    std::size_t count() const;

    /// Set the idle timeout for the idle monitor. 0 = disabled (default).
    void set_idle_timeout(std::chrono::seconds timeout);

    /// Start the idle connection monitor (periodic scan).
    void start_idle_monitor();

    /// Stop the idle connection monitor.
    void stop_idle_monitor();

    /// Gracefully shut down all connections.
    /// Sends close frames, waits for grace_period, then force-closes remaining.
    void shutdown(std::chrono::seconds grace_period = std::chrono::seconds(5));

    /// Set the IoContext (needed for idle monitor timer).
    void set_io_context(IoContext *ctx);

  private:
    mutable std::shared_timed_mutex mutex_;
    std::unordered_map<std::uint64_t, std::shared_ptr<WebSocketConnection>> connections_;
    std::unique_ptr<IoTimer> monitor_timer_;
    std::chrono::seconds idle_timeout_{0};
    IoContext *io_context_ = nullptr;
    std::atomic<bool> shutting_down_{false};

    void monitor_tick();
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_SESSION_MANAGER_HPP
