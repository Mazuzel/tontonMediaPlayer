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

The settings are in the stage bundle shared with tlm and Patch Grid: with `TONTON_BUNDLE` set (its
root, holding `.tonton-bundle`), they are `$TONTON_BUNDLE/data/stage_mapper.xml` and the data folder is
`$TONTON_BUNDLE/data/` (songs, mappings, shaders). Without it: `settings.xml` next to the binary, and its
`data_dir` (see `src/bundle.h`).
- `osc_port`: the UDP port to listen on (the `address` of `[followers.StageMapper]` in tlm), default 9001
- `osc_slot`: the slot followed, default `Sceno`
- `songs_root_dir` (default `songs/`), `render_fps`, `profiling`, `window_pos_*` (the display window),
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
  fullscreen surface). Nothing shown on a screen at some moment: static noise. A `clip` layer past the
  end of its video (the song goes on longer) shows nothing too, never its last frame or black.

### Layers

- `type`: `shader`, `clips` (image sequences / videos of `clips/`, one per screen), `clip` (a video of the
  song, `clip/clip.mp4` by default), `filter` (reworks the image drawn by the layers before it)
- `file` (clip): another video of the song folder. Without `from`, the video follows the song: it is at
  the time in the song (the song played in order, as its stems, given by tlm) plus `offset`. A video made
  on the song's audio needs nothing else, a loop or a jump plays the right segment again.
- `from` (clip): where the part starts in the video, in seconds, whatever its place in the song: to loop
  a bit of a short video, or show again a segment elsewhere. The video only plays on without a seek
  into the next part when it already is there. The video is kept on time (seeks when it drifts)
- `name` (shader): built-in `bad_tv`, `bg_pulse`, `bg_strobe`, `bg_stripes`, `bg_tv_glow`, `bg_grime`, or a
  `data/shaders/<name>.frag`. A built-in wins over a data file of the same name.
  Uniforms: `resolution`, `time` (seconds since the start), `beat` (beats since the start), `bpm`, `screenId`
- `name` (filter): a `data/shaders/<name>.frag` that reads the image drawn so far, `tex0`, and the image of
  this screen on the previous frame, `previous` (both `sampler2DRect`, sampled at `gl_FragCoord.xy`), and
  writes the new one: glitches, feedback. Uniforms: those of the shaders, plus `partBeat` (beats since the
  start of the part), `amount` (the layer's, 1 by default) and `progress` (0 to 1 from `start` to `end`,
  or the end of the part). A filter starting during the part has no zap. In the bundle: `fx_rgb_split`
  (colors apart on each beat), `fx_tear` (VHS tearing on each eighth note), `fx_invert` (negative flash
  on each beat), `fx_crush` (bigger and bigger blocks, fewer colors, along `progress`), `fx_smear`
  (datamosh: the previous image dragged by blocks, the picture punching through on each beat, melting
  more along `progress`), `fx_halftone` (photocopied in black and pink, for short bursts), `fx_oldfilm`
  (old black and white film: grain, flicker, weave, scratches), `fx_vhs` (worn tape: washed colors,
  tracking band, head switching noise), `fx_grain` (grain and drifting blotches on the dark parts, a band
  slipping sideways now and then: a black background that lives)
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
- `key="1"` (clip, clips): the green of a green screen made transparent, the layers before show through
  (a background shader, an image). Wins over `outline`

The programmes were converted from the former `structure.xml` of the songs by a one-shot script,
`tools/convert_structures.py`, removed since (in the git history).

## Media

The app renders at 24 fps and sizes its buffers from where media are shown; media above that budget
only cost loading time and memory:

- images and videos shown in the TV wall screens: at most 400x400
- main clip (`clip/clip.mp4`): at most 1600x900 (standard 16:9, below the projector's 1920x1080: the
  mapping never uses the whole projected image, so more pixels would not reach the screen). **Target
  960x540**: on the projector it looks the same, and it costs a third of the cpu (measured 2026-12-14
  on the 2011 laptop: TJCLP, 1600x900 at 30 fps, 24% of a core to decode and convert to RGB; 13% at
  1280x720, 8% at 960x540, both at 24 fps). The decoding itself is done by the GPU (VA-API), the cpu
  converts every frame to RGB: the cost follows pixels × frames per second, not the bitrate
