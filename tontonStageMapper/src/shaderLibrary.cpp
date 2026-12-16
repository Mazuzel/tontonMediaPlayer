#include "shaderLibrary.h"

namespace
{
    const char* kVertexShader = R"(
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

    // static noise of a detuned CRT TV: the default image of a screen with nothing to show, and a shader
    // usable by name. Each grain gets a new random value on every frame (24 per second), from an integer
    // hash: the noise looks the same after hours (a float noise fed with the growing time loses precision
    // and stretches into horizontal lines). Uniforms: resolution, time (s), screenId
    const char* kBadTv = R"(
#version 150
uniform vec2 resolution;
uniform float time;
uniform int screenId;
out vec4 outputColor;

uint hash(uint x)
{
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

void main()
{
    // grains of the same size relative to the screen: 1 pixel on a TV of the wall (400 px),
    // 3 pixels on the fullscreen surface (1080 px), not a finer, aliasing noise
    float grain = max(1.0, floor(resolution.y / 360.0));
    uvec2 pixel = uvec2(gl_FragCoord.xy / grain);
    uint frame = uint(time * 24.0);
    uint h = hash(pixel.x + hash(pixel.y + hash(frame + hash(uint(screenId)))));
    float u = float(h) / 4294967295.0;

    // tan of a uniform angle: half of the grains black, the others from dim to saturated sparks
    float t = tan(3.14159265 * (u - 0.5));

    // a color cast per screen
    float screenVal = mod(float(screenId), 5.0) / 5.0;
    vec3 tint = vec3(0.1 + 0.3 * (screenVal - 0.2), 0.3 + 0.4 * (screenVal - 1.0), 0.3 + 0.2 * screenVal);
    outputColor = vec4(clamp(tint * t, 0.0, 1.0), 1.0);
}
)";

    // --- backgrounds: resolution, time (s), beat (song beats), screenId

    // rings flowing out of the center, one per beat, flashing on the beat; colors change every bar
    const char* kBgPulse = R"(
#version 150
uniform vec2 resolution;
uniform float beat;
uniform int screenId;
out vec4 outputColor;

vec3 palette(float i)
{
    int k = int(mod(i, 4.0));
    if (k == 0) return vec3(1.0, 0.1, 0.55);
    if (k == 1) return vec3(1.0, 0.85, 0.1);
    if (k == 2) return vec3(0.1, 0.9, 1.0);
    return vec3(1.0, 0.45, 0.05);
}

void main()
{
    vec2 p = gl_FragCoord.xy / resolution - 0.5;
    p.x *= resolution.x / resolution.y;
    float bar = floor(beat / 4.0);
    float kick = exp(-5.0 * fract(beat));
    float rings = 0.5 + 0.5 * sin(length(p) * 18.0 - beat * 6.2831853);
    vec3 color = mix(palette(bar + 1.0 + float(screenId)) * 0.2, palette(bar), smoothstep(0.35, 0.65, rings));
    outputColor = vec4(color * (0.55 + 0.6 * kick), 1.0);
}
)";

    // a flash on each beat, stronger on the first beat of the bar: meant to be used with blend="add"
    const char* kBgStrobe = R"(
#version 150
uniform float beat;
out vec4 outputColor;

void main()
{
    float downbeat = mod(floor(beat), 4.0) == 0.0 ? 1.0 : 0.55;
    float flash = downbeat * exp(-9.0 * fract(beat));
    outputColor = vec4(vec3(flash), 1.0);
}
)";

    // diagonal stripes sliding on, jumping a notch on each beat; colors change every two bars
    const char* kBgStripes = R"(
#version 150
uniform vec2 resolution;
uniform float beat;
uniform int screenId;
out vec4 outputColor;

void main()
{
    vec2 uv = gl_FragCoord.xy / resolution.y;
    float step = floor(beat) + smoothstep(0.0, 0.25, fract(beat));  // quick move on the beat, then still
    float s = (uv.x + uv.y) * 7.0 + step * 0.5 + float(screenId) * 0.3;
    float pair = mod(floor(beat / 8.0), 3.0);
    vec3 a = pair == 0.0 ? vec3(0.1, 0.1, 0.1) : pair == 1.0 ? vec3(0.95, 0.1, 0.4) : vec3(0.1, 0.2, 0.9);
    vec3 b = pair == 0.0 ? vec3(1.0, 0.85, 0.1) : pair == 1.0 ? vec3(0.1, 0.1, 0.1) : vec3(1.0, 0.95, 0.9);
    outputColor = vec4(mod(floor(s), 2.0) == 0.0 ? a : b, 1.0);
}
)";

    // shared by the diffuse backgrounds: value noise and fractal noise
    #define NOISE_FUNCTIONS R"(
