// Encodes RDS, sends it through a simulated FM station, and checks what comes out.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "rds.h"
#include "receiver.h"

using namespace vrsdr;

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double IQ_RATE = 500e3;
int failures = 0;

void check(bool ok, const char* what, const std::string& value = "") {
    std::printf("%s  %-58s %s\n", ok ? "ok  " : "FAIL", what, value.c_str());
    if (!ok) { failures++; }
}

using Bits = std::vector<bool>;

struct Station {
    uint16_t pi;
    int type = 10;
    bool ta = false;

    uint16_t b(int group, bool versionB, int low) const {
        return static_cast<uint16_t>(group << 12 | versionB << 11 | 1 << 10 | type << 5 | low);
    }
    void group(Bits& out, uint16_t b, uint16_t c, uint16_t d) const {
        const uint16_t data[] = { pi, b, c, d };
        const bool versionB = b & 0x0800;
        const uint16_t offsets[] = { 0x0FC, 0x198, static_cast<uint16_t>(versionB ? 0x350 : 0x168), 0x1B4 };
        for (int i = 0; i < 4; i++) {
            const uint32_t block = static_cast<uint32_t>(data[i]) << 10 |
                                   (RdsDecoder::checkword(data[i]) ^ offsets[i]);
            for (int bit = 25; bit >= 0; bit--) { out.push_back(block >> bit & 1); }
        }
    }
    static uint16_t pair(const std::string& s, size_t at) {
        const auto c = [&](size_t i) { return static_cast<uint8_t>(i < s.size() ? s[i] : ' '); };
        return static_cast<uint16_t>(c(at) << 8 | c(at + 1));
    }
    void name(Bits& out, const std::string& s) const {
        for (int i = 0; i < 4; i++) {
            group(out, b(0, false, ta << 4 | 1 << 3 | i), 0xE0E0, pair(s, static_cast<size_t>(i) * 2));
        }
    }
    void text(Bits& out, const std::string& s, int flag, bool versionB = false) const {
        const size_t size = versionB ? 2 : 4;
        for (size_t i = 0; i * size < s.size(); i++) {
            const uint16_t low = static_cast<uint16_t>(flag << 4 | static_cast<int>(i));
            if (versionB) { group(out, b(2, true, low), pi, pair(s, i * 2)); }
            else { group(out, b(2, false, low), pair(s, i * 4), pair(s, i * 4 + 2)); }
        }
    }
    void clock(Bits& out, int day, int hour, int minute, int halfHours) const {
        const int offset = halfHours < 0 ? 32 | -halfHours : halfHours;
        group(out, b(4, false, day >> 15), static_cast<uint16_t>(day << 1 | hour >> 4),
              static_cast<uint16_t>(hour << 12 | minute << 6 | offset));
    }
};

void feed(RdsDecoder& decoder, const Bits& bits) {
    for (const bool bit : bits) { decoder.push(bit); }
}

