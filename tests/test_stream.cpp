// Spectrum rows from synthetic IQ (the whole, and a chosen part), and StreamServer behaviour over real sockets.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "audio_spectrum.h"
#include "net.h"
#include "spectrum.h"
#include "spectrum_view.h"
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
            audio[i] = static_cast<float>(0.5 * std::sin(2 * PI * tone * i / 48000));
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

struct Tone { double offset, amplitude; }; // Hz from the radio's centre

std::vector<dsp::complex_t> signal(double rate, double seconds, const std::vector<Tone>& tones, double noise) {
    static std::mt19937 random(1);
    std::normal_distribution<float> gauss(0.0f, static_cast<float>(noise));
    std::vector<dsp::complex_t> iq(static_cast<size_t>(rate * seconds));
    for (dsp::complex_t& sample : iq) {
        sample = noise > 0 ? dsp::complex_t{ gauss(random), gauss(random) } : dsp::complex_t{ 0, 0 };
    }
    for (const Tone& tone : tones) {
        for (size_t i = 0; i < iq.size(); i++) {
            const double phase = 2 * PI * std::fmod(tone.offset * static_cast<double>(i) / rate, 1.0);
            iq[i].re += static_cast<float>(tone.amplitude * std::cos(phase));
            iq[i].im += static_cast<float>(tone.amplitude * std::sin(phase));
        }
    }
    return iq;
}

using Rows = std::vector<std::vector<uint8_t>>;

Rows viewRows(SpectrumView& view, const std::vector<dsp::complex_t>& iq, const std::vector<size_t>& chunks = { 9999 }) {
    Rows rows;
    size_t at = 0;
    for (size_t i = 0; at < iq.size(); i++) {
        const size_t n = std::min(chunks[i % chunks.size()], iq.size() - at);
        view.process(&iq[at], n, [&](const std::vector<uint8_t>& row) { rows.push_back(row); });
        at += n;
    }
    return rows;
}

