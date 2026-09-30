#pragma once

#include "ofMain.h"
#include <map>

#include "songEvent.h"
#include "shaderLibrary.h"

struct shaderEvent {
	long tick; // tick at which the part triggers
	float bpm;
	string shader;
    bool textureInput;
};

class ShadersSource {
public:
	// a part shader is an app built-in (see ShaderLibrary) or data/shaders/<name>.frag, reloaded with the song
	void setup(std::vector<songEvent> songEvents, ShaderLibrary& library);
	void draw(int targetWidth, int targetHeight, int ticks, float time, int screenId /*, ofTexture* tex*/);
    // the shader of the song part at these ticks, nullptr if none
    ofShader* getCurrentShader(int ticks);

private:
	int partIndexAt(int ticks);

	std::map<std::string, ofShader> m_shaders;
	std::map<std::string, ofShader*> m_builtins;
	std::vector<shaderEvent> m_events;
	int m_currentSongPartIndex = 0;
};
