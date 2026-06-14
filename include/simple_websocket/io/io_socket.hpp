#ifndef SIMPLE_WEBSOCKET_IO_SOCKET_HPP
#define SIMPLE_WEBSOCKET_IO_SOCKET_HPP

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace SimpleWeb {

  /// Abstract socket interface for WebSocket I/O operations.
  ///
  /// Key design decisions:
  /// - async_read: reads exactly N bytes, using any internally buffered data first
  /// - async_read_until: reads until delimiter; excess data stays in internal buffer
  /// - take_buffered_data: extracts excess data from internal buffer (needed after
  ///   handshake read_until to capture frame data that arrived with the handshake)
  /// - post/wrap: provide per-connection handler serialization (equivalent to asio::strand)
  class IoSocket : public std::enable_shared_from_this<IoSocket> {
  public:
    virtual ~IoSocket() = default;

    /// Read exactly `exact_bytes` bytes into `buffer`.
    /// Uses internally buffered data first (from previous read_until).
    virtual void async_read(char *buffer, std::size_t exact_bytes,
                            std::function<void(std::error_code)> callback) = 0;

    /// Read until `delimiter` is found. On success, `output` contains all data
    /// up to and including the delimiter. `bytes_transferred` is the number of
    /// bytes up to and including the delimiter.
    /// Any data beyond the delimiter remains in the socket's internal buffer.
    virtual void async_read_until(std::string &output, const std::string &delimiter,
                                  std::function<void(std::error_code, std::size_t bytes_transferred)> callback) = 0;

    /// Write `size` bytes from `data`.
    virtual void async_write(const char *data, std::size_t size,
                             std::function<void(std::error_code)> callback) = 0;

    /// Extract any data remaining in the internal read buffer after a read_until.
    /// This is essential for capturing frame data that arrived in the same TCP segment
    /// as the HTTP upgrade handshake.
    virtual std::vector<char> take_buffered_data() = 0;

    /// Return the number of bytes currently held in the internal read buffer.
    virtual std::size_t buffered_size() const = 0;

    /// Shut down both directions of the socket.
    virtual void shutdown_both(std::error_code &ec) = 0;

    /// Close the socket.
    virtual void close(std::error_code &ec) = 0;

    /// Enable or disable TCP_NODELAY (disable Nagle's algorithm).
    virtual void set_no_delay(bool enabled, std::error_code &ec) = 0;

    /// Return the remote endpoint address as a string.
    virtual std::string remote_address() const = 0;

    /// Return the remote endpoint port.
    virtual unsigned short remote_port() const = 0;

    /// Post a handler for execution within this socket's serialization context.
    virtual void post(std::function<void()> handler) = 0;

    /// Wrap a handler so that it executes within this socket's serialization context.
    virtual std::function<void()> wrap(std::function<void()> handler) = 0;

    /// Check if this socket uses TLS.
    virtual bool is_tls() const = 0;

    /// Perform TLS handshake (server or client side, depending on socket configuration).
    virtual void async_tls_handshake(std::function<void(std::error_code)> callback) = 0;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_IO_SOCKET_HPP
