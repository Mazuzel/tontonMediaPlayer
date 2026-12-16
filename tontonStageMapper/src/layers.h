#pragma once

#include "ofMain.h"

// A programme (see programme.h) is a stack of layers, drawn in order into every screen (a TV of the
// wall, or the single fullscreen surface):
//
//   <programme name="Verse">
//       <layer type="clip" from="64.5"/>
//       <layer type="shader" name="bg_pulse"/>
//       <layer type="clips" files="flotte_cut,lasers_cut" fit="contain" size="0.8" motion="bounce" outline="punk"/>
//       <layer type="clips" files="gerard_cut" screens="odd" start="8" end="30"/>
//       <layer type="clip" file="clip/gerard_green.mp4" key="1"/>
//       <layer type="shader" name="bg_strobe" blend="add" start="16" end="32"/>
//       <layer type="filter" name="fx_tear" start="28" end="32"/>
//   </programme>

// Filter: a shader of data/shaders that reworks the image drawn by the layers before it (tex0), and can
// read the image shown on the previous frame (previous): glitches, feedback, datamosh-like smears
enum class LayerType { Shader, Clips, MainClip, Filter };
enum class LayerFit { Cover, Contain, Stretch };
enum class LayerMotion { None, Bounce, Pulse, Wobble, Shake, Drift };
enum class LayerOutline { None, Punk, Collage };

struct LayerInfo
{
    LayerType type = LayerType::Shader;
    std::string shader;             // shader / filter: built-in (bg_*) or data/shaders/<name>.frag
    std::vector<std::string> clips; // clips: paths of the clips (songs/<Song>/clips/<file>), spread over the screens
    std::string video;              // clip: path of the video (songs/<Song>/clip/clip.mp4 by default)
    float fromSeconds = 0.0f;       // clip: position in the video at the start of the part, or with
    bool followSong = true;         // no "from": the time in the song (+ the song's offset, in fromSeconds)
    uint32_t fps = 6;               // clips: image sequence rate
    float reaffectEvery = 0;        // clips: beats between rotations of the clips over the screens (0: never)
    LayerFit fit = LayerFit::Cover; // clips / clip: fill the screen (cropped), "contain": whole image (cut-out
                                    // objects), "stretch": the whole image stretched to the screen
    float size = 1.0f;              // clips / clip: size relative to the fitted size
    ofBlendMode blend = OF_BLENDMODE_ALPHA;
    LayerMotion motion = LayerMotion::None;
    float amount = 1.0f;            // motion amplitude, filter strength
    std::vector<int> screens;       // screens showing the layer: "even", "odd" or "0,2,4" (empty: all)
    bool evenScreens = false;
    bool oddScreens = false;
    float startBeat = 0.0f;         // shown from / until these beats, counted from the start of the part
    float endBeat = -1.0f;          // (-1: until the end of the part)
    LayerOutline outline = LayerOutline::None;
    bool key = false;               // clip / clips: the green of a green screen made transparent (key="1"):
                                    // the layers before show through. Wins over outline
    float zapSeconds = 0.15f;       // static noise before the layer starts or its clips rotate (0: straight cut)
};

// placement of a moving layer, computed from the beat position: a replay or a jump gives the same motion
struct LayerTransform
{
    glm::vec2 offset {0, 0};  // in screen sizes
    float scale = 1.0f;
    float rotationDeg = 0.0f;
};

LayerTransform layerMotion(LayerMotion motion, float amount, float beat, int screenId);

// a beat position or duration: "12", "12.5", "3/8" or "12+3/8"
float parseBeats(const std::string& text, float defaultValue);

// named lists of clips, from the <groups> of a song's programmes: usable in files="...", and in other groups
using ClipGroups = std::map<std::string, std::vector<std::string>>;
std::vector<std::string> expandClipGroups(const std::string& files, const ClipGroups& groups);

void parseLayerScreens(const std::string& text, LayerInfo& layer);
bool layerShownOnScreen(const LayerInfo& layer, int screenId);

LayerType parseLayerType(const std::string& text);
LayerMotion parseLayerMotion(const std::string& text);
LayerOutline parseLayerOutline(const std::string& text);
LayerFit parseLayerFit(const std::string& text);
ofBlendMode parseLayerBlend(const std::string& text);
