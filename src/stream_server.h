// Talks to one app over TCP: audio, spectrum and status out, commands in. Nothing
// here blocks: call service() often. What the app cannot take in time is dropped.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "net.h"
#include "stream_protocol.h"

namespace vrsdr {

class StreamServer {
public:
    // Audio is dropped beyond this backlog (about half a second).
    static constexpr size_t MAX_BACKLOG = 64 * 1024;
    // Spectrum rows are dropped much earlier: on a slow link, the sound comes first.
    static constexpr size_t MAX_BACKLOG_FOR_ROWS = 16 * 1024;

    // Port 0 picks a free port. Throws std::runtime_error if it cannot listen.
    StreamServer(const std::string& address, uint16_t port);
    ~StreamServer();
    StreamServer(const StreamServer&) = delete;
    StreamServer& operator=(const StreamServer&) = delete;

    uint16_t port() const { return boundPort; }
    bool connected() const { return client != net::NONE; }
    const std::string& clientAddress() const { return peer; }

    // Accepts a new app (it replaces the current one), sends pending data, reads
    // commands and notices disconnections. Returns true when a new app has just
    // connected.
    bool service();

    // Commands received by service() since the last call, oldest first.
    std::vector<std::string> takeCommands();

    void sendStatus(const std::string& json); // never dropped
    void sendError(const std::string& json);  // never dropped
    void sendRds(const std::string& json);    // never dropped
    void sendAudio(const float* samples, size_t count); // converted to int16
    void sendSpectrum(double lowHz, double highHz, const std::vector<uint8_t>& row);
    void sendAudioSpectrum(const std::vector<uint8_t>& row, float topHz);
    void sendSignals(const std::string& json);
    void sendLevel(float db, bool squelchOpen);

private:
    void queue(stream::MessageType type, const void* data, size_t size);
    void receive();
    void flush();
    void dropClient();

    net::Socket listener = net::NONE;
    net::Socket client = net::NONE;
    uint16_t boundPort = 0;
    std::string peer;
    std::vector<uint8_t> backlog; // to the app
    std::vector<uint8_t> inbox;   // from the app, incomplete message
    std::vector<std::string> commands;
};

} // namespace vrsdr
