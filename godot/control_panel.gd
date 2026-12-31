class_name VRsdrPanel
extends Node3D
## Wires Godot XR Tools controls to a VRsdrClient. Put this on the control panel's
## root node and assign the nodes in the inspector; anything left empty is ignored.

@export var radio: VRsdrClient
@export var tuning_knob: XRToolsInteractableHinge
@export var fine_tuning_knob: XRToolsInteractableHinge
@export var rf_gain_knob: XRToolsInteractableHinge
@export var if_gain_knob: XRToolsInteractableHinge
@export var squelch_knob: XRToolsInteractableHinge
@export var agc_button: XRToolsInteractableAreaButton
@export var mode_button: XRToolsInteractableAreaButton
@export var power_switch: VRsdrSwitch  # connects to the server, or disconnects
@export var amp_switch: VRsdrSwitch
@export var agc_lamp: Node3D           # visible while the AGC is on
@export var agc_label: Label3D         # dimmed when the radio has no such control
@export var amp_label: Label3D
@export var screen: Node3D             # hidden while the power is off
@export var display: Label3D  # settings, and whatever has no display of its own below
@export var frequency_display: Label3D
@export var mode_display: Label3D
@export var level_display: Label3D
@export var level_bar: Node3D  # stretched along x, from 0 to its full size

@export var source_knob: XRToolsInteractableHinge  # clicks from one SDR to the next
@export var source_names: Array[String] = ["HackRF", "SDRplay"]  # as SDR++ calls them
@export var source_labels: Array[String] = ["HackRF", "RSP1"]    # as you call them
@export var source_step := 90.0       # degrees from one to the next
@export var source_label: Label3D     # the SDR in use
@export var click: AudioStreamPlayer3D

@export var hz_per_degree := 50.0       # tuning knob, in AM
@export var hz_per_degree_ssb := 20.0   # in USB and LSB, which need a finer touch
@export var hz_per_degree_fm := 4000.0  # in FM, where stations are far apart
@export var fine_ratio := 10.0  # the fine knob is this many times slower
@export var squelch_min_db := -110.0  # just past "off", the knob's left end
@export var squelch_max_db := -20.0
@export var bar_min_db := -100.0  # an empty level bar
@export var bar_max_db := 0.0     # a full one

const MODES: Array[String] = ["am", "usb", "lsb", "fm"]
const FM_MIN_SPAN_HZ := 250000.0  # the server refuses FM below this sample rate

var carried := false  # buttons are ignored meanwhile

var _angles := {}    # tuning knob -> the angle already used
var _level_db := -200.0
var _online := false
var _source_waiting := false  # chosen while the power was off
var _message := ""            # shown for a moment instead of the settings


func _ready() -> void:
	if not radio:
		push_error("Control panel: assign the VRsdrClient to 'radio' in the inspector")
		return
	if source_knob:  # before _on_released is connected, which moves the knobs back
		source_knob.hinge_limit_min = 0.0
		source_knob.hinge_limit_max = source_step * (source_names.size() - 1)
		source_knob.hinge_steps = source_step
		source_knob.hinge_moved.connect(_on_source_click)
		source_knob.released.connect(_on_source_released)
		radio.command_refused.connect(_on_refused)
	for knob in _knobs():
		if knob:
			_steady(knob)
			knob.released.connect(_on_released)
	for knob: XRToolsInteractableHinge in [tuning_knob, fine_tuning_knob]:
		if knob:
			knob.hinge_limit_min = -1.0e7  # turns for ever
			knob.hinge_limit_max = 1.0e7
			_angles[knob] = knob.hinge_position
			knob.hinge_moved.connect(_on_tuning.bind(knob))
	if rf_gain_knob:
		rf_gain_knob.hinge_moved.connect(_on_gain.bind("rf_gain", rf_gain_knob))
	if if_gain_knob:
		if_gain_knob.hinge_moved.connect(_on_gain.bind("if_gain", if_gain_knob))
	if squelch_knob:
		squelch_knob.hinge_moved.connect(_on_squelch)
	if agc_button:
		agc_button.button_pressed.connect(_on_agc_pressed)
	if mode_button:
		mode_button.button_pressed.connect(_on_mode_pressed)
	for switch: VRsdrSwitch in [power_switch, amp_switch]:
		if switch:
			_steady(switch.cover)
			switch.is_blocked = _is_knob_held
	if power_switch:
		power_switch.set_on(radio.open_on_ready)
		power_switch.toggled.connect(_on_power)
		radio.connected.connect(power_switch.set_on.bind(true))  # opened by another script
	if amp_switch:
		amp_switch.toggled.connect(_on_amp)
	radio.status_changed.connect(_on_status)
	radio.level_changed.connect(_on_level)
	radio.disconnected.connect(_on_disconnected)
	_show()


