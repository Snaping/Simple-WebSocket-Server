#ifndef SIMPLE_WEBSOCKET_SERVER_HPP
#define SIMPLE_WEBSOCKET_SERVER_HPP

#include "simple_websocket/io/io_context.hpp"
#include "simple_websocket/scope_runner.hpp"
#include "simple_websocket/session_manager.hpp"
#include "simple_websocket/websocket_config.hpp"
#include "simple_websocket/websocket_connection.hpp"
#include "simple_websocket/websocket_endpoint.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace SimpleWeb {

  /// WebSocket server (plain TCP).
  ///
  /// Usage:
  ///   ServerConfig config;
  ///   config.port = 8080;
  ///   WebSocketServer server(config);
  ///   server.endpoint("^/echo/?$", on_open, on_message, on_close, on_error);
  ///   server.start();
  class WebSocketServer {
  public:
    explicit WebSocketServer(ServerConfig config = {});
    virtual ~WebSocketServer();

    /// Register an endpoint with path-matching regex and callbacks.
    void endpoint(const std::string &path_regex,
                  std::function<void(std::shared_ptr<WebSocketConnection>)> on_open,
                  std::function<void(std::shared_ptr<WebSocketConnection>, std::shared_ptr<Message>)> on_message,
                  std::function<void(std::shared_ptr<WebSocketConnection>, int, const std::string &)> on_close = nullptr,
                  std::function<void(std::shared_ptr<WebSocketConnection>, const std::error_code &)> on_error = nullptr);

    /// Start the server (non-blocking: spawns thread pool and returns).
    void start();

    /// Stop the server: close acceptor, close all connections, stop event loop, join threads.
    void stop();

    /// Stop accepting new connections (existing connections continue).
    void stop_accept();

    /// Access the session manager.
    SessionManager &session_manager() { return session_manager_; }
    const SessionManager &session_manager() const { return session_manager_; }

    /// Get all active connections across all endpoints.
    std::vector<std::shared_ptr<WebSocketConnection>> get_connections() const;

  protected:
    ServerConfig config_;
    std::unique_ptr<IoContext> io_context_;
    std::vector<std::thread> threads_;
    std::shared_ptr<ScopeRunner> handler_runner_;
    SessionManager session_manager_;
    std::map<regex_orderable, Endpoint> endpoints_;

    /// Create the IoContext. Override in subclasses for TLS.
    virtual void create_io_context();

    /// Accept loop. Override in subclasses for TLS handshake.
    virtual void accept_and_run();

    /// Read the HTTP upgrade handshake from a new connection.
    void read_handshake(std::shared_ptr<IoSocket> socket);

    /// Write the 101 response and start the message read loop.
    void write_handshake(std::shared_ptr<WebSocketConnection> conn,
                          const HandshakeRequest &request);

    /// Called when a connection is successfully opened.
    void connection_open(std::shared_ptr<WebSocketConnection> conn,
                          Endpoint &ep);

    /// Called when a connection is closed.
    void connection_close(std::shared_ptr<WebSocketConnection> conn,
                           Endpoint *ep);
  };

  /// WebSocket server with TLS (WSS).
  class WebSocketSecureServer : public WebSocketServer {
  public:
    WebSocketSecureServer(ServerConfig config, void *ssl_context);

  protected:
    void *ssl_context_;

    void create_io_context() override;
    void accept_and_run() override;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_SERVER_HPP
