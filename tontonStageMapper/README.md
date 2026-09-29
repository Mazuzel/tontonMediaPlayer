# Tonton Stage Mapper

Cross-platform openFrameworks app. Linux is the primary, first-class target (used live); other platforms are kept buildable.

## Addons
- ofxGui, ofxXmlSettings (shipped with openFrameworks)
- https://github.com/danomatika/ofxMidi

## Media

The app renders at 24 fps and sizes its buffers from where media are shown; media above that budget
only cost loading time and memory:

- images and videos shown in the TV wall screens: at most 400x400
- main clip (`clip/clip.mp4`): at most 1920x1080
- videos: at most 30 fps (rendered at 24), no audio track
- image sequences: JPEG unless an image really uses transparency (decodes ~20x faster than PNG)

Media above budget are listed in the console when a song loads. `tools/prepare_media.sh <song_dir>
<output_dir>` writes a copy of a song's `clips/` and `clip/` within budget, without touching the
originals (requires ffmpeg and ImageMagick 7).

## Build

Place the project in `OF_ROOT/apps/myApps/` (or set `OF_ROOT` in `config.make`), then:

```
make -j$(nproc)
make RunRelease
```
