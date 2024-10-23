#version 150

precision highp float;

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

void main()
{
    vec2 uv = 2.0*(gl_FragCoord.xy/resolution.xy)-1.0;
	
	float period = 60.0 / bpm;
	int div = int(time / period);
	float tMod = time - div * period;
	float pulse = 0.5*(0.5 + cos(3.14*tMod/period));
	
	float cMod = mod(div, 4);
	
	float r = 0.6 + 0.4 * pulse * (0.5 + 0.5 * cos(3.14 * (cMod) / 4.0));
	float g = 0.3 + 0.5 * pulse * (0.5 + 0.5 * cos(3.14 * (cMod + 1.5) / 4.0));
	float b = 0.5 + 0.3	* pulse * (0.5 + 0.5 * cos(3.14 * (cMod + 2.3) / 4.0));
	
	float d = length(uv);
	float x = cos(21.0 * uv.x * d) * pulse;
	float y = cos(17.0 * uv.y * d) * (1.0 - pulse);
	
	r = r * cos(pulse * x * y) * sin(cos(time) * x - sin(time) * x + cos(time) * y + sin(time) * y);
    
    // Output to screen
    outputColor = vec4(r, g, b, 1.0);
}