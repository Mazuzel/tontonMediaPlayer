#!/usr/bin/env bash
# Convertit les stems de data/songs en 48 kHz dans data/songs-48k, en FLAC.
#
# - Même arborescence, même nom ; les .wav deviennent des .flac.
# - Profondeur gardée : 16 bits reste 16, 24 bits (ou plus, ou flottant)
#   donne du 24 bits. Canaux gardés, sauf avec --mono : (G + D) / 2, comme
#   une sortie mono de tlm ; un fichier stéréo déjà converti est refait.
# - Rééchantillonnage soxr en haute précision (une seule conversion, faite
#   une fois pour toutes ; tlm ne rééchantillonne plus au chargement).
# - Ne supprime rien et ne touche pas data/songs. Un fichier déjà converti
#   est sauté : on peut relancer le script après un ajout.
# - Vérifie la durée de chaque fichier converti (écart > 5 ms signalé).
#
# Ensuite, dans chaque .js : 'songs/X/a.wav' → 'songs-48k/X/a.flac'.
#
# Usage : tools/stems-48k.sh [--mono]   (depuis n'importe où)

set -euo pipefail
export LC_NUMERIC=C   # point décimal pour printf et awk

SRC=/home/mazuzel/dev/tontonLiveMachine/data/songs
DST=/home/mazuzel/dev/tontonLiveMachine/data/songs-48k
JOBS=4
MONO=0
case "${1:-}" in
    --mono) MONO=1 ;;
    "") ;;
    *) echo "usage : $0 [--mono]" >&2; exit 2 ;;
esac

command -v ffmpeg >/dev/null || { echo "ffmpeg absent" >&2; exit 1; }
command -v ffprobe >/dev/null || { echo "ffprobe absent" >&2; exit 1; }

probe() { # fichier champ
    ffprobe -v error -select_streams a:0 -show_entries "stream=$2" -of csv=p=0 "$1" | head -n1
}

convert() {
    local src="$1"
    local rel="${src#"$SRC"/}"
    local out="$DST/${rel%.*}.flac"
    if [[ -e "$out" ]] && { [[ $MONO == 0 ]] || [[ $(probe "$out" channels) == 1 ]]; }; then
        echo "déjà là  $rel"
        return 0
    fi
    mkdir -p "$(dirname "$out")"
    local codec bits rate
    codec=$(probe "$src" codec_name)
    bits=$(probe "$src" bits_per_raw_sample)
    [[ "$bits" =~ ^[0-9]+$ ]] || bits=$(probe "$src" bits_per_sample)
    rate=$(probe "$src" sample_rate)
    local channels
    channels=$(probe "$src" channels)
    local filters=aresample=resampler=soxr:precision=28
    if [[ $MONO == 1 && "$channels" -gt 1 ]]; then
        filters="pan=mono|c0=0.5*c0+0.5*c1,$filters"
    fi
    local depth=(-sample_fmt s32 -bits_per_raw_sample 24)
    if [[ "$bits" == 16 && "$codec" != pcm_f* ]]; then
        depth=(-sample_fmt s16)
    fi
    # Fichier temporaire à côté, renommé à la fin : un arrêt en plein
    # milieu ne laisse pas de fichier tronqué qui passerait pour converti.
    local tmp="$out.part.flac"
    ffmpeg -nostdin -v error -y -i "$src" -map 0:a:0 \
        -af "$filters" -ar 48000 \
        "${depth[@]}" -c:a flac -compression_level 8 "$tmp"
    mv "$tmp" "$out"
    local d0 d1
    d0=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$src")
    d1=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$out")
    local diff
    diff=$(awk -v a="$d0" -v b="$d1" 'BEGIN { d = a - b; if (d < 0) d = -d; printf "%.1f", d * 1000 }')
    local mark="ok"
    awk -v d="$diff" 'BEGIN { exit !(d > 5) }' && mark="ÉCART ${diff} ms"
    printf '%-8s %s  (%s Hz %s bits %s can. → 48000 Hz %s can., %.2f s)\n' \
        "$mark" "$rel" "$rate" "$bits" "$channels" "$(probe "$out" channels)" "$d1"
}

export SRC DST MONO
export -f convert probe

find "$SRC" -type f \( -iname '*.wav' -o -iname '*.flac' \) -print0 |
    sort -z |
    xargs -0 -P "$JOBS" -I{} bash -c 'convert "$1"' _ {}

echo
echo "Taille : $(du -sh "$SRC" | cut -f1) → $(du -sh "$DST" | cut -f1)"
echo "Dans chaque .js : 'songs/…/x.wav' → 'songs-48k/…/x.flac'"
