#pragma once

// Fullscreen "giant TV" look: the whole projection becomes one CRT, without any frame hiding the clip.
// Owned by the app (not a song asset), so its sources live here rather than in the data folder.
// Scanlines use a fixed count so the look doesn't depend on the FBO size.

static const char* kCrtVertexShader = R"(
#version 150

uniform mat4 modelViewProjectionMatrix;

in vec4 position;
in vec2 texcoord;

out vec2 varyingtexcoord;

void main()
{
    varyingtexcoord = texcoord;
    gl_Position = modelViewProjectionMatrix * position;
}
)";

static const char* kCrtFragmentShader = R"(
#version 150

in vec2 varyingtexcoord;
uniform sampler2DRect texture0;
uniform vec2 resolution;
uniform float time;
uniform int screenId;     // de-synchronizes the small screens of the wall
uniform float intensity;  // 0: untouched image, 1: strong CRT
uniform float wear;       // 1: each TV of the wall alters the colors its own way, 0: neutral (fullscreen giant TV)

out vec4 outputColor;

const float kPi = 3.14159265;

float hash(float n)
{
    return fract(sin(n * 12.9898 + 4.1414) * 43758.5453);
}

void main()
{
    vec2 uv = varyingtexcoord / resolution;
    float phase = 0.37 * float(screenId);

    // tube curvature
    vec2 centered = uv * 2.0 - 1.0;
    centered *= 1.0 + 0.08 * intensity * dot(centered.yx, centered.yx);
    uv = centered * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
    {
        outputColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // chromatic aberration, stronger towards the edges
    vec2 shift = vec2(2.0 * intensity * (0.3 + length(centered)), 0.0);
    vec2 texel = uv * resolution;
    vec3 color;
    color.r = texture(texture0, texel + shift).r;
    color.g = texture(texture0, texel).g;
    color.b = texture(texture0, texel - shift).b;

    // a worn tube, different on each TV: a light color cast, a bit washed out (less saturated, lifted
    // blacks), so the same visual repeated on the wall looks like it plays on real, distinct sets
    float id = float(screenId);
    vec3 tint = 1.0 + 0.18 * (vec3(hash(id), hash(id + 17.0), hash(id + 31.0)) - 0.5);
    tint /= dot(tint, vec3(0.299, 0.587, 0.114));  // same brightness
    float washout = 0.08 + 0.12 * hash(id + 47.0);
    float lift = 0.015 + 0.025 * hash(id + 59.0);
    float luma = dot(color, vec3(0.299, 0.587, 0.114));
    vec3 worn = mix(color, vec3(luma), washout) * tint;
    worn = worn * (1.0 - lift) + lift;
    color = mix(color, worn, wear * intensity);

    // scanlines: one line every 3 fbo pixels, at most 270 (no moire on small screens);
    // brightness compensated so the mean level is unchanged
    float lines = min(270.0, resolution.y / 3.0);
    float scan = 0.5 + 0.5 * sin(uv.y * lines * 2.0 * kPi);
    float scanDepth = 0.3 * intensity;
    color *= (1.0 - scanDepth * scan) / (1.0 - 0.5 * scanDepth);

    // slow rolling brighter band and flicker
    float roll = fract(uv.y - 0.12 * time + phase);
    float band = smoothstep(0.0, 0.08, roll) * (1.0 - smoothstep(0.08, 0.2, roll));
    color *= 1.0 + 0.08 * intensity * band;
    color *= 1.0 - 0.02 * intensity * sin(time * 37.0 + phase) * sin(time * 11.0);

    // vignette, only towards the edges
    float edge = smoothstep(0.5, 1.4, length(centered));
    color *= 1.0 - 0.35 * intensity * edge;

    outputColor = vec4(color, 1.0);
}
)";
