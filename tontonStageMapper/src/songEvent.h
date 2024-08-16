#pragma once

struct songEvent {
    long tick; // duration of the part, in terms of tick count
    string programName;
    float bpm;
    string shader;
};
