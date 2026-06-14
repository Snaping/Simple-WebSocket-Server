#include "simple_websocket/websocket_connection.hpp"
#include "simple_websocket/frame_codec.hpp"
#include "simple_websocket/heartbeat.hpp"
#include "simple_websocket/io/io_context.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <sstream>

namespace SimpleWeb {

  std::atomic<std::uint64_t> WebSocketConnection::next_id_{1};

  WebSocketConnection::WebSocketConnection(std::shared_ptr<IoSocket> socket,
                                           std::shared_ptr<ScopeRunner> handler_runner,
                                           IoContext *io_context,
                                           long timeout_idle,
                                           long timeout_request,
                                           std::size_t max_message_size,
                                           bool is_client)
      : socket_(std::move(socket)),
        handler_runner_(std::move(handler_runner)),
        io_context_(io_context),
        max_message_size_(max_message_size),
        is_client_(is_client),
        id_(next_id_.fetch_add(1)),
        timeout_idle_(timeout_idle),
        timeout_request_(timeout_request) {}

  std::string WebSocketConnection::remote_address() const {
    return socket_ ? socket_->remote_address() : std::string();
  }

  unsigned short WebSocketConnection::remote_port() const {
    return socket_ ? socket_->remote_port() : 0;
  }

  void WebSocketConnection::send(std::shared_ptr<SendStream> stream,
                                  std::function<void(const std::error_code &)> callback,
                                  unsigned char fin_rsv_opcode) {
    if(closed_) {
      if(callback)
        callback(std::make_error_code(std::errc::not_connected));
      return;
    }

    cancel_timeout();
    set_timeout();

    auto data_str = stream->str();
    bool mask = is_client_;

    // Apply extensions to outgoing frame
    unsigned char modified_fin_rsv = fin_rsv_opcode;
    std::vector<unsigned char> payload(data_str.begin(), data_str.end());
    for(auto &ext : active_extensions) {
      if(ext && ext->is_active())
        ext->process_outgoing(modified_fin_rsv, payload);
    }

    bool fin = (modified_fin_rsv & 0x80) != 0;
    unsigned char opcode = modified_fin_rsv & 0x0F;
    unsigned char rsv = modified_fin_rsv & 0x70;

    auto frame = FrameCodec::encode(fin, opcode, mask,
                                     reinterpret_cast<const char *>(payload.data()),
                                     payload.size(), rsv);

    auto self = shared_from_this();
    socket_->post([self, frame = std::move(frame), callback]() {
      self->send_queue_.push_back({std::move(frame), std::move(callback)});
      if(self->send_queue_.size() == 1) {
        self->send_from_queue();
      }
    });
  }

  void WebSocketConnection::send_from_queue() {
    auto self = shared_from_this();
    auto it = send_queue_.begin();

    socket_->async_write(
        reinterpret_cast<const char *>(it->frame.data()),
        it->frame.size(),
        socket_->wrap([self](std::error_code ec) {
          auto lock = self->handler_runner_->continue_lock();
          if(!lock) return;

          auto send_queued = self->send_queue_.begin();
          if(send_queued->callback)
            send_queued->callback(ec);

          if(!ec) {
            self->send_queue_.erase(send_queued);
            if(!self->send_queue_.empty())
              self->send_from_queue();
          }
          else {
            self->send_queue_.clear();
          }
        }));
  }

  void WebSocketConnection::send_close(int status, const std::string &reason,
                                        std::function<void(const std::error_code &)> callback) {
    if(closed_.exchange(true))
      return;

    // Build close frame payload: 2-byte status + reason
    std::string payload;
    payload.push_back(static_cast<char>((status >> 8) & 0xFF));
    payload.push_back(static_cast<char>(status & 0xFF));
    payload += reason;

    auto frame = FrameCodec::encode(true, opcode::close, is_client_,
                                     payload.data(), payload.size());

    auto self = shared_from_this();
    socket_->post([self, frame = std::move(frame), callback]() {
      self->send_queue_.push_back({std::move(frame), std::move(callback)});
      if(self->send_queue_.size() == 1) {
        self->send_from_queue();
      }
    });
  }

