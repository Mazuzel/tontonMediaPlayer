//#extension GL_OES_standard_derivatives : enable
#version 150

#ifdef GL_ES
precision highp float;
#endif

uniform float time;
uniform vec2 resolution;
uniform float bpm;
uniform int screenId;

out vec4 outputColor;

void main()
{
    float screenMod = mod(screenId, 2);
	outputColor = vec4(0.6*(1.0 - 0.9 * screenMod) + 0.1, 0.05, 0.1 + 0.9 * screenMod, 0.25);
}
