// Feeds synthetic IQ through Receiver and checks which tones come out.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

#include "receiver.h"

using namespace vrsdr;

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double IQ_RATE = 2e6; // the RSP1's lowest zero-IF rate
constexpr double STATION = 100e3;
constexpr size_t SKIP = 24000;  // ignore 0.5 s of filter and AGC settling
constexpr size_t WINDOW = 48000;

int failures = 0;

void check(bool ok, const char* what, double value) {
    std::printf("%s  %-48s %.6f\n", ok ? "ok  " : "FAIL", what, value);
    if (!ok) { failures++; }
}

struct Signal {
    double frequency; // Hz from the SDR centre
    double amplitude;
    double modulation = 0; // AM tone in Hz, 0 for a plain carrier
};

std::vector<dsp::complex_t> synthesize(const std::vector<Signal>& signals, double seconds) {
    std::vector<dsp::complex_t> iq(static_cast<size_t>(IQ_RATE * seconds), { 0.0f, 0.0f });
    for (const Signal& s : signals) {
        for (size_t i = 0; i < iq.size(); i++) {
            const double t = i / IQ_RATE;
            const double envelope = s.amplitude *
                (s.modulation > 0 ? 1.0 + 0.5 * std::sin(2 * PI * s.modulation * t) : 1.0);
            const double phase = 2 * PI * s.frequency * t;
            iq[i].re += static_cast<float>(envelope * std::cos(phase));
            iq[i].im += static_cast<float>(envelope * std::sin(phase));
        }
    }
    return iq;
}

std::vector<float> demodulate(Mode mode, const std::vector<dsp::complex_t>& iq,
                              const std::vector<size_t>& chunks) {
    ReceiverSettings settings;
    settings.mode = mode;
    settings.inputSampleRate = IQ_RATE;
    settings.stationOffset = STATION;
    Receiver receiver(settings);

    std::vector<float> audio;
    size_t position = 0;
    for (size_t i = 0; position < iq.size(); i++) {
        const size_t n = std::min(chunks[i % chunks.size()], iq.size() - position);
        receiver.process(iq.data() + position, n, audio);
        position += n;
    }
    return audio;
}

// Power of one frequency over a one-second window of the audio.
double tonePower(const std::vector<float>& audio, double frequency) {
    double re = 0, im = 0;
    for (size_t i = 0; i < WINDOW; i++) {
        const double phase = 2 * PI * frequency * i / Receiver::AUDIO_RATE;
        re += audio[SKIP + i] * std::cos(phase);
        im += audio[SKIP + i] * std::sin(phase);
    }
    return 2.0 * (re * re + im * im) / (static_cast<double>(WINDOW) * WINDOW);
}

double totalPower(const std::vector<float>& audio) {
    double sum = 0;
    for (size_t i = 0; i < WINDOW; i++) {
        sum += static_cast<double>(audio[SKIP + i]) * audio[SKIP + i];
    }
    return sum / WINDOW;
}

// wanted must dominate the audio and unwanted must be at least 30 dB weaker.
void expectTone(const char* name, const std::vector<float>& audio, double wanted, double unwanted) {
    std::printf("-- %s (%zu samples)\n", name, audio.size());
    if (audio.size() < SKIP + WINDOW) {
        check(false, "enough audio produced", static_cast<double>(audio.size()));
        return;
    }
    const double purity = tonePower(audio, wanted) / totalPower(audio);
    check(purity > 0.95, "fraction of power in the wanted tone", purity);
    const double leak = tonePower(audio, unwanted) / tonePower(audio, wanted);
    check(leak < 1e-3, "unwanted / wanted power", leak);

    float peak = 0;
    for (size_t i = SKIP; i < audio.size(); i++) { peak = std::max(peak, std::abs(audio[i])); }
    check(peak > 0.1f && peak < 2.0f, "peak level (main.cpp scales by 0.5)", peak);
}

void expectRejected(const char* what, ReceiverSettings settings) {
    bool threw = false;
    try {
        Receiver receiver(settings);
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, what, threw);
}

} // namespace

int main() {
    const std::vector<size_t> whole = { 65536 };

    // AM station with a second, equally strong station 20 kHz higher.
    const auto am = synthesize({ { STATION, 0.3, 1000 }, { STATION + 20e3, 0.3, 400 } }, 1.6);
    const auto amAudio = demodulate(Mode::AM, am, whole);
    expectTone("AM rejects the neighbouring station", amAudio, 1000, 400);

    // A tone on each side of the carrier: only the selected sideband may pass.
    const auto usb = synthesize({ { STATION + 1000, 0.1 }, { STATION - 1500, 0.2 } }, 1.6);
    expectTone("USB rejects the lower sideband", demodulate(Mode::USB, usb, whole), 1000, 1500);
    const auto lsb = synthesize({ { STATION - 1000, 0.1 }, { STATION + 1500, 0.2 } }, 1.6);
    expectTone("LSB rejects the upper sideband", demodulate(Mode::LSB, lsb, whole), 1000, 1500);

    // Network packets arrive in arbitrary sizes: block boundaries must not matter.
    const auto uneven = demodulate(Mode::AM, am, { 1, 7, 4096, 333, 200000, 2, 65537 });
    expectTone("AM with uneven input blocks", uneven, 1000, 400);
    check(std::abs(static_cast<long>(uneven.size()) - static_cast<long>(amAudio.size())) <= 2,
          "same number of samples either way", static_cast<double>(uneven.size()));

    std::printf("-- invalid settings\n");
    ReceiverSettings bad;
    bad.inputSampleRate = IQ_RATE;
    bad.stationOffset = 1.5e6;
    expectRejected("station outside the spectrum", bad);
    bad.stationOffset = STATION;
    bad.bandwidth = 50e3;
    expectRejected("bandwidth too wide", bad);
    bad.bandwidth = 0;
    bad.inputSampleRate = 8000;
    expectRejected("IQ rate too low", bad);

    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
