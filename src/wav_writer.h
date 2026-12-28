// 16-bit mono PCM WAV file. The header is completed by close() or the destructor.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace vrsdr {

class WavWriter {
public:
    WavWriter(const std::string& path, uint32_t sampleRate);
    ~WavWriter();
    WavWriter(const WavWriter&) = delete;
    WavWriter& operator=(const WavWriter&) = delete;

    // Samples outside [-1, 1] are clipped.
    void write(const float* samples, size_t count);
    void close();

    uint64_t samplesWritten() const { return written; }

private:
    void writeHeader();

    std::FILE* file = nullptr;
    uint32_t rate;
    uint64_t written = 0;
};

} // namespace vrsdr
