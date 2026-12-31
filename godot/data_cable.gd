class_name VRsdrDataCable
extends Node3D
## The data cable of an item. This node is the item's own socket, its z axis pointing out.
## When the item rests near a node of the group "data_socket", the cable plugs itself in;
## it comes out when either end is picked up.

signal plugged(socket: Node3D)
signal unplugged

@export var item: VRsdrPortable
@export var tube: MeshInstance3D  # its mesh is made here
@export var own_plug: Node3D
@export var far_plug: Node3D
@export var click: AudioStreamPlayer3D
@export var reach := 0.45         # longest distance between the two sockets
@export var sag := 0.05           # how far it hangs below the lower socket
@export var radius := 0.0035

const RINGS := 24
const SIDES := 8

## Where the cable is plugged in, or null.
var socket: Node3D

var _tween: Tween


func _ready() -> void:
	for part: Node3D in [tube, own_plug, far_plug]:
		part.top_level = true
		part.global_transform = Transform3D.IDENTITY
		part.visible = false
	tube.mesh = ArrayMesh.new()


func _process(_delta: float) -> void:
	if socket:
		if not (item.is_at_rest() and _is_usable(socket)):
			_unplug()
	elif item.is_at_rest():
		var nearest: Node3D = null
		var distance := reach
		for candidate: Node3D in get_tree().get_nodes_in_group("data_socket"):
			var d := global_position.distance_to(candidate.global_position)
			if d < distance and _is_usable(candidate):
				nearest = candidate
				distance = d
		if nearest:
			_plug(nearest)


func _is_usable(candidate: Node3D) -> bool:
	var node: Node = candidate
	while node and not node is VRsdrPortable:
		node = node.get_parent()
	return node == null or (node as VRsdrPortable).is_at_rest()


func _plug(target: Node3D) -> void:
	socket = target
	_stretch(0.02)
	for part: Node3D in [tube, own_plug, far_plug]:
		part.visible = true
	_tween = create_tween()
	_tween.tween_method(_stretch, 0.02, 1.0, 0.35).set_trans(Tween.TRANS_SINE)
	_tween.tween_callback(_on_plugged)


func _on_plugged() -> void:
	if click:
		click.play()
	plugged.emit(socket)


func _unplug() -> void:
	var was_in := not _tween.is_running()
	_tween.kill()
	socket = null
	for part: Node3D in [tube, own_plug, far_plug]:
		part.visible = false
	if was_in:
		if click:
			click.play()
		unplugged.emit()


# Draws the cable with its far end this share of the way to the socket. Only called
# while it moves: a plugged cable costs nothing.
func _stretch(share: float) -> void:
	var from := global_transform.orthonormalized()
	var to := from.interpolate_with(socket.global_transform.orthonormalized(), share)
	own_plug.global_transform = from
	far_plug.global_transform = to
	var a := from * Vector3(0, 0, 0.03)  # the cable leaves the back of each plug
	var d := to * Vector3(0, 0, 0.03)
	var b := from * Vector3(0, 0, 0.09)
	var c := to * Vector3(0, 0, 0.09)
	b.y = minf(a.y, d.y) - sag
	c.y = b.y

	var points := PackedVector3Array()
	var normals := PackedVector3Array()
	var indices := PackedInt32Array()
	var side := from.basis.x
	for i in RINGS + 1:
		var t := i / float(RINGS)
		var along := a.bezier_derivative(b, c, d, t).normalized()
		side = (side - along * side.dot(along)).normalized()  # keeps the tube from twisting
		var up := along.cross(side)
		var middle := a.bezier_interpolate(b, c, d, t)
		for k in SIDES:
			var normal := side * cos(TAU * k / SIDES) + up * sin(TAU * k / SIDES)
			points.append(middle + normal * radius)
			normals.append(normal)
			if i < RINGS:
				var here := i * SIDES + k
				var next := i * SIDES + (k + 1) % SIDES
				indices.append_array([here, here + SIDES, next, next, here + SIDES, next + SIDES])
	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = points
	arrays[Mesh.ARRAY_NORMAL] = normals
	arrays[Mesh.ARRAY_INDEX] = indices
	var mesh := tube.mesh as ArrayMesh
	mesh.clear_surfaces()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
