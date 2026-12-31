// Seeker on simulated bands: stations, noise and the radio's own spike at its centre.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "seeker.h"

using namespace vrsdr;

namespace {

constexpr double PI = 3.14159265358979323846;

int failures = 0;

void check(bool ok, const char* what, double value) {
    std::printf("%s  %-58s %.4f\n", ok ? "ok  " : "FAIL", what, value);
    if (!ok) { failures++; }
}

struct Station {
    double hz;
    double amplitude; // full scale is 1
};

// What a radio tuned to center receives. SSB stations are three tones, as of a voice.
class Air {
public:
    Air(Mode mode, std::vector<Station> stations, double rate, bool eightBits = false)
        : mode(mode), stations(std::move(stations)), rate(rate), eightBits(eightBits) {}

    std::vector<dsp::complex_t> receive(double center, size_t count) {
        std::normal_distribution<float> hiss(0, eightBits ? 0.0005f : 0.003f);
        std::vector<dsp::complex_t> iq(count);
        for (auto& v : iq) { v = { 0.05f + hiss(random), hiss(random) }; } // 0.05: the spike
        for (size_t s = 0; s < stations.size(); s++) {
            const double offset = stations[s].hz - center;
            if (std::abs(offset) > 0.49 * rate) { continue; }
            const double tone = 400 + 170 * s;
            for (size_t i = 0; i < count; i++) {
                const double t = (at + i) / rate;
                const double carrier = 2 * PI * std::fmod(offset * t, 1.0);
                if (mode == Mode::FM) {
                    add(iq[i], stations[s].amplitude,
                        carrier + 45e3 / tone * std::sin(2 * PI * tone * t));
                }
                else if (mode == Mode::AM) {
                    add(iq[i], stations[s].amplitude * (1 + 0.6 * std::sin(2 * PI * tone * t)), carrier);
                }
                else {
                    const double side = mode == Mode::USB ? 1 : -1;
                    for (const double f : { 500.0, 1200.0, 2300.0 }) {
                        add(iq[i], stations[s].amplitude, carrier + side * 2 * PI * f * t);
                    }
                }
            }
        }
        if (eightBits) { // and hardly any noise to hide the rounding
            for (auto& v : iq) {
                v = { std::round(v.re * 128) / 128, std::round(v.im * 128) / 128 };
            }
        }
        at += count;
        return iq;
    }

private:
    static void add(dsp::complex_t& v, double amplitude, double phase) {
        v.re += static_cast<float>(amplitude * std::cos(phase));
        v.im += static_cast<float>(amplitude * std::sin(phase));
    }
    Mode mode;
    std::vector<Station> stations;
    double rate;
    bool eightBits;
    size_t at = 0;
    std::mt19937 random{ 1 };
};

// The next station above fromHz, or 0 if there is none within the given time.
double seek(Air& air, Mode mode, double fromHz, double rate, double seconds, double* took = nullptr) {
    Seeker seeker(mode, fromHz, rate);
    const size_t block = static_cast<size_t>(rate / 50);
    for (double t = 0; t < seconds; t += 0.02) {
        const auto iq = air.receive(seeker.center(), block);
        if (seeker.process(iq.data(), iq.size()) == Seeker::State::FOUND) {
            if (took) { *took = t; }
            return seeker.at();
        }
    }
    return 0;
}

void testBand(const char* what, Mode mode, std::vector<Station> stations, double fromHz, double rate) {
    std::printf("-- %s\n", what);
    Air air(mode, stations, rate);
    double at = fromHz;
    for (size_t i = 0; i <= stations.size(); i++) { // once round, and to the first again
        at = seek(air, mode, at, rate, rate < 2e6 ? 60 : 20); // a slow radio sees less at a time
        const double expected = stations[i % stations.size()].hz;
        check(std::abs(at - expected) < 1, "station found (MHz)", at / 1e6);
        at = expected;
    }
}

} // namespace

int main() {
    // Strong and weak ones, neighbours 400 kHz apart, both ends of the band.
    testBand("FM", Mode::FM,
             { { 87.6e6, 0.03 }, { 94.3e6, 0.004 }, { 94.7e6, 0.2 }, { 101.8e6, 0.02 }, { 107.9e6, 0.05 } },
             98e6 - 11e6, 2.048e6);
    testBand("FM, a fast radio", Mode::FM, { { 88e6, 0.03 }, { 99.4e6, 0.05 }, { 104.6e6, 0.05 } },
             87.5e6, 4e6);
    testBand("FM, a slow radio", Mode::FM, { { 87.7e6, 0.1 } }, 87.5e6, 1e6);
    testBand("AM, 49 m", Mode::AM,
             { { 5900e3, 0.05 }, { 6005e3, 0.001 }, { 6070e3, 0.2 }, { 6085e3, 0.01 }, { 6200e3, 0.02 } },
             5890e3, 2e6);
    testBand("medium wave", Mode::AM, { { 531e3, 0.02 }, { 864e3, 0.02 }, { 1602e3, 0.02 } }, 1610e3, 2e6);
    testBand("aircraft", Mode::AM, { { 118.5e6, 0.01 }, { 127.0e6, 0.01 } }, 118e6, 4e6);
    testBand("USB, 20 m", Mode::USB, { { 14074e3, 0.003 }, { 14195e3, 0.02 }, { 14250e3, 0.005 } },
             14000e3, 2e6);
    testBand("LSB, 40 m", Mode::LSB, { { 7074e3, 0.003 }, { 7150e3, 0.02 } }, 7000e3, 2e6);

    std::printf("-- an empty band\n");
    for (const Mode mode : { Mode::FM, Mode::AM, Mode::USB }) {
        Air nothing(mode, {}, 2e6);
        const double from = mode == Mode::FM ? 98e6 : mode == Mode::AM ? 9500e3 : 14100e3;
        check(seek(nothing, mode, from, 2e6, 25) == 0, "noise is not a station", from / 1e6);
    }
    std::printf("-- the echoes of a strong station in an 8-bit radio\n");
    Air strong(Mode::FM, { { 98e6, 0.4 } }, 2.048e6, true);
    check(seek(strong, Mode::FM, 95e6, 2.048e6, 20) == 98e6, "FM: only the station", 98);
    Air carrier(Mode::AM, { { 7200e3, 0.4 } }, 2.048e6, true);
    check(seek(carrier, Mode::AM, 7250e3, 2.048e6, 20) == 7200e3, "AM: only the station", 7.2);
    double took = 0;
    Air one(Mode::FM, { { 98e6, 0.05 } }, 4e6);
    seek(one, Mode::FM, 98e6, 4e6, 30, &took);
    check(took < 6, "once round the FM band at 4 MS/s (seconds)", took);

    check(bandAround(Mode::AM, 7205e3).high == 7450e3, "AM: the band around (MHz)", 7.45);
    const Band other = bandAround(Mode::AM, 8000e3);
    check(other.low == 7500e3 && other.high == 8500e3, "elsewhere: 500 kHz each side", other.low / 1e6);
    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
