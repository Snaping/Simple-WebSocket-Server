#include "simple_websocket/frame_codec.hpp"

#include <cassert>
#include <cstring>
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

void test_encode_small_text() {
  TEST("encode small text frame (unmasked)")
    std::string payload = "Hello";
    auto frame = FrameCodec::encode(true, opcode::text, false, payload.data(), payload.size());

    // Expected: [0x81, 0x05, 'H', 'e', 'l', 'l', 'o']
    ASSERT(frame.size() == 7);
    ASSERT(frame[0] == 0x81); // FIN + text
    ASSERT(frame[1] == 5);    // length 5, no mask
    ASSERT(std::memcmp(frame.data() + 2, "Hello", 5) == 0);
  PASS
}

void test_encode_medium_payload() {
  TEST("encode medium payload (126-65535 bytes, unmasked)")
    std::string payload(200, 'A');
    auto frame = FrameCodec::encode(true, opcode::text, false, payload.data(), payload.size());

    ASSERT(frame.size() == 204); // 2 + 2 + 200
    ASSERT(frame[0] == 0x81);
    ASSERT(frame[1] == 126);    // extended 16-bit length
    ASSERT(frame[2] == 0);
    ASSERT(frame[3] == 200);
  PASS
}

void test_encode_large_payload() {
  TEST("encode large payload (>65535 bytes, unmasked)")
    std::string payload(70000, 'B');
    auto frame = FrameCodec::encode(true, opcode::binary, false, payload.data(), payload.size());

    ASSERT(frame.size() == 70010); // 2 + 8 + 70000
    ASSERT(frame[0] == 0x82);     // FIN + binary
    ASSERT(frame[1] == 127);      // extended 64-bit length
    // Length bytes (big-endian)
    ASSERT(frame[9] == (70000 & 0xFF));
  PASS
}

void test_encode_masked() {
  TEST("encode masked frame (client-to-server)")
    std::string payload = "Hi";
    auto frame = FrameCodec::encode(true, opcode::text, true, payload.data(), payload.size());

    ASSERT(frame.size() == 8); // 2 + 4 (mask) + 2 (payload)
    ASSERT(frame[0] == 0x81);
    ASSERT((frame[1] & 0x80) != 0); // mask bit set
    ASSERT((frame[1] & 0x7F) == 2); // length 2

    // Verify mask can be reversed
    unsigned char mask_key[4] = {frame[2], frame[3], frame[4], frame[5]};
    unsigned char unmasked[2];
    unmasked[0] = frame[6] ^ mask_key[0];
    unmasked[1] = frame[7] ^ mask_key[1];
    ASSERT(unmasked[0] == 'H');
    ASSERT(unmasked[1] == 'i');
  PASS
}

void test_decode_header_short() {
  TEST("decode short frame header")
    unsigned char header[2] = {0x81, 0x05}; // FIN, text, length 5, unmasked
    FrameHeader fh;
    auto additional = FrameCodec::decode_header(header, fh);

    ASSERT(additional == 0);
    ASSERT(fh.fin == true);
    ASSERT(fh.opcode == opcode::text);
    ASSERT(fh.masked == false);
    ASSERT(fh.payload_length == 5);
  PASS
}

void test_decode_header_masked() {
  TEST("decode masked frame header")
    unsigned char header[2] = {0x81, 0x85}; // FIN, text, masked, length 5
    FrameHeader fh;
    auto additional = FrameCodec::decode_header(header, fh);

    ASSERT(additional == 4); // mask key only
    ASSERT(fh.masked == true);
    ASSERT(fh.payload_length == 5);
  PASS
}

void test_decode_header_medium() {
  TEST("decode medium frame header")
    unsigned char header[2] = {0x82, 0x7E}; // FIN, binary, length=126
    FrameHeader fh;
    auto additional = FrameCodec::decode_header(header, fh);

    ASSERT(additional == 2); // 16-bit extended length
  PASS
}

void test_decode_header_large() {
  TEST("decode large frame header")
    unsigned char header[2] = {0x82, 0x7F}; // FIN, binary, length=127
    FrameHeader fh;
    auto additional = FrameCodec::decode_header(header, fh);

    ASSERT(additional == 8); // 64-bit extended length
  PASS
}

void test_decode_full_header() {
  TEST("decode full header with 16-bit length and mask")
    unsigned char header[8] = {0x89, 0x82, 0x00, 0x0A, 0x12, 0x34, 0x56, 0x78};
    // FIN, ping, masked, length=2, mask=[12,34,56,78]
    FrameHeader fh;
    FrameCodec::decode_full_header(header, 8, fh);

    ASSERT(fh.fin == true);
    ASSERT(fh.opcode == opcode::ping);
    ASSERT(fh.masked == true);
    ASSERT(fh.payload_length == 2);
    ASSERT(fh.mask_key[0] == 0x12);
    ASSERT(fh.mask_key[1] == 0x34);
    ASSERT(fh.mask_key[2] == 0x56);
    ASSERT(fh.mask_key[3] == 0x78);
  PASS
}

