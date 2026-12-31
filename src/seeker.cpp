#include "seeker.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace vrsdr {

namespace {

constexpr double USABLE_SPAN = 0.4;     // of the sample rate, each side: filters fade beyond
constexpr double SETTLE_SECONDS = 0.3;  // IQ on its way from the old frequency
constexpr double ALWAYS = 1e6;          // rows per second: one after the other

// How a station looks in the spectrum.
struct Shape {
    double width;     // Hz, the part that is measured
    double side;      // its middle, from the station's frequency
    double apart;     // no two stations are closer: only the strongest counts
    double overNoise; // dB, in that width
    double range;     // dB below the strongest in view; fainter ones are its echoes in the radio
    double carrier;   // dB over what is just beside it; 0: need not have one
    double seconds;   // measured for so long
};

Shape shapeOf(Mode mode) {
    switch (mode) {
    case Mode::FM: return { 150e3, 0, 200e3, 10, 45, 0, 0.12 };
    case Mode::AM: return { 1000, 0, 5000, 12, 60, 6, 0.15 };
    case Mode::USB: return { 2400, 1500, 3000, 8, 60, 0, 0.4 }; // speech has pauses
    default: return { 2400, -1500, 3000, 8, 60, 0, 0.4 };
    }
}

constexpr Band FM_BAND = { 87.5e6, 108e6, 100e3 };

// Broadcasting (European channels on long and medium wave), CB and aircraft.
constexpr Band AM_BANDS[] = {
    { 153e3, 279e3, 9e3 },       { 531e3, 1602e3, 9e3 },      { 2300e3, 2495e3, 5e3 },
    { 3200e3, 3400e3, 5e3 },     { 3900e3, 4000e3, 5e3 },     { 4750e3, 5060e3, 5e3 },
    { 5900e3, 6200e3, 5e3 },     { 7200e3, 7450e3, 5e3 },     { 9400e3, 9900e3, 5e3 },
    { 11600e3, 12100e3, 5e3 },   { 13570e3, 13870e3, 5e3 },   { 15100e3, 15800e3, 5e3 },
    { 17480e3, 17900e3, 5e3 },   { 18900e3, 19020e3, 5e3 },   { 21450e3, 21850e3, 5e3 },
    { 25670e3, 26100e3, 5e3 },   { 26965e3, 27405e3, 10e3 },  { 118e6, 137e6, 25e3 / 3 },
};
// Amateur radio, region 1.
constexpr Band SSB_BANDS[] = {
    { 1810e3, 2000e3, 1e3 },     { 3500e3, 3800e3, 1e3 },     { 5351e3, 5366e3, 1e3 },
    { 7000e3, 7200e3, 1e3 },     { 14000e3, 14350e3, 1e3 },   { 18068e3, 18168e3, 1e3 },
    { 21000e3, 21450e3, 1e3 },   { 24890e3, 24990e3, 1e3 },   { 28000e3, 29700e3, 1e3 },
};
constexpr double AROUND = 500e3; // each side, outside every band

size_t fftSize(double sampleRate) { // fine enough to tell a carrier from its neighbours
    size_t size = Spectrum::MIN_SIZE;
    while (size < Spectrum::MAX_SIZE && sampleRate / size > 300) { size *= 2; }
    return size;
}

double fromByte(uint8_t v) {
    static const auto table = [] {
        std::array<double, 256> t{};
        for (size_t i = 0; i < t.size(); i++) {
            t[i] = std::pow(10, (Spectrum::DB_MIN + i / 255.0 *
                                 (Spectrum::DB_MAX - Spectrum::DB_MIN)) / 10);
        }
        return t;
    }();
    return table[v];
}

double toDb(double power) { return 10 * std::log10(std::max(power, 1e-14)); }

} // namespace

Band bandAround(Mode mode, double hz) {
    if (mode == Mode::FM) { return FM_BAND; }
    const bool am = mode == Mode::AM;
    const Band* first = am ? std::begin(AM_BANDS) : std::begin(SSB_BANDS);
    const Band* last = am ? std::end(AM_BANDS) : std::end(SSB_BANDS);
    const Band* band = std::find_if(first, last, [&](const Band& b) {
        return hz >= b.low - b.step && hz <= b.high + b.step;
    });
    if (band != last) { return *band; }
    const double step = am ? 5e3 : 1e3;
    const double low = std::max(10e3, std::floor((hz - AROUND) / step) * step);
    return { low, low + 2 * AROUND, step };
}

Seeker::Seeker(Mode mode, double fromHz, double sampleRate)
    : mode(mode), sampleRate(sampleRate), band(bandAround(mode, fromHz)),
      spectrum(fftSize(sampleRate), sampleRate, ALWAYS), power(fftSize(sampleRate)) {
    const double next = band.low + (std::floor((fromHz - band.low) / band.step + 1e-6) + 1) * band.step;
    openWindow(next);
}

