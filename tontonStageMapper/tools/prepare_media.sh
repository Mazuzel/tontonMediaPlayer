#!/bin/bash
# Brings the visual media of a song within the render budget, without touching the originals.
#
#   tools/prepare_media.sh <song_dir> <output_dir>
#
# Writes <output_dir>/clips and <output_dir>/clip, same layout as the song; swap them in once checked.
#   - image sequences (clips/<name>/): at most 400x400, JPEG quality 90; PNG only when an image
#     really uses transparency. JPEG decodes ~20x faster than the original RGBA PNGs.
#   - sub-clip videos (clips/*.mp4): at most 400x400
#   - main clip (clip/clip.mp4): at most 1920x1080
#   - videos: no audio track. Within size and at most 30 fps: audio dropped only, no re-encode.
#     Otherwise re-encoded: H.264, 24 fps if the source was faster, one keyframe per second (fast seeks)
# Never upscales. Requires ffmpeg and ImageMagick 7 (magick).

set -euo pipefail

TV_MAX=400
BIG_MAX_W=1920
BIG_MAX_H=1080
MAX_FPS=24          # render budget
MAX_SOURCE_FPS=30   # sources up to this rate are kept as they are

if [ $# -ne 2 ]; then
    echo "usage: $0 <song_dir> <output_dir>" >&2
    exit 1
fi
SONG="${1%/}"
OUT="${2%/}"
if [ ! -d "$SONG" ]; then echo "no such song dir: $SONG" >&2; exit 1; fi
if [ -e "$OUT" ]; then echo "output dir already exists: $OUT" >&2; exit 1; fi

size() { du -h "$1" | cut -f1; }

# $1 in, $2 out, $3 max width, $4 max height
convert_video() {
    local in="$1" out="$2" maxw="$3" maxh="$4"
    local w h rate fps vf
    IFS=, read -r w h rate < <(ffprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 "$in")
    fps=$(python3 -c "n,d='$rate'.split('/'); print(float(n)/float(d))")

    # already within budget: only drop the audio track, without re-encoding (lossless, no size growth).
    # Up to 30 fps is kept: the app samples it at 24 fps anyway, and converting 25/30 fps to 24 would
    # add judder; only clearly faster sources (e.g. 60 fps) are re-encoded
    if [ "$w" -le "$maxw" ] && [ "$h" -le "$maxh" ] && python3 -c "import sys; sys.exit(0 if $fps <= $MAX_SOURCE_FPS else 1)"; then
        ffmpeg -v error -i "$in" -map 0:v:0 -c copy -an -movflags +faststart "$out"
        echo "  $(basename "$in"): ${w}x${h} @ $rate, audio dropped (no re-encode), $(size "$in") -> $(size "$out")"
        return
    fi

    # fit in the box, keep aspect, never upscale, even dimensions for H.264
    vf="scale='min($maxw,iw)':'min($maxh,ih)':force_original_aspect_ratio=decrease:force_divisible_by=2"
    if python3 -c "import sys; sys.exit(0 if $fps > $MAX_SOURCE_FPS else 1)"; then
        vf="$vf,fps=$MAX_FPS"
        fps=$MAX_FPS
    fi
    local gop
    gop=$(python3 -c "print(max(1, round($fps)))")
    ffmpeg -v error -i "$in" -an -vf "$vf" -c:v libx264 -preset slow -crf 20 -pix_fmt yuv420p -g "$gop" -movflags +faststart "$out"
    echo "  $(basename "$in"): ${w}x${h} @ $rate -> $(ffprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 "$out"), re-encoded, $(size "$in") -> $(size "$out")"
}

if [ -d "$SONG/clips" ]; then
    mkdir -p "$OUT/clips"
    for entry in "$SONG"/clips/*; do
        name=$(basename "$entry")
        if [ -d "$entry" ]; then
            mkdir -p "$OUT/clips/$name"
            # one format for the whole sequence: PNG only if some image uses transparency
            if magick identify -format '%[opaque]\n' "$entry"/* | grep -q False; then ext=png; else ext=jpg; fi
            for img in "$entry"/*; do
                base=$(basename "${img%.*}")
                if [ "$ext" = png ]; then
                    magick "$img" -resize "${TV_MAX}x${TV_MAX}>" "$OUT/clips/$name/$base.png"
                else
                    magick "$img" -resize "${TV_MAX}x${TV_MAX}>" -background black -alpha remove -alpha off -quality 90 "$OUT/clips/$name/$base.jpg"
                fi
            done
            echo "  $name/: $(ls "$entry" | wc -l) images -> $ext, $(size "$entry") -> $(size "$OUT/clips/$name")"
        elif [[ "$name" == *.mp4 || "$name" == *.mov ]]; then
            convert_video "$entry" "$OUT/clips/$name" $TV_MAX $TV_MAX  # same name: structure.xml refers to it
        fi
    done
fi

if [ -f "$SONG/clip/clip.mp4" ]; then
    mkdir -p "$OUT/clip"
    convert_video "$SONG/clip/clip.mp4" "$OUT/clip/clip.mp4" $BIG_MAX_W $BIG_MAX_H
fi

echo "done: check $OUT, then replace the clips/ and clip/ folders of $SONG with it"
