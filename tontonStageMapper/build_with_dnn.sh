#!/bin/bash
# build_with_dnn.sh - Helper to build with or without DNN support

DNN_ENABLED=${1:-0}

if [ "$DNN_ENABLED" = "1" ]; then
    echo "Building WITH DNN support..."
    cat > addons.make << 'EOF'
ofxOpenCv
ofxCv
ofxGui
ofxMidi
ofxTensorFlow2
ofxXmlSettings
EOF
    sed -i 's/WITH_DNN_SOURCE = 0/WITH_DNN_SOURCE = 1/' config.make
else
    echo "Building WITHOUT DNN support (low-end devices)..."
    cat > addons.make << 'EOF'
ofxGui
ofxMidi
ofxXmlSettings
EOF
    sed -i 's/WITH_DNN_SOURCE = 1/WITH_DNN_SOURCE = 0/' config.make
fi

make clean
make -j4