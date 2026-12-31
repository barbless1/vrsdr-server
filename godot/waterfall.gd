class_name VRsdrWaterfall
extends Node3D
## A screen with the spectrum of the sound: the present as a curve, the past flowing down.
##
## Made for the Quest: the server computes the rows, and the graphics chip does the
## scrolling and the colours (waterfall.gdshader). Here, one row is written into one small
## picture, used in turns, 20 times a second.

@export var radio: VRsdrClient
@export var face: MeshInstance3D  # with a material using waterfall.gdshader
@export var message: Label3D      # shown while there is nothing to see
@export var middle_label: Label3D # half of the highest frequency
@export var top_label: Label3D
@export var rows := 192           # at 20 a second: 9.6 seconds

var _image: Image
var _texture: ImageTexture
var _material: ShaderMaterial
var _newest := 0
var _top_hz := 0.0
var _changed := false


func _ready() -> void:
	_material = face.get_active_material(0) as ShaderMaterial
	radio.audio_spectrum_received.connect(_on_row)
	radio.disconnected.connect(_on_disconnected)
	_on_disconnected()


func _on_row(row: PackedByteArray, top_hz: float) -> void:
	if not _image or _image.get_width() != row.size():
		_image = Image.create_empty(row.size(), rows, false, Image.FORMAT_L8)
		_texture = ImageTexture.create_from_image(_image)
		_material.set_shader_parameter("history", _texture)
		_material.set_shader_parameter("rows", float(rows))
	if top_hz != _top_hz:  # the older rows have another scale
		_top_hz = top_hz
		_image.fill(Color.BLACK)
		middle_label.text = _kilohertz(top_hz / 2.0)
		top_label.text = _kilohertz(top_hz) + " kHz"
	_newest = (_newest + 1) % rows
	_image.blit_rect(Image.create_from_data(row.size(), 1, false, Image.FORMAT_L8, row),
			Rect2i(0, 0, row.size(), 1), Vector2i(0, _newest))
	_changed = true
	if not face.visible:
		_set_active(true)


func _kilohertz(hz: float) -> String:
	return ("%.1f" % (hz / 1000.0)).trim_suffix(".0")


# Rows that arrive together are sent to the graphics chip together.
func _process(_delta: float) -> void:
	if _changed:
		_changed = false
		_texture.update(_image)
		_material.set_shader_parameter("newest", (_newest + 0.5) / rows)


func _on_disconnected() -> void:
	_top_hz = 0.0  # clears the picture when it comes back
	_set_active(false)


func _set_active(active: bool) -> void:
	face.visible = active
	middle_label.visible = active
	top_label.visible = active
	message.visible = not active
