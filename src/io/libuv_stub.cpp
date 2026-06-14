/// libuv backend stub — all operations throw not_implemented.
/// This file provides the libuv factory entry point.
/// The main factory (create_io_context with IoBackend::Libuv) in asio_backend.cpp
/// already throws, so this file serves as a placeholder for future implementation.

#include "simple_websocket/io_backend.hpp"

#include <stdexcept>

namespace SimpleWeb {

  // Future: implement LibuvContext, LibuvSocket, LibuvTimer here.
  // For now, the factory in asio_backend.cpp throws std::runtime_error
  // when IoBackend::Libuv is requested.

} // namespace SimpleWeb
