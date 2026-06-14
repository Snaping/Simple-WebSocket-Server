#ifndef SIMPLE_WEBSOCKET_IO_BACKEND_HPP
#define SIMPLE_WEBSOCKET_IO_BACKEND_HPP

#include "io/io_context.hpp"
#include "io/io_socket.hpp"
#include "io/io_timer.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>

namespace SimpleWeb {

  /// I/O backend identifiers.
  enum class IoBackend {
    Asio,
    Libuv,
    Epoll
  };

  /// Create an IoContext using the compiled-in default backend (Asio).
  /// `thread_pool_size` controls the number of threads for the event loop.
  std::unique_ptr<IoContext> create_io_context(std::size_t thread_pool_size = 1);

  /// Create an IoContext using a specific backend.
  /// Throws std::runtime_error if the requested backend is not available.
  std::unique_ptr<IoContext> create_io_context(IoBackend backend, std::size_t thread_pool_size = 1);

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_IO_BACKEND_HPP
