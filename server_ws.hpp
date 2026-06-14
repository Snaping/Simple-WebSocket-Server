#ifndef SERVER_WS_HPP
#define SERVER_WS_HPP

#include "crypto.hpp"
#include "utility.hpp"

#include <array>
#include <atomic>
#include <iostream>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>

#ifdef USE_STANDALONE_ASIO
#include <asio.hpp>
#include <asio/steady_timer.hpp>
namespace SimpleWeb {
  using error_code = std::error_code;
  using errc = std::errc;
  namespace make_error_code = std;
} // namespace SimpleWeb
#else
#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>
namespace SimpleWeb {
  namespace asio = boost::asio;
  using error_code = boost::system::error_code;
  namespace errc = boost::system::errc;
  namespace make_error_code = boost::system::errc;
} // namespace SimpleWeb
#endif

// Late 2017 TODO: remove the following checks and always use std::regex
#ifdef USE_BOOST_REGEX
#include <boost/regex.hpp>
namespace SimpleWeb {
  namespace regex = boost;
}
#else
#include <regex>
namespace SimpleWeb {
  namespace regex = std;
}
#endif

namespace SimpleWeb {
  template <class socket_type>
  class SocketServer;

  template <class socket_type>
  class SocketServerBase {
  public:
    // Forward declaration so Connection can grant friendship to the centralized session manager,
    // which needs access to Connection's private liveness fields.
    class SessionManager;

    class Message : public std::istream {
      friend class SocketServerBase<socket_type>;

    public:
      unsigned char fin_rsv_opcode;
      std::size_t size() noexcept {
        return length;
      }

      /// Convenience function to return std::string. The stream buffer is consumed.
      std::string string() noexcept {
        try {
          std::string str;
          auto size = streambuf.size();
          str.resize(size);
          read(&str[0], static_cast<std::streamsize>(size));
          return str;
        }
        catch(...) {
          return std::string();
        }
      }

    private:
      Message() noexcept : std::istream(&streambuf), length(0) {}
      Message(unsigned char fin_rsv_opcode, std::size_t length) noexcept : std::istream(&streambuf), fin_rsv_opcode(fin_rsv_opcode), length(length) {}
      std::size_t length;
      asio::streambuf streambuf;
    };

    /// The buffer is not consumed during send operations.
    /// Do not alter while sending.
    class SendStream : public std::ostream {
      friend class SocketServerBase<socket_type>;

      asio::streambuf streambuf;

    public:
      SendStream() noexcept : std::ostream(&streambuf) {}

      /// Returns the size of the buffer
      std::size_t size() const noexcept {
        return streambuf.size();
      }
    };

    class Connection : public std::enable_shared_from_this<Connection> {
      friend class SocketServerBase<socket_type>;
      friend class SocketServer<socket_type>;
      friend class SessionManager;

    public:
      Connection(std::unique_ptr<socket_type> &&socket) noexcept : socket(std::move(socket)), timeout_idle(0), strand(this->socket->get_io_service()), closed(false) {}

      std::string method, path, query_string, http_version;

      CaseInsensitiveMultimap header;

      regex::smatch path_match;

      asio::ip::tcp::endpoint remote_endpoint;

      std::string remote_endpoint_address() noexcept {
        try {
          return remote_endpoint.address().to_string();
        }
        catch(...) {
          return std::string();
        }
      }

      unsigned short remote_endpoint_port() noexcept {
        return remote_endpoint.port();
      }

      /// Seconds since the last inbound frame on this connection (steady clock). 0 if no activity yet.
      long idle_seconds() const noexcept {
        auto ns = last_activity_ns.load(std::memory_order_relaxed);
        if(ns == 0)
          return 0;
        auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        return static_cast<long>((now - ns) / 1000000000LL);
      }

      /// False once the connection has been closed or flagged dead by missed heartbeats.
      bool is_alive() const noexcept {
        return !closed.load() && unanswered_pings.load() == 0;
      }

    private:
      template <typename... Args>
      Connection(std::shared_ptr<ScopeRunner> handler_runner, long timeout_idle, Args &&... args) noexcept
          : handler_runner(std::move(handler_runner)), socket(new socket_type(std::forward<Args>(args)...)), timeout_idle(timeout_idle), strand(socket->get_io_service()), closed(false) {}

      std::shared_ptr<ScopeRunner> handler_runner;

      std::unique_ptr<socket_type> socket; // Socket must be unique_ptr since asio::ssl::stream<asio::ip::tcp::socket> is not movable
      std::mutex socket_close_mutex;

      asio::streambuf read_buffer;
      std::shared_ptr<Message> fragmented_message;

