#ifndef SIMPLE_WEBSOCKET_CLIENT_HPP
#define SIMPLE_WEBSOCKET_CLIENT_HPP

#include "simple_websocket/io/io_context.hpp"
#include "simple_websocket/scope_runner.hpp"
#include "simple_websocket/websocket_config.hpp"
#include "simple_websocket/websocket_connection.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace SimpleWeb {

  /// WebSocket client (plain TCP).
  ///
  /// Usage:
  ///   WebSocketClient client("localhost", 8080, "/echo");
  ///   client.on_open = [](auto conn) { conn->send(...); };
  ///   client.on_message = [](auto conn, auto msg) { ... };
  ///   client.start();
  class WebSocketClient {
  public:
    WebSocketClient(const std::string &host, unsigned short port,
                     const std::string &path = "/",
                     ClientConfig config = {});
    virtual ~WebSocketClient();

    /// Connect and start the event loop (blocking).
    void start();

    /// Close the connection and stop.
    void stop();

    /// Get the current connection (nullptr if not connected).
    std::shared_ptr<WebSocketConnection> get_connection() const;

    // Callbacks (set before calling start())
    std::function<void(std::shared_ptr<WebSocketConnection>)> on_open;
    std::function<void(std::shared_ptr<WebSocketConnection>, std::shared_ptr<Message>)> on_message;
    std::function<void(std::shared_ptr<WebSocketConnection>, int, const std::string &)> on_close;
    std::function<void(std::shared_ptr<WebSocketConnection>, const std::error_code &)> on_error;

  protected:
    std::string host_;
    unsigned short port_;
    std::string path_;
    ClientConfig config_;

    std::unique_ptr<IoContext> io_context_;
    std::shared_ptr<ScopeRunner> handler_runner_;
    std::shared_ptr<WebSocketConnection> connection_;
    std::mutex connection_mutex_;

    /// Create the IoContext. Override for TLS.
    virtual void create_io_context();

    /// Initiate connection. Override for TLS handshake.
    virtual void connect_and_handshake();

    /// Perform the client-side WebSocket handshake after TCP connect.
    void perform_handshake(std::shared_ptr<IoSocket> socket);
  };

  /// WebSocket client with TLS (WSS).
  class WebSocketSecureClient : public WebSocketClient {
  public:
    WebSocketSecureClient(const std::string &host, unsigned short port,
                           const std::string &path = "/",
                           ClientConfig config = {},
                           void *ssl_context = nullptr);

  protected:
    void *ssl_context_;

    void create_io_context() override;
    void connect_and_handshake() override;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_CLIENT_HPP