  void WebSocketConnection::send_ping(std::function<void(const std::error_code &)> callback) {
    auto frame = FrameCodec::encode(true, opcode::ping, is_client_, nullptr, 0);
    auto self = shared_from_this();
    socket_->post([self, frame = std::move(frame), callback]() {
      self->send_queue_.push_back({std::move(frame), std::move(callback)});
      if(self->send_queue_.size() == 1) {
        self->send_from_queue();
      }
    });
  }

  void WebSocketConnection::send_pong(const std::string &payload,
                                       std::function<void(const std::error_code &)> callback) {
    auto frame = FrameCodec::encode(true, opcode::pong, is_client_,
                                     payload.data(), payload.size());
    auto self = shared_from_this();
    socket_->post([self, frame = std::move(frame), callback]() {
      self->send_queue_.push_back({std::move(frame), std::move(callback)});
      if(self->send_queue_.size() == 1) {
        self->send_from_queue();
      }
    });
  }

  void WebSocketConnection::read_message() {
    auto self = shared_from_this();
    cancel_timeout();
    set_timeout(timeout_request_);

    // Read 2 bytes (frame header)
    // First check if we have leftover data from handshake or previous read
    read_buffer_.resize(2);

    if(!leftover_.empty()) {
      if(leftover_.size() >= 2) {
        std::memcpy(read_buffer_.data(), leftover_.data(), 2);
        leftover_.erase(leftover_.begin(), leftover_.begin() + 2);
        // Process the header immediately without async read
        io_context_->post([self]() {
          self->process_frame_header();
        });
        return;
      }
      // Copy what we have and read the rest
      std::memcpy(read_buffer_.data(), leftover_.data(), leftover_.size());
      std::size_t already = leftover_.size();
      leftover_.clear();
      socket_->async_read(read_buffer_.data() + already, 2 - already,
                           [self](std::error_code ec) {
        if(ec) {
          if(self->on_error) self->on_error(self, ec);
          return;
        }
        self->process_frame_header();
      });
      return;
    }

    socket_->async_read(read_buffer_.data(), 2,
                         [self](std::error_code ec) {
      if(ec) {
        if(self->on_error) self->on_error(self, ec);
        return;
      }
      self->process_frame_header();
    });
  }

  void WebSocketConnection::process_frame_header() {
    auto self = shared_from_this();
    auto lock = handler_runner_->continue_lock();
    if(!lock) return;

    cancel_timeout();
    set_timeout();

    unsigned char *data = reinterpret_cast<unsigned char *>(read_buffer_.data());

    FrameHeader frame_header;
    std::size_t additional = FrameCodec::decode_header(data, frame_header);

    if(additional > 0) {
      // Read additional header bytes
      read_buffer_.resize(2 + additional);

      if(!leftover_.empty() && leftover_.size() >= additional) {
        std::memcpy(read_buffer_.data() + 2, leftover_.data(), additional);
        leftover_.erase(leftover_.begin(), leftover_.begin() + additional);
        io_context_->post([self, additional, frame_header]() mutable {
          self->process_frame_header_full(additional, frame_header);
        });
        return;
      }

      std::size_t already = std::min(leftover_.size(), additional);
      if(already > 0) {
        std::memcpy(read_buffer_.data() + 2, leftover_.data(), already);
        leftover_.erase(leftover_.begin(), leftover_.begin() + already);
      }

      socket_->async_read(read_buffer_.data() + 2 + already, additional - already,
                           [self, additional, frame_header](std::error_code ec) mutable {
        if(ec) {
          if(self->on_error) self->on_error(self, ec);
          return;
        }
        self->process_frame_header_full(additional, frame_header);
      });
    }
    else {
      process_frame_header_full(0, frame_header);
    }
  }

