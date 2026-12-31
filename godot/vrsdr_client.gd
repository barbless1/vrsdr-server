class_name VRsdrClient
extends Node
## Two-way link to vrsdr-server (protocol version 4): receives audio, spectrum,
## signal level and the current settings, and sends changes.
##
## Add a Node with this script, set host, and assign speaker to an
## AudioStreamPlayer or AudioStreamPlayer3D. Android exports need the Internet
## permission.

signal connected
signal disconnected
## Every setting and radio control. Emitted on connect and after any change.
signal status_changed(status: Dictionary)
## Channel level in dB (0 is full scale), about 10 times a second.
signal level_changed(level_db: float, squelch_open: bool)
## A change was refused, for example a gain while the AGC is on.
signal command_refused(reason: String)
## 16-bit mono PCM at status.audio_rate, as received (for a tape recorder).
signal audio_received(pcm: PackedByteArray)
## What the FM station says about itself, empty when nothing is received: pi, name, text,
## type, type_name, tp, ta, time.
signal rds_changed(rds: Dictionary)
## One byte per bin, lowest frequency first: 0 is db_min, 255 is db_max.
signal spectrum_received(row: PackedByteArray)
## The same for the sound, from 0 Hz to top_hz, 20 times a second.
signal audio_spectrum_received(row: PackedByteArray, top_hz: float)

const VERSION := 4
const MSG_STATUS := 1
const MSG_AUDIO := 2
const MSG_SPECTRUM := 3
const MSG_LEVEL := 4
const MSG_ERROR := 5
const MSG_RDS := 6
const MSG_AUDIO_SPECTRUM := 7
const MSG_COMMAND := 1
const MAX_MESSAGE := 1 << 20
const SEND_INTERVAL := 0.05      # knobs move every frame: send 20 times a second
const RETRY_SECONDS := 2.0
const SILENCE_SECONDS := 6.0     # the server never pauses this long: the link is dead
const BUFFER_SECONDS := 0.4      # size of Godot's audio buffer
const CUSHION_SECONDS := 0.1     # audio collected before playback starts again
const MAX_DELAY_SECONDS := 0.3   # further behind than this, audio is skipped

@export var host := "127.0.0.1"
@export var port := 5260
@export var speaker: Node
@export var open_on_ready := true

## The last status received, empty before the first one.
var status := {}
## The last RDS information, empty when there is none.
var rds := {}

var _tcp := StreamPeerTCP.new()
var _rx := PackedByteArray()
var _queue := PackedVector2Array()
var _playback: AudioStreamGeneratorPlayback
var _playback_rate := 0
var _capacity := 0  # frames Godot's audio buffer holds when empty
var _wanted := false
var _online := false
var _filling := true
var _skips := 0
var _retry_in := 0.0
var _silence := 0.0     # seconds since the last data
var _pending := {}      # setting -> command waiting to be sent
var _send_wait := 0.0
var _sequence := 0      # number of the last command sent
var _frequency := 0.0   # where tuning steps add up


func _ready() -> void:
	if open_on_ready:
		open()


## Connects, and keeps reconnecting until close() is called.
func open() -> void:
	_wanted = true
	_drop()
	_tcp.connect_to_host(host, port)
	_retry_in = RETRY_SECONDS


func close() -> void:
	_wanted = false
	_drop()


# --- Settings. Changes made while disconnected are ignored. ---

## Station frequency in Hz (the carrier for USB and LSB).
func set_frequency(hz: float) -> void:
	_frequency = hz
	_send("frequency", {"set": "frequency", "value": hz})


## Moves the frequency by a step, for a tuning knob.
func tune_by(delta_hz: float) -> void:
	if _frequency > 0.0:
		set_frequency(_frequency + delta_hz)


## "am", "usb", "lsb" or "fm" (broadcast, mono).
func set_mode(mode: String) -> void:
	_send("mode", {"set": "mode", "value": mode})


