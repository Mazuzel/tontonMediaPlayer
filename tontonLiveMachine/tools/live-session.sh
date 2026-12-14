#!/bin/bash
# Session « Tonton Live » : Xfce en X11, réglée pour le live, à choisir à
# l'écran de connexion à la place de GNOME.
#
#   sudo tools/live-session.sh --install   # l'ajoute à l'écran de connexion
#   sudo tools/live-session.sh --remove    # la retire
#   (sans argument : la session elle-même, lancée par l'écran de connexion)
#
# Pourquoi (mesures et détails : doc/machine-live.md §3.11) : sur le portable de
# 2011, GNOME prenait 20 à 32 % d'un cœur (gnome-shell) plus 6 % (Xwayland, par
# lequel passe Stage Mapper). Xfce en X11 sans compositeur ne fait presque rien
# quand rien ne bouge à l'écran, et Stage Mapper y parle X11 directement.
#
# Paquets (Arch / CachyOS ; xorg-server est déjà là avec GNOME) :
#   sudo pacman -S --needed xfce4-session xfwm4 xfce4-panel xfce4-settings
# xfce4-settings sert à placer le projecteur (Paramètres > Affichage). Pas de
# bureau (xfdesktop), de gestionnaire de fichiers ni d'économiseur d'écran :
# rien qui tourne pour rien. Terminal : celui de la machine (alacritty ici).
#
# Ce que la session règle à chaque ouverture, avant de lancer Xfce :
#   - écran : jamais de mise en veille ni d'économiseur (le projecteur reste
#     allumé pendant tout le concert) ;
#   - xfwm4 : compositeur coupé (LIVE_COMPOSITING=yes pour le garder, si la
#     vidéo se déchire sur le projecteur), un seul espace de travail ;
#   - sons d'événements de l'interface coupés (ils passeraient dans le graphe
#     audio) ;
#   - Xfce ne rouvre pas à la connexion suivante les fenêtres de la dernière
#     fois ;
#   - programmes de démarrage automatique inutiles au live écartés de cette
#     session seulement (indexeur de fichiers, agent de géolocalisation,
#     accueil de CachyOS) : GNOME n'est pas touché ;
#   - TONTON_BUNDLE=~/MJP si ce dossier existe et que la variable n'est pas déjà
#     définie : tlm, Patch Grid et Stage Mapper y trouvent le bundle de scène.
# Les réglages Xfce sont dans ~/.config/xfce4 (utilisés seulement par cette
# session) ; les écarts de démarrage dans ~/.config/autostart, limités à Xfce.
#
# Reste à faire à la main dans la session, avant de jouer :
#   tools/stage-mode.sh on     (voir COMMANDES.md, « Avant de jouer »)

set -u

DESKTOP_FILE=/usr/share/xsessions/tonton-live.desktop

install_session() {
    if [ "$(id -u)" != 0 ]; then echo "à lancer avec sudo" >&2; exit 1; fi
    local self
    self=$(readlink -f "$0")
    mkdir -p "$(dirname "$DESKTOP_FILE")"
    cat > "$DESKTOP_FILE" <<EOF
[Desktop Entry]
Name=Tonton Live (Xfce, X11)
Comment=Session légère pour le live : tlm, Patch Grid, Stage Mapper
Exec=$self
TryExec=xfce4-session
Type=Application
DesktopNames=XFCE
EOF
    echo "session ajoutée : $DESKTOP_FILE -> $self"
    echo "à l'écran de connexion : choisir l'utilisateur, puis la roue dentée en bas à droite"
    command -v xfce4-session >/dev/null || echo "xfce4-session manque : sudo pacman -S --needed xfce4-session xfwm4 xfce4-panel xfce4-settings"
}

remove_session() {
    if [ "$(id -u)" != 0 ]; then echo "à lancer avec sudo" >&2; exit 1; fi
    rm -f "$DESKTOP_FILE" && echo "session retirée de l'écran de connexion"
}

