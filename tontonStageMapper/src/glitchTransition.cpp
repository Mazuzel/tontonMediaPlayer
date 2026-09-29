#include "glitchTransition.h"

namespace
{
    const float kDurationSeconds = 1.0f;
    const float kAttack = 0.1f;  // share of the duration spent ramping up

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

    const char* kFragmentShader = R"(
#version 150

in vec2 varyingtexcoord;
uniform sampler2DRect current;   // this frame's output
uniform sampler2DRect previous;  // last glitched image (the previous song at the start)
uniform float amount;            // 0..1 envelope
uniform float seed;              // changes every few frames

out vec4 outputColor;

float hash(vec2 p)
{
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

void main()
{
    vec2 px = varyingtexcoord;

    // horizontal tearing: bands of rows shifted sideways
    float row = floor(px.y / 8.0);
    float torn = step(1.0 - 0.35 * amount, hash(vec2(row, seed)));
    vec2 p = px + vec2(torn * (hash(vec2(row, seed + 1.0)) - 0.5) * 160.0 * amount, 0.0);

    // color split
    float split = 8.0 * amount;
    vec3 color;
    color.r = texture(current, p + vec2(split, 0.0)).r;
    color.g = texture(current, p).g;
    color.b = texture(current, p - vec2(split, 0.0)).b;

    // mosh: some blocks keep the previous image, drifting a little in a direction of their own,
    // so the old picture smears over the new one
    vec2 block = floor(px / 24.0);
    if (hash(block + seed * 0.37) < 0.6 * amount)
    {
        vec2 drift = (vec2(hash(block + 1.7), hash(block + 3.1)) - 0.5) * 14.0 * amount;
        color = texture(previous, px + drift).rgb;
    }

    // snow
    color += (hash(px + seed * 13.0) - 0.5) * 0.3 * amount;

    outputColor = vec4(color, 1.0);
}
)";
}

void GlitchTransition::setup(int width, int height)
{
    m_shaderLoaded = m_shader.setupShaderFromSource(GL_VERTEX_SHADER, kVertexShader)
        && m_shader.setupShaderFromSource(GL_FRAGMENT_SHADER, kFragmentShader)
        && m_shader.bindDefaults()
        && m_shader.linkProgram();
    m_buffers.at(0).allocate(width, height, GL_RGBA);
    m_buffers.at(1).allocate(width, height, GL_RGBA);
}

void GlitchTransition::start(ofFbo& lastOutput)
{
    if (m_active || !m_shaderLoaded) return;
    m_active = true;
    m_startTime = ofGetElapsedTimef();
    m_frame = 0;

    for (int i = 0; i < 2; i++)
    {
        m_buffers.at(i).begin();
        ofClear(0);
        lastOutput.draw(0, 0, m_buffers.at(i).getWidth(), m_buffers.at(i).getHeight());
        m_buffers.at(i).end();
    }
}

ofFbo& GlitchTransition::apply(ofFbo& output)
{
    if (!m_active) return output;

    float t = (ofGetElapsedTimef() - m_startTime) / kDurationSeconds;
    if (t >= 1.0f)
    {
        m_active = false;
        return output;
    }
    float amount = t < kAttack ? t / kAttack : pow(1.0f - (t - kAttack) / (1.0f - kAttack), 1.5f);

    ofFbo& target = m_buffers.getTarget();
    target.begin();
    ofClear(0);
    m_shader.begin();
    m_shader.setUniformTexture("current", output.getTexture(), 1);
    m_shader.setUniformTexture("previous", m_buffers.getSource().getTexture(), 2);
    m_shader.setUniform1f("amount", amount);
    m_shader.setUniform1f("seed", (float)(m_frame / 3));  // blocks hold for 3 frames
    output.draw(0, 0, target.getWidth(), target.getHeight());
    m_shader.end();
    target.end();
    m_buffers.swap();
    m_frame++;

    return m_buffers.getSource();
}
