#ifndef SIMPLE_WEBSOCKET_HEARTBEAT_HPP
#define SIMPLE_WEBSOCKET_HEARTBEAT_HPP

#include "simple_websocket/io/io_timer.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

namespace SimpleWeb {

  class WebSocketConnection;
  class IoContext;

  /// Manages periodic ping-pong heartbeat for a WebSocket connection.
  ///
  /// When enabled (interval > 0), periodically sends ping frames and monitors
  /// for pong responses. If no pong is received within the timeout, the
  /// connection is closed.
  ///
  /// Default: disabled (interval = 0).
  class Heartbeat {
  public:
    using CloseCallback = std::function<void()>;

    Heartbeat(WebSocketConnection &conn, IoContext &ctx, CloseCallback on_timeout);
    ~Heartbeat();

    /// Set the ping interval. 0 = disabled (default).
    void set_interval(std::chrono::seconds interval);

    /// Set the pong timeout. Default: 5 seconds.
    void set_timeout(std::chrono::seconds timeout);

    /// Start the heartbeat timer (if interval > 0).
    void start();

    /// Stop the heartbeat timer.
    void stop();

    /// Call when a pong frame is received.
    void on_pong_received();

  private:
    WebSocketConnection &conn_;
    IoContext &ctx_;
    CloseCallback on_timeout_;

    std::unique_ptr<IoTimer> ping_timer_;
    std::unique_ptr<IoTimer> pong_timeout_timer_;
    std::chrono::seconds interval_{0};
    std::chrono::seconds timeout_{5};
    std::atomic<bool> pong_received_{true};
    std::atomic<bool> running_{false};

    void schedule_next_ping();
    void send_ping();
    void on_pong_timeout();
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_HEARTBEAT_HPP
