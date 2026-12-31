// The rows of history are used in turns: "newest" says where the present is.
shader_type spatial;
render_mode unshaded, shadows_disabled, fog_disabled;

uniform sampler2D history : filter_linear, repeat_enable;
uniform sampler2D palette : source_color, filter_linear, repeat_disable;
uniform float newest = 0.0;   // 0 to 1
uniform float rows = 192.0;
uniform float curve = 0.3;    // share of the height for the present
uniform float low = 0.43;     // this level is dark (0 is -140 dB, 1 is 0 dB)
uniform float high = 0.89;    // and this one bright

void fragment() {
	bool present = UV.y < curve;
	float age = present ? 0.0 : (UV.y - curve) / (1.0 - curve) * (rows - 2.0) / rows;
	float level = clamp((texture(history, vec2(UV.x, newest - age)).r - low) / (high - low), 0.0, 1.0);
	vec3 color = texture(palette, vec2(level, 0.5)).rgb;
	if (present) {
		float height = (1.0 - UV.y / curve) * 1.05;
		float inside = smoothstep(0.0, 0.02, level - height);
		float line = 1.0 - smoothstep(0.0, 0.03, abs(level - height));
		color = color * inside * 0.6 + vec3(0.25, 0.85, 1.0) * line;
	}
	// A thin line at each quarter of the frequency range.
	float quarter = abs(fract(UV.x * 4.0 + 0.5) - 0.5);
	ALBEDO = color + vec3(0.03) * (1.0 - smoothstep(0.004, 0.010, quarter));
}
