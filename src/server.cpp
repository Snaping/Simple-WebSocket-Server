#include "simple_websocket/server.hpp"
#include "simple_websocket/handshake.hpp"
#include "simple_websocket/heartbeat.hpp"
#include "simple_websocket/io/io_context.hpp"

#include <sstream>

namespace SimpleWeb {

  // ═══════════════════════════════════════════════════════════════════════════
  //  WebSocketServer
  // ═══════════════════════════════════════════════════════════════════════════

  WebSocketServer::WebSocketServer(ServerConfig config)
      : config_(std::move(config)),
        handler_runner_(std::make_shared<ScopeRunner>()) {}

  WebSocketServer::~WebSocketServer() {
    stop();
  }

  void WebSocketServer::endpoint(const std::string &path_regex,
                                  std::function<void(std::shared_ptr<WebSocketConnection>)> on_open,
                                  std::function<void(std::shared_ptr<WebSocketConnection>, std::shared_ptr<Message>)> on_message,
                                  std::function<void(std::shared_ptr<WebSocketConnection>, int, const std::string &)> on_close,
                                  std::function<void(std::shared_ptr<WebSocketConnection>, const std::error_code &)> on_error) {
    Endpoint ep;
    ep.on_open = std::move(on_open);
    ep.on_message = std::move(on_message);
    ep.on_close = std::move(on_close);
    ep.on_error = std::move(on_error);
    endpoints_.emplace(regex_orderable(path_regex), std::move(ep));
  }

  void WebSocketServer::start() {
    create_io_context();
    session_manager_.set_io_context(io_context_.get());

    if(config_.session_idle_timeout.count() > 0) {
      session_manager_.set_idle_timeout(config_.session_idle_timeout);
      session_manager_.start_idle_monitor();
    }

    auto ec = io_context_->accept_start(config_.port, config_.address, config_.reuse_address);
    if(ec)
      throw std::runtime_error("Failed to start server: " + ec.message());

    accept_and_run();

    // Spawn worker threads
    for(std::size_t i = 1; i < config_.thread_pool_size; ++i) {
      threads_.emplace_back([this]() {
        io_context_->run();
      });
    }

    // Main thread also runs the event loop
    // (caller can call start() from a separate thread if non-blocking is needed)
  }

  void WebSocketServer::stop() {
    handler_runner_->stop();
    session_manager_.shutdown(std::chrono::seconds(0));
    io_context_->accept_stop();
    io_context_->stop();

    for(auto &t : threads_) {
      if(t.joinable()) t.join();
    }
    threads_.clear();
  }

  void WebSocketServer::stop_accept() {
    io_context_->accept_stop();
  }

  std::vector<std::shared_ptr<WebSocketConnection>> WebSocketServer::get_connections() const {
    return session_manager_.get_all();
  }

  void WebSocketServer::create_io_context() {
    io_context_ = SimpleWeb::create_io_context(config_.thread_pool_size);
  }

  void WebSocketServer::accept_and_run() {
    io_context_->accept_async([this](std::shared_ptr<IoSocket> socket, std::error_code ec) {
      if(ec) return; // Accept error or acceptor closed

      read_handshake(socket);
      accept_and_run(); // Continue accepting
    });
  }

