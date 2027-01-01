// Finds the next station up the band, for a scanner: looks at the band one window after
// the other and picks the first channel that stands out of the noise. After the end of the
// band it goes on from the beginning, until something is found or it is destroyed.
#pragma once
#include <cstddef>
#include <vector>
#include "receiver.h"
#include "spectrum.h"

namespace vrsdr {

// How a station looks in the spectrum.
struct Shape {
    double width;     // Hz, the part that is measured
    double side;      // its middle, from the station's frequency
    double apart;     // no two stations are closer: only the strongest counts
    double overNoise; // dB, in that width
    double range;     // dB below the strongest in view; fainter ones are its echoes in the radio
    double carrier;   // dB over what is just beside it; 0: need not have one
    double seconds;   // measured for so long
};
Shape shapeOf(Mode mode);

struct Band {
    double low, high; // first and last channel, Hz
    double step;      // between channels, Hz
};
// The band that is scanned from this frequency: all of FM, a shortwave band...
Band bandAround(Mode mode, double hz);

class Seeker {
public:
    enum class State {
        LOOKING,
        MOVED, // the radio must be tuned to center(), then keep feeding IQ
        FOUND, // a station at at()
    };

    // Looks above fromHz. The radio must be tuned to center() at once.
    Seeker(Mode mode, double fromHz, double sampleRate);

    State process(const dsp::complex_t* iq, size_t count);
    double center() const { return centerHz; }
    double at() const { return atHz; } // the station, or the start of the window
    const Band& range() const { return band; }

private:
    void openWindow(double low);
    bool pick(); // the first station of the window, into atHz
    double levelDb(double low, double high) const;

    Mode mode;
    double sampleRate;
    Band band;
    double centerHz = 0, atHz = 0;
    double lowHz = 0, highHz = 0; // channels judged in this window
    Spectrum spectrum;
    size_t settling = 0; // samples to skip: from before the radio was tuned
    size_t rowsLeft = 0;
    std::vector<double> power; // per bin, summed over the rows
};

} // namespace vrsdr
