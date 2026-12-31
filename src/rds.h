// Radio Data System: station name, text, programme type and clock, sent by FM stations
// on a 57 kHz subcarrier at 1187.5 bit/s (IEC 62106).
#pragma once
#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <dsp/multirate/polyphase_resampler.h>
#include <dsp/taps/low_pass.h>

namespace vrsdr {

// Text is UTF-8, empty until it has been received completely.
struct RdsInfo {
    int pi = -1;      // station code; -1: no RDS
    std::string name; // up to 8 characters
    std::string text; // up to 64 characters
    int type = -1;    // programme type, 0 to 31
    bool tp = false;  // the station sends traffic announcements
    bool ta = false;  // one is on air, on this station
    std::string time; // local time and its offset, "2026-12-30T23:05+01:00"

    bool operator==(const RdsInfo& o) const {
        return pi == o.pi && name == o.name && text == o.text && type == o.type &&
               tp == o.tp && ta == o.ta && time == o.time;
    }
};

const char* rdsTypeName(int type); // as used in Europe; "" when unknown

// Bits to information. A block with one wrong symbol is repaired, but as a repair can be
// wrong, what it says must be received twice.
class RdsDecoder {
public:
    void push(bool bit);
    const RdsInfo& info() const { return current; }

    static uint16_t checkword(uint16_t data); // without the offset word

private:
    // Collects a text sent in pieces: which pairs of characters are there.
    template <size_t LENGTH>
    struct Pieces {
        std::array<char, LENGTH> chars{};
        std::array<uint8_t, LENGTH / 2> trust{}; // 0: old or missing
        uint64_t known = 0; // received at all
        void clear() { trust.fill(0); known = 0; }
        void put(size_t at, const char* piece, size_t size, int trusted);
        bool complete(size_t length, int trusted) const; // from the start
    };

    void findSync();
    void block();
    bool repair(uint16_t error);
    void group();
    void radioText(uint16_t b, uint16_t c, uint16_t d, bool versionB, bool certain);
    void clock(uint16_t b, uint16_t c, uint16_t d);
    void forget();

    static constexpr int BLOCK_BITS = 26;
    static constexpr int LOST_BLOCKS = 25;      // in a row: search again
    static constexpr int FORGET_BITS = 11875;   // 10 s without a good block

    RdsInfo current;
    uint32_t bits = 0;   // the last 26
    uint32_t received = 0;
    int sinceGood = 0;
    bool synced = false;
    int untilBlock = 0;
    int index = 0;       // of the block being received, 0 to 3
    int badBlocks = 0;
    struct Candidate {
        uint32_t at = 0;
        int index = -1;
    };
    std::array<Candidate, BLOCK_BITS> candidates{};
    std::array<uint16_t, 4> data{};
    std::array<bool, 4> good{};     // no error
    std::array<bool, 4> repaired{}; // or one that was repaired
    int piSeen = -1;     // must come twice in a row
    Pieces<8> name;
    Pieces<64> text;
    size_t nameRun = 0; // segments received one after the other
    bool scrolls = false; // the station changes its name
    int textFlag = -1;
    size_t lastPlace = 0;
    size_t unendedLength = 0; // of a text without an end mark
    bool missed = true;       // part of the text since it last began
};

// Demodulated FM (before de-emphasis) to information.
class RdsReceiver {
public:
    explicit RdsReceiver(double sampleRate); // a multiple of 1 kHz
    ~RdsReceiver();
    RdsReceiver(const RdsReceiver&) = delete;
    RdsReceiver& operator=(const RdsReceiver&) = delete;

    void process(const float* multiplex, size_t count);
    const RdsInfo& info() const { return decoder.info(); }

private:
    static constexpr int PER_BIT = 16; // samples after the resampler
    static constexpr int HALF_FILTER = 2 * PER_BIT;

    void sample(std::complex<float> value);
    void symbol(std::complex<float> value);
    void adjustTiming();

    std::vector<dsp::complex_t> oscillator; // -57 kHz, one whole period
    size_t oscillatorAt = 0;
    dsp::tap<float> taps{}; // must outlive resampler
    dsp::multirate::PolyphaseResampler<dsp::complex_t> resampler;
    std::vector<dsp::complex_t> mixed, slow;

    std::array<float, 2 * HALF_FILTER + 1> matched{};
    std::array<std::complex<float>, 2 * HALF_FILTER + 1> history{};
    size_t historyAt = 0;

    std::array<float, PER_BIT> energy{}; // by sampling instant: the best one is highest
    int instant = 0;       // the running sample number, modulo PER_BIT
    int chosen = 0;        // the instant in use
    int untilSymbol = PER_BIT;
    int symbols = 0;

    float power = 0;
    float phase = 0, frequency = 0; // of the subcarrier, per bit
    bool previous = false;
    RdsDecoder decoder;
};

} // namespace vrsdr
