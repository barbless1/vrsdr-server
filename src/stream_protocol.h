// Between vrsdr-server and the app (protocol version 6), little-endian.
// Message: u32 type, u32 length (payload only), payload.
#pragma once
#include <cstddef>
#include <cstdint>

namespace vrsdr::stream {

constexpr uint16_t DEFAULT_PORT = 5260;
constexpr uint32_t VERSION = 6;
constexpr size_t HEADER_SIZE = 8;
constexpr size_t MAX_COMMAND = 4096; // largest message the app may send

// Server to app.
enum MessageType : uint32_t {
    MSG_STATUS = 1,   // JSON: everything that can be changed, and its value
    MSG_AUDIO = 2,    // int16 mono samples
    MSG_SPECTRUM = 3, // f64 lowest and f64 highest frequency in Hz, then fft_size bytes
    MSG_LEVEL = 4,    // f32 channel level in dB, u32 squelch open
    MSG_ERROR = 5,    // JSON {"error": "..."}: a command was refused
    MSG_RDS = 6,      // JSON: what the FM station says about itself, or null
    MSG_SIGNALS = 8,  // JSON: where the signals in the spectrum are, and its noise
    MSG_AUDIO_SPECTRUM = 7, // f32 highest frequency in Hz, then one byte per bin from 0 Hz
};

// App to server.
enum CommandType : uint32_t {
    MSG_COMMAND = 1, // JSON {"set": "...", "value": ..., "seq": n}
};

} // namespace vrsdr::stream
