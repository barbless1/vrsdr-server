#include "rds.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace vrsdr {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr int SUBCARRIER = 57000;
constexpr int SLOW_RATE = 19000; // 16 samples per bit

constexpr uint16_t OFFSET_WORDS[] = { 0x0FC, 0x198, 0x168, 0x1B4 }; // blocks A to D
constexpr uint16_t OFFSET_C2 = 0x350; // third block of a version B group

// The RDS character set, from 0x20 on. It is not ASCII, though close.
constexpr const char* CHARACTERS[] = {
    " ", "!", "\"", "#", "¤", "%", "&", "'", "(", ")", "*", "+", ",", "-", ".", "/",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ":", ";", "<", "=", ">", "?",
    "@", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
    "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "[", "\\", "]", "―", "_",
    "‖", "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o",
    "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z", "{", "|", "}", "¯", " ",
    "á", "à", "é", "è", "í", "ì", "ó", "ò", "ú", "ù", "Ñ", "Ç", "Ş", "β", "¡", "Ĳ",
    "â", "ä", "ê", "ë", "î", "ï", "ô", "ö", "û", "ü", "ñ", "ç", "ş", "ǧ", "ı", "ĳ",
    "ª", "α", "©", "‰", "Ǧ", "ě", "ň", "ő", "π", "€", "£", "$", "←", "↑", "→", "↓",
    "º", "¹", "²", "³", "±", "İ", "ń", "ű", "µ", "¿", "÷", "°", "¼", "½", "¾", "§",
    "Á", "À", "É", "È", "Í", "Ì", "Ó", "Ò", "Ú", "Ù", "Ř", "Č", "Š", "Ž", "Ð", "Ŀ",
    "Â", "Ä", "Ê", "Ë", "Î", "Ï", "Ô", "Ö", "Û", "Ü", "ř", "č", "š", "ž", "đ", "ŀ",
    "Ã", "Å", "Æ", "Œ", "ŷ", "Ý", "Õ", "Ø", "Þ", "Ŋ", "Ŕ", "Ć", "Ś", "Ź", "Ŧ", "ð",
    "ã", "å", "æ", "œ", "ŵ", "ý", "õ", "ø", "þ", "ŋ", "ŕ", "ć", "ś", "ź", "ŧ", " ",
};

// To UTF-8, without the spaces around it. Control codes become spaces.
std::string readable(const char* chars, size_t count) {
    std::string out;
    size_t end = 0; // after the last character that is not a space
    for (size_t i = 0; i < count; i++) {
        const uint8_t code = static_cast<uint8_t>(chars[i]);
        const std::string character = code < 0x20 ? " " : CHARACTERS[code - 0x20];
        if (character == " " && out.empty()) { continue; }
        out += character;
        if (character != " ") { end = out.size(); }
    }
    out.resize(end);
    return out;
}

constexpr const char* TYPES[] = {
    "", "News", "Current affairs", "Information", "Sport", "Education", "Drama", "Culture",
    "Science", "Varied", "Pop music", "Rock music", "Easy listening", "Light classical",
    "Serious classical", "Other music", "Weather", "Finance", "Children's programmes",
    "Social affairs", "Religion", "Phone-in", "Travel", "Leisure", "Jazz music",
    "Country music", "National music", "Oldies music", "Folk music", "Documentary",
    "Alarm test", "Alarm",
};

} // namespace

const char* rdsTypeName(int type) {
    return type >= 0 && type < 32 ? TYPES[type] : "";
}

// --- RdsDecoder ---

uint16_t RdsDecoder::checkword(uint16_t data) {
    uint32_t rest = static_cast<uint32_t>(data) << 10;
    for (int bit = 25; bit >= 10; bit--) {
        if (rest & (1u << bit)) { rest ^= 0x5B9u << (bit - 10); } // x10+x8+x7+x5+x4+x3+1
    }
    return static_cast<uint16_t>(rest);
}

void RdsDecoder::forget() {
    current = RdsInfo();
    piSeen = -1;
    name.clear();
    text.clear();
    textFlag = -1;
    nameRun = 0;
    scrolls = false;
    lastPlace = unendedLength = 0;
    missed = true;
}

void RdsDecoder::push(bool bit) {
    bits = ((bits << 1) | (bit ? 1 : 0)) & 0x3FFFFFF;
    received++;
    if (sinceGood < FORGET_BITS && ++sinceGood == FORGET_BITS) { forget(); }
    if (!synced) { findSync(); }
    else if (--untilBlock == 0) {
        untilBlock = BLOCK_BITS;
        block();
    }
}

