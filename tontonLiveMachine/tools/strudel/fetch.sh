#!/bin/sh
# Récupère Strudel et ses dépendances depuis le registre npm (pas besoin de
# Node) vers crates/tlm-strudel/js/. À relancer pour changer de version.
set -eu
cd "$(dirname "$0")/../.."
OUT=crates/tlm-strudel/js
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# paquet version fichier-dans-le-paquet destination
fetch() {
    mkdir -p "$TMP/$1"
    curl -sfL "https://registry.npmjs.org/$1/-/$(basename "$1")-$2.tgz" | tar xz -C "$TMP/$1"
    mkdir -p "$(dirname "$OUT/$4")"
    cp "$TMP/$1/package/$3" "$OUT/$4"
}

STRUDEL=1.2.6
fetch @strudel/core $STRUDEL dist/index.mjs strudel-core.mjs
fetch @strudel/mini $STRUDEL dist/index.mjs strudel-mini.mjs
fetch @strudel/transpiler $STRUDEL dist/index.mjs strudel-transpiler.mjs
cp "$TMP/@strudel/core/package/LICENSE" "$OUT/LICENSE-strudel"
fetch fraction.js 5.3.4 dist/fraction.mjs fraction.mjs
fetch acorn 8.19.0 dist/acorn.mjs acorn.mjs
fetch astring 1.9.0 dist/astring.mjs astring.mjs
for f in index sync async walker; do
    fetch estree-walker 3.0.3 src/$f.js estree-walker/$f.js
done
echo "Strudel $STRUDEL → $OUT"
