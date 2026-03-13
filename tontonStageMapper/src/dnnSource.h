#pragma once

#include "ofMain.h"
#include <map>

#if WITH_DNN_SOURCE

#include "ofxTensorFlow2.h"
#include "ofxCv.h"

class DnnSource {
public:
    void setup();
    void update();
    void draw(int targetWidth, int targetHeight);

private:
    // neural net input size
    float nnWidth = 640;
    float nnHeight = 480;

    // input
    int camWidth = 640;
    int camHeight = 480;
    ofVideoGrabber video;

    // matting model
    ofxTF2::Model model;
    std::vector<cppflow::tensor> inputs;
    ofImage imgMask;
    ofImage imgBackground;
    ofImage imgOut;
    
    // pix2pix model
    cv::Mat imgCol, imgC;
    ofxTF2::Model pix2pixModel;
    cppflow::tensor pix2pixInput;
    cppflow::tensor pix2pixOutput;
    // int nnWidth = 512;  // smaller = faster processing but lower resolution
    // int nnHeight = 512; // smaller = faster processing but lower resolution
    // draw
    ofFbo pix2pixFbo;
    ofImage pix2pixImgIn;
    ofImage pix2pixImgOut;
    
    //ofImage compositeImgOut;
    ofFbo   fboMask;
    ofFbo   fboOut;
    int idx = 0;
};

#else

// Stub implementation when DNN support is disabled
class DnnSource {
public:
    void setup() {}
    void update() {}
    void draw(int targetWidth, int targetHeight) {}
};

#endif
