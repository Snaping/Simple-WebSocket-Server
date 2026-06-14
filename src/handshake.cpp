#include "simple_websocket/handshake.hpp"
#include "simple_websocket/crypto.hpp"

#include <algorithm>
#include <random>
#include <sstream>

namespace SimpleWeb {

  std::string Handshake::build_upgrade_request(const std::string &host,
                                                const std::string &path,
                                                const CaseInsensitiveMultimap &extra_headers,
                                                const std::vector<std::string> &subprotocols,
                                                const std::vector<std::string> &extension_offers,
                                                std::string &out_nonce) {
    // Generate 16-byte random nonce
    std::array<unsigned char, 16> nonce_bytes;
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<unsigned int> dist(0, 255);
    for(auto &b : nonce_bytes)
      b = static_cast<unsigned char>(dist(gen));

    out_nonce = std::string(nonce_bytes.begin(), nonce_bytes.end());
    std::string nonce_base64 = Crypto::Base64::encode(out_nonce);

    std::ostringstream request;
    request << "GET " << path << " HTTP/1.1\r\n";
    request << "Host: " << host << "\r\n";
    request << "Upgrade: websocket\r\n";
    request << "Connection: Upgrade\r\n";
    request << "Sec-WebSocket-Key: " << nonce_base64 << "\r\n";
    request << "Sec-WebSocket-Version: 13\r\n";

    if(!subprotocols.empty()) {
      request << "Sec-WebSocket-Protocol: ";
      for(std::size_t i = 0; i < subprotocols.size(); ++i) {
        if(i > 0) request << ", ";
        request << subprotocols[i];
      }
      request << "\r\n";
    }

    if(!extension_offers.empty()) {
      request << "Sec-WebSocket-Extensions: ";
      for(std::size_t i = 0; i < extension_offers.size(); ++i) {
        if(i > 0) request << ", ";
        request << extension_offers[i];
      }
      request << "\r\n";
    }

    // Add extra headers
    for(auto &header : extra_headers) {
      request << header.first << ": " << header.second << "\r\n";
    }

    request << "\r\n";
    return request.str();
  }

  HandshakeResult Handshake::process_server_handshake(const HandshakeRequest &request,
                                                       const std::vector<std::string> &supported_subprotocols,
                                                       const std::vector<std::string> &extension_offers) {
    HandshakeResult result;

    // Validate required headers
    auto upgrade_it = request.header.find("Upgrade");
    auto connection_it = request.header.find("Connection");
    auto key_it = request.header.find("Sec-WebSocket-Key");
    auto version_it = request.header.find("Sec-WebSocket-Version");

    if(upgrade_it == request.header.end() ||
       !case_insensitive_equal(upgrade_it->second, "websocket")) {
      result.success = false;
      result.status_code = 400;
      result.error_reason = "Missing or invalid Upgrade header";
      return result;
    }

    if(key_it == request.header.end()) {
      result.success = false;
      result.status_code = 400;
      result.error_reason = "Missing Sec-WebSocket-Key header";
      return result;
    }

    if(version_it == request.header.end() || version_it->second != "13") {
      result.success = false;
      result.status_code = 400;
      result.error_reason = "Missing or unsupported Sec-WebSocket-Version";
      return result;
    }

    result.success = true;
    result.status_code = 101;

    // Negotiate subprotocol
    auto proto_it = request.header.find("Sec-WebSocket-Protocol");
    if(proto_it != request.header.end() && !supported_subprotocols.empty()) {
      result.selected_subprotocol = negotiate_subprotocol(proto_it->second, supported_subprotocols);
    }

    // Negotiate extensions
    auto ext_it = request.header.find("Sec-WebSocket-Extensions");
    if(ext_it != request.header.end() && !extension_offers.empty()) {
      result.enabled_extensions = negotiate_extensions(ext_it->second, extension_offers);
    }

    return result;
  }

  std::string Handshake::generate_response(const HandshakeResult &result,
                                            const std::string &sec_websocket_key) {
    static const auto ws_magic_string = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto sha1 = Crypto::sha1(sec_websocket_key + ws_magic_string);
    auto accept_value = Crypto::Base64::encode(sha1);

    std::ostringstream response;
    response << "HTTP/1.1 101 Web Socket Protocol Handshake\r\n";
    response << "Upgrade: websocket\r\n";
    response << "Connection: Upgrade\r\n";
    response << "Sec-WebSocket-Accept: " << accept_value << "\r\n";

    if(!result.selected_subprotocol.empty()) {
      response << "Sec-WebSocket-Protocol: " << result.selected_subprotocol << "\r\n";
    }

    if(!result.enabled_extensions.empty()) {
      response << "Sec-WebSocket-Extensions: ";
      for(std::size_t i = 0; i < result.enabled_extensions.size(); ++i) {
        if(i > 0) response << ", ";
        response << result.enabled_extensions[i];
      }
      response << "\r\n";
    }

    response << "\r\n";
    return response.str();
  }

