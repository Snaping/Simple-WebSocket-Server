#ifndef SIMPLE_WEBSOCKET_ENDPOINT_HPP
#define SIMPLE_WEBSOCKET_ENDPOINT_HPP

#include "simple_websocket/websocket_connection.hpp"
#include "simple_websocket/websocket_message.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <string>

namespace SimpleWeb {

  /// A WebSocket endpoint: maps a URL path pattern to a set of callbacks
  /// and tracks all active connections matching that pattern.
  class Endpoint {
  public:
    // Callbacks
    std::function<void(std::shared_ptr<WebSocketConnection>)> on_open;
    std::function<void(std::shared_ptr<WebSocketConnection>, std::shared_ptr<Message>)> on_message;
    std::function<void(std::shared_ptr<WebSocketConnection>, int, const std::string &)> on_close;
    std::function<void(std::shared_ptr<WebSocketConnection>, const std::error_code &)> on_error;

    /// Get all active connections for this endpoint.
    std::set<std::shared_ptr<WebSocketConnection>> get_connections() const {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      return connections_;
    }

    void insert_connection(std::shared_ptr<WebSocketConnection> conn) {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      connections_.insert(std::move(conn));
    }

    void erase_connection(std::shared_ptr<WebSocketConnection> conn) {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      connections_.erase(conn);
    }

  private:
    mutable std::mutex connections_mutex_;
    std::set<std::shared_ptr<WebSocketConnection>> connections_;
  };

  /// Regex wrapper that supports ordering for use as a map key.
  class regex_orderable : public std::regex {
  public:
    regex_orderable(const std::string &pattern) : std::regex(pattern), pattern_(pattern) {}

    bool operator<(const regex_orderable &other) const {
      return pattern_ < other.pattern_;
    }

    const std::string &get_pattern() const { return pattern_; }

  private:
    std::string pattern_;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_ENDPOINT_HPP
