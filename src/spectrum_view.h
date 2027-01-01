// IQ in, rows for the big screen out: a chosen part of the spectrum, always with the same
// number of points, however narrow it is. A narrow part is first shifted to the middle and
// decimated, so that a small FFT shows fine detail. Levels as in Spectrum.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
#include <fftw3.h>
#include <dsp/channel/frequency_xlator.h>
#include <dsp/multirate/power_decimator.h>

namespace vrsdr {

class SpectrumView {
public:
    static constexpr double MIN_WIDTH = 10e3; // Hz

    // points must be a power of two, as in Spectrum. Throws std::invalid_argument.
    SpectrumView(size_t points, double sampleRate, double rowsPerSecond);
    ~SpectrumView();
    SpectrumView(const SpectrumView&) = delete;
    SpectrumView& operator=(const SpectrumView&) = delete;

    // The radio is at centerHz; the rows go from lowHz to highHz. Point i is at
    // lowHz + i * (highHz - lowHz) / points, and 0 where the radio receives nothing.
    void show(double centerHz, double lowHz, double highHz);

    // Forgets the samples so far: they came from another frequency.
    void clear();

    double lowHz() const { return low; }
    double highHz() const { return high; }

    // Of the last row: power per point, -1 where the radio receives nothing.
    const std::vector<float>& power() const { return linear; }

    // Consumes IQ samples and calls onRow for every completed row.
    void process(const dsp::complex_t* iq, size_t count,
                 const std::function<void(const std::vector<uint8_t>&)>& onRow);

private:
    void plan(size_t newSize);
    void feed(const dsp::complex_t* iq, size_t count,
              const std::function<void(const std::vector<uint8_t>&)>& onRow);
    void keep(const dsp::complex_t* iq, size_t count);
    void transform();
    void removeSpike();
    void finishRow();

    const size_t points;
    const double sampleRate;
    const double rowsPerSecond;
    double center = 0, low = 0, high = 0;

    // Shift and decimation; not used at ratio 1.
    unsigned int ratio = 1;
    double shift = 0;  // Hz, from the radio's centre to the middle of what is analysed
    double rate;       // after decimation
    bool visible = false; // whether the radio receives any of it
    dsp::channel::FrequencyXlator shifter;
    std::unique_ptr<dsp::multirate::PowerDecimator<dsp::complex_t>> decimator;
    std::vector<dsp::complex_t> block;

    // The latest samples, used in turns.
    size_t size = 0; // of the FFT
    std::vector<dsp::complex_t> recent;
    size_t writeAt = 0, filled = 0;

    // In samples after decimation.
    double rowEvery = 0, rowIn = 0;
    double transformEvery = 0, transformIn = 0;
    size_t enough = 0; // for a first, coarse row

    std::vector<float> window;
    std::vector<float> sum; // of the power in each transform of this row
    size_t transforms = 0;
    std::vector<float> linear;
    std::vector<uint8_t> row;
    fftwf_complex* input = nullptr;
    fftwf_complex* output = nullptr;
    fftwf_plan fft = nullptr;
};

} // namespace vrsdr
