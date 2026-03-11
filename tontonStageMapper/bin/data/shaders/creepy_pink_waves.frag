#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Creepy animated pink waves shader (reset, robust)
void main()
{
    vec2 uv = (gl_FragCoord.xy - 0.5 * resolution.xy) / resolution.y;
    float t = time * 3.0;
    float bpmPulse = 0.5 + 0.5 * sin(time * bpm * 0.1);

    // Compose several pink waves
    float w1 = sin(uv.y * 8.0 + t * 1.2 + cos(uv.x * 2.0 + t * 0.7));
    float w2 = sin(uv.y * 12.0 - t * 1.7 + cos(uv.x * 3.0 - t * 0.5));
    float w3 = sin(uv.y * 16.0 + t * 2.3 + cos(uv.x * 4.0 + t * 1.1));
    float w4 = sin(uv.y * 20.0 - t * 2.9 + cos(uv.x * 5.0 - t * 0.9));
    float wave = (w1 + w2 + w3 + w4) / 4.0;

    // Pink color palette
    vec3 pink1 = vec3(1.0, 0.1, 0.7);
    vec3 pink2 = vec3(0.8, 0.0, 0.5);
    vec3 bg = vec3(0.08, 0.0, 0.12);

    // Creepy flicker
    float flicker = 0.97 + 0.07 * fract(sin(dot(uv, vec2(12.9898,78.233)) + t * 4.0) * 43758.5453);

    // Wave mask
    float mask = smoothstep(0.15, 0.7, abs(wave));
    vec3 color = mix(bg, mix(pink1, pink2, 0.5 + 0.5 * sin(t + wave * 2.0)), mask);
    color *= flicker;
    color = clamp(color, 0.0, 1.0);

    outputColor = vec4(color, 1.0);
}