      long timeout_idle;
      std::unique_ptr<asio::steady_timer> timer;
      std::mutex timer_mutex;

      // Liveness / heartbeat tracking (phase 1). Inert unless heartbeat is enabled in Config.
      std::atomic<long long> last_activity_ns{0};
      std::atomic<bool> awaiting_pong{false};
      std::atomic<std::size_t> unanswered_pings{0};
      std::chrono::steady_clock::time_point ping_sent_time;
      std::string ping_token;
      std::mutex ping_mutex;

      /// Records the time of the most recent inbound frame (used for idle/heartbeat decisions).
      void update_activity() noexcept {
        last_activity_ns.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
      }

      void close() noexcept {
        error_code ec;
        std::unique_lock<std::mutex> lock(socket_close_mutex); // The following operations seems to be needed to run sequentially
        socket->lowest_layer().shutdown(asio::ip::tcp::socket::shutdown_both, ec);
        socket->lowest_layer().close(ec);
      }

      void set_timeout(long seconds = -1) noexcept {
        bool use_timeout_idle = false;
        if(seconds == -1) {
          use_timeout_idle = true;
          seconds = timeout_idle;
        }

        std::unique_lock<std::mutex> lock(timer_mutex);

        if(seconds == 0) {
          timer = nullptr;
          return;
        }

        timer = std::unique_ptr<asio::steady_timer>(new asio::steady_timer(socket->get_io_service()));
        timer->expires_from_now(std::chrono::seconds(seconds));
        std::weak_ptr<Connection> connection_weak(this->shared_from_this()); // To avoid keeping Connection instance alive longer than needed
        timer->async_wait([connection_weak, use_timeout_idle](const error_code &ec) {
          if(!ec) {
            if(auto connection = connection_weak.lock()) {
              if(use_timeout_idle)
                connection->send_close(1000, "idle timeout"); // 1000=normal closure
              else
                connection->close();
            }
          }
        });
      }

      void cancel_timeout() noexcept {
        std::unique_lock<std::mutex> lock(timer_mutex);
        if(timer) {
          error_code ec;
          timer->cancel(ec);
        }
      }

      bool generate_handshake(const std::shared_ptr<asio::streambuf> &write_buffer) {
        std::ostream handshake(write_buffer.get());

        auto header_it = header.find("Sec-WebSocket-Key");
        if(header_it == header.end())
          return false;

        static auto ws_magic_string = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        auto sha1 = Crypto::sha1(header_it->second + ws_magic_string);

        handshake << "HTTP/1.1 101 Web Socket Protocol Handshake\r\n";
        handshake << "Upgrade: websocket\r\n";
        handshake << "Connection: Upgrade\r\n";
        handshake << "Sec-WebSocket-Accept: " << Crypto::Base64::encode(sha1) << "\r\n";
        handshake << "\r\n";

        return true;
      }

      asio::io_service::strand strand;

      class SendData {
      public:
        SendData(std::shared_ptr<SendStream> header_stream, std::shared_ptr<SendStream> message_stream,
                 std::function<void(const error_code)> &&callback) noexcept
            : header_stream(std::move(header_stream)), message_stream(std::move(message_stream)), callback(std::move(callback)) {}
        std::shared_ptr<SendStream> header_stream;
        std::shared_ptr<SendStream> message_stream;
        std::function<void(const error_code)> callback;
      };

      std::list<SendData> send_queue;

      void send_from_queue() {
        auto self = this->shared_from_this();
        strand.post([self]() {
          asio::async_write(*self->socket, self->send_queue.begin()->header_stream->streambuf, self->strand.wrap([self](const error_code &ec, std::size_t /*bytes_transferred*/) {
            auto lock = self->handler_runner->continue_lock();
            if(!lock)
              return;
            if(!ec) {
              asio::async_write(*self->socket, self->send_queue.begin()->message_stream->streambuf.data(), self->strand.wrap([self](const error_code &ec, std::size_t /*bytes_transferred*/) {
                auto lock = self->handler_runner->continue_lock();
                if(!lock)
                  return;
                auto send_queued = self->send_queue.begin();
                if(send_queued->callback)
                  send_queued->callback(ec);
                if(!ec) {
                  self->send_queue.erase(send_queued);
                  if(self->send_queue.size() > 0)
                    self->send_from_queue();
                }
                else
                  self->send_queue.clear();
              }));
            }
            else {
              auto send_queued = self->send_queue.begin();
              if(send_queued->callback)
                send_queued->callback(ec);
              self->send_queue.clear();
            }
          }));
        });
      }

      std::atomic<bool> closed;

      void read_remote_endpoint() noexcept {
        try {
          remote_endpoint = socket->lowest_layer().remote_endpoint();
        }
        catch(...) {
        }
      }