  void WebSocketConnection::process_frame_header_full(std::size_t additional, FrameHeader frame_header) {
    auto self = shared_from_this();
    auto lock = handler_runner_->continue_lock();
    if(!lock) return;

    cancel_timeout();
    set_timeout();

    if(additional > 0) {
      FrameCodec::decode_full_header(
          reinterpret_cast<const unsigned char *>(read_buffer_.data()),
          2 + additional, frame_header);
    }

    unsigned char fin_rsv_opcode = FrameCodec::make_fin_rsv_opcode(
        frame_header.fin, frame_header.opcode,
        (frame_header.rsv1 ? 0x40 : 0) | (frame_header.rsv2 ? 0x20 : 0) | (frame_header.rsv3 ? 0x10 : 0));

    // Validate mask: server expects masked, client expects unmasked
    if(is_client_ && frame_header.masked) {
      send_close(1002, "protocol error");
      return;
    }
    if(!is_client_ && !frame_header.masked) {
      send_close(1002, "protocol error");
      return;
    }

    if(frame_header.payload_length > max_message_size_) {
      send_close(1009, "message too large");
      return;
    }

    read_message_content(static_cast<std::size_t>(frame_header.payload_length), fin_rsv_opcode);
  }

  void WebSocketConnection::read_message_content(std::size_t length, unsigned char fin_rsv_opcode) {
    auto self = shared_from_this();

    unsigned char op = fin_rsv_opcode & 0x0F;

    // For payload, we need: mask (4 bytes if masked) + payload
    // The mask is embedded in the frame for client-to-server messages
    bool masked = !is_client_; // Server receives masked frames
    std::size_t mask_size = masked ? 4 : 0;
    std::size_t total_read = mask_size + length;

    if(total_read == 0) {
      // No payload (e.g., empty ping/close)
      cancel_timeout();
      set_timeout();

      if(op == opcode::close) {
        send_close(1000);
        if(on_close) on_close(self, 1000, "");
        return;
      }
      else if(op == opcode::ping) {
        send_pong();
        if(on_ping) on_ping(self, "");
        read_message();
        return;
      }
      else if(op == opcode::pong) {
        if(heartbeat_) heartbeat_->on_pong_received();
        if(on_pong) on_pong(self, "");
        read_message();
        return;
      }
      else {
        // Empty data message
        auto message = std::make_shared<Message>(fin_rsv_opcode, 0);
        if(on_message) on_message(self, message);
        read_message();
        return;
      }
    }

    read_buffer_.resize(total_read);
    socket_->async_read(read_buffer_.data(), total_read,
                         [self, length, fin_rsv_opcode, masked, mask_size](std::error_code ec) {
      auto lock = self->handler_runner_->continue_lock();
      if(!lock) return;

      if(ec) {
        if(self->on_error) self->on_error(self, ec);
        return;
      }

      self->cancel_timeout();
      self->set_timeout();

      unsigned char op = fin_rsv_opcode & 0x0F;
      const unsigned char *data = reinterpret_cast<const unsigned char *>(self->read_buffer_.data());

      // Extract mask key and unmask payload
      FrameHeader header;
      header.masked = masked;
      header.payload_length = length;
      if(masked) {
        header.mask_key[0] = data[0];
        header.mask_key[1] = data[1];
        header.mask_key[2] = data[2];
        header.mask_key[3] = data[3];
      }

      // Unmask payload in-place
      std::vector<unsigned char> payload(data + mask_size, data + mask_size + length);
      if(masked) {
        FrameCodec::apply_mask(payload.data(), payload.size(), header.mask_key);
      }

      // Apply extensions to incoming frame (e.g., decompression)
      for(auto &ext : self->active_extensions) {
        if(ext && ext->is_active())
          ext->process_incoming(fin_rsv_opcode, payload);
      }

      // Handle control frames
      if(op == opcode::close) {
        int close_status = 1000;
        std::string close_reason;
        if(payload.size() >= 2) {
          close_status = (static_cast<int>(payload[0]) << 8) | static_cast<int>(payload[1]);
          if(payload.size() > 2)
            close_reason.assign(payload.begin() + 2, payload.end());
        }
        self->send_close(close_status);
        if(self->on_close) self->on_close(self, close_status, close_reason);
        return;
      }
      else if(op == opcode::ping) {
        std::string ping_payload(payload.begin(), payload.end());
        self->send_pong(ping_payload);
        if(self->on_ping) self->on_ping(self, ping_payload);
        self->read_message();
        return;
      }
      else if(op == opcode::pong) {
        if(self->heartbeat_) self->heartbeat_->on_pong_received();
        std::string pong_payload(payload.begin(), payload.end());
        if(self->on_pong) self->on_pong(self, pong_payload);
        self->read_message();
        return;
      }

      // Data frame handling
      bool fin = (fin_rsv_opcode & 0x80) != 0;

      if(!fin) {
        // Non-final fragment
        if(!self->fragmented_message_) {
          // First fragment: create new message with the original opcode
          unsigned char first_opcode = (fin_rsv_opcode & 0x70) | op;
          self->fragmented_message_ = std::shared_ptr<Message>(new Message(first_opcode, 0));
        }
        // Append to fragmented message
        auto &msg_stream = *self->fragmented_message_;
        msg_stream.write(reinterpret_cast<const char *>(payload.data()),
                          static_cast<std::streamsize>(payload.size()));
        self->fragmented_message_->length_ += payload.size();
        self->read_message();
        return;
      }

      if(op == opcode::continuation && self->fragmented_message_) {
        // Final fragment of a fragmented message
        auto &msg_stream = *self->fragmented_message_;
        msg_stream.write(reinterpret_cast<const char *>(payload.data()),
                          static_cast<std::streamsize>(payload.size()));
        self->fragmented_message_->length_ += payload.size();

        auto message = self->fragmented_message_;
        self->fragmented_message_.reset();

        if(self->on_message) self->on_message(self, message);
      }
      else {
        // Complete single-frame message
        auto message = std::shared_ptr<Message>(new Message(fin_rsv_opcode, payload.size()));
        message->write(reinterpret_cast<const char *>(payload.data()),
                        static_cast<std::streamsize>(payload.size()));

        if(self->on_message) self->on_message(self, message);
      }

      self->read_message();
    });
  }

