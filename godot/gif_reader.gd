class_name VRsdrGif
## Reads the first picture of a GIF file, which Godot cannot do by itself.


## Returns null when the data is not a complete GIF. Slow (a loop over every pixel): call it
## in a thread, never in the middle of a VR frame.
static func read(data: PackedByteArray) -> Image:
	if data.size() < 13 or not data.slice(0, 6).get_string_from_ascii() in ["GIF87a", "GIF89a"]:
		return null
	var at := 13
	var colors := PackedByteArray()
	if data[10] & 0x80:
		var size := 3 << ((data[10] & 7) + 1)
		colors = data.slice(at, at + size)
		at += size
	var transparent := -1
	while at < data.size():
		if data[at] == 0x21:  # an extension: only transparency matters here
			if at + 6 < data.size() and data[at + 1] == 0xF9 and data[at + 3] & 1:
				transparent = data[at + 6]
			at += 2
			while at < data.size() and data[at] != 0:
				at += data[at] + 1
			at += 1
		elif data[at] == 0x2C and at + 10 < data.size():
			return _picture(data, at, colors, transparent)
		else:
			return null
	return null


static func _picture(data: PackedByteArray, at: int, colors: PackedByteArray,
		transparent: int) -> Image:
	var width := data.decode_u16(at + 5)
	var height := data.decode_u16(at + 7)
	var flags := data[at + 9]
	at += 10
	if flags & 0x80:  # its own colours
		var size := 3 << ((flags & 7) + 1)
		colors = data.slice(at, at + size)
		at += size
	if width == 0 or height == 0 or width * height > 4_000_000 or at >= data.size():
		return null
	var code_size := data[at]
	at += 1
	if code_size < 2 or code_size > 8:
		return null
	var packed := PackedByteArray()
	while at < data.size() and data[at] != 0:
		packed.append_array(data.slice(at + 1, at + 1 + data[at]))
		at += data[at] + 1
	var pixels := _unpack(packed, code_size, width * height)
	if pixels.size() < width * height:
		return null

	colors.resize(768)  # black where a colour is missing
	var out := PackedByteArray()
	out.resize(width * height * 4)
	var from := 0
	# An interlaced picture has its rows in four passes.
	var passes := [[0, 8], [4, 8], [2, 4], [1, 2]] if flags & 0x40 else [[0, 1]]
	for each: Array in passes:
		for y in range(each[0], height, each[1]):
			var to := y * width * 4
			for x in width:
				var color := pixels[from]
				from += 1
				if color != transparent:
					out[to] = colors[color * 3]
					out[to + 1] = colors[color * 3 + 1]
					out[to + 2] = colors[color * 3 + 2]
					out[to + 3] = 255
				to += 4
	return Image.create_from_data(width, height, false, Image.FORMAT_RGBA8, out)


# LZW: each code stands for a string of pixels, a known string plus one more pixel.
static func _unpack(packed: PackedByteArray, code_size: int, count: int) -> PackedByteArray:
	var clear := 1 << code_size
	var strings: Array[PackedByteArray] = []
	for i in clear + 2:
		strings.append(PackedByteArray([i] if i < clear else []))
	var out := PackedByteArray()
	var before := PackedByteArray()
	var bits := code_size + 1
	var waiting := 0
	var waiting_bits := 0
	for byte in packed:
		waiting |= byte << waiting_bits
		waiting_bits += 8
		while waiting_bits >= bits:
			var code := waiting & ((1 << bits) - 1)
			waiting >>= bits
			waiting_bits -= bits
			if code == clear:
				strings.resize(clear + 2)
				bits = code_size + 1
				before = PackedByteArray()
				continue
			if code == clear + 1 or code > strings.size() or out.size() >= count:
				return out
			var string: PackedByteArray
			if code < strings.size():
				string = strings[code]
			elif before.is_empty():
				return out
			else:  # the string being defined right now
				string = before.duplicate()
				string.append(before[0])
			out.append_array(string)
			if not before.is_empty() and strings.size() < 4096:
				var longer := before.duplicate()
				longer.append(string[0])
				strings.append(longer)
				if strings.size() == 1 << bits and bits < 12:
					bits += 1
			before = string
	return out