    public:
      /// fin_rsv_opcode: 129=one fragment, text, 130=one fragment, binary, 136=close connection.
      /// See http://tools.ietf.org/html/rfc6455#section-5.2 for more information
      void send(const std::shared_ptr<SendStream> &send_stream, const std::function<void(const error_code &)> &callback = nullptr,
                unsigned char fin_rsv_opcode = 129) {
        cancel_timeout();
        set_timeout();

        auto header_stream = std::make_shared<SendStream>();

        std::size_t length = send_stream->size();

        header_stream->put(static_cast<char>(fin_rsv_opcode));
        // Unmasked (first length byte<128)
        if(length >= 126) {
          std::size_t num_bytes;
          if(length > 0xffff) {
            num_bytes = 8;
            header_stream->put(127);
          }
          else {
            num_bytes = 2;
            header_stream->put(126);
          }

          for(std::size_t c = num_bytes - 1; c != static_cast<std::size_t>(-1); c--)
            header_stream->put((static_cast<unsigned long long>(length) >> (8 * c)) % 256);
        }
        else
          header_stream->put(static_cast<char>(length));

        auto self = this->shared_from_this();
        strand.post([self, header_stream, send_stream, callback]() {
          self->send_queue.emplace_back(header_stream, send_stream, callback);
          if(self->send_queue.size() == 1)
            self->send_from_queue();
        });
      }

      void send_close(int status, const std::string &reason = "", const std::function<void(const error_code &)> &callback = nullptr) {
        // Send close only once (in case close is initiated by server)
        if(closed)
          return;
        closed = true;

        auto send_stream = std::make_shared<SendStream>();

        send_stream->put(status >> 8);
        send_stream->put(status % 256);

        *send_stream << reason;

        // fin_rsv_opcode=136: message close
        send(send_stream, callback, 136);
      }

      /// Sends a WebSocket ping with the given payload and marks the connection as awaiting a pong (phase 1).
      void send_ping(const std::string &payload = std::string()) {
        {
          std::unique_lock<std::mutex> lock(ping_mutex);
          ping_token = payload;
          ping_sent_time = std::chrono::steady_clock::now();
          awaiting_pong.store(true);
        }
        auto ping_stream = std::make_shared<SendStream>();
        if(!payload.empty())
          *ping_stream << payload;
        send(ping_stream, nullptr, 137); // 137 = 0x89 = FIN | ping opcode
      }
    };

    /// Phase 1 canonical name for a session. `Connection` is kept as a compatibility alias.
    using WebSocketConnection = Connection;

    class Endpoint {
      friend class SocketServerBase<socket_type>;

    private:
      std::unordered_set<std::shared_ptr<Connection>> connections;
      std::mutex connections_mutex;

    public:
      std::function<void(std::shared_ptr<Connection>)> on_open;
      std::function<void(std::shared_ptr<Connection>, std::shared_ptr<Message>)> on_message;
      std::function<void(std::shared_ptr<Connection>, int, const std::string &)> on_close;
      std::function<void(std::shared_ptr<Connection>, const error_code &)> on_error;
      std::function<void(std::shared_ptr<Connection>)> on_ping;
      std::function<void(std::shared_ptr<Connection>)> on_pong;

      std::unordered_set<std::shared_ptr<Connection>> get_connections() noexcept {
        std::unique_lock<std::mutex> lock(connections_mutex);
        auto copy = connections;
        return copy;
      }
    };

    class Config {
      friend class SocketServerBase<socket_type>;

    private:
      Config(unsigned short port) noexcept : port(port) {}

    public:
      /// Port number to use. Defaults to 80 for HTTP and 443 for HTTPS. Set to 0 get an assigned port.
      unsigned short port;
      /// If io_service is not set, number of threads that the server will use when start() is called.
      /// Defaults to 1 thread.
      std::size_t thread_pool_size = 1;
      /// Timeout on request handling. Defaults to 5 seconds.
      long timeout_request = 5;
      /// Idle timeout. Defaults to no timeout.
      long timeout_idle = 0;
      /// Maximum size of incoming messages. Defaults to architecture maximum.
      /// Exceeding this limit will result in a message_size error code and the connection will be closed.
      std::size_t max_message_size = std::numeric_limits<std::size_t>::max();
      /// IPv4 address in dotted decimal form or IPv6 address in hexadecimal notation.
      /// If empty, the address will be any address.
      std::string address;
      /// Set to false to avoid binding the socket to an address that is already in use. Defaults to true.
      bool reuse_address = true;
      /// Heartbeat: seconds of inactivity before the server sends an automatic ping. 0 = disabled (default).
      long heartbeat_interval = 0;
      /// Heartbeat: seconds to await a matching pong before counting a missed beat. 0 = disabled (default).
      long pong_timeout = 0;
      /// Heartbeat: number of consecutive missed pongs before a connection is considered dead. Defaults to 1.
      std::size_t max_missed_pongs = 1;
      /// Graceful shutdown: maximum seconds to wait for connections to drain before forcing close. Defaults to 5.
      long drain_timeout = 5;
    };
    /// Set before calling start().
    Config config;

