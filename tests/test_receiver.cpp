// Feeds synthetic IQ through Receiver and checks which tones come out.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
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

struct FmTone {
    double frequency; // Hz
    double deviation; // Hz
};

// Adds an FM station, modulated by the sum of the tones, to iq.
void addFm(std::vector<dsp::complex_t>& iq, double frequency, double amplitude,
           const std::vector<FmTone>& tones) {
    for (size_t i = 0; i < iq.size(); i++) {
        const double t = i / IQ_RATE;
        double phase = 2 * PI * frequency * t;
        for (const FmTone& tone : tones) {
            phase -= tone.deviation / tone.frequency * std::cos(2 * PI * tone.frequency * t);
        }
        iq[i].re += static_cast<float>(amplitude * std::cos(phase));
        iq[i].im += static_cast<float>(amplitude * std::sin(phase));
    }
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

// Changes made while the receiver is running: squelch, retuning, bandwidth.
void testLiveChanges() {
    std::printf("-- live changes\n");
    // Station A (1 kHz tone) at +100 kHz, station B (400 Hz tone) at +200 kHz.
    const auto iq = synthesize({ { 100e3, 0.3, 1000 }, { 200e3, 0.3, 400 } }, 1.6);
    ReceiverSettings settings;
    settings.inputSampleRate = IQ_RATE;
    settings.stationOffset = 100e3;
    Receiver receiver(settings);

    auto run = [&]() {
        std::vector<float> audio;
        receiver.process(iq.data(), iq.size(), audio);
        return audio;
    };
    auto silent = [](const std::vector<float>& audio) {
        return std::all_of(audio.begin() + SKIP, audio.end(), [](float v) { return v == 0.0f; });
    };

    run();
    // Channel power of a 0.3 carrier with 50 % modulation: -10.5 dB + 0.5 dB.
    check(receiver.levelDb() > -12 && receiver.levelDb() < -6, "level of the station (dB)",
          receiver.levelDb());

    receiver.setStationOffset(200e3);
    expectTone("retuned to the second station", run(), 400, 1000);

    receiver.setStationOffset(-300e3); // nothing there
    receiver.setSquelch(-40.0f);
    const auto quiet = run();
    check(silent(quiet) && !receiver.squelchOpen(), "squelch closes on an empty channel",
          receiver.levelDb());

    receiver.setStationOffset(100e3);
    const auto loud = run();
    check(!silent(loud) && receiver.squelchOpen(), "and opens on a station", receiver.levelDb());

    receiver.setSquelch(0.0f); // above every signal
    check(silent(run()), "a high threshold mutes the station", receiver.levelDb());
    receiver.setSquelch(std::nullopt);
    check(!silent(run()), "squelch off", receiver.squelchOpen());

    receiver.setBandwidth(3000);
    expectTone("narrower bandwidth", run(), 1000, 400);
    check(receiver.settings().bandwidth == 3000, "bandwidth is remembered",
          receiver.settings().bandwidth);

    bool threw = false;
    try {
        receiver.setStationOffset(1.5e6);
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw && receiver.settings().stationOffset == 100e3, "a bad retune changes nothing",
          receiver.settings().stationOffset);
}

void testFm() {
    const std::vector<size_t> whole = { 65536 };
    const size_t length = static_cast<size_t>(IQ_RATE * 1.6);
    const auto amplitude = [](const std::vector<float>& audio, double frequency) {
        return std::sqrt(2.0 * tonePower(audio, frequency));
    };
    // What 50 us de-emphasis leaves of a tone.
    const auto deemphasized = [](double frequency) {
        return 1.0 / std::sqrt(1.0 + std::pow(2 * PI * frequency * 50e-6, 2));
    };

    // Full deviation, with an equally strong station 300 kHz higher.
    std::vector<dsp::complex_t> iq(length, { 0.0f, 0.0f });
    addFm(iq, STATION, 0.3, { { 1000, 75e3 } });
    addFm(iq, STATION + 300e3, 0.3, { { 400, 75e3 } });
    const auto audio = demodulate(Mode::FM, iq, whole);
    expectTone("FM rejects the neighbouring station", audio, 1000, 400);
    check(std::abs(amplitude(audio, 1000) - deemphasized(1000)) < 0.03,
          "75 kHz deviation is full scale", amplitude(audio, 1000));

    const auto uneven = demodulate(Mode::FM, iq, { 1, 7, 4096, 333, 200000, 2, 65537 });
    expectTone("FM with uneven input blocks", uneven, 1000, 400);
    check(std::abs(static_cast<long>(uneven.size()) - static_cast<long>(audio.size())) <= 2,
          "same number of samples either way", static_cast<double>(uneven.size()));

    // A stereo station: 19 kHz pilot, and a 40 kHz component of the stereo
    // difference signal, which would alias to 8 kHz.
    iq.assign(length, { 0.0f, 0.0f });
    addFm(iq, STATION, 0.3, { { 1000, 30e3 }, { 19000, 7.5e3 }, { 40000, 20e3 } });
    const auto stereo = demodulate(Mode::FM, iq, whole);
    expectTone("FM stereo station in mono", stereo, 1000, 8000);
    const double pilot = tonePower(stereo, 19000) / tonePower(stereo, 1000);
    check(pilot < 1e-6, "pilot / wanted power", pilot);

    iq.assign(length, { 0.0f, 0.0f });
    addFm(iq, STATION, 0.3, { { 1000, 20e3 }, { 10000, 20e3 } });
    const auto treble = demodulate(Mode::FM, iq, whole);
    const double ratio = amplitude(treble, 10000) / amplitude(treble, 1000);
    const double ideal = deemphasized(10000) / deemphasized(1000);
    check(std::abs(ratio / ideal - 1.0) < 0.1, "de-emphasis at 10 kHz", ratio);

    // The volume must not depend on the bandwidth. 250 kHz is the IF rate itself.
    iq.assign(length, { 0.0f, 0.0f });
    addFm(iq, STATION, 0.3, { { 1000, 30e3 } });
    ReceiverSettings settings;
    settings.mode = Mode::FM;
    settings.inputSampleRate = IQ_RATE;
    settings.stationOffset = STATION;
    Receiver receiver(settings);
    check(receiver.settings().bandwidth == 150e3, "FM default bandwidth",
          receiver.settings().bandwidth);
    for (const double bandwidth : { 100e3, 250e3, 0.0 }) {
        receiver.setBandwidth(bandwidth);
        std::vector<float> out;
        receiver.process(iq.data(), iq.size(), out);
        check(std::abs(amplitude(out, 1000) - 0.4 * deemphasized(1000)) < 0.02,
              "same volume at another bandwidth", amplitude(out, 1000));
    }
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

    testLiveChanges();
    testFm();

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

    bad.inputSampleRate = 200e3; // enough for AM
    bad.stationOffset = 0;
    bad.mode = Mode::FM;
    expectRejected("IQ rate too low for FM", bad);

    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
