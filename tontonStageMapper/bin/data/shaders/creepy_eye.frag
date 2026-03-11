#version 150

uniform float time;
uniform vec2 resolution;
uniform float bpm;

out vec4 outputColor;

// Creepy animated eye shader
void main()
{
    vec2 uv = (gl_FragCoord.xy - 0.5 * resolution.xy) / resolution.y;
    float angle = atan(uv.y, uv.x);
    float radius = length(uv);
    
    // Pulsing iris
    float irisPulse = 0.25 + 0.15 * sin(time * 6.0 + sin(time * 0.4));
    float iris = smoothstep(irisPulse + 0.02, irisPulse - 0.02, radius);
    
    // Swirling veins
    float swirl = 0.15 * sin(8.0 * angle + time * 4.0 + 6.0 * radius + sin(time * 2.0 + angle * 2.0));
    float veins = smoothstep(0.35 + swirl, 0.33 + swirl, radius);
    
    // Pupil
    float pupilPulse = 0.08 + 0.02 * sin(time * 6.0);
    float pupil = smoothstep(pupilPulse + 0.01, pupilPulse - 0.01, radius);
    
    // Color shifting
    float colorShift = 0.5 + 0.5 * sin(time * 3.0 + angle * 2.0);
    // Fluo green and pink for punk style
    vec3 fluoGreen = vec3(0.2, 1.0, 0.3);
    vec3 fluoPink = vec3(1.2, 0.0, 0.7);
    vec3 irisColor = mix(fluoGreen, fluoPink, colorShift);
    vec3 veinColor = mix(fluoPink, fluoGreen, colorShift);
    
    vec3 color = vec3(1.2, 1.1, 1.1); // sclera (background) ultra lumineux
    color = mix(color, veinColor, veins);
    color = mix(color, irisColor, iris);
    color = mix(color, vec3(0.0, 0.0, 0.0), pupil);
    // Subtle flicker
    float flicker = 1.0 + 0.1 * fract(sin(dot(uv, vec2(12.9898,78.233)) + time * 20.0) * 43758.5453);
    color *= flicker;
    // Clamp for HDR fluo effect
    color = clamp(color, 0.0, 1.0);
    outputColor = vec4(color, 1.0);
}
