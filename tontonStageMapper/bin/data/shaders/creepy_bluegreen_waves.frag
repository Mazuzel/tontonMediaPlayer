#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Creepy animated blue-green waves shader (inspired by creepy_pink_waves)
void main()
{
    vec2 uv = (gl_FragCoord.xy - 0.5 * resolution.xy) / resolution.y;
    float t = time * 3.0;
    float bpmPulse = 0.5 + 0.5 * sin(time * bpm * 0.1);

    // Compose several blue-green waves
    float w1 = sin(uv.y * 8.0 + t * 1.2 + cos(uv.x * 2.0 + t * 0.7));
    float w2 = sin(uv.y * 12.0 - t * 1.7 + cos(uv.x * 3.0 - t * 0.5));
    float w3 = sin(uv.y * 16.0 + t * 2.3 + cos(uv.x * 4.0 + t * 1.1));
    float w4 = sin(uv.y * 20.0 - t * 2.9 + cos(uv.x * 5.0 - t * 0.9));
    float wave = (w1 + w2 + w3 + w4) / 4.0;

    // Blue-green color palette
    vec3 blue1 = vec3(0.1, 0.7, 1.0);
    vec3 green2 = vec3(0.0, 0.9, 0.6);
    vec3 bg = vec3(0.02, 0.08, 0.10);

    // Creepy flicker
    float flicker = 0.97 + 0.07 * fract(sin(dot(uv, vec2(12.9898,78.233)) + t * 4.0) * 43758.5453);

    // Wave mask
    float mask = smoothstep(0.15, 0.7, abs(wave));
    vec3 color = mix(bg, mix(blue1, green2, 0.5 + 0.5 * sin(t + wave * 2.0)), mask);
    color *= flicker;
    color = clamp(color, 0.0, 1.0);

    outputColor = vec4(color, 1.0);
}
