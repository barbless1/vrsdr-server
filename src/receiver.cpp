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

// Broadcast FM. SDR++ uses half the bandwidth as deviation; a fixed one keeps the
// volume the same at every bandwidth. 75 kHz comes out as full scale.
constexpr double FM_DEVIATION = 75000.0;
constexpr double FM_DEEMPHASIS = 50e-6; // Europe; 75e-6 in the Americas
constexpr double AFC_LIMIT = 30e3; // Hz; further away could be the next station
constexpr double AFC_MAX_RATIO = 1.4; // mean of power^2 / (mean power)^2
// Same filter as SDR++'s BroadcastFM: removes the 19 kHz pilot and what is above it.
constexpr double FM_AUDIO_CUTOFF = 15000.0;
constexpr double FM_AUDIO_TRANSITION = 4000.0;

// The squelch closes once the level stays HYSTERESIS below the threshold for HANG.
constexpr float SQUELCH_HYSTERESIS_DB = 2.0f;
constexpr double SQUELCH_HANG_SECONDS = 0.3;
} // namespace

ModeInfo modeInfo(Mode mode) {
    if (mode == Mode::AM) { return { 15000.0, 10000.0, 1000.0, 15000.0 }; }
    if (mode == Mode::FM) { return { 250000.0, 150000.0, 50000.0, 250000.0 }; }
    return { 24000.0, 2800.0, 500.0, 12000.0 }; // USB and LSB
}

double Receiver::checkedChannelOffset(const ReceiverSettings& s) {
    const ModeInfo info = modeInfo(s.mode);
    const double bandwidth = s.bandwidth;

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
    return channelOffset;
}

Receiver::Receiver(const ReceiverSettings& s) : current(s) {
    const ModeInfo info = modeInfo(s.mode);
    if (current.bandwidth <= 0) { current.bandwidth = info.defaultBandwidth; }
    const double bandwidth = current.bandwidth;
    const double channelOffset = checkedChannelOffset(current);

    vfo.init(nullptr, s.inputSampleRate, info.ifSampleRate, bandwidth, channelOffset);

    const double rate = info.ifSampleRate;
    if (s.mode == Mode::AM) {
        am = std::make_unique<dsp::demod::AM<float>>();
        am->init(nullptr, dsp::demod::AM<float>::AUDIO, bandwidth, AGC_ATTACK / rate,
                 AGC_DECAY / rate, AM_DC_BLOCK / rate, rate);
    }
    else if (s.mode == Mode::FM) {
        fm = std::make_unique<dsp::demod::Quadrature>();
        fm->init(nullptr, FM_DEVIATION, rate);
        deemphasis.init(nullptr, FM_DEEMPHASIS, rate);
        resetRds();
    }
    else {
        ssb = std::make_unique<dsp::demod::SSB<float>>();
        const auto side = (s.mode == Mode::USB) ? dsp::demod::SSB<float>::USB
                                                : dsp::demod::SSB<float>::LSB;
        ssb->init(nullptr, side, bandwidth, rate, AGC_ATTACK / rate, AGC_DECAY / rate);
    }

    // To 48 kHz. AM and SSB go up, with the filter SDR++'s RationalResampler would
    // design. (That class shifts by a negative amount when upsampling: undefined
    // behaviour.) FM goes down, so its filter must also stop what would alias.
    const int common = std::gcd(static_cast<int>(rate), static_cast<int>(AUDIO_RATE));
    const int interp = static_cast<int>(AUDIO_RATE) / common;
    const int decim = static_cast<int>(rate) / common;
    const double cutoff = fm ? FM_AUDIO_CUTOFF : rate / 2.0;
    const double transition = fm ? FM_AUDIO_TRANSITION : rate / 20.0;
    audioTaps = dsp::taps::lowPass(cutoff, transition, rate * interp);
    for (unsigned int i = 0; i < audioTaps.size; i++) { audioTaps.taps[i] *= static_cast<float>(interp); }
    resampler.init(nullptr, interp, decim, audioTaps);

    // Every stage outputs at most 3.2 samples per input sample (15 kHz -> 48 kHz).
    channel.resize(BLOCK * 4);
    demodulated.resize(BLOCK * 4);
    resampled.resize(BLOCK * 4);
}

void Receiver::setStationOffset(double hz) {
    ReceiverSettings next = current;
    next.stationOffset = hz;
    const double offset = checkedChannelOffset(next);
    // Tuning in small steps, the channel stays on the station while it can.
    const double moved = hz - current.stationOffset;
    correction = std::abs(moved) > 2 * AFC_LIMIT || !fm
        ? 0.0 : std::clamp(correction - moved, -AFC_LIMIT, AFC_LIMIT);
    error = 0;
    vfo.setOffset(offset + correction); // phase continuous: no click
    current = next;
}

