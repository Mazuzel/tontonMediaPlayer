# Tonton Stage Mapper

Cross-platform openFrameworks app. Linux is the primary, first-class target (used live); other platforms are kept buildable.

## Addons
- ofxGui, ofxXmlSettings (shipped with openFrameworks)
- https://github.com/danomatika/ofxMidi

## Layers

A song part can describe what each screen shows as a stack of layers, drawn in order into every
screen (each TV of the wall, or the fullscreen surface). Without `<layers>`, a part keeps the classic
behavior (`clip/clip.mp4`, `<clips>`, `<shader>`).

```xml
<songpart>
    ...
    <layers>
        <layer type="shader" name="bg_stripes"/>
        <layer type="clips" files="lasers_cut" fit="contain" size="0.85" motion="bounce" outline="punk"/>
        <layer type="shader" name="bg_strobe" blend="add"/>
    </layers>
</songpart>
```

- `type`: `shader`, `clips` (image sequences / videos of `clips/`, one per screen), `clip` (main clip)
- `name` (shader): built-in `bad_tv`, `bg_pulse`, `bg_strobe`, `bg_stripes`, `bg_tv_glow`, `bg_grime`, or a
  `data/shaders/<name>.frag`. A built-in wins over a data file of the same name, in layers as in the
  classic `<shader>` of a part. `bad_tv` (CRT static noise) is also what a screen shows when it has
  nothing to show.
  Uniforms: `resolution`, `time` (song seconds), `beat` (song beats), `bpm`, `screenId`
- `files` (clips): comma separated, spread over the screens; `reaffect`: beats between rotations.
  Clips and groups can be mixed: a group is replaced by its clips, in order (see below).
  A rotation, or a layer (of any type) that starts during the part, is announced by a short zap through the
  static noise, just before: the new image comes on the beat. `zap`: its duration in seconds (default
  0.15, `0`: straight cut)
- `fps` (image sequences), `fit`: `cover` (default, fills the screen) or `contain` (whole image,
  for cut-out objects), `size`: relative size
- `blend`: `normal` (default), `add`, `multiply`, `screen`
- `screens`: `even`, `odd` or a list like `0,2,4` (default: all screens)
- `start`, `end`: beats from the start of the part during which the layer is shown
- beats (`start`, `end`, `reaffect`) can be fractions: `12.5`, `1/8`, `12+3/8` (the clock has 24 ticks per
  beat: up to 180 BPM, steps of 1/8 are all shown by the 24 fps render)
- `motion` (on the beat): `bounce`, `pulse`, `wobble`, `shake`, `drift`; `amount`: amplitude
- `outline` (transparent images): `punk` (colored border changing on each beat), `collage` (white
  border and drop shadow)

Named lists of clips, declared once for the song (directly in `<structure>`), save repeating them in
`files`. A group can list other groups:

```xml
<groups>
    <group name="bros" files="refrain_musk,refrain_bezos,refrain_trump"/>
    <group name="tv" files="refrain_hanouna,refrain_praud"/>
    <group name="all" files="bros,tv"/>
</groups>
...
<layer type="clips" files="all,beer" reaffect="1/8"/>
```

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
