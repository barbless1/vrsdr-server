class_name VRsdrPortable
extends XRToolsPickable
## An item that can be carried by one part only: the receiver by its handle, a small
## item by its body. The node's origin is the middle of that part, which runs along x.
## The model must be called "Case" to cast a shadow; the other parts cast none.

@export var radio: VRsdrClient
@export var panel: VRsdrPanel     # of a receiver: a child, wired to radio
@export var places: Array[Node3D]  # let go, it glides to the nearest one
@export var handle_length := 0.24
@export var handle_reach := 0.11  # how near a hand must come

var _glide: Tween


func _enter_tree() -> void:
	if panel:
		panel.radio = radio  # before the panel gets ready


func _ready() -> void:
	super()
	for part: Node in find_children("*", "GeometryInstance3D", true, false):
		if part.get_parent().name != "Case":  # each shadow of a small part costs a draw call
			(part as GeometryInstance3D).cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	picked_up.connect(_on_picked_up)
	dropped.connect(_on_dropped)


func is_at_rest() -> bool:
	return not is_picked_up() and not (_glide and _glide.is_running())


func can_pick_up(by: Node3D) -> bool:
	var hand := to_local(by.global_position)
	hand.x -= clampf(hand.x, -handle_length / 2, handle_length / 2)
	return hand.length() < handle_reach and super(by)


func _on_picked_up(_by: Variant) -> void:
	if panel:
		panel.carried = true
	if _glide:
		_glide.kill()


func _on_dropped(_by: Variant) -> void:
	if panel:
		panel.carried = false
	var nearest: Node3D = null
	for place in places:
		if not nearest or global_position.distance_squared_to(place.global_position) \
				< global_position.distance_squared_to(nearest.global_position):
			nearest = place
	if nearest:
		_glide = create_tween()
		_glide.tween_property(self, "global_transform", nearest.global_transform, 0.3) \
				.set_trans(Tween.TRANS_SINE)
