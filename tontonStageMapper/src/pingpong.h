#pragma once

// ping pong buffer
// credit: https://github.com/memo/ofxMSAPingPong/blob/master/src/MSAPingPong.h

    
template<class T>
class PingPong {
public:
    
    PingPong() {
        currentIndex = 0;
    }
    
    T& getTarget() {
        return objects[currentIndex];
    }
    
    T& getSource() {
        return objects[1-currentIndex];
    }
    
    void swap() {
        currentIndex = 1 - currentIndex;
    }
    
    T& at(int i) {
        if (i < 0) i = 0;
        else if (i > 1) i = 1;

        return objects[i];
    }
    
protected:
    T        objects[2];
    int      currentIndex;
};