- videos: at most 30 fps (rendered at 24), no audio track, a keyframe at least every 2 s (a jump or a
  resync decodes from the previous keyframe: with 10 s between them, the video falls behind and resyncs
  again and again)
- image sequences: JPEG unless an image really uses transparency (decodes ~20x faster than PNG)

Media above budget are listed in the console when they load. `tools/prepare_media.sh <song_dir>
<output_dir>` writes a copy of a song's `clips/` and `clip/` at the target, without touching the
originals (requires ffmpeg and ImageMagick 7). It re-encodes only when that pays for a second
compression (see its header); `BIG_MAX_W=1280 BIG_MAX_H=720` for a larger target.

### Exporting a new clip

Every compression step loses quality, so a clip should be compressed once, from the edit, straight
to the budget. Re-encoding an mp4 that is already compressed either grows the file or degrades it
(tried in 2026-11: crf 20 on the existing clips gave bigger files at the same quality).

1. **Edit at the target settings**: 24 fps timeline (the render rate; 25 or 30 are accepted but
   never converted, which would judder), 16:9 when the clip fills the screen. Start the clip at the
   start of the song: it then follows the song without any `from` (see Programmes).
2. **Export a master** from the editor in a lossless or intra-frame codec (ProRes, DNxHR, FFV1), or
   directly in H.264 if the editor offers the settings of step 3. Keep the master outside the
   bundle: it is the source for any later re-encode.
3. **Encode the bundle clip** from that master:

   ```
   ffmpeg -i master.mov -an \
     -vf "scale='min(960,iw)':'min(540,ih)':force_original_aspect_ratio=decrease:force_divisible_by=2" \
     -c:v libx264 -preset slow -crf 20 -pix_fmt yuv420p -g 48 -movflags +faststart clip.mp4
   ```

   - fits within 960x540, keeps the aspect ratio, never upscales (a smaller edit stays as is);
   - `-crf 20`: constant quality, the bitrate follows the content (no target bitrate to guess);
     raise it (22–24) only for a clip that turns out heavy and is never seen up close;
   - `-g 48`: a keyframe every 2 s (twice the frame rate), so jumps in the song seek fast;
   - `-an`: no audio track (the sound comes from tlm); `-pix_fmt yuv420p`: what the decoder expects.
4. **Check**: load the song in the app; a clip above budget is reported in the console.

Grain, noise and constant camera shake are what cost the most bitrate. When a look can be made live by
a shader of the app (CRT, noise…), leave it out of the export.

## Build

Place the project in `OF_ROOT/apps/myApps/` (or set `OF_ROOT` in `config.make`), then:

```
make -j$(nproc)
make RunRelease
```

## Run

```
tools/run.sh
```

Starts `bin/tontonStageMapper` from `bin/`. On a healthy system it only launches the app; when the
jxrlib breakage below is there, it applies the workaround by itself and says so in the console.
Use it on stage: a system update can bring the breakage back. It runs the app on the first half of the
physical cores (all their hyperthreads: 0,1,4,5 on a 4 cores / 8 threads machine, 0,2 on 2 cores / 4
threads), leaving the others to the audio, and prints the list (`STAGE_MAPPER_CPUS=all` to disable, or
another `taskset` list).

The windows, by default both:
- **control**: what tlm plays, the programme shown, the settings, a preview of the output, and the mapping
  setup (`m`);
- **display** (video output): the visuals only, for the projector. `f` toggles its fullscreen.

```
tools/run.sh                  # both windows: set everything up (mapping) from the control window
tools/run.sh --display_only   # the display window only, for a show on a modest machine
tools/run.sh --control_only   # the control window only (no projector)
```

With `--display_only`, the app renders and shows the visuals in its one window, and nothing else: no
controls, no mapping setup, no profiler report. Only `f` (fullscreen) and `Q` (quit) work, the mouse
does nothing. The mapping, saved when leaving the mapping setup, and the programmes are the same as in
the two windows mode. The settings of the control panel (CRT intensity, TV frame) take their default
values. The two options exclude each other.