    /// Centralized session registry: heartbeat (ping/pong), idle reclamation, and graceful shutdown.
    /// All behavior is inert unless heartbeat_interval or timeout_idle is configured.
    class SessionManager {
      friend class SocketServerBase<socket_type>;

      SocketServerBase<socket_type> *server;
      mutable std::unordered_set<std::shared_ptr<Connection>> connections;
      mutable std::mutex connections_mutex;
      std::unique_ptr<asio::steady_timer> sweep_timer;
      std::mutex sweep_mutex;
      std::atomic<bool> running{false};
      std::atomic<unsigned long long> ping_counter{0};

      SessionManager(SocketServerBase<socket_type> *server) noexcept : server(server) {}

      void register_connection(const std::shared_ptr<Connection> &connection) const {
        std::unique_lock<std::mutex> lock(connections_mutex);
        connections.insert(connection);
      }
      void unregister_connection(const std::shared_ptr<Connection> &connection) const {
        std::unique_lock<std::mutex> lock(connections_mutex);
        connections.erase(connection);
      }

      bool sweep_enabled() const noexcept {
        return server->config.heartbeat_interval > 0 || server->config.timeout_idle > 0;
      }

      long sweep_period_seconds() const noexcept {
        long p = 0;
        auto consider = [&p](long v) {
          if(v > 0 && (p == 0 || v < p))
            p = v;
        };
        consider(server->config.heartbeat_interval);
        consider(server->config.timeout_idle);
        consider(server->config.pong_timeout);
        return p < 1 ? 1 : p;
      }

      void start() {
        if(!sweep_enabled())
          return;
        bool expected = false;
        if(running.compare_exchange_strong(expected, true))
          arm();
      }

      void arm() {
        std::unique_lock<std::mutex> lock(sweep_mutex);
        sweep_timer = std::unique_ptr<asio::steady_timer>(new asio::steady_timer(*server->io_service));
        sweep_timer->expires_from_now(std::chrono::seconds(sweep_period_seconds()));
        auto server_ptr = server;
        sweep_timer->async_wait([server_ptr](const error_code &ec) {
          if(ec)
            return;
          auto lock = server_ptr->handler_runner->continue_lock();
          if(!lock)
            return;
          server_ptr->sessions.sweep();
        });
      }

      void sweep() {
        std::vector<std::shared_ptr<Connection>> snapshot;
        {
          std::unique_lock<std::mutex> lock(connections_mutex);
          snapshot.assign(connections.begin(), connections.end());
        }
        auto now = std::chrono::steady_clock::now();
        for(auto &connection : snapshot) {
          // Idle reclamation: peer presumed alive, initiate a normal close handshake.
          if(server->config.timeout_idle > 0 && connection->idle_seconds() >= server->config.timeout_idle) {
            connection->send_close(1000, "idle timeout");
            continue;
          }
          if(server->config.heartbeat_interval <= 0)
            continue;
          // Outstanding ping: check the pong deadline.
          if(connection->awaiting_pong.load()) {
            std::chrono::steady_clock::time_point sent;
            {
              std::unique_lock<std::mutex> plock(connection->ping_mutex);
              sent = connection->ping_sent_time;
            }
            long waited = static_cast<long>(std::chrono::duration_cast<std::chrono::seconds>(now - sent).count());
            long deadline = server->config.pong_timeout > 0 ? server->config.pong_timeout : server->config.heartbeat_interval;
            if(waited >= deadline) {
              auto missed = connection->unanswered_pings.fetch_add(1) + 1;
              connection->awaiting_pong.store(false);
              if(missed >= server->config.max_missed_pongs) {
                // Peer presumed dead: best-effort close then force teardown so the read path reclaims it.
                connection->send_close(1001, "ping timeout");
                connection->close();
                continue;
              }
            }
          }
          // Idle long enough with no ping in flight: send a heartbeat ping.
          if(!connection->awaiting_pong.load() && connection->idle_seconds() >= server->config.heartbeat_interval)
            connection->send_ping(std::to_string(ping_counter.fetch_add(1)));
        }
        if(running.load())
          arm();
      }