  void WebSocketServer::read_handshake(std::shared_ptr<IoSocket> socket) {
    auto handshake_str = std::make_shared<std::string>();
    socket->async_read_until(*handshake_str, "\r\n\r\n",
                              [this, socket, handshake_str](std::error_code ec, std::size_t bytes_transferred) {
      if(ec) return;

      auto lock = handler_runner_->continue_lock();
      if(!lock) return;

      // Parse the HTTP upgrade request
      HandshakeRequest request;
      std::istringstream stream(*handshake_str);
      if(!RequestMessage::parse(stream, request.method, request.path,
                                 request.query_string, request.http_version,
                                 request.header)) {
        return; // Invalid request
      }

      // Take any leftover data from the socket buffer
      auto leftover = socket->take_buffered_data();

      // Create connection object
      auto conn = std::shared_ptr<WebSocketConnection>(new WebSocketConnection(
          socket, handler_runner_, io_context_.get(), config_.timeout_idle, config_.timeout_request,
          config_.max_message_size, false));

      // Store leftover data
      conn->leftover_ = std::move(leftover);

      // Fill connection metadata
      conn->method = request.method;
      conn->path = request.path;
      conn->query_string = request.query_string;
      conn->http_version = request.http_version;
      conn->header = request.header;

      // Find matching endpoint
      Endpoint *matched_ep = nullptr;
      for(auto &ep_pair : endpoints_) {
        std::smatch match;
        if(std::regex_match(conn->path, match, ep_pair.first)) {
          conn->path_match = match;
          matched_ep = &ep_pair.second;
          break;
        }
      }

      if(!matched_ep) {
        // No matching endpoint, reject
        return;
      }

      // Process handshake (subprotocol negotiation, extension negotiation)
      std::vector<std::string> ext_offers;
      for(auto &ext : config_.supported_extensions) {
        if(ext) ext_offers.push_back(ext->generate_offer());
      }

      auto result = Handshake::process_server_handshake(
          request, config_.supported_subprotocols, ext_offers);

      if(!result.success) {
        return; // Handshake failed
      }

      // Store negotiation results
      conn->selected_subprotocol = result.selected_subprotocol;

      // Generate and send 101 response
      auto key_it = request.header.find("Sec-WebSocket-Key");
      std::string response = Handshake::generate_response(result, key_it->second);

      socket->async_write(response.data(), response.size(),
                           [this, conn, matched_ep, result](std::error_code ec) {
        if(ec) {
          if(conn->on_error) conn->on_error(conn, ec);
          return;
        }

        // Set up active extensions
        for(auto &ext : config_.supported_extensions) {
          if(ext) {
            // Find the matching negotiated extension
            for(auto &negotiated : result.enabled_extensions) {
              if(negotiated.find(ext->name()) != std::string::npos) {
                ext->accept_offer(negotiated);
                conn->active_extensions.push_back(ext);
                break;
              }
            }
          }
        }

        // Setup heartbeat if configured
        if(config_.heartbeat_interval.count() > 0) {
          conn->heartbeat_ = std::make_unique<Heartbeat>(
              *conn, *io_context_, [conn]() {
            conn->send_close(1001, "heartbeat timeout");
          });
          conn->heartbeat_->set_interval(config_.heartbeat_interval);
          conn->heartbeat_->set_timeout(config_.heartbeat_timeout);
          conn->heartbeat_->start();
        }

        connection_open(conn, *matched_ep);

        // Start read loop
        conn->read_message();
      });
    });
  }

  void WebSocketServer::write_handshake(std::shared_ptr<WebSocketConnection> /*conn*/,
                                         const HandshakeRequest & /*request*/) {
    // Handshake writing is done inline in read_handshake
  }

  void WebSocketServer::connection_open(std::shared_ptr<WebSocketConnection> conn,
                                         Endpoint &ep) {
    ep.insert_connection(conn);
    session_manager_.register_connection(conn);

    // Set connection callbacks from endpoint
    conn->on_open = ep.on_open;
    conn->on_message = ep.on_message;
    conn->on_close = ep.on_close;
    conn->on_error = ep.on_error;

    if(conn->on_open)
      conn->on_open(conn);
  }

  void WebSocketServer::connection_close(std::shared_ptr<WebSocketConnection> conn,
                                          Endpoint *ep) {
    if(ep) ep->erase_connection(conn);
    session_manager_.unregister_connection(conn->id());
  }

  // ═══════════════════════════════════════════════════════════════════════════
  //  WebSocketSecureServer
  // ═══════════════════════════════════════════════════════════════════════════

  WebSocketSecureServer::WebSocketSecureServer(ServerConfig config, void *ssl_context)
      : WebSocketServer(std::move(config)), ssl_context_(ssl_context) {
    if(!ssl_context_)
      throw std::runtime_error("SSL context is required for WSS server");
    config_.port = (config_.port == 80) ? 443 : config_.port;
  }

  void WebSocketSecureServer::create_io_context() {
    WebSocketServer::create_io_context();
  }

  void WebSocketSecureServer::accept_and_run() {
    io_context_->accept_async([this](std::shared_ptr<IoSocket> socket, std::error_code ec) {
      if(ec) return;

      // Create a TLS socket wrapping the accepted TCP socket
      auto tls_socket = io_context_->create_tls_socket(ssl_context_);

      // Perform TLS handshake, then proceed with WebSocket handshake
      tls_socket->async_tls_handshake([this, tls_socket](std::error_code ec) {
        if(ec) return; // TLS handshake failed
        read_handshake(tls_socket);
      });

      accept_and_run(); // Continue accepting
    });
  }

} // namespace SimpleWeb