void Seeker::openWindow(double low) {
    if (low > band.high + 1 || low < band.low) { low = band.low; }
    const Shape shape = shapeOf(mode);
    // How far from the centre a channel can be measured, and judged: with its neighbours.
    const double reach = USABLE_SPAN * sampleRate - shape.width / 2 - std::abs(shape.side);
    const double steps = std::floor((reach - shape.apart) / band.step - 0.5);
    lowHz = low;
    if (steps < 0) { // a narrow spectrum: one channel at a time
        centerHz = low + std::clamp(reach, 0.0, band.step / 2);
        highHz = low;
    }
    else { // the centre, where the radio has a spike of its own, falls between two channels
        centerHz = low + (steps + 0.5) * band.step;
        highHz = std::min(band.high, low + (2 * steps + 1) * band.step);
    }
    atHz = low;
    settling = static_cast<size_t>(SETTLE_SECONDS * sampleRate);
    rowsLeft = std::max<size_t>(1, static_cast<size_t>(shape.seconds * sampleRate / power.size()));
    std::fill(power.begin(), power.end(), 0.0);
}

Seeker::State Seeker::process(const dsp::complex_t* iq, size_t count) {
    const size_t skipped = std::min(count, settling);
    settling -= skipped;
    spectrum.process(iq + skipped, count - skipped, [&](const std::vector<uint8_t>& row) {
        if (rowsLeft == 0) { return; }
        rowsLeft--;
        for (size_t i = 0; i < row.size(); i++) { power[i] += fromByte(row[i]); }
    });
    if (rowsLeft > 0) { return State::LOOKING; }
    if (pick()) { return State::FOUND; }
    openWindow(highHz + band.step);
    return State::MOVED;
}

// Mean power per bin between two frequencies.
double Seeker::levelDb(double low, double high) const {
    const double bin = sampleRate / power.size();
    const double middle = power.size() / 2.0;
    const auto index = [&](double hz) {
        return static_cast<size_t>(std::clamp(std::round((hz - centerHz) / bin + middle), 0.0,
                                              power.size() - 1.0));
    };
    const size_t first = index(low), last = index(high);
    double sum = 0;
    for (size_t i = first; i <= last; i++) { sum += power[i]; }
    return toDb(sum / (last - first + 1));
}

bool Seeker::pick() {
    const Shape shape = shapeOf(mode);
    const size_t size = power.size();
    const double bin = sampleRate / size;

    // The radio's own spike at the centre: replaced by what is beside it.
    const size_t spike = std::max<size_t>(3, static_cast<size_t>(std::ceil(1500 / bin)));
    const size_t middle = size / 2;
    double beside = 0;
    for (size_t i = 1; i <= 3; i++) {
        beside += (power[middle - spike - i] + power[middle + spike + i]) / 6;
    }
    std::fill(power.begin() + middle - spike, power.begin() + middle + spike + 1, beside);

    // Noise: the quietest fifth of the spectrum, even on a crowded band.
    const size_t edge = static_cast<size_t>((0.5 - USABLE_SPAN) * size);
    std::vector<double> sorted(power.begin() + edge, power.end() - edge);
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 5, sorted.end());
    const double noise = toDb(sorted[sorted.size() / 5]);

    const auto level = [&](double hz) {
        const double at = hz + shape.side;
        return levelDb(at - shape.width / 2, at + shape.width / 2);
    };
    const double reach = USABLE_SPAN * sampleRate - shape.width / 2 - std::abs(shape.side) + 1;
    const int neighbours = static_cast<int>(std::floor(shape.apart / band.step + 1e-6));
    const int channels = static_cast<int>(std::round((highHz - lowHz) / band.step));
    double faintest = noise + shape.overNoise;
    for (double hz = centerHz - reach; hz <= centerHz + reach; hz += shape.width / 2) {
        faintest = std::max(faintest, level(hz) - shape.range);
    }
    for (int c = 0; c <= channels; c++) {
        const double hz = lowHz + c * band.step;
        const double here = level(hz);
        if (here < faintest) { continue; }
        bool strongest = true;
        for (int n = -neighbours; n <= neighbours && strongest; n++) {
            const double other = hz + n * band.step;
            if (n == 0 || std::abs(other - centerHz) > reach) { continue; }
            const double there = level(other);
            strongest = n < 0 ? there < here : there <= here;
        }
        if (!strongest) { continue; }
        if (shape.carrier > 0) { // else the edge of a strong station passes for one
            const double low = levelDb(hz - 2500, hz - 1000), high = levelDb(hz + 1000, hz + 2500);
            if (here < std::max(low, high) + shape.carrier) { continue; }
        }
        atHz = std::round(hz);
        return true;
    }
    return false;
}

} // namespace vrsdr
