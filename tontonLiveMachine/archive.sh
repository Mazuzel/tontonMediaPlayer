#!/usr/bin/env bash
# archive.sh — met un projet « sur étagère » : archive des sources + archive du build,
# versionnés et datés, rangés dans un dossier d'archives commun à tous les projets.
#
# Résultat :
#   $ARCHIVE_DIR/<nom>/<nom>_v<version>_<AAAA-MM-JJ>/
#       <nom>_v<version>_<AAAA-MM-JJ>_src.tar.gz           sources (fichiers suivis par git)
#       <nom>_v<version>_<AAAA-MM-JJ>_<os>-<arch>.tar.gz   build (exécutables + README/LICENSE)
#       <nom>_v<version>_<AAAA-MM-JJ>_history.bundle       historique git complet (git clone <fichier>)
#       INFO.txt                                        version, commit, outils, contenu
#       SHA256SUMS
#
# Réutilisable tel quel sur d'autres projets : copier ce script à la racine.
# Détection automatique : nom, version et build pour Rust/Cargo ; nom et version
# pour CMake (project(<nom> VERSION x.y.z)). Pour le reste,
# ou pour surcharger, créer un fichier .archive.conf à la racine du projet :
#
#   NAME="monprojet"                    # défaut : Cargo.toml / package.json / CMakeLists.txt / nom du dossier
#   VERSION="1.2.0"                     # défaut : Cargo.toml / package.json / pyproject / CMakeLists.txt / VERSION / tag git
#   BUILD_CMD="make release"            # commande de build (vide = pas de build)
#   ARTIFACTS=(build/monprojet)         # fichiers produits à archiver
#   EXTRA_FILES=(README.md LICENSE)     # joints à l'archive du build (défaut : README*, LICENSE*)
#
# Variables d'environnement : ARCHIVE_DIR (défaut : ~/Archives).

set -euo pipefail

usage() {
    cat <<'EOF'
Usage : ./archive.sh [options]

  -o, --output DIR   dossier d'archives (défaut : $ARCHIVE_DIR ou ~/Archives)
  -f, --force        remplacer une archive existante (même version, même date)
      --dirty        accepter des modifications non commitées (incluses dans l'archive source)
      --no-build     n'archiver que les sources
      --no-history   ne pas joindre l'historique git (git bundle)
  -h, --help         cette aide
EOF
}

die() { echo "archive.sh : $*" >&2; exit 1; }
info() { echo "• $*"; }

# ------------------------------------------------------------------ options

OUT_ROOT="${ARCHIVE_DIR:-$HOME/Archives}"
FORCE=0
ALLOW_DIRTY=0
DO_BUILD=1
WITH_HISTORY=1
while [[ $# -gt 0 ]]; do
    case "$1" in
        -o|--output) OUT_ROOT="${2:?dossier manquant}"; shift 2 ;;
        -f|--force) FORCE=1; shift ;;
        --dirty) ALLOW_DIRTY=1; shift ;;
        --no-build) DO_BUILD=0; shift ;;
        --no-history) WITH_HISTORY=0; shift ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; die "option inconnue : $1" ;;
    esac
done

# ------------------------------------------------------------------ projet

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"
IS_GIT=0
git rev-parse --is-inside-work-tree >/dev/null 2>&1 && IS_GIT=1

NAME="" VERSION="" BUILD_CMD="" ARTIFACTS=() EXTRA_FILES=()
BUILD_CMD_SET=0
if [[ -f .archive.conf ]]; then
    # shellcheck source=/dev/null
    source .archive.conf
    grep -q '^[[:space:]]*BUILD_CMD=' .archive.conf && BUILD_CMD_SET=1
fi

# Valeur d'une clé dans la section [package]/[project] d'un fichier TOML simple.
toml_value() { # fichier section clé
    awk -v sec="[$2]" -v key="$3" '
        /^\[/ { in_sec = ($0 == sec) }
        in_sec && $1 == key && $2 == "=" { gsub(/^[^=]*=[[:space:]]*"|".*$/, ""); print; exit }
    ' "$1"
}
# Nom ou version déclarés par project(...) dans un CMakeLists.txt (sur une ligne).
cmake_project() { # fichier name|version
    if [[ "$2" == name ]]; then
        sed -n 's/^[[:space:]]*project([[:space:]]*\([A-Za-z0-9_.+-]*\).*/\1/p' "$1" | head -n 1
    else
        sed -n 's/^[[:space:]]*project(.*VERSION[[:space:]][[:space:]]*\([0-9][0-9.]*\).*/\1/p' "$1" | head -n 1
    fi
}
json_value() { # fichier clé
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get(sys.argv[2],""))' "$1" "$2" 2>/dev/null || true
}

