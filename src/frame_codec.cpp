#include "simple_websocket/frame_codec.hpp"

#include <algorithm>
#include <cstring>
#include <random>

namespace SimpleWeb {

  std::vector<unsigned char> FrameCodec::encode(bool fin, unsigned char opcode, bool mask,
                                                 const char *payload, std::size_t payload_size,
                                                 unsigned char rsv) {
    std::vector<unsigned char> frame;

    // First byte: FIN + RSV + opcode
    unsigned char first_byte = make_fin_rsv_opcode(fin, opcode, rsv);
    frame.push_back(first_byte);

    // Second byte: mask bit + length
    if(payload_size < 126) {
      frame.push_back(static_cast<unsigned char>(payload_size | (mask ? frame_bits::mask_bit : 0)));
    }
    else if(payload_size <= 0xFFFF) {
      frame.push_back(static_cast<unsigned char>(126 | (mask ? frame_bits::mask_bit : 0)));
      frame.push_back(static_cast<unsigned char>((payload_size >> 8) & 0xFF));
      frame.push_back(static_cast<unsigned char>(payload_size & 0xFF));
    }
    else {
      frame.push_back(static_cast<unsigned char>(127 | (mask ? frame_bits::mask_bit : 0)));
      for(int i = 7; i >= 0; --i) {
        frame.push_back(static_cast<unsigned char>((payload_size >> (8 * i)) & 0xFF));
      }
    }

    if(mask) {
      // Generate random 4-byte mask key
      std::array<unsigned char, 4> mask_key;
      std::random_device rd;
      std::mt19937 gen(rd());
      std::uniform_int_distribution<unsigned int> dist(0, 255);
      for(auto &b : mask_key)
        b = static_cast<unsigned char>(dist(gen));

      // Append mask key
      frame.insert(frame.end(), mask_key.begin(), mask_key.end());

      // Append masked payload
      std::size_t offset = frame.size();
      frame.resize(offset + payload_size);
      for(std::size_t i = 0; i < payload_size; ++i) {
        frame[offset + i] = static_cast<unsigned char>(payload[i]) ^ mask_key[i % 4];
      }
    }
    else {
      // Append unmasked payload
      frame.insert(frame.end(),
                   reinterpret_cast<const unsigned char *>(payload),
                   reinterpret_cast<const unsigned char *>(payload) + payload_size);
    }

    return frame;
  }

  std::size_t FrameCodec::decode_header(const unsigned char *first_2_bytes, FrameHeader &out) {
    unsigned char byte0 = first_2_bytes[0];
    unsigned char byte1 = first_2_bytes[1];

    out.fin  = (byte0 & frame_bits::fin) != 0;
    out.rsv1 = (byte0 & frame_bits::rsv1) != 0;
    out.rsv2 = (byte0 & frame_bits::rsv2) != 0;
    out.rsv3 = (byte0 & frame_bits::rsv3) != 0;
    out.opcode = byte0 & frame_bits::opcode_mask;

    out.masked = (byte1 & frame_bits::mask_bit) != 0;
    std::uint64_t length = byte1 & frame_bits::length_mask;

    std::size_t additional = 0;

    if(length == 126) {
      additional = 2;
      out.payload_length = 0; // Will be filled by decode_full_header
    }
    else if(length == 127) {
      additional = 8;
      out.payload_length = 0;
    }
    else {
      out.payload_length = length;
    }

    if(out.masked) {
      additional += 4; // mask key
    }

    return additional;
  }

  void FrameCodec::decode_full_header(const unsigned char *data, std::size_t size, FrameHeader &out) {
    // Parse first 2 bytes
    decode_header(data, out);

    std::size_t offset = 2;
    std::uint64_t raw_length = data[1] & frame_bits::length_mask;

    if(raw_length == 126) {
      if(size < 4) return;
      out.payload_length = (static_cast<std::uint64_t>(data[2]) << 8) |
                            static_cast<std::uint64_t>(data[3]);
      offset = 4;
    }
    else if(raw_length == 127) {
      if(size < 10) return;
      out.payload_length = 0;
      for(int i = 0; i < 8; ++i) {
        out.payload_length = (out.payload_length << 8) | static_cast<std::uint64_t>(data[2 + i]);
      }
      offset = 10;
    }
    // else payload_length was already set by decode_header

    if(out.masked) {
      if(size < offset + 4) return;
      out.mask_key[0] = data[offset];
      out.mask_key[1] = data[offset + 1];
      out.mask_key[2] = data[offset + 2];
      out.mask_key[3] = data[offset + 3];
    }
  }

  void FrameCodec::apply_mask(char *data, std::size_t size, const std::array<unsigned char, 4> &mask_key) {
    for(std::size_t i = 0; i < size; ++i) {
      data[i] ^= static_cast<char>(mask_key[i % 4]);
    }
  }

  void FrameCodec::apply_mask(unsigned char *data, std::size_t size, const std::array<unsigned char, 4> &mask_key) {
    for(std::size_t i = 0; i < size; ++i) {
      data[i] ^= mask_key[i % 4];
    }
  }

  std::size_t FrameCodec::header_size(std::size_t payload_length, bool masked) {
    std::size_t size = 2; // first 2 bytes
    if(payload_length >= 126 && payload_length <= 0xFFFF)
      size += 2;
    else if(payload_length > 0xFFFF)
      size += 8;
    if(masked)
      size += 4;
    return size;
  }

} // namespace SimpleWeb