## Channel width in Hz, 0 for the mode's default.
func set_bandwidth(hz: float) -> void:
	_send("bandwidth", {"set": "bandwidth", "value": hz})


## Threshold in dB (-150 to 0), or null to switch the squelch off.
func set_squelch(threshold_db: Variant) -> void:
	_send("squelch", {"set": "squelch", "value": threshold_db})


## Stops the spectrum rows while the big screen is off.
func set_spectrum_enabled(enabled: bool) -> void:
	_send("spectrum", {"set": "spectrum", "value": enabled})


## A radio control by role ("rf_gain", "if_gain", "agc", "sample_rate"...) or id:
## a number for sliders, an option index for choices, true/false for toggles.
func set_control(key: String, value: Variant) -> void:
	_send("control " + key, {"set": "control", "id": key, "value": value})


## The same from a knob position, 0 (left end) to 1 (right end).
func set_control_position(key: String, knob: float) -> void:
	_send("control " + key, {"set": "control", "id": key, "position": clampf(knob, 0.0, 1.0)})


## The control with this role or id as last reported, or an empty Dictionary.
func get_control(key: String) -> Dictionary:
	for control: Dictionary in status.get("controls", []):
		if control.id == key or control.role == key:
			return control
	return {}


## Where the knob for a control should stand, 0 to 1.
func get_control_position(key: String) -> float:
	var control := get_control(key)
	if control.is_empty():
		return 0.0
	match control.type:
		"toggle":
			return 1.0 if control.value else 0.0
		"choice":
			return control.value / maxf(1.0, control.options.size() - 1)
	if is_equal_approx(control.min, control.max):
		return 0.0
	return inverse_lerp(control.min, control.max, control.value)


## True while the server is connected.
func is_online() -> bool:
	return _online


## True when the server has answered every change: safe to move knobs to match.
func is_up_to_date() -> bool:
	return _pending.is_empty() and int(status.get("ack", 0)) >= _sequence


func _send(key: String, command: Dictionary) -> void:
	if not _online:
		return
	_pending.erase(key)  # only the latest value, in the order last touched
	_pending[key] = command


func _flush(delta: float) -> void:
	_send_wait -= delta
	if _pending.is_empty() or _send_wait > 0.0:
		return
	for command: Dictionary in _pending.values():
		_sequence += 1
		command.seq = _sequence
		var body := JSON.stringify(command).to_utf8_buffer()
		var header := PackedByteArray()
		header.resize(8)
		header.encode_u32(0, MSG_COMMAND)
		header.encode_u32(4, body.size())
		if _tcp.put_data(header + body) != OK:
			_drop()
			return
	_pending.clear()
	_send_wait = SEND_INTERVAL


func _exit_tree() -> void:
	close()
	if is_instance_valid(speaker) and _playback != null:
		speaker.stop()
	_playback = null


func _drop() -> void:
	_tcp.disconnect_from_host()
	_rx.clear()
	_queue.clear()
	_pending.clear()
	_sequence = 0
	_filling = true
	if _online:
		_online = false
		if not rds.is_empty():
			rds = {}
			rds_changed.emit(rds)
		disconnected.emit()


func _process(delta: float) -> void:
	_tcp.poll()
	var state := _tcp.get_status()
	if state == StreamPeerTCP.STATUS_CONNECTED:
		if not _online:
			_online = true
			_silence = 0.0
			connected.emit()
		_silence = 0.0 if _tcp.get_available_bytes() > 0 else _silence + delta
		_receive()
		if _silence > SILENCE_SECONDS:
			_drop()  # e.g. the laptop lost its Wi-Fi: TCP alone would wait for ever
			_retry_in = 0.0
		if _online:
			_flush(delta)
	elif state != StreamPeerTCP.STATUS_CONNECTING:
		if _online:
			_drop()
		_retry_in -= delta
		if _wanted and _retry_in <= 0.0:
			open()
	_feed_speaker()


