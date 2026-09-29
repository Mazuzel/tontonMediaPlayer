#pragma once

#include "ofMain.h"

#include <map>
#include <memory>
#include <set>

// Shaders by name for the layers: the app's built-in ones (bg_*, compiled from sources in
// shaderLibrary.cpp) or data/shaders/<name>.frag. Compiled once, then cached.
// Uniforms given to layer shaders: resolution, time (song seconds), beat (song beats), bpm, screenId.
class ShaderLibrary
{
public:
    // nullptr if the shader doesn't exist or doesn't compile (logged once)
    ofShader* get(const std::string& name);

    // outline of transparent images (see LayerOutline); uniforms: seed, style, thickness, beat
    ofShader* outline();

private:
    ofShader* compileBuiltin(const std::string& name, const char* fragmentSource);

    std::map<std::string, std::unique_ptr<ofShader>> m_shaders;
    std::set<std::string> m_failed;
};
