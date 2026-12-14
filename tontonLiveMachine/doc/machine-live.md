# Préparer une machine pour le live

Ce qui, sur l'ordinateur lui-même (et non dans tlm, Patch Grid ou Stage
Mapper), peut faire craquer l'audio, comment le trouver et comment l'écarter.
Écrit d'après les mesures sur le portable de 2011 (i5-2410M, 2 cœurs / 4
threads, 3,7 Go, CachyOS, GNOME 51) en décembre 2026 ; la méthode vaut pour
n'importe quelle machine Linux.

En bref, avant chaque concert :

```sh
# à l'écran de connexion : session « Tonton Live (Xfce, X11) » (§3.11)
tools/stage-mode.sh on        # tout ce qui suit, réversible
# … le concert …
tools/stage-mode.sh off
```

et la checklist « Avant de jouer » de `COMMANDES.md`.

## 1. Pourquoi un craquement

PipeWire fait tourner tout le graphe audio par cycles d'un quantum (256 trames
à 48 kHz = 5,33 ms dans le setup actuel). À chaque cycle, chaque client (tlm,
Patch Grid) doit avoir fini son bloc avant l'échéance. **Un seul client en
retard, une seule fois, et c'est un xrun pour tout le monde** : un trou ou un
clic dans la sortie. tlm en affiche le compteur ; `pw-top` aussi (colonne
`ERR`).

La charge **moyenne** dit peu : sur le portable de 2011, Patch Grid prenait
1,3 à 1,5 ms par cycle sur 5,33, soit 25 % du budget, et faisait pourtant un
ou deux craquements par morceau. Ce sont les **pics** qui comptent : un cycle
sur des milliers qui dure trois ou quatre fois plus que d'habitude, parce que
quelque chose d'autre sur la machine a pris la main au mauvais moment.

## 2. Trouver ce qui dérange : la méthode

### Voir s'il y a des pics

```sh
pw-top                       # en jouant : BUSY (temps par cycle), ERR (xruns)
```

### Enregistrer chaque cycle

`pw-profiler` note, pour chaque cycle, quand chaque client s'est réveillé et
quand il a fini :

```sh
pw-profiler -o profiler.log  # Ctrl-C pour arrêter ; 187 cycles par seconde
```

Format : une ligne par cycle, champs séparés par des tabulations, virgule
décimale. Champ 1 : durée du cycle en µs (**0 = cycle manqué**, c'est-à-dire
un xrun). Puis, par client, un groupe de 8 champs : identifiant du nœud (celui
de `pw-top`), signal, réveil, fin, puis latence de réveil et **durée de
traitement** (fin − réveil), en µs.

Ce qu'on en tire :
- les cycles manqués et leur heure (en cumulant le champ 1) ;
- la durée de traitement de chaque client : médiane, 99e centile, maximum ;
- **la périodicité des pics** : c'est elle qui a trahi Vitals (section 3.1).
  Prendre l'heure de chaque cycle manqué modulo 1, 2, 5, 10, 60 s : si elles
  tombent toutes à la même phase, la cause est une tâche périodique de la
  machine, pas l'audio.

### Ce que fait le reste de la machine au même moment

Relever toutes les 50 ms, pour les threads de chaque programme, le temps
processeur (`/proc/<pid>/task/<tid>/stat`, champs utime + stime) et les
défauts de page majeurs (champ `majflt` : de la mémoire relue depuis le disque
ou le swap, qui bloque le thread). Croiser avec les heures des cycles manqués.

`tools/mesure_live.py` fait un relevé plus large chaque seconde (pw-top,
occupation des cœurs, fréquence, température `coretemp`, throttling) : voir
« Mesurer une répétition » dans `COMMANDES.md`.

### Confirmer par l'expérience

Un soupçon se confirme en retirant la cause pendant 30 s sous `pw-profiler`,
la config du live ouverte, puis en la remettant. C'est ainsi que Vitals a été
mis en cause : 0 cycle manqué et Patch Grid plafonné à 2,8 ms sans lui, des
pics à 3–8,5 ms toutes les 5 s avec lui.

