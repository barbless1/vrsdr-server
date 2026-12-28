#include "receiver.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace vrsdr {

namespace {
// AGC times used by SDR++'s radio module, divided by the IF rate at init.
constexpr double AGC_ATTACK = 50.0;
constexpr double AGC_DECAY = 5.0;
constexpr double AM_DC_BLOCK = 100.0;
} // namespace

ModeInfo modeInfo(Mode mode) {
    if (mode == Mode::AM) { return { 15000.0, 10000.0, 1000.0, 15000.0 }; }
    return { 24000.0, 2800.0, 500.0, 12000.0 }; // USB and LSB
}

Receiver::Receiver(const ReceiverSettings& s) {
    const ModeInfo info = modeInfo(s.mode);
    const double bandwidth = s.bandwidth > 0 ? s.bandwidth : info.defaultBandwidth;

    if (s.inputSampleRate < info.ifSampleRate) {
        throw std::invalid_argument("IQ sample rate is too low for this mode");
    }
    if (bandwidth < info.minBandwidth || bandwidth > info.maxBandwidth) {
        throw std::invalid_argument("Bandwidth is out of range for this mode");
    }

    // The SSB demodulator expects the carrier at the edge of the channel, so the
    // channel centre sits half a bandwidth above (USB) or below (LSB) it.
    double channelOffset = s.stationOffset;
    if (s.mode == Mode::USB) { channelOffset += bandwidth / 2.0; }
    if (s.mode == Mode::LSB) { channelOffset -= bandwidth / 2.0; }
    if (std::abs(channelOffset) + bandwidth / 2.0 > s.inputSampleRate / 2.0) {
        throw std::invalid_argument("Station is outside the received spectrum");
    }

    vfo.init(nullptr, s.inputSampleRate, info.ifSampleRate, bandwidth, channelOffset);

    const double rate = info.ifSampleRate;
    if (s.mode == Mode::AM) {
        am = std::make_unique<dsp::demod::AM<float>>();
        am->init(nullptr, dsp::demod::AM<float>::AUDIO, bandwidth, AGC_ATTACK / rate,
                 AGC_DECAY / rate, AM_DC_BLOCK / rate, rate);
    }
    else {
        ssb = std::make_unique<dsp::demod::SSB<float>>();
        const auto side = (s.mode == Mode::USB) ? dsp::demod::SSB<float>::USB
                                                : dsp::demod::SSB<float>::LSB;
        ssb->init(nullptr, side, bandwidth, rate, AGC_ATTACK / rate, AGC_DECAY / rate);
    }

    // Upsample to 48 kHz with the filter SDR++'s RationalResampler would design.
    // (That class shifts by a negative amount when upsampling: undefined behaviour.)
    const int common = std::gcd(static_cast<int>(rate), static_cast<int>(AUDIO_RATE));
    const int interp = static_cast<int>(AUDIO_RATE) / common;
    const int decim = static_cast<int>(rate) / common;
    audioTaps = dsp::taps::lowPass(rate / 2.0, rate / 20.0, rate * interp);
    for (unsigned int i = 0; i < audioTaps.size; i++) { audioTaps.taps[i] *= static_cast<float>(interp); }
    resampler.init(nullptr, interp, decim, audioTaps);

    // Every stage outputs at most 3.2 samples per input sample (15 kHz -> 48 kHz).
    channel.resize(BLOCK * 4);
    demodulated.resize(BLOCK * 4);
    resampled.resize(BLOCK * 4);
}

Receiver::~Receiver() {
    dsp::taps::free(audioTaps);
}

void Receiver::process(const dsp::complex_t* iq, size_t count, std::vector<float>& audio) {
    while (count > 0) {
        const int block = static_cast<int>(std::min(count, BLOCK));

        const int n = vfo.process(block, iq, channel.data());
        if (n > 0) {
            if (am) {
                am->process(n, channel.data(), demodulated.data());
            }
            else {
                ssb->process(n, channel.data(), demodulated.data());
            }
            const int out = resampler.process(n, demodulated.data(), resampled.data());
            audio.insert(audio.end(), resampled.begin(), resampled.begin() + out);
        }

        iq += block;
        count -= static_cast<size_t>(block);
    }
}

} // namespace vrsdr