  HandshakeResult Handshake::validate_response(const std::string &response_raw,
                                                const std::string &expected_nonce) {
    HandshakeResult result;

    std::istringstream stream(response_raw);
    std::string version, status_code_str;
    CaseInsensitiveMultimap headers;

    if(!ResponseMessage::parse(stream, version, status_code_str, headers)) {
      result.success = false;
      result.error_reason = "Failed to parse HTTP response";
      return result;
    }

    result.status_code = std::stoi(status_code_str);

    if(result.status_code != 101) {
      result.success = false;
      result.error_reason = "Expected status 101, got " + status_code_str;
      return result;
    }

    // Verify Sec-WebSocket-Accept
    static const auto ws_magic_string = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto expected_sha1 = Crypto::sha1(Crypto::Base64::encode(expected_nonce) + ws_magic_string);
    auto expected_accept = Crypto::Base64::encode(expected_sha1);

    auto accept_it = headers.find("Sec-WebSocket-Accept");
    if(accept_it == headers.end() || accept_it->second != expected_accept) {
      result.success = false;
      result.error_reason = "Invalid Sec-WebSocket-Accept value";
      return result;
    }

    result.success = true;
    result.response_headers = std::move(headers);

    // Extract negotiated subprotocol
    auto proto_it = result.response_headers.find("Sec-WebSocket-Protocol");
    if(proto_it != result.response_headers.end()) {
      result.selected_subprotocol = proto_it->second;
    }

    // Extract negotiated extensions
    auto ext_it = result.response_headers.find("Sec-WebSocket-Extensions");
    if(ext_it != result.response_headers.end()) {
      // Parse comma-separated extension list
      std::istringstream ext_stream(ext_it->second);
      std::string ext;
      while(std::getline(ext_stream, ext, ',')) {
        // Trim whitespace
        auto start = ext.find_first_not_of(" \t");
        auto end = ext.find_last_not_of(" \t");
        if(start != std::string::npos)
          result.enabled_extensions.push_back(ext.substr(start, end - start + 1));
      }
    }

    return result;
  }

  std::string Handshake::negotiate_subprotocol(const std::string &client_protocols,
                                                const std::vector<std::string> &server_supported) {
    // Parse client's comma-separated protocol list
    std::istringstream stream(client_protocols);
    std::string protocol;
    while(std::getline(stream, protocol, ',')) {
      // Trim whitespace
      auto start = protocol.find_first_not_of(" \t");
      auto end = protocol.find_last_not_of(" \t");
      if(start == std::string::npos) continue;
      protocol = protocol.substr(start, end - start + 1);

      // Check if server supports this protocol
      for(auto &supported : server_supported) {
        if(supported == protocol)
          return protocol;
      }
    }
    return std::string();
  }

  std::vector<std::string> Handshake::negotiate_extensions(const std::string &client_extensions,
                                                            const std::vector<std::string> &server_supported) {
    std::vector<std::string> negotiated;

    // Parse comma-separated extension offers
    std::istringstream stream(client_extensions);
    std::string ext;
    while(std::getline(stream, ext, ',')) {
      auto start = ext.find_first_not_of(" \t");
      auto end = ext.find_last_not_of(" \t");
      if(start == std::string::npos) continue;
      ext = ext.substr(start, end - start + 1);

      // Extract extension name (before semicolon)
      auto semi_pos = ext.find(';');
      std::string ext_name = (semi_pos != std::string::npos) ? ext.substr(0, semi_pos) : ext;
      // Trim name
      auto name_end = ext_name.find_last_not_of(" \t");
      if(name_end != std::string::npos)
        ext_name = ext_name.substr(0, name_end + 1);

      for(auto &supported : server_supported) {
        auto sup_semi = supported.find(';');
        std::string sup_name = (sup_semi != std::string::npos) ? supported.substr(0, sup_semi) : supported;
        auto sup_name_end = sup_name.find_last_not_of(" \t");
        if(sup_name_end != std::string::npos)
          sup_name = sup_name.substr(0, sup_name_end + 1);

        if(ext_name == sup_name) {
          negotiated.push_back(ext);
          break;
        }
      }
    }

    return negotiated;
  }

} // namespace SimpleWeb
