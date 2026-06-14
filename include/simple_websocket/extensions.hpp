#ifndef SIMPLE_WEBSOCKET_EXTENSIONS_HPP
#define SIMPLE_WEBSOCKET_EXTENSIONS_HPP

#include <memory>
#include <string>
#include <vector>

namespace SimpleWeb {

  /// Abstract interface for WebSocket protocol extensions (RFC 6455 Section 9).
  ///
  /// Extensions can modify the wire format of frames. They participate in
  /// the handshake via Sec-WebSocket-Extensions and can transform outgoing
  /// and incoming frames.
  class Extension {
  public:
    virtual ~Extension() = default;

    /// Extension name (e.g., "permessage-deflate").
    virtual std::string name() const = 0;

    /// Generate the offer string for the handshake (Sec-WebSocket-Extensions value).
    virtual std::string generate_offer() const = 0;

    /// Accept an offer from the remote peer. Parse parameters and configure the extension.
    /// @return true if the offer is acceptable.
    virtual bool accept_offer(const std::string &offer_params) = 0;

    /// Transform an outgoing frame before it is sent.
    /// @param fin_rsv_opcode The first byte of the frame (FIN + RSV + opcode). May set RSV bits.
    /// @param payload        The frame payload. May be modified (e.g., compressed).
    virtual void process_outgoing(unsigned char &fin_rsv_opcode,
                                   std::vector<unsigned char> &payload) = 0;

    /// Transform an incoming frame after it is received.
    /// @param fin_rsv_opcode The first byte of the frame.
    /// @param payload        The frame payload. May be modified (e.g., decompressed).
    virtual void process_incoming(unsigned char fin_rsv_opcode,
                                   std::vector<unsigned char> &payload) = 0;

    /// Whether this extension has been successfully negotiated and is active.
    virtual bool is_active() const = 0;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_EXTENSIONS_HPP
