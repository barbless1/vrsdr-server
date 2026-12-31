#include "audio_spectrum.h"

#include <algorithm>
#include <cmath>

namespace vrsdr {

AudioSpectrum::AudioSpectrum(double sampleRate)
    : sampleRate(sampleRate), spectrum(FFT_SIZE, sampleRate, ROWS_PER_SECOND), row(BINS) {}

void AudioSpectrum::process(const float* audio, size_t count, double topHz,
                            const std::function<void(const std::vector<uint8_t>&)>& onRow) {
    samples.resize(count);
    for (size_t i = 0; i < count; i++) { samples[i] = { audio[i], 0.0f }; }
    spectrum.process(samples.data(), count, [&](const std::vector<uint8_t>& whole) {
        stretch(whole, topHz);
        onRow(row);
    });
}

// The upper half of whole is 0 Hz to half the sample rate.
void AudioSpectrum::stretch(const std::vector<uint8_t>& whole, double topHz) {
    // Half of a tone's amplitude is in the mirrored lower half (6.0 dB), and the window
    // takes 8.8 dB.
    static const float gain = 14.8f * 255.0f / (Spectrum::DB_MAX - Spectrum::DB_MIN);
    const double perBin = std::clamp(topHz, 1.0, sampleRate / 2) / sampleRate * FFT_SIZE / BINS;
    const auto at = [&](double position) { // between two points of the FFT
        const size_t i = std::min(static_cast<size_t>(position), FFT_SIZE / 2 - 2);
        const float share = std::min(static_cast<float>(position - static_cast<double>(i)), 1.0f);
        const uint8_t* const p = &whole[FFT_SIZE / 2 + i];
        return p[0] + (p[1] - p[0]) * share;
    };
    for (size_t i = 0; i < BINS; i++) {
        const double from = static_cast<double>(i) * perBin, to = from + perBin;
        float value = at((from + to) / 2);
        // A bin wider than the FFT's points shows the strongest: no tone gets lost.
        for (size_t k = static_cast<size_t>(std::ceil(from)); static_cast<double>(k) < to; k++) {
            value = std::max(value, at(static_cast<double>(k)));
        }
        row[i] = static_cast<uint8_t>(value > 0.0f ? std::min(value + gain, 255.0f) : 0.0f);
    }
}

} // namespace vrsdr