## Archiving (backup)

```
./archive.sh                                 # into ~/Archives/tontonStageMapper/
ARCHIVE_DIR=/path/to/nas ./archive.sh
./archive.sh --help                          # options: -o DIR, --dirty, --no-build, --no-history, -f
```

Same script as tontonLiveMachine and tontonPatchGrid (settings in `.archive.conf`, version in
`VERSION`). Each dated archive holds the sources tracked by git, the build (`make -j2`, then
`bin/tontonStageMapper` with this README), the git history in one file (`git clone <…>_history.bundle`),
an `INFO.txt` and SHA-256 sums. It refuses uncommitted changes (`--dirty` to include them) and an
archive of the same day and version (`-f` to replace it). The stage bundle (`~/MJP`: songs, mappings,
shaders, settings) and openFrameworks are not in the repository, so not archived here.

## Troubleshooting

### `libjxrglue.so.0: cannot open shared object file`

Not a bug in the app: FreeImage (openFrameworks loads images with it) needs `libjxrglue.so.0`, from
`jxrlib`. Since jxrlib 1.4.4 (Arch/CachyOS, 2026-10), the package ships `libjxrglue.so` and
`libjpegxr.so` without their versioned names, and `libjxrglue.so` no longer declares that it needs
`libjpegxr.so`. Check with `ldd bin/tontonStageMapper | grep 'not found'`.

**Workaround** (what `tools/run.sh` does, for one launch, nothing changed on the system):

```
mkdir -p ~/.cache/tontonStageMapper/lib
ln -sfn /usr/lib/libjxrglue.so ~/.cache/tontonStageMapper/lib/libjxrglue.so.0
cd bin
LD_LIBRARY_PATH=$HOME/.cache/tontonStageMapper/lib LD_PRELOAD=/usr/lib/libjpegxr.so ./tontonStageMapper
```

- the link gives the name FreeImage asks for; `LD_LIBRARY_PATH` tells the loader to look in that
  folder too, only for this command;
- `LD_PRELOAD` loads `libjpegxr.so` first, since `libjxrglue.so` uses it without declaring it.

**Fix** (applied on the stage laptop on 2026-11-30: jxrlib 1.4.3, held): go back to jxrlib 1.4.3,
which ships the versioned names, and hold it. Only FreeImage depends on jxrlib (FreeImage itself
comes from the AUR, it left the official repos), so holding it back affects nothing else.
Rebuilding FreeImage against 1.4.4+ would keep the undeclared `libjpegxr` dependency, so it is not
the better path.

1. Install the old package from pacman's cache. `-U` installs a package file, whatever its version
   (it is not a removal: that is `-R`); pacman warns that it is downgrading and replaces 1.4.x by
   1.4.3, FreeImage stays installed:

   ```
   sudo pacman -U /var/cache/pacman/pkg/jxrlib-1.4.3-1.1-x86_64_v3.pkg.tar.zst
   ```

   If the cached package is gone: `downgrade jxrlib` (AUR `downgrade`), or `pacman -U` with the
   package URL from the Arch Linux Archive (`https://archive.archlinux.org/packages/j/jxrlib/`).

2. Hold it, or the next `pacman -Syu` (or `paru`/`yay`) brings the broken release back. In
   `/etc/pacman.conf`, section `[options]`, add `jxrlib` to the `IgnorePkg` line. There is only one
   such line: if it already lists packages, append to it (space separated) rather than adding a
   second one, e.g. `IgnorePkg = some-package jxrlib`. Each update then says
   `warning: jxrlib: ignoring package upgrade (1.4.3-1.1 => …)`, a reminder that it is held.

3. Check: `ldd bin/tontonStageMapper | grep jxr` shows `libjxrglue.so.0 => /usr/lib/libjxrglue.so.0`.

The hold means jxrlib gets no updates (low stakes: only FreeImage uses it, for JPEG XR images the
app never loads). Once a jxrlib release ships `libjxrglue.so.0` again, remove `jxrlib` from
`IgnorePkg` and update as usual. Keep launching with `tools/run.sh` either way: if an update
breaks it again, it falls back to the workaround above by itself.
