#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Exaggerated, fast, flashy yellow waves shader
void main()
{
    vec2 uv = (gl_FragCoord.xy - 0.5 * resolution.xy) / resolution.y;
    float t = time * 7.0; // much faster
    float bpmPulse = 0.5 + 0.5 * sin(time * bpm * 0.25);

    // Compose more intense yellow waves with extra harmonics
    float w1 = sin(uv.y * 12.0 + t * 2.1 + cos(uv.x * 3.0 + t * 1.2));
    float w2 = sin(uv.y * 19.0 - t * 2.7 + cos(uv.x * 4.2 - t * 1.1));
    float w3 = sin(uv.y * 27.0 + t * 3.5 + cos(uv.x * 6.0 + t * 2.0));
    float w4 = sin(uv.y * 35.0 - t * 4.3 + cos(uv.x * 8.0 - t * 2.7));
    float w5 = sin(uv.y * 50.0 + t * 6.0 + cos(uv.x * 12.0 + t * 4.0));
    float wave = (w1 + w2 + w3 + w4 + w5) / 5.0;

    // Yellow color palette, more intense
    vec3 yellow1 = vec3(1.5, 1.3, 0.1); // super bright yellow
    vec3 yellow2 = vec3(1.0, 0.8, 0.0); // deep yellow
    vec3 bg = vec3(0.22, 0.18, 0.01); // brighter background

    // Flash effect: strong pulse with BPM
    float flash = 0.7 + 0.7 * pow(sin(time * bpm * 1.5), 12.0);

    // Creepy flicker, more intense
    float flicker = 0.93 + 0.15 * fract(sin(dot(uv, vec2(12.9898,78.233)) + t * 8.0) * 43758.5453);

    // Wave mask, more contrast
    float mask = smoothstep(0.08, 0.85, abs(wave));
    vec3 color = mix(bg, mix(yellow1, yellow2, 0.5 + 0.5 * sin(t + wave * 2.7)), mask);
    color *= flicker * flash;
    color = clamp(color, 0.0, 1.0);

    outputColor = vec4(color, 1.0);
}