# Réglage Xfce, créé s'il n'existe pas. $1 canal, $2 propriété, $3 type, $4 valeur
xfset() { xfconf-query -c "$1" -p "$2" -n -t "$3" -s "$4" 2>/dev/null || xfconf-query -c "$1" -p "$2" -s "$4"; }

# Écarte un programme de démarrage automatique de Xfce seulement.
# - Entrée du système (/etc/xdg/autostart) : copiée dans ~/.config/autostart,
#   qui la remplace, en retirant XFCE de OnlyShowIn ou en l'ajoutant à
#   NotShowIn. Une copie déjà là n'est pas touchée.
# - Entrée propre à l'utilisateur (déjà dans ~/.config/autostart, sans
#   OnlyShowIn) : on y ajoute XFCE à NotShowIn, sur place.
hide_in_xfce() {
    local src="/etc/xdg/autostart/$1" dst="$HOME/.config/autostart/$1"
    if [ -f "$dst" ] && [ ! -f "$src" ]; then
        grep -q '^OnlyShowIn=' "$dst" && return 0
        grep -q '^NotShowIn=.*XFCE;' "$dst" && return 0
        if grep -q '^NotShowIn=' "$dst"; then
            sed -i '/^NotShowIn=/s/$/XFCE;/' "$dst"
        else
            sed -i '/^\[Desktop Entry\]/a NotShowIn=XFCE;' "$dst"
        fi
        return 0
    fi
    [ -f "$src" ] && [ ! -e "$dst" ] || return 0
    mkdir -p "$HOME/.config/autostart"
    if grep -q '^OnlyShowIn=' "$src"; then
        sed -e '/^OnlyShowIn=/s/XFCE;//' "$src" > "$dst"
    elif grep -q '^NotShowIn=' "$src"; then
        sed -e '/^NotShowIn=/s/$/XFCE;/' "$src" > "$dst"
    else
        { cat "$src"; echo "NotShowIn=XFCE;"; } > "$dst"
    fi
    echo "# Copie de $src par tools/live-session.sh (tontonLiveMachine) : pas dans la session du live" >> "$dst"
}

run_session() {
    local log="${XDG_CACHE_HOME:-$HOME/.cache}/tlm/live-session.log"
    mkdir -p "$(dirname "$log")"
    exec >"$log" 2>&1
    echo "session Tonton Live : $(date '+%F %T')"

    if ! command -v xfce4-session >/dev/null || ! command -v xfwm4 >/dev/null; then
        echo "Xfce manque : sudo pacman -S --needed xfce4-session xfwm4 xfce4-panel xfce4-settings"
        exit 1
    fi

    # l'écran ne s'éteint jamais
    xset s off s noblank -dpms

    xfset xfwm4 /general/use_compositing bool "$([ "${LIVE_COMPOSITING:-no}" = yes ] && echo true || echo false)"
    xfset xfwm4 /general/workspace_count int 1
    xfset xsettings /Net/EnableEventSounds bool false
    xfset xsettings /Net/EnableInputFeedbackSounds bool false
    xfset xfce4-session /general/SaveOnExit bool false

    hide_in_xfce localsearch-3.desktop
    hide_in_xfce tracker-miner-fs-3.desktop
    hide_in_xfce geoclue-demo-agent.desktop
    hide_in_xfce cachyos-hello.desktop

    if [ -z "${TONTON_BUNDLE:-}" ] && [ -d "$HOME/MJP" ]; then
        export TONTON_BUNDLE="$HOME/MJP"
    fi
    echo "TONTON_BUNDLE=${TONTON_BUNDLE:-}"

    exec xfce4-session
}

case "${1:-}" in
--install) install_session ;;
--remove)  remove_session ;;
"")        run_session ;;
*)         sed -n '2,7s/^# \{0,1\}//p' "$0"; exit 1 ;;
esac
