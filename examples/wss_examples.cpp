#include "simple_websocket/server.hpp"
#include "simple_websocket/client.hpp"

#include <iostream>
#include <thread>

// Note: WSS examples require OpenSSL and valid TLS certificates.
// This example shows the API usage pattern.

using namespace SimpleWeb;

int main() {
  std::cout << "WSS Example — requires TLS certificates to run." << std::endl;
  std::cout << "This demonstrates the API pattern for secure WebSocket." << std::endl;

  // ── WSS Server ─────────────────────────────────────────────────────────
  // ServerConfig server_config;
  // server_config.port = 8443;
  //
  // asio::ssl::context ssl_context(asio::ssl::context::sslv23);
  // ssl_context.use_certificate_chain_file("server.crt");
  // ssl_context.use_private_key_file("server.key", asio::ssl::context::pem);
  //
  // WebSocketSecureServer server(server_config, &ssl_context);
  // server.endpoint("^/echo/?$", ...);
  // server.start();

  // ── WSS Client ─────────────────────────────────────────────────────────
  // asio::ssl::context client_ssl_context(asio::ssl::context::sslv23);
  // client_ssl_context.set_verify_mode(asio::ssl::verify_none); // For self-signed
  //
  // WebSocketSecureClient client("localhost", 8443, "/echo", {}, &client_ssl_context);
  // client.on_open = [](auto conn) { ... };
  // client.start();

  std::cout << "Uncomment the code and provide certificates to run." << std::endl;
  return 0;
}