func _knobs() -> Array[XRToolsInteractableHinge]:
	return [tuning_knob, fine_tuning_knob, rf_gain_knob, if_gain_knob, squelch_knob, source_knob]


# A held handle is a child of the knob it turns, so the knob drags it along and
# would creep on by itself in a perfectly still hand. Detach it while it is held.
func _steady(knob: XRToolsInteractableHinge) -> void:
	for node: Node in knob.find_children("*", "XRToolsInteractableHandle", true, false):
		var handle := node as XRToolsInteractableHandle
		handle.picked_up.connect(func(_by: Variant) -> void: handle.top_level = true)
		handle.dropped.connect(func(_by: Variant) -> void: handle.top_level = false)


func _on_tuning(angle: float, knob: XRToolsInteractableHinge) -> void:
	var degrees := roundi(angle - _angles[knob])  # the remainder is kept
	if degrees == 0:
		return
	_angles[knob] += degrees
	var step := hz_per_degree
	match radio.status.get("mode"):
		"fm": step = hz_per_degree_fm
		"usb", "lsb": step = hz_per_degree_ssb
	if knob == fine_tuning_knob:
		step /= fine_ratio
	if _online:
		radio.tune_by(degrees * step)


func _on_gain(_angle: float, control: String, knob: XRToolsInteractableHinge) -> void:
	if _online:
		radio.set_control_position(control, _turn_of(knob))


func _on_squelch(_angle: float) -> void:
	var turn := _turn_of(squelch_knob)
	if _online:
		radio.set_squelch(null if turn < 0.02 else lerpf(squelch_min_db, squelch_max_db, turn))


func _on_source_click(_angle: float) -> void:
	if click:
		click.play()
	for handle: XRToolsInteractableHandle in source_knob.grabbed_handles:
		var controller := handle.get_picked_up_by_controller()
		if controller:
			controller.trigger_haptic_pulse("haptic", 0.0, 0.6, 0.03, 0.0)


# Only when let go: changing SDR stops the sound for a moment.
func _on_source_released(_knob: Variant) -> void:
	if not _online:
		_source_waiting = true
		return
	var chosen := _source_index()
	var control := radio.get_control("source")
	if control.is_empty():
		_tell("This vrsdr-server cannot choose")
		return
	var option: int = control.options.find(source_names[chosen])
	if option < 0:
		_tell("%s is not in SDR++" % source_labels[chosen])
	elif option != int(control.value):
		radio.set_control("source", option)


func _source_index() -> int:
	return roundi(source_knob.hinge_position / source_step)


# The server has already gone back to the SDR before; the next status turns the knob.
func _on_refused(reason: String) -> void:
	if reason.begins_with("No signal from"):
		_tell("%s does not answer" % source_labels[_source_index()])


func _show_source() -> void:
	var control := radio.get_control("source")
	if control.is_empty():
		return
	var option: String = control.options[int(control.value)]
	var index := source_names.find(option)
	if index >= 0 and source_knob and source_knob.grabbed_handles.is_empty():
		source_knob.hinge_position = index * source_step
	if source_label:
		_write(source_label, source_labels[index] if index >= 0 else option)


func _tell(message: String) -> void:
	_message = message
	_show()
	await get_tree().create_timer(6.0).timeout
	if _message == message:
		_message = ""
		_show()


# The fingers of a hand that turns a knob brush over the buttons nearby.
func _is_knob_held() -> bool:
	if carried:
		return true
	for knob in _knobs():
		if knob and not knob.grabbed_handles.is_empty():
			return true
	for switch: VRsdrSwitch in [power_switch, amp_switch]:
		if switch and not switch.cover.grabbed_handles.is_empty():
			return true
	return false


func _on_power(on: bool) -> void:
	if on:
		radio.open()
	else:
		radio.close()
	_show()


func _on_amp(on: bool) -> void:
	if _online and not radio.get_control("amp").is_empty():
		radio.set_control("amp", on)
	else:
		amp_switch.set_on(false)  # this radio has none, or the power is off