## 3. Ce qui a été trouvé

### 3.1 Une extension de barre système : Vitals (cause des craquements)

**Mesuré le 2026-12-14** : 8 xruns sur 9 pendant le jeu tombaient à la même
phase d'une grille de 5 s (3,20 à 3,28 s modulo 5), le rythme de
rafraîchissement de l'extension GNOME Vitals (`update-time` = 5 par défaut ;
température, processeur, mémoire, disque dans la barre). Désactivée : plus
aucun pic.

Le mécanisme exact n'est pas établi. La lecture la plus lente de Vitals (le
capteur de température `asus`, 25–32 ms, via ACPI/WMI) ne provoque **pas** de
pic quand on la fait seule : c'est autre chose dans son rafraîchissement, ou
le redessin de la barre qui suit.

Règle générale : **pas de moniteur système permanent dans la barre** (Vitals,
system-monitor, etc.) sur une machine de live. Vitals a été désinstallé du
portable. Le PC Asus (i7-7700HQ) avait Resource Monitor, rafraîchi toutes les
secondes : même famille, non mesuré. Pour surveiller ponctuellement : `htop`,
`btop`, fermés avant de jouer. `tools/stage-mode.sh on` désactive les
extensions de surveillance connues (Vitals, Resource Monitor, system-monitor,
TopHat, Astra Monitor, Freon…) et `off` les réactive ; il liste les autres.

À vérifier sur une autre machine : un capteur lent se repère en chronométrant
les lectures de `/sys/class/hwmon/*/temp*_input` et
`/sys/class/power_supply/*/uevent` (sur le portable : `asus` 32 ms, batterie
6 ms, `coretemp` 0,2 ms).

### 3.2 Les tâches planifiées qui partent au démarrage

Les timers systemd marqués `Persistent=true` rattrapent leur heure manquée
dans les minutes qui suivent le démarrage. Un portable éteint entre deux
concerts les lance donc **pendant la balance**. Sur le portable (CachyOS) :
- `plocate-updatedb` : parcourt tout le disque ;
- `fstrim` : TRIM du SSD, peut bloquer les accès disque ;
- `snapper-cleanup` : 10 min après le démarrage puis toutes les heures,
  supprime des snapshots btrfs (puis le nettoyeur btrfs du noyau travaille) ;
- `man-db`, `logrotate`, `shadow`, `archlinux-keyring-wkd-sync`,
  `cachyos-rate-mirrors` (teste les miroirs).

`systemctl list-timers --all` les montre avec leur prochaine heure.
`tools/stage-mode.sh on` arrête tous les timers actifs (et les tâches qu'ils
ont lancées si elles tournent) ; `off` les relance.

### 3.3 L'indexeur de fichiers

GNOME indexe le dossier personnel (`localsearch`, anciennement `tracker`) et
se réveille à chaque changement de fichiers : enregistrer le rack, compiler,
déplacer des médias. Il lit alors les métadonnées des vidéos.

- Pendant le live : `tools/stage-mode.sh on` le suspend.
- Pour de bon, sur les dossiers lourds : un dossier qui contient `.git`,
  `.nomedia`, `.trackerignore` ou `.hg` n'est jamais indexé
  (`gsettings get org.freedesktop.Tracker3.Miner.Files
  ignored-directories-with-content`). `~/MJP` et le dépôt ont un `.git` ;
  `~/MJP-media-originals` a reçu un `.nomedia` (2026-12-15). Vérifier un
  fichier : `localsearch info <fichier>`.

### 3.4 Réseau sans fil et Bluetooth

NetworkManager fait des scans wifi périodiques ; selon la puce (ici ath9k),
ils peuvent retarder les interruptions. Le live n'a besoin d'aucun réseau :
tlm, Patch Grid et Stage Mapper se parlent sur `127.0.0.1`.
`tools/stage-mode.sh on` coupe wifi, WWAN et Bluetooth (`--keep-network` pour
les garder).

### 3.5 La mémoire

