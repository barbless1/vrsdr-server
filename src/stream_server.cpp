#include "stream_server.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace vrsdr {

namespace {

constexpr size_t AUDIO_CHUNK = 4096;      // samples per audio message, at most
constexpr int KERNEL_BUFFER = 32 * 1024;  // keeps a slow app from building up delay

template <typename T>
void append(std::vector<uint8_t>& out, const T& value) {
    const size_t at = out.size();
    out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &value, sizeof(T));
}

} // namespace

StreamServer::StreamServer(const std::string& address, uint16_t port) {
    try {
        listener = net::listenOn(address, port);
    }
    catch (const std::runtime_error& e) {
        throw std::runtime_error("Cannot listen on " + address + ":" + std::to_string(port) +
                                 " (" + e.what() + ")");
    }
    boundPort = net::portOf(listener);
}

StreamServer::~StreamServer() {
    dropClient();
    net::close(listener);
}

void StreamServer::dropClient() {
    net::close(client);
    backlog.clear();
    inbox.clear();
}

bool StreamServer::service() {
    bool isNew = false;
    while (true) {
        std::string from;
        const net::Socket next = net::acceptFrom(listener, from);
        if (next == net::NONE) { break; }

        // The newest connection wins: a headset that fell asleep cannot hold the slot.
        dropClient();
        commands.clear();
        client = next;
        peer = from;
        isNew = true;
        net::setSendBuffer(client, KERNEL_BUFFER);
    }

    if (connected()) { receive(); }
    flush();
    return isNew && connected();
}

void StreamServer::receive() {
    uint8_t buffer[4096];
    const ptrdiff_t n = net::receive(client, buffer, sizeof(buffer));
    if (n < 0) {
        const int error = net::lastError();
        if (net::wouldBlock(error) || net::interrupted(error)) { return; }
    }
    if (n <= 0) {
        dropClient();
        return;
    }
    inbox.insert(inbox.end(), buffer, buffer + n);

    size_t at = 0;
    while (inbox.size() - at >= stream::HEADER_SIZE) {
        uint32_t type, length;
        std::memcpy(&type, &inbox[at], 4);
        std::memcpy(&length, &inbox[at + 4], 4);
        if (type != stream::MSG_COMMAND || length > stream::MAX_COMMAND) {
            dropClient(); // not our app
            return;
        }
        if (inbox.size() - at - stream::HEADER_SIZE < length) { break; }
        const char* text = reinterpret_cast<const char*>(inbox.data()) + at + stream::HEADER_SIZE;
        commands.emplace_back(text, length);
        at += stream::HEADER_SIZE + length;
    }
    inbox.erase(inbox.begin(), inbox.begin() + at);
}

std::vector<std::string> StreamServer::takeCommands() {
    std::vector<std::string> taken;
    taken.swap(commands);
    return taken;
}

void StreamServer::flush() {
    size_t sent = 0;
    while (connected() && sent < backlog.size()) {
        const ptrdiff_t n = net::send(client, backlog.data() + sent, backlog.size() - sent);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        const int error = net::lastError();
        if (net::wouldBlock(error)) { break; }
        if (!net::interrupted(error)) {
            dropClient(); // also empties the backlog
            return;
        }
    }
    backlog.erase(backlog.begin(), backlog.begin() + sent);
}

void StreamServer::queue(stream::MessageType type, const void* data, size_t size) {
    if (!connected()) { return; }
    flush();
    if (!connected()) { return; }

    // Whole messages are dropped, never parts, so the framing stays intact.
    const bool mustArrive = type == stream::MSG_STATUS || type == stream::MSG_ERROR ||
                            type == stream::MSG_RDS;
    if (!mustArrive && backlog.size() + stream::HEADER_SIZE + size > MAX_BACKLOG) { return; }
    const bool isRow = type == stream::MSG_SPECTRUM || type == stream::MSG_AUDIO_SPECTRUM ||
                       type == stream::MSG_SIGNALS;
    if (isRow && backlog.size() > MAX_BACKLOG_FOR_ROWS) { return; }

    append(backlog, static_cast<uint32_t>(type));
    append(backlog, static_cast<uint32_t>(size));
    const size_t at = backlog.size();
    backlog.resize(at + size);
    std::memcpy(backlog.data() + at, data, size);
    flush();
}

void StreamServer::sendStatus(const std::string& json) {
    queue(stream::MSG_STATUS, json.data(), json.size());
}

void StreamServer::sendError(const std::string& json) {
    queue(stream::MSG_ERROR, json.data(), json.size());
}

void StreamServer::sendRds(const std::string& json) {
    queue(stream::MSG_RDS, json.data(), json.size());
}

void StreamServer::sendSignals(const std::string& json) {
    queue(stream::MSG_SIGNALS, json.data(), json.size());
}

void StreamServer::sendLevel(float db, bool squelchOpen) {
    uint8_t payload[8];
    const uint32_t open = squelchOpen ? 1 : 0;
    std::memcpy(payload, &db, 4);
    std::memcpy(payload + 4, &open, 4);
    queue(stream::MSG_LEVEL, payload, sizeof(payload));
}

void StreamServer::sendAudio(const float* samples, size_t count) {
    int16_t pcm[AUDIO_CHUNK];
    while (count > 0 && connected()) {
        const size_t n = std::min(count, AUDIO_CHUNK);
        for (size_t i = 0; i < n; i++) {
            const float v = std::clamp(samples[i], -1.0f, 1.0f);
            pcm[i] = static_cast<int16_t>(std::lround(v * 32767.0f));
        }
        queue(stream::MSG_AUDIO, pcm, n * sizeof(int16_t));
        samples += n;
        count -= n;
    }
}

void StreamServer::sendSpectrum(double lowHz, double highHz, const std::vector<uint8_t>& row) {
    std::vector<uint8_t> payload;
    payload.reserve(2 * sizeof(double) + row.size());
    append(payload, lowHz);
    append(payload, highHz);
    payload.insert(payload.end(), row.begin(), row.end());
    queue(stream::MSG_SPECTRUM, payload.data(), payload.size());
}

void StreamServer::sendAudioSpectrum(const std::vector<uint8_t>& row, float topHz) {
    std::vector<uint8_t> payload(sizeof(topHz) + row.size());
    std::memcpy(payload.data(), &topHz, sizeof(topHz));
    std::copy(row.begin(), row.end(), payload.begin() + sizeof(topHz));
    queue(stream::MSG_AUDIO_SPECTRUM, payload.data(), payload.size());
}

} // namespace vrsdr
