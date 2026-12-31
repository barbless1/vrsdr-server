// Spectrum rows from synthetic IQ, and StreamServer behaviour over real sockets.
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "audio_spectrum.h"
#include "spectrum.h"
#include "stream_server.h"

using namespace vrsdr;

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double RATE = 2e6;
constexpr size_t BINS = 2048;

int failures = 0;

void check(bool ok, const char* what, double value) {
    std::printf("%s  %-52s %.3f\n", ok ? "ok  " : "FAIL", what, value);
    if (!ok) { failures++; }
}

// One second of a single carrier, fed in the given block sizes.
std::vector<std::vector<uint8_t>> rowsFor(double frequency, double amplitude,
                                          const std::vector<size_t>& chunks) {
    std::vector<dsp::complex_t> iq(static_cast<size_t>(RATE));
    for (size_t i = 0; i < iq.size(); i++) {
        const double phase = 2 * PI * frequency * i / RATE;
        iq[i] = { static_cast<float>(amplitude * std::cos(phase)),
                  static_cast<float>(amplitude * std::sin(phase)) };
    }
    Spectrum spectrum(BINS, RATE, 20);
    std::vector<std::vector<uint8_t>> rows;
    size_t position = 0;
    for (size_t i = 0; position < iq.size(); i++) {
        const size_t n = std::min(chunks[i % chunks.size()], iq.size() - position);
        spectrum.process(iq.data() + position, n,
                         [&](const std::vector<uint8_t>& row) { rows.push_back(row); });
        position += n;
    }
    return rows;
}

double toDb(uint8_t v) {
    return Spectrum::DB_MIN + v / 255.0 * (Spectrum::DB_MAX - Spectrum::DB_MIN);
}

void testAudioSpectrum() {
    std::printf("-- audio spectrum\n");
    for (const double top : { 15000.0, 5000.0, 2800.0 }) {
        AudioSpectrum spectrum(48000);
        const double tone = top * 0.4;
        std::vector<float> audio(48000);
        for (size_t i = 0; i < audio.size(); i++) {
            audio[i] = static_cast<float>(0.5 * std::sin(2 * M_PI * tone * i / 48000));
        }
        std::vector<uint8_t> last;
        int rows = 0;
        for (size_t at = 0; at < audio.size(); at += 777) { // uneven blocks
            spectrum.process(&audio[at], std::min<size_t>(777, audio.size() - at), top,
                             [&](const std::vector<uint8_t>& row) { last = row; rows++; });
        }
        const auto peak = std::max_element(last.begin(), last.end());
        const double at = (peak - last.begin() + 0.5) * top / static_cast<double>(last.size());
        const double db = Spectrum::DB_MIN + *peak / 255.0 * (Spectrum::DB_MAX - Spectrum::DB_MIN);
        check(rows == 20 && last.size() == AudioSpectrum::BINS, "20 rows a second", rows);
        check(std::abs(at - tone) <= std::max(top / 256, 24.0), "tone in the right place", at);
        check(std::abs(db + 6.0) < 1.5, "tone at -6 dB", db);
        check(last[230] < 60, "nothing elsewhere", last[230]);
    }
}

void testSpectrum() {
    std::printf("-- spectrum\n");
    for (const double frequency : { 100e3, -300e3 }) {
        const auto rows = rowsFor(frequency, 0.5, { 65536 });
        check(rows.size() == 20, "rows in one second", static_cast<double>(rows.size()));
        if (rows.empty()) { continue; }

        const auto& row = rows.back();
        const long peak = std::max_element(row.begin(), row.end()) - row.begin();
        const double expected = BINS / 2 + frequency / RATE * BINS;
        check(std::abs(peak - expected) <= 1.0, "peak bin matches the frequency",
              static_cast<double>(peak));
        // Half scale through a Nuttall window: 20*log10(0.5 * 0.3558) = -15 dB.
        check(toDb(row[peak]) > -17 && toDb(row[peak]) < -14, "peak level in dB", toDb(row[peak]));

        uint8_t farthest = 0;
        for (long i = 0; i < static_cast<long>(BINS); i++) {
            if (std::abs(i - peak) > 20) { farthest = std::max(farthest, row[i]); }
        }
        check(toDb(farthest) < -90, "everything else is quiet (dB)", toDb(farthest));
    }

    const auto whole = rowsFor(100e3, 0.5, { 65536 });
    const auto uneven = rowsFor(100e3, 0.5, { 1, 2047, 3, 100000, 4096, 77 });
    check(uneven == whole, "block sizes do not change the rows", static_cast<double>(uneven.size()));

    const auto silent = rowsFor(0, 0, { 65536 });
    check(!silent.empty() && silent[0] == std::vector<uint8_t>(BINS, 0), "silence is all zeros", 0);

    bool threw = false;
    try {
        Spectrum bad(1000, RATE, 20);
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "size that is not a power of two is refused", threw);
}

int connectTo(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    timeval timeout{ 0, 200000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        check(false, "connect to the server", 0);
    }
    return fd;
}

