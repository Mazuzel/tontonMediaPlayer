
#include "dnnSource.h"

#if WITH_DNN_SOURCE

#include "ofPixels.h"

using namespace cv;
using namespace ofxCv;

void DnnSource::setup() {
    
    std::vector<ofVideoDevice> devices;
    {
        ofVideoGrabber grabber;
        devices = grabber.listDevices();
    }
    
    for (int deviceIdx = 0; deviceIdx < (int)devices.size(); deviceIdx++)
    {
        auto& device = devices[deviceIdx];
        ofLog() << "[" << deviceIdx << "] " << device.deviceName << " is_available=" << device.bAvailable;
        if (!device.bAvailable)
        {
            continue;
        }
        if (device.deviceName.find("FaceTime") != std::string::npos) // filter out built-in cameras on macOS
        {
            video.setDeviceID(device.id);
        }
    }
    
    
    // setup video grabber
    video.setDesiredFrameRate(30);
    video.setup(camWidth, camHeight);
    //video.setPixelFormat(OF_PIXELS_GRAY);
    
    // video matting
    if(!model.load("dnn/model_video_matting")) {
        std::exit(EXIT_FAILURE);
    }
    
    std::vector<std::string> inputNames = {
        "serving_default_downsample_ratio:0",
        "serving_default_r1i:0",
        "serving_default_r2i:0",
        "serving_default_r3i:0",
        "serving_default_r4i:0",
        "serving_default_src:0"
    };
    std::vector<std::string> outputNames = {
        "StatefulPartitionedCall:0",
        "StatefulPartitionedCall:1",
        "StatefulPartitionedCall:2",
        "StatefulPartitionedCall:3",
        "StatefulPartitionedCall:4",
        "StatefulPartitionedCall:5"
    };
    model.setup(inputNames, outputNames);

    // parameters for the neural network
    float downsampleRatio = 0.25f;
    float videoWidth = video.getWidth();
    float videoHeight = video.getHeight();
    float batchSize = 1.0f;
    float numChannels = 3.0f;
    
    // model-specific inputs
    inputs = {
        cppflow::tensor({downsampleRatio}),
        cppflow::tensor({0.0f}),                         // r1i
        cppflow::tensor({0.0f}),                         // r2i
        cppflow::tensor({0.0f}),                         // r3i
        cppflow::tensor({0.0f}),                         // r4i
        cppflow::tensor({batchSize, videoHeight, videoWidth, numChannels})
    };

    imgMask.allocate(video.getWidth(), video.getHeight(), OF_IMAGE_GRAYSCALE);

    /*imgOut.allocate(video.getWidth(), video.getHeight(), OF_IMAGE_COLOR);*/ //_ALPHA);
    // imgOut.getTexture().setAlphaMask(imgMask.getTexture());
    
    // pix2pix
    
    // IF MODEL IS A FROZEN GRAPH
    // set model type and i/o names
    pix2pixModel.setModelType(cppflow::model::TYPE::FROZEN_GRAPH);
    std::vector<std::string> pix2pixInputNames = {
        "generator/generator_inputs",
    };
    std::vector<std::string> pix2pixOutputNames = {
        "generator/generator_outputs",
    };
    pix2pixModel.setup(pix2pixInputNames, pix2pixOutputNames);

    // neural network setup, bail out on error
    // the default model is edges2shoes and excepts [None, None, None, 3]
    if(!pix2pixModel.load("dnn/model-79587_frz_suits.pb")) {
        std::exit(EXIT_FAILURE);
    }
    
    // pix2pixFbo.allocate(nnWidth, nnHeight, GL_RGB);
    // pix2pixImgIn.allocate(nnWidth, nnHeight, OF_IMAGE_COLOR);
    // pix2pixImgOut.allocate(nnWidth, nnHeight, OF_IMAGE_COLOR);
    
    pix2pixImgIn.allocate(256, 256, OF_IMAGE_COLOR);
    imgOut.allocate(256, 256, OF_IMAGE_COLOR);
    pix2pixImgOut.allocate(256, 256, OF_IMAGE_COLOR);
    
    //compositeImgOut.allocate(256, 256, OF_IMAGE_COLOR_ALPHA);
    //fboMask.allocate(256, 256, GL_ALPHA);
    fboOut.allocate(video.getWidth(), video.getHeight(), GL_RGBA);
}

