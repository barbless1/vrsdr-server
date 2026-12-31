#include "sdrpp_client.h"

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>

namespace vrsdr {

namespace {

void setTimeout(int fd, int option, int milliseconds) {
    timeval tv{};
    tv.tv_sec = milliseconds / 1000;
    tv.tv_usec = (milliseconds % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, option, &tv, sizeof(tv));
}

} // namespace

uint32_t Packet::command() const {
    if (payload.size() < sizeof(uint32_t)) { throw std::runtime_error("Truncated command packet"); }
    uint32_t value;
    std::memcpy(&value, payload.data(), sizeof(value));
    return value;
}

double Packet::argument() const {
    if (payload.size() < sizeof(uint32_t) + sizeof(double)) {
        throw std::runtime_error("Truncated command argument");
    }
    double value;
    std::memcpy(&value, payload.data() + sizeof(uint32_t), sizeof(value));
    return value;
}

SdrppClient::SdrppClient(const std::string& host, uint16_t port, int timeoutSeconds) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    const int lookup = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list);
    if (lookup != 0) {
        throw std::runtime_error("Cannot resolve " + host + ": " + gai_strerror(lookup));
    }

    int lastError = 0;
    for (addrinfo* a = list; a != nullptr; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) {
            lastError = errno;
            continue;
        }
        setTimeout(fd, SO_SNDTIMEO, timeoutSeconds * 1000); // also bounds connect()
        setTimeout(fd, SO_RCVTIMEO, timeoutSeconds * 1000);
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) { break; }
        lastError = errno;
        close();
    }
    freeaddrinfo(list);

    if (fd < 0) {
        throw std::runtime_error("Cannot connect to SDR++ Server at " + host + ":" +
                                 std::to_string(port) + " (" + std::strerror(lastError) + ")");
    }
}

SdrppClient::~SdrppClient() {
    close();
}

void SdrppClient::close() {
    if (fd >= 0) { ::close(fd); }
    fd = -1;
}

bool SdrppClient::receive(uint8_t* data, size_t size, const volatile std::sig_atomic_t& stop,
                          bool newPacket) {
    size_t done = 0;
    while (done < size) {
        if (stop) { return false; }
        const ssize_t n = recv(fd, data + done, size - done, 0);
        if (n > 0) {
            done += static_cast<size_t>(n);
        }
        else if (n == 0) {
            throw std::runtime_error("SDR++ Server closed the connection");
        }
        else if (errno == EINTR) {
            continue;
        }
        else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            const char* what = "No data from SDR++ Server (timed out). "
                               "Is the radio plugged in and selected as the source?";
            if (newPacket && done == 0) { throw SdrppTimeout(what); }
            throw std::runtime_error(what);
        }
        else {
            throw std::runtime_error(std::string("Receive failed: ") + std::strerror(errno));
        }
    }
    return true;
}

bool SdrppClient::read(Packet& packet, const volatile std::sig_atomic_t& stop) {
    uint8_t header[proto::HEADER_SIZE];
    if (!receive(header, sizeof(header), stop, true)) { return false; }

    uint32_t size;
    std::memcpy(&packet.type, header, sizeof(uint32_t));
    std::memcpy(&size, header + sizeof(uint32_t), sizeof(uint32_t));
    if (size < proto::HEADER_SIZE || size - proto::HEADER_SIZE > proto::MAX_PAYLOAD) {
        throw std::runtime_error("Invalid packet size from server");
    }

    packet.payload.resize(size - proto::HEADER_SIZE);
    return receive(packet.payload.data(), packet.payload.size(), stop);
}

