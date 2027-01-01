// SignalFinder on simulated bands, seen through SpectrumView: where the signals are in each
// mode, that they stay put, and the radio's own spike at its centre.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "signal_finder.h"
#include "spectrum.h"
#include "spectrum_view.h"

using namespace vrsdr;

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr size_t POINTS = 4096;
int failures = 0;

void check(bool ok, const char* what, double value) {
    std::printf("%s  %-58s %.4f\n", ok ? "ok  " : "FAIL", what, value);
    if (!ok) { failures++; }
}

struct Station {
    double hz;
    double amplitude; // full scale is 1
};

struct Scene {
    const char* what;
    Mode mode;
    double rate, center, low, high;
    std::vector<Station> stations;
    double tolerance = 0; // Hz; channels are exact
    bool none = false;    // nothing should be found
};

struct Seen {
    std::vector<std::vector<double>> reports;
    SignalFinder::Report last;
    std::vector<uint8_t> row;
};

Seen watch(const Scene& s, double seconds) {
    std::mt19937 random(1);
    std::normal_distribution<float> hiss(0, 0.003f);
    SpectrumView view(POINTS, s.rate, 20);
    view.show(s.center, s.low, s.high);
    SignalFinder finder(20);
    Seen seen;
    std::vector<dsp::complex_t> iq(static_cast<size_t>(s.rate / 50));
    size_t at = 0;
    for (double t = 0; t < seconds; t += 0.02) {
        for (auto& v : iq) { v = { 0.05f + hiss(random), hiss(random) - 0.02f }; } // the spike
        for (size_t n = 0; n < s.stations.size(); n++) {
            const double offset = s.stations[n].hz - s.center, tone = 400 + 170 * static_cast<double>(n);
            for (size_t i = 0; i < iq.size(); i++) {
                const double when = static_cast<double>(at + i) / s.rate;
                const double carrier = 2 * PI * std::fmod(offset * when, 1.0);
                const double voice = std::sin(2 * PI * tone * when);
                const auto add = [&](double amplitude, double phase) {
                    iq[i].re += static_cast<float>(amplitude * std::cos(phase));
                    iq[i].im += static_cast<float>(amplitude * std::sin(phase));
                };
                if (s.mode == Mode::FM) { add(s.stations[n].amplitude, carrier + 45e3 / tone * voice); }
                else if (s.mode == Mode::AM) { add(s.stations[n].amplitude * (1 + 0.6 * voice), carrier); }
                else {
                    for (const double f : { 500.0, 1200.0, 2300.0 }) {
                        add(s.stations[n].amplitude, carrier + (s.mode == Mode::USB ? 1 : -1) * 2 * PI * f * when);
                    }
                }
            }
        }
        at += iq.size();
        view.process(iq.data(), iq.size(), [&](const std::vector<uint8_t>& row) {
            seen.row = row;
            if (finder.add(view.power())) {
                seen.last = finder.find(s.mode, s.low, s.high);
                seen.reports.push_back(seen.last.hz);
            }
        });
    }
    return seen;
}