void testView() {
    std::printf("-- the part of the spectrum on the big screen\n");
    constexpr size_t POINTS = 4096;
    constexpr double CENTER = 14.1e6;

    // Wherever the window is, and however narrow, a station is at its frequency and level.
    struct Case { double rate, low, high; };
    for (const Case& c : { Case{ 2.048e6, CENTER - 1.024e6, CENTER + 1.024e6 }, Case{ 2.048e6, 14.0e6, 14.35e6 },
                           Case{ 2.048e6, 14.2e6, 14.25e6 }, Case{ 2.048e6, 14.22e6, 14.23e6 },
                           Case{ 2.048e6, 4.1e6, 24.1e6 }, Case{ 250e3, 14.2e6, 14.25e6 },
                           Case{ 20e6, 14.2e6, 14.25e6 }, Case{ 20e6, 9e6, 19e6 } }) {
        const double station = c.rate == 250e3 ? 14.21e6 : 14.2234e6;
        // A strong one just outside a narrow window must not fold back into it.
        const double other = c.rate == 250e3 ? 14.19e6 : 14.264e6;
        SpectrumView view(POINTS, c.rate, 20);
        view.show(CENTER, c.low, c.high);
        const auto iq = signal(c.rate, 0.5, { { station - CENTER, 0.01 }, { other - CENTER, 0.5 } }, 0);
        const Rows rows = viewRows(view, iq);
        std::printf("    %.2f MS/s, window of %.0f kHz\n", c.rate / 1e6, (c.high - c.low) / 1e3);
        check(rows.size() == 10, "20 rows a second", static_cast<double>(rows.size()));
        if (rows.empty()) { continue; }
        const auto& row = rows.back();
        const double step = (c.high - c.low) / POINTS;
        const auto place = [&](double hz) { return std::lround((hz - c.low) / step); };
        const long at = place(station), strong = place(other);
        if (std::abs(strong - at) > 30) {
            const long peak = std::max_element(row.begin() + std::max(at - 10, 0L), row.begin() + at + 11) - row.begin();
            check(std::abs(peak - at) <= 2, "station at its frequency (points off)", static_cast<double>(peak - at));
            // -40 dB, 9 dB less through the window; less again when a point is wider than the FFT's.
            check(toDb(row[peak]) > -52.5 && toDb(row[peak]) < -47.5, "and at its level (dB)", toDb(row[peak]));
        }
        uint8_t elsewhere = 0;
        for (long i = 0; i < static_cast<long>(POINTS); i++) {
            if (std::abs(i - at) > 60 && std::abs(i - strong) > 60) { elsewhere = std::max(elsewhere, row[i]); }
        }
        check(toDb(elsewhere) < -95, "nothing elsewhere (dB)", toDb(elsewhere));
    }

    // What the radio does not receive is 0, what it does receive never is, with noise.
    SpectrumView edge(POINTS, 2.048e6, 20);
    edge.show(CENTER, 14.624e6, 15.624e6); // the radio's last 500 kHz, and as much beyond
    const Rows half = viewRows(edge, signal(2.048e6, 0.2, {}, 0.001));
    const auto zeros = [&](const std::vector<uint8_t>& row) { return std::count(row.begin(), row.end(), 0); };
    check(!half.empty() && zeros(half.back()) == POINTS / 2 && half.back()[0] > 0, "half outside: half is 0",
          half.empty() ? -1.0 : static_cast<double>(zeros(half.back())));
    edge.show(CENTER, 7e6, 7.2e6);
    const Rows away = viewRows(edge, signal(2.048e6, 0.5, {}, 0.001));
    check(away.size() >= 9 && zeros(away.back()) == POINTS, "elsewhere: rows of 0", static_cast<double>(away.size()));

    // Noise is flat: a vertical stripe in the waterfall would be a signal that is not there.
    for (const double width : { 2.048e6, 1.5e6, 300e3 }) {
        SpectrumView view(POINTS, 2.048e6, 20);
        view.show(CENTER, CENTER - width / 2, CENTER + width / 2);
        const Rows rows = viewRows(view, signal(2.048e6, 2, {}, 0.01));
        std::vector<double> mean(2, 0); // of the even and the odd points
        double spread = 0, all = 0;
        for (const auto& row : rows) {
            double sum = 0, squares = 0;
            for (size_t i = 0; i < POINTS; i++) {
                const double db = toDb(row[i]);
                mean[i % 2] += db / (POINTS / 2) / static_cast<double>(rows.size());
                sum += db;
                squares += db * db;
            }
            all += sum / POINTS / static_cast<double>(rows.size());
            spread += std::sqrt(squares / POINTS - sum / POINTS * sum / POINTS) / static_cast<double>(rows.size());
        }
        std::printf("    noise in %.0f kHz: %.1f dB\n", width / 1e3, all);
        check(std::abs(mean[0] - mean[1]) < 0.2, "no stripes (dB)", mean[0] - mean[1]);
        if (width > 1e6) { check(spread < 1.8, "calm (dB, one transform would be 5.6)", spread); }
    }

    const auto iq = signal(2.048e6, 1, { { 123.4e3, 0.1 } }, 0.001);
    SpectrumView first(POINTS, 2.048e6, 20), second(POINTS, 2.048e6, 20);
    first.show(CENTER, 14.2e6, 14.3e6);
    second.show(CENTER, 14.2e6, 14.3e6);
    const Rows even = viewRows(first, iq), uneven = viewRows(second, iq, { 1, 2047, 3, 100000, 4096, 77 });
    int apart = even.size() == uneven.size() ? 0 : 255;
    for (size_t i = 0; i < std::min(even.size(), uneven.size()); i++) {
        for (size_t k = 0; k < POINTS; k++) { apart = std::max(apart, std::abs(even[i][k] - uneven[i][k])); }
    }
    // One step is rounding: VOLK corrects the shifter's phase at the end of each block.
    check(apart <= 1, "block sizes do not change the rows (steps)", apart);

    // Two hands that zoom: the picture goes on moving, coarse at first.
    SpectrumView dragged(POINTS, 2.048e6, 20);
    size_t moving = 0, right = 0;
    const size_t slice = iq.size() / 23; // not in step with the rows
    for (size_t i = 0; i < 23; i++) {
        const double width = 200e3 - 6e3 * static_cast<double>(i);
        dragged.show(CENTER, 14.2234e6 - width / 2, 14.2234e6 + width / 2);
        dragged.process(&iq[i * slice], slice, [&](const std::vector<uint8_t>& row) {
            moving++;
            const long peak = std::max_element(row.begin(), row.end()) - row.begin();
            right += std::abs(peak - static_cast<long>(POINTS / 2)) < 20;
        });
    }
    check(moving >= 15, "rows in a second while the window is dragged", static_cast<double>(moving));
    check(right == moving, "with the station at its place", static_cast<double>(right));

    bool threw = false;
    try { SpectrumView bad(1000, RATE, 20); }
    catch (const std::invalid_argument&) { threw = true; }
    check(threw, "a number of points that is not a power of two is refused", threw);
}