if [[ -z "$NAME" ]]; then
    [[ -f Cargo.toml ]] && NAME="$(toml_value Cargo.toml package name)"
    [[ -z "$NAME" && -f package.json ]] && NAME="$(json_value package.json name)"
    [[ -z "$NAME" && -f CMakeLists.txt ]] && NAME="$(cmake_project CMakeLists.txt name)"
    [[ -z "$NAME" ]] && NAME="$(basename "$ROOT")"
fi
if [[ -z "$VERSION" ]]; then
    [[ -f Cargo.toml ]] && VERSION="$(toml_value Cargo.toml package version)"
    [[ -z "$VERSION" && -f package.json ]] && VERSION="$(json_value package.json version)"
    [[ -z "$VERSION" && -f pyproject.toml ]] && VERSION="$(toml_value pyproject.toml project version)"
    [[ -z "$VERSION" && -f CMakeLists.txt ]] && VERSION="$(cmake_project CMakeLists.txt version)"
    [[ -z "$VERSION" && -f VERSION ]] && VERSION="$(tr -d '[:space:]' < VERSION)"
    [[ -z "$VERSION" && $IS_GIT == 1 ]] && VERSION="$(git describe --tags --abbrev=0 2>/dev/null | sed 's/^v//' || true)"
    [[ -z "$VERSION" ]] && VERSION="0.0.0"
fi
if [[ $BUILD_CMD_SET == 0 && -f Cargo.toml ]]; then
    BUILD_CMD="cargo build --release"
fi
if [[ ${#EXTRA_FILES[@]} -eq 0 ]]; then
    shopt -s nullglob
    EXTRA_FILES=(README* LICENSE* LICENCE*)
    shopt -u nullglob
fi

case "$(uname -s)" in
    Linux*) OS=linux ;;
    Darwin*) OS=macos ;;
    MINGW*|MSYS*|CYGWIN*) OS=windows ;;
    *) OS="$(uname -s | tr '[:upper:]' '[:lower:]')" ;;
esac
ARCH="$(uname -m)"
DATE="$(date +%Y-%m-%d)"
BASE="${NAME}_v${VERSION}_${DATE}"
DEST="$OUT_ROOT/$NAME/$BASE"

# ------------------------------------------------------------------ vérifications

COMMIT="(pas de dépôt git)"
DIRTY=0
if [[ $IS_GIT == 1 ]]; then
    if git rev-parse --verify -q HEAD >/dev/null; then
        COMMIT="$(git rev-parse --short HEAD) ($(git log -1 --format=%cd --date=short), branche $(git branch --show-current))"
    else
        COMMIT="(aucun commit)"
        ALLOW_DIRTY=1
    fi
    # Seuls les fichiers suivis comptent : les fichiers non suivis (médias,
    # données de test…) ne sont ni archivés ni bloquants.
    if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then
        DIRTY=1
        if [[ $ALLOW_DIRTY == 0 ]]; then
            git status --short --untracked-files=no >&2
            die "modifications non commitées. Commitez-les, ou relancez avec --dirty pour les inclure."
        fi
        COMMIT="$COMMIT + modifications non commitées"
    fi
fi

if [[ -e "$DEST" ]]; then
    [[ $FORCE == 1 ]] || die "$DEST existe déjà (utilisez -f pour remplacer, ou changez de version)."
    rm -rf "$DEST"
fi

# Archive <dossier> (relatif au répertoire courant) vers <sortie>.tar.gz.
make_archive() { # sortie dossier
    tar -czf "$1" "$2"
}

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$DEST"

# ------------------------------------------------------------------ sources

info "$NAME v$VERSION — $COMMIT"
SRC_ARCHIVE="$DEST/${BASE}_src.tar.gz"
mkdir -p "$STAGE/${BASE}_src"
if [[ $IS_GIT == 1 ]]; then
    # Fichiers suivis, dans leur état actuel (identique au commit si pas --dirty).
    git ls-files -z | while IFS= read -r -d '' f; do
        [[ -e "$f" ]] || continue # fichier supprimé non commité
        mkdir -p "$STAGE/${BASE}_src/$(dirname "$f")"
        cp -p "$f" "$STAGE/${BASE}_src/$f"
    done
