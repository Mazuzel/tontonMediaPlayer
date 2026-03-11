#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Variant of flashes_turning.frag: more creepy, candid colors
void main()
{
    float period = 60.0 / bpm;
    int div = int(time / period);
    float tMod = time - div * period;
    float pulse = 0.5 * (0.5 + cos(3.14 * tMod / period));

    float cMod = mod(div, 4);

    // Candid color palette: pastel blue, mint, pink, yellow
    vec3 palette[4];
    palette[0] = vec3(0.6, 0.8, 1.0); // pastel blue
    palette[1] = vec3(0.7, 1.0, 0.8); // mint
    palette[2] = vec3(1.0, 0.7, 0.9); // pink
    palette[3] = vec3(1.0, 0.95, 0.7); // yellow

    float angle = 2.5 * time;
    float cos_factor = cos(angle);
    float sin_factor = sin(angle);
    vec2 coord = vec2(gl_FragCoord.x - 0.5 * resolution.x, gl_FragCoord.y - 0.5 * resolution.y) * mat2(cos_factor, sin_factor, -sin_factor, cos_factor);

    // Add a creepy, wavy distortion
    float creep = 0.15 * sin(0.2 * coord.x + 0.3 * coord.y + time * 3.0 + sin(coord.y * 0.05 + time * 2.0));
    float r = pulse * palette[int(cMod)].r + creep;
    float g = pulse * palette[int(cMod)].g + creep;
    float b = pulse * palette[int(cMod)].b + creep;

    // Subtle flicker for unease
    float flicker = 0.97 + 0.06 * fract(sin(dot(coord, vec2(12.9898,78.233)) + time * 8.0) * 43758.5453);
    vec3 color = vec3(r, g, b) * flicker;
    color = clamp(color, 0.0, 1.0);

    outputColor = vec4(color, 1.0);
}
