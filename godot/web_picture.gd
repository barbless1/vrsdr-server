class_name VRsdrWebPicture
extends Node3D
## A screen that shows a picture from the internet and keeps it up to date.
##
## GIF, PNG and JPEG. The last picture is kept on disk: starting the app again does not
## download it again before its time.

@export var url := "https://www.hamqsl.com/solarn0nbh.php"
## hamqsl.com asks for one download an hour at most.
@export_range(1, 1440) var refresh_minutes := 60.0
@export_range(1, 1440) var retry_minutes := 5.0
## The face of the screen; its material's albedo texture is replaced.
@export var face: MeshInstance3D
## Shown until there is a picture.
@export var message: Label3D

const MAX_BYTES := 4 * 1024 * 1024

var texture: ImageTexture

var _http := HTTPRequest.new()
var _timer := Timer.new()
var _task := -1


func _ready() -> void:
	_http.use_threads = true
	_http.timeout = 30.0
	_http.body_size_limit = MAX_BYTES
	_http.request_completed.connect(_on_answer)
	add_child(_http)
	_timer.one_shot = true
	_timer.timeout.connect(_download)
	add_child(_timer)

	var age := INF  # minutes
	if FileAccess.file_exists(_file()):
		age = (Time.get_unix_time_from_system() - FileAccess.get_modified_time(_file())) / 60.0
		_read(FileAccess.get_file_as_bytes(_file()), false)
	if age >= 0.0 and age < refresh_minutes:
		_timer.start((refresh_minutes - age) * 60.0)
	else:
		_download()


func _exit_tree() -> void:
	if _task >= 0:
		WorkerThreadPool.wait_for_task_completion(_task)
		_task = -1


func _file() -> String:
	return "user://picture_%s" % url.md5_text()


func _download() -> void:
	if _http.request(url) != OK:
		_failed("cannot start the download")


func _on_answer(result: int, code: int, _headers: PackedStringArray, body: PackedByteArray) -> void:
	if result != HTTPRequest.RESULT_SUCCESS:
		_failed("no answer from the site (%d)" % result)
	elif code != 200:
		_failed("the site answered %d" % code)
	else:
		_read(body, true)


# An old picture stays: it carries its own date.
func _failed(reason: String) -> void:
	push_warning("%s: %s" % [url, reason])
	if message and not texture:
		message.text = "NO PICTURE\n" + reason
	_timer.start(retry_minutes * 60.0)


# Decoding takes longer than a frame, so it happens in a thread.
func _read(data: PackedByteArray, downloaded: bool) -> void:
	if _task >= 0:
		WorkerThreadPool.wait_for_task_completion(_task)
	_task = WorkerThreadPool.add_task(func() -> void:
		var image := _decode(data)
		_show.call_deferred(image, data, downloaded))


static func _decode(data: PackedByteArray) -> Image:
	var image: Image
	if data.size() > 8 and data[0] == 0x47:
		image = VRsdrGif.read(data)
	elif data.size() > 8 and (data[0] == 0x89 or data[0] == 0xFF):
		image = Image.new()
		var error := image.load_png_from_buffer(data) if data[0] == 0x89 \
				else image.load_jpg_from_buffer(data)
		if error != OK:
			return null
	if image:
		image.convert(Image.FORMAT_RGBA8)
		if image.get_height() < 1024:  # small pixels stay sharp from near
			image.resize(image.get_width() * 2, image.get_height() * 2, Image.INTERPOLATE_NEAREST)
		image.generate_mipmaps()  # and do not flicker from afar
	return image


func _show(image: Image, data: PackedByteArray, downloaded: bool) -> void:
	if not is_inside_tree():
		return
	if not image:
		if downloaded:
			_failed("not a picture")
		elif not _timer.is_stopped():  # the file on disk is damaged: do not wait for its hour
			_download()
		return
	if texture and Vector2i(texture.get_size()) == image.get_size():
		texture.update(image)
	else:
		texture = ImageTexture.create_from_image(image)
		(face.get_active_material(0) as BaseMaterial3D).albedo_texture = texture
	face.visible = true
	if message:
		message.visible = false
	if downloaded:
		var file := FileAccess.open(_file(), FileAccess.WRITE)
		if file:
			file.store_buffer(data)
		_timer.start(refresh_minutes * 60.0)
