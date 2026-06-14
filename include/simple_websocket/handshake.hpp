#ifndef SIMPLE_WEBSOCKET_HANDSHAKE_HPP
#define SIMPLE_WEBSOCKET_HANDSHAKE_HPP

#include "simple_websocket/utility.hpp"

#include <string>
#include <vector>

namespace SimpleWeb {

  /// Parsed WebSocket upgrade request (from client to server).
  struct HandshakeRequest {
    std::string method;
    std::string path;
    std::string query_string;
    std::string http_version;
    CaseInsensitiveMultimap header;
  };

  /// Result of a WebSocket handshake (server response or client validation).
  struct HandshakeResult {
    bool success = false;
    int status_code = 0;
    CaseInsensitiveMultimap response_headers;
    std::string selected_subprotocol;
    std::vector<std::string> enabled_extensions;
    std::string error_reason;
  };

  /// WebSocket handshake utilities.
  class Handshake {
  public:
    /// Build an HTTP upgrade request for WebSocket connection.
    ///
    /// @param host           Target host (for Host header).
    /// @param path           Request path.
    /// @param extra_headers  Additional headers to include.
    /// @param subprotocols   Requested subprotocols (Sec-WebSocket-Protocol).
    /// @param extension_offers Extension offers (Sec-WebSocket-Extensions).
    /// @param out_nonce      Output: the generated Sec-WebSocket-Key nonce (Base64).
    /// @return Complete HTTP request string.
    static std::string build_upgrade_request(const std::string &host,
                                              const std::string &path,
                                              const CaseInsensitiveMultimap &extra_headers,
                                              const std::vector<std::string> &subprotocols,
                                              const std::vector<std::string> &extension_offers,
                                              std::string &out_nonce);

    /// Process a server-side WebSocket handshake.
    ///
    /// Validates the request and generates the 101 response.
    ///
    /// @param request              Parsed upgrade request.
    /// @param supported_subprotocols Server's supported subprotocols (in preference order).
    /// @param extension_offers     Server's supported extension offers.
    /// @return Handshake result with success status and response data.
    static HandshakeResult process_server_handshake(const HandshakeRequest &request,
                                                     const std::vector<std::string> &supported_subprotocols,
                                                     const std::vector<std::string> &extension_offers);

    /// Generate the 101 response string from a successful handshake result.
    static std::string generate_response(const HandshakeResult &result,
                                          const std::string &sec_websocket_key);

    /// Validate a server's 101 response (client-side).
    ///
    /// @param response_raw    Raw HTTP response string.
    /// @param expected_nonce  The Sec-WebSocket-Key nonce that was sent.
    /// @return Handshake result.
    static HandshakeResult validate_response(const std::string &response_raw,
                                              const std::string &expected_nonce);

    /// Negotiate subprotocols: find the first client-requested protocol
    /// that is also in the server's supported list.
    static std::string negotiate_subprotocol(const std::string &client_protocols,
                                              const std::vector<std::string> &server_supported);

    /// Negotiate extensions from the Sec-WebSocket-Extensions header.
    static std::vector<std::string> negotiate_extensions(const std::string &client_extensions,
                                                          const std::vector<std::string> &server_supported);
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_HANDSHAKE_HPP
