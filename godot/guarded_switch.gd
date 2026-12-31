class_name VRsdrSwitch
extends Node3D
## An aircraft-style toggle switch under a cover. Grip the cover to flip it open or
## closed, then push the lever with a fingertip. Closing the cover changes nothing.

## The lever was pushed.
signal toggled(on: bool)

@export var cover: XRToolsInteractableHinge  # turns from 0 (closed) to open_angle
@export var lever: Node3D                    # tilts around its x axis
@export var area: XRToolsInteractableAreaButton
@export var lamp: Node3D                     # visible while on
@export var open_angle := 110.0
@export var lever_angle := 22.0

var on := false
## Returns true while a push must be ignored, for example when a hand is busy.
var is_blocked := func() -> bool: return false

var _cover_tween: Tween


func _ready() -> void:
	cover.hinge_limit_min = 0.0
	cover.hinge_limit_max = open_angle
	cover.grabbed.connect(_on_cover_grabbed)
	cover.released.connect(_on_cover_released)
	area.button_pressed.connect(_on_pushed)
	set_on(on)


## Shows a state without emitting toggled.
func set_on(value: bool) -> void:
	on = value
	lever.rotation_degrees.x = -lever_angle if on else lever_angle
	if lamp:
		lamp.visible = on


func is_open() -> bool:
	return cover.hinge_position > open_angle / 2.0


func _on_cover_grabbed(_cover: Variant) -> void:
	if _cover_tween:
		_cover_tween.kill()


# Like the spring of a real one: fully open or fully closed.
func _on_cover_released(_cover: Variant) -> void:
	_cover_tween = create_tween()
	_cover_tween.tween_property(cover, "hinge_position", open_angle if is_open() else 0.0, 0.12)


func _on_pushed(_button: Variant) -> void:
	if not is_open() or not cover.grabbed_handles.is_empty() or is_blocked.call():
		return
	set_on(not on)
	toggled.emit(on)