void SdrppClient::send(proto::Command command, const void* args, size_t size) {
    const uint32_t type = proto::PACKET_COMMAND;
    const uint32_t total = static_cast<uint32_t>(proto::HEADER_SIZE + sizeof(uint32_t) + size);
    const uint32_t id = command;

    std::vector<uint8_t> buffer(total);
    std::memcpy(buffer.data(), &type, 4);
    std::memcpy(buffer.data() + 4, &total, 4);
    std::memcpy(buffer.data() + 8, &id, 4);
    if (size > 0) { std::memcpy(buffer.data() + 12, args, size); }

    size_t done = 0;
    while (done < buffer.size()) {
        const ssize_t n = ::send(fd, buffer.data() + done, buffer.size() - done, MSG_NOSIGNAL);
        if (n > 0) {
            done += static_cast<size_t>(n);
        }
        else if (errno != EINTR) {
            throw std::runtime_error(std::string("Send failed: ") + std::strerror(errno));
        }
    }
}

void SdrppClient::start() {
    send(proto::CMD_START);
}

void SdrppClient::stop() {
    send(proto::CMD_STOP);
}

void SdrppClient::requestControls() {
    send(proto::CMD_GET_UI);
}

void SdrppClient::sendControlAction(const std::vector<uint8_t>& action) {
    send(proto::CMD_UI_ACTION, action.data(), action.size());
}

void SdrppClient::setFrequency(double hz) {
    send(proto::CMD_SET_FREQUENCY, &hz, sizeof(hz));
}

void SdrppClient::setSampleType(proto::SampleType type) {
    const uint8_t value = type;
    send(proto::CMD_SET_SAMPLE_TYPE, &value, 1);
}

void SdrppClient::setCompression(bool enabled) {
    const uint8_t value = enabled ? 1 : 0;
    send(proto::CMD_SET_COMPRESSION, &value, 1);
}

void SdrppClient::stopAndClose() {
    if (fd < 0) { return; }
    send(proto::CMD_STOP);

    // Closing with unread data would reset the connection, and the server could
    // drop STOP. Read until the stream goes quiet (at most one second).
    setTimeout(fd, SO_RCVTIMEO, 200);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    uint8_t sink[65536];
    while (std::chrono::steady_clock::now() < deadline) {
        const ssize_t n = recv(fd, sink, sizeof(sink), 0);
        if (n == 0 || (n < 0 && errno != EINTR)) { break; }
    }
    close();
}

void decodeBaseband(const std::vector<uint8_t>& payload, std::vector<dsp::complex_t>& iq) {
    // Sample header: u16 compression (unused), u16 sample type, f32 scaler.
    constexpr size_t SAMPLE_HEADER = 8;
    if (payload.size() < SAMPLE_HEADER) { throw std::runtime_error("Truncated baseband packet"); }

    uint16_t type;
    float scaler;
    std::memcpy(&type, payload.data() + 2, sizeof(type));
    std::memcpy(&scaler, payload.data() + 4, sizeof(scaler));
    const uint8_t* body = payload.data() + SAMPLE_HEADER;
    const size_t bytes = payload.size() - SAMPLE_HEADER;

    if (type == proto::SAMPLE_I16) {
        iq.resize(bytes / 4);
        const float k = scaler / 32768.0f;
        for (size_t i = 0; i < iq.size(); i++) {
            int16_t v[2];
            std::memcpy(v, body + i * 4, sizeof(v));
            iq[i] = { v[0] * k, v[1] * k };
        }
    }
    else if (type == proto::SAMPLE_I8) {
        iq.resize(bytes / 2);
        const float k = scaler / 128.0f;
        for (size_t i = 0; i < iq.size(); i++) {
            iq[i] = { static_cast<int8_t>(body[i * 2]) * k, static_cast<int8_t>(body[i * 2 + 1]) * k };
        }
    }
    else if (type == proto::SAMPLE_F32) {
        iq.resize(bytes / sizeof(dsp::complex_t));
        std::memcpy(static_cast<void*>(iq.data()), body, iq.size() * sizeof(dsp::complex_t));
    }
    else {
        throw std::runtime_error("Unknown sample type from server");
    }
}

} // namespace vrsdr
