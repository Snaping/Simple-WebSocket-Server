/// Asio backend implementation for IoContext, IoSocket, and IoTimer.
/// All three classes share the same io_service and are implemented together
/// to avoid circular dependencies.

#include "simple_websocket/io_backend.hpp"
#include "simple_websocket/io/io_context.hpp"
#include "simple_websocket/io/io_socket.hpp"
#include "simple_websocket/io/io_timer.hpp"

#ifdef USE_STANDALONE_ASIO
#include <asio.hpp>
#include <asio/steady_timer.hpp>
#include <asio/ssl.hpp>
namespace SimpleWeb {
  namespace asio = ::asio;
  using asio_error_code = std::error_code;
} // namespace SimpleWeb
#else
#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/ssl.hpp>
namespace SimpleWeb {
  namespace asio = boost::asio;
  using asio_error_code = boost::system::error_code;
} // namespace SimpleWeb
#endif

#include <algorithm>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace SimpleWeb {

  // ═══════════════════════════════════════════════════════════════════════════
  //  AsioTimer
  // ═══════════════════════════════════════════════════════════════════════════
  class AsioTimer : public IoTimer {
  public:
    explicit AsioTimer(asio::io_service &io_service)
        : timer_(io_service) {}

    void expires_after(std::chrono::steady_clock::duration expiry) override {
      timer_.expires_from_now(std::chrono::duration_cast<std::chrono::steady_clock::duration>(expiry));
    }

    void async_wait(std::function<void(std::error_code)> callback) override {
      timer_.async_wait([callback](const asio_error_code &ec) {
        if(callback) {
#ifdef USE_STANDALONE_ASIO
          callback(ec);
#else
          callback(std::error_code(ec.message(), ec.category()));
#endif
        }
      });
    }

    void cancel() override {
      asio_error_code ec;
      timer_.cancel(ec);
    }

  private:
    asio::steady_timer timer_;
  };

  // ═══════════════════════════════════════════════════════════════════════════
  //  AsioSocket — plain TCP
  // ═══════════════════════════════════════════════════════════════════════════
  class AsioSocket : public IoSocket {
  public:
    explicit AsioSocket(asio::io_service &io_service)
        : socket_(new asio::ip::tcp::socket(io_service)),
          strand_(io_service),
          tls_(false) {}

    /// Construct from an already-connected socket (from acceptor).
    AsioSocket(std::unique_ptr<asio::ip::tcp::socket> socket, asio::io_service &io_service)
        : socket_(std::move(socket)),
          strand_(io_service),
          tls_(false) {}

    void async_read(char *buffer, std::size_t exact_bytes,
                    std::function<void(std::error_code)> callback) override {
      // Check if we already have enough data in the read buffer
      auto available = read_buffer_.size();
      if(available >= exact_bytes) {
        // Copy from read buffer
        auto bufs = read_buffer_.data();
        std::copy(asio::buffers_begin(bufs),
                  asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(exact_bytes),
                  buffer);
        read_buffer_.consume(exact_bytes);
        // Post callback to maintain async semantics
        socket_->get_io_service().post([callback]() {
          if(callback) callback(std::error_code());
        });
        return;
      }

      // Need to read more from the socket
      auto self = shared_from_this();
      auto target_buffer = buffer;
      auto target_bytes = exact_bytes;
      asio::async_read(*socket_, read_buffer_,
                        asio::transfer_exactly(exact_bytes - available),
                        [self, target_buffer, target_bytes, callback, available](const asio_error_code &ec, std::size_t /*bytes_transferred*/) {
                          if(ec) {
                            if(callback) {
#ifdef USE_STANDALONE_ASIO
                              callback(ec);
#else
                              callback(std::error_code(ec.message(), ec.category()));
#endif
                            }
                            return;
                          }
                          auto bufs = self->read_buffer_.data();
                          std::copy(asio::buffers_begin(bufs),
                                    asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(target_bytes),
                                    target_buffer);
                          self->read_buffer_.consume(target_bytes);
                          if(callback) callback(std::error_code());
                        });
    }

    void async_read_until(std::string &output, const std::string &delimiter,
                          std::function<void(std::error_code, std::size_t)> callback) override {
      auto self = shared_from_this();
      auto &output_ref = output;
      asio::async_read_until(*socket_, read_buffer_, delimiter,
                              [self, &output_ref, callback](const asio_error_code &ec, std::size_t bytes_transferred) {
                                if(!ec) {
                                  // Extract data up to bytes_transferred
                                  auto bufs = self->read_buffer_.data();
                                  auto begin = asio::buffers_begin(bufs);
                                  output_ref.assign(begin, begin + static_cast<std::ptrdiff_t>(bytes_transferred));
                                  // Note: we do NOT consume the buffer here.
                                  // The data remains in read_buffer_ so that take_buffered_data()
                                  // or subsequent async_read() calls can access it.
                                }
                                if(callback) {
#ifdef USE_STANDALONE_ASIO
                                  callback(ec, bytes_transferred);
#else
                                  callback(std::error_code(ec.message(), ec.category()), bytes_transferred);
#endif
                                }
                              });
    }

    void async_write(const char *data, std::size_t size,
                     std::function<void(std::error_code)> callback) override {
      auto self = shared_from_this();
      // Copy data into a shared buffer to ensure lifetime
      auto write_buf = std::make_shared<std::vector<char>>(data, data + size);
      asio::async_write(*socket_, asio::buffer(write_buf->data(), write_buf->size()),
                         [self, write_buf, callback](const asio_error_code &ec, std::size_t /*bytes_transferred*/) {
                           if(callback) {
#ifdef USE_STANDALONE_ASIO
                             callback(ec);
#else
                             callback(std::error_code(ec.message(), ec.category()));
#endif
                           }
                         });
    }

    std::vector<char> take_buffered_data() override {
      std::vector<char> result;
      auto available = read_buffer_.size();
      if(available > 0) {
        result.resize(available);
        auto bufs = read_buffer_.data();
        std::copy(asio::buffers_begin(bufs),
                  asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(available),
                  result.begin());
        read_buffer_.consume(available);
      }
      return result;
    }

    std::size_t buffered_size() const override {
      return read_buffer_.size();
    }

    void shutdown_both(std::error_code &ec) override {
      asio_error_code aec;
      socket_->shutdown(asio::ip::tcp::socket::shutdown_both, aec);
#ifdef USE_STANDALONE_ASIO
      ec = aec;
#else
      ec = std::error_code(aec.message(), aec.category());
#endif
    }

    void close(std::error_code &ec) override {
      asio_error_code aec;
      socket_->close(aec);
#ifdef USE_STANDALONE_ASIO
      ec = aec;
#else
      ec = std::error_code(aec.message(), aec.category());
#endif
    }

    void set_no_delay(bool enabled, std::error_code &ec) override {
      asio_error_code aec;
      socket_->set_option(asio::ip::tcp::no_delay(enabled), aec);
#ifdef USE_STANDALONE_ASIO
      ec = aec;
#else
      ec = std::error_code(aec.message(), aec.category());
#endif
    }

    std::string remote_address() const override {
      try {
        return socket_->remote_endpoint().address().to_string();
      }
      catch(...) {
        return std::string();
      }
    }

    unsigned short remote_port() const override {
      try {
        return socket_->remote_endpoint().port();
      }
      catch(...) {
        return 0;
      }
    }

    void post(std::function<void()> handler) override {
      strand_.post(std::move(handler));
    }

    std::function<void()> wrap(std::function<void()> handler) override {
      return strand_.wrap(std::move(handler));
    }

    bool is_tls() const override { return tls_; }

    void async_tls_handshake(std::function<void(std::error_code)> callback) override {
      // Not a TLS socket — this should not be called
      socket_->get_io_service().post([callback]() {
        if(callback)
          callback(std::make_error_code(std::errc::operation_not_supported));
      });
    }

    /// Access the underlying Asio socket (for acceptor).
    asio::ip::tcp::socket &asio_socket() { return *socket_; }
    asio::io_service &io_service() { return socket_->get_io_service(); }

  protected:
    std::unique_ptr<asio::ip::tcp::socket> socket_;
    asio::streambuf read_buffer_;
    asio::io_service::strand strand_;
    bool tls_;
  };

  // ═══════════════════════════════════════════════════════════════════════════
  //  AsioTlsSocket — TLS over TCP
  // ═══════════════════════════════════════════════════════════════════════════
  class AsioTlsSocket : public IoSocket {
  public:
    AsioTlsSocket(asio::io_service &io_service, asio::ssl::context &ssl_context)
        : stream_(new asio::ssl::stream<asio::ip::tcp::socket>(io_service, ssl_context)),
          strand_(io_service) {}

    void async_read(char *buffer, std::size_t exact_bytes,
                    std::function<void(std::error_code)> callback) override {
      auto available = read_buffer_.size();
      if(available >= exact_bytes) {
        auto bufs = read_buffer_.data();
        std::copy(asio::buffers_begin(bufs),
                  asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(exact_bytes),
                  buffer);
        read_buffer_.consume(exact_bytes);
        stream_->get_io_service().post([callback]() {
          if(callback) callback(std::error_code());
        });
        return;
      }

      auto self = shared_from_this();
      auto target_buffer = buffer;
      auto target_bytes = exact_bytes;
      asio::async_read(*stream_, read_buffer_,
                        asio::transfer_exactly(exact_bytes - available),
                        [self, target_buffer, target_bytes, callback](const asio_error_code &ec, std::size_t /*bytes_transferred*/) {
                          if(ec) {
                            if(callback) {
#ifdef USE_STANDALONE_ASIO
                              callback(ec);
#else
                              callback(std::error_code(ec.message(), ec.category()));
#endif
                            }
                            return;
                          }
                          auto bufs = self->read_buffer_.data();
                          std::copy(asio::buffers_begin(bufs),
                                    asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(target_bytes),
                                    target_buffer);
                          self->read_buffer_.consume(target_bytes);
                          if(callback) callback(std::error_code());
                        });
    }

    void async_read_until(std::string &output, const std::string &delimiter,
                          std::function<void(std::error_code, std::size_t)> callback) override {
      auto self = shared_from_this();
      auto &output_ref = output;
      asio::async_read_until(*stream_, read_buffer_, delimiter,
                              [self, &output_ref, callback](const asio_error_code &ec, std::size_t bytes_transferred) {
                                if(!ec) {
                                  auto bufs = self->read_buffer_.data();
                                  auto begin = asio::buffers_begin(bufs);
                                  output_ref.assign(begin, begin + static_cast<std::ptrdiff_t>(bytes_transferred));
                                }
                                if(callback) {
#ifdef USE_STANDALONE_ASIO
                                  callback(ec, bytes_transferred);
#else
                                  callback(std::error_code(ec.message(), ec.category()), bytes_transferred);
#endif
                                }
                              });
    }

    void async_write(const char *data, std::size_t size,
                     std::function<void(std::error_code)> callback) override {
      auto self = shared_from_this();
      auto write_buf = std::make_shared<std::vector<char>>(data, data + size);
      asio::async_write(*stream_, asio::buffer(write_buf->data(), write_buf->size()),
                         [self, write_buf, callback](const asio_error_code &ec, std::size_t /*bytes_transferred*/) {
                           if(callback) {
#ifdef USE_STANDALONE_ASIO
                             callback(ec);
#else
                             callback(std::error_code(ec.message(), ec.category()));
#endif
                           }
                         });
    }

    std::vector<char> take_buffered_data() override {
      std::vector<char> result;
      auto available = read_buffer_.size();
      if(available > 0) {
        result.resize(available);
        auto bufs = read_buffer_.data();
        std::copy(asio::buffers_begin(bufs),
                  asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(available),
                  result.begin());
        read_buffer_.consume(available);
      }
      return result;
    }

    std::size_t buffered_size() const override {
      return read_buffer_.size();
    }

    void shutdown_both(std::error_code &ec) override {
      asio_error_code aec;
      stream_->lowest_layer().shutdown(asio::ip::tcp::socket::shutdown_both, aec);
#ifdef USE_STANDALONE_ASIO
      ec = aec;
#else
      ec = std::error_code(aec.message(), ec.category());
#endif
    }

    void close(std::error_code &ec) override {
      asio_error_code aec;
      stream_->lowest_layer().close(aec);
#ifdef USE_STANDALONE_ASIO
      ec = aec;
#else
      ec = std::error_code(aec.message(), aec.category());
#endif
    }

    void set_no_delay(bool enabled, std::error_code &ec) override {
      asio_error_code aec;
      stream_->lowest_layer().set_option(asio::ip::tcp::no_delay(enabled), aec);
#ifdef USE_STANDALONE_ASIO
      ec = aec;
#else
      ec = std::error_code(aec.message(), aec.category());
#endif
    }

    std::string remote_address() const override {
      try {
        return stream_->lowest_layer().remote_endpoint().address().to_string();
      }
      catch(...) {
        return std::string();
      }
    }

    unsigned short remote_port() const override {
      try {
        return stream_->lowest_layer().remote_endpoint().port();
      }
      catch(...) {
        return 0;
      }
    }

    void post(std::function<void()> handler) override {
      strand_.post(std::move(handler));
    }

    std::function<void()> wrap(std::function<void()> handler) override {
      return strand_.wrap(std::move(handler));
    }

    bool is_tls() const override { return true; }

    void async_tls_handshake(std::function<void(std::error_code)> callback) override {
      auto self = shared_from_this();
      stream_->async_handshake(asio::ssl::stream_base::server,
                                [callback](const asio_error_code &ec) {
                                  if(callback) {
#ifdef USE_STANDALONE_ASIO
                                    callback(ec);
#else
                                    callback(std::error_code(ec.message(), ec.category()));
#endif
                                  }
                                });
    }

    asio::ssl::stream<asio::ip::tcp::socket> &asio_stream() { return *stream_; }
    asio::ip::tcp::socket &lowest_layer() { return stream_->lowest_layer(); }
    asio::io_service &io_service() { return stream_->get_io_service(); }

  private:
    std::unique_ptr<asio::ssl::stream<asio::ip::tcp::socket>> stream_;
    asio::streambuf read_buffer_;
    asio::io_service::strand strand_;
  };

  // ═══════════════════════════════════════════════════════════════════════════
  //  AsioContext — the event loop
  // ═══════════════════════════════════════════════════════════════════════════
  class AsioContext : public IoContext {
  public:
    explicit AsioContext(std::size_t /*thread_pool_size*/)
        : acceptor_(new asio::ip::tcp::acceptor(io_service_)) {}

    void run() override {
      io_service_.run();
    }

    void stop() override {
      io_service_.stop();
    }

    void restart() override {
#if (defined(USE_STANDALONE_ASIO) && ASIO_VERSION >= 101200) || (!defined(USE_STANDALONE_ASIO) && BOOST_VERSION >= 106600)
      io_service_.restart();
#else
      io_service_.reset();
#endif
    }

    void post(std::function<void()> handler) override {
      io_service_.post(std::move(handler));
    }

    std::shared_ptr<IoSocket> create_socket() override {
      return std::make_shared<AsioSocket>(io_service_);
    }

    std::shared_ptr<IoSocket> create_tls_socket(void *ssl_context) override {
      if(!ssl_context)
        throw std::runtime_error("SSL context is null");
      auto *ctx = static_cast<asio::ssl::context *>(ssl_context);
      return std::make_shared<AsioTlsSocket>(io_service_, *ctx);
    }

    std::unique_ptr<IoTimer> create_timer() override {
      return std::unique_ptr<IoTimer>(new AsioTimer(io_service_));
    }

    std::error_code accept_start(unsigned short port, const std::string &address,
                                 bool reuse_address) override {
      asio_error_code ec;

      auto endpoint = asio::ip::tcp::endpoint(asio::ip::address::from_string(address, ec), port);
      if(ec) return std::error_code(ec.message(), ec.category());

      acceptor_->open(endpoint.protocol(), ec);
      if(ec) return std::error_code(ec.message(), ec.category());

      if(reuse_address) {
        acceptor_->set_option(asio::socket_base::reuse_address(true), ec);
        if(ec) return std::error_code(ec.message(), ec.category());
      }

      acceptor_->bind(endpoint, ec);
      if(ec) return std::error_code(ec.message(), ec.category());

      acceptor_->listen(asio::socket_base::max_connections, ec);
      if(ec) return std::error_code(ec.message(), ec.category());

      return std::error_code();
    }

    void accept_async(std::function<void(std::shared_ptr<IoSocket>, std::error_code)> callback) override {
      auto socket = std::make_shared<AsioSocket>(io_service_);
      acceptor_->async_accept(socket->asio_socket(),
                               [socket, callback](const asio_error_code &ec) {
                                 if(!ec) {
                                   std::error_code sec;
                                   socket->set_no_delay(true, sec);
                                 }
                                 if(callback) {
#ifdef USE_STANDALONE_ASIO
                                   callback(socket, ec);
#else
                                   callback(socket, std::error_code(ec.message(), ec.category()));
#endif
                                 }
                               });
    }

    void accept_stop() override {
      asio_error_code ec;
      acceptor_->close(ec);
    }

    void connect(const std::string &host, unsigned short port,
                 std::shared_ptr<IoSocket> socket,
                 std::function<void(std::error_code)> callback) override {
      auto asio_socket = std::dynamic_pointer_cast<AsioSocket>(socket);
      if(!asio_socket) {
        // Try TLS socket
        auto tls_socket = std::dynamic_pointer_cast<AsioTlsSocket>(socket);
        if(!tls_socket) {
          if(callback)
            callback(std::make_error_code(std::errc::invalid_argument));
          return;
        }
        resolve_and_connect(host, port, tls_socket->lowest_layer(), callback);
        return;
      }
      resolve_and_connect(host, port, asio_socket->asio_socket(), callback);
    }

    asio::io_service &asio_io_service() { return io_service_; }

  private:
    void resolve_and_connect(const std::string &host, unsigned short port,
                              asio::ip::tcp::socket &raw_socket,
                              std::function<void(std::error_code)> callback) {
      auto resolver = std::make_shared<asio::ip::tcp::resolver>(io_service_);
#if (defined(USE_STANDALONE_ASIO) && ASIO_VERSION >= 101200) || (!defined(USE_STANDALONE_ASIO) && BOOST_VERSION >= 106600)
      resolver->async_resolve(host, std::to_string(port),
                               [resolver, &raw_socket, callback](const asio_error_code &ec, asio::ip::tcp::resolver::results_type results) {
                                 if(ec) {
                                   if(callback) {
#ifdef USE_STANDALONE_ASIO
                                     callback(ec);
#else
                                     callback(std::error_code(ec.message(), ec.category()));
#endif
                                   }
                                   return;
                                 }
                                 asio::async_connect(raw_socket, results,
                                                      [callback](const asio_error_code &ec, const asio::ip::tcp::endpoint &) {
                                                        if(callback) {
#ifdef USE_STANDALONE_ASIO
                                                          callback(ec);
#else
                                                          callback(std::error_code(ec.message(), ec.category()));
#endif
                                                        }
                                                      });
                               });
#else
      asio::ip::tcp::resolver::query query(host, std::to_string(port));
      resolver->async_resolve(query,
                               [resolver, &raw_socket, callback](const asio_error_code &ec, asio::ip::tcp::resolver::iterator it) {
                                 if(ec) {
                                   if(callback) {
#ifdef USE_STANDALONE_ASIO
                                     callback(ec);
#else
                                     callback(std::error_code(ec.message(), ec.category()));
#endif
                                   }
                                   return;
                                 }
                                 asio::async_connect(raw_socket, it,
                                                      [callback](const asio_error_code &ec, asio::ip::tcp::resolver::iterator) {
                                                        if(callback) {
#ifdef USE_STANDALONE_ASIO
                                                          callback(ec);
#else
                                                          callback(std::error_code(ec.message(), ec.category()));
#endif
                                                        }
                                                      });
                               });
#endif
    }

    asio::io_service io_service_;
    std::unique_ptr<asio::ip::tcp::acceptor> acceptor_;
  };

  // ═══════════════════════════════════════════════════════════════════════════
  //  Factory functions
  // ═══════════════════════════════════════════════════════════════════════════
  std::unique_ptr<IoContext> create_io_context(std::size_t thread_pool_size) {
    return std::unique_ptr<IoContext>(new AsioContext(thread_pool_size));
  }

  std::unique_ptr<IoContext> create_io_context(IoBackend backend, std::size_t thread_pool_size) {
    switch(backend) {
    case IoBackend::Asio:
      return create_io_context(thread_pool_size);
    case IoBackend::Libuv:
      throw std::runtime_error("libuv backend not implemented");
    case IoBackend::Epoll:
      throw std::runtime_error("epoll backend not implemented");
    default:
      throw std::runtime_error("unknown I/O backend");
    }
  }

} // namespace SimpleWeb
