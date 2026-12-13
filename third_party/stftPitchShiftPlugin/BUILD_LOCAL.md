# Compilation locale (setup live MJP)

Plugin utilisé en LV2 dans Ultra Pate (ligne MAZ du rack `~/MJP/rack.json`,
états Bebe et Grave). **Toujours compiler avec `-DFASTMATH=ON`** :

```sh
cmake -DCMAKE_BUILD_TYPE=Release -DFASTMATH=ON -B build -S .
cmake --build build -j2          # ≈ 5 min ; -j2 pour ne pas saturer la machine
cp -a build/StftPitchShiftPlugin_artefacts/Release/LV2/StftPitchShiftPlugin.lv2/. \
      ~/.lv2/StftPitchShiftPlugin.lv2/
```

Vérifier que l'option est prise : la configuration affiche `-- Enabling fast
math`, et `grep ffast-math build/CMakeFiles/StftPitchShiftPlugin.dir/flags.make`
trouve quelque chose. Quitter Ultra Pate avant de remplacer le `.so`.

Pourquoi : mesuré le 2026-11-26 avec les réglages du rack (bloc 128, DFT 1024,
overlap 4, low latency, 3 étages distincts), le traitement coûte ≈ 24 % d'un
cœur sans fast-math et ≈ 13 % avec. Les étages pèsent peu (≈ 1 point chacun,
les étages de même valeur sont fusionnés) ; ce qui coûte est le nombre de
trames FFT. Si besoin d'en gagner plus : DFT 512 ou overlap 2 divisent encore
le coût par deux chacun, mais changent le son (à juger à l'oreille).

Version sans fast-math gardée dans
`~/.lv2-backup/StftPitchShiftPlugin.lv2.sans-fastmath` (pour revenir en
arrière : la recopier dans `~/.lv2/StftPitchShiftPlugin.lv2`).

## Modification locale : « Low latency » bloqué à vrai (2026-12-13)

Décochée par erreur, la case ajoutait une latence énorme en live. Dans
`src/StftPitchShiftPlugin/Parameters.cpp`, `lowlatency()` rend toujours vrai
(défaut vrai, un état enregistré décoché est relu coché) ; `Editor.cpp`
grise la ligne de la case, qui reste visible et cochée. Version d'avant :
`~/.lv2-backup/StftPitchShiftPlugin.lv2.avant-lowlatency-bloque`.
