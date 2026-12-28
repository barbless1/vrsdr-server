#include "wav_writer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace vrsdr {

namespace {
// The WAV size fields are 32-bit: about 12 hours of 48 kHz mono audio.
constexpr uint64_t MAX_SAMPLES = (0xFFFFFFFFULL - 44) / 2;
} // namespace

WavWriter::WavWriter(const std::string& path, uint32_t sampleRate) : rate(sampleRate) {
    file = std::fopen(path.c_str(), "wb");
    if (!file) { throw std::runtime_error("Cannot create " + path); }
    writeHeader();
}

WavWriter::~WavWriter() {
    close();
}

void WavWriter::writeHeader() {
    const uint32_t dataBytes = static_cast<uint32_t>(written * 2);
    const uint32_t riffBytes = 36 + dataBytes;
    const uint32_t formatBytes = 16;
    const uint16_t pcm = 1, channels = 1, blockAlign = 2, bits = 16;
    const uint32_t byteRate = rate * blockAlign;

    uint8_t h[44];
    std::memcpy(h, "RIFF", 4);
    std::memcpy(h + 4, &riffBytes, 4);
    std::memcpy(h + 8, "WAVEfmt ", 8);
    std::memcpy(h + 16, &formatBytes, 4);
    std::memcpy(h + 20, &pcm, 2);
    std::memcpy(h + 22, &channels, 2);
    std::memcpy(h + 24, &rate, 4);
    std::memcpy(h + 28, &byteRate, 4);
    std::memcpy(h + 32, &blockAlign, 2);
    std::memcpy(h + 34, &bits, 2);
    std::memcpy(h + 36, "data", 4);
    std::memcpy(h + 40, &dataBytes, 4);
    std::fwrite(h, 1, sizeof(h), file);
}

void WavWriter::write(const float* samples, size_t count) {
    if (!file) { return; }
    if (written + count > MAX_SAMPLES) { throw std::runtime_error("WAV file is full"); }

    std::vector<int16_t> pcm(count);
    for (size_t i = 0; i < count; i++) {
        const float v = std::clamp(samples[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(std::lround(v * 32767.0f));
    }
    if (std::fwrite(pcm.data(), sizeof(int16_t), count, file) != count) {
        throw std::runtime_error("Writing the WAV file failed (disk full?)");
    }
    written += count;
}

void WavWriter::close() {
    if (!file) { return; }
    std::fseek(file, 0, SEEK_SET);
    writeHeader();
    std::fclose(file);
    file = nullptr;
}

} // namespace vrsdr
