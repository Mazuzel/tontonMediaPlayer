//#extension GL_OES_standard_derivatives : enable
#version 150

#ifdef GL_ES
precision highp float;
#endif

//in vec2 varyingtexcoord;
//uniform sampler2DRect texture0;
uniform float time;
uniform vec2 resolution;
uniform float bpm;
uniform int screenId;

out vec4 outputColor;

void main()
{
    //vec2 uv = varyingtexcoord;
    //vec3 color = texture(texture0, uv).xyz;
    //outputColor = vec4(color,1);
    
    float screenMod = mod(screenId, 6);
    float red = mod(screenMod * 70 + 25, 255) / 255.0;
    float green = mod(-screenMod * 23 + 252, 255) / 255.0;
    float blue = mod(-screenMod * 31 + 128, 255) / 255.0;
	outputColor = vec4(red, green, blue, mod(screenMod * 7, 4) * 0.1);
}
