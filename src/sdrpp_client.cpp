#include "sdrpp_client.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>

namespace vrsdr {

namespace {

using Clock = std::chrono::steady_clock;

// Ctrl+C does not end a wait on Windows: look at the stop flag this often.
constexpr int SLICE_MS = 100;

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

SdrppClient::SdrppClient(const std::string& host, uint16_t port, int timeoutSeconds)
    : timeoutMs(timeoutSeconds * 1000) {
    try {
        socket = net::connectTo(host, port, timeoutMs);
    }
    catch (const std::runtime_error& e) {
        throw std::runtime_error("Cannot connect to SDR++ Server at " + host + ":" +
                                 std::to_string(port) + " (" + e.what() + ")");
    }
}

SdrppClient::~SdrppClient() {
    close();
}

void SdrppClient::close() {
    net::close(socket);
}

bool SdrppClient::receive(uint8_t* data, size_t size, const volatile std::sig_atomic_t& stop,
                          bool newPacket) {
    size_t done = 0;
    auto lastData = Clock::now();
    while (done < size) {
        if (stop) { return false; }
        const ptrdiff_t n = net::receive(socket, data + done, size - done);
        if (n > 0) {
            done += static_cast<size_t>(n);
            lastData = Clock::now();
            continue;
        }
        if (n == 0) { throw std::runtime_error("SDR++ Server closed the connection"); }
        const int error = net::lastError();
        if (!net::wouldBlock(error) && !net::interrupted(error)) {
            throw std::runtime_error("Receive failed: " + net::errorText(error));
        }
        if (Clock::now() - lastData > std::chrono::milliseconds(timeoutMs)) {
            const char* what = "No data from SDR++ Server (timed out). "
                               "Is the radio plugged in and selected as the source?";
            if (newPacket && done == 0) { throw SdrppTimeout(what); }
            throw std::runtime_error(what);
        }
        net::wait(socket, net::Ready::READ, SLICE_MS);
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
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    while (done < buffer.size()) {
        const ptrdiff_t n = net::send(socket, buffer.data() + done, buffer.size() - done);
        if (n > 0) {
            done += static_cast<size_t>(n);
            continue;
        }
        const int error = net::lastError();
        if ((!net::wouldBlock(error) && !net::interrupted(error)) || Clock::now() > deadline) {
            throw std::runtime_error("Send failed: " + net::errorText(error));
        }
        net::wait(socket, net::Ready::WRITE, SLICE_MS);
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
    if (socket == net::NONE) { return; }
    send(proto::CMD_STOP);

    // Closing with unread data would reset the connection, and the server could
    // drop STOP. Read until the stream goes quiet (at most one second).
    const auto deadline = Clock::now() + std::chrono::seconds(1);
    uint8_t sink[65536];
    while (Clock::now() < deadline && net::wait(socket, net::Ready::READ, 200)) {
        if (net::receive(socket, sink, sizeof(sink)) <= 0) { break; }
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
