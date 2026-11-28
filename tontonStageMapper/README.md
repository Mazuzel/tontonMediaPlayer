# Tonton Stage Mapper

Cross-platform openFrameworks app. Linux is the primary, first-class target (used live); other platforms are kept buildable.

## Addons
- ofxGui, ofxOsc, ofxXmlSettings (shipped with openFrameworks)

## Following tlm (tontonOSC)

Stage Mapper follows tontonLiveMachine (tlm) in OSC over UDP, with the tontonOSC protocol (reference:
`doc/tonton-osc.md` in tontonLiveMachine). tlm leads: it holds the setlist, the song structures, the time,
the jumps and the loops. Stage Mapper knows none of them: it shows **programmes**, by name.

- `/tonton/set Sceno <programme>`: show this programme (when it differs from the last value received; the
  message is repeated every 2 s). An unknown programme is reported once, the current one stays. An edited
  `programmes.xml` is read again at the next message: the programme shown takes the edit within 2 s.
- `/tonton/prepare Sceno <programme>...`: the programmes coming soon (the current song, and the next one
  once chosen). Their media are loaded in the background, a share of each frame, and the media no
  programme of the list uses are released: a part change loads nothing. The programme shown, when left
  out of the list, is dropped: a song without programmes shows the static noise.
- `/tonton/time <playing> <bpm> <part> <beat> <length> <start>`: where the music is (`start`: where the
  part starts in the song, in seconds). The layers count their beats
  from the start of the part (a new part number: a new part, a loop lap, a jump). Stopped, or no message
  from tlm for 5 s: static noise (`bad_tv`).

tlm sends everything ahead of the sound by the `lead_ms` of `[followers.StageMapper]` in its hardware
profile: the video latency is compensated there, and only there.

In the parts of the tlm songs: `part('Verse', 8, { MC: 'D11', Sceno: 'Legume/Verse' }, …)`.

The settings are in the stage bundle shared with tlm and Ultra Pate: with `TONTON_BUNDLE` set (its
root, holding `.tonton-bundle`), they are `$TONTON_BUNDLE/data/stage_mapper.xml` and the data folder is
`$TONTON_BUNDLE/data/` (songs, mappings, shaders). Without it: `settings.xml` next to the binary, and its
`data_dir` (see `src/bundle.h`).
- `osc_port`: the UDP port to listen on (the `address` of `[followers.StageMapper]` in tlm), default 9001
- `osc_slot`: the slot followed, default `Sceno`
- `songs_root_dir` (default `songs/`), `render_fps`, `profiling`, `show_video_window`, `window_pos_*`,
  `mapping_setups`; `data_dir` only in `settings.xml`

## Programmes

The programmes of a song are in `songs/<Song>/programmes.xml`, and one is named `<Song>/<name>`.
The file is read again when it has changed (at the next set or prepare). Media paths are relative to the
song folder.

```xml
<programmes mapping="multi">
    <groups>
        <group name="bros" files="refrain_musk,refrain_bezos,refrain_trump"/>
    </groups>
    <programme name="Verse" extend="1">
        <layer type="clip"/>
        <layer type="shader" name="bg_stripes"/>
        <layer type="clips" files="bros,lasers_cut" fit="contain" size="0.85" motion="bounce" outline="punk"/>
        <layer type="shader" name="bg_strobe" blend="add" start="16"/>
    </programme>
</programmes>
```

- `mapping` (on `<programmes>` or a `<programme>`): the mapping setup, `mono` (fullscreen) or `multi` (TV
  wall). A change plays the glitch transition.
- `extend="1"`: one image spread over all the screens of the wall.
- `offset` (on `<programmes>`, seconds, 0 by default): where the song starts in its video, for the clip
  layers without `from`.
- A programme is a stack of layers, drawn in order into every screen (each TV of the wall, or the
  fullscreen surface). Nothing shown on a screen at some moment: static noise.

### Layers

- `type`: `shader`, `clips` (image sequences / videos of `clips/`, one per screen), `clip` (a video of the
  song, `clip/clip.mp4` by default)
- `file` (clip): another video of the song folder. Without `from`, the video follows the song: it is at
  the time in the song (the song played in order, as its stems, given by tlm) plus `offset`. A video made
  on the song's audio needs nothing else, a loop or a jump plays the right segment again.
- `from` (clip): where the part starts in the video, in seconds, whatever its place in the song: to loop
  a bit of a short video, or show again a segment elsewhere. The video only plays on without a seek
  into the next part when it already is there. The video is kept on time (seeks when it drifts)
- `name` (shader): built-in `bad_tv`, `bg_pulse`, `bg_strobe`, `bg_stripes`, `bg_tv_glow`, `bg_grime`, or a
  `data/shaders/<name>.frag`. A built-in wins over a data file of the same name.
  Uniforms: `resolution`, `time` (seconds since the start), `beat` (beats since the start), `bpm`, `screenId`
- `files` (clips): comma separated, spread over the screens; `reaffect`: beats between rotations.
  Clips and groups can be mixed: a group is replaced by its clips, in order. A group can list other groups.
  A rotation, or a layer (of any type) that starts during the part, is announced by a short zap through the
  static noise, just before: the new image comes on the beat. `zap`: its duration in seconds (default
  0.15, `0`: straight cut)
- `fps` (image sequences), `fit`: `cover` (default, fills the screen), `contain` (whole image, for cut-out
  objects) or `stretch` (the whole image stretched to the screen), `size`: relative size
- `blend`: `normal` (default), `add`, `multiply`, `screen`
- `screens`: `even`, `odd` or a list like `0,2,4` (default: all screens)
- `start`, `end`: beats from the start of the part during which the layer is shown
- beats (`start`, `end`, `reaffect`) can be fractions: `12.5`, `1/8`, `12+3/8`
- `motion` (on the beat): `bounce`, `pulse`, `wobble`, `shake`, `drift`; `amount`: amplitude
- `outline` (transparent images): `punk` (colored border changing on each beat), `collage` (white
  border and drop shadow)

The programmes were converted from the former `structure.xml` of the songs by a one-shot script,
`tools/convert_structures.py`, removed since (in the git history).

## Media

The app renders at 24 fps and sizes its buffers from where media are shown; media above that budget
only cost loading time and memory:

- images and videos shown in the TV wall screens: at most 400x400
- main clip (`clip/clip.mp4`): at most 1920x1080
- videos: at most 30 fps (rendered at 24), no audio track
- image sequences: JPEG unless an image really uses transparency (decodes ~20x faster than PNG)

Media above budget are listed in the console when they load. `tools/prepare_media.sh <song_dir>
<output_dir>` writes a copy of a song's `clips/` and `clip/` within budget, without touching the
originals (requires ffmpeg and ImageMagick 7).

## Build

Place the project in `OF_ROOT/apps/myApps/` (or set `OF_ROOT` in `config.make`), then:

```
make -j$(nproc)
make RunRelease
```