void test_apply_mask() {
  TEST("apply_mask roundtrip")
    std::array<unsigned char, 4> key = {{0xAB, 0xCD, 0xEF, 0x01}};
    std::string data = "Hello, World!";
    std::vector<unsigned char> payload(data.begin(), data.end());

    FrameCodec::apply_mask(payload.data(), payload.size(), key);
    // After masking, data should be different
    ASSERT(std::memcmp(payload.data(), data.data(), data.size()) != 0);

    // Apply mask again to unmask
    FrameCodec::apply_mask(payload.data(), payload.size(), key);
    ASSERT(std::memcmp(payload.data(), data.data(), data.size()) == 0);
  PASS
}

void test_header_size() {
  TEST("header_size calculation")
    ASSERT(FrameCodec::header_size(10, false) == 2);   // short, unmasked
    ASSERT(FrameCodec::header_size(10, true) == 6);    // short, masked
    ASSERT(FrameCodec::header_size(200, false) == 4);  // 16-bit, unmasked
    ASSERT(FrameCodec::header_size(200, true) == 8);   // 16-bit, masked
    ASSERT(FrameCodec::header_size(70000, false) == 10); // 64-bit, unmasked
    ASSERT(FrameCodec::header_size(70000, true) == 14);  // 64-bit, masked
  PASS
}

void test_make_parse_fin_rsv_opcode() {
  TEST("make/parse fin_rsv_opcode roundtrip")
    unsigned char byte = FrameCodec::make_fin_rsv_opcode(true, opcode::text, 0x40); // FIN + text + RSV1
    bool fin, rsv1, rsv2, rsv3;
    unsigned char op;
    FrameCodec::parse_fin_rsv_opcode(byte, fin, rsv1, rsv2, rsv3, op);

    ASSERT(fin == true);
    ASSERT(rsv1 == true);
    ASSERT(rsv2 == false);
    ASSERT(rsv3 == false);
    ASSERT(op == opcode::text);
  PASS
}

void test_encode_decode_roundtrip() {
  TEST("encode then decode roundtrip")
    std::string payload = "WebSocket test message";
    auto frame = FrameCodec::encode(true, opcode::text, true, payload.data(), payload.size());

    // Decode header
    FrameHeader fh;
    auto additional = FrameCodec::decode_header(frame.data(), fh);

    ASSERT(additional == 4); // mask only (short length)
    ASSERT(fh.fin == true);
    ASSERT(fh.opcode == opcode::text);
    ASSERT(fh.masked == true);
    ASSERT(fh.payload_length == payload.size());

    // Decode full header (includes mask key)
    FrameHeader full_fh;
    FrameCodec::decode_full_header(frame.data(), frame.size(), full_fh);

    // Unmask payload
    std::size_t mask_offset = 2; // header size for short length
    std::vector<unsigned char> decoded_payload(frame.begin() + mask_offset + 4, frame.end());
    FrameCodec::apply_mask(decoded_payload.data(), decoded_payload.size(), full_fh.mask_key);

    std::string decoded(decoded_payload.begin(), decoded_payload.end());
    ASSERT(decoded == payload);
  PASS
}

void test_control_frame_opcodes() {
  TEST("control frame opcodes")
    auto close_frame = FrameCodec::encode(true, opcode::close, false, nullptr, 0);
    ASSERT(close_frame[0] == frame_type::close_frame);

    auto ping_frame = FrameCodec::encode(true, opcode::ping, false, nullptr, 0);
    ASSERT(ping_frame[0] == frame_type::ping_frame);

    auto pong_frame = FrameCodec::encode(true, opcode::pong, false, nullptr, 0);
    ASSERT(pong_frame[0] == frame_type::pong_frame);
  PASS
}

int main() {
  std::cout << "=== Frame Codec Tests ===" << std::endl;

  test_encode_small_text();
  test_encode_medium_payload();
  test_encode_large_payload();
  test_encode_masked();
  test_decode_header_short();
  test_decode_header_masked();
  test_decode_header_medium();
  test_decode_header_large();
  test_decode_full_header();
  test_apply_mask();
  test_header_size();
  test_make_parse_fin_rsv_opcode();
  test_encode_decode_roundtrip();
  test_control_frame_opcodes();

  std::cout << std::endl;
  std::cout << "Results: " << tests_passed << " passed, " << tests_failed << " failed" << std::endl;
  return tests_failed > 0 ? 1 : 0;
}
