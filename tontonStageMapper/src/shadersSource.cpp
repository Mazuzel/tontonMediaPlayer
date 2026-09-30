#include "shadersSource.h"

void ShadersSource::setup(std::vector<songEvent> songEvents, ShaderLibrary& library)
{
    m_currentSongPartIndex = 0;
    m_shaders.clear();
    m_builtins.clear();
    m_events.clear();

    for (auto event : songEvents) {
        shaderEvent e;
        e.tick = event.tick;
        e.bpm = event.bpm;
        // e.textureInput = event.textureInput;
        if (ofShader* builtin = library.builtin(event.shader))
        {
            m_builtins[event.shader] = builtin;
            e.shader = event.shader;
        }
        else if (m_shaders.find(event.shader) != m_shaders.end()) {
            // shader already loaded
            e.shader = event.shader;
        }
        else if (!event.shader.empty())  // song parts without shader keep the default
        {
            // try to load it
            try
            {
                ofShader shader;
                bool success = shader.load("shaders/default_150.vert", "shaders/" + event.shader + ".frag");
                if (success)
                {
                    m_shaders.insert({ event.shader, shader });
                    e.shader = event.shader;
                }
            }
            catch (const std::exception& e) {
                ofLog() << "could not load shader: " << event.shader << e.what();
            }
        }
        m_events.push_back(e);
    }
}

int ShadersSource::partIndexAt(int ticks)
{
    // recomputed from the ticks every time: jumps backward (part changes by MIDI) are followed too
    int index = 0;
    while (index + 1 < (int)m_events.size() && ticks >= m_events[index + 1].tick) index++;
    if (index != m_currentSongPartIndex)
    {
        m_currentSongPartIndex = index;
        ofLog() << "shaders: song part " << index;
    }
    return index;
}

void ShadersSource::draw(int targetWidth, int targetHeight, int ticks, float time, int screenId)
{
    ofShader* shader = getCurrentShader(ticks);
    if (shader == nullptr) return;

    const shaderEvent& event = m_events[m_currentSongPartIndex];
    ofSetColor(255);
    shader->begin();
    shader->setUniform1f("time", time);
    shader->setUniform1f("bpm", event.bpm);
    shader->setUniform2f("resolution", targetWidth, targetHeight);
    shader->setUniform1i("screenId", screenId);
    ofDrawRectangle(0, 0, targetWidth, targetHeight);
    shader->end();
}

ofShader* ShadersSource::getCurrentShader(int ticks)
{
    if (m_events.empty()) return nullptr;
    const std::string& name = m_events[partIndexAt(ticks)].shader;
    if (name.empty()) return nullptr;
    auto builtin = m_builtins.find(name);
    if (builtin != m_builtins.end()) return builtin->second;
    auto itr = m_shaders.find(name);
    return itr != m_shaders.end() ? &itr->second : nullptr;
}
