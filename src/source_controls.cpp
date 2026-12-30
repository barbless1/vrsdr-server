#include "source_controls.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace vrsdr {

namespace {

// Element types and widget steps, as numbered in SDR++'s gui/smgui.h.
enum ElementType : uint8_t { STEP = 0, BOOL = 1, INT = 2, FLOAT = 3, STRING = 4 };

enum Step : uint8_t {
    BEGIN_DISABLED = 0x02,
    END_DISABLED = 0x03,
    COMBO = 0x80,
    LEFT_LABEL = 0x87,
    SLIDER_INT = 0x88,
    SLIDER_FLOAT_WITH_STEPS = 0x89,
    CHECKBOX = 0x8B,
    SLIDER_FLOAT = 0x8C,
    BEGIN_POPUP = 0x91,
    END_POPUP = 0x92,
};

struct Element {
    uint8_t type = 0;
    uint8_t step = 0;
    double number = 0; // BOOL, INT and FLOAT
    std::string text;  // STRING
};

std::vector<Element> readElements(const uint8_t* data, size_t size) {
    std::vector<Element> elements;
    size_t at = 0;
    auto take = [&](void* to, size_t n) {
        if (n > size - at) { throw std::runtime_error("Truncated widget list"); }
        std::memcpy(to, data + at, n);
        at += n;
    };
    while (at < size) {
        Element e;
        take(&e.type, 1);
        if (e.type == STEP) {
            uint8_t forceSync;
            take(&e.step, 1);
            take(&forceSync, 1);
        }
        else if (e.type == BOOL) {
            uint8_t v;
            take(&v, 1);
            e.number = v ? 1 : 0;
        }
        else if (e.type == INT) {
            int32_t v;
            take(&v, 4);
            e.number = v;
        }
        else if (e.type == FLOAT) {
            float v;
            take(&v, 4);
            e.number = v;
        }
        else if (e.type == STRING) {
            uint16_t length;
            take(&length, 2);
            e.text.resize(length);
            take(e.text.data(), length);
        }
        else {
            throw std::runtime_error("Unknown element in widget list");
        }
        elements.push_back(std::move(e));
    }
    return elements;
}

// Widget ids of the SDR++ source modules that have a device-independent meaning.
struct Role {
    const char* idPrefix;
    const char* role;
    const char* name; // used when the widget has no label of its own
};
constexpr Role ROLES[] = {
    { "##sdrplay_lna_gain", "rf_gain", "LNA Gain" },
    { "##sdrplay_gain", "if_gain", "IF Gain" },
    { "IF AGC##sdrplay_agc", "agc", "IF AGC" },
    { "##sdrplay_sr", "sample_rate", "Sample Rate" },
    { "##sdrplay_bw", "radio_bandwidth", "Bandwidth" },
    { "##sdrplay_ifmode", "if_mode", "IF Mode" },
    { "##sdrplay_dev", "device", "Device" },
    { "##_hackrf_lna_", "rf_gain", "LNA Gain" },
    { "##_hackrf_vga_", "if_gain", "VGA Gain" },
    { "##_hackrf_sr_sel_", "sample_rate", "Sample Rate" },
    { "##_hackrf_bw_sel_", "radio_bandwidth", "Bandwidth" },
    { "##_hackrf_dev_sel_", "device", "Device" },
    { "##_gain_select_", "rf_gain", "Gain" },        // RTL-TCP
    { "##_rtlsdr_gain_", "rf_gain", "Gain" },        // RTL-SDR
    { "Tuner AGC", "agc", "Tuner AGC" },             // RTL-TCP and RTL-SDR
    { "##_rtltcp_sr_", "sample_rate", "Sample Rate" }, // RTL-TCP
    { "##_rtlsdr_sr_sel_", "sample_rate", "Sample Rate" }, // RTL-SDR
    { "##_rtlsdr_dev_sel_", "device", "Device" },          // RTL-SDR
};

// SDR++'s own source selector: not a setting of the radio.
constexpr const char* SOURCE_SELECTOR = "##sdrpp_server_src_sel";

bool startsWith(const std::string& s, const char* prefix) {
    return s.rfind(prefix, 0) == 0;
}

// True when args has the element types in expected, in order.
bool matches(const std::vector<const Element*>& args, std::initializer_list<uint8_t> expected) {
    if (args.size() != expected.size()) { return false; }
    size_t i = 0;
    for (const uint8_t type : expected) {
        if (args[i++]->type != type) { return false; }
    }
    return true;
}

} // namespace

double Control::valueAt(double position) const {
    position = std::clamp(position, 0.0, 1.0);
    double v = min + position * (max - min);
    if (step > 0) { v = min + std::round((v - min) / step) * step; }
    return v;
}

