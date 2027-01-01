// vrsdr-server: tune SDR++ Server, demodulate one station, then stream it to the
// app, record it to WAV, or both. The app can change the settings.
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <json.hpp>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "audio_spectrum.h"
#include "spectrum.h"
#include "radio.h"
#include "sdrpp_client.h"
#include "stream_server.h"
#include "wav_writer.h"

namespace {

using namespace vrsdr;

volatile std::sig_atomic_t stopRequested = 0;

#ifdef _WIN32
volatile std::sig_atomic_t finished = 0;

// Runs in a thread of its own. Once it returns, Windows ends the program if its window is
// being closed: wait until the radio is stopped and the recording completed.
BOOL WINAPI onConsoleEvent(DWORD event) {
    stopRequested = 1;
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) {
        for (int i = 0; i < 40 && !finished; i++) { Sleep(100); } // Windows allows 5 s
    }
    return TRUE;
}

void catchStop() {
    SetConsoleCtrlHandler(onConsoleEvent, TRUE);
}
#else
void onSignal(int) {
    stopRequested = 1;
}

void catchStop() {
    struct sigaction action {}; // no SA_RESTART: a wait ends at once
    action.sa_handler = onSignal;
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
}
#endif

constexpr float OUTPUT_GAIN = 0.5f; // headroom above the demodulator's AGC level
constexpr int LEVELS_PER_SECOND = 10; // signal level messages to the app

const char* USAGE =
    "Usage: vrsdr-server --freq HZ [options]\n"
    "  --freq HZ         station frequency (carrier for usb/lsb)\n"
    "  --mode MODE       am, usb, lsb or fm (broadcast, mono) (default am)\n"
    "  --host HOST       SDR++ Server address (default 127.0.0.1)\n"
    "  --port PORT       SDR++ Server port (default 5259)\n"
    "  --bandwidth HZ    channel width (default: am 10000, usb/lsb 2800,\n"
    "                    fm 150000)\n"
    "  --offset HZ       tune the radio this far below the station\n"
    "                    (default: 100000, less at low sample rates)\n"
    "  --seconds S       stop after S seconds of audio (default: until Ctrl+C)\n"
    "  --listen PORT     stream audio and spectrum to the app on this port (e.g. 5260)\n"
    "  --bind ADDR       address to listen on (default 0.0.0.0, every interface)\n"
    "  --fft-size N      points in a spectrum row, a power of two from 256 to\n"
    "                    8192 (default 4096)\n"
    "  --fps R           spectrum rows per second, 1 to 60 (default 20)\n"
    "  --out FILE        WAV file (default vrsdr.wav; with --listen, only if given)\n";

struct Options {
    double freq = 0;
    Mode mode = Mode::AM;
    std::string host = "127.0.0.1";
    uint16_t port = 5259;
    double bandwidth = 0;
    double offset = 0;
    bool hasOffset = false;
    double seconds = 0;
    std::string out;         // empty: no WAV file
    uint16_t listenPort = 0; // 0: no streaming
    std::string bind = "0.0.0.0";
    size_t fftSize = 4096;
    double fps = 20;
};

double number(const std::string& option, const std::string& text) {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || *end != '\0' || !(value > -1e12 && value < 1e12)) {
        throw std::invalid_argument(option + " needs a number, got '" + text + "'");
    }
    return value;
}