      void stop() noexcept {
        running.store(false);
        std::unique_lock<std::mutex> lock(sweep_mutex);
        if(sweep_timer) {
          error_code ec;
          sweep_timer->cancel(ec);
        }
      }

      /// Drops all registered connections from the registry (does not close sockets).
      void clear() noexcept {
        std::unique_lock<std::mutex> lock(connections_mutex);
        connections.clear();
      }
    };

  private:
    class regex_orderable : public regex::regex {
      std::string str;

    public:
      regex_orderable(const char *regex_cstr) : regex::regex(regex_cstr), str(regex_cstr) {}
      regex_orderable(const std::string &regex_str) : regex::regex(regex_str), str(regex_str) {}
      bool operator<(const regex_orderable &rhs) const noexcept {
        return str < rhs.str;
      }
    };

  public:
    /// Warning: do not add or remove endpoints after start() is called
    std::map<regex_orderable, Endpoint> endpoint;

    /// If you know the server port in advance, use start() instead.
    /// Returns assigned port. If io_service is not set, an internal io_service is created instead.
    /// Call before accept_and_run().
    unsigned short bind() {
      asio::ip::tcp::endpoint endpoint;
      if(config.address.size() > 0)
        endpoint = asio::ip::tcp::endpoint(asio::ip::address::from_string(config.address), config.port);
      else
        endpoint = asio::ip::tcp::endpoint(asio::ip::tcp::v4(), config.port);

      if(!io_service) {
        io_service = std::make_shared<asio::io_service>();
        internal_io_service = true;
      }

      if(!acceptor)
        acceptor = std::unique_ptr<asio::ip::tcp::acceptor>(new asio::ip::tcp::acceptor(*io_service));
      acceptor->open(endpoint.protocol());
      acceptor->set_option(asio::socket_base::reuse_address(config.reuse_address));
      acceptor->bind(endpoint);

      after_bind();

      return acceptor->local_endpoint().port();
    }

    /// If you know the server port in advance, use start() instead.
    /// Accept requests, and if io_service was not set before calling bind(), run the internal io_service instead.
    /// Call after bind().
    void accept_and_run() {
      acceptor->listen();
      accept();

      // Arm the centralized heartbeat/idle sweep (inert unless configured in Config).
      sessions.start();

      if(internal_io_service) {
        if(io_service->stopped())
          io_service->reset();

        // If thread_pool_size>1, start m_io_service.run() in (thread_pool_size-1) threads for thread-pooling
        threads.clear();
        for(std::size_t c = 1; c < config.thread_pool_size; c++) {
          threads.emplace_back([this]() {
            this->io_service->run();
          });
        }

        // Main thread
        if(config.thread_pool_size > 0)
          io_service->run();

        // Wait for the rest of the threads, if any, to finish as well
        for(auto &t : threads)
          t.join();
      }
    }

    /// Start the server by calling bind() and accept_and_run()
    void start() {
      bind();
      accept_and_run();
    }

    /// Stop accepting new connections, and close current connections
    void stop() noexcept {
      if(acceptor) {
        error_code ec;
        acceptor->close(ec);

        // Cancel the heartbeat/idle sweep before tearing down connections.
        sessions.stop();

        for(auto &pair : endpoint) {
          std::unique_lock<std::mutex> lock(pair.second.connections_mutex);
          for(auto &connection : pair.second.connections)
            connection->close();
          pair.second.connections.clear();
        }
        sessions.clear();

        if(internal_io_service)
          io_service->stop();
      }
    }

    /// Stop accepting new connections
    void stop_accept() noexcept {
      if(acceptor) {
        error_code ec;
        acceptor->close(ec);
      }
    }