func _on_agc_pressed(_button: Variant) -> void:
	if _is_knob_held() or not _online:
		return
	radio.set_control("agc", radio.get_control_position("agc") < 0.5)


func _on_mode_pressed(_button: Variant) -> void:
	if _is_knob_held() or not _online:
		return
	var next := (MODES.find(radio.status.get("mode", "am")) + 1) % MODES.size()
	if MODES[next] == "fm" and radio.status.get("span_hz", 0.0) < FM_MIN_SPAN_HZ:
		next = (next + 1) % MODES.size()  # it would be refused, and the button stuck
	radio.set_mode(MODES[next])


# A knob is left alone while held, so catch up once it is let go.
func _on_released(_knob: Variant) -> void:
	if _online:
		_on_status(radio.status)


# Turn the knobs to where the radio really is, e.g. after a refused change.
func _on_status(status: Dictionary) -> void:
	_online = true
	if _source_waiting:
		_source_waiting = false
		_on_source_released(source_knob)
	_show()
	if not radio.is_up_to_date():
		return  # a change is still on its way
	for entry: Array in [[rf_gain_knob, "rf_gain"], [if_gain_knob, "if_gain"]]:
		if not radio.get_control(entry[1]).is_empty():
			_turn_to(entry[0], radio.get_control_position(entry[1]))
	_show_source()
	var db: Variant = status.squelch_db
	if amp_switch:
		amp_switch.set_on(radio.get_control_position("amp") > 0.5)
	_turn_to(squelch_knob, 0.0 if db == null else inverse_lerp(squelch_min_db, squelch_max_db, db))


func _on_level(level_db: float, _squelch_open: bool) -> void:
	_level_db = level_db
	_show()


func _on_disconnected() -> void:
	_online = false
	_show()


func _show() -> void:
	var status := radio.status
	var frequency := "---.---.--"
	var mode := ""
	var level := ""
	var settings := "No connection"
	if _online:
		var hz := roundi(status.station_hz)
		@warning_ignore("integer_division")
		frequency = "%d.%03d.%02d" % [hz / 1000000, hz / 1000 % 1000, hz / 10 % 100]
		mode = status.mode.to_upper()
		level = "%.0f dB" % _level_db
		var db: Variant = status.squelch_db
		settings = "RF %s   IF %s   AGC %s   SQ %s" % [
			_value_of("rf_gain"), _value_of("if_gain"), _value_of("agc"),
			"off" if db == null else "%.0f" % db]
	if _message:
		settings = _message
	var rest: Array[String] = []  # for the general display
	for entry: Array in [[frequency_display, frequency], [mode_display, mode], [level_display, level]]:
		if entry[0]:
			_write(entry[0], entry[1])
		elif _online:
			rest.append(entry[1])
	if display:
		_write(display, settings if rest.is_empty() else "   ".join(rest) + "\n" + settings)
	if screen:
		screen.visible = _online or not power_switch or power_switch.on
	if agc_lamp:
		agc_lamp.visible = _online and radio.get_control_position("agc") > 0.5
	_dim(agc_label, "agc")
	_dim(amp_label, "amp")
	if level_bar:
		var share := inverse_lerp(bar_min_db, bar_max_db, _level_db) if _online else 0.0
		level_bar.scale.x = clampf(share, 0.001, 1.0)  # 0 would make the transform invalid


# A new text is drawn from scratch: only when needed.
func _write(label: Label3D, text: String) -> void:
	if label.text != text:
		label.text = text


func _dim(label: Label3D, role: String) -> void:
	if label:
		var missing := _online and radio.get_control(role).is_empty()
		label.modulate.a = 0.25 if missing else 1.0


# A radio control for the display, "-" when this radio does not have it.
func _value_of(role: String) -> String:
	var control := radio.get_control(role)
	if control.is_empty():
		return "-"
	if control.type == "toggle":
		return "on" if control.value else "off"
	return "%.0f" % control.value


# How far a knob is turned, 0 (left end) to 1 (right end).
func _turn_of(knob: XRToolsInteractableHinge) -> float:
	return inverse_lerp(knob.hinge_limit_min, knob.hinge_limit_max, knob.hinge_position)


func _turn_to(knob: XRToolsInteractableHinge, turn: float) -> void:
	if knob and knob.grabbed_handles.is_empty():  # never fight the user's hand
		knob.hinge_position = lerpf(knob.hinge_limit_min, knob.hinge_limit_max, turn)
