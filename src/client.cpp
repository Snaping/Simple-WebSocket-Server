#include "simple_websocket/client.hpp"
#include "simple_websocket/handshake.hpp"
#include "simple_websocket/heartbeat.hpp"
#include "simple_websocket/io/io_context.hpp"

#include <sstream>

namespace SimpleWeb {

  // ═══════════════════════════════════════════════════════════════════════════
  //  WebSocketClient
  // ═══════════════════════════════════════════════════════════════════════════

  WebSocketClient::WebSocketClient(const std::string &host, unsigned short port,
                                    const std::string &path,
                                    ClientConfig config)
      : host_(host), port_(port), path_(path), config_(std::move(config)),
        handler_runner_(std::make_shared<ScopeRunner>()) {}

  WebSocketClient::~WebSocketClient() {
    stop();
  }

  void WebSocketClient::start() {
    create_io_context();
    connect_and_handshake();
    io_context_->run();
  }

  void WebSocketClient::stop() {
    handler_runner_->stop();

    {
      std::lock_guard<std::mutex> lock(connection_mutex_);
      if(connection_) {
        connection_->send_close(1000);
      }
    }

    io_context_->stop();
  }

  std::shared_ptr<WebSocketConnection> WebSocketClient::get_connection() const {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    return connection_;
  }

  void WebSocketClient::create_io_context() {
    io_context_ = SimpleWeb::create_io_context(1);
  }

  void WebSocketClient::connect_and_handshake() {
    auto socket = io_context_->create_socket();

    io_context_->connect(host_, port_, socket, [this, socket](std::error_code ec) {
      if(ec) {
        if(on_error) {
          auto conn = std::make_shared<WebSocketConnection>(
              socket, handler_runner_, io_context_.get(), config_.timeout_idle, config_.timeout_request,
              config_.max_message_size, true);
          on_error(conn, ec);
        }
        return;
      }

      perform_handshake(socket);
    });
  }

  void WebSocketClient::perform_handshake(std::shared_ptr<IoSocket> socket) {
    // Build extension offers
    std::vector<std::string> ext_offers;
    for(auto &ext : config_.requested_extensions) {
      if(ext) ext_offers.push_back(ext->generate_offer());
    }

    auto handshake_request = std::make_shared<std::string>();
    std::string nonce;
    *handshake_request = Handshake::build_upgrade_request(
        host_ + ":" + std::to_string(port_), path_,
        config_.header, config_.requested_subprotocols, ext_offers, nonce);

    socket->async_write(handshake_request->data(), handshake_request->size(),
                         [this, socket, handshake_request, nonce](std::error_code ec) {
      if(ec) {
        if(on_error) {
          auto conn = std::make_shared<WebSocketConnection>(
              socket, handler_runner_, io_context_.get(), config_.timeout_idle, config_.timeout_request,
              config_.max_message_size, true);
          on_error(conn, ec);
        }
        return;
      }

      auto response = std::make_shared<std::string>();
      socket->async_read_until(*response, "\r\n\r\n",
                                [this, socket, response, nonce](std::error_code ec, std::size_t /*bytes_transferred*/) {
        if(ec) {
          if(on_error) {
            auto conn = std::make_shared<WebSocketConnection>(
                socket, handler_runner_, config_.timeout_idle, config_.timeout_request,
                config_.max_message_size, true);
            on_error(conn, ec);
          }
          return;
        }

        auto lock = handler_runner_->continue_lock();
        if(!lock) return;

        // Validate server response
        auto result = Handshake::validate_response(*response, nonce);
        if(!result.success) {
          if(on_error) {
            auto conn = std::make_shared<WebSocketConnection>(
                socket, handler_runner_, config_.timeout_idle, config_.timeout_request,
                config_.max_message_size, true);
            on_error(conn, std::make_error_code(std::errc::protocol_error));
          }
          return;
        }

        // Take leftover data
        auto leftover = socket->take_buffered_data();

        // Create connection object
        auto conn = std::make_shared<WebSocketConnection>(
            socket, handler_runner_, config_.timeout_idle, config_.timeout_request,
            config_.max_message_size, true);
        conn->leftover_ = std::move(leftover);
        conn->selected_subprotocol = result.selected_subprotocol;

        // Set up active extensions
        for(auto &ext : config_.requested_extensions) {
          if(ext) {
            for(auto &negotiated : result.enabled_extensions) {
              if(negotiated.find(ext->name()) != std::string::npos) {
                ext->accept_offer(negotiated);
                conn->active_extensions.push_back(ext);
                break;
              }
            }
          }
        }

        // Set callbacks
        conn->on_open = on_open;
        conn->on_message = on_message;
        conn->on_close = on_close;
        conn->on_error = on_error;

        // Setup heartbeat
        if(config_.heartbeat_interval.count() > 0) {
          conn->heartbeat_ = std::make_unique<Heartbeat>(
              *conn, *io_context_, [conn]() {
            conn->send_close(1001, "heartbeat timeout");
          });
          conn->heartbeat_->set_interval(config_.heartbeat_interval);
          conn->heartbeat_->set_timeout(config_.heartbeat_timeout);
          conn->heartbeat_->start();
        }

        {
          std::lock_guard<std::mutex> lock(connection_mutex_);
          connection_ = conn;
        }

        // Invoke on_open
        if(conn->on_open) conn->on_open(conn);

        // Start read loop
        conn->read_message();
      });
    });
  }

  // ═══════════════════════════════════════════════════════════════════════════
  //  WebSocketSecureClient
  // ═══════════════════════════════════════════════════════════════════════════

  WebSocketSecureClient::WebSocketSecureClient(const std::string &host, unsigned short port,
                                                const std::string &path,
                                                ClientConfig config,
                                                void *ssl_context)
      : WebSocketClient(host, port == 80 ? 443 : port, path, std::move(config)),
        ssl_context_(ssl_context) {}

  void WebSocketSecureClient::create_io_context() {
    WebSocketClient::create_io_context();
  }

  void WebSocketSecureClient::connect_and_handshake() {
    auto socket = io_context_->create_tls_socket(ssl_context_);

    io_context_->connect(host_, port_, socket, [this, socket](std::error_code ec) {
      if(ec) {
        if(on_error) {
          auto conn = std::make_shared<WebSocketConnection>(
              socket, handler_runner_, io_context_.get(), config_.timeout_idle, config_.timeout_request,
              config_.max_message_size, true);
          on_error(conn, ec);
        }
        return;
      }

      // TLS handshake
      socket->async_tls_handshake([this, socket](std::error_code ec) {
        if(ec) {
          if(on_error) {
            auto conn = std::make_shared<WebSocketConnection>(
                socket, handler_runner_, config_.timeout_idle, config_.timeout_request,
                config_.max_message_size, true);
            on_error(conn, ec);
          }
          return;
        }

        perform_handshake(socket);
      });
    });
  }

} // namespace SimpleWeb
