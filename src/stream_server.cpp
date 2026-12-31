#include "stream_server.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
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
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* list = nullptr;
    const int lookup = getaddrinfo(address.c_str(), std::to_string(port).c_str(), &hints, &list);
    if (lookup != 0) {
        throw std::runtime_error("Cannot resolve " + address + ": " + gai_strerror(lookup));
    }

    int lastError = 0;
    for (addrinfo* a = list; a != nullptr; a = a->ai_next) {
        listener = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK, a->ai_protocol);
        if (listener < 0) {
            lastError = errno;
            continue;
        }
        const int yes = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        if (bind(listener, a->ai_addr, a->ai_addrlen) == 0 && listen(listener, 4) == 0) { break; }
        lastError = errno;
        ::close(listener);
        listener = -1;
    }
    freeaddrinfo(list);
    if (listener < 0) {
        throw std::runtime_error("Cannot listen on " + address + ":" + std::to_string(port) +
                                 " (" + std::strerror(lastError) + ")");
    }

    sockaddr_storage bound{};
    socklen_t length = sizeof(bound);
    getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &length);
    boundPort = ntohs(bound.ss_family == AF_INET6
                          ? reinterpret_cast<sockaddr_in6*>(&bound)->sin6_port
                          : reinterpret_cast<sockaddr_in*>(&bound)->sin_port);
}

StreamServer::~StreamServer() {
    dropClient();
    if (listener >= 0) { ::close(listener); }
}

void StreamServer::dropClient() {
    if (client >= 0) { ::close(client); }
    client = -1;
    backlog.clear();
    inbox.clear();
}

bool StreamServer::service() {
    bool isNew = false;
    while (true) {
        sockaddr_storage from{};
        socklen_t length = sizeof(from);
        const int fd = accept4(listener, reinterpret_cast<sockaddr*>(&from), &length, SOCK_NONBLOCK);
        if (fd < 0) { break; }

        // The newest connection wins: a headset that fell asleep cannot hold the slot.
        dropClient();
        commands.clear();
        client = fd;
        isNew = true;
        const int yes = 1;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
        setsockopt(client, SOL_SOCKET, SO_SNDBUF, &KERNEL_BUFFER, sizeof(KERNEL_BUFFER));

        char text[NI_MAXHOST] = "unknown";
        getnameinfo(reinterpret_cast<sockaddr*>(&from), length, text, sizeof(text), nullptr, 0,
                    NI_NUMERICHOST);
        peer = text;
    }

    if (client >= 0) { receive(); }
    flush();
    return isNew && client >= 0;
}

void StreamServer::receive() {
    uint8_t buffer[4096];
    const ssize_t n = recv(client, buffer, sizeof(buffer), MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        dropClient();
        return;
    }
    if (n < 0) { return; }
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
    while (client >= 0 && sent < backlog.size()) {
        const ssize_t n = ::send(client, backlog.data() + sent, backlog.size() - sent,
                                 MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        }
        else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }
        else if (errno != EINTR) {
            dropClient(); // also empties the backlog
            return;
        }
    }
    backlog.erase(backlog.begin(), backlog.begin() + sent);
}

void StreamServer::queue(stream::MessageType type, const void* data, size_t size) {
    if (client < 0) { return; }
    flush();
    if (client < 0) { return; }

    // Whole messages are dropped, never parts, so the framing stays intact.
    const bool mustArrive = type == stream::MSG_STATUS || type == stream::MSG_ERROR ||
                            type == stream::MSG_RDS;
    if (!mustArrive && backlog.size() + stream::HEADER_SIZE + size > MAX_BACKLOG) { return; }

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

void StreamServer::sendLevel(float db, bool squelchOpen) {
    uint8_t payload[8];
    const uint32_t open = squelchOpen ? 1 : 0;
    std::memcpy(payload, &db, 4);
    std::memcpy(payload + 4, &open, 4);
    queue(stream::MSG_LEVEL, payload, sizeof(payload));
}

void StreamServer::sendAudio(const float* samples, size_t count) {
    int16_t pcm[AUDIO_CHUNK];
    while (count > 0 && client >= 0) {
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

void StreamServer::sendSpectrum(const std::vector<uint8_t>& row) {
    queue(stream::MSG_SPECTRUM, row.data(), row.size());
}

void StreamServer::sendAudioSpectrum(const std::vector<uint8_t>& row, float topHz) {
    std::vector<uint8_t> payload(sizeof(topHz) + row.size());
    std::memcpy(payload.data(), &topHz, sizeof(topHz));
    std::copy(row.begin(), row.end(), payload.begin() + sizeof(topHz));
    queue(stream::MSG_AUDIO_SPECTRUM, payload.data(), payload.size());
}

} // namespace vrsdr
