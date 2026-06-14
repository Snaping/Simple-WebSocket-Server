#ifndef SIMPLE_WEBSOCKET_CONFIG_HPP
#define SIMPLE_WEBSOCKET_CONFIG_HPP

#include "simple_websocket/extensions.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace SimpleWeb {

  /// Configuration for WebSocketServer.
  struct ServerConfig {
    /// Port to listen on (default: 80 for WS, 443 for WSS).
    unsigned short port = 80;

    /// Address to bind to (default: all interfaces).
    std::string address = "0.0.0.0";

    /// Number of threads running the event loop.
    std::size_t thread_pool_size = 1;

    /// Timeout for individual I/O operations (seconds). 0 = no timeout.
    long timeout_request = 5;

    /// Idle timeout (seconds). Connection closed if idle for this duration. 0 = disabled.
    long timeout_idle = 0;

    /// Maximum incoming message size in bytes (default: 128 KB).
    std::size_t max_message_size = 128 * 1024;

    /// Allow SO_REUSEADDR on the listening socket.
    bool reuse_address = true;

    // ── Heartbeat (default: disabled) ────────────────────────────────────
    /// Interval between heartbeat pings. 0 = disabled.
    std::chrono::seconds heartbeat_interval{0};

    /// Time to wait for pong before closing. Default: 5s.
    std::chrono::seconds heartbeat_timeout{5};

    // ── Session management (default: disabled) ──────────────────────────
    /// Idle timeout managed by SessionManager. 0 = disabled.
    std::chrono::seconds session_idle_timeout{0};

    // ── Subprotocol negotiation ──────────────────────────────────────────
    /// Supported WebSocket subprotocols (in preference order).
    std::vector<std::string> supported_subprotocols;

    // ── Extensions ───────────────────────────────────────────────────────
    /// Supported WebSocket extensions.
    std::vector<std::shared_ptr<Extension>> supported_extensions;
  };

  /// Configuration for WebSocketClient.
  struct ClientConfig {
    /// Timeout for individual I/O operations (seconds). 0 = no timeout.
    long timeout_request = 0;

    /// Idle timeout (seconds). 0 = disabled.
    long timeout_idle = 0;

    /// Maximum incoming message size in bytes (default: 128 KB).
    std::size_t max_message_size = 128 * 1024;

    // ── Heartbeat (default: disabled) ────────────────────────────────────
    std::chrono::seconds heartbeat_interval{0};
    std::chrono::seconds heartbeat_timeout{5};

    // ── Additional headers ───────────────────────────────────────────────
    CaseInsensitiveMultimap header;

    // ── Subprotocol negotiation ──────────────────────────────────────────
    std::vector<std::string> requested_subprotocols;

    // ── Extensions ───────────────────────────────────────────────────────
    std::vector<std::shared_ptr<Extension>> requested_extensions;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_CONFIG_HPP