void Receiver::setBandwidth(double hz) {
    ReceiverSettings next = current;
    next.bandwidth = hz > 0 ? hz : modeInfo(next.mode).defaultBandwidth;
    const double channelOffset = checkedChannelOffset(next);
    vfo.setBandwidth(next.bandwidth);
    vfo.setOffset(channelOffset + correction);
    if (am) { am->setBandwidth(next.bandwidth); }
    else if (ssb) { ssb->setBandwidth(next.bandwidth); }
    current = next;
}

void Receiver::setSquelch(std::optional<float> thresholdDb) {
    squelch = thresholdDb;
    quiet = 0;
    open = !squelch || level >= *squelch;
}

// Automatic frequency control. The mean of the demodulated signal is the distance of the
// station from the middle of the channel. Off-centre, the filter cuts one side of the
// station: the sound hardly suffers, RDS is lost.
void Receiver::centre(size_t count) {
    for (size_t i = 0; i < count; i++) {
        const double power = static_cast<double>(channel[i].re) * channel[i].re +
                             static_cast<double>(channel[i].im) * channel[i].im;
        errorSum += demodulated[i];
        powerSum += power;
        power2Sum += power * power;
    }
    measured += count;
    const double seconds = measured / modeInfo(Mode::FM).ifSampleRate;
    if (seconds < 0.02) { return; }

    // One station alone has a steady power; noise, or two stations, do not (ratio 2).
    const bool clean = power2Sum * measured < AFC_MAX_RATIO * powerSum * powerSum;
    const double mean = errorSum / measured * FM_DEVIATION;
    errorSum = powerSum = power2Sum = 0;
    measured = 0;
    error += (1.0 - std::exp(-seconds / 0.2)) * ((clean ? mean : 0.0) - error);
    correcting = clean && std::abs(error) > (correcting ? 500.0 : 2000.0);
    if (!correcting) { return; }

    const double next = std::clamp(correction + (1.0 - std::exp(-seconds / 0.2)) * error,
                                   -AFC_LIMIT, AFC_LIMIT);
    error -= next - correction;
    correction = next;
    vfo.setOffset(nominalOffset() + correction);
}

// count IF samples are in channel: measure them and decide whether to pass audio.
void Receiver::updateSquelch(size_t count) {
    double power = 0;
    for (size_t i = 0; i < count; i++) {
        power += static_cast<double>(channel[i].re) * channel[i].re +
                 static_cast<double>(channel[i].im) * channel[i].im;
    }
    level = static_cast<float>(10.0 * std::log10(power / count + 1e-20));

    if (!squelch || level >= *squelch) {
        open = true;
        quiet = 0;
    }
    else if (open && level < *squelch - SQUELCH_HYSTERESIS_DB) {
        quiet += count;
        const double hang = SQUELCH_HANG_SECONDS * modeInfo(current.mode).ifSampleRate;
        if (quiet >= hang) { open = false; }
    }
}

double Receiver::audioTopHz() const {
    if (current.mode == Mode::FM) { return FM_AUDIO_CUTOFF; }
    return current.mode == Mode::AM ? current.bandwidth / 2 : current.bandwidth;
}

const RdsInfo& Receiver::rds() const {
    static const RdsInfo none;
    return rdsReceiver ? rdsReceiver->info() : none;
}

void Receiver::resetRds() {
    if (fm) { rdsReceiver = std::make_unique<RdsReceiver>(modeInfo(Mode::FM).ifSampleRate); }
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
            else if (fm) {
                fm->process(n, channel.data(), demodulated.data());
                centre(static_cast<size_t>(n));
                rdsReceiver->process(demodulated.data(), static_cast<size_t>(n));
                deemphasis.process(n, demodulated.data(), demodulated.data());
            }
            else {
                ssb->process(n, channel.data(), demodulated.data());
            }
            const int out = resampler.process(n, demodulated.data(), resampled.data());
            // Muted after the demodulator, so its AGC is not driven up by silence.
            updateSquelch(static_cast<size_t>(n));
            if (open) { audio.insert(audio.end(), resampled.begin(), resampled.begin() + out); }
            else { audio.insert(audio.end(), static_cast<size_t>(out), 0.0f); }
        }

        iq += block;
        count -= static_cast<size_t>(block);
    }
}

} // namespace vrsdr
