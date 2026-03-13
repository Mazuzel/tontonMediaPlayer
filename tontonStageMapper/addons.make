ifeq ($(WITH_DNN_SOURCE),1)
ofxOpenCv
ofxCv
endif
ofxGui
ofxMidi
ifeq ($(WITH_DNN_SOURCE),1)
ofxTensorFlow2
endif
ofxXmlSettings
