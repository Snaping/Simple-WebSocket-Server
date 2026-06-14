#include "simple_websocket/compression.hpp"

#ifdef SWPP_ENABLE_COMPRESSION

#include <zlib.h>
#include <cstring>
#include <sstream>

namespace SimpleWeb {

  PerMessageDeflate::PerMessageDeflate(Config config)
      : config_(std::move(config)) {}

  PerMessageDeflate::~PerMessageDeflate() {
    if(deflate_state_) {
      auto *zs = static_cast<z_stream *>(deflate_state_);
      deflateEnd(zs);
      delete zs;
    }
    if(inflate_state_) {
      auto *zs = static_cast<z_stream *>(inflate_state_);
      inflateEnd(zs);
      delete zs;
    }
  }

  std::string PerMessageDeflate::generate_offer() const {
    std::ostringstream offer;
    offer << "permessage-deflate";

    if(config_.client_no_context_takeover)
      offer << "; client_no_context_takeover";
    if(config_.server_no_context_takeover)
      offer << "; server_no_context_takeover";
    if(config_.client_max_window_bits != 15)
      offer << "; client_max_window_bits=" << config_.client_max_window_bits;
    if(config_.server_max_window_bits != 15)
      offer << "; server_max_window_bits=" << config_.server_max_window_bits;

    return offer.str();
  }

  bool PerMessageDeflate::accept_offer(const std::string &offer_params) {
    // Parse offer parameters
    std::istringstream stream(offer_params);
    std::string token;
    while(std::getline(stream, token, ';')) {
      auto start = token.find_first_not_of(" \t");
      if(start == std::string::npos) continue;
      token = token.substr(start);

      if(token == "client_no_context_takeover")
        config_.client_no_context_takeover = true;
      else if(token == "server_no_context_takeover")
        config_.server_no_context_takeover = true;
      else if(token.find("client_max_window_bits") == 0) {
        auto eq = token.find('=');
        if(eq != std::string::npos)
          config_.client_max_window_bits = std::stoi(token.substr(eq + 1));
      }
      else if(token.find("server_max_window_bits") == 0) {
        auto eq = token.find('=');
        if(eq != std::string::npos)
          config_.server_max_window_bits = std::stoi(token.substr(eq + 1));
      }
    }

    active_ = true;
    init_deflate();
    init_inflate();
    return true;
  }

  void PerMessageDeflate::process_outgoing(unsigned char &fin_rsv_opcode,
                                            std::vector<unsigned char> &payload) {
    if(!active_) return;

    // Don't compress control frames
    unsigned char op = fin_rsv_opcode & 0x0F;
    if(op >= 8) return;

    // Set RSV1 bit to indicate compression
    fin_rsv_opcode |= 0x40;

    payload = deflate_compress(payload.data(), payload.size());

    // Reset deflate state if no context takeover
    bool no_takeover = config_.is_client ? config_.client_no_context_takeover
                                          : config_.server_no_context_takeover;
    if(no_takeover)
      reset_deflate();
  }

  void PerMessageDeflate::process_incoming(unsigned char fin_rsv_opcode,
                                            std::vector<unsigned char> &payload) {
    if(!active_) return;

    // Only decompress if RSV1 is set (frame was compressed)
    if(!(fin_rsv_opcode & 0x40)) return;

    // Don't decompress control frames
    unsigned char op = fin_rsv_opcode & 0x0F;
    if(op >= 8) return;

    payload = inflate_decompress(payload.data(), payload.size());

    bool no_takeover = config_.is_client ? config_.server_no_context_takeover
                                          : config_.client_no_context_takeover;
    if(no_takeover)
      reset_inflate();
  }

  void PerMessageDeflate::init_deflate() {
    if(deflate_state_) return;
    auto *zs = new z_stream;
    std::memset(zs, 0, sizeof(z_stream));
    int window_bits = config_.is_client ? config_.client_max_window_bits
                                         : config_.server_max_window_bits;
    deflateInit2(zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -window_bits, 8, Z_DEFAULT_STRATEGY);
    deflate_state_ = zs;
  }

  void PerMessageDeflate::init_inflate() {
    if(inflate_state_) return;
    auto *zs = new z_stream;
    std::memset(zs, 0, sizeof(z_stream));
    int window_bits = config_.is_client ? config_.server_max_window_bits
                                         : config_.client_max_window_bits;
    inflateInit2(zs, -window_bits);
    inflate_state_ = zs;
  }

  void PerMessageDeflate::reset_deflate() {
    if(!deflate_state_) return;
    auto *zs = static_cast<z_stream *>(deflate_state_);
    deflateReset(zs);
  }

  void PerMessageDeflate::reset_inflate() {
    if(!inflate_state_) return;
    auto *zs = static_cast<z_stream *>(inflate_state_);
    inflateReset(zs);
  }

  std::vector<unsigned char> PerMessageDeflate::deflate_compress(const unsigned char *data, std::size_t size) {
    if(!deflate_state_ || size == 0) return std::vector<unsigned char>(data, data + size);

    auto *zs = static_cast<z_stream *>(deflate_state_);
    zs->next_in = const_cast<Bytef *>(data);
    zs->avail_in = static_cast<uInt>(size);

    std::vector<unsigned char> output;
    unsigned char buf[4096];

    int flush = Z_SYNC_FLUSH;
    do {
      zs->next_out = buf;
      zs->avail_out = sizeof(buf);
      deflate(zs, flush);
      auto produced = sizeof(buf) - zs->avail_out;
      output.insert(output.end(), buf, buf + produced);
    } while(zs->avail_out == 0);

    // Remove the 4-byte trailing 0x00 0x00 0xFF 0xFF added by DEFLATE
    if(output.size() >= 4 &&
       output[output.size() - 4] == 0x00 &&
       output[output.size() - 3] == 0x00 &&
       output[output.size() - 2] == 0xFF &&
       output[output.size() - 1] == 0xFF) {
      output.resize(output.size() - 4);
    }

    return output;
  }

  std::vector<unsigned char> PerMessageDeflate::inflate_decompress(const unsigned char *data, std::size_t size) {
    if(!inflate_state_ || size == 0) return std::vector<unsigned char>(data, data + size);

    auto *zs = static_cast<z_stream *>(inflate_state_);

    // Append the 4-byte trailer that was stripped during compression
    std::vector<unsigned char> input(data, data + size);
    input.push_back(0x00);
    input.push_back(0x00);
    input.push_back(0xFF);
    input.push_back(0xFF);

    zs->next_in = input.data();
    zs->avail_in = static_cast<uInt>(input.size());

    std::vector<unsigned char> output;
    unsigned char buf[4096];

    int ret;
    do {
      zs->next_out = buf;
      zs->avail_out = sizeof(buf);
      ret = inflate(zs, Z_SYNC_FLUSH);
      auto produced = sizeof(buf) - zs->avail_out;
      output.insert(output.end(), buf, buf + produced);
    } while(ret == Z_OK && zs->avail_out == 0);

    return output;
  }

} // namespace SimpleWeb

#endif // SWPP_ENABLE_COMPRESSION
