#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <volk/volk.h>
#include <dsp/window/nuttall.h>

namespace vrsdr {

Spectrum::Spectrum(size_t size, double sampleRate, double rowsPerSecond) : size(size) {
    if (size < MIN_SIZE || size > MAX_SIZE || (size & (size - 1)) != 0) {
        throw std::invalid_argument("Spectrum size must be a power of two from 256 to 8192");
    }
    if (!(sampleRate > 0) || !(rowsPerSecond > 0)) {
        throw std::invalid_argument("Spectrum needs a positive sample rate and row rate");
    }
    period = std::max(size, static_cast<size_t>(std::llround(sampleRate / rowsPerSecond)));

    // Alternating signs move the centre frequency to the middle of the result.
    window.resize(size);
    for (size_t i = 0; i < size; i++) {
        const float w = static_cast<float>(dsp::window::nuttall(i, size));
        window[i] = (i % 2) ? -w : w;
    }
    power.resize(size);
    row.resize(size);
    input = fftwf_alloc_complex(size);
    output = fftwf_alloc_complex(size);
    plan = fftwf_plan_dft_1d(static_cast<int>(size), input, output, FFTW_FORWARD, FFTW_ESTIMATE);
}

Spectrum::~Spectrum() {
    fftwf_destroy_plan(plan);
    fftwf_free(input);
    fftwf_free(output);
}

void Spectrum::process(const dsp::complex_t* iq, size_t count,
                       const std::function<void(const std::vector<uint8_t>&)>& onRow) {
    size_t i = 0;
    while (i < count) {
        if (position < size) { // collecting samples for a row
            const size_t n = std::min(count - i, size - position);
            for (size_t k = 0; k < n; k++) {
                input[position + k][0] = iq[i + k].re * window[position + k];
                input[position + k][1] = iq[i + k].im * window[position + k];
            }
            position += n;
            i += n;
            if (position == size) {
                computeRow();
                onRow(row);
            }
        }
        else { // skipping until the next row is due
            const size_t n = std::min(count - i, period - position);
            position += n;
            i += n;
        }
        if (position == period) { position = 0; }
    }
}

void Spectrum::computeRow() {
    fftwf_execute(plan);
    volk_32fc_s32f_power_spectrum_32f(power.data(), reinterpret_cast<const lv_32fc_t*>(output),
                                      static_cast<float>(size), static_cast<unsigned int>(size));
    const float scale = 255.0f / (DB_MAX - DB_MIN);
    for (size_t i = 0; i < size; i++) {
        float v = (power[i] - DB_MIN) * scale;
        if (!(v > 0.0f)) { v = 0.0f; } // also catches the log of zero
        row[i] = static_cast<uint8_t>(std::min(v, 255.0f) + 0.5f);
    }
}

} // namespace vrsdr