uint16_t portNumber(const std::string& option, const std::string& text) {
    const double p = number(option, text);
    if (p < 1 || p > 65535) { throw std::invalid_argument(option + " must be 1-65535"); }
    return static_cast<uint16_t>(p);
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; i++) {
        const std::string name = argv[i];
        if (name == "--help" || name == "-h") {
            std::fputs(USAGE, stdout);
            std::exit(0);
        }
        if (i + 1 >= argc) { throw std::invalid_argument("Missing value for " + name); }
        const std::string value = argv[++i];

        if (name == "--freq") { o.freq = number(name, value); }
        else if (name == "--host") { o.host = value; }
        else if (name == "--port") { o.port = portNumber(name, value); }
        else if (name == "--listen") { o.listenPort = portNumber(name, value); }
        else if (name == "--bind") { o.bind = value; }
        else if (name == "--fft-size") {
            const double n = number(name, value);
            const bool powerOfTwo = n == std::floor(n) && n >= Spectrum::MIN_SIZE &&
                                    n <= Spectrum::MAX_SIZE &&
                                    (static_cast<size_t>(n) & (static_cast<size_t>(n) - 1)) == 0;
            if (!powerOfTwo) {
                throw std::invalid_argument("--fft-size must be a power of two from 256 to 8192");
            }
            o.fftSize = static_cast<size_t>(n);
        }
        else if (name == "--fps") {
            o.fps = number(name, value);
            if (o.fps < 1 || o.fps > 60) { throw std::invalid_argument("--fps must be 1-60"); }
        }
        else if (name == "--bandwidth") { o.bandwidth = number(name, value); }
        else if (name == "--offset") {
            o.offset = number(name, value);
            o.hasOffset = true;
        }
        else if (name == "--seconds") { o.seconds = number(name, value); }
        else if (name == "--out") { o.out = value; }
        else if (name == "--mode") {
            if (value == "am") { o.mode = Mode::AM; }
            else if (value == "usb") { o.mode = Mode::USB; }
            else if (value == "lsb") { o.mode = Mode::LSB; }
            else if (value == "fm") { o.mode = Mode::FM; }
            else { throw std::invalid_argument("--mode must be am, usb, lsb or fm"); }
        }
        else { throw std::invalid_argument("Unknown option " + name); }
    }
    if (o.freq == 0) { throw std::invalid_argument("--freq is required"); }
    if (o.freq < Radio::MIN_HZ || o.freq > Radio::MAX_HZ) {
        throw std::invalid_argument("--freq is in Hz, from 10000 to 2000000000 "
                                    "(93 MHz is 93000000)");
    }
    if (o.bandwidth < 0 || o.seconds < 0) {
        throw std::invalid_argument("--bandwidth and --seconds cannot be negative");
    }
    if (o.out.empty() && o.listenPort == 0) { o.out = "vrsdr.wav"; }
    return o;
}