double Control::checked(double requested) const {
    if (!std::isfinite(requested)) { throw std::invalid_argument(name + " needs a number"); }
    if (type == Type::TOGGLE) { return requested != 0 ? 1 : 0; }
    if (type == Type::CHOICE) {
        if (requested != std::floor(requested) || requested < 0 || requested >= options.size()) {
            throw std::invalid_argument(name + " has no such option");
        }
        return requested;
    }
    double v = requested;
    if (step > 0) { v = min + std::round((v - min) / step) * step; }
    return std::clamp(v, std::min(min, max), std::max(min, max));
}

std::vector<Control> parseControls(const uint8_t* data, size_t size) {
    const std::vector<Element> elements = readElements(data, size);
    std::vector<Control> controls;
    std::string label;
    int disabled = 0;
    int popup = 0;

    for (size_t i = 0; i < elements.size();) {
        if (elements[i].type != STEP) { throw std::runtime_error("Malformed widget list"); }
        const uint8_t step = elements[i++].step;

        std::vector<const Element*> args;
        while (i < elements.size() && elements[i].type != STEP) { args.push_back(&elements[i++]); }

        if (step == BEGIN_DISABLED) { disabled++; }
        else if (step == END_DISABLED) { disabled--; }
        else if (step == BEGIN_POPUP) { popup++; }
        else if (step == END_POPUP) { popup--; }
        else if (step == LEFT_LABEL && matches(args, { STRING })) { label = args[0]->text; }

        Control c;
        if (step == COMBO && matches(args, { STRING, INT, STRING, INT })) {
            c.type = Control::Type::CHOICE;
            c.value = args[1]->number;
            // Options are separated (and ended) by zero bytes.
            std::string option;
            for (const char ch : args[2]->text) {
                if (ch != '\0') {
                    option += ch;
                    continue;
                }
                if (!option.empty()) { c.options.push_back(option); }
                option.clear();
            }
            if (!option.empty()) { c.options.push_back(option); }
            c.max = c.options.empty() ? 0 : static_cast<double>(c.options.size() - 1);
        }
        else if (step == SLIDER_INT && matches(args, { STRING, INT, INT, INT, INT, INT })) {
            c.value = args[1]->number;
            c.min = args[2]->number;
            c.max = args[3]->number;
        }
        else if (step == SLIDER_FLOAT_WITH_STEPS &&
                 matches(args, { STRING, FLOAT, FLOAT, FLOAT, FLOAT, INT })) {
            c.isFloat = true;
            c.value = args[1]->number;
            c.min = args[2]->number;
            c.max = args[3]->number;
            c.step = args[4]->number;
        }
        else if (step == SLIDER_FLOAT && matches(args, { STRING, FLOAT, FLOAT, FLOAT, INT, INT })) {
            c.isFloat = true;
            c.value = args[1]->number;
            c.min = args[2]->number;
            c.max = args[3]->number;
            c.step = 0;
        }
        else if (step == CHECKBOX && matches(args, { STRING, BOOL })) {
            c.type = Control::Type::TOGGLE;
            c.value = args[1]->number;
            c.max = 1;
        }
        else {
            continue; // not a setting: layout, text, button, text field...
        }

        c.id = args[0]->text;
        c.enabled = disabled <= 0;
        const std::string ownLabel = c.id.substr(0, c.id.find("##"));
        c.name = !ownLabel.empty() ? ownLabel : label;
        for (const Role& r : ROLES) {
            if (startsWith(c.id, r.idPrefix)) {
                c.role = r.role;
                if (c.name.empty()) { c.name = r.name; }
                break;
            }
        }
        if (c.name.empty()) { c.name = c.id; }
        label.clear();
        if (popup <= 0 && c.id != SOURCE_SELECTOR) { controls.push_back(std::move(c)); }
    }
    return controls;
}

std::vector<uint8_t> controlAction(const Control& control, double value) {
    std::vector<uint8_t> out;
    auto put = [&](const void* from, size_t n) {
        const uint8_t* bytes = static_cast<const uint8_t*>(from);
        out.insert(out.end(), bytes, bytes + n);
    };
    const uint8_t sendBack = 1;
    put(&sendBack, 1);

    const uint8_t stringType = STRING;
    const uint16_t length = static_cast<uint16_t>(control.id.size());
    put(&stringType, 1);
    put(&length, 2);
    put(control.id.data(), length);

    if (control.type == Control::Type::TOGGLE) {
        const uint8_t type = BOOL, v = value != 0 ? 1 : 0;
        put(&type, 1);
        put(&v, 1);
    }
    else if (control.type == Control::Type::SLIDER && control.isFloat) {
        const uint8_t type = FLOAT;
        const float v = static_cast<float>(value);
        put(&type, 1);
        put(&v, 4);
    }
    else {
        const uint8_t type = INT;
        const int32_t v = static_cast<int32_t>(std::lround(value));
        put(&type, 1);
        put(&v, 4);
    }
    return out;
}

} // namespace vrsdr
