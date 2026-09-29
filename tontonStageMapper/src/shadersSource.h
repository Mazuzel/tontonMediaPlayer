#pragma once

#include "ofMain.h"
#include <map>

#include "songEvent.h"

struct shaderEvent {
	long tick; // tick at which the part triggers
	float bpm;
	string shader;
    bool textureInput;
};

class ShadersSource {
public:
	void setup(std::vector<songEvent> songEvents);
	void draw(int targetWidth, int targetHeight, int ticks, float time, int screenId /*, ofTexture* tex*/);
    // the shader of the song part at these ticks, nullptr if none
    ofShader* getCurrentShader(int ticks);

private:
	int partIndexAt(int ticks);

	std::map<std::string, ofShader> m_shaders;
	std::vector<shaderEvent> m_events;
	int m_currentSongPartIndex = 0;
};
