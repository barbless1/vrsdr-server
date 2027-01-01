#include "spectrum_view.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <dsp/window/nuttall.h>

#include "spectrum.h"

namespace vrsdr {

namespace {
// SDR++'s decimation filters are flat within 0.7 dB up to here, and what folds back is
// 100 dB down (computed from their taps for every ratio).
constexpr double USABLE = 0.42; // of the decimated rate, each side
constexpr unsigned int MAX_RATIO = 4096; // SDR++ has filters up to 8192
constexpr size_t BLOCK = 16384;
constexpr double PI = 3.14159265358979323846;

// Wide views have time for many transforms per row; their mean makes the noise calm and
// catches short signals. More than this would only cost time.
constexpr double MAX_TRANSFORMS = 16;
// A narrow view needs a long look. Longer than this, the picture would lag behind the sound.
constexpr double MAX_LOOK_SECONDS = 0.2;
} // namespace

SpectrumView::SpectrumView(size_t points, double sampleRate, double rowsPerSecond)
    : points(points), sampleRate(sampleRate), rowsPerSecond(rowsPerSecond), rate(sampleRate) {
    if (points < Spectrum::MIN_SIZE || points > Spectrum::MAX_SIZE || (points & (points - 1)) != 0) {
        throw std::invalid_argument("Spectrum size must be a power of two from 256 to 8192");
    }
    if (!(sampleRate > 0) || !(rowsPerSecond > 0)) {
        throw std::invalid_argument("Spectrum needs a positive sample rate and row rate");
    }
    row.resize(points);
    linear.resize(points);
    block.resize(BLOCK);
    shifter.init(nullptr, 0.0);
    rowIn = rate / rowsPerSecond;
    show(0, -sampleRate / 2, sampleRate / 2);
}

SpectrumView::~SpectrumView() {
    fftwf_destroy_plan(fft);
    fftwf_free(input);
    fftwf_free(output);
}

void SpectrumView::plan(size_t newSize) {
    if (newSize == size) { return; }
    if (fft) { fftwf_destroy_plan(fft); }
    fftwf_free(input);
    fftwf_free(output);
    size = newSize;
    recent.resize(size);
    window.resize(size);
    for (size_t i = 0; i < size; i++) { window[i] = static_cast<float>(dsp::window::nuttall(i, size)); }
    input = fftwf_alloc_complex(size);
    output = fftwf_alloc_complex(size);
    fft = fftwf_plan_dft_1d(static_cast<int>(size), input, output, FFTW_FORWARD, FFTW_ESTIMATE);
}

void SpectrumView::show(double centerHz, double lowHz, double highHz) {
    if (centerHz == center && lowHz == low && highHz == high) { return; }
    center = centerHz;
    low = lowHz;
    high = highHz;

    const double step = (high - low) / static_cast<double>(points);
    const double from = std::max(low - step, center - sampleRate / 2);
    const double to = std::min(high + step, center + sampleRate / 2);
    visible = to > from;
    unsigned int newRatio = 1;
    while (visible && newRatio < MAX_RATIO && sampleRate / newRatio >= 2 * MIN_WIDTH &&
           to - from <= USABLE * sampleRate / newRatio) {
        newRatio *= 2;
    }
    shift = newRatio > 1 ? (from + to) / 2 - center : 0;
    shifter.setOffset(-shift, sampleRate);
    if (newRatio != ratio) {
        ratio = newRatio;
        decimator.reset();
        if (ratio > 1) {
            decimator = std::make_unique<dsp::multirate::PowerDecimator<dsp::complex_t>>();
            decimator->init(nullptr, ratio);
        }
    }

    // The FFT is at least as fine as the picture.
    const double newRate = sampleRate / ratio;
    size_t newSize = Spectrum::MIN_SIZE;
    while (static_cast<double>(newSize) < newRate / step * (1 - 1e-9) &&
           2 * static_cast<double>(newSize) <= MAX_LOOK_SECONDS * newRate) {
        newSize *= 2;
    }
    plan(newSize);

    // The next row stays due when it was: a view that is being dragged goes on moving.
    rowIn *= newRate / rate;
    rate = newRate;
    rowEvery = rate / rowsPerSecond;
    transformEvery = rowEvery / std::clamp(std::floor(rowEvery / static_cast<double>(size)), 1.0, MAX_TRANSFORMS);
    enough = std::min(size, std::max(size / 8, static_cast<size_t>(rowEvery / 4)));
    clear();
}

void SpectrumView::clear() {
    if (decimator) { decimator->reset(); }
    writeAt = filled = 0;
    transforms = 0;
    transformIn = transformEvery;
}

void SpectrumView::process(const dsp::complex_t* iq, size_t count,
                           const std::function<void(const std::vector<uint8_t>&)>& onRow) {
    if (ratio == 1) {
        feed(iq, count, onRow);
        return;
    }
    while (count > 0) {
        const int n = static_cast<int>(std::min(count, BLOCK));
        shifter.process(n, iq, block.data());
        feed(block.data(), static_cast<size_t>(decimator->process(n, block.data(), block.data())), onRow);
        iq += n;
        count -= static_cast<size_t>(n);
    }
}

void SpectrumView::feed(const dsp::complex_t* iq, size_t count,
                        const std::function<void(const std::vector<uint8_t>&)>& onRow) {
    while (count > 0) {
        // Up to the next thing to do. Just after a change of view that may be a row that is
        // due already, once there are enough samples for a coarse one.
        double next = std::ceil(std::min(transformIn, rowIn));
        if (filled < enough) { next = std::max(next, static_cast<double>(enough - filled)); }
        const size_t n = std::min(count, static_cast<size_t>(std::max(next, 1.0)));
        keep(iq, n);
        iq += n;
        count -= n;
        transformIn -= static_cast<double>(n);
        rowIn -= static_cast<double>(n);
        if (filled < enough) { continue; }

        if (transformIn <= 0 || (rowIn <= 0 && transforms == 0)) {
            transform();
            transformIn = std::max(transformIn, -1.0) + transformEvery;
        }
        if (rowIn <= 0) {
            finishRow();
            rowIn = std::max(rowIn, -1.0) + rowEvery;
            onRow(row);
        }
    }
}

void SpectrumView::keep(const dsp::complex_t* iq, size_t count) {
    if (count > size) {
        iq += count - size;
        count = size;
    }
    const size_t first = std::min(count, size - writeAt);
    std::copy(iq, iq + first, recent.begin() + static_cast<std::ptrdiff_t>(writeAt));
    std::copy(iq + first, iq + count, recent.begin());
    writeAt = (writeAt + count) % size;
    filled = std::min(filled + count, size);
}

// Radios put a strong signal of their own at the exact centre (a HackRF: 37 dB over the noise).
// It is a constant, so what it adds to the FFT is known: that is taken out, and the three
// points it covered get the level beside them, or a dark line would be left.
void SpectrumView::removeSpike() {
    const double at = static_cast<double>(size) / 2 - shift * static_cast<double>(size) / rate;
    if (at < 4 || at > static_cast<double>(size) - 5) { return; }
    const double turn = 2 * PI * (at - static_cast<double>(size) / 2) / static_cast<double>(size);
    const double c = std::cos(turn), s = std::sin(turn);
    double re = 0, im = 0, total = 0, x = 1, y = 0; // x + iy turns with the spike
    const size_t oldest = (writeAt + size - filled) % size;
    const auto windowAt = [&](size_t i) {
        return filled == size ? window[i] : static_cast<float>(dsp::window::nuttall(i, filled));
    };
    for (size_t i = 0; i < filled; i++) {
        const dsp::complex_t& sample = recent[(oldest + i) % size];
        const double w = windowAt(i);
        re += w * (sample.re * x + sample.im * y);
        im += w * (sample.im * x - sample.re * y);
        total += w;
        const double turned = x * c - y * s;
        y = x * s + y * c;
        x = turned;
    }
    re /= total;
    im /= total;
    x = 1;
    y = 0;
    for (size_t i = 0; i < filled; i++) {
        const double w = (i % 2) ? -windowAt(i) : windowAt(i);
        input[i][0] -= static_cast<float>(w * (re * x - im * y));
        input[i][1] -= static_cast<float>(w * (re * y + im * x));
        const double turned = x * c - y * s;
        y = x * s + y * c;
        x = turned;
    }
}

// Adds the power of the latest samples to the row.
void SpectrumView::transform() {
    if (transforms++ == 0) { sum.assign(size, 0.0f); }
    if (!visible) { return; }
    const size_t oldest = (writeAt + size - filled) % size;
    for (size_t i = 0; i < filled; i++) {
        const dsp::complex_t& sample = recent[(oldest + i) % size];
        float w = filled == size ? window[i]
                                 : static_cast<float>(dsp::window::nuttall(i, filled));
        if (i % 2) { w = -w; } // moves the middle frequency to the middle of the result
        input[i][0] = sample.re * w;
        input[i][1] = sample.im * w;
    }
    for (size_t i = filled; i < size; i++) { input[i][0] = input[i][1] = 0.0f; }
    removeSpike();
    fftwf_execute(fft);
    const float scale = 1.0f / (static_cast<float>(filled) * static_cast<float>(filled));
    for (size_t i = 0; i < size; i++) {
        sum[i] += (output[i][0] * output[i][0] + output[i][1] * output[i][1]) * scale;
    }
}

// Each point of the row is the mean of the FFT over its width. The strongest value instead
// would draw stripes in the noise, where points that cover two values of the FFT alternate
// with points that cover one.
void SpectrumView::finishRow() {
    const double step = (high - low) / static_cast<double>(points);
    const double perHz = static_cast<double>(size) / rate;
    const double half = std::max(step * perHz, 1.0) / 2;
    const double scale = 255.0 / (Spectrum::DB_MAX - Spectrum::DB_MIN);
    const double spike = static_cast<double>(size) / 2 - shift * perHz;
    if (visible && spike >= 4 && spike <= static_cast<double>(size) - 5) {
        const auto k = static_cast<size_t>(std::lround(spike));
        const float beside = (sum[k - 3] + sum[k - 2] + sum[k + 2] + sum[k + 3]) / 4;
        sum[k - 1] = sum[k] = sum[k + 1] = beside;
    }
    for (size_t i = 0; i < points; i++) {
        const double offset = low + static_cast<double>(i) * step - center;
        row[i] = 0;
        linear[i] = -1.0f;
        if (!visible || offset < -sampleRate / 2 || offset >= sampleRate / 2) { continue; }
        const double at = (offset - shift) * perHz + static_cast<double>(size) / 2;
        const double from = std::max(at - half, -0.5), to = std::min(at + half, static_cast<double>(size) - 0.5);
        double power = 0, width = 0;
        for (auto k = static_cast<size_t>(from + 0.5); k < size && static_cast<double>(k) - 0.5 < to; k++) {
            const double share = std::min(to, static_cast<double>(k) + 0.5) - std::max(from, static_cast<double>(k) - 0.5);
            power += share * sum[k];
            width += share;
        }
        if (!(width > 0)) { continue; }
        power /= width * static_cast<double>(transforms);
        linear[i] = static_cast<float>(power);
        if (!(power > 0)) { continue; }
        const double db = 10 * std::log10(power);
        row[i] = static_cast<uint8_t>(std::clamp((db - Spectrum::DB_MIN) * scale, 0.0, 255.0) + 0.5);
    }
    transforms = 0;
}

} // namespace vrsdr
