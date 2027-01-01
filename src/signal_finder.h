// Where the signals are in the part of the spectrum on the big screen, and how loud the noise
// is: for the orb, which is drawn to signals, and for the colours. Averages about a second.
#pragma once
#include <cstddef>
#include <vector>
#include "receiver.h"

namespace vrsdr {

class SignalFinder {
public:
    static constexpr size_t MAX_SIGNALS = 48;

    struct Report {
        double noiseDb = 0, topDb = 0; // per point: the noise, and the strongest point
        std::vector<double> hz;        // the strongest signals, in order of frequency
    };

    explicit SignalFinder(double rowsPerSecond);

    // Another window or frequency: starts again. What was found keeps its exact place.
    void reset();

    // One row: power per point, negative where the radio receives nothing. True when it is
    // time for a report, twice a second.
    bool add(const std::vector<float>& power);

    // Point i is at lowHz + i * (highHz - lowHz) / points. A signal is the station's frequency
    // in this mode, as the receiver would be tuned to it.
    Report find(Mode mode, double lowHz, double highHz);

private:
    size_t every;
    size_t rows = 0;
    std::vector<double> mean;
    std::vector<double> before; // the last report's signals
    Mode modeBefore = Mode::AM;
};

} // namespace vrsdr
