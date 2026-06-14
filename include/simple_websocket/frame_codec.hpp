#ifndef SIMPLE_WEBSOCKET_FRAME_CODEC_HPP
#define SIMPLE_WEBSOCKET_FRAME_CODEC_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace SimpleWeb {

  /// WebSocket frame opcodes (RFC 6455 Section 5.2).
  namespace opcode {
    constexpr unsigned char continuation = 0;
    constexpr unsigned char text         = 1;
    constexpr unsigned char binary       = 2;
    constexpr unsigned char close        = 8;
    constexpr unsigned char ping         = 9;
    constexpr unsigned char pong         = 10;
  } // namespace opcode

  /// Bit masks for the first byte of a WebSocket frame.
  namespace frame_bits {
    constexpr unsigned char fin  = 0x80;
    constexpr unsigned char rsv1 = 0x40;
    constexpr unsigned char rsv2 = 0x20;
    constexpr unsigned char rsv3 = 0x10;
    constexpr unsigned char opcode_mask = 0x0F;
    constexpr unsigned char mask_bit    = 0x80;
    constexpr unsigned char length_mask = 0x7F;
  } // namespace frame_bits

  /// Default fin_rsv_opcode values for common frame types.
  namespace frame_type {
    constexpr unsigned char text_frame   = 0x81; // FIN + text
    constexpr unsigned char binary_frame = 0x82; // FIN + binary
    constexpr unsigned char close_frame  = 0x88; // FIN + close
    constexpr unsigned char ping_frame   = 0x89; // FIN + ping
    constexpr unsigned char pong_frame   = 0x8A; // FIN + pong
  } // namespace frame_type

  /// Parsed WebSocket frame header.
  struct FrameHeader {
    bool fin = false;
    bool rsv1 = false;
    bool rsv2 = false;
    bool rsv3 = false;
    unsigned char opcode = 0;
    bool masked = false;
    std::uint64_t payload_length = 0;
    std::array<unsigned char, 4> mask_key = {{0, 0, 0, 0}};
  };

  /// WebSocket frame encoder and decoder.
  ///
  /// Thread-safe: all methods are static and operate on value types.
  class FrameCodec {
  public:
    /// Encode a WebSocket frame.
    ///
    /// @param fin          True if this is the final fragment.
    /// @param opcode       Frame opcode (text, binary, close, ping, pong, continuation).
    /// @param mask         True to apply a 4-byte mask (required for client-to-server).
    /// @param payload      Pointer to payload data.
    /// @param payload_size Size of payload in bytes.
    /// @param rsv          RSV bits (bits 4-6 of first byte), used by extensions.
    /// @return Complete frame bytes (header + optional mask + masked payload).
    static std::vector<unsigned char> encode(bool fin, unsigned char opcode, bool mask,
                                              const char *payload, std::size_t payload_size,
                                              unsigned char rsv = 0);

    /// Parse the first 2 bytes of a WebSocket frame header.
    ///
    /// @param first_2_bytes Pointer to the first 2 bytes of the frame.
    /// @param out           Output: parsed header fields (fin, rsv, opcode, masked, payload_length).
    /// @return Number of additional bytes needed to complete the header
    ///         (0, 2, or 8 for extended length, plus 4 if masked).
    static std::size_t decode_header(const unsigned char *first_2_bytes, FrameHeader &out);

    /// Decode the full header from a complete header buffer.
    ///
    /// @param data   Pointer to the complete header bytes.
    /// @param size   Size of the header buffer (must be >= header_size from decode_header).
    /// @param out    Output: fully parsed header including mask_key.
    static void decode_full_header(const unsigned char *data, std::size_t size, FrameHeader &out);

    /// Apply or remove masking from payload data.
    ///
    /// @param data      Pointer to payload data (modified in-place).
    /// @param size      Size of payload.
    /// @param mask_key  4-byte mask key.
    static void apply_mask(char *data, std::size_t size, const std::array<unsigned char, 4> &mask_key);
    static void apply_mask(unsigned char *data, std::size_t size, const std::array<unsigned char, 4> &mask_key);

    /// Calculate the total header size for a given payload length and mask flag.
    static std::size_t header_size(std::size_t payload_length, bool masked);

    /// Build fin_rsv_opcode byte from components.
    static unsigned char make_fin_rsv_opcode(bool fin, unsigned char opcode, unsigned char rsv = 0) {
      return static_cast<unsigned char>(
          (fin ? frame_bits::fin : 0) |
          (rsv & (frame_bits::rsv1 | frame_bits::rsv2 | frame_bits::rsv3)) |
          (opcode & frame_bits::opcode_mask));
    }

    /// Parse fin_rsv_opcode byte into components.
    static void parse_fin_rsv_opcode(unsigned char byte, bool &fin, bool &rsv1, bool &rsv2, bool &rsv3, unsigned char &opcode) {
      fin  = (byte & frame_bits::fin) != 0;
      rsv1 = (byte & frame_bits::rsv1) != 0;
      rsv2 = (byte & frame_bits::rsv2) != 0;
      rsv3 = (byte & frame_bits::rsv3) != 0;
      opcode = byte & frame_bits::opcode_mask;
    }
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_FRAME_CODEC_HPP
