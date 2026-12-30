// Wire format of SDR++ Server, mirroring core/src/server_protocol.h at the pinned
// commit. Redeclared here because the upstream header pulls in the GUI.
//
// Packet: u32 type, u32 size (header included), payload. Little-endian.
// Command payload: u32 command, then its arguments.
#pragma once
#include <cstddef>
#include <cstdint>

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "vrsdr-server assumes a little-endian machine"
#endif

namespace vrsdr::proto {

constexpr size_t HEADER_SIZE = 8;
constexpr size_t MAX_PAYLOAD = 16000000; // upstream SERVER_MAX_PACKET_SIZE

enum PacketType : uint32_t {
    PACKET_COMMAND = 0,
    PACKET_COMMAND_ACK = 1,
    PACKET_BASEBAND = 2,
    PACKET_BASEBAND_COMPRESSED = 3,
    PACKET_ERROR = 6,
};

enum Command : uint32_t {
    // Client to server
    CMD_GET_UI = 0,          // answered by an ACK with the radio's widget list
    CMD_UI_ACTION = 1,       // u8 send back, widget id, value (see source_controls)
    CMD_START = 2,
    CMD_STOP = 3,
    CMD_SET_FREQUENCY = 4,   // f64 Hz
    CMD_SET_SAMPLE_TYPE = 6, // u8 SampleType
    CMD_SET_COMPRESSION = 7, // u8 bool
    // Server to client
    CMD_SET_SAMPLERATE = 0x80, // f64 Hz
    CMD_DISCONNECT = 0x81,     // another client already holds the server
};

enum SampleType : uint8_t {
    SAMPLE_I8 = 0,
    SAMPLE_I16 = 1,
    SAMPLE_F32 = 2,
};

} // namespace vrsdr::proto
