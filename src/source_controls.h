// The radio's own settings (gain, AGC, sample rate...) as SDR++ Server describes
// them: a list of widgets, serialised as in core/src/gui/smgui.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vrsdr {

struct Control {
    enum class Type { SLIDER, CHOICE, TOGGLE };

    std::string id;   // SDR++ widget id, needed to change it
    std::string role; // device-independent name ("rf_gain", "agc"...), may be empty
    std::string name; // label to show
    Type type = Type::SLIDER;
    bool isFloat = false; // sliders only: the radio expects a float
    double value = 0;     // toggles: 0 or 1; choices: option index
    double min = 0;       // value at the left end of a knob; may exceed max
    double max = 0;
    double step = 1;
    std::vector<std::string> options; // choices only
    bool enabled = true;

    // Turns a knob position (0 to 1) into a value.
    double valueAt(double position) const;
    // Rounds and checks a requested value. Throws std::invalid_argument.
    double checked(double requested) const;
};

// Parses a serialised widget list. Throws std::runtime_error if it is malformed.
std::vector<Control> parseControls(const uint8_t* data, size_t size);

// Arguments of the UI action command that sets control to value and asks for the
// new widget list in return.
std::vector<uint8_t> controlAction(const Control& control, double value);

} // namespace vrsdr
