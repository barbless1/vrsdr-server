extends Node3D
## Wires Godot XR Tools controls to a VRsdrClient. Put this on the control panel's
## root node and assign the nodes in the inspector; anything left empty is ignored.

@export var radio: VRsdrClient
@export var tuning_knob: XRToolsInteractableHinge
@export var rf_gain_knob: XRToolsInteractableHinge
@export var if_gain_knob: XRToolsInteractableHinge
@export var squelch_knob: XRToolsInteractableHinge
@export var agc_button: XRToolsInteractableAreaButton
@export var mode_button: XRToolsInteractableAreaButton

@export var hz_per_degree := 100.0       # tuning knob
@export var hz_per_degree_fm := 10000.0  # the same in FM, where stations are far apart
@export var squelch_min_db := -110.0  # just past "off", the knob's left end
@export var squelch_max_db := -20.0

const MODES: Array[String] = ["am", "usb", "lsb", "fm"]
const FM_MIN_SPAN_HZ := 250000.0  # the server refuses FM below this sample rate

var _tuning_angle := 0.0


func _ready() -> void:
	if not radio:
		push_error("Control panel: assign the VRsdrClient to 'radio' in the inspector")
		return
	for knob: XRToolsInteractableHinge in [tuning_knob, rf_gain_knob, if_gain_knob, squelch_knob]:
		if knob:
			_steady(knob)
			knob.released.connect(_on_released)
	if tuning_knob:
		tuning_knob.hinge_limit_min = -1.0e7  # turns for ever
		tuning_knob.hinge_limit_max = 1.0e7
		_tuning_angle = tuning_knob.hinge_position
		tuning_knob.hinge_moved.connect(_on_tuning)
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
	radio.status_changed.connect(_on_status)


# A held handle is a child of the knob it turns, so the knob drags it along and
# would creep on by itself in a perfectly still hand. Detach it while it is held.
func _steady(knob: XRToolsInteractableHinge) -> void:
	for node: Node in knob.find_children("*", "XRToolsInteractableHandle", true, false):
		var handle := node as XRToolsInteractableHandle
		handle.picked_up.connect(func(_by: Variant) -> void: handle.top_level = true)
		handle.dropped.connect(func(_by: Variant) -> void: handle.top_level = false)


func _on_tuning(angle: float) -> void:
	var degrees := roundi(angle - _tuning_angle)  # the remainder is kept
	if degrees != 0:
		var step := hz_per_degree_fm if radio.status.get("mode") == "fm" else hz_per_degree
		radio.tune_by(degrees * step)
		_tuning_angle += degrees


func _on_gain(_angle: float, control: String, knob: XRToolsInteractableHinge) -> void:
	radio.set_control_position(control, _turn_of(knob))


func _on_squelch(_angle: float) -> void:
	var turn := _turn_of(squelch_knob)
	radio.set_squelch(null if turn < 0.02 else lerpf(squelch_min_db, squelch_max_db, turn))


func _on_agc_pressed(_button: Variant) -> void:
	radio.set_control("agc", radio.get_control_position("agc") < 0.5)


func _on_mode_pressed(_button: Variant) -> void:
	var next := (MODES.find(radio.status.get("mode", "am")) + 1) % MODES.size()
	if MODES[next] == "fm" and radio.status.get("span_hz", 0.0) < FM_MIN_SPAN_HZ:
		next = (next + 1) % MODES.size()  # it would be refused, and the button stuck
	radio.set_mode(MODES[next])


# A knob is left alone while held, so catch up once it is let go.
func _on_released(_knob: Variant) -> void:
	if not radio.status.is_empty():
		_on_status(radio.status)


# Turn the knobs to where the radio really is, e.g. after a refused change.
func _on_status(status: Dictionary) -> void:
	if not radio.is_up_to_date():
		return  # a change is still on its way
	for entry: Array in [[rf_gain_knob, "rf_gain"], [if_gain_knob, "if_gain"]]:
		if not radio.get_control(entry[1]).is_empty():
			_turn_to(entry[0], radio.get_control_position(entry[1]))
	var db: Variant = status.squelch_db
	_turn_to(squelch_knob, 0.0 if db == null else inverse_lerp(squelch_min_db, squelch_max_db, db))


# How far a knob is turned, 0 (left end) to 1 (right end).
func _turn_of(knob: XRToolsInteractableHinge) -> float:
	return inverse_lerp(knob.hinge_limit_min, knob.hinge_limit_max, knob.hinge_position)


func _turn_to(knob: XRToolsInteractableHinge, turn: float) -> void:
	if knob and knob.grabbed_handles.is_empty():  # never fight the user's hand
		knob.hinge_position = lerpf(knob.hinge_limit_min, knob.hinge_limit_max, turn)
