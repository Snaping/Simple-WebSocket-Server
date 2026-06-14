#ifndef SIMPLE_WEBSOCKET_IO_CONTEXT_HPP
#define SIMPLE_WEBSOCKET_IO_CONTEXT_HPP

#include "io_socket.hpp"
#include "io_timer.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <system_error>

namespace SimpleWeb {

  /// Abstract event loop / I/O context interface.
  ///
  /// Provides factory methods for creating sockets and timers, as well as
  /// server-side accept and client-side connect operations.
  ///
  /// The Asio backend implements this using asio::io_service internally.
  class IoContext {
  public:
    virtual ~IoContext() = default;

    /// Run the event loop. Blocks until stop() is called or all work is done.
    virtual void run() = 0;

    /// Stop the event loop. Pending handlers will be cancelled.
    virtual void stop() = 0;

    /// Restart the event loop after a previous stop (e.g., asio::io_service::reset).
    virtual void restart() = 0;

    /// Post a handler for execution on the event loop thread.
    virtual void post(std::function<void()> handler) = 0;

    /// Create a plain TCP socket.
    virtual std::shared_ptr<IoSocket> create_socket() = 0;

    /// Create a TLS socket. `ssl_context` is backend-specific (e.g., asio::ssl::context*).
    virtual std::shared_ptr<IoSocket> create_tls_socket(void *ssl_context) = 0;

    /// Create a timer.
    virtual std::unique_ptr<IoTimer> create_timer() = 0;

    /// Set up the TCP acceptor for listening.
    virtual std::error_code accept_start(unsigned short port, const std::string &address,
                                         bool reuse_address) = 0;

    /// Asynchronously accept a new connection.
    virtual void accept_async(std::function<void(std::shared_ptr<IoSocket>, std::error_code)> callback) = 0;

    /// Close the acceptor (stop accepting new connections).
    virtual void accept_stop() = 0;

    /// Resolve DNS and establish a TCP connection.
    virtual void connect(const std::string &host, unsigned short port,
                         std::shared_ptr<IoSocket> socket,
                         std::function<void(std::error_code)> callback) = 0;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_IO_CONTEXT_HPP