std::string errorJson(const std::string& message) {
    return nlohmann::json({ { "error", message } })
        .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// Returns true when the packet announces a new IQ sample rate.
bool handleControl(const Packet& packet, double& sampleRate) {
    if (packet.type == proto::PACKET_COMMAND) {
        if (packet.command() == proto::CMD_DISCONNECT) {
            throw std::runtime_error("SDR++ Server already has a client. Disconnect it first.");
        }
        if (packet.command() == proto::CMD_SET_SAMPLERATE && packet.argument() != sampleRate) {
            sampleRate = packet.argument();
            return true;
        }
    }
    else if (packet.type == proto::PACKET_ERROR) {
        std::fprintf(stderr, "Warning: SDR++ Server reported error %d\n",
                     packet.payload.empty() ? -1 : packet.payload[0]);
    }
    return false;
}

int run(const Options& o) {
    // Listen first, so that a busy port is reported before the radio is touched.
    std::unique_ptr<StreamServer> server;
    if (o.listenPort != 0) { server = std::make_unique<StreamServer>(o.bind, o.listenPort); }

    SdrppClient client(o.host, o.port);
    Packet packet;

    // The server announces its sample rate as soon as a client connects.
    double sampleRate = 0;
    while (sampleRate <= 0) {
        if (!client.read(packet, stopRequested)) { return 0; }
        handleControl(packet, sampleRate);
    }

    RadioConfig config;
    config.station = o.freq;
    config.mode = o.mode;
    config.bandwidth = o.bandwidth;
    if (o.hasOffset) { config.offset = o.offset; }
    config.fftSize = o.fftSize;
    config.fps = o.fps;
    Radio radio(client, config, sampleRate);

    std::unique_ptr<WavWriter> wav;
    if (!o.out.empty()) {
        wav = std::make_unique<WavWriter>(o.out, static_cast<uint32_t>(Receiver::AUDIO_RATE));
    }

    radio.start();
    std::printf("Receiving %.0f Hz (IQ %.0f S/s, radio at %.0f Hz). Ctrl+C stops.\n",
                radio.station(), sampleRate, radio.center());
    if (wav) { std::printf("Recording to %s\n", o.out.c_str()); }
    if (server) { std::printf("Waiting for the app on port %u\n", server->port()); }

    // Rounded up so that a tiny --seconds never turns into "no limit".
    const uint64_t limit = static_cast<uint64_t>(std::ceil(o.seconds * Receiver::AUDIO_RATE));
    const uint64_t levelEvery = static_cast<uint64_t>(Receiver::AUDIO_RATE / LEVELS_PER_SECOND);
    uint64_t produced = 0;
    uint64_t nextLevel = 0;
    bool appConnected = false;
    std::vector<dsp::complex_t> iq;
    std::vector<float> audio;
    AudioSpectrum audioSpectrum(Receiver::AUDIO_RATE);

    while (!stopRequested && (limit == 0 || produced < limit)) {
        if (server) {
            const bool isNew = server->service();
            if (isNew) {
                radio.appConnected();
                server->sendStatus(radio.status());
                server->sendRds(radio.rds());
                std::printf("App connected from %s\n", server->clientAddress().c_str());
            }
            else if (appConnected && !server->connected()) {
                std::printf("App disconnected\n");
                radio.stopSeek();
            }
            appConnected = server->connected();

            for (std::string& command : server->takeCommands()) {
                radio.queueCommand(std::move(command));
            }
            for (const std::string& refused : radio.runCommands()) {
                std::fprintf(stderr, "Refused: %s\n", refused.c_str());
                server->sendError(errorJson(refused));
            }
        }

        try {
            if (!client.read(packet, stopRequested)) { break; }
        }
        catch (const SdrppTimeout&) {
            const std::string reason = radio.giveUpSource();
            if (reason.empty()) { throw; }
            std::fprintf(stderr, "%s\n", reason.c_str());
            if (server) { server->sendError(errorJson(reason)); }
            continue;
        }

        if (packet.type == proto::PACKET_BASEBAND) {
            decodeBaseband(packet.payload, iq);
            audio.clear();
            radio.process(iq.data(), iq.size(), audio);
            for (float& v : audio) { v *= OUTPUT_GAIN; }

            size_t count = audio.size();
            if (limit > 0) { count = std::min<size_t>(count, limit - produced); }
            produced += count;
            if (wav) { wav->write(audio.data(), count); }
            if (server && server->connected()) {
                server->sendAudio(audio.data(), count);
                const double topHz = radio.audioTopHz();
                audioSpectrum.process(audio.data(), count, topHz, [&](const std::vector<uint8_t>& row) {
                    server->sendAudioSpectrum(row, static_cast<float>(topHz));
                });
                radio.spectrumRows(iq.data(), iq.size(), [&](double low, double high, const std::vector<uint8_t>& row) {
                    server->sendSpectrum(low, high, row);
                });
                if (radio.takeSignals()) { server->sendSignals(radio.signals()); }
                if (produced >= nextLevel) {
                    server->sendLevel(radio.levelDb(), radio.squelchOpen());
                    nextLevel = produced + levelEvery;
                }
            }
        }
        else if (packet.type == proto::PACKET_BASEBAND_COMPRESSED) {
            throw std::runtime_error("Server sent compressed IQ although compression is off");
        }
        else if (packet.type == proto::PACKET_COMMAND_ACK && packet.payload.size() >= 4 &&
                 (packet.command() == proto::CMD_GET_UI ||
                  packet.command() == proto::CMD_UI_ACTION)) {
            radio.widgetListReceived(packet.payload.data() + 4, packet.payload.size() - 4);
        }
        else if (handleControl(packet, sampleRate)) {
            radio.sampleRateChanged(sampleRate);
        }

        if (server && radio.takeChanged() && server->connected()) {
            server->sendStatus(radio.status());
        }
        if (server && radio.takeRdsChanged() && server->connected()) {
            server->sendRds(radio.rds());
        }
    }

    client.stopAndClose();
    if (wav) {
        wav->close();
        std::printf("Wrote %.1f s of audio to %s\n",
                    wav->samplesWritten() / Receiver::AUDIO_RATE, o.out.c_str());
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // Messages appear at once, even in a log. Windows has no line buffering.
#ifdef _WIN32
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#else
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif

    catchStop();

    Options options;
    try {
        options = parse(argc, argv);
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n\n%s", e.what(), USAGE);
        return 2;
    }

    int result = 1;
    try {
        result = run(options);
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "Error: %s\n", e.what());
    }
#ifdef _WIN32
    finished = 1;
#endif
    return result;
}