    /// Gracefully stop the server: stop accepting, send a WebSocket close handshake to every
    /// connection, then wait up to drain_timeout seconds for them to close before forcing the rest.
    /// Unlike stop(), this performs the RFC 6455 close handshake instead of an abrupt socket teardown.
    /// drain_timeout < 0 uses config.drain_timeout. Call from a thread other than the one running
    /// the io_service (the io_service must keep running so peers' close echoes are processed).
    void stop_gracefully(int status = 1001, const std::string &reason = "going away", long drain_timeout = -1) {
      if(drain_timeout < 0)
        drain_timeout = config.drain_timeout;

      // 1) Stop accepting new connections and halt the heartbeat sweep.
      stop_accept();
      sessions.stop();

      // 2) Initiate the close handshake on every live connection.
      for(auto &connection : get_connections())
        connection->send_close(status, reason);

      // 3) Wait for connections to drain (peers echo close -> connection_close unregisters them),
      //    polling without holding any lock, up to drain_timeout.
      auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(drain_timeout);
      while(!get_connections().empty() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

      // 4) Force-close anything that did not drain in time and release the registry.
      for(auto &pair : endpoint) {
        std::unique_lock<std::mutex> lock(pair.second.connections_mutex);
        for(auto &connection : pair.second.connections)
          connection->close();
        pair.second.connections.clear();
      }
      sessions.clear();

      if(internal_io_service)
        io_service->stop();
    }

    virtual ~SocketServerBase() noexcept {}

    std::unordered_set<std::shared_ptr<Connection>> get_connections() noexcept {
      std::unordered_set<std::shared_ptr<Connection>> all_connections;
      for(auto &e : endpoint) {
        std::unique_lock<std::mutex> lock(e.second.connections_mutex);
        all_connections.insert(e.second.connections.begin(), e.second.connections.end());
      }
      return all_connections;
    }

    /**
     * Upgrades a request, from for instance Simple-Web-Server, to a WebSocket connection.
     * The parameters are moved to the Connection object.
     * See also Server::on_upgrade in the Simple-Web-Server project.
     * The socket's io_service is used, thus running start() is not needed.
     *
     * Example use:
     * server.on_upgrade=[&socket_server] (auto socket, auto request) {
     *   auto connection=std::make_shared<SimpleWeb::SocketServer<SimpleWeb::WS>::Connection>(std::move(socket));
     *   connection->method=std::move(request->method);
     *   connection->path=std::move(request->path);
     *   connection->query_string=std::move(request->query_string);
     *   connection->http_version=std::move(request->http_version);
     *   connection->header=std::move(request->header);
     *   connection->remote_endpoint=std::move(*request->remote_endpoint);
     *   socket_server.upgrade(connection);
     * }
     */
    void upgrade(const std::shared_ptr<Connection> &connection) {
      connection->handler_runner = handler_runner;
      connection->timeout_idle = config.timeout_idle;
      write_handshake(connection);
    }

    /// If you have your own asio::io_service, store its pointer here before running start().
    std::shared_ptr<asio::io_service> io_service;

  protected:
    bool internal_io_service = false;

    std::unique_ptr<asio::ip::tcp::acceptor> acceptor;
    std::vector<std::thread> threads;

    std::shared_ptr<ScopeRunner> handler_runner;

    /// Phase 1: centralized session/heartbeat manager. Inert unless heartbeat/idle is configured.
    SessionManager sessions{this};

    SocketServerBase(unsigned short port) noexcept : config(port), handler_runner(new ScopeRunner()) {}

    virtual void after_bind() {}
    virtual void accept() = 0;

    void read_handshake(const std::shared_ptr<Connection> &connection) {
      connection->read_remote_endpoint();

      connection->set_timeout(config.timeout_request);
      asio::async_read_until(*connection->socket, connection->read_buffer, "\r\n\r\n", [this, connection](const error_code &ec, std::size_t /*bytes_transferred*/) {
        connection->cancel_timeout();
        auto lock = connection->handler_runner->continue_lock();
        if(!lock)
          return;
        if(!ec) {
          std::istream stream(&connection->read_buffer);
          if(RequestMessage::parse(stream, connection->method, connection->path, connection->query_string, connection->http_version, connection->header))
            write_handshake(connection);
        }
      });
    }

    void write_handshake(const std::shared_ptr<Connection> &connection) {
      for(auto &regex_endpoint : endpoint) {
        regex::smatch path_match;
        if(regex::regex_match(connection->path, path_match, regex_endpoint.first)) {
          auto write_buffer = std::make_shared<asio::streambuf>();

          if(connection->generate_handshake(write_buffer)) {
            connection->path_match = std::move(path_match);
            connection->set_timeout(config.timeout_request);
            asio::async_write(*connection->socket, *write_buffer, [this, connection, write_buffer, &regex_endpoint](const error_code &ec, std::size_t /*bytes_transferred*/) {
              connection->cancel_timeout();
              auto lock = connection->handler_runner->continue_lock();
              if(!lock)
                return;
              if(!ec) {
                connection_open(connection, regex_endpoint.second);
                read_message(connection, regex_endpoint.second);
              }
              else
                connection_error(connection, regex_endpoint.second, ec);
            });
          }
          return;
        }
      }
    }

    void read_message(const std::shared_ptr<Connection> &connection, Endpoint &endpoint) const {
      asio::async_read(*connection->socket, connection->read_buffer, asio::transfer_exactly(2), [this, connection, &endpoint](const error_code &ec, std::size_t bytes_transferred) {
        auto lock = connection->handler_runner->continue_lock();
        if(!lock)
          return;
        if(!ec) {
          if(bytes_transferred == 0) { // TODO: why does this happen sometimes?
            read_message(connection, endpoint);
            return;
          }
          std::istream stream(&connection->read_buffer);

          std::array<unsigned char, 2> first_bytes;
          stream.read((char *)&first_bytes[0], 2);

          unsigned char fin_rsv_opcode = first_bytes[0];

          // Close connection if unmasked message from client (protocol error)
          if(first_bytes[1] < 128) {
            const std::string reason("message from client not masked");
            connection->send_close(1002, reason);
            connection_close(connection, endpoint, 1002, reason);
            return;
          }

          std::size_t length = (first_bytes[1] & 127);

          if(length == 126) {
            // 2 next bytes is the size of content
            asio::async_read(*connection->socket, connection->read_buffer, asio::transfer_exactly(2), [this, connection, &endpoint, fin_rsv_opcode](const error_code &ec, std::size_t /*bytes_transferred*/) {
              auto lock = connection->handler_runner->continue_lock();
              if(!lock)
                return;
              if(!ec) {
                std::istream stream(&connection->read_buffer);

                std::array<unsigned char, 2> length_bytes;
                stream.read((char *)&length_bytes[0], 2);

                std::size_t length = 0;
                std::size_t num_bytes = 2;
                for(std::size_t c = 0; c < num_bytes; c++)
                  length += static_cast<std::size_t>(length_bytes[c]) << (8 * (num_bytes - 1 - c));

                read_message_content(connection, length, endpoint, fin_rsv_opcode);
              }
              else
                connection_error(connection, endpoint, ec);
            });
          }
          else if(length == 127) {
            // 8 next bytes is the size of content
            asio::async_read(*connection->socket, connection->read_buffer, asio::transfer_exactly(8), [this, connection, &endpoint, fin_rsv_opcode](const error_code &ec, std::size_t /*bytes_transferred*/) {
              auto lock = connection->handler_runner->continue_lock();
              if(!lock)
                return;
              if(!ec) {
                std::istream stream(&connection->read_buffer);

                std::array<unsigned char, 8> length_bytes;
                stream.read((char *)&length_bytes[0], 8);

                std::size_t length = 0;
                std::size_t num_bytes = 8;
                for(std::size_t c = 0; c < num_bytes; c++)
                  length += static_cast<std::size_t>(length_bytes[c]) << (8 * (num_bytes - 1 - c));

                read_message_content(connection, length, endpoint, fin_rsv_opcode);
              }
              else
                connection_error(connection, endpoint, ec);
            });
          }
          else
            read_message_content(connection, length, endpoint, fin_rsv_opcode);
        }
        else
          connection_error(connection, endpoint, ec);
      });
    }

    void read_message_content(const std::shared_ptr<Connection> &connection, std::size_t length, Endpoint &endpoint, unsigned char fin_rsv_opcode) const {
      if(length + (connection->fragmented_message ? connection->fragmented_message->length : 0) > config.max_message_size) {
        connection_error(connection, endpoint, make_error_code::make_error_code(errc::message_size));
        const int status = 1009;
        const std::string reason = "message too big";
        connection->send_close(status, reason);
        connection_close(connection, endpoint, status, reason);
        return;
      }
      asio::async_read(*connection->socket, connection->read_buffer, asio::transfer_exactly(4 + length), [this, connection, length, &endpoint, fin_rsv_opcode](const error_code &ec, std::size_t /*bytes_transferred*/) {
        auto lock = connection->handler_runner->continue_lock();
        if(!lock)
          return;
        if(!ec) {
          std::istream istream(&connection->read_buffer);

          // Read mask
          std::array<unsigned char, 4> mask;
          istream.read((char *)&mask[0], 4);

          std::shared_ptr<Message> message;

          // If fragmented message
          if((fin_rsv_opcode & 0x80) == 0 || (fin_rsv_opcode & 0x0f) == 0) {
            if(!connection->fragmented_message) {
              connection->fragmented_message = std::shared_ptr<Message>(new Message(fin_rsv_opcode, length));
              connection->fragmented_message->fin_rsv_opcode |= 0x80;
            }
            else
              connection->fragmented_message->length += length;
            message = connection->fragmented_message;
          }
          else
            message = std::shared_ptr<Message>(new Message(fin_rsv_opcode, length));
          std::ostream ostream(&message->streambuf);
          for(std::size_t c = 0; c < length; c++)
            ostream.put(istream.get() ^ mask[c % 4]);

          // Any inbound frame counts as liveness activity (phase 1)
          connection->update_activity();

          // If connection close
          if((fin_rsv_opcode & 0x0f) == 8) {
            connection->cancel_timeout();
            connection->set_timeout();

            int status = 0;
            if(length >= 2) {
              unsigned char byte1 = message->get();
              unsigned char byte2 = message->get();
              status = (static_cast<int>(byte1) << 8) + byte2;
            }

            auto reason = message->string();
            connection->send_close(status, reason);
            this->connection_close(connection, endpoint, status, reason);
          }
          // If ping
          else if((fin_rsv_opcode & 0x0f) == 9) {
            connection->cancel_timeout();
            connection->set_timeout();

            // Send pong
            auto empty_send_stream = std::make_shared<SendStream>();
            connection->send(empty_send_stream, nullptr, fin_rsv_opcode + 1);

            if(endpoint.on_ping)
              endpoint.on_ping(connection);

            // Next message
            this->read_message(connection, endpoint);
          }
          // If pong
          else if((fin_rsv_opcode & 0x0f) == 10) {
            connection->cancel_timeout();
            connection->set_timeout();

            // Correlate with an outstanding heartbeat ping (phase 1). Any inbound pong proves the peer
            // is alive, so we clear on any pong rather than matching ping_token: RFC 6455 says a compliant
            // peer echoes the ping payload, but this library's own auto-pong replies with an empty payload,
            // so requiring a token match would misfire and kill otherwise-live connections.
            if(connection->awaiting_pong.load()) {
              std::unique_lock<std::mutex> lock(connection->ping_mutex);
              connection->awaiting_pong.store(false);
              connection->unanswered_pings.store(0);
            }

            if(endpoint.on_pong)
              endpoint.on_pong(connection);

            // Next message
            this->read_message(connection, endpoint);
          }
          // If fragmented message and not final fragment
          else if((fin_rsv_opcode & 0x80) == 0) {
            // Next message
            this->read_message(connection, endpoint);
          }
          else {
            connection->cancel_timeout();
            connection->set_timeout();

            if(endpoint.on_message)
              endpoint.on_message(connection, message);

            // Next message
            // Only reset fragmented_message for non-control frames (control frames can be in between a fragmented message)
            connection->fragmented_message = nullptr;
            this->read_message(connection, endpoint);
          }
        }
        else
          this->connection_error(connection, endpoint, ec);
      });
    }

    void connection_open(const std::shared_ptr<Connection> &connection, Endpoint &endpoint) const {
      connection->cancel_timeout();
      connection->set_timeout();

      // Seed the liveness clock at open so a connection that opens and stays silent is still
      // eligible for heartbeat pings (idle_seconds() reports 0 until the first activity stamp).
      connection->update_activity();

      {
        std::unique_lock<std::mutex> lock(endpoint.connections_mutex);
        endpoint.connections.insert(connection);
      }
      // Mirror into the centralized registry that drives heartbeat/idle sweeps.
      sessions.register_connection(connection);

      if(endpoint.on_open)
        endpoint.on_open(connection);
    }

    void connection_close(const std::shared_ptr<Connection> &connection, Endpoint &endpoint, int status, const std::string &reason) const {
      connection->cancel_timeout();
      connection->set_timeout();

      {
        std::unique_lock<std::mutex> lock(endpoint.connections_mutex);
        endpoint.connections.erase(connection);
      }
      sessions.unregister_connection(connection);

      if(endpoint.on_close)
        endpoint.on_close(connection, status, reason);
    }

    void connection_error(const std::shared_ptr<Connection> &connection, Endpoint &endpoint, const error_code &ec) const {
      connection->cancel_timeout();
      connection->set_timeout();

      {
        std::unique_lock<std::mutex> lock(endpoint.connections_mutex);
        endpoint.connections.erase(connection);
      }
      sessions.unregister_connection(connection);

      if(endpoint.on_error)
        endpoint.on_error(connection, ec);
    }
  };

  template <class socket_type>
  class SocketServer : public SocketServerBase<socket_type> {};

  using WS = asio::ip::tcp::socket;

  template <>
  class SocketServer<WS> : public SocketServerBase<WS> {
  public:
    SocketServer() noexcept : SocketServerBase<WS>(80) {}

  protected:
    void accept() override {
      std::shared_ptr<Connection> connection(new Connection(handler_runner, config.timeout_idle, *io_service));

      acceptor->async_accept(*connection->socket, [this, connection](const error_code &ec) {
        auto lock = connection->handler_runner->continue_lock();
        if(!lock)
          return;
        // Immediately start accepting a new connection (if io_service hasn't been stopped)
        if(ec != asio::error::operation_aborted)
          accept();

        if(!ec) {
          asio::ip::tcp::no_delay option(true);
          connection->socket->set_option(option);

          read_handshake(connection);
        }
      });
    }
  };
} // namespace SimpleWeb

#endif /* SERVER_WS_HPP */
