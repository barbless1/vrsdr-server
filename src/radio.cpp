#include "radio.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <json.hpp> // nlohmann/json, shipped with SDR++

#include "spectrum.h"
#include "stream_protocol.h"

namespace vrsdr {

using nlohmann::json;

namespace {

constexpr double USABLE_SPAN = 0.45; // of the sample rate, each side of the centre
constexpr double ROOMY_SPAN = 0.40;  // after retuning: the next step must not retune it again
constexpr double WORTH_IT = 0.04;    // of the view
constexpr auto REPLY_TIMEOUT = std::chrono::seconds(2);
constexpr double LANDING_SECONDS = 0.2;
constexpr double MAX_VIEW_HZ = 1e11; // only keeps the numbers sane
constexpr const char* MODE_NAMES[] = { "am", "usb", "lsb", "fm" }; // in Mode's order

// Where the channel lies around the station, in bandwidths: its centre.
double channelSide(Mode mode) {
    return mode == Mode::USB ? 0.5 : mode == Mode::LSB ? -0.5 : 0.0;
}

double numberFrom(const json& j, const char* what) {
    if (!j.is_number()) { throw std::invalid_argument(std::string(what) + " needs a number"); }
    return j.get<double>();
}

} // namespace

Radio::Radio(SdrppClient& sdr, const RadioConfig& config, double sampleRate)
    : sdr(sdr), config(config), sampleRate(sampleRate), stationHz(config.station), finder(config.fps) {
    checkStation(stationHz);
    const double bandwidth =
        config.bandwidth > 0 ? config.bandwidth : modeInfo(config.mode).defaultBandwidth;
    const double offset =
        config.offset ? *config.offset : defaultOffset(bandwidth, config.mode);
    centerHz = stationHz - offset;
    rebuild(config.mode, config.bandwidth);
    spectrum = std::make_unique<SpectrumView>(config.fftSize, sampleRate, config.fps);
    aimSpectrum();
}

void Radio::checkStation(double hz) {
    if (!(hz >= MIN_HZ && hz <= MAX_HZ)) {
        throw std::invalid_argument("frequency must be 10 kHz to 2 GHz");
    }
}

double Radio::defaultOffset(double bandwidth, Mode mode) const {
    // Beside the station, to keep it away from the radio's DC spike, but no further
    // than lets the whole channel fit (FM is wide), and never below what a radio can
    // tune to (stations under 110 kHz).
    const double room = USABLE_SPAN * sampleRate - (channelSide(mode) + 0.5) * bandwidth;
    return std::min({ 100000.0, sampleRate / 4.0, std::max(0.0, room), stationHz - MIN_HZ });
}

// Where the radio should be. While a part of the spectrum is being watched: where it receives as
// much as possible of it, with the station safely inside and beside the radio's own spike.
double Radio::bestCenter(double bandwidth, Mode mode) const {
    const double usual = defaultOffset(bandwidth, mode);
    if (!view) { return stationHz - usual; }
    const double side = channelSide(mode) * bandwidth;
    const double limit = ROOMY_SPAN * sampleRate - bandwidth / 2.0;
    if (limit < std::abs(usual + side)) { return stationHz - usual; } // it hardly fits at all
    const double beside = std::min(usual, sampleRate / 20.0);
    double offset = stationHz - (view->first + view->second) / 2.0;
    if (std::abs(offset) < beside) { offset = offset < 0 ? -beside : beside; }
    offset = std::clamp(offset, -limit - side, limit - side);
    return stationHz - std::min(offset, stationHz - MIN_HZ);
}

// How many Hz of the view a radio at this frequency does not receive.
double Radio::missing(double center) const {
    const double low = std::max(view->first, center - sampleRate / 2.0);
    const double high = std::min(view->second, center + sampleRate / 2.0);
    return view->second - view->first - std::max(0.0, high - low);
}

// Retunes the radio if much more of the view could be received. Sound and picture miss a
// moment then, so not for a little. The caller moves the receiver to the new offset.
void Radio::coverView() {
    if (!view || seeker) { return; }
    const ReceiverSettings& now = receiver->settings();
    const double best = bestCenter(now.bandwidth, now.mode);
    if (missing(centerHz) - missing(best) > WORTH_IT * (view->second - view->first)) { tuneRadio(best); }
}

// Replaces the receiver; used at start and when mode or rate change.
void Radio::rebuild(Mode mode, double bandwidth) {
    ReceiverSettings settings;
    settings.mode = mode;
    settings.inputSampleRate = sampleRate;
    settings.stationOffset = stationHz - centerHz;
    settings.bandwidth = bandwidth;
    auto next = std::make_unique<Receiver>(settings); // throws before anything changes
    next->setSquelch(squelch);
    receiver = std::move(next);
    rdsStationHz = stationHz;
}

// Everything that changes the radio's frequency goes through here: the spectrum has to know.
void Radio::tuneRadio(double hz) {
    centerHz = hz;
    sdr.setFrequency(centerHz);
    settling = static_cast<size_t>(LANDING_SECONDS * sampleRate);
    spectrum->clear();
    finder.reset();
    aimSpectrum();
}

void Radio::aimSpectrum() {
    finder.reset();
    if (view) { spectrum->show(centerHz, view->first, view->second); }
    else { spectrum->show(centerHz, centerHz - sampleRate / 2, centerHz + sampleRate / 2); }
}

void Radio::start() {
    sdr.setSampleType(proto::SAMPLE_I16);
    sdr.setCompression(false);
    sdr.setFrequency(centerHz);
    sdr.start();
    askForControls();
}

void Radio::expectControls() {
    listsExpected++;
    askedAt = std::chrono::steady_clock::now();
}

void Radio::askForControls() {
    sdr.requestControls();
    expectControls();
}

bool Radio::waiting() {
    if (listsExpected > 0 && std::chrono::steady_clock::now() - askedAt > REPLY_TIMEOUT) {
        listsExpected = 0; // an answer was lost: carry on
    }
    return listsExpected > 0;
}

void Radio::queueCommand(std::string json) {
    if (queued.size() >= MAX_QUEUED) { queued.pop_front(); }
    queued.push_back(std::move(json));
}

std::vector<std::string> Radio::runCommands() {
    std::vector<std::string> refusals;
    while (!queued.empty() && !waiting()) {
        const std::string refused = apply(queued.front());
        queued.pop_front();
        if (!refused.empty()) { refusals.push_back(refused); }
    }
    return refusals;
}

// Whether the station can be received at this offset without retuning the radio.
bool Radio::fits(double offset, double bandwidth, Mode mode) const {
    return std::abs(offset + channelSide(mode) * bandwidth) + bandwidth / 2.0 <= USABLE_SPAN * sampleRate;
}

// Retunes the radio if the station, received like this, would leave the spectrum.
void Radio::keepInSpectrum(double bandwidth, Mode mode) {
    if (fits(stationHz - centerHz, bandwidth, mode)) { return; }
    tuneRadio(bestCenter(bandwidth, mode));
}

// Moves the receiver inside the spectrum, or the radio when the station is outside.
void Radio::tune(double hz) {
    const ReceiverSettings& now = receiver->settings();
    stationHz = hz;
    keepInSpectrum(now.bandwidth, now.mode);
    coverView();
    receiver->setStationOffset(stationHz - centerHz);
    if (std::abs(stationHz - rdsStationHz) >= RDS_KEEP_HZ) {
        receiver->resetRds();
        rdsStationHz = stationHz;
    }
}

void Radio::startSeek() {
    if (seeker) { return; }
    seekFromHz = stationHz;
    foundHz.reset();
    receiver->resetRds();
    seeker = std::make_unique<Seeker>(receiver->settings().mode, stationHz, sampleRate);
    followSeeker();
}

void Radio::followSeeker() {
    stationHz = seeker->at();
    tuneRadio(seeker->center());
    changed = true;
}

void Radio::stopSeek() {
    if (!seeker) { return; }
    seeker.reset();
    land(seekFromHz);
}

void Radio::land(double hz) {
    const ReceiverSettings now = receiver->settings();
    stationHz = hz;
    tuneRadio(bestCenter(now.bandwidth, now.mode));
    rebuild(now.mode, now.bandwidth); // nothing is left of the station before
    landing = static_cast<size_t>(LANDING_SECONDS * sampleRate);
    changed = true;
}

std::string Radio::apply(const std::string& text) {
    const json message = json::parse(text, nullptr, false);
    if (!message.is_object() || !message.contains("set") || !message["set"].is_string()) {
        return "Not a command: " + text.substr(0, 80);
    }
    if (message.contains("seq") && message["seq"].is_number_unsigned()) {
        acknowledged = message["seq"].get<uint64_t>();
    }
    changed = true; // the app is told the outcome either way

    const std::string what = message["set"].get<std::string>();
    const json value = message.contains("value") ? message["value"] : json();
    try {
        if (what == "frequency") {
            const double hz = numberFrom(value, "frequency");
            checkStation(hz);
            seeker.reset(); // tuned by hand: that is where it stays
            foundHz.reset();
            tune(hz);
        }
        else if (what == "mode") {
            const auto name = std::find(std::begin(MODE_NAMES), std::end(MODE_NAMES), value);
            if (name == std::end(MODE_NAMES)) {
                throw std::invalid_argument("mode must be am, usb, lsb or fm");
            }
            const Mode mode = static_cast<Mode>(name - std::begin(MODE_NAMES));
            stopSeek();
            foundHz.reset();
            if (mode != receiver->settings().mode) {
                if (sampleRate < modeInfo(mode).ifSampleRate) { // before retuning anything
                    throw std::invalid_argument("The radio's sample rate is too low for " +
                                                std::string(*name));
                }
                keepInSpectrum(modeInfo(mode).defaultBandwidth, mode);
                rebuild(mode, 0);
            }
        }
        else if (what == "bandwidth") {
            const double hz = numberFrom(value, "bandwidth");
            const Mode mode = receiver->settings().mode;
            const ModeInfo info = modeInfo(mode);
            const double next = hz > 0 ? hz : info.defaultBandwidth;
            stopSeek();
            if (next < info.minBandwidth || next > info.maxBandwidth) { // before retuning
                throw std::invalid_argument("Bandwidth is out of range for this mode");
            }
            // A wider channel can stick out of the spectrum; the narrower of the two
            // always fits, so the receiver never sees an impossible combination.
            const double old = receiver->settings().bandwidth;
            if (next < old) { receiver->setBandwidth(next); }
            keepInSpectrum(next, mode);
            receiver->setStationOffset(stationHz - centerHz);
            receiver->setBandwidth(next);
        }
        else if (what == "squelch") {
            if (value.is_null()) { squelch.reset(); }
            else {
                const double db = numberFrom(value, "squelch");
                if (!(db >= -150 && db <= 0)) {
                    throw std::invalid_argument("squelch must be -150 to 0 dB, or null");
                }
                squelch = static_cast<float>(db);
            }
            receiver->setSquelch(squelch);
        }
        else if (what == "spectrum") {
            if (!value.is_boolean()) { throw std::invalid_argument("spectrum needs true or false"); }
            spectrumOn = value.get<bool>();
            spectrum->clear();
        }
        else if (what == "view") {
            if (value.is_null()) { view.reset(); }
            else {
                if (!value.is_array() || value.size() != 2) {
                    throw std::invalid_argument("view needs [lowest, highest] in Hz, or null");
                }
                const double low = numberFrom(value[0], "view"), high = numberFrom(value[1], "view");
                if (!(std::abs(low) <= MAX_VIEW_HZ && std::abs(high) <= MAX_VIEW_HZ &&
                      high - low >= SpectrumView::MIN_WIDTH)) {
                    throw std::invalid_argument("view must be at least 10 kHz wide");
                }
                view = { low, high };
            }
            aimSpectrum();
            coverView();
            receiver->setStationOffset(stationHz - centerHz);
        }
        else if (what == "seek") {
            if (!value.is_boolean()) { throw std::invalid_argument("seek needs true or false"); }
            if (value.get<bool>()) { startSeek(); }
            else { stopSeek(); }
        }
        else if (what == "control") {
            if (!message.contains("id") || !message["id"].is_string()) {
                throw std::invalid_argument("control needs an id");
            }
            double number = 0, position = 0;
            const bool hasPosition = message.contains("position");
            if (hasPosition) { position = numberFrom(message["position"], "position"); }
            else if (value.is_boolean()) { number = value.get<bool>() ? 1 : 0; }
            else { number = numberFrom(value, "control"); }
            setControl(message["id"].get<std::string>(), hasPosition ? nullptr : &number,
                       hasPosition ? &position : nullptr);
        }
        else {
            throw std::invalid_argument("Unknown command '" + what + "'");
        }
    }
    catch (const std::invalid_argument& e) {
        return e.what();
    }
    return "";
}

void Radio::setControl(const std::string& key, const double* value, const double* position) {
    const auto found = std::find_if(controls.begin(), controls.end(), [&](const Control& c) {
        return c.id == key || (!c.role.empty() && c.role == key);
    });
    if (found == controls.end()) {
        throw std::invalid_argument("This radio has no control '" + key + "'");
    }
    Control& control = *found;
    const double next = control.checked(position ? control.valueAt(*position) : *value);

    // A gain is greyed out because the AGC drives it; anything else because the
    // radio is running, so it is stopped for the change.
    const bool gain = control.role == "rf_gain" || control.role == "if_gain";
    if (!control.enabled && gain) {
        throw std::invalid_argument(control.name + " is set by the AGC: turn the AGC off first");
    }
    if (next == control.value) { return; }
    const bool restart = !control.enabled;
    if (restart || control.role == "source") { stopSeek(); }
    const std::vector<uint8_t> action = controlAction(control, next);
    const double before = control.value;
    control.value = next; // until the new widget list arrives

    if (control.role == "source" && !previousSource) { previousSource = before; }
    if (restart) { sdr.stop(); }
    sdr.sendControlAction(action);
    expectControls();
    if (restart) {
        if (control.role == "source") { tuneRadio(centerHz); } // new to this SDR
        sdr.start();
        askForControls(); // greyed-out states depend on the radio running
    }
}

std::string Radio::giveUpSource() {
    if (!previousSource) { return ""; }
    const double previous = *previousSource;
    previousSource.reset();
    const auto source = std::find_if(controls.begin(), controls.end(),
                                     [](const Control& c) { return c.role == "source"; });
    if (source == controls.end() || previous < 0 || previous >= source->options.size()) { return ""; }
    const std::string silent = source->options[static_cast<size_t>(source->value)];
    setControl("source", &previous, nullptr);
    previousSource.reset(); // if that one is silent too, there is nowhere to go
    changed = true;
    return "No signal from " + silent + ": is it plugged in? Back to " +
           source->options[static_cast<size_t>(previous)];
}

void Radio::sampleRateChanged(double rate) {
    if (rate == sampleRate) { return; }
    if (rate < modeInfo(Mode::AM).ifSampleRate) { // e.g. a source that is not set up
        std::fprintf(stderr, "Warning: ignoring a sample rate of %.0f\n", rate);
        return;
    }
    sampleRate = rate;
    changed = true;
    spectrum = std::make_unique<SpectrumView>(config.fftSize, sampleRate, config.fps);
    settling = 0;
    aimSpectrum();
    if (seeker) {
        seeker.reset();
        stationHz = seekFromHz;
    }
    // A narrower spectrum may not hold a wide FM channel, or FM at all.
    Mode mode = receiver->settings().mode;
    double bandwidth = receiver->settings().bandwidth;
    if (mode == Mode::FM && rate < modeInfo(mode).ifSampleRate) {
        mode = Mode::AM;
        bandwidth = modeInfo(mode).defaultBandwidth;
    }
    else if (bandwidth > 2 * USABLE_SPAN * rate) {
        bandwidth = modeInfo(mode).defaultBandwidth;
    }
    keepInSpectrum(bandwidth, mode);
    coverView();
    rebuild(mode, bandwidth);
}

void Radio::widgetListReceived(const uint8_t* data, size_t size) {
    if (listsExpected > 0) { listsExpected--; }
    try {
        controls = parseControls(data, size);
        changed = true;
    }
    catch (const std::runtime_error& e) {
        std::fprintf(stderr, "Warning: %s from SDR++ Server\n", e.what());
    }
}

void Radio::process(const dsp::complex_t* iq, size_t count, std::vector<float>& audio) {
    if (previousSource && !waiting()) { previousSource.reset(); } // the new SDR works
    if (seeker) {
        const Seeker::State state = seeker->process(iq, count);
        if (state == Seeker::State::MOVED) { followSeeker(); }
        else if (state == Seeker::State::FOUND) {
            const double hz = seeker->at();
            seeker.reset();
            land(hz);
            foundHz = hz;
        }
        silence(count, audio);
        return;
    }
    const size_t skipped = std::min(count, landing);
    landing -= skipped;
    silence(skipped, audio);
    receiver->process(iq + skipped, count - skipped, audio);
}

// The app and a recording expect sound without a break.
void Radio::silence(size_t count, std::vector<float>& audio) {
    if (count == 0) { return; }
    silent += count * Receiver::AUDIO_RATE / sampleRate;
    const size_t whole = static_cast<size_t>(silent);
    silent -= static_cast<double>(whole);
    audio.insert(audio.end(), whole, 0.0f);
}

void Radio::appConnected() {
    stopSeek();
    spectrumOn = true;
    view.reset();
    aimSpectrum();
    acknowledged = 0;
    queued.clear();
    askForControls(); // show the radio's settings as they are now
}

bool Radio::takeChanged() {
    if (waiting()) { return false; } // report once SDR++ Server has answered
    const bool was = changed;
    changed = false;
    return was;
}

bool Radio::takeRdsChanged() {
    if (receiver->rds() == rdsReported) { return false; }
    rdsReported = receiver->rds();
    return true;
}

void Radio::findSignals() {
    const SignalFinder::Report r =
        finder.find(receiver->settings().mode, spectrum->lowHz(), spectrum->highHz());
    signalsJson = json({ { "noise_db", r.noiseDb }, { "top_db", r.topDb }, { "hz", r.hz } }).dump();
    signalsNew = true;
}

bool Radio::takeSignals() {
    const bool was = signalsNew;
    signalsNew = false;
    return was;
}

std::string Radio::rds() const {
    const RdsInfo& r = receiver->rds();
    if (r.pi < 0) { return "null"; }
    char pi[8];
    std::snprintf(pi, sizeof(pi), "%04X", static_cast<unsigned>(r.pi) & 0xFFFF);
    return json({ { "pi", pi }, { "name", r.name }, { "text", r.text },
                  { "type", std::max(r.type, 0) }, { "type_name", rdsTypeName(r.type) },
                  { "tp", r.tp }, { "ta", r.ta }, { "time", r.time } }).dump();
}

std::string Radio::status() const {
    const ReceiverSettings& s = receiver->settings();
    const ModeInfo info = modeInfo(s.mode);

    json list = json::array();
    for (const Control& c : controls) {
        json j = { { "id", c.id }, { "role", c.role }, { "name", c.name },
                   { "enabled", c.enabled } };
        if (c.type == Control::Type::TOGGLE) {
            j["type"] = "toggle";
            j["value"] = c.value != 0;
        }
        else if (c.type == Control::Type::CHOICE) {
            j["type"] = "choice";
            j["value"] = c.value;
            j["options"] = c.options;
        }
        else {
            j["type"] = "slider";
            j["value"] = c.value;
            j["min"] = c.min;
            j["max"] = c.max;
            j["step"] = c.step;
        }
        list.push_back(std::move(j));
    }

    const json out = {
        { "protocol", stream::VERSION },
        { "ack", acknowledged },
        { "audio_rate", static_cast<int>(Receiver::AUDIO_RATE) },
        { "station_hz", stationHz },
        { "center_hz", centerHz },
        { "span_hz", sampleRate },
        { "mode", MODE_NAMES[static_cast<int>(s.mode)] },
        { "bandwidth_hz", s.bandwidth },
        { "bandwidth_min_hz", info.minBandwidth },
        { "bandwidth_max_hz", info.maxBandwidth },
        { "squelch_db", squelch ? json(*squelch) : json(nullptr) },
        { "spectrum", spectrumOn },
        { "view_hz", view ? json::array({ view->first, view->second }) : json(nullptr) },
        { "seeking", seeker != nullptr },
        { "found_hz", foundHz ? json(*foundHz) : json(nullptr) },
        { "fft_size", config.fftSize },
        { "db_min", Spectrum::DB_MIN },
        { "db_max", Spectrum::DB_MAX },
        { "controls", list },
    };
    // Device names come from drivers and may not be valid UTF-8.
    return out.dump(-1, ' ', false, json::error_handler_t::replace);
}

} // namespace vrsdr