else
    tar -C "$ROOT" -cf - \
        --exclude=.git --exclude=target --exclude=node_modules --exclude=dist --exclude=build \
        --exclude=__pycache__ --exclude=.venv . | tar -C "$STAGE/${BASE}_src" -xf -
fi
(cd "$STAGE" && make_archive "$SRC_ARCHIVE" "${BASE}_src")
info "sources : $SRC_ARCHIVE"

# ------------------------------------------------------------------ historique

# Historique git complet en un seul fichier, à titre d'information : restauration
# avec `git clone <fichier>.bundle <dossier>`. Les sources ne dépendent pas de lui.
HISTORY_FILE=""
if [[ $WITH_HISTORY == 1 && $IS_GIT == 1 ]] && git rev-parse --verify -q HEAD >/dev/null; then
    HISTORY_FILE="$DEST/${BASE}_history.bundle"
    git bundle create "$HISTORY_FILE" --all 2>/dev/null
    info "historique : $HISTORY_FILE ($(git rev-list --all --count) commits)"
fi

# ------------------------------------------------------------------ build

BUILD_ARCHIVE=""
TOOLCHAIN=""
if [[ $DO_BUILD == 1 && -n "$BUILD_CMD" ]]; then
    info "build : $BUILD_CMD"
    if [[ "$BUILD_CMD" == "cargo build --release" && ${#ARTIFACTS[@]} -eq 0 ]]; then
        # Cargo : on récupère la liste exacte des exécutables produits.
        mapfile -t ARTIFACTS < <(
            cargo build --release --message-format=json-render-diagnostics \
                | grep -o '"executable":"[^"]*"' | sed 's/^"executable":"//; s/"$//' | sort -u
        )
        TOOLCHAIN="$(rustc --version 2>/dev/null || true)"
    else
        bash -c "$BUILD_CMD"
    fi
    [[ ${#ARTIFACTS[@]} -gt 0 ]] || die "aucun fichier de build à archiver (définissez ARTIFACTS dans .archive.conf)"

    BIN_DIR="$STAGE/${BASE}_${OS}-${ARCH}"
    mkdir -p "$BIN_DIR"
    for a in "${ARTIFACTS[@]}" "${EXTRA_FILES[@]}"; do
        [[ -e "$a" ]] || die "fichier introuvable : $a"
        cp -pR "$a" "$BIN_DIR/"
    done
    BUILD_ARCHIVE="$DEST/${BASE}_${OS}-${ARCH}.tar.gz"
    (cd "$STAGE" && make_archive "$BUILD_ARCHIVE" "$(basename "$BIN_DIR")")
    info "build : $BUILD_ARCHIVE"
elif [[ $DO_BUILD == 1 ]]; then
    info "pas de commande de build connue : sources seulement (BUILD_CMD dans .archive.conf)"
fi

# ------------------------------------------------------------------ infos & sommes

{
    echo "Projet    : $NAME"
    echo "Version   : $VERSION"
    echo "Archivé le: $(date '+%Y-%m-%d %H:%M')"
    echo "Commit    : $COMMIT"
    echo "Machine   : $OS-$ARCH ($(uname -sr))"
    [[ -n "$TOOLCHAIN" ]] && echo "Outils    : $TOOLCHAIN"
    [[ -n "$BUILD_ARCHIVE" ]] && echo "Build     : $BUILD_CMD"
    [[ -n "$HISTORY_FILE" ]] && echo "Historique: $(basename "$HISTORY_FILE") — git clone $(basename "$HISTORY_FILE") $NAME"
    echo
    echo "Contenu :"
    for a in "$DEST"/*.tar.gz; do
        echo "  $(basename "$a")  ($(du -h "$a" | cut -f1))"
        tar -tzf "$a" | grep -v '/$' | sed 's/^/      /' | head -n 200
    done
} > "$DEST/INFO.txt"
(cd "$DEST" && shopt -s nullglob && sha256sum ./*.tar.gz ./*.bundle | sed 's| \./| |' > SHA256SUMS)

info "archive prête : $DEST"
