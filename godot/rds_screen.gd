class_name VRsdrRdsScreen
extends Node3D
## The RDS decoder's front: a power switch, a brightness knob, three lamps, and what the
## station says, as long as the data cable is plugged into a receiver.

@export var item: VRsdrPortable
@export var cable: VRsdrDataCable
@export var lever: Node3D                  # tilts around its x axis
@export var area: XRToolsInteractableAreaButton  # pushed with a fingertip...
@export var grip: XRToolsInteractableHandle      # ...or gripped
@export var knob: XRToolsInteractableHinge       # brightness
@export var screen: Node3D
@export var station_name: Label3D
@export var programme_type: Label3D
@export var radio_text: Label3D
@export var code: Label3D
@export var clock: Label3D
@export var rds_lamp: Node3D
@export var tp_lamp: Node3D
@export var ta_lamp: Node3D
@export var click: AudioStreamPlayer3D
@export var lever_angle := 22.0
@export var name_width := 0.245            # metres; a wide name is written smaller

var on := false

var _radio: VRsdrClient  # of the receiver at the other end of the cable
var _online := false
var _colors := {}
var _name_size := 0


func _ready() -> void:
	_name_size = station_name.font_size
	for label: Label3D in [station_name, programme_type, radio_text, code, clock]:
		_colors[label] = label.modulate
	area.button_pressed.connect(func(_button: Variant) -> void:
		if not grip.is_picked_up() and not item.is_picked_up() and knob.grabbed_handles.is_empty():
			_toggle())
	grip.picked_up.connect(func(_by: Variant) -> void:
		if not area.pressed:  # a fingertip has just done it
			_toggle())
	for handle: XRToolsInteractableHandle in knob.find_children("*", "XRToolsInteractableHandle", true, false):
		# As a child of the knob it turns, a held handle would be dragged along.
		handle.picked_up.connect(func(_by: Variant) -> void: handle.top_level = true)
		handle.dropped.connect(func(_by: Variant) -> void: handle.top_level = false)
	knob.hinge_moved.connect(func(_angle: float) -> void: _show_brightness())
	cable.plugged.connect(_on_plugged)
	cable.unplugged.connect(_on_unplugged)
	_show_brightness()
	_show()


func _toggle() -> void:
	on = not on
	if click:
		click.play()
	_show()


func _on_plugged(socket: Node3D) -> void:
	var node: Node = socket
	while node and not node is VRsdrPortable:
		node = node.get_parent()
	_radio = (node as VRsdrPortable).radio if node else null
	if _radio:
		_online = _radio.is_online()
		_radio.rds_changed.connect(_on_rds)
		_radio.status_changed.connect(_on_status)
		_radio.disconnected.connect(_on_disconnected)
	_show()


func _on_unplugged() -> void:
	if _radio:
		_radio.rds_changed.disconnect(_on_rds)
		_radio.status_changed.disconnect(_on_status)
		_radio.disconnected.disconnect(_on_disconnected)
	_radio = null
	_show()


func _on_rds(_rds: Dictionary) -> void:
	_show()


func _on_status(_status: Dictionary) -> void:
	_online = true
	_show()


func _on_disconnected() -> void:
	_online = false
	_show()


func _show() -> void:
	lever.rotation_degrees.x = -lever_angle if on else lever_angle
	screen.visible = on
	var rds := _radio.rds if _radio and _online else {}
	rds_lamp.visible = on and not rds.is_empty()
	tp_lamp.visible = on and rds.get("tp", false)
	ta_lamp.visible = on and rds.get("ta", false)
	if not on:
		return
	var title: String = rds.get("name", "")
	var text: String = rds.get("text", "")
	if not _radio:
		title = "NO CABLE"
		text = "Put me down beside the receiver"
	elif not _online:
		title = "NO SIGNAL"
		text = "The receiver is off"
	elif rds.is_empty():
		title = "NO RDS"
		text = "Nothing yet. If the sound is noisy, turn up RF GAIN" if _radio.status.get("mode") == "fm" \
				else "Only FM stations send RDS"
	elif title.is_empty():
		title = "..."
	var time: String = rds.get("time", "")  # 2026-12-30T23:05+01:00
	_write(code, "PI " + rds.get("pi", "----"))
	_write(clock, time.substr(11, 5) if time else "--:--")
	_write(programme_type, rds.get("type_name", ""))
	_write(radio_text, text)
	if station_name.text != title:
		var font := station_name.font if station_name.font else ThemeDB.fallback_font
		var width := font.get_string_size(title, HORIZONTAL_ALIGNMENT_LEFT, -1, _name_size).x \
				* station_name.pixel_size
		station_name.font_size = roundi(_name_size * minf(1.0, name_width / width))
		station_name.text = title


func _write(label: Label3D, text: String) -> void:
	if label.text != text:  # a new text is drawn from scratch
		label.text = text


func _show_brightness() -> void:
	var turn := inverse_lerp(knob.hinge_limit_min, knob.hinge_limit_max, knob.hinge_position)
	var light := snappedf(lerpf(0.15, 1.0, turn), 0.05)
	for label: Label3D in _colors:
		var color: Color = _colors[label] * light
		color.a = 1.0
		if label.modulate != color:
			label.modulate = color