func _receive() -> void:
	var available := _tcp.get_available_bytes()
	if available > 0:
		var result := _tcp.get_data(available)
		if result[0] != OK:
			_drop()
			return
		_rx.append_array(result[1])

	var at := 0
	while _rx.size() - at >= 8:
		var type := _rx.decode_u32(at)
		var length := _rx.decode_u32(at + 4)
		if length > MAX_MESSAGE:
			push_error("VRsdr: %s:%d is not a vrsdr-server" % [host, port])
			close()
			return
		if _rx.size() - at - 8 < length:
			break
		var payload := _rx.slice(at + 8, at + 8 + length)
		at += 8 + length
		_handle(type, payload)
		if _tcp.get_status() != StreamPeerTCP.STATUS_CONNECTED:
			return  # closed while handling the message
	if at > 0:
		_rx = _rx.slice(at)


func _handle(type: int, payload: PackedByteArray) -> void:
	match type:
		MSG_STATUS:
			var parsed: Variant = JSON.parse_string(payload.get_string_from_utf8())
			if not parsed is Dictionary or int(parsed.get("protocol", 0)) != VERSION:
				push_error("VRsdr: %s:%d needs vrsdr-server protocol %d" % [host, port, VERSION])
				close()
				return
			status = parsed
			if is_up_to_date():
				_frequency = status.station_hz
			_setup_speaker()
			status_changed.emit(status)
		MSG_AUDIO:
			audio_received.emit(payload)
			_queue_audio(payload)
		MSG_SPECTRUM:
			spectrum_received.emit(payload)
		MSG_AUDIO_SPECTRUM:
			if payload.size() > 4:
				audio_spectrum_received.emit(payload.slice(4), payload.decode_float(0))
		MSG_LEVEL:
			if payload.size() >= 8:
				level_changed.emit(payload.decode_float(0), payload.decode_u32(4) != 0)
		MSG_RDS:
			var received: Variant = JSON.parse_string(payload.get_string_from_utf8())
			rds = received if received is Dictionary else {}
			rds_changed.emit(rds)
		MSG_ERROR:
			var error: Variant = JSON.parse_string(payload.get_string_from_utf8())
			if error is Dictionary:
				push_warning("VRsdr: %s" % error.get("error", ""))
				command_refused.emit(error.get("error", ""))


func _setup_speaker() -> void:
	var rate := int(status.audio_rate)
	if speaker == null or (_playback != null and rate == _playback_rate):
		return
	var generator := AudioStreamGenerator.new()
	generator.mix_rate = rate
	generator.buffer_length = BUFFER_SECONDS
	speaker.stream = generator
	speaker.play()
	_playback = speaker.get_stream_playback()
	_capacity = _playback.get_frames_available()
	_playback_rate = rate
	_filling = true


func _queue_audio(pcm: PackedByteArray) -> void:
	if _playback == null:
		return
	var count := pcm.size() >> 1
	var frames := PackedVector2Array()
	frames.resize(count)
	for i in count:
		var value := pcm.decode_s16(i * 2) / 32768.0
		frames[i] = Vector2(value, value)
	_queue.append_array(frames)


func _feed_speaker() -> void:
	if _playback == null:
		return
	if not _filling and _playback.get_skips() != _skips:
		_filling = true  # ran dry: collect a cushion again
	var cushion := int(_playback_rate * CUSHION_SECONDS)
	if _filling:
		if _queue.size() < cushion:
			return
		_filling = false
		_skips = _playback.get_skips()

	var buffered := _capacity - _playback.get_frames_available()
	if buffered + _queue.size() > int(_playback_rate * MAX_DELAY_SECONDS):
		# A network stall ends in a burst: skip ahead rather than stay late.
		var keep := maxi(0, cushion - buffered)
		_queue = _queue.slice(maxi(0, _queue.size() - keep))
	var count := mini(_playback.get_frames_available(), _queue.size())
	if count > 0:
		_playback.push_buffer(_queue.slice(0, count))
		_queue = _queue.slice(count)
