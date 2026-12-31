// Audio in, spectrum rows out, 0 Hz to a limit that depends on the mode. Computed here
// because an FFT in a script would cost the headset too much.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include "spectrum.h"

namespace vrsdr {

class AudioSpectrum {
public:
    static constexpr size_t BINS = 256;
    static constexpr double ROWS_PER_SECOND = 20.0;

    explicit AudioSpectrum(double sampleRate);

    // Calls onRow with BINS bytes, on the scale of Spectrum, for every row. The first bin
    // begins at 0 Hz and the last one ends at topHz. A full-scale tone reads 0 dB.
    void process(const float* audio, size_t count, double topHz,
                 const std::function<void(const std::vector<uint8_t>&)>& onRow);

private:
    static constexpr size_t FFT_SIZE = 2048;

    void stretch(const std::vector<uint8_t>& whole, double topHz);

    double sampleRate;
    Spectrum spectrum;
    std::vector<dsp::complex_t> samples;
    std::vector<uint8_t> row;
};

} // namespace vrsdr
