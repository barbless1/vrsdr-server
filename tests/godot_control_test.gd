# Drives every setting through godot/vrsdr_client.gd. Run by e2e_test.py:
#   godot --headless --path DIR --script res://godot_control_test.gd -- PORT
# Prints one "RESULT {json}" line. The station is at 7.2 MHz.
extends SceneTree

const STATION := 7200000.0

var client: Node
var levels := 0
var rows := 0
var refusals: Array[String] = []
var checks := 0
var failed: Array[String] = []


func _initialize() -> void:
	Engine.max_fps = 72  # the Quest's baseline frame rate
	client = load("res://vrsdr_client.gd").new()
	client.port = int(OS.get_cmdline_user_args()[0])
	client.level_changed.connect(func(_db, _open): levels += 1)
	client.spectrum_received.connect(func(_row): rows += 1)
	client.command_refused.connect(func(reason): refusals.append(reason))
	root.add_child(client)
	create_timer(60.0).timeout.connect(func(): _finish("timed out"))
	_run()


func _check(ok: bool, what: String) -> void:
	checks += 1
	if not ok:
		failed.append(what + " " + JSON.stringify(client.status))


# Waits until the server has answered and its report has arrived.
func _settle() -> void:
	await process_frame
	while not client.is_up_to_date():
		await process_frame
	await create_timer(0.3).timeout


func _run() -> void:
	while client.get_control("rf_gain").is_empty():
		await process_frame

	client.set_control_position("rf_gain", 1.0)
	client.set_squelch(-60)
	for i in 25:  # a knob turning fast: the steps add up, one command is sent
		client.tune_by(1000.0)
	await _settle()
	_check(client._sequence == 3, "three commands, not twenty-seven")
	_check(client.status.station_hz == STATION + 25000.0, "tuning steps add up")
	_check(client.get_control("rf_gain").value == 28.0, "gain from a knob position")
	_check(client.get_control_position("rf_gain") == 1.0, "knob position read back")
	_check(client.status.squelch_db == -60.0, "squelch set")

	client.tune_by(-25000.0)
	client.set_control("agc", true)
	client.set_control("rf_gain", 4)  # locked by the AGC just switched on
	await _settle()
	_check(client.status.station_hz == STATION, "tuned back")
	_check(refusals.size() == 1 and "AGC" in refusals[0], "gain refused under AGC")
	_check(client.get_control("rf_gain").enabled == false, "gain greyed out")
	_check(client.get_control_position("agc") == 1.0, "AGC on")

	client.set_control("agc", false)
	client.set_mode("usb")
	client.set_squelch(null)
	await _settle()
	_check(client.status.mode == "usb" and client.status.bandwidth_hz == 2800.0, "USB")
	_check(client.status.squelch_db == null, "squelch off")

	client.set_mode("am")
	client.set_bandwidth(6000.0)
	client.set_spectrum_enabled(false)
	await _settle()
	_check(client.status.bandwidth_hz == 6000.0, "bandwidth")
	var rows_when_off := rows
	await create_timer(0.5).timeout
	_check(rows == rows_when_off, "no spectrum while off")

	client.set_spectrum_enabled(true)
	client.set_bandwidth(0.0)
	await _settle()
	await create_timer(0.5).timeout
	_check(rows > rows_when_off, "spectrum again")
	_check(client.status.bandwidth_hz == 10000.0, "default bandwidth")
	_check(levels > 10, "level meter")
	_check(refusals.size() == 1, "nothing else refused")
	_finish("")


func _finish(problem: String) -> void:
	if problem:
		failed.append(problem)
	print("RESULT ", JSON.stringify({"checks": checks, "failed": failed}))
	quit()
