// vrsdr-server: tune SDR++ Server, demodulate one station, record it to WAV.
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

#include "receiver.h"
#include "sdrpp_client.h"
#include "wav_writer.h"

namespace {

using namespace vrsdr;

volatile std::sig_atomic_t stopRequested = 0;

void onSignal(int) {
    stopRequested = 1;
}

constexpr float OUTPUT_GAIN = 0.5f; // headroom above the demodulator's AGC level

const char* USAGE =
    "Usage: vrsdr-server --freq HZ [options]\n"
    "  --freq HZ         station frequency (carrier for usb/lsb)\n"
    "  --mode MODE       am, usb or lsb (default am)\n"
    "  --host HOST       SDR++ Server address (default 127.0.0.1)\n"
    "  --port PORT       SDR++ Server port (default 5259)\n"
    "  --bandwidth HZ    channel width (default: am 10000, usb/lsb 2800)\n"
    "  --offset HZ       tune the radio this far below the station\n"
    "                    (default: 100000, or a quarter of the sample rate if smaller)\n"
    "  --seconds S       stop after S seconds of audio (default: until Ctrl+C)\n"
    "  --out FILE        output file (default vrsdr.wav)\n";

struct Options {
    double freq = 0;
    Mode mode = Mode::AM;
    std::string host = "127.0.0.1";
    uint16_t port = 5259;
    double bandwidth = 0;
    double offset = 0;
    bool hasOffset = false;
    double seconds = 0;
    std::string out = "vrsdr.wav";
};

double number(const std::string& option, const std::string& text) {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || *end != '\0' || !(value > -1e12 && value < 1e12)) {
        throw std::invalid_argument(option + " needs a number, got '" + text + "'");
    }
    return value;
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
        else if (name == "--port") {
            const double p = number(name, value);
            if (p < 1 || p > 65535) { throw std::invalid_argument("--port must be 1-65535"); }
            o.port = static_cast<uint16_t>(p);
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
            else { throw std::invalid_argument("--mode must be am, usb or lsb"); }
        }
        else { throw std::invalid_argument("Unknown option " + name); }
    }
    if (o.freq <= 0) { throw std::invalid_argument("--freq is required"); }
    if (o.bandwidth < 0 || o.seconds < 0) {
        throw std::invalid_argument("--bandwidth and --seconds cannot be negative");
    }
    return o;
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
    SdrppClient client(o.host, o.port);
    Packet packet;

    // The server announces its sample rate as soon as a client connects.
    double sampleRate = 0;
    while (sampleRate <= 0) {
        if (!client.read(packet, stopRequested)) { return 0; }
        handleControl(packet, sampleRate);
    }

    // Tune beside the station to keep it away from the radio's DC spike.
    const double offset = o.hasOffset ? o.offset : std::min(100000.0, sampleRate / 4.0);
    ReceiverSettings settings;
    settings.mode = o.mode;
    settings.inputSampleRate = sampleRate;
    settings.stationOffset = offset;
    settings.bandwidth = o.bandwidth;
    auto receiver = std::make_unique<Receiver>(settings);
    WavWriter wav(o.out, static_cast<uint32_t>(Receiver::AUDIO_RATE));

    client.setSampleType(proto::SAMPLE_I16);
    client.setCompression(false);
    client.setFrequency(o.freq - offset);
    client.start();
    std::printf("Recording %.0f Hz to %s (IQ %.0f S/s, radio at %.0f Hz). Ctrl+C stops.\n",
                o.freq, o.out.c_str(), sampleRate, o.freq - offset);
    std::fflush(stdout);

    // Rounded up so that a tiny --seconds never turns into "no limit".
    const uint64_t limit = static_cast<uint64_t>(std::ceil(o.seconds * Receiver::AUDIO_RATE));
    std::vector<dsp::complex_t> iq;
    std::vector<float> audio;

    while (!stopRequested && (limit == 0 || wav.samplesWritten() < limit)) {
        if (!client.read(packet, stopRequested)) { break; }

        if (packet.type == proto::PACKET_BASEBAND) {
            decodeBaseband(packet.payload, iq);
            audio.clear();
            receiver->process(iq.data(), iq.size(), audio);
            for (float& v : audio) { v *= OUTPUT_GAIN; }

            size_t count = audio.size();
            if (limit > 0) {
                count = std::min<size_t>(count, limit - wav.samplesWritten());
            }
            wav.write(audio.data(), count);
        }
        else if (packet.type == proto::PACKET_BASEBAND_COMPRESSED) {
            throw std::runtime_error("Server sent compressed IQ although compression is off");
        }
        else if (handleControl(packet, sampleRate)) {
            settings.inputSampleRate = sampleRate;
            receiver = std::make_unique<Receiver>(settings);
        }
    }

    client.stopAndClose();
    wav.close();
    std::printf("Wrote %.1f s of audio to %s\n",
                wav.samplesWritten() / Receiver::AUDIO_RATE, o.out.c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // No SA_RESTART: Ctrl+C must interrupt a blocking recv().
    struct sigaction action {};
    action.sa_handler = onSignal;
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);

    Options options;
    try {
        options = parse(argc, argv);
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n\n%s", e.what(), USAGE);
        return 2;
    }

    try {
        return run(options);
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "Error: %s\n", e.what());
        return 1;
    }
}
