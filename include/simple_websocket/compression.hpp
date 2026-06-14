#ifndef SIMPLE_WEBSOCKET_COMPRESSION_HPP
#define SIMPLE_WEBSOCKET_COMPRESSION_HPP

#include "simple_websocket/extensions.hpp"

#ifdef SWPP_ENABLE_COMPRESSION

#include <string>
#include <vector>

namespace SimpleWeb {

  /// permessage-deflate extension (RFC 7692).
  ///
  /// Compresses WebSocket message payloads using the DEFLATE algorithm.
  /// Sets RSV1 bit on compressed frames. Control frames (ping, pong, close)
  /// are never compressed.
  class PerMessageDeflate : public Extension {
  public:
    struct Config {
      bool client_no_context_takeover = false;
      bool server_no_context_takeover = false;
      int client_max_window_bits = 15;
      int server_max_window_bits = 15;
      bool is_client = false; ///< True if this endpoint is the client.
    };

    explicit PerMessageDeflate(Config config = {});
    ~PerMessageDeflate() override;

    std::string name() const override { return "permessage-deflate"; }

    std::string generate_offer() const override;

    bool accept_offer(const std::string &offer_params) override;

    void process_outgoing(unsigned char &fin_rsv_opcode,
                           std::vector<unsigned char> &payload) override;

    void process_incoming(unsigned char fin_rsv_opcode,
                           std::vector<unsigned char> &payload) override;

    bool is_active() const override { return active_; }

  private:
    Config config_;
    bool active_ = false;
    void *deflate_state_ = nullptr; // z_stream*
    void *inflate_state_ = nullptr; // z_stream*

    std::vector<unsigned char> deflate_compress(const unsigned char *data, std::size_t size);
    std::vector<unsigned char> inflate_decompress(const unsigned char *data, std::size_t size);

    void init_deflate();
    void init_inflate();
    void reset_deflate();
    void reset_inflate();
  };

} // namespace SimpleWeb

#endif // SWPP_ENABLE_COMPRESSION

#endif // SIMPLE_WEBSOCKET_COMPRESSION_HPP
