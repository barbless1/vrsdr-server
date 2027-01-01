#include "signal_finder.h"

#include <algorithm>
#include <cmath>
#include <deque>

#include "seeker.h"

namespace vrsdr {

namespace {
constexpr double APART = 1.0 / 300;  // of the window: 1 degree of the app's screen
constexpr double STAYING_DB = 4;     // a signal already reported may be this much fainter
constexpr double RELIABLE_HZ = 500;  // finer than this, a carrier stands apart from its sidebands

double toDb(double power) { return 10 * std::log10(std::max(power, 1e-16)); }

struct Found { double hz, power; };
} // namespace

SignalFinder::SignalFinder(double rowsPerSecond)
    : every(std::max<size_t>(1, static_cast<size_t>(rowsPerSecond / 2))) {}

void SignalFinder::reset() { rows = 0; }

bool SignalFinder::add(const std::vector<float>& power) {
    if (rows == 0 || mean.size() != power.size()) {
        mean.assign(power.begin(), power.end());
        rows = 1;
    }
    else {
        rows++;
        const double weight = 1.0 / static_cast<double>(std::min(rows, 2 * every));
        for (size_t i = 0; i < mean.size(); i++) { mean[i] += (power[i] - mean[i]) * weight; }
    }
    return rows % every == 0;
}

SignalFinder::Report SignalFinder::find(Mode mode, double lowHz, double highHz) {
    Report report;
    Shape shape = shapeOf(mode);
    if (mode == Mode::FM) { // narrower than for the search: a strong station 300 kHz away hides nothing
        shape.width = 100e3;
        shape.apart = 150e3;
    }
    const size_t points = mean.size();
    const double step = (highHz - lowHz) / static_cast<double>(points);

    std::vector<double> sorted;
    for (const double p : mean) {
        if (p >= 0) { sorted.push_back(p); }
    }
    if (sorted.size() < points / 50 + 1) { return report; } // the radio is elsewhere
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 5), sorted.end());
    const double noise = sorted[sorted.size() / 5]; // the quietest fifth, even on a crowded band
    report.noiseDb = toDb(noise);
    report.topDb = toDb(*std::max_element(sorted.begin(), sorted.end()));
    if (shape.width > (highHz - lowHz) / 2) { return report; } // a station fills the window

    // Mean power around each point: of a whole station in FM and SSB, of the carrier in AM.
    const double width = mode == Mode::AM ? 0 : shape.width;
    const auto half = static_cast<std::ptrdiff_t>(std::max(1.0, std::round(width / step / 2)));
    const auto last = static_cast<std::ptrdiff_t>(points) - 1;
    std::vector<double> sum(points + 1, 0.0);
    for (size_t i = 0; i < points; i++) { sum[i + 1] = sum[i] + std::max(mean[i], 0.0); }
    const auto level = [&](std::ptrdiff_t from, std::ptrdiff_t to) {
        from = std::clamp<std::ptrdiff_t>(from, 0, last);
        to = std::clamp<std::ptrdiff_t>(to, 0, last);
        return (sum[static_cast<size_t>(to) + 1] - sum[static_cast<size_t>(from)]) / static_cast<double>(to - from + 1);
    };
    std::vector<double> around(points);
    double strongest = 0;
    for (std::ptrdiff_t i = 0; i <= last; i++) {
        around[static_cast<size_t>(i)] = level(i - half, i + half);
        strongest = std::max(strongest, around[static_cast<size_t>(i)]);
    }

    // A signal is the strongest of its surroundings: a maximum over a window that moves along.
    const double apart = std::max(shape.apart, APART * (highHz - lowHz));
    const auto reach = static_cast<std::ptrdiff_t>(std::max(1.0, std::floor(apart / step)));
    const double faintest = std::max(toDb(noise) + shape.overNoise, toDb(strongest) - shape.range);
    if (mode != modeBefore) { before.clear(); }
    modeBefore = mode;
    std::vector<Found> found;
    std::deque<std::ptrdiff_t> best; // places whose power falls from front to back
    std::ptrdiff_t next = 0;
    for (std::ptrdiff_t i = 0; i <= last; i++) {
        for (; next <= std::min(last, i + reach); next++) {
            while (!best.empty() && around[static_cast<size_t>(best.back())] < around[static_cast<size_t>(next)]) { best.pop_back(); }
            best.push_back(next);
        }
        while (best.front() < i - reach) { best.pop_front(); }
        if (best.front() != i) { continue; }

        double hz = lowHz + static_cast<double>(i) * step - shape.side;
        const double tolerance = std::max(1.5 * step, mode == Mode::AM ? 100.0 : shape.apart / 3);
        const auto known = std::find_if(before.begin(), before.end(), [&](double b) { return std::abs(b - hz) <= tolerance; });
        const double power = around[static_cast<size_t>(i)];
        if (toDb(power) < faintest - (known != before.end() ? STAYING_DB : 0)) { continue; }
        if (shape.carrier > 0 && step < RELIABLE_HZ) { // else speech in SSB passes for carriers
            const auto places = [&](double offset) { return i + static_cast<std::ptrdiff_t>(std::round(offset / step)); };
            const double beside = std::max(level(places(-2500), places(-1000)), level(places(1000), places(2500)));
            if (toDb(power) < toDb(beside) + shape.carrier) { continue; }
        }
        // To the channel it belongs to, if the picture is fine enough to say. And never a little
        // to and fro: the radio would be retuned by it.
        if (known != before.end()) { hz = *known; }
        else {
            const Band band = bandAround(mode, hz);
            const double channel = band.low + std::round((hz - band.low) / band.step) * band.step;
            hz = std::abs(channel - hz) <= tolerance ? channel : std::round(hz / 10) * 10;
        }
        found.push_back({ std::round(hz), power });
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.power > b.power; });
    if (found.size() > MAX_SIGNALS) { found.resize(MAX_SIGNALS); }
    for (const Found& f : found) { report.hz.push_back(f.hz); }
    std::sort(report.hz.begin(), report.hz.end());
    report.hz.erase(std::unique(report.hz.begin(), report.hz.end()), report.hz.end());
    before = report.hz;
    return report;
}

} // namespace vrsdr