void testScene(const Scene& s) {
    std::printf("-- %s\n", s.what);
    const Seen seen = watch(s, 2.5);
    check(seen.reports.size() == 5, "two reports a second", static_cast<double>(seen.reports.size()));
    std::vector<double> expected;
    if (!s.none) {
        for (const Station& station : s.stations) { expected.push_back(station.hz); }
    }
    const bool right = seen.last.hz.size() == expected.size() &&
                       std::equal(expected.begin(), expected.end(), seen.last.hz.begin(),
                                  [&](double a, double b) { return std::abs(a - b) <= s.tolerance; });
    check(right, "the signals, and no others", static_cast<double>(seen.last.hz.size()));
    if (!right) {
        for (const double hz : seen.last.hz) { std::printf("      %.0f\n", hz); }
    }
    bool still = true; // once they have all been seen
    for (size_t i = 3; i < seen.reports.size(); i++) { still = still && seen.reports[i] == seen.reports[2]; }
    check(still, "they do not move", still);

    // The spike is gone, and there is no gap in its place.
    const double step = (s.high - s.low) / POINTS;
    const auto middle = static_cast<long>(std::lround((s.center - s.low) / step));
    if (middle < 20 || middle > static_cast<long>(POINTS) - 20) { return; }
    const auto toDb = [](double v) { return Spectrum::DB_MIN + v / 255 * (Spectrum::DB_MAX - Spectrum::DB_MIN); };
    const auto bounds = std::minmax_element(seen.row.begin() + middle - 5, seen.row.begin() + middle + 6);
    check(toDb(*bounds.second) < seen.last.noiseDb + 14, "no spike at the radio's centre (dB over noise)", toDb(*bounds.second) - seen.last.noiseDb);
    check(toDb(*bounds.first) > seen.last.noiseDb - 25, "and no gap (dB over noise)", toDb(*bounds.first) - seen.last.noiseDb);
}

} // namespace

int main() {
    testScene({ "FM, 2 MHz", Mode::FM, 2.048e6, 97.9e6, 96.9e6, 98.9e6,
                { { 97.2e6, 0.02 }, { 98.0e6, 0.2 }, { 98.4e6, 0.03 } } });
    testScene({ "FM, a weak station 300 kHz beside a strong one", Mode::FM, 2.048e6, 97.9e6, 96.9e6, 98.9e6,
                { { 97.7e6, 0.01 }, { 98.0e6, 0.2 }, { 98.3e6, 0.01 } } });
    testScene({ "FM, 10 MHz", Mode::FM, 10e6, 99e6, 94e6, 104e6,
                { { 94.3e6, 0.02 }, { 97.7e6, 0.1 }, { 99.4e6, 0.05 }, { 101.8e6, 0.05 } } });
    testScene({ "AM, 2 MHz", Mode::AM, 2.048e6, 6.0e6, 5.0e6, 7.0e6,
                { { 5900e3, 0.05 }, { 6070e3, 0.2 }, { 6085e3, 0.01 }, { 6200e3, 0.02 } } });
    testScene({ "AM, 50 kHz", Mode::AM, 2.048e6, 5.97e6, 6.05e6, 6.1e6, { { 6070e3, 0.2 }, { 6085e3, 0.002 } } });
    testScene({ "AM, a station beside the channels", Mode::AM, 2.048e6, 5.97e6, 6.0e6, 6.2e6, { { 6072340, 0.02 } }, 50 });
    testScene({ "AM, 20 MHz", Mode::AM, 20e6, 10e6, 0, 20e6, { { 6070e3, 0.2 }, { 15.1e6, 0.05 } } });
    testScene({ "USB, 20 m", Mode::USB, 2.048e6, 14.1e6, 14.0e6, 14.35e6,
                { { 14074e3, 0.003 }, { 14195e3, 0.02 }, { 14250e3, 0.005 } } });
    testScene({ "LSB, 40 m", Mode::LSB, 2.048e6, 7.0e6, 7.0e6, 7.2e6, { { 7074e3, 0.003 }, { 7150e3, 0.02 } } });
    for (const Mode mode : { Mode::AM, Mode::USB, Mode::FM }) {
        const double half = mode == Mode::FM ? 1e6 : mode == Mode::AM ? 500e3 : 25e3;
        testScene({ "nothing but noise", mode, 2.048e6, 9.9e6, 9.9e6 - half, 9.9e6 + half, {} });
    }
    testScene({ "FM, 200 kHz", Mode::FM, 2.048e6, 97.9e6, 97.92e6, 98.12e6, { { 98e6, 0.1 } } });
    testScene({ "a station as wide as the window", Mode::FM, 2.048e6, 97.9e6, 97.95e6, 98.05e6, { { 98e6, 0.1 } }, 0, true });
    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
