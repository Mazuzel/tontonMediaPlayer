#!/bin/bash
# build_with_dnn.sh - Helper to build with or without DNN support
#
# Usage:
#   ./build_with_dnn.sh 0         # without TF (default, small binary)
#   ./build_with_dnn.sh 1         # with TF
#   ./build_with_dnn.sh 1 strip   # with TF + strip TF dylibs (saves ~100-150MB)

DNN_ENABLED=${1:-0}
DO_STRIP=${2:-""}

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
make -j$(nproc 2>/dev/null || sysctl -n hw.logicalcpu 2>/dev/null || echo 4)

BUILD_STATUS=$?
if [ $BUILD_STATUS -ne 0 ]; then
    echo "Build failed."
    exit $BUILD_STATUS
fi

# ---- Post-build size optimizations (macOS only) ----
if [[ "$(uname)" == "Darwin" ]]; then
    APP_BUNDLE="bin/tontonStageMapper.app"
    if [ -d "$APP_BUNDLE" ]; then

        # Safety net: remove any TF dylibs that were incorrectly placed in
        # Contents/MacOS/ (the Xcode CopyFiles phase with dstSubfolderSpec=6
        # dereferences symlinks and duplicates ~710MB there unnecessarily).
        # The OF build script already places them correctly in Contents/Frameworks/.
        echo "Checking for duplicate TF dylibs in Contents/MacOS/..."
        for f in "$APP_BUNDLE/Contents/MacOS/libtensorflow"*.dylib; do
            [ -f "$f" ] || [ -L "$f" ] || continue
            # Symlinks are harmless (0 bytes); only remove real files
            if [ ! -L "$f" ]; then
                echo "  Removing duplicate: $f"
                rm -f "$f"
            fi
        done

        # Strip the main executable (removes debug symbols, saves a few MB)
        echo "Stripping main executable..."
        strip -x "$APP_BUNDLE/Contents/MacOS/tontonStageMapper" 2>/dev/null

        # Optional: strip TF dylibs in Frameworks/ to remove 844K local symbols
        # (~154MB symbol string table). Trades crashlog readability for disk space.
        # Enable with: ./build_with_dnn.sh 1 strip
        if [ "$DO_STRIP" = "strip" ] && [ "$DNN_ENABLED" = "1" ]; then
            echo "Stripping TF dylibs (this is permanent for the copies in Frameworks/)..."
            for f in "$APP_BUNDLE/Contents/Frameworks/libtensorflow"*.dylib; do
                [ -L "$f" ] && continue  # skip symlinks
                echo "  strip -x $f"
                strip -x "$f"
            done
            echo "TF dylib sizes after strip:"
            du -sh "$APP_BUNDLE/Contents/Frameworks/libtensorflow"*.dylib 2>/dev/null
        fi

        echo "Final app bundle size:"
        du -sh "$APP_BUNDLE"
    fi
fi