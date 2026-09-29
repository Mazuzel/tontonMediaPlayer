#include "layers.h"

namespace
{
    float hash(float x)
    {
        return glm::fract(sin(x * 12.9898f) * 43758.5453f);
    }
}

LayerTransform layerMotion(LayerMotion motion, float amount, float beat, int screenId)
{
    LayerTransform t;
    float phase = glm::fract(beat);  // 0 on each beat
    switch (motion)
    {
        case LayerMotion::Bounce:  // a hop on each beat
            t.offset.y = -0.10f * amount * sin(glm::pi<float>() * phase);
            break;
        case LayerMotion::Pulse:  // swells on the beat, then relaxes
            t.scale = 1.0f + 0.15f * amount * exp(-6.0f * phase);
            break;
        case LayerMotion::Wobble:  // swing over two beats, each screen its own way
            t.rotationDeg = 10.0f * amount * sin(glm::pi<float>() * beat + screenId);
            break;
        case LayerMotion::Shake:  // a dry jolt on the beat
        {
            float strength = amount * exp(-10.0f * phase);
            float seed = floor(beat) * 7.0f + screenId * 13.0f;
            t.offset = glm::vec2(hash(seed) - 0.5f, hash(seed + 1.0f) - 0.5f) * 0.12f * strength;
            t.rotationDeg = (hash(seed + 2.0f) - 0.5f) * 12.0f * strength;
            break;
        }
        case LayerMotion::Drift:  // slow wandering
            t.offset = 0.08f * amount * glm::vec2(sin(glm::two_pi<float>() * beat / 16.0f + screenId),
                                                   cos(glm::two_pi<float>() * beat / 12.0f + 2.0f * screenId));
            break;
        case LayerMotion::None:
            break;
    }
    return t;
}

LayerType parseLayerType(const std::string& text)
{
    if (text == "clips") return LayerType::Clips;
    if (text == "clip") return LayerType::MainClip;
    return LayerType::Shader;
}

LayerMotion parseLayerMotion(const std::string& text)
{
    if (text == "bounce") return LayerMotion::Bounce;
    if (text == "pulse") return LayerMotion::Pulse;
    if (text == "wobble") return LayerMotion::Wobble;
    if (text == "shake") return LayerMotion::Shake;
    if (text == "drift") return LayerMotion::Drift;
    if (!text.empty()) ofLogWarning("layers") << "unknown motion: " << text;
    return LayerMotion::None;
}

LayerOutline parseLayerOutline(const std::string& text)
{
    if (text == "punk") return LayerOutline::Punk;
    if (text == "collage") return LayerOutline::Collage;
    if (!text.empty()) ofLogWarning("layers") << "unknown outline: " << text;
    return LayerOutline::None;
}

ofBlendMode parseLayerBlend(const std::string& text)
{
    if (text == "add") return OF_BLENDMODE_ADD;
    if (text == "multiply") return OF_BLENDMODE_MULTIPLY;
    if (text == "screen") return OF_BLENDMODE_SCREEN;
    if (!text.empty() && text != "normal") ofLogWarning("layers") << "unknown blend: " << text;
    return OF_BLENDMODE_ALPHA;
}
