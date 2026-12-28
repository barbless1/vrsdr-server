// IQ in, 48 kHz mono audio out. Built from SDR++ DSP blocks, driven synchronously
// through their process() methods (no DSP threads).
//
//   RxVFO (shift, resample, channel filter) -> demodulator -> resampler
#pragma once
#include <cstddef>
#include <memory>
#include <vector>
#include <dsp/channel/rx_vfo.h>
#include <dsp/demod/am.h>
#include <dsp/demod/ssb.h>
#include <dsp/multirate/polyphase_resampler.h>
#include <dsp/taps/low_pass.h>

namespace vrsdr {

enum class Mode { AM, USB, LSB };

// Same rates and bandwidths as SDR++'s radio module.
struct ModeInfo {
    double ifSampleRate;
    double defaultBandwidth;
    double minBandwidth;
    double maxBandwidth;
};
ModeInfo modeInfo(Mode mode);

struct ReceiverSettings {
    Mode mode = Mode::AM;
    double inputSampleRate = 0; // IQ sample rate, Hz
    double stationOffset = 0;   // station frequency minus SDR centre frequency, Hz
    double bandwidth = 0;       // Hz, 0 selects the mode default
};

class Receiver {
public:
    static constexpr double AUDIO_RATE = 48000.0;

    // Throws std::invalid_argument when the settings cannot work.
    explicit Receiver(const ReceiverSettings& settings);
    ~Receiver();
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;

    // Demodulates count IQ samples and appends the audio to audio.
    void process(const dsp::complex_t* iq, size_t count, std::vector<float>& audio);

private:
    static constexpr size_t BLOCK = 65536; // largest slice handed to the DSP blocks

    dsp::channel::RxVFO vfo;
    std::unique_ptr<dsp::demod::AM<float>> am;
    std::unique_ptr<dsp::demod::SSB<float>> ssb;
    dsp::tap<float> audioTaps{}; // must outlive resampler
    dsp::multirate::PolyphaseResampler<float> resampler;

    std::vector<dsp::complex_t> channel;
    std::vector<float> demodulated;
    std::vector<float> resampled;
};

} // namespace vrsdr