Avec 3,7 Go, la marge est mince. Un xrun mesuré (59 s le 2026-12-14) coïncide
avec une rafale de défauts de page majeurs dans Patch Grid (≈ 90 en une
seconde) : du code ou des données de plugin évincés de la mémoire pour faire
de la place, puis relus depuis le disque. Le swap est en zram (compressé en
mémoire), avec `vm.swappiness = 150`, le réglage de CachyOS pour zram.

- Fermer ce qui ne sert pas au live : navigateur, Claude Code (≈ 200 Mo),
  gnome-usage, pCloud, Nautilus, Geany. `tools/stage-mode.sh` liste les plus
  gourmands.
- `free -h` avant de jouer : viser 1,5 Go disponibles ou plus.
- Piste non faite : que Patch Grid verrouille sa mémoire (`mlockall`), ce qui
  demande de relever la limite `memlock` (8 Mo par défaut ici).

### 3.6 Transparent huge pages

En mode `always`, le noyau compacte la mémoire en arrière-plan pour former de
grandes pages, ce qui peut faire des pauses. Pour l'audio, on recommande
`madvise` (seulement pour les programmes qui le demandent). Pas de mesure qui
l'incrimine ici ; `tools/stage-mode.sh on` le règle par précaution.

### 3.7 Le processeur

- **Gouverneur `performance`** : avec `schedutil`, les cœurs du portable
  restaient vers 2,26 GHz en jeu au lieu de 2,9 GHz (turbo). Sur ce processeur
  (Sandy Bridge, `intel_cpufreq`, sans préférence d'énergie réglable), le
  profil « Performance » de GNOME ne change pas le gouverneur : il faut le
  régler directement, ce que fait `tools/stage-mode.sh on`. Pour qu'il le soit
  à chaque démarrage : `GOVERNOR='performance'` dans
  `/etc/default/cpupower-service.conf`, puis
  `sudo systemctl enable --now cpupower`.
- **Veilles profondes** : tlm tient `/dev/cpu_dma_latency` à 0 tant qu'il
  joue (groupe `audio` requis). Sur le portable, la veille la plus profonde
  (C7) se réveille en ≈ 110 µs, négligeable devant 5,33 ms.
- **Cœurs séparés** : Stage Mapper sur la première moitié des cœurs physiques,
  l'audio et les interruptions USB sur l'autre (`tools/audio-prio.sh`, et
  `tools/run.sh` de Stage Mapper), d'après la topologie de la machine.

### 3.8 Le noyau

Le portable tourne `linux-cachyos` en préemption « full »
(`journalctl -k | grep "Dynamic Preempt"`), pas un noyau PREEMPT_RT. Ça suffit
pour un quantum de 5,33 ms : sans Vitals, aucun xrun mesuré. Pour plus de
marge (quantum plus petit, machine plus chargée) : `linux-cachyos-rt-bore`.

Vérifiés et sans souci sur le portable : pas d'ordonnanceur sched_ext chargé
(`scx_loader` installé mais inactif), throttling temps réel désactivé
(`/proc/sys/kernel/sched_rt_runtime_us` = 1000000), watchdog NMI coupé.

### 3.9 Ce qui peut couper l'image ou s'afficher

Pas des xruns, mais des surprises de concert :
- **Extinction de l'écran** : GNOME éteint tous les écrans, vidéoprojecteur
  compris, après 15 min sans clavier ni souris (`idle-delay`), puis verrouille
  la session. Sur batterie, la machine se met en veille. Ni Stage Mapper ni
  tlm ne l'empêchent. `tools/stage-mode.sh on` coupe extinction, verrouillage,
  assombrissement et veille ; `off` remet les réglages d'avant.
- **Notifications** : `on` passe en « Ne pas déranger ».
- **Clients de synchronisation** (Dropbox, pCloud…) : ils parcourent les
  fichiers et démarrent avec la session. `on` les signale ; les quitter à la
  main.

### 3.10 Redémarrer après le mode concert

Les réglages de session (écran, notifications, extensions, animations), le
wifi et le profil d'énergie survivent au redémarrage ; les timers, l'indexeur
et le gouverneur reviennent. Si la machine est préparée à la maison puis
rallumée sur place : relancer `tools/stage-mode.sh on`. Il reconnaît un mode
concert d'avant le redémarrage, réapplique tout et garde l'état d'origine noté
la première fois. `status` le signale.

Les timers « Persistent » partent au démarrage, certains tout de suite,
d'autres après un délai au hasard (jusqu'à 12 h pour `man-db`) : lancer `on`
dès la connexion, il arrête aussi les tâches déjà lancées.