net::Socket connectTo(uint16_t port) {
    return net::connectTo("127.0.0.1", port, 2000);
}

// Reads until the server has nothing more to send. closed reports end of stream.
std::vector<uint8_t> readAll(StreamServer& server, net::Socket app, bool& closed) {
    std::vector<uint8_t> data;
    uint8_t buffer[65536];
    closed = false;
    for (int quiet = 0; quiet < 3;) {
        server.service();
        net::wait(app, net::Ready::READ, 200);
        const ptrdiff_t n = net::receive(app, buffer, sizeof(buffer));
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

void sleepMs(int milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

void sendBytes(net::Socket app, const std::string& bytes) {
    net::send(app, bytes.data(), bytes.size());
    sleepMs(20);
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
    net::Socket app = connectTo(server.port());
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
    net::close(app);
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
        else if (type == stream::MSG_SPECTRUM && length == 16 + BINS) { c.spectrum++; }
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

// On a slow link the picture is given up before the sound.
void testPriority() {
    std::printf("-- a slow link\n");
    StreamServer server("127.0.0.1", 0);
    net::Socket app = connectTo(server.port());
    server.service();
    const std::vector<uint8_t> row(BINS, 7);
    const std::vector<float> samples(4096, 0.25f);
    for (int i = 0; i < 20000; i++) { server.sendSpectrum(7e6, 7.2e6, row); } // all there is room for
    for (int i = 0; i < 5; i++) { server.sendAudio(samples.data(), samples.size()); }
    bool closed;
    const std::vector<uint8_t> data = readAll(server, app, closed);
    const Counts counts = parse(data);
    check(counts.intact && counts.spectrum > 0, "rows arrive", counts.spectrum);
    check(counts.audio == 5, "no sound is lost to rows that wait", counts.audio);
    server.sendSpectrum(7e6, 7.2e6, row);
    const std::vector<uint8_t> one = readAll(server, app, closed);
    double range[2] = { 0, 0 };
    if (one.size() == stream::HEADER_SIZE + 16 + BINS) { std::memcpy(range, &one[stream::HEADER_SIZE], 16); }
    check(range[0] == 7e6 && range[1] == 7.2e6, "a row says what it shows (Hz)", range[0]);
    net::close(app);
}

void testServer() {
    std::printf("-- stream server\n");
    StreamServer server("127.0.0.1", 0);
    check(server.port() != 0, "picks a free port", server.port());
    check(!server.service() && !server.connected(), "no app yet", 0);

    net::Socket first = connectTo(server.port());
    check(server.service() && server.connected(), "notices a new app", 1);

    const std::string status(1000, 's');
    server.sendStatus(status);

    // The app reads nothing while 16 MB of audio is produced.
    const std::vector<float> samples(4096, 0.25f);
    const std::vector<uint8_t> row(BINS, 7);
    const auto begin = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; i++) {
        server.sendAudio(samples.data(), samples.size());
        server.sendSpectrum(7e6, 7.2e6, row);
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
    net::Socket second = connectTo(server.port());
    check(server.service(), "a second app is accepted", 1);
    readAll(server, first, closed);
    check(closed, "and the first one is disconnected", closed);
    server.sendStatus(status);
    check(parse(readAll(server, second, closed)).status == 1, "the new app gets data", 1);

    net::close(second);
    sleepMs(50);
    server.service();
    check(!server.connected(), "notices that the app left", server.connected());
    server.sendAudio(samples.data(), samples.size()); // must be harmless
    net::close(first);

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
    testView();
    testPriority();
    testServer();
    testCommands();
    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
