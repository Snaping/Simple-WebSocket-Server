#include "simple_websocket/heartbeat.hpp"
#include "simple_websocket/io/io_context.hpp"
#include "simple_websocket/websocket_connection.hpp"

namespace SimpleWeb {

  Heartbeat::Heartbeat(WebSocketConnection &conn, IoContext &ctx, CloseCallback on_timeout)
      : conn_(conn), ctx_(ctx), on_timeout_(std::move(on_timeout)) {}

  Heartbeat::~Heartbeat() {
    stop();
  }

  void Heartbeat::set_interval(std::chrono::seconds interval) {
    interval_ = interval;
  }

  void Heartbeat::set_timeout(std::chrono::seconds timeout) {
    timeout_ = timeout;
  }

  void Heartbeat::start() {
    if(interval_.count() <= 0) return;
    running_ = true;
    schedule_next_ping();
  }

  void Heartbeat::stop() {
    running_ = false;
    if(ping_timer_) {
      ping_timer_->cancel();
      ping_timer_.reset();
    }
    if(pong_timeout_timer_) {
      pong_timeout_timer_->cancel();
      pong_timeout_timer_.reset();
    }
  }

  void Heartbeat::on_pong_received() {
    pong_received_ = true;
    if(pong_timeout_timer_) {
      pong_timeout_timer_->cancel();
      pong_timeout_timer_.reset();
    }
  }

  void Heartbeat::schedule_next_ping() {
    if(!running_ || interval_.count() <= 0) return;

    ping_timer_ = ctx_.create_timer();
    ping_timer_->expires_after(interval_);
    ping_timer_->async_wait([this](std::error_code ec) {
      if(!ec && running_) {
        send_ping();
      }
    });
  }

  void Heartbeat::send_ping() {
    pong_received_ = false;

    // Send ping through the connection
    conn_.send_ping([this](const std::error_code &ec) {
      if(ec || !running_) return;

      // Start pong timeout
      pong_timeout_timer_ = ctx_.create_timer();
      pong_timeout_timer_->expires_after(timeout_);
      pong_timeout_timer_->async_wait([this](std::error_code ec) {
        if(!ec && !pong_received_ && running_) {
          on_pong_timeout();
        }
      });
    });
  }

  void Heartbeat::on_pong_timeout() {
    running_ = false;
    if(on_timeout_) {
      on_timeout_();
    }
  }

} // namespace SimpleWeb