### 3.11 Le bureau : une session Xfce pour le live

Sur le portable, le bureau était le plus gros consommateur après Patch Grid :
gnome-shell 20 à 32 % d'un cœur, Xwayland 6 % de plus. Stage Mapper passe par
Xwayland (GLFW 3.3 ne parle pas Wayland). Xfce en X11, compositeur coupé, ne
calcule presque rien quand rien ne bouge à l'écran, et Stage Mapper y parle X11
directement.

`tools/live-session.sh` ajoute une session « Tonton Live (Xfce, X11) » à
l'écran de connexion. GNOME reste là pour le reste du temps : on choisit la
session à la connexion (roue dentée en bas à droite, après avoir choisi
l'utilisateur).

```sh
sudo pacman -S --needed xfce4-session xfwm4 xfce4-panel xfce4-settings
sudo tools/live-session.sh --install    # --remove pour la retirer
```

Ce qu'elle règle à chaque ouverture (détail en tête du script) : écran jamais
mis en veille (le projecteur reste allumé), compositeur coupé, un seul espace
de travail, sons de l'interface coupés (ils passeraient dans le graphe audio),
pas de réouverture des fenêtres de la session précédente, `TONTON_BUNDLE=~/MJP`
pour les trois applis. Elle écarte aussi, de Xfce seulement, les programmes de
démarrage automatique inutiles au live : l'indexeur (§3.3), l'agent de
géolocalisation et l'accueil de CachyOS. Journal de la session :
`~/.cache/tlm/live-session.log`.

Le gestionnaire de connexion (GDM 51) lance encore les sessions X11 des
autres bureaux (`/usr/lib/gdm-x-session`) même si GNOME n'est plus qu'en
Wayland. Si une version future ne le fait plus : depuis une console texte
(Ctrl+Alt+F3), après s'être déconnecté de GNOME,
`startx /chemin/vers/tools/live-session.sh`.

Points à vérifier à la première utilisation :
- **le projecteur** : Paramètres > Affichage pour placer l'écran du
  projecteur, puis la position de la fenêtre dans les réglages de Stage
  Mapper (`window_pos_x` / `window_pos_y` de `stage_mapper.xml` : celles du
  bundle sont celles de l'Asus) ;
- **déchirure de l'image** : sans compositeur, une vidéo peut se « déchirer »
  horizontalement (Stage Mapper n'attend pas la synchro verticale). Si ça se
  voit sur le projecteur : `LIVE_COMPOSITING=yes` (dans
  `~/.config/environment.d/`, ou garder le compositeur par
  `xfconf-query -c xfwm4 -p /general/use_compositing -s true` et retirer la
  ligne du script) ; à mesurer, le compositeur de xfwm4 coûte peu ;
- **la mesure** : la même répétition sous GNOME puis sous cette session, avec
  `tools/mesure_live.py` (et `pw-profiler`, §2), pour chiffrer le gain.

## 4. Après une mise à jour du système

Les paquets AUR (`paru -Qm`) ne sont pas recompilés quand les dépôts
officiels avancent. Le 2026-12-14, une mise à jour a cassé deux choses :
`freeimage` (Stage Mapper ne démarrait plus : OpenEXR et libraw plus récents)
et l'extension Vitals (GNOME 51). Après une grosse mise à jour :

```sh
paru -Sua --devel                    # paquets AUR et -git
ldd <binaire> | grep "not found"     # bibliothèques manquantes d'une appli
```

Ne pas mettre à jour le système juste avant un concert.
