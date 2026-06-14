#ifndef SIMPLE_WEBSOCKET_CONNECTION_HPP
#define SIMPLE_WEBSOCKET_CONNECTION_HPP

#include "simple_websocket/extensions.hpp"
#include "simple_websocket/frame_codec.hpp"
#include "simple_websocket/io/io_context.hpp"
#include "simple_websocket/io/io_socket.hpp"
#include "simple_websocket/io/io_timer.hpp"
#include "simple_websocket/scope_runner.hpp"
#include "simple_websocket/utility.hpp"
#include "simple_websocket/websocket_message.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace SimpleWeb {

  class Heartbeat;

  /// Represents a single WebSocket connection (either server-side or client-side).
  ///
  /// Manages the connection lifecycle: handshake completion, message read loop,
  /// send queue with strand serialization, timeout management, and heartbeat.
  class WebSocketConnection : public std::enable_shared_from_this<WebSocketConnection> {
  public:
    // ── Public metadata (populated after handshake) ────────────────────────
    std::string method;
    std::string path;
    std::string query_string;
    std::string http_version;
    CaseInsensitiveMultimap header;
    std::smatch path_match;

    /// Return the remote endpoint address.
    std::string remote_address() const;

    /// Return the remote endpoint port.
    unsigned short remote_port() const;

    /// Return a unique connection identifier.
    std::uint64_t id() const { return id_; }

    // ── Send API ───────────────────────────────────────────────────────────

    /// Send a WebSocket message.
    ///
    /// @param stream          Message payload (not consumed during send).
    /// @param callback        Called on completion (success or error).
    /// @param fin_rsv_opcode  Frame type byte (default: 129 = FIN + text).
    void send(std::shared_ptr<SendStream> stream,
              std::function<void(const std::error_code &)> callback = nullptr,
              unsigned char fin_rsv_opcode = frame_type::text_frame);

    /// Send a close frame with status code and optional reason.
    void send_close(int status, const std::string &reason = "",
                    std::function<void(const std::error_code &)> callback = nullptr);

    // ── Callbacks (set by Endpoint or user code) ──────────────────────────
    std::function<void(std::shared_ptr<WebSocketConnection>)> on_open;
    std::function<void(std::shared_ptr<WebSocketConnection>, std::shared_ptr<Message>)> on_message;
    std::function<void(std::shared_ptr<WebSocketConnection>, int, const std::string &)> on_close;
    std::function<void(std::shared_ptr<WebSocketConnection>, const std::error_code &)> on_error;
    std::function<void(std::shared_ptr<WebSocketConnection>, const std::string &)> on_ping;
    std::function<void(std::shared_ptr<WebSocketConnection>, const std::string &)> on_pong;

    // ── Negotiation results ───────────────────────────────────────────────
    std::string selected_subprotocol;
    std::vector<std::shared_ptr<Extension>> active_extensions;

  private:
    friend class WebSocketServer;
    friend class WebSocketClient;
    friend class SessionManager;
    friend class Heartbeat;

    WebSocketConnection(std::shared_ptr<IoSocket> socket,
                         std::shared_ptr<ScopeRunner> handler_runner,
                         IoContext *io_context,
                         long timeout_idle,
                         long timeout_request,
                         std::size_t max_message_size,
                         bool is_client);

    std::shared_ptr<IoSocket> socket_;
    std::shared_ptr<ScopeRunner> handler_runner_;
    IoContext *io_context_;
    std::unique_ptr<IoTimer> timer_;
    std::mutex timer_mutex_;

    // Read state
    std::vector<char> read_buffer_;
    std::vector<char> leftover_;  // Data from read_until that extends past delimiter
    std::shared_ptr<Message> fragmented_message_;
    std::size_t max_message_size_;
    bool is_client_;

    // Send queue (strand-serialized)
    struct SendData {
      std::vector<unsigned char> frame;
      std::function<void(const std::error_code &)> callback;
    };
    std::list<SendData> send_queue_;
    void send_from_queue();

    // Heartbeat
    std::unique_ptr<Heartbeat> heartbeat_;

    // State
    std::atomic<bool> closed_{false};
    std::uint64_t id_;
    long timeout_idle_;
    long timeout_request_;

    static std::atomic<std::uint64_t> next_id_;

    // ── Internal methods ──────────────────────────────────────────────────

    /// Start the message read loop.
    void read_message();

    /// Process the 2-byte frame header (called after data is available).
    void process_frame_header();

    /// Process the complete frame header (after extended length/mask are parsed).
    void process_frame_header_full(std::size_t additional, FrameHeader frame_header);

    /// Read message payload after header is parsed.
    void read_message_content(std::size_t length, unsigned char fin_rsv_opcode);

    /// Timeout management.
    void set_timeout(long seconds = -1);
    void cancel_timeout();

    /// Force-close the underlying socket.
    void close_socket();

    /// Send a ping frame.
    void send_ping(std::function<void(const std::error_code &)> callback = nullptr);

    /// Send a pong frame.
    void send_pong(const std::string &payload = "",
                   std::function<void(const std::error_code &)> callback = nullptr);

    /// Fill read buffer from socket, handling leftover data from handshake.
    void fill_read_buffer(std::size_t needed,
                           std::function<void(const unsigned char *, std::error_code)> callback);
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_CONNECTION_HPP
