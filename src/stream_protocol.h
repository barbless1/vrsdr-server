// What vrsdr-server sends to the app (protocol version 1), little-endian.
// Message: u32 type, u32 length (payload only), payload.
#pragma once
#include <cstddef>
#include <cstdint>

namespace vrsdr::stream {

constexpr uint16_t DEFAULT_PORT = 5260;
constexpr uint32_t MAGIC = 0x44535256; // the bytes "VRSD"
constexpr uint32_t VERSION = 1;
constexpr size_t HEADER_SIZE = 8;
constexpr size_t STATUS_SIZE = 56;

enum MessageType : uint32_t {
    MSG_STATUS = 1,   // first message, and again whenever a value changes
    MSG_AUDIO = 2,    // int16 mono samples
    MSG_SPECTRUM = 3, // fft_size bytes, lowest frequency first
};

// Sent as: magic, version, then these fields in this order.
struct Status {
    uint32_t audioRate = 0;
    uint32_t fftSize = 0;
    double stationHz = 0;
    double centerHz = 0;  // middle of the spectrum
    double spanHz = 0;    // width of the spectrum
    float bandwidthHz = 0;
    float dbMin = 0;      // level of spectrum byte 0
    float dbMax = 0;      // level of spectrum byte 255
    uint32_t mode = 0;    // 0 am, 1 usb, 2 lsb
};

} // namespace vrsdr::stream
