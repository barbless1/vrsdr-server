// IQ in, 48 kHz mono audio out, with a level meter and squelch. Built from SDR++ DSP
// blocks, driven synchronously through their process() methods (no DSP threads).
//
//   RxVFO (shift, resample, channel filter) -> demodulator -> resampler
//                                              FM also: RdsReceiver
#pragma once
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>
#include <dsp/channel/rx_vfo.h>
#include <dsp/demod/am.h>
#include <dsp/demod/quadrature.h>
#include <dsp/demod/ssb.h>
#include <dsp/filter/deephasis.h>
#include <dsp/multirate/polyphase_resampler.h>
#include <dsp/taps/low_pass.h>
#include "rds.h"

namespace vrsdr {

enum class Mode { AM, USB, LSB, FM }; // FM: broadcast, mono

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

    // Changes on a running receiver. Both throw std::invalid_argument and then
    // leave the receiver as it was.
    void setStationOffset(double hz);
    void setBandwidth(double hz); // 0 selects the mode default

    // Silences the audio while the channel is below thresholdDb. No value: off.
    void setSquelch(std::optional<float> thresholdDb);
    float levelDb() const { return level; } // channel power, 0 dB is full scale
    bool squelchOpen() const { return open; }
    double audioTopHz() const; // nothing is heard above it
    // What an FM station says about itself; empty in the other modes.
    const RdsInfo& rds() const;
    void resetRds(); // for another station
    const ReceiverSettings& settings() const { return current; }

private:
    static constexpr size_t BLOCK = 65536; // largest slice handed to the DSP blocks
    static double checkedChannelOffset(const ReceiverSettings& settings);
    void updateSquelch(size_t count);
    void centre(size_t count);
    double nominalOffset() const { return checkedChannelOffset(current); }

    ReceiverSettings current; // with the bandwidth filled in
    std::optional<float> squelch;
    float level = -200.0f;
    bool open = true;
    size_t quiet = 0; // IF samples spent below the threshold

    // FM: the channel follows a station that is not exactly on the tuned frequency.
    double correction = 0;  // Hz, added to the station's offset
    double error = 0;       // Hz, smoothed: what is still missing
    bool correcting = false;
    double errorSum = 0, powerSum = 0, power2Sum = 0;
    size_t measured = 0;    // IF samples in the sums

    dsp::channel::RxVFO vfo;
    std::unique_ptr<dsp::demod::AM<float>> am;
    std::unique_ptr<dsp::demod::SSB<float>> ssb;
    std::unique_ptr<dsp::demod::Quadrature> fm;
    std::unique_ptr<RdsReceiver> rdsReceiver;
    dsp::filter::Deemphasis<float> deemphasis; // FM only
    dsp::tap<float> audioTaps{}; // must outlive resampler
    dsp::multirate::PolyphaseResampler<float> resampler;

    std::vector<dsp::complex_t> channel;
    std::vector<float> demodulated;
    std::vector<float> resampled;
};

} // namespace vrsdr
