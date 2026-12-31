// Minimal client for SDR++ Server: connect, send commands, read packets.
// Single-threaded; every error is reported as std::runtime_error.
#pragma once
#include <csignal>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <dsp/types.h>
#include "net.h"
#include "protocol.h"

namespace vrsdr {

struct Packet {
    uint32_t type = 0;
    std::vector<uint8_t> payload; // without the 8-byte header

    // Command id of a COMMAND or COMMAND_ACK packet.
    uint32_t command() const;
    // f64 argument following the command id.
    double argument() const;
};

// The server sent nothing for a while; the connection itself is fine.
struct SdrppTimeout : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class SdrppClient {
public:
    // timeoutSeconds limits connecting and the longest silence between bytes.
    SdrppClient(const std::string& host, uint16_t port, int timeoutSeconds = 5);
    ~SdrppClient();
    SdrppClient(const SdrppClient&) = delete;
    SdrppClient& operator=(const SdrppClient&) = delete;

    // Reads one whole packet. Returns false once stop becomes non-zero. Throws
    // SdrppTimeout if no packet begins in time.
    bool read(Packet& packet, const volatile std::sig_atomic_t& stop);

    void start();
    void stop();
    void requestControls();
    void sendControlAction(const std::vector<uint8_t>& action);
    void setFrequency(double hz);
    void setSampleType(proto::SampleType type);
    void setCompression(bool enabled);

    // Sends STOP, then drains the socket so the command is not lost, and closes.
    void stopAndClose();

private:
    void send(proto::Command command, const void* args = nullptr, size_t size = 0);
    bool receive(uint8_t* data, size_t size, const volatile std::sig_atomic_t& stop,
                 bool newPacket = false);
    void close();

    net::Socket socket = net::NONE;
    int timeoutMs;
};

// Converts a BASEBAND payload (8-byte sample header + interleaved IQ) to floats,
// replacing the contents of iq.
void decodeBaseband(const std::vector<uint8_t>& payload, std::vector<dsp::complex_t>& iq);

} // namespace vrsdr
