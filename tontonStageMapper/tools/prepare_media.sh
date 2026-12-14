#!/bin/bash
# Brings the visual media of a song within the render budget, without touching the originals.
#
#   tools/prepare_media.sh <song_dir> <output_dir>
#
# Writes <output_dir>/clips and <output_dir>/clip, same layout as the song; swap them in once checked.
#   - image sequences (clips/<name>/): at most 400x400, JPEG quality 90; PNG only when an image
#     really uses transparency. JPEG decodes ~20x faster than the original RGBA PNGs.
#   - sub-clip videos (clips/*.mp4): at most 400x400
#   - main clip (clip/clip.mp4): at most 960x540 (BIG_MAX_W / BIG_MAX_H to change): on the projector
#     it looks the same as 1600x900 and costs a third of the cpu (see README: Media)
#   - videos: no audio track. Re-encoded only when it pays for a second compression: at least 25% of
#     the pixels to remove, above 30 fps, or keyframes too far apart for a fast seek: more than 6 s of
#     video at the size of the box between two of them (a seek decodes from the previous keyframe; too
#     slow, the video resyncs again and again; a small clip can afford a longer gap). Otherwise audio dropped only, no re-encode. Re-encoded: H.264 crf 23,
#     24 fps (the render rate), a keyframe every 2 s
#   - images already within budget and in the right format are copied as they are
# Never upscales. Requires ffmpeg and ImageMagick 7 (magick).

set -euo pipefail

TV_MAX=400
BIG_MAX_W=${BIG_MAX_W:-960}
BIG_MAX_H=${BIG_MAX_H:-540}
MAX_FPS=24          # render rate: re-encoded videos are brought to it
MAX_SOURCE_FPS=30   # sources up to this rate are kept as they are when nothing else needs a re-encode
MAX_KEY_GAP=6       # seconds between keyframes, for a video the size of the box (scaled by its pixels)
MIN_PIXEL_GAIN=1.25 # resize only when the source has at least 1.25x the pixels it would have in the box

if [ $# -ne 2 ]; then
    echo "usage: $0 <song_dir> <output_dir>" >&2
    exit 1
fi
SONG="${1%/}"
OUT="${2%/}"
if [ ! -d "$SONG" ]; then echo "no such song dir: $SONG" >&2; exit 1; fi
if [ -e "$OUT" ]; then echo "output dir already exists: $OUT" >&2; exit 1; fi

size() { du -h "$1" | cut -f1; }

# longest gap between two keyframes, in seconds (end of file included)
key_gap() {
    local dur
    dur=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$1")
    { ffprobe -v error -select_streams v:0 -skip_frame nokey -show_entries frame=pts_time -of csv=p=0 "$1"; echo "$dur"; } |
        awk -F, 'NF && $1 != "N/A" { if (n++ && $1 - last > max) max = $1 - last; last = $1 } END { printf "%.2f", max }'
}

# $1 in, $2 out, $3 max width, $4 max height
convert_video() {
    local in="$1" out="$2" maxw="$3" maxh="$4"
    local w h rate fps vf
    IFS=, read -r w h rate < <(ffprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 "$in")
    fps=$(python3 -c "n,d='$rate'.split('/'); print(float(n)/float(d))")

    # already within budget: only drop the audio track, without re-encoding (lossless, no size growth).
    # Up to 30 fps is kept: the app samples it at 24 fps anyway, and converting 25/30 fps to 24 would
    # add judder; only clearly faster sources (e.g. 60 fps) are re-encoded
    local gap
    gap=$(key_gap "$in")
    # pixels of the source over pixels once fitted in the box (1 when it already fits)
    local excess
    excess=$(python3 -c "print(max(1.0, $w / $maxw, $h / $maxh) ** 2)")
    # what a seek decodes, in seconds of a video the size of the box
    local seek
    seek=$(python3 -c "print(round($gap * $w * $h / ($maxw * $maxh), 2))")
    if python3 -c "import sys; sys.exit(0 if $excess < $MIN_PIXEL_GAIN and $fps <= $MAX_SOURCE_FPS and $seek <= $MAX_KEY_GAP else 1)"; then
        ffmpeg -v error -i "$in" -map 0:v:0 -c copy -an -movflags +faststart "$out"
        echo "  $(basename "$in"): ${w}x${h} @ $rate, keyframes ${gap} s apart, audio dropped (no re-encode), $(size "$in") -> $(size "$out")"
        return
    fi

    # fit in the box (when within MIN_PIXEL_GAIN, keep the size: only the fps or keyframes change), keep
    # aspect, never upscale, even dimensions for H.264. Faster than 24 fps: brought
    # to 24, the app shows 24 frames a second anyway (it drops the same frames), and decodes fewer
    if python3 -c "import sys; sys.exit(0 if $excess >= $MIN_PIXEL_GAIN else 1)"; then
        vf="scale='min($maxw,iw)':'min($maxh,ih)':force_original_aspect_ratio=decrease:force_divisible_by=2"
    else
        vf="scale=trunc(iw/2)*2:trunc(ih/2)*2"
    fi
    if python3 -c "import sys; sys.exit(0 if $fps > $MAX_FPS + 0.5 else 1)"; then
        vf="$vf,fps=$MAX_FPS"
        fps=$MAX_FPS
    fi
    local gop
    gop=$(python3 -c "print(max(1, round(2 * $fps)))")
    ffmpeg -v error -i "$in" -an -vf "$vf" -c:v libx264 -preset slow -crf 23 -pix_fmt yuv420p -g "$gop" -movflags +faststart "$out"
    echo "  $(basename "$in"): ${w}x${h} @ $rate, keyframes ${gap} s apart -> $(ffprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 "$out"), re-encoded, $(size "$in") -> $(size "$out")"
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
                IFS=x read -r iw ih < <(magick identify -format '%wx%h\n' "$img")
                if [ "${img##*.}" = "$ext" ] && [ "$iw" -le "$TV_MAX" ] && [ "$ih" -le "$TV_MAX" ]; then
                    cp "$img" "$OUT/clips/$name/"   # already within budget: no second compression
                elif [ "$ext" = png ]; then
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
