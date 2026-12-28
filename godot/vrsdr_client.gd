class_name VRsdrClient
extends Node
## Receives audio and spectrum from vrsdr-server (stream protocol version 1).
##
## Add a Node with this script, set host, and assign speaker to an
## AudioStreamPlayer or AudioStreamPlayer3D. Android exports need the Internet
## permission.

signal connected
signal disconnected
## Station, spectrum range and scale. Emitted on connect and on every change.
signal status_changed(status: Dictionary)
## 16-bit mono PCM at status.audio_rate, as received (for a tape recorder).
signal audio_received(pcm: PackedByteArray)
## One byte per bin, lowest frequency first: 0 is db_min, 255 is db_max.
signal spectrum_received(row: PackedByteArray)

const MAGIC := 0x44535256
const VERSION := 1
const MSG_STATUS := 1
const MSG_AUDIO := 2
const MSG_SPECTRUM := 3
const STATUS_SIZE := 56
const MAX_MESSAGE := 1 << 20
const RETRY_SECONDS := 2.0
const BUFFER_SECONDS := 0.4      # size of Godot's audio buffer
const CUSHION_SECONDS := 0.1     # audio collected before playback starts again
const MAX_DELAY_SECONDS := 0.3   # further behind than this, audio is skipped

@export var host := "127.0.0.1"
@export var port := 5260
@export var speaker: Node
@export var open_on_ready := true

## The last status received, empty before the first one.
var status := {}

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


func _exit_tree() -> void:
	close()
	if is_instance_valid(speaker) and _playback != null:
		speaker.stop()
	_playback = null


func _drop() -> void:
	_tcp.disconnect_from_host()
	_rx.clear()
	_queue.clear()
	_filling = true
	if _online:
		_online = false
		disconnected.emit()


func _process(delta: float) -> void:
	_tcp.poll()
	var state := _tcp.get_status()
	if state == StreamPeerTCP.STATUS_CONNECTED:
		if not _online:
			_online = true
			connected.emit()
		_receive()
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
			if payload.size() < STATUS_SIZE or payload.decode_u32(0) != MAGIC \
					or payload.decode_u32(4) != VERSION:
				push_error("VRsdr: %s:%d is not a compatible vrsdr-server" % [host, port])
				close()
				return
			status = {
				"audio_rate": payload.decode_u32(8),
				"fft_size": payload.decode_u32(12),
				"station_hz": payload.decode_double(16),
				"center_hz": payload.decode_double(24),
				"span_hz": payload.decode_double(32),
				"bandwidth_hz": payload.decode_float(40),
				"db_min": payload.decode_float(44),
				"db_max": payload.decode_float(48),
				"mode": payload.decode_u32(52),  # 0 AM, 1 USB, 2 LSB
			}
			_setup_speaker()
			status_changed.emit(status)
		MSG_AUDIO:
			audio_received.emit(payload)
			_queue_audio(payload)
		MSG_SPECTRUM:
			spectrum_received.emit(payload)


func _setup_speaker() -> void:
	var rate: int = status.audio_rate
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