float hash(vec2 p)
{
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

float noise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

float fbm(vec2 p)
{
    float value = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 5; i++)
    {
        value += amplitude * noise(p);
        p *= 2.03;
        amplitude *= 0.5;
    }
    return value;
}
)"

    // a dark room lit only by a TV off screen: diffuse cold light flickering, changing "scene" every
    // two beats, blurry shadows drifting, grain and vignette; a slight light bump on each beat
    const char* kBgTvGlow = "#version 150\n"
        "uniform vec2 resolution;\nuniform float time;\nuniform float beat;\nuniform int screenId;\nout vec4 outputColor;\n"
        NOISE_FUNCTIONS R"(
vec3 tvLight(float k)
{
    int i = int(mod(floor(k * 4.0), 4.0));
    if (i == 0) return vec3(0.35, 0.55, 1.0);   // cold blue
    if (i == 1) return vec3(0.55, 0.95, 0.6);   // sickly green
    if (i == 2) return vec3(0.95, 0.92, 0.8);   // dirty white
    return vec3(0.6, 0.4, 0.85);                // bruise purple
}

void main()
{
    vec2 uv = gl_FragCoord.xy / resolution;
    vec2 p = uv - 0.5;
    p.x *= resolution.x / resolution.y;
    float id = float(screenId);

    float scene = floor(beat / 2.0 + id * 0.37);
    vec3 light = mix(tvLight(hash(vec2(scene, id))), tvLight(hash(vec2(scene + 1.0, id))), smoothstep(0.85, 1.0, fract(beat / 2.0 + id * 0.37)));
    float flicker = 0.75 + 0.25 * noise(vec2(time * 9.0, id * 3.1));

    vec2 source = vec2(0.2 * sin(time * 0.3 + id), -0.6);
    float glow = exp(-2.0 * length(p - source));
    float shadows = fbm(p * 2.2 + vec2(time * 0.05, time * 0.03) + id);

    vec3 color = light * glow * flicker * (0.45 + 0.8 * shadows);
    color *= 1.0 + 0.2 * exp(-6.0 * fract(beat));
    color += (hash(gl_FragCoord.xy + fract(time * 13.0) * 97.0) - 0.5) * 0.09;
    color *= smoothstep(1.15, 0.3, length(p));
    outputColor = vec4(max(color, 0.0), 1.0);
}
)";

    // grime: organic stains crawling in a sickly palette, "breathing" on each bar, worn VHS bands,
    // scratches, dust and grain
    const char* kBgGrime = "#version 150\n"
        "uniform vec2 resolution;\nuniform float time;\nuniform float beat;\nuniform int screenId;\nout vec4 outputColor;\n"
        NOISE_FUNCTIONS R"(
void main()
{
    vec2 uv = gl_FragCoord.xy / resolution;
    vec2 p = uv * vec2(resolution.x / resolution.y, 1.0) + float(screenId) * 1.7;

    // worn VHS: a slow band shifting the picture sideways
    float band = smoothstep(0.08, 0.0, abs(fract(uv.y * 0.5 - time * 0.07) - 0.5));
    p.x += band * 0.04 * sin(time * 20.0);

    float stains = fbm(p * 2.5 + vec2(0.0, time * 0.04));
    float mold = fbm(p * 5.0 - vec2(time * 0.02, 0.0));
    vec3 brown = vec3(0.12, 0.09, 0.06);
    vec3 olive = vec3(0.36, 0.38, 0.12);
    vec3 mustard = vec3(0.68, 0.56, 0.15);
    vec3 pink = vec3(0.62, 0.36, 0.42);
    vec3 color = mix(brown, olive, smoothstep(0.3, 0.7, stains));
    color = mix(color, mustard, smoothstep(0.62, 0.8, mold) * 0.7);
    color = mix(color, pink, smoothstep(0.7, 0.85, fbm(p * 3.0 + 4.2)) * 0.6);

    // breathing on each bar
    float breath = pow(sin(3.14159265 * fract(beat / 4.0)), 2.0);
    color = (color - 0.25) * (1.0 + 0.35 * breath) + 0.25;

    color *= 1.0 - 0.35 * band;
    float scratch = step(0.996, hash(vec2(floor(uv.x * 240.0), floor(time * 12.0))));
    float dust = step(0.9985, hash(floor(gl_FragCoord.xy / 2.0) + floor(time * 12.0)));
    color += (scratch + dust) * 0.35;
    color += (hash(gl_FragCoord.xy + fract(time * 7.0) * 53.0) - 0.5) * 0.1;
    outputColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
)";

    // --- outline of a transparent image drawn through it (OF binds the drawn texture as src_tex_unit0)
    // style 1 "punk": colored border changing on each beat + black edge
    // style 2 "collage": white border + drop shadow
    // the border radius is jittered a few times per second: a hand drawn, "boiling" line
    const char* kOutline = R"(
#version 150
in vec2 varyingtexcoord;
uniform sampler2DRect src_tex_unit0;
uniform float seed;
uniform int style;
uniform float thickness;
uniform float beat;
out vec4 outputColor;

