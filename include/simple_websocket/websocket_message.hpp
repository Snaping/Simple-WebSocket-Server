#ifndef SIMPLE_WEBSOCKET_MESSAGE_HPP
#define SIMPLE_WEBSOCKET_MESSAGE_HPP

#include <cstddef>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace SimpleWeb {

  /// Incoming WebSocket message (received from remote peer).
  ///
  /// Wraps the message payload as a std::istream for convenient reading.
  /// The `fin_rsv_opcode` field contains the frame header's first byte.
  class Message : public std::istream {
  public:
    unsigned char fin_rsv_opcode;

    /// Return the payload size in bytes.
    std::size_t size() const noexcept { return length_; }

    /// Return the payload as a std::string (consumes the stream buffer).
    std::string string() noexcept {
      try {
        std::string str;
        auto sz = buffer_.size();
        str.resize(sz);
        read(&str[0], static_cast<std::streamsize>(sz));
        return str;
      }
      catch(...) {
        return std::string();
      }
    }

  private:
    friend class WebSocketConnection;

    Message() noexcept : std::istream(&buffer_), fin_rsv_opcode(0), length_(0) {}
    Message(unsigned char fin_rsv_opcode, std::size_t length) noexcept
        : std::istream(&buffer_), fin_rsv_opcode(fin_rsv_opcode), length_(length) {}

    std::size_t length_;
    std::stringbuf buffer_;
  };

  /// Outgoing WebSocket message stream.
  ///
  /// Write payload data into this stream, then pass to Connection::send().
  /// The buffer is not consumed during send operations — do not modify while sending.
  class SendStream : public std::iostream {
  public:
    SendStream() : std::iostream(&buffer_) {}

    /// Return the size of the buffered data.
    std::size_t size() const noexcept {
      return static_cast<std::size_t>(buffer_.str().size());
    }

    /// Return the buffered data as a string.
    std::string str() const { return buffer_.str(); }

  private:
    std::stringbuf buffer_;
  };

} // namespace SimpleWeb

#endif // SIMPLE_WEBSOCKET_MESSAGE_HPP
