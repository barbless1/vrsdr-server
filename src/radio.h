// The state of the radio and receiver, and the app's commands that change it.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "receiver.h"
#include "sdrpp_client.h"
#include "signal_finder.h"
#include "seeker.h"
#include "source_controls.h"
#include "spectrum_view.h"

namespace vrsdr {

struct RadioConfig {
    double station = 0;            // Hz
    Mode mode = Mode::AM;
    double bandwidth = 0;          // 0: mode default
    std::optional<double> offset;  // radio tuned this far below the station
    size_t fftSize = 4096;         // points in a spectrum row
    double fps = 20;
};

class Radio {
public:
    static constexpr double MIN_HZ = 10e3, MAX_HZ = 2e9; // station; RSP1 coverage

    // sampleRate is what SDR++ Server announced. Throws std::invalid_argument.
    Radio(SdrppClient& sdr, const RadioConfig& config, double sampleRate);

    // Sends SDR++ Server its settings and starts the radio.
    void start();

    // Takes one JSON command from the app.
    void queueCommand(std::string json);

    // Carries out queued commands, in order, stopping while SDR++ Server still has
    // to report the effect of a change (an AGC switch locks the gain, for one).
    // Returns the reasons for the refused ones.
    std::vector<std::string> runCommands();

    // From SDR++ Server.
    void sampleRateChanged(double rate);
    void widgetListReceived(const uint8_t* data, size_t size);

    // Call when the radio stays silent. If it was chosen a moment ago, goes back to
    // the one before and returns why; otherwise returns "".
    std::string giveUpSource();

    // Ends a search for the next station and goes back to the one before it.
    void stopSeek();

    // Demodulates IQ, appending audio.
    void process(const dsp::complex_t* iq, size_t count, std::vector<float>& audio);
    // Calls onRow(lowHz, highHz, levels) for every spectrum row.
    template <typename OnRow>
    void spectrumRows(const dsp::complex_t* iq, size_t count, OnRow&& onRow) {
        const size_t skipped = std::min(count, settling);
        settling -= skipped;
        if (!spectrumOn || skipped == count) { return; }
        spectrum->process(iq + skipped, count - skipped, [&](const std::vector<uint8_t>& levels) {
            onRow(spectrum->lowHz(), spectrum->highHz(), levels);
            if (finder.add(spectrum->power())) { findSignals(); }
        });
    }

    float levelDb() const { return receiver->levelDb(); }
    double audioTopHz() const { return receiver->audioTopHz(); }
    bool squelchOpen() const { return receiver->squelchOpen(); }

    // A newly connected app gets the whole spectrum until it says otherwise.
    void appConnected();

    // Everything the app can change, as JSON.
    std::string status() const;
    // True once after anything in status() changed.
    bool takeChanged();

    // The station's RDS as JSON, "null" when there is none.
    std::string rds() const;
    // True once after rds() changed.
    bool takeRdsChanged();

    // True twice a second while the spectrum is on: what signals() says is new.
    bool takeSignals();
    // Where the signals in the rows are, and the level of the noise, as JSON.
    const std::string& signals() const { return signalsJson; }

    double station() const { return stationHz; }
    double center() const { return centerHz; }
    double rate() const { return sampleRate; }

private:
    static constexpr double RDS_KEEP_HZ = 50e3; // tuning further is another station
    static constexpr size_t MAX_QUEUED = 256;

    std::string apply(const std::string& json); // returns why it was refused
    void askForControls();
    bool waiting(); // for SDR++ Server to report the controls
    void expectControls();
    static void checkStation(double hz); // throws std::invalid_argument
    double defaultOffset(double bandwidth, Mode mode) const;
    bool fits(double offset, double bandwidth, Mode mode) const;
    void keepInSpectrum(double bandwidth, Mode mode);
    void rebuild(Mode mode, double bandwidth);
    void tuneRadio(double hz);
    void aimSpectrum();
    double bestCenter(double bandwidth, Mode mode) const;
    double missing(double center) const;
    void coverView();
    void findSignals();
    void tune(double hz);
    void startSeek();
    void followSeeker();
    void land(double hz); // on a station, wherever the radio is
    void silence(size_t count, std::vector<float>& audio);
    void setControl(const std::string& key, const double* value, const double* position);

    SdrppClient& sdr;
    RadioConfig config;
    double sampleRate;
    double stationHz;
    double centerHz = 0;
    std::optional<float> squelch;
    bool spectrumOn = true;
    bool changed = false;
    uint64_t acknowledged = 0; // seq of the last command handled
    std::unique_ptr<Receiver> receiver;
    RdsInfo rdsReported;
    double rdsStationHz = 0; // where the RDS decoder started
    std::unique_ptr<SpectrumView> spectrum;
    std::optional<std::pair<double, double>> view; // Hz; none: all that is received
    size_t settling = 0; // IQ samples the spectrum skips: still from another frequency
    SignalFinder finder;
    std::string signalsJson;
    bool signalsNew = false;
    std::vector<Control> controls;
    std::optional<double> previousSource; // until the newly chosen SDR delivers IQ
    std::deque<std::string> queued;
    std::unique_ptr<Seeker> seeker;   // while looking for the next station
    double seekFromHz = 0;            // the station before
    std::optional<double> foundHz;    // by the last search, until tuned elsewhere
    size_t landing = 0;               // IQ samples to skip: still from another frequency
    double silent = 0;                // audio samples owed
    int listsExpected = 0;
    std::chrono::steady_clock::time_point askedAt;
};

} // namespace vrsdr