float hash(vec2 p)
{
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

float alphaAround(vec2 at, float radius, float jitter)
{
    float around = 0.0;
    for (int i = 0; i < 12; i++)
    {
        float angle = 6.2831853 * float(i) / 12.0;
        float r = radius * (1.0 - jitter + 2.0 * jitter * hash(vec2(float(i), seed)));
        around = max(around, texture(src_tex_unit0, at + vec2(cos(angle), sin(angle)) * r).a);
    }
    return around;
}

void main()
{
    vec4 color = texture(src_tex_unit0, varyingtexcoord);
    float border = alphaAround(varyingtexcoord, thickness, 0.25);

    vec3 borderColor = vec3(1.0);
    if (style == 1)
    {
        int k = int(mod(floor(beat), 4.0));
        borderColor = k == 0 ? vec3(1.0, 0.1, 0.55) : k == 1 ? vec3(1.0, 0.9, 0.1) : k == 2 ? vec3(0.1, 0.95, 1.0) : vec3(1.0, 1.0, 1.0);
        // black edge between the border and the image
        float edge = alphaAround(varyingtexcoord, thickness * 0.35, 0.0);
        borderColor = mix(borderColor, vec3(0.0), smoothstep(0.3, 0.7, edge) * (1.0 - color.a));
    }

    vec4 result = vec4(mix(borderColor, color.rgb, color.a), max(color.a, border));

    if (style == 2)
    {
        float shadow = 0.6 * texture(src_tex_unit0, varyingtexcoord + vec2(-thickness, thickness) * 1.2).a;
        result = vec4(result.rgb * result.a, result.a) + vec4(0.0, 0.0, 0.0, shadow) * (1.0 - result.a);
        result.rgb /= max(result.a, 0.001);
    }
    outputColor = result;
}
)";

    // --- green screen keying of an image drawn through it (OF binds the drawn texture as src_tex_unit0).
    // How green a pixel is: its green above the most of its red and blue. Flat green background: gone;
    // the soft edges (and the green the video compression smears around them) half transparent, their
    // green brought down to the most of red and blue, so no green fringe is left around the figure
    const char* kKey = R"(
#version 150
in vec2 varyingtexcoord;
uniform sampler2DRect src_tex_unit0;
out vec4 outputColor;

void main()
{
    vec4 color = texture(src_tex_unit0, varyingtexcoord);
    float green = color.g - max(color.r, color.b);
    float alpha = 1.0 - smoothstep(0.25, 0.55, green);
    color.g = mix(color.g, min(color.g, max(color.r, color.b)), smoothstep(0.1, 0.3, green));
    outputColor = vec4(color.rgb, color.a * alpha);
}
)";
}

ofShader* ShaderLibrary::compileBuiltin(const std::string& name, const char* fragmentSource)
{
    auto shader = std::make_unique<ofShader>();
    bool ok = shader->setupShaderFromSource(GL_VERTEX_SHADER, kVertexShader)
        && shader->setupShaderFromSource(GL_FRAGMENT_SHADER, fragmentSource)
        && shader->bindDefaults()
        && shader->linkProgram();
    if (!ok)
    {
        ofLogError("shaders") << "built-in shader " << name << " doesn't compile";
        m_failed.insert(name);
        return nullptr;
    }
    ofShader* result = shader.get();
    m_shaders[name] = std::move(shader);
    return result;
}

ofShader* ShaderLibrary::builtin(const std::string& name)
{
    const char* source = name == "bad_tv" ? kBadTv
        : name == "bg_pulse" ? kBgPulse
        : name == "bg_strobe" ? kBgStrobe
        : name == "bg_stripes" ? kBgStripes
        : name == "bg_tv_glow" ? kBgTvGlow
        : name == "bg_grime" ? kBgGrime
        : nullptr;
    if (source == nullptr || m_failed.count(name)) return nullptr;
    auto itr = m_shaders.find(name);
    if (itr != m_shaders.end()) return itr->second.get();
    return compileBuiltin(name, source);
}

ofShader* ShaderLibrary::get(const std::string& name)
{
    auto itr = m_shaders.find(name);
    if (itr != m_shaders.end()) return itr->second.get();
    if (name.empty() || m_failed.count(name)) return nullptr;

    if (ofShader* shader = builtin(name)) return shader;
    if (m_failed.count(name)) return nullptr;  // a built-in that doesn't compile

    auto shader = std::make_unique<ofShader>();
    if (!shader->load("shaders/default_150.vert", "shaders/" + name + ".frag"))
    {
        ofLogError("shaders") << "shader " << name << " not found in the built-ins nor in data/shaders";
        m_failed.insert(name);
        return nullptr;
    }
    ofShader* result = shader.get();
    m_shaders[name] = std::move(shader);
    return result;
}

ofShader* ShaderLibrary::outline()
{
    auto itr = m_shaders.find("outline");
    if (itr != m_shaders.end()) return itr->second.get();
    if (m_failed.count("outline")) return nullptr;
    return compileBuiltin("outline", kOutline);
}

ofShader* ShaderLibrary::key()
{
    auto itr = m_shaders.find("key");
    if (itr != m_shaders.end()) return itr->second.get();
    if (m_failed.count("key")) return nullptr;
    return compileBuiltin("key", kKey);
}
