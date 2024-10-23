#version 150

precision highp float;

uniform float time;
uniform vec2 resolution;
uniform float bpm;
uniform int screenId;

out vec4 outputColor;

float rand(vec2 uv)
{
	return tan(cos(dot(uv, vec2(0.01, 10.0))) * 80.0);
}

void main() {

    vec2 uv = gl_FragCoord.xy / resolution.xy;
	float t = rand(screenId + uv + vec2((time + 100.0) * rand(vec2(uv.x, uv.y - time)), 0.0));
	float screenVal = mod(screenId, 5) / 5.0;
	float r = 0.1 + 0.3 * (screenVal - 0.2);
	float g = 0.3 + 0.4 * (screenVal - 1.0);
	float b = 0.3 + 0.2 * screenVal;
    outputColor = vec4(r*t, g*t, b*t, 1.0);
}
