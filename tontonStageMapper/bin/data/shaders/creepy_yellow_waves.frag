#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Creepy animated yellow waves shader (inspired by creepy_pink_waves, with tweaks)
void main()
{
    vec2 uv = (gl_FragCoord.xy - 0.5 * resolution.xy) / resolution.y;
    float t = time * 3.2; // slightly faster for a nervous feel
    float bpmPulse = 0.5 + 0.5 * sin(time * bpm * 0.13);

    // Compose several yellow waves with a bit more jitter
    float w1 = sin(uv.y * 8.0 + t * 1.3 + cos(uv.x * 2.0 + t * 0.8));
    float w2 = sin(uv.y * 13.0 - t * 1.8 + cos(uv.x * 3.1 - t * 0.6));
    float w3 = sin(uv.y * 17.0 + t * 2.5 + cos(uv.x * 4.2 + t * 1.2));
    float w4 = sin(uv.y * 21.0 - t * 3.1 + cos(uv.x * 5.3 - t * 1.0));
    float wave = (w1 + w2 + w3 + w4) / 4.0;

    // Yellow color palette
    vec3 yellow1 = vec3(1.1, 1.0, 0.2); // bright yellow
    vec3 yellow2 = vec3(0.9, 0.7, 0.0); // deep yellow
    vec3 bg = vec3(0.13, 0.11, 0.01); // dark ochre background

    // Creepy flicker
    float flicker = 0.96 + 0.09 * fract(sin(dot(uv, vec2(12.9898,78.233)) + t * 4.7) * 43758.5453);

    // Wave mask
    float mask = smoothstep(0.13, 0.7, abs(wave));
    vec3 color = mix(bg, mix(yellow1, yellow2, 0.5 + 0.5 * sin(t + wave * 2.1)), mask);
    color *= flicker;
    color = clamp(color, 0.0, 1.0);

    outputColor = vec4(color, 1.0);
}
