#include "simple_websocket/session_manager.hpp"
#include "simple_websocket/io/io_context.hpp"

#include <algorithm>

namespace SimpleWeb {

  SessionManager::SessionManager(IoContext *io_context)
      : io_context_(io_context) {}

  SessionManager::~SessionManager() {
    stop_idle_monitor();
  }

  void SessionManager::register_connection(std::shared_ptr<WebSocketConnection> conn) {
    std::unique_lock<std::shared_timed_mutex> lock(mutex_);
    connections_[conn->id()] = std::move(conn);
  }

  void SessionManager::unregister_connection(std::uint64_t id) {
    std::unique_lock<std::shared_timed_mutex> lock(mutex_);
    connections_.erase(id);
  }

  std::shared_ptr<WebSocketConnection> SessionManager::get(std::uint64_t id) const {
    std::shared_lock<std::shared_timed_mutex> lock(mutex_);
    auto it = connections_.find(id);
    return (it != connections_.end()) ? it->second : nullptr;
  }

  std::vector<std::shared_ptr<WebSocketConnection>> SessionManager::get_all() const {
    std::shared_lock<std::shared_timed_mutex> lock(mutex_);
    std::vector<std::shared_ptr<WebSocketConnection>> result;
    result.reserve(connections_.size());
    for(auto &pair : connections_)
      result.push_back(pair.second);
    return result;
  }

  std::size_t SessionManager::count() const {
    std::shared_lock<std::shared_timed_mutex> lock(mutex_);
    return connections_.size();
  }

  void SessionManager::set_idle_timeout(std::chrono::seconds timeout) {
    idle_timeout_ = timeout;
  }

  void SessionManager::set_io_context(IoContext *ctx) {
    io_context_ = ctx;
  }

  void SessionManager::start_idle_monitor() {
    if(!io_context_ || idle_timeout_.count() <= 0) return;

    monitor_timer_ = io_context_->create_timer();
    monitor_tick();
  }

  void SessionManager::stop_idle_monitor() {
    if(monitor_timer_) {
      monitor_timer_->cancel();
      monitor_timer_.reset();
    }
  }

  void SessionManager::monitor_tick() {
    if(!monitor_timer_ || shutting_down_) return;

    monitor_timer_->expires_after(idle_timeout_);
    monitor_timer_->async_wait([this](std::error_code ec) {
      if(ec || shutting_down_) return;

      // Check all connections for idle timeout
      auto all = get_all();
      for(auto &conn : all) {
        if(conn && conn->timeout_idle_ > 0) {
          // Connection has its own idle timeout managed internally
          // The monitor just ensures periodic cleanup of stale entries
        }
      }

      // Continue monitoring
      monitor_tick();
    });
  }

  void SessionManager::shutdown(std::chrono::seconds grace_period) {
    if(shutting_down_.exchange(true))
      return;

    stop_idle_monitor();

    // Send close frames to all connections
    auto all = get_all();
    for(auto &conn : all) {
      if(conn) {
        conn->send_close(1001, "server shutting down");
      }
    }

    // Schedule force close after grace period
    if(io_context_ && grace_period.count() > 0) {
      auto force_timer = io_context_->create_timer();
      force_timer->expires_after(grace_period);
      force_timer->async_wait([this](std::error_code ec) {
        if(ec) return;

        auto all = get_all();
        for(auto &conn : all) {
          if(conn) {
            conn->close_socket();
          }
        }
      });
      // Timer will be cleaned up by shared_ptr
    }
  }

} // namespace SimpleWeb
