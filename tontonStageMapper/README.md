# Tonton Stage Mapper

Cross-platform openFrameworks app. Linux is the primary, first-class target (used live); other platforms are kept buildable.

## Addons
- ofxGui, ofxXmlSettings (shipped with openFrameworks)
- https://github.com/danomatika/ofxMidi

## Build

Place the project in `OF_ROOT/apps/myApps/` (or set `OF_ROOT` in `config.make`), then:

```
make -j$(nproc)
make RunRelease
```
