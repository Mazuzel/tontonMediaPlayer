#pragma once

#include "ofMain.h"

#include <map>
#include <memory>
#include <set>

// Shaders by name: the app's built-in ones (bad_tv, bg_*, compiled from sources in shaderLibrary.cpp)
// or data/shaders/<name>.frag. A built-in wins over a data file of the same name. Compiled once, then cached.
// Uniforms given to layer shaders: resolution, time (song seconds), beat (song beats), bpm, screenId.
class ShaderLibrary
{
public:
    // nullptr if the shader doesn't exist or doesn't compile (logged once)
    ofShader* get(const std::string& name);

    // a built-in shader only; nullptr if the name isn't one
    ofShader* builtin(const std::string& name);

    // outline of transparent images (see LayerOutline); uniforms: seed, style, thickness, beat
    ofShader* outline();

    // green screen made transparent (see LayerInfo::key)
    ofShader* key();

private:
    ofShader* compileBuiltin(const std::string& name, const char* fragmentSource);

    std::map<std::string, std::unique_ptr<ofShader>> m_shaders;
    std::set<std::string> m_failed;
};