  void WebSocketConnection::set_timeout(long seconds) {
    bool use_idle = false;
    if(seconds == -1) {
      use_idle = true;
      seconds = timeout_idle_;
    }

    std::lock_guard<std::mutex> lock(timer_mutex_);

    if(seconds == 0 || !io_context_) {
      timer_.reset();
      return;
    }

    timer_ = io_context_->create_timer();
    timer_->expires_after(std::chrono::seconds(seconds));

    auto self_weak = std::weak_ptr<WebSocketConnection>(shared_from_this());
    timer_->async_wait([self_weak, use_idle](std::error_code ec) {
      if(ec) return; // cancelled
      auto self = self_weak.lock();
      if(!self) return;

      if(use_idle) {
        self->send_close(1000, "idle timeout");
      }
      else {
        self->close_socket();
      }
    });
  }

  void WebSocketConnection::cancel_timeout() {
    std::lock_guard<std::mutex> lock(timer_mutex_);
    if(timer_) {
      timer_->cancel();
    }
  }

  void WebSocketConnection::close_socket() {
    std::error_code ec;
    socket_->shutdown_both(ec);
    socket_->close(ec);
  }

  void WebSocketConnection::fill_read_buffer(std::size_t needed,
                                              std::function<void(const unsigned char *, std::error_code)> callback) {
    // Check leftover data from handshake
    if(!leftover_.empty()) {
      if(leftover_.size() >= needed) {
        read_buffer_.assign(leftover_.begin(), leftover_.begin() + needed);
        leftover_.erase(leftover_.begin(), leftover_.begin() + needed);
        callback(read_buffer_.data(), std::error_code());
        return;
      }
      read_buffer_ = std::move(leftover_);
      leftover_.clear();
      std::size_t remaining = needed - read_buffer_.size();
      read_buffer_.resize(needed);
      socket_->async_read(read_buffer_.data() + (needed - remaining), remaining,
                           [this, callback](std::error_code ec) {
        callback(read_buffer_.data(), ec);
      });
      return;
    }

    read_buffer_.resize(needed);
    socket_->async_read(read_buffer_.data(), needed,
                         [this, callback](std::error_code ec) {
      callback(read_buffer_.data(), ec);
    });
  }

} // namespace SimpleWeb