// Two blocks in the right order, a whole number of blocks apart, show where blocks begin.
void RdsDecoder::findSync() {
    const uint16_t offset = checkword(static_cast<uint16_t>(bits >> 10)) ^ (bits & 0x3FF);
    int found = -1;
    for (int i = 0; i < 4; i++) {
        if (offset == OFFSET_WORDS[i]) { found = i; }
    }
    if (offset == OFFSET_C2) { found = 2; }
    if (found < 0) { return; }

    Candidate& before = candidates[received % BLOCK_BITS];
    const uint32_t blocks = (received - before.at) / BLOCK_BITS;
    if (before.index >= 0 && blocks <= 6 && (before.index + blocks) % 4 == static_cast<uint32_t>(found)) {
        synced = true;
        untilBlock = BLOCK_BITS;
        index = found;
        badBlocks = 0;
        good.fill(false);
        candidates.fill(Candidate());
        block();
        return;
    }
    before.at = received;
    before.index = found;
}

// One wrong symbol makes two wrong bits side by side, because the bits are differential.
// error is the difference between the offset word received and the one expected.
bool RdsDecoder::repair(uint16_t error) {
    for (int bit = -1; bit < BLOCK_BITS; bit++) { // at either end, one of the two is outside
        const uint32_t pattern = bit < 0 ? 1u : (3u << bit) & 0x3FFFFFF;
        if ((checkword(static_cast<uint16_t>(pattern >> 10)) ^ (pattern & 0x3FF)) == error) {
            data[index] = static_cast<uint16_t>((bits ^ pattern) >> 10);
            return true;
        }
    }
    return false;
}

// A whole block is in bits, and index says which one it should be.
void RdsDecoder::block() {
    const uint16_t value = static_cast<uint16_t>(bits >> 10);
    const uint16_t offset = checkword(value) ^ (bits & 0x3FF);
    data[index] = value;
    good[index] = offset == OFFSET_WORDS[index] || (index == 2 && offset == OFFSET_C2);
    repaired[index] = false;
    if (good[index]) {
        sinceGood = 0;
        badBlocks = 0;
    }
    else {
        const bool versionB = index == 2 && (good[1] || repaired[1]) && (data[1] & 0x0800);
        repaired[index] = repair(offset ^ (versionB ? OFFSET_C2 : OFFSET_WORDS[index]));
        if (++badBlocks >= LOST_BLOCKS) {
            synced = false;
            missed = true;
        }
    }
    if (index == 3) {
        group();
        good.fill(false);
        repaired.fill(false);
    }
    index = (index + 1) % 4;
}

template <size_t LENGTH>
void RdsDecoder::Pieces<LENGTH>::put(size_t at, const char* piece, size_t size, int trusted) {
    // A piece that has changed belongs to a new text: the others may be out of date too.
    for (size_t i = at; i < at + size; i++) {
        if ((known >> (i / 2) & 1) && chars[i] != piece[i - at]) {
            trust.fill(0);
            break;
        }
    }
    std::copy(piece, piece + size, &chars[at]);
    for (size_t i = at / 2; i < (at + size) / 2; i++) {
        trust[i] = static_cast<uint8_t>(std::min(trust[i] + trusted, 9));
        known |= uint64_t{ 1 } << i;
    }
}

template <size_t LENGTH>
bool RdsDecoder::Pieces<LENGTH>::complete(size_t length, int trusted) const {
    return std::all_of(trust.begin(), trust.begin() + (length + 1) / 2, 
                       [&](uint8_t t) { return t >= trusted; });
}

