// IQ in, spectrum rows out: Nuttall-windowed FFT with the centre frequency in the
// middle, power in dB (0 dB is full scale) quantised to one byte per bin.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <fftw3.h>
#include <dsp/types.h>

namespace vrsdr {

class Spectrum {
public:
    static constexpr float DB_MIN = -140.0f; // byte 0
    static constexpr float DB_MAX = 0.0f;    // byte 255
    static constexpr size_t MIN_SIZE = 256;
    static constexpr size_t MAX_SIZE = 8192;

    // size must be a power of two. Throws std::invalid_argument.
    Spectrum(size_t size, double sampleRate, double rowsPerSecond);
    ~Spectrum();
    Spectrum(const Spectrum&) = delete;
    Spectrum& operator=(const Spectrum&) = delete;

    // Consumes IQ samples and calls onRow for every completed row.
    void process(const dsp::complex_t* iq, size_t count,
                 const std::function<void(const std::vector<uint8_t>&)>& onRow);

private:
    void computeRow();

    size_t size;
    size_t period = 0;   // samples from the start of one row to the next
    size_t position = 0; // samples into the current period
    std::vector<float> window;
    std::vector<float> power;
    std::vector<uint8_t> row;
    fftwf_complex* input = nullptr;
    fftwf_complex* output = nullptr;
    fftwf_plan plan = nullptr;
};

} // namespace vrsdr
