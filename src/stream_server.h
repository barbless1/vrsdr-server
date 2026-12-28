// Sends status, audio and spectrum to one app over TCP. Nothing here blocks:
// call service() often. What the app cannot take in time is dropped.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "stream_protocol.h"

namespace vrsdr {

class StreamServer {
public:
    // Audio and spectrum are dropped beyond this backlog (about half a second).
    static constexpr size_t MAX_BACKLOG = 64 * 1024;

    // Port 0 picks a free port. Throws std::runtime_error if it cannot listen.
    StreamServer(const std::string& address, uint16_t port);
    ~StreamServer();
    StreamServer(const StreamServer&) = delete;
    StreamServer& operator=(const StreamServer&) = delete;

    uint16_t port() const { return boundPort; }
    bool connected() const { return client >= 0; }
    const std::string& clientAddress() const { return peer; }

    // Accepts a new app (it replaces the current one), sends pending data and
    // notices disconnections. Returns true when a new app has just connected.
    bool service();

    void sendStatus(const stream::Status& status);
    void sendAudio(const float* samples, size_t count); // converted to int16
    void sendSpectrum(const std::vector<uint8_t>& row);

private:
    void queue(stream::MessageType type, const void* data, size_t size);
    void flush();
    void dropClient();

    int listener = -1;
    int client = -1;
    uint16_t boundPort = 0;
    std::string peer;
    std::vector<uint8_t> backlog;
};

} // namespace vrsdr