// Reads until the server has nothing more to send. closed reports end of stream.
std::vector<uint8_t> readAll(StreamServer& server, int fd, bool& closed) {
    std::vector<uint8_t> data;
    uint8_t buffer[65536];
    closed = false;
    for (int quiet = 0; quiet < 3;) {
        server.service();
        const ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n > 0) {
            data.insert(data.end(), buffer, buffer + n);
            quiet = 0;
        }
        else if (n == 0) {
            closed = true;
            break;
        }
        else {
            quiet++;
        }
    }
    return data;
}

void sendBytes(int fd, const std::string& bytes) {
    send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
    usleep(20000);
}

std::string frame(uint32_t type, const std::string& body) {
    std::string out(8, '\0');
    const uint32_t length = static_cast<uint32_t>(body.size());
    std::memcpy(&out[0], &type, 4);
    std::memcpy(&out[4], &length, 4);
    return out + body;
}

void testCommands() {
    std::printf("-- commands from the app\n");
    StreamServer server("127.0.0.1", 0);
    const int app = connectTo(server.port());
    server.service();

    // Two commands, cut at awkward places.
    const std::string both = frame(stream::MSG_COMMAND, "{first}") +
                             frame(stream::MSG_COMMAND, "{second}");
    std::vector<std::string> got;
    for (size_t at = 0; at < both.size(); at += 5) {
        sendBytes(app, both.substr(at, 5));
        server.service();
        for (const std::string& c : server.takeCommands()) { got.push_back(c); }
    }
    check(got == std::vector<std::string>{ "{first}", "{second}" }, "commands arrive whole",
          static_cast<double>(got.size()));

    sendBytes(app, "GET / HTTP/1.1\r\n\r\n");
    server.service();
    check(!server.connected() && server.takeCommands().empty(), "a stranger is dropped", 0);
    close(app);
}

struct Counts {
    int status = 0, audio = 0, spectrum = 0, rds = 0;
    bool intact = true;
};

Counts parse(const std::vector<uint8_t>& data) {
    Counts c;
    size_t at = 0;
    while (at + stream::HEADER_SIZE <= data.size()) {
        uint32_t type, length;
        std::memcpy(&type, &data[at], 4);
        std::memcpy(&length, &data[at + 4], 4);
        if (type == stream::MSG_STATUS && length == 1000) { c.status++; }
        else if (type == stream::MSG_RDS && length == 100) { c.rds++; }
        else if (type == stream::MSG_AUDIO && length == 8192) { c.audio++; }
        else if (type == stream::MSG_SPECTRUM && length == BINS) { c.spectrum++; }
        else if (type == stream::MSG_LEVEL && length == 8) {}
        else {
            c.intact = false;
            return c;
        }
        at += stream::HEADER_SIZE + length;
    }
    if (at != data.size()) { c.intact = false; }
    return c;
}

void testServer() {
    std::printf("-- stream server\n");
    StreamServer server("127.0.0.1", 0);
    check(server.port() != 0, "picks a free port", server.port());
    check(!server.service() && !server.connected(), "no app yet", 0);

    const int first = connectTo(server.port());
    check(server.service() && server.connected(), "notices a new app", 1);

    const std::string status(1000, 's');
    server.sendStatus(status);

    // The app reads nothing while 16 MB of audio is produced.
    const std::vector<float> samples(4096, 0.25f);
    const std::vector<uint8_t> row(BINS, 7);
    const auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; i++) {
        server.sendAudio(samples.data(), samples.size());
        server.sendSpectrum(row);
        server.service();
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    check(seconds < 2.0, "a stalled app never blocks the sender (seconds)", seconds);

    for (int i = 0; i < 5000; i++) { server.sendLevel(0, true); } // no room is left
    server.sendRds(std::string(100, 'r')); // sent only when it changes: must not be lost

    bool closed;
    const auto data = readAll(server, first, closed);
    const Counts counts = parse(data);
    check(counts.intact, "messages stay whole when data is dropped", counts.intact);
    check(counts.status == 1, "status arrives", counts.status);
    check(counts.rds == 1, "RDS arrives although the app was behind", counts.rds);
    check(counts.audio > 0 && data.size() < 1000000, "old backlog stays small (bytes)",
          static_cast<double>(data.size()));
    const int second = connectTo(server.port());
    check(server.service(), "a second app is accepted", 1);
    readAll(server, first, closed);
    check(closed, "and the first one is disconnected", closed);
    server.sendStatus(status);
    check(parse(readAll(server, second, closed)).status == 1, "the new app gets data", 1);

    close(second);
    usleep(50000);
    server.service();
    check(!server.connected(), "notices that the app left", server.connected());
    server.sendAudio(samples.data(), samples.size()); // must be harmless
    close(first);

    bool threw = false;
    try {
        StreamServer clash("127.0.0.1", server.port());
    }
    catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "a busy port is reported", threw);
}

} // namespace

int main() {
    testSpectrum();
    testAudioSpectrum();
    testServer();
    testCommands();
    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
