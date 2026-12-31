// Widget lists as SDR++ serialises them, built by hand after the SDRplay menu.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "source_controls.h"

using namespace vrsdr;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) { failures++; }
}

struct List {
    std::vector<uint8_t> bytes;

    void raw(const void* from, size_t n) {
        const uint8_t* p = static_cast<const uint8_t*>(from);
        bytes.insert(bytes.end(), p, p + n);
    }
    List& step(uint8_t id) {
        const uint8_t v[3] = { 0, id, 0 };
        raw(v, 3);
        return *this;
    }
    List& flag(bool value) {
        const uint8_t v[2] = { 1, value };
        raw(v, 2);
        return *this;
    }
    List& number(int32_t value) {
        bytes.push_back(2);
        raw(&value, 4);
        return *this;
    }
    List& real(float value) {
        bytes.push_back(3);
        raw(&value, 4);
        return *this;
    }
    List& text(const std::string& value) {
        const uint16_t length = static_cast<uint16_t>(value.size());
        bytes.push_back(4);
        raw(&length, 2);
        raw(value.data(), length);
        return *this;
    }
};

constexpr uint8_t BEGIN_DISABLED = 0x02, END_DISABLED = 0x03, COMBO = 0x80, BUTTON = 0x81,
                  LEFT_LABEL = 0x87, SLIDER_INT = 0x88, SLIDER_FLOAT_WITH_STEPS = 0x89,
                  CHECKBOX = 0x8B;

List sdrplayMenu() {
    List m;
    m.step(COMBO).text("##sdrpp_server_src_sel").number(0).text(std::string("SDRplay\0", 8))
        .number(-1);
    m.step(BEGIN_DISABLED);
    m.step(COMBO).text("##sdrplay_srSDRplay Source").number(1)
        .text(std::string("2MHz\0003MHz\0", 10)).number(-1);
    m.step(BUTTON).text("Refresh##sdrplay_refreshSDRplay Source").number(0).number(0);
    m.step(END_DISABLED);
    m.step(LEFT_LABEL).text("LNA Gain");
    m.step(SLIDER_INT).text("##sdrplay_lna_gainSDRplay Source").number(3).number(3).number(0)
        .number(0).number(0);
    m.step(BEGIN_DISABLED); // as with the AGC on
    m.step(LEFT_LABEL).text("IF Gain");
    m.step(SLIDER_INT).text("##sdrplay_gainSDRplay Source").number(59).number(59).number(20)
        .number(0).number(0);
    m.step(END_DISABLED);
    m.step(CHECKBOX).text("IF AGC##sdrplay_agcSDRplay Source").flag(true);
    return m;
}

List hackrfMenu() {
    List m;
    m.step(COMBO).text("##_hackrf_sr_sel_HackRF").number(0).text(std::string("4MHz\0002MHz\0", 10))
        .number(-1);
    m.step(LEFT_LABEL).text("LNA Gain");
    m.step(SLIDER_FLOAT_WITH_STEPS).text("##_hackrf_lna_HackRF").real(16).real(0).real(40).real(8)
        .number(0);
    m.step(LEFT_LABEL).text("VGA Gain");
    m.step(SLIDER_FLOAT_WITH_STEPS).text("##_hackrf_vga_HackRF").real(20).real(0).real(62).real(2)
        .number(0);
    m.step(CHECKBOX).text("Amp Enabled##_hackrf_amp_HackRF").flag(false);
    return m;
}

const Control* find(const std::vector<Control>& all, const std::string& role) {
    for (const Control& c : all) {
        if (c.role == role) { return &c; }
    }
    return nullptr;
}

} // namespace

int main() {
    const List menu = sdrplayMenu();
    const auto controls = parseControls(menu.bytes.data(), menu.bytes.size());
    check(controls.size() == 5, "five settings; the button is left out");
    const Control* source = find(controls, "source");
    check(source && source->name == "SDR" && source->options.size() == 1 &&
              source->options[0] == "SDRplay" && source->enabled,
          "the choice of SDR");

    const Control* rate = find(controls, "sample_rate");
    const Control* lna = find(controls, "rf_gain");
    const Control* gain = find(controls, "if_gain");
    const Control* agc = find(controls, "agc");
    if (!rate || !lna || !gain || !agc) {
        check(false, "every role is recognised");
        return 1;
    }
    check(rate->type == Control::Type::CHOICE && rate->options.size() == 2 && rate->value == 1 &&
              rate->options[1] == "3MHz" && !rate->enabled,
          "choice with its options, greyed out");
    check(lna->name == "LNA Gain" && lna->value == 3 && lna->enabled, "slider takes its label");
    check(gain->name == "IF Gain" && !gain->enabled, "gain greyed out under the AGC");
    check(agc->name == "IF AGC" && agc->type == Control::Type::TOGGLE && agc->value == 1, "toggle");

    // SDR++ draws gain reductions from high to low, so a knob turns the right way.
    check(gain->valueAt(0) == 59 && gain->valueAt(1) == 20, "knob ends of a reversed slider");
    check(lna->valueAt(1) == 0 && lna->valueAt(0.5) == 1, "knob positions are whole steps");
    check(gain->checked(5) == 20 && gain->checked(99) == 59 && gain->checked(30.4) == 30,
          "values are clamped and rounded");
    bool threw = false;
    try {
        rate->checked(2);
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "an option that does not exist is refused");

    // [send back][string id][int value]
    const auto action = controlAction(*lna, 2);
    const std::string id = lna->id;
    check(action.size() == 1 + 3 + id.size() + 5 && action[0] == 1 && action[1] == 4 &&
              action[2] == id.size() && std::string(&action[4], &action[4] + id.size()) == id &&
              action[4 + id.size()] == 2 && action[5 + id.size()] == 2,
          "action for a slider");
    const auto toggle = controlAction(*agc, 0);
    check(toggle[toggle.size() - 2] == 1 && toggle.back() == 0, "action for a toggle");

    // HackRF: gains in dB, in steps.
    const List hackrf = hackrfMenu();
    const auto others = parseControls(hackrf.bytes.data(), hackrf.bytes.size());
    const Control* rf = find(others, "rf_gain");
    const Control* vga = find(others, "if_gain");
    check(others.size() == 4 && rf && vga && find(others, "sample_rate"), "HackRF roles");
    if (rf && vga) {
        check(rf->name == "LNA Gain" && rf->isFloat && rf->valueAt(0.5) == 24 && rf->valueAt(1) == 40,
              "HackRF gain from a knob");
        check(rf->checked(13) == 16 && vga->checked(99) == 62, "values land on a step");
        const Control* amp = find(others, "amp");
        check(amp && amp->type == Control::Type::TOGGLE && amp->value == 0, "HackRF amplifier");
        const auto change = controlAction(*rf, 24);
        float sent;
        std::memcpy(&sent, &change[change.size() - 4], 4);
        check(change[change.size() - 5] == 3 && sent == 24.0f, "a float slider is sent a float");
    }

    bool malformed = false;
    try {
        parseControls(menu.bytes.data(), menu.bytes.size() - 1);
    }
    catch (const std::runtime_error&) {
        malformed = true;
    }
    check(malformed, "a cut-off list is reported");

    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
