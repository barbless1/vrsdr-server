// Between vrsdr-server and the app (protocol version 2), little-endian.
// Message: u32 type, u32 length (payload only), payload.
#pragma once
#include <cstddef>
#include <cstdint>

namespace vrsdr::stream {

constexpr uint16_t DEFAULT_PORT = 5260;
constexpr uint32_t VERSION = 2;
constexpr size_t HEADER_SIZE = 8;
constexpr size_t MAX_COMMAND = 4096; // largest message the app may send

// Server to app.
enum MessageType : uint32_t {
    MSG_STATUS = 1,   // JSON: everything that can be changed, and its value
    MSG_AUDIO = 2,    // int16 mono samples
    MSG_SPECTRUM = 3, // fft_size bytes, lowest frequency first
    MSG_LEVEL = 4,    // f32 channel level in dB, u32 squelch open
    MSG_ERROR = 5,    // JSON {"error": "..."}: a command was refused
};

// App to server.
enum CommandType : uint32_t {
    MSG_COMMAND = 1, // JSON {"set": "...", "value": ..., "seq": n}
};

} // namespace vrsdr::stream
