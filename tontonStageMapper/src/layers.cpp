#include "layers.h"

namespace
{
    float float_hash(float x)
    {
        return glm::fract(sin(x * 12.9898f) * 43758.5453f);
    }

    void expandClipGroup(const std::string& name, const ClipGroups& groups, std::set<std::string>& expanding, std::vector<std::string>& files)
    {
        auto group = groups.find(name);
        // a group listing itself (name="86" files="86") means the clip of the same name
        if (group == groups.end() || expanding.count(name))
        {
            files.push_back(name);
            return;
        }
        expanding.insert(name);
        for (auto& item : group->second) expandClipGroup(item, groups, expanding, files);
        expanding.erase(name);
    }
}

std::vector<std::string> expandClipGroups(const std::string& files, const ClipGroups& groups)
{
    std::vector<std::string> expanded;
    std::set<std::string> expanding;
    for (auto& name : ofSplitString(files, ",", true, true)) expandClipGroup(name, groups, expanding, expanded);
    return expanded;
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
            t.offset = glm::vec2(float_hash(seed) - 0.5f, float_hash(seed + 1.0f) - 0.5f) * 0.12f * strength;
            t.rotationDeg = (float_hash(seed + 2.0f) - 0.5f) * 12.0f * strength;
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

float parseBeats(const std::string& text, float defaultValue)
{
    if (ofTrim(text).empty()) return defaultValue;
    float beats = 0.0f;
    for (auto& term : ofSplitString(text, "+", true, true))
    {
        auto fraction = ofSplitString(term, "/", true, true);
        if (fraction.size() == 2 && ofToFloat(fraction[1]) != 0.0f) beats += ofToFloat(fraction[0]) / ofToFloat(fraction[1]);
        else if (fraction.size() == 1) beats += ofToFloat(fraction[0]);
        else
        {
            ofLogWarning("layers") << "invalid beats: " << text;
            return defaultValue;
        }
    }
    return beats;
}

void parseLayerScreens(const std::string& text, LayerInfo& layer)
{
    if (text == "even") layer.evenScreens = true;
    else if (text == "odd") layer.oddScreens = true;
    else for (auto& index : ofSplitString(text, ",", true, true)) layer.screens.push_back(ofToInt(index));
}

bool layerShownOnScreen(const LayerInfo& layer, int screenId)
{
    if (layer.evenScreens) return screenId % 2 == 0;
    if (layer.oddScreens) return screenId % 2 == 1;
    return layer.screens.empty() || std::count(layer.screens.begin(), layer.screens.end(), screenId) > 0;
}

LayerType parseLayerType(const std::string& text)
{
    if (text == "clips") return LayerType::Clips;
    if (text == "clip") return LayerType::MainClip;
    if (text == "filter") return LayerType::Filter;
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

LayerFit parseLayerFit(const std::string& text)
{
    if (text == "contain") return LayerFit::Contain;
    if (text == "stretch") return LayerFit::Stretch;
    if (!text.empty() && text != "cover") ofLogWarning("layers") << "unknown fit: " << text;
    return LayerFit::Cover;
}

ofBlendMode parseLayerBlend(const std::string& text)
{
    if (text == "add") return OF_BLENDMODE_ADD;
    if (text == "multiply") return OF_BLENDMODE_MULTIPLY;
    if (text == "screen") return OF_BLENDMODE_SCREEN;
    if (!text.empty() && text != "normal") ofLogWarning("layers") << "unknown blend: " << text;
    return OF_BLENDMODE_ALPHA;
}
