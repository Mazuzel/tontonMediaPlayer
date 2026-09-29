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

ofShader* ShaderLibrary::get(const std::string& name)
{
    auto itr = m_shaders.find(name);
    if (itr != m_shaders.end()) return itr->second.get();
    if (name.empty() || m_failed.count(name)) return nullptr;

    if (name == "bg_pulse") return compileBuiltin(name, kBgPulse);
    if (name == "bg_strobe") return compileBuiltin(name, kBgStrobe);
    if (name == "bg_stripes") return compileBuiltin(name, kBgStripes);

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
