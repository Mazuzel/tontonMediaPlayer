#pragma once

struct ClipInfo {
    std::string name;
    unsigned int index;
    unsigned int tickStart;
    unsigned int tickEnd;
    bool loop;
};

struct songEvent {
    long tick; // duration of the part, in terms of tick count
    string programName;
    float bpm;
    std::string shader;
    std::vector<ClipInfo> clips;
    bool extendDisplay = false;
    unsigned int reaffectScreenEvery = 8;
    bool sameClipOnAllScreens = false;
};