void testDecoder() {
    std::printf("-- decoder\n");
    const Station station{ 0xF201 };
    Bits bits;
    station.name(bits, "RADIO \x82 ");
    station.name(bits, "RADIO \x82 ");
    // Before it: some bits of a block cut short.
    RdsDecoder decoder;
    feed(decoder, Bits(bits.begin() + 11, bits.end()));
    check(decoder.info().pi == 0xF201, "station code");
    check(decoder.info().name == "RADIO é", "name, with an accent", decoder.info().name);
    check(decoder.info().type == 10 && std::strcmp(rdsTypeName(10), "Pop music") == 0, "programme type");
    check(decoder.info().tp && !decoder.info().ta, "traffic flags");

    // A name must never be a mixture of two.
    bool mixed = false;
    Bits change;
    station.name(change, "FIRST ON");
    station.name(change, "FIRST TW");
    station.name(change, "THIRD XY");
    for (const bool bit : change) {
        decoder.push(bit);
        const std::string& n = decoder.info().name;
        mixed |= n != "RADIO é" && n != "FIRST ON" && n != "FIRST TW" && n != "THIRD XY";
    }
    check(!mixed, "changing names never mix", decoder.info().name);

    bits.clear();
    station.text(bits, "Now: a song\r", 0);
    feed(decoder, bits);
    check(decoder.info().text == "Now: a song", "text with an end mark", decoder.info().text);
    bits.clear();
    station.text(bits, std::string(60, 'x') + "end!", 1);
    feed(decoder, Bits(bits.begin(), bits.end() - 104));
    check(decoder.info().text == "Now: a song", "a new text waits until it is complete");
    feed(decoder, Bits(bits.end() - 104, bits.end()));
    check(decoder.info().text == std::string(60, 'x') + "end!", "text of 64 characters");
    bits.clear();
    station.text(bits, "Short groups\r ", 0, true);
    feed(decoder, bits);
    check(decoder.info().text == "Short groups", "text in version B groups", decoder.info().text);
    bits.clear();
    for (int i = 0; i < 4; i++) { station.text(bits, "No end mark here", 1); }
    feed(decoder, bits);
    check(decoder.info().text == "No end mark here", "text without an end mark", decoder.info().text);

    const auto time = [&](int day, int hour, int minute, int halfHours) {
        Bits b;
        station.clock(b, day, hour, minute, halfHours);
        feed(decoder, b);
        return decoder.info().time;
    };
    check(time(61404, 22, 5, 2) == "2026-12-30T23:05+01:00", "clock", decoder.info().time);
    check(time(61405, 23, 30, 2) == "2027-01-01T00:30+01:00", "clock: into the new year", decoder.info().time);
    check(time(60370, 1, 0, -10) == "2024-02-29T20:00-05:00", "clock: leap day, west", decoder.info().time);

    Station traffic = station;
    traffic.ta = true;
    bits.clear();
    traffic.name(bits, "THIRD XY");
    feed(decoder, bits);
    check(decoder.info().ta, "traffic announcement");

    // Without the traffic programme flag, the same bit is about other stations.
    bits.clear();
    for (int i = 0; i < 4; i++) {
        traffic.group(bits, static_cast<uint16_t>(traffic.b(0, false, 0x18 | i) & ~0x0400), 0xE0E0,
                      Station::pair("THIRD XY", static_cast<size_t>(i) * 2));
    }
    feed(decoder, bits);
    check(!decoder.info().tp && !decoder.info().ta, "announcements of other stations do not count");

    // A name that scrolls, with one group in three lost: never a mixture.
    {
        const std::string frames[] = { "PIOTR IL", "TCHAIKOV", "IKOVSKY ", "NUTCRACK" };
        std::mt19937 lose(4);
        size_t wrong = 0, shown = 0;
        std::string before;
        RdsDecoder scrolling;
        for (int i = 0; i < 40000; i++) {
            if (i % 400 == 0) { scrolling = RdsDecoder(); }
            Bits all;
            for (int k = 0; k < 2; k++) { station.name(all, frames[i % 4]); }
            for (size_t g = 0; g < all.size(); g += 104) {
                const bool lost = lose() % 3 == 0;
                for (size_t k = g; k < g + 104; k++) { scrolling.push(all[k] != (lost && k % 9 == 0)); }
            }
            const std::string& n = scrolling.info().name;
            wrong += n != before && !n.empty() && n != "PIOTR IL" && n != "TCHAIKOV" && n != "IKOVSKY" && n != "NUTCRACK";
            if (n != before) { shown++; }
            before = n;
        }
        check(wrong * 1000 <= shown && shown > 1000, "a scrolling name, a third lost: not mixed",
              std::to_string(wrong) + " of " + std::to_string(shown));
    }

    // Another station: nothing of the old one may stay.
    const Station other{ 0x1234, 1 };
    bits.clear();
    other.name(bits, "OTHER");
    feed(decoder, bits);
    check(decoder.info().pi == 0x1234 && decoder.info().text.empty() && decoder.info().time.empty(),
          "another station replaces everything", decoder.info().name);

    // Noise only: silence, then nothing.
    std::mt19937 random(1);
    const auto noise = [&](RdsDecoder& d, int count) {
        for (int i = 0; i < count; i++) { d.push(random() & 1); }
    };
    noise(decoder, 13000);
    check(decoder.info() == RdsInfo(), "forgotten 10 s after the signal is lost");
    RdsDecoder fresh;
    bool invented = false;
    for (int i = 0; i < 600; i++) { // two hours
        noise(fresh, 14250);
        invented |= fresh.info().pi >= 0;
    }
    check(!invented, "two hours of noise invent no station");

    // One bit in fifty is wrong, and one is lost now and then.
    RdsDecoder rough;
    bool wrong = false;
    for (int round = 0; round < 60; round++) {
        bits.clear();
        station.name(bits, "ROUGH FM");
        station.text(bits, "Heard through errors\r", 0);
        for (size_t i = 0; i < bits.size(); i++) {
            if (round % 20 == 7 && i == 300) { continue; }
            rough.push(bits[i] != (random() % 50 == 0));
            const RdsInfo& r = rough.info();
            wrong |= !(r.name.empty() || r.name == "ROUGH FM") || !(r.text.empty() || r.text == "Heard through errors");
        }
    }
    check(!wrong && rough.info().name == "ROUGH FM" && rough.info().text == "Heard through errors",
          "2 % wrong bits: late, never wrong", rough.info().name + ", " + rough.info().text);
}

