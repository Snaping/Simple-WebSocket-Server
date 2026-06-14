#include "simple_websocket/handshake.hpp"
#include "simple_websocket/crypto.hpp"

#include <cassert>
#include <iostream>
#include <string>

using namespace SimpleWeb;

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) \
  std::cout << "  " << name << "... "; \
  try {

#define PASS \
    std::cout << "PASS" << std::endl; \
    tests_passed++; \
  } catch(const std::exception &e) { \
    std::cout << "FAIL: " << e.what() << std::endl; \
    tests_failed++; \
  }

#define ASSERT(cond) \
  if(!(cond)) throw std::runtime_error("Assertion failed: " #cond);

void test_build_upgrade_request() {
  TEST("build upgrade request")
    std::string nonce;
    CaseInsensitiveMultimap extra;
    auto req = Handshake::build_upgrade_request(
        "localhost:8080", "/echo", extra, {}, {}, nonce);

    ASSERT(req.find("GET /echo HTTP/1.1\r\n") != std::string::npos);
    ASSERT(req.find("Host: localhost:8080\r\n") != std::string::npos);
    ASSERT(req.find("Upgrade: websocket\r\n") != std::string::npos);
    ASSERT(req.find("Connection: Upgrade\r\n") != std::string::npos);
    ASSERT(req.find("Sec-WebSocket-Key: ") != std::string::npos);
    ASSERT(req.find("Sec-WebSocket-Version: 13\r\n") != std::string::npos);
    ASSERT(!nonce.empty());
  PASS
}

void test_build_upgrade_with_subprotocols() {
  TEST("build upgrade request with subprotocols")
    std::string nonce;
    CaseInsensitiveMultimap extra;
    std::vector<std::string> subs = {"chat", "superchat"};
    auto req = Handshake::build_upgrade_request(
        "localhost", "/ws", extra, subs, {}, nonce);

    ASSERT(req.find("Sec-WebSocket-Protocol: chat, superchat\r\n") != std::string::npos);
  PASS
}

void test_build_upgrade_with_extensions() {
  TEST("build upgrade request with extensions")
    std::string nonce;
    CaseInsensitiveMultimap extra;
    std::vector<std::string> exts = {"permessage-deflate"};
    auto req = Handshake::build_upgrade_request(
        "localhost", "/ws", extra, {}, exts, nonce);

    ASSERT(req.find("Sec-WebSocket-Extensions: permessage-deflate\r\n") != std::string::npos);
  PASS
}

void test_process_server_handshake_valid() {
  TEST("process valid server handshake")
    HandshakeRequest request;
    request.method = "GET";
    request.path = "/echo";
    request.http_version = "1.1";
    request.header.emplace("Upgrade", "websocket");
    request.header.emplace("Connection", "Upgrade");
    request.header.emplace("Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ==");
    request.header.emplace("Sec-WebSocket-Version", "13");

    auto result = Handshake::process_server_handshake(request, {}, {});

    ASSERT(result.success == true);
    ASSERT(result.status_code == 101);
  PASS
}

void test_process_server_handshake_missing_key() {
  TEST("process handshake with missing key")
    HandshakeRequest request;
    request.method = "GET";
    request.header.emplace("Upgrade", "websocket");
    request.header.emplace("Sec-WebSocket-Version", "13");

    auto result = Handshake::process_server_handshake(request, {}, {});

    ASSERT(result.success == false);
    ASSERT(result.error_reason.find("Sec-WebSocket-Key") != std::string::npos);
  PASS
}

void test_negotiate_subprotocol() {
  TEST("negotiate subprotocol")
    auto result = Handshake::negotiate_subprotocol(
        "chat, superchat", {"superchat", "chat"});

    // Server prefers "superchat", but client listed "chat" first.
    // We match first client-requested that server supports.
    ASSERT(result == "chat");
  PASS
}

void test_negotiate_subprotocol_no_match() {
  TEST("negotiate subprotocol - no match")
    auto result = Handshake::negotiate_subprotocol(
        "chat, superchat", {"binary"});

    ASSERT(result.empty());
  PASS
}

void test_negotiate_extensions() {
  TEST("negotiate extensions")
    auto result = Handshake::negotiate_extensions(
        "permessage-deflate; client_max_window_bits", {"permessage-deflate"});

    ASSERT(result.size() == 1);
    ASSERT(result[0].find("permessage-deflate") != std::string::npos);
  PASS
}

void test_generate_response() {
  TEST("generate handshake response")
    HandshakeResult result;
    result.success = true;
    result.status_code = 101;

    // Known test vector from RFC 6455
    std::string key = "dGhlIHNhbXBsZSBub25jZQ==";
    auto response = Handshake::generate_response(result, key);

    ASSERT(response.find("HTTP/1.1 101") != std::string::npos);
    ASSERT(response.find("Upgrade: websocket\r\n") != std::string::npos);
    ASSERT(response.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);
  PASS
}

void test_validate_response() {
  TEST("validate handshake response")
    // Build a valid response
    std::string nonce = "the sample nonce";  // Will be Base64 encoded
    std::string nonce_b64 = Crypto::Base64::encode(nonce);
    static const auto ws_magic = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto accept = Crypto::Base64::encode(Crypto::sha1(nonce_b64 + ws_magic));

    std::string response = "HTTP/1.1 101 Switching Protocols\r\n"
                           "Upgrade: websocket\r\n"
                           "Connection: Upgrade\r\n"
                           "Sec-WebSocket-Accept: " + accept + "\r\n"
                           "\r\n";

    auto result = Handshake::validate_response(response, nonce);
    ASSERT(result.success == true);
    ASSERT(result.status_code == 101);
  PASS
}

int main() {
  std::cout << "=== Handshake Tests ===" << std::endl;

  test_build_upgrade_request();
  test_build_upgrade_with_subprotocols();
  test_build_upgrade_with_extensions();
  test_process_server_handshake_valid();
  test_process_server_handshake_missing_key();
  test_negotiate_subprotocol();
  test_negotiate_subprotocol_no_match();
  test_negotiate_extensions();
  test_generate_response();
  test_validate_response();

  std::cout << std::endl;
  std::cout << "Results: " << tests_passed << " passed, " << tests_failed << " failed" << std::endl;
  return tests_failed > 0 ? 1 : 0;
}
