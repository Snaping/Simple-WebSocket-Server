#include "simple_websocket/server.hpp"
#include "simple_websocket/client.hpp"

#include <iostream>
#include <thread>

using namespace SimpleWeb;

int main() {
  // ── Server ─────────────────────────────────────────────────────────────
  ServerConfig server_config;
  server_config.port = 8080;
  server_config.thread_pool_size = 4;

  WebSocketServer server(server_config);

  // Echo endpoint
  server.endpoint("^/echo/?$",
    [](std::shared_ptr<WebSocketConnection> conn) {
      std::cout << "Server: Opened connection " << conn->id()
                << " from " << conn->remote_address() << std::endl;
    },
    [](std::shared_ptr<WebSocketConnection> conn, std::shared_ptr<Message> message) {
      auto msg = message->string();
      std::cout << "Server: Message received: " << msg << std::endl;
      // Echo back
      auto send_stream = std::make_shared<SendStream>();
      *send_stream << msg;
      conn->send(send_stream, [](const std::error_code &ec) {
        if(ec)
          std::cout << "Server: Error sending message: " << ec.message() << std::endl;
      });
    },
    [](std::shared_ptr<WebSocketConnection> conn, int status, const std::string &reason) {
      std::cout << "Server: Closed connection " << conn->id()
                << " with status " << status
                << (reason.empty() ? "" : " (" + reason + ")") << std::endl;
    },
    [](std::shared_ptr<WebSocketConnection> /*conn*/, const std::error_code &ec) {
      std::cout << "Server: Error: " << ec.message() << std::endl;
    });

  // Echo thrice endpoint — demonstrates send queueing
  server.endpoint("^/echo_thrice/?$",
    [](std::shared_ptr<WebSocketConnection> /*conn*/) {},
    [](std::shared_ptr<WebSocketConnection> conn, std::shared_ptr<Message> message) {
      auto msg = message->string();
      for(int i = 0; i < 3; ++i) {
        auto send_stream = std::make_shared<SendStream>();
        *send_stream << msg;
        conn->send(send_stream);
      }
    });

  // Echo all endpoint — broadcasts to all connected clients
  server.endpoint("^/echo_all/?$",
    [](std::shared_ptr<WebSocketConnection> /*conn*/) {},
    [&server](std::shared_ptr<WebSocketConnection> /*conn*/, std::shared_ptr<Message> message) {
      auto msg = message->string();
      for(auto &c : server.get_connections()) {
        auto send_stream = std::make_shared<SendStream>();
        *send_stream << msg;
        c->send(send_stream);
      }
    });

  // Start server in a separate thread
  std::thread server_thread([&server]() {
    server.start();
  });

  // Give server time to start
  std::this_thread::sleep_for(std::chrono::seconds(1));

  // ── Client ─────────────────────────────────────────────────────────────
  WebSocketClient client("localhost", 8080, "/echo");

  client.on_open = [](std::shared_ptr<WebSocketConnection> conn) {
    std::cout << "Client: Opened connection" << std::endl;
    auto send_stream = std::make_shared<SendStream>();
    *send_stream << "Hello";
    conn->send(send_stream, [](const std::error_code &ec) {
      if(ec)
        std::cout << "Client: Error sending: " << ec.message() << std::endl;
    });
  };

  client.on_message = [](std::shared_ptr<WebSocketConnection> conn, std::shared_ptr<Message> message) {
    std::cout << "Client: Message received: " << message->string() << std::endl;
    // Send close
    conn->send_close(1000);
  };

  client.on_close = [](std::shared_ptr<WebSocketConnection> /*conn*/, int status, const std::string &reason) {
    std::cout << "Client: Closed connection with status " << status
              << (reason.empty() ? "" : " (" + reason + ")") << std::endl;
  };

  client.on_error = [](std::shared_ptr<WebSocketConnection> /*conn*/, const std::error_code &ec) {
    std::cout << "Client: Error: " << ec.message() << std::endl;
  };

  client.start();

  server_thread.join();
  return 0;
}