// An FM station: a 1 kHz tone, the stereo pilot, and RDS with 2 kHz deviation.
class Transmitter {
public:
    double clockError = 0;     // of the radio, as a fraction
    double noise = 0;          // rms, the carrier being 0.3
    double offset = 0;         // Hz from the frequency tuned
    double subcarrier = 1.0;   // rad, its phase

    std::vector<dsp::complex_t> send(const Bits& bits) {
        const double perBit = IQ_RATE / 1187.5;
        std::vector<double> points(bits.size()); // differential
        for (size_t i = 0; i < bits.size(); i++) {
            state ^= bits[i];
            points[i] = state ? 1 : -1;
        }
        std::vector<dsp::complex_t> iq(static_cast<size_t>(bits.size() * perBit));
        std::mt19937 random(2);
        std::normal_distribution<double> gauss(0, noise > 0 ? noise / std::sqrt(2.0) : 1);
        double phase = 0;
        for (size_t i = 0; i < iq.size(); i++) {
            const double t = i / IQ_RATE * (1 + clockError);
            const double at = t * 1187.5;
            double rds = 0;
            for (int k = static_cast<int>(at) - 2; k <= static_cast<int>(at) + 2; k++) {
                if (k < 0 || k >= static_cast<int>(bits.size())) { continue; }
                rds += points[static_cast<size_t>(k)] * (pulse(at - k - 0.25) - pulse(at - k - 0.75));
            }
            const double deviation = 40e3 * std::sin(2 * PI * 1000 * t) + 6.75e3 * std::sin(2 * PI * 19000 * t) +
                                     offset + 2e3 * rds * std::cos(2 * PI * 57000 * t + subcarrier);
            phase += 2 * PI * deviation / IQ_RATE;
            iq[i] = { static_cast<float>(0.3 * std::cos(phase)), static_cast<float>(0.3 * std::sin(phase)) };
            if (noise > 0) {
                iq[i].re += static_cast<float>(gauss(random));
                iq[i].im += static_cast<float>(gauss(random));
            }
        }
        return iq;
    }

private:
    // Closed form of the spectrum cos(pi f T / 4), f up to 2/T. t in bits; peak 1.
    static double pulse(double t) {
        const double d = 1 - 64 * t * t;
        if (std::abs(d) < 1e-6) { return PI / 4; }
        return std::cos(4 * PI * t) / d;
    }
    bool state = false;
};

void testReception() {
    std::printf("-- through FM\n");
    const Station station{ 0xD3A8 };
    Bits once;
    station.name(once, "RADIO 1 ");
    station.text(once, "Hello from the FM band\r", 0);
    Bits bits;
    for (int i = 0; i < 5; i++) { bits.insert(bits.end(), once.begin(), once.end()); }

    const auto receive = [&](Transmitter& transmitter) {
        ReceiverSettings settings;
        settings.mode = Mode::FM;
        settings.inputSampleRate = IQ_RATE;
        Receiver receiver(settings);
        const auto iq = transmitter.send(bits);
        std::vector<float> audio;
        for (size_t at = 0; at < iq.size(); at += 5001) { // uneven blocks
            receiver.process(&iq[at], std::min<size_t>(5001, iq.size() - at), audio);
        }
        return receiver.rds();
    };
    const auto expect = [&](const char* what, Transmitter& transmitter) {
        const RdsInfo r = receive(transmitter);
        check(r.pi == 0xD3A8 && r.name == "RADIO 1" && r.text == "Hello from the FM band", what,
              r.name + ", " + r.text);
    };
    Transmitter plain;
    expect("a clear station", plain);
    for (const double error : { 100e-6, -100e-6 }) {
        Transmitter t;
        t.clockError = error;
        t.subcarrier = 2.5;
        expect(error > 0 ? "the radio's clock 100 ppm fast" : "100 ppm slow", t);
    }
    for (const double offset : { 30e3, -30e3 }) {
        Transmitter t;
        t.offset = offset;
        expect(offset > 0 ? "tuned 30 kHz too low" : "tuned 30 kHz too high", t);
    }
    Transmitter noisy;
    noisy.noise = 0.3 * std::pow(10.0, -15.0 / 20); // 15 dB in 500 kHz; 2 dB more loses it
    expect("a noisy station", noisy);

    ReceiverSettings am;
    am.inputSampleRate = IQ_RATE;
    Receiver receiver(am);
    receiver.resetRds();
    check(receiver.rds() == RdsInfo(), "no RDS in AM");
}

} // namespace

int main() {
    testDecoder();
    testReception();
    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