void RdsDecoder::group() {
    const auto usable = [&](int i) { return good[i] || repaired[i]; };
    if (!(usable(1) && usable(2) && usable(3))) { missed = true; }
    if (!usable(1)) { nameRun = 0; } // it may have been a part of the name
    if (good[0]) {
        const bool again = data[0] == piSeen;
        piSeen = data[0];
        if (again && current.pi != piSeen) { // another station
            const int pi = piSeen;
            forget();
            current.pi = piSeen = pi;
        }
    }
    if (current.pi < 0 || current.pi != piSeen || !usable(1)) { return; }

    const uint16_t b = data[1], c = data[2], d = data[3];
    const int type = b >> 12;
    const bool versionB = b & 0x0800;
    const bool tp = b & 0x0400;
    const int programme = (b >> 5) & 31;
    if (good[1]) {
        current.tp = tp;
        current.type = programme;
        // Without tp, the same bit means that another station has announcements.
        if (type == 0 || (type == 15 && versionB)) { current.ta = tp && (b & 0x0010); }
    }
    else if (tp != current.tp || programme != current.type) {
        nameRun = 0;
        return; // a wrong repair
    }
    const bool certain = good[1] && good[3] && (versionB || good[2]);

    if (type == 0) { // name
        const size_t segment = b & 3;
        if (!good[3] || segment != nameRun) { nameRun = 0; }
        if (good[3] && segment == nameRun) { nameRun++; }
        if (usable(3)) {
            const char piece[] = { static_cast<char>(d >> 8), static_cast<char>(d & 0xFF) };
            name.put(segment * 2, piece, 2, 1);
            // Many stations change the name all the time, to show a text, and pieces of
            // two names must not be mixed. Certain: all four pieces in one go. From a weak
            // station: each piece three times, unless the name is known to change.
            if (nameRun == 4 || (!scrolls && name.complete(8, 3))) {
                const std::string next = readable(name.chars.data(), name.chars.size());
                scrolls |= !current.name.empty() && next != current.name;
                current.name = next;
            }
        }
        if (nameRun == 4) { nameRun = 0; }
    }
    else if (type == 2 && usable(3) && (versionB || usable(2))) {
        radioText(b, c, d, versionB, certain);
    }
    else if (type == 4 && !versionB && certain) {
        clock(b, c, d);
    }
}

void RdsDecoder::radioText(uint16_t b, uint16_t c, uint16_t d, bool versionB, bool certain) {
    const int flag = (b >> 4) & 1; // changes with each new text
    if (flag != textFlag) {
        textFlag = flag;
        text.clear();
        lastPlace = unendedLength = 0;
        missed = false;
    }
    // Four characters at a time, or two in version B, for a text of 32 at most.
    const char piece[] = { static_cast<char>(c >> 8), static_cast<char>(c & 0xFF),
                           static_cast<char>(d >> 8), static_cast<char>(d & 0xFF) };
    const size_t size = versionB ? 2 : 4;
    const size_t place = (b & 15) * size;
    text.put(place, versionB ? piece + 2 : piece, size, certain ? 2 : 1);

    // Complete once everything up to the end mark is there.
    size_t length = 0;
    const size_t most = versionB ? 32 : 64;
    while (length < most && text.complete(length + 1, 2) && text.chars[length] != '\r') { length++; }
    if (length == most || text.complete(length + 1, 2)) {
        current.text = readable(text.chars.data(), length);
    }
    else if (place < lastPlace) {
        // Some stations send neither an end mark nor all 64 characters. Take the text
        // if it began again after the same length twice, with nothing lost on the way.
        if (missed) { length = 0; }
        if (length > 0 && length == unendedLength) {
            current.text = readable(text.chars.data(), length);
        }
        unendedLength = length;
        missed = false;
    }
    lastPlace = place;
}

void RdsDecoder::clock(uint16_t b, uint16_t c, uint16_t d) {
    const int day = ((b & 3) << 15) | (c >> 1); // modified Julian day
    const int hour = ((c & 1) << 4) | (d >> 12);
    const int minute = (d >> 6) & 63;
    int offset = (d & 31) * 30; // minutes
    if (d & 32) { offset = -offset; }
    if (day == 0 || hour > 23 || minute > 59 || std::abs(offset) > 15 * 60) { return; }

    const int64_t local = static_cast<int64_t>(day) * 1440 + hour * 60 + minute + offset;
    // Days since 1 March of year 0 (proleptic Gregorian): the leap day comes last.
    const int64_t days = local / 1440 - 40587 + 719468;
    const int64_t era = days / 146097, dayOfEra = days % 146097;
    const int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    const int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const int64_t m = (5 * dayOfYear + 2) / 153; // 0 is March
    const int month = static_cast<int>(m < 10 ? m + 3 : m - 9);
    const int year = static_cast<int>(yearOfEra + era * 400 + (month <= 2 ? 1 : 0));
    const int minutes = static_cast<int>(local % 1440);
    char out[64];
    std::snprintf(out, sizeof(out), "%04d-%02d-%02dT%02d:%02d%c%02d:%02d", year, month,
                  static_cast<int>(dayOfYear - (153 * m + 2) / 5 + 1), minutes / 60, minutes % 60,
                  offset < 0 ? '-' : '+', std::abs(offset) / 60, std::abs(offset) % 60);
    current.time = out;
}

// --- RdsReceiver ---

