# Headless check of godot/vrsdr_client.gd. Run by e2e_test.py with --godot:
#   godot --headless --path DIR --script res://godot_client_test.gd -- PORT
# Prints one "RESULT {json}" line.
extends SceneTree

const RATE := 48000
const SECONDS := 7

var client: Node
var speaker: AudioStreamPlayer
var pcm := PackedByteArray()
var info := {}
var rows := 0
var peak_hz := 0.0
var connections := 0
var elapsed := 0.0
var closing := -1
var skips_at_start := -1
var underruns := -1  # during the first second, before the server is disturbed


func _initialize() -> void:
	Engine.max_fps = 72  # the Quest's baseline frame rate
	speaker = AudioStreamPlayer.new()
	root.add_child(speaker)
	client = load("res://vrsdr_client.gd").new()
	client.port = int(OS.get_cmdline_user_args()[0])
	client.speaker = speaker
	client.connected.connect(_on_connected)
	client.status_changed.connect(func(status): info = status)
	client.audio_received.connect(func(data): pcm.append_array(data))
	client.spectrum_received.connect(_on_spectrum)
	root.add_child(client)


func _on_connected() -> void:
	connections += 1
	skips_at_start = -1  # count underruns from the latest (re)connection


func _on_spectrum(row: PackedByteArray) -> void:
	rows += 1
	var best := 0
	for i in row.size():
		if row[i] > row[best]:
			best = i
	peak_hz = info.center_hz + (best - row.size() / 2.0) * info.span_hz / row.size()


func _process(delta: float) -> bool:
	elapsed += delta
	if underruns < 0 and skips_at_start >= 0 and pcm.size() >= RATE * 2:
		underruns = client._playback.get_skips() - skips_at_start
	if closing >= 0:
		closing += 1
		return closing > 30
	if skips_at_start < 0 and client._playback != null and not client._filling:
		skips_at_start = client._playback.get_skips()
	if pcm.size() < SECONDS * RATE * 2 and elapsed < 30.0:
		return false

	# Share of the last second's power that is in the 1000 Hz tone.
	var re := 0.0
	var im := 0.0
	var total := 0.0
	var start := (pcm.size() >> 1) - RATE
	if start >= 0:
		for i in RATE:
			var v := pcm.decode_s16((start + i) * 2) / 32768.0
			var phase := TAU * 1000.0 * i / RATE
			re += v * cos(phase)
			im += v * sin(phase)
			total += v * v
	var purity := 2.0 * (re * re + im * im) / RATE / total if total > 0.0 else 0.0

	var playback: AudioStreamGeneratorPlayback = client._playback
	print("RESULT ", JSON.stringify({
		"connections": connections,
		"audio_seconds": pcm.size() / 2.0 / RATE,
		"purity": purity,
		"rows": rows,
		"peak_hz": peak_hz,
		"station_hz": info.get("station_hz", 0),
		"playing": speaker.playing,
		"underruns": underruns,
		"delay_ms": int(1000.0 * (client._capacity - playback.get_frames_available()
				+ client._queue.size()) / RATE) if playback else -1,
		"queued": client._queue.size(),
		"frames_free": playback.get_frames_available() if playback else -1,
	}))
	client.queue_free()
	closing = 0
	return false
