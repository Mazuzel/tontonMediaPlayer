#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

void main()
{
    
	
	float period = 60.0 / bpm;
	int div = int(time / period);
	float tMod = time - div * period;
	float pulse = 0.5*(0.5 + cos(3.14*tMod/period));
	
	float cMod = mod(div, 4);
	
	float r = pulse * (0.5 + 0.5 * cos(3.14 * (cMod) / 4.0));
	float g = pulse * (0.5 + 0.5 * cos(3.14 * (cMod + 1.5) / 4.0));
	float b = pulse * (0.5 + 0.5 * cos(3.14 * (cMod + 2.3) / 4.0));
        float angle = 2 * time;
        float cos_factor = cos(angle);
        float sin_factor = sin(angle);
        vec2 coord = vec2(gl_FragCoord.x - 0.5 * resolution.x, gl_FragCoord.y - 0.5 * resolution.y) * mat2(cos_factor, sin_factor, -sin_factor, cos_factor);
	r += cos(9 * time + 0.2 * coord.y);
    
    // Output to screen
    outputColor = vec4(r, g, b, 1.0);
}