void DnnSource::update() {
    video.update();
    if(video.isFrameNew()) {
        ofPixels & pixels = video.getPixels();

        // prepare inputs
        auto input = ofxTF2::pixelsToTensor(pixels);
        auto inputCast = cppflow::cast(input, TF_UINT8, TF_FLOAT);
        inputCast = cppflow::mul(inputCast, cppflow::tensor({1/255.0f}));
        inputCast = cppflow::expand_dims(inputCast, 0);
        inputs[5] = inputCast;

        // run model
        auto outputs = model.runMultiModel(inputs);

        // process outputs
        inputs[1] = outputs[2];
        inputs[2] = outputs[3];
        inputs[3] = outputs[4];
        inputs[4] = outputs[5];
        auto foreground = outputs[1];
        foreground = cppflow::mul(foreground, cppflow::tensor({255.0f}));
        auto foregroundMod = cppflow::cast(foreground, TF_FLOAT, TF_UINT8);
        ofxTF2::tensorToImage(foreground, imgMask);
        imgMask.update();
        
        // pix2pix
        imgC = Mat(imgMask.getHeight(), imgMask.getWidth(), CV_8UC1, imgMask.getPixels().getData());
        resize(imgC, imgC, cv::Size(256, 256));
        cvtColor(imgC, imgCol, CV_GRAY2RGB);
        imgCol = imgCol * 0.95f;
        std::string index = std::to_string(idx);
        idx += 1;
        toOf(imgCol, pix2pixImgIn);
        //pix2pixImgIn.save("/tmp/" + index + ".png");
        auto pix2pixInput = ofxTF2::imageToTensor(pix2pixImgIn);
        auto pix2pixInputCast = cppflow::cast(pix2pixInput, TF_UINT8, TF_FLOAT);
        pix2pixInputCast = cppflow::add(
                                        cppflow::tensor({255.0f}),
                                        cppflow::mul(pix2pixInputCast, cppflow::tensor({-1.0f}))
        );
        pix2pixInputCast = cppflow::add(
                           cppflow::mul(pix2pixInputCast, cppflow::tensor({1/127.5f})),
                           cppflow::tensor({-1.0f})
        );
        pix2pixInputCast = cppflow::expand_dims(pix2pixInputCast, 0);
        std::vector<cppflow::tensor> pix2pixInputs;
        pix2pixInputs.push_back(pix2pixInputCast);
        auto vectorOfOutputTensors = pix2pixModel.runMultiModel(pix2pixInputs);
        pix2pixOutput = vectorOfOutputTensors[0];
        pix2pixOutput = cppflow::mul(
                        cppflow::add(pix2pixOutput, cppflow::tensor({1.0f})),
                        cppflow::tensor({127.5f})
        );
        auto outputMod = cppflow::cast(pix2pixOutput, TF_FLOAT, TF_UINT8);
        ofxTF2::tensorToImage(outputMod, pix2pixImgOut);
        pix2pixImgOut.update();
        
        /*fboMask.begin();
        imgMask.draw(0, 0, 256, 256);
        fboMask.end();*/
        
        // pix2pixImgOut.save("/tmp/aout_" + index + ".png");
        fboOut.begin();
        pix2pixImgOut.draw(0, 0, video.getWidth(), video.getHeight());
        fboOut.end();
        fboOut.getTexture().setAlphaMask(imgMask.getTexture());
    }
}

void DnnSource::draw(int targetWidth, int targetHeight) {
    float w = targetWidth / 2.0;
    float h = targetHeight / 2.0;
    
    // debug draw
    
    // row 1
    /*video.draw(0, 0, w, h);
    imgMask.draw(w, 0, w, h);

    // row 2
    pix2pixImgOut.draw(0, h, w, h);
    fboOut.draw(w, h, w, h);*/
    
    // standard draw
    fboOut.draw(0, 0, 2 * w, 2 * h);

    ofDrawBitmapStringHighlight(ofToString((int)ofGetFrameRate()) + " fps", 4, 12);
}

#endif
