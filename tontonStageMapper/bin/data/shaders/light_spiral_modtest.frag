#version 150

precision highp float;

uniform float time;
uniform vec2 resolution;
uniform float bpm;
uniform float screenId;

out vec4 outputColor;


void main( void )
{
    // Normalized pixel coordinates (from 0 to 1)
    vec2 uv = (gl_FragCoord.xy * 2.0 - resolution.xy) / resolution.y;
    
    float angle = -3.0 * time + atan((gl_FragCoord.y - resolution.y / 2.0) / (gl_FragCoord.x - resolution.x / 2.0));
	
	float period = 60.0 / bpm;
	int div = int(time / period);
	float tMod = time - div * period;
	float pulse = 0.5*(0.5 - cos(3.14*tMod/period));
    
    float r = mod(screenId, 6) / 6.0;
    float g = mod(screenId + 3, 7) / 7.0;
    float d = length(uv);
    float d1 = abs(sin(d * 5.0 + angle + time)) + cos(13.0 * gl_FragCoord.y);
    d1 = 0.5 * r + 0.2 / d1 - 0.2*pulse;
    float d2 = abs(sin(d * 5.0 + angle + time + 7.1)) - cos(12.0 * gl_FragCoord.y);
    d2 = 0; //r / d2 - 0.2*pulse;
    float d3 = abs(sin(d * 4.0 + angle + time + 1.2));
    d3 = (0.4 * g + 0.1) / d3 - 0.1*pulse;
    float d4 = abs(sin(d * .0 - angle + 2.0 * time + 3.2));
    d4 = 0.5 / d4 - 0.2*pulse;

    // Output to screen
    outputColor = vec4(d1+d4,d2,d3,1.0);
}