RdsReceiver::RdsReceiver(double sampleRate) {
    const int rate = static_cast<int>(sampleRate);
    oscillator.resize(static_cast<size_t>(rate / std::gcd(rate, SUBCARRIER)));
    for (size_t i = 0; i < oscillator.size(); i++) {
        const double angle = -2.0 * PI * SUBCARRIER * static_cast<double>(i) / rate;
        oscillator[i] = { static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)) };
    }

    // RDS reaches 2.4 kHz to each side; the stereo signal ends 4 kHz away.
    const int common = std::gcd(rate, SLOW_RATE);
    const int interp = SLOW_RATE / common;
    taps = dsp::taps::lowPass(3000.0, 1600.0, static_cast<double>(rate) * interp);
    for (unsigned int i = 0; i < taps.size; i++) { taps.taps[i] *= static_cast<float>(interp); }
    resampler.init(nullptr, interp, rate / common, taps);

    // A bit is one pulse and its opposite half a bit later, each with a spectrum of
    // cos(pi f T / 4) up to 2/T. The receiver filters with the same shape.
    const auto pulse = [](double t) { // t in bits
        double sum = 0;
        for (int i = 0; i < 400; i++) {
            const double f = (i + 0.5) / 200.0;
            sum += std::cos(PI * f / 4.0) * std::cos(2.0 * PI * f * t);
        }
        return sum;
    };
    double total = 0;
    for (int i = -HALF_FILTER; i <= HALF_FILTER; i++) {
        const double t = static_cast<double>(i) / PER_BIT;
        const double value = pulse(t + 0.25) - pulse(t - 0.25);
        matched[static_cast<size_t>(i + HALF_FILTER)] = static_cast<float>(value);
        total += value * value;
    }
    for (float& v : matched) { v /= static_cast<float>(std::sqrt(total)); }
}

RdsReceiver::~RdsReceiver() {
    dsp::taps::free(taps);
}

void RdsReceiver::process(const float* multiplex, size_t count) {
    if (mixed.size() < count) {
        mixed.resize(count);
        slow.resize(count + 1);
    }
    for (size_t i = 0; i < count; i++) {
        mixed[i] = { multiplex[i] * oscillator[oscillatorAt].re, multiplex[i] * oscillator[oscillatorAt].im };
        if (++oscillatorAt == oscillator.size()) { oscillatorAt = 0; }
    }
    const int n = resampler.process(static_cast<int>(count), mixed.data(), slow.data());
    for (int i = 0; i < n; i++) { sample({ slow[static_cast<size_t>(i)].re, slow[static_cast<size_t>(i)].im }); }
}

void RdsReceiver::sample(std::complex<float> value) {
    history[historyAt] = value;
    historyAt = (historyAt + 1) % history.size();
    std::complex<float> filtered = 0;
    size_t at = historyAt; // the oldest
    for (const float tap : matched) {
        filtered += history[at] * tap;
        if (++at == history.size()) { at = 0; }
    }

    energy[static_cast<size_t>(instant)] += 0.01f * (std::norm(filtered) - energy[static_cast<size_t>(instant)]);
    instant = (instant + 1) % PER_BIT;
    if (--untilSymbol == 0) {
        untilSymbol = PER_BIT;
        symbol(filtered);
        if (++symbols % 8 == 0) { adjustTiming(); }
    }
}

// The filter's output is strongest in the middle of a bit. The clocks of radio and
// station differ, so the best instant drifts: follow it without skipping a bit.
void RdsReceiver::adjustTiming() {
    const int best = static_cast<int>(std::max_element(energy.begin(), energy.end()) - energy.begin());
    if (energy[static_cast<size_t>(best)] < 1.01f * energy[static_cast<size_t>(chosen)]) { return; }
    int step = (best - chosen + PER_BIT + PER_BIT / 2) % PER_BIT - PER_BIT / 2;
    if (std::abs(step) <= 3) { step = step > 0 ? 1 : step < 0 ? -1 : 0; }
    chosen = (chosen + step + PER_BIT) % PER_BIT;
    untilSymbol += step;
}

void RdsReceiver::symbol(std::complex<float> value) {
    power += 0.01f * (std::norm(value) - power);
    if (power < 1e-20f) { return; }

    // The subcarrier's phase, from the two opposite points a bit can have.
    const std::complex<float> turned = value * std::polar(1.0f, -phase);
    const float error = std::clamp(turned.real() * turned.imag() / power, -1.0f, 1.0f);
    frequency = std::clamp(frequency + 0.0009f * error, -0.2f, 0.2f); // up to 38 Hz
    phase = std::remainder(phase + frequency + 0.06f * error, static_cast<float>(2.0 * PI));

    // Differential: a 1 is a change, so it does not matter which point is which.
    const bool now = turned.real() > 0;
    decoder.push(now != previous);
    previous = now;
}

} // namespace vrsdr
