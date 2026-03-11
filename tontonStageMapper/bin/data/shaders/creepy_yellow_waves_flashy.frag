#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Exaggerated, fast, flashy yellow waves shader (variant)
void main()
{
    vec2 uv = (gl_FragCoord.xy - 0.5 * resolution.xy) / resolution.y;
    float t = time * 8.0; // much faster
    float bpmPulse = 0.5 + 0.5 * sin(time * bpm * 0.3);

    // Compose more intense yellow waves with extra harmonics
    float w1 = sin(uv.y * 14.0 + t * 2.5 + cos(uv.x * 3.5 + t * 1.5));
    float w2 = sin(uv.y * 22.0 - t * 3.2 + cos(uv.x * 5.0 - t * 1.3));
    float w3 = sin(uv.y * 30.0 + t * 4.1 + cos(uv.x * 7.0 + t * 2.3));
    float w4 = sin(uv.y * 40.0 - t * 5.0 + cos(uv.x * 9.0 - t * 3.1));
    float w5 = sin(uv.y * 60.0 + t * 7.0 + cos(uv.x * 13.0 + t * 5.0));
    float wave = (w1 + w2 + w3 + w4 + w5) / 5.0;

    // Yellow color palette, more intense
    vec3 yellow1 = vec3(1.7, 1.5, 0.1); // super bright yellow
    vec3 yellow2 = vec3(1.1, 0.9, 0.0); // deep yellow
    vec3 bg = vec3(0.28, 0.22, 0.01); // brighter background

    // Flash effect: strong pulse with BPM
    float flash = 0.7 + 0.8 * pow(sin(time * bpm * 1.7), 14.0);

    // Creepy flicker, more intense
    float flicker = 0.91 + 0.18 * fract(sin(dot(uv, vec2(12.9898,78.233)) + t * 10.0) * 43758.5453);

    // Wave mask, more contrast
    float mask = smoothstep(0.07, 0.9, abs(wave));
    vec3 color = mix(bg, mix(yellow1, yellow2, 0.5 + 0.5 * sin(t + wave * 3.1)), mask);
    color *= flicker * flash;
    color = clamp(color, 0.0, 1.0);

    outputColor = vec4(color, 1.0);
}
