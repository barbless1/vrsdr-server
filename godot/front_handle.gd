@tool
class_name VRsdrFrontHandle
extends XRToolsInteractableHandle
## A handle for a small item that is also carried by hand: it can only be gripped from the
## front. A hand at the side or on top of the item picks up the item instead.

@export var face: Node3D  # where the control meets the front, its z axis pointing out
@export var aside := 0.07  # how far beside the control the hand may be
@export var nearest := 0.03  # in front of it
@export var farthest := 0.17


func can_pick_up(by: Node3D) -> bool:
	var hand := face.to_local(by.global_position)
	return hand.z > nearest and hand.z < farthest and Vector2(hand.x, hand.y).length() < aside \
			and super(by)
