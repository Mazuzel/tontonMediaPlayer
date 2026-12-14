#!/bin/bash
# Mode concert : écarte ce qui, sur la machine, peut prendre du processeur, de
# la mémoire ou du disque par surprise pendant le jeu, et provoquer des xruns.
#
#   tools/stage-mode.sh on                  # avant la balance
#   tools/stage-mode.sh on --keep-network   # idem, sans couper wifi ni Bluetooth
#   tools/stage-mode.sh off                 # après le concert : tout revient
#   tools/stage-mode.sh status              # état de chaque réglage
#
# À lancer en utilisateur normal (pas avec sudo) : le script demande le mot de
# passe une fois pour les réglages système, et règle lui-même ceux de la
# session (indexeur, animations).
#
# Ce que fait `on` (détails, mesures et raisons : doc/machine-live.md) :
#   1. timers systemd (système et utilisateur) arrêtés, et les tâches qu'ils
#      ont lancées si elles tournent : mise à jour de la base `locate`, TRIM du
#      SSD, nettoyage des snapshots, rotation des journaux, miroirs… Beaucoup
#      sont « Persistent » et partent dans les minutes qui suivent le démarrage
#      quand leur heure est passée machine éteinte, c'est-à-dire en pleine
#      balance ;
#   2. indexeur de fichiers GNOME (localsearch, ex-tracker) suspendu ;
#   3. wifi, WWAN et Bluetooth coupés (scans périodiques ; tout le live passe
#      par 127.0.0.1), sauf avec --keep-network ;
#   4. transparent huge pages en `madvise` (pas de compactage mémoire de fond
#      pour les programmes qui ne l'ont pas demandé) ;
#   5. processeur au maximum : gouverneur `performance` et, s'il existe, profil
#      `performance` de power-profiles-daemon ;
#   6. animations de GNOME désactivées.
# Puis il liste les extensions GNOME actives et les programmes les plus
# gourmands en mémoire, à fermer à la main si possible.
#
# L'état d'origine de chaque réglage est gardé dans ~/.cache/tlm/stage-mode/ :
# `off` remet exactement ce qu'il y avait (wifi coupé avant reste coupé, etc.).
# Les réglages système reviennent aussi seuls au redémarrage, sauf les
# animations : lancer `off` dans tous les cas.
#
# Chaque étape est sautée sans erreur quand l'outil ou le réglage n'existe pas
# sur la machine (pas de GNOME, pas de NetworkManager, autre indexeur…).

set -uo pipefail

STATE="${XDG_CACHE_HOME:-$HOME/.cache}/tlm/stage-mode"
INDEXERS=(localsearch-3.service tracker-miner-fs-3.service)
THP=/sys/kernel/mm/transparent_hugepage/enabled

say()  { printf '%s\n' "$*"; }
step() { printf '\n== %s\n' "$*"; }
warn() { printf '   ! %s\n' "$*" >&2; }
have() { command -v "$1" >/dev/null 2>&1; }

# Valeur entre crochets d'un fichier du noyau : « always [madvise] never » -> madvise
bracketed() { sed -n 's/.*\[\(.*\)\].*/\1/p' "$1"; }

save()    { printf '%s\n' "$2" > "$STATE/$1"; }
saved()   { cat "$STATE/$1" 2>/dev/null; }

# Timers actifs (une unité par ligne). $1 : --system ou --user
active_timers() {
    systemctl "$1" list-units --type=timer --state=active --plain --no-legend 2>/dev/null | awk '{print $1}'
}

# --- on -----------------------------------------------------------------------

stage_on() {
    local keep_network=$1
    if [ -e "$STATE/on" ]; then
        say "Le mode concert est déjà actif (depuis $(saved on)). « off » d'abord pour le relancer."
        exit 1
    fi
    mkdir -p "$STATE"
    sudo -v || { warn "sudo refusé : rien n'est changé"; exit 1; }

    step "1. Timers systemd"
    local scope timers services timer unit
    for scope in --system --user; do
        timers=$(active_timers "$scope")
        save "timers$scope" "$timers"
        [ -n "$timers" ] || { say "   $scope : aucun timer actif"; continue; }
        # les tâches déjà lancées par ces timers, si elles tournent encore
        services=""
        for timer in $timers; do
            unit=$(systemctl "$scope" show -p Unit --value "$timer" 2>/dev/null)
            if [ -n "$unit" ] && systemctl "$scope" is-active --quiet "$unit"; then services="$services $unit"; fi
        done
        if [ "$scope" = --system ]; then
            # shellcheck disable=SC2086
            sudo systemctl stop $timers $services || warn "arrêt incomplet des timers système"
        else
            # shellcheck disable=SC2086
            systemctl --user stop $timers $services || warn "arrêt incomplet des timers utilisateur"
        fi
        say "   $scope : arrêtés : $(echo $timers | tr '\n' ' ')"
        [ -z "$services" ] || say "   tâches en cours arrêtées :$services"
    done

    step "2. Indexeur de fichiers"
    local svc stopped=""
    for svc in "${INDEXERS[@]}"; do
        systemctl --user cat "$svc" >/dev/null 2>&1 || continue
        # masqué jusqu'au redémarrage : sinon une recherche dans Fichiers le relance
        systemctl --user mask --runtime --quiet "$svc" && systemctl --user stop "$svc" && stopped="$stopped $svc"
    done
    save indexers "$stopped"
    say "   ${stopped:+suspendu :$stopped}${stopped:-aucun indexeur trouvé}"

    step "3. Réseau sans fil et Bluetooth"
    if [ "$keep_network" = yes ]; then
        say "   gardés (--keep-network)"
    else
        if have nmcli; then
            save wifi "$(nmcli radio wifi 2>/dev/null)"
            save wwan "$(nmcli radio wwan 2>/dev/null)"
            nmcli radio wifi off && nmcli radio wwan off 2>/dev/null
            say "   wifi et WWAN coupés (avant : wifi $(saved wifi), wwan $(saved wwan))"
        else
            say "   pas de NetworkManager : wifi laissé tel quel"
        fi
        if have rfkill && rfkill list bluetooth 2>/dev/null | grep -q .; then
            if rfkill list bluetooth | grep -q "Soft blocked: yes"; then save bluetooth blocked; else save bluetooth unblocked; fi
            rfkill block bluetooth 2>/dev/null || sudo rfkill block bluetooth
            say "   Bluetooth coupé (avant : $(saved bluetooth))"
        fi
    fi

    step "4. Transparent huge pages"
    if [ -e "$THP" ]; then
        save thp "$(bracketed "$THP")"
        echo madvise | sudo tee "$THP" >/dev/null && say "   madvise (avant : $(saved thp))"
    else
        say "   non disponibles sur ce noyau"
    fi

    step "5. Processeur"
    local govs=(/sys/devices/system/cpu/cpu*/cpufreq/scaling_governor)
    if [ -e "${govs[0]}" ]; then
        save governor "$(cat "${govs[0]}")"
        if grep -qw performance /sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors 2>/dev/null; then
            printf 'performance\n' | sudo tee "${govs[@]}" >/dev/null
            say "   gouverneur performance (avant : $(saved governor))"
        else
            warn "pas de gouverneur performance ici"
        fi
    else
        say "   pas de réglage de fréquence (cpufreq absent)"
    fi
    if have powerprofilesctl && powerprofilesctl list 2>/dev/null | grep -q "performance:"; then
        save profile "$(powerprofilesctl get)"
        powerprofilesctl set performance && say "   profil d'énergie performance (avant : $(saved profile))"
    fi

    step "6. Animations de GNOME"
    if have gsettings && gsettings get org.gnome.desktop.interface enable-animations >/dev/null 2>&1; then
        save animations "$(gsettings get org.gnome.desktop.interface enable-animations)"
        gsettings set org.gnome.desktop.interface enable-animations false
        say "   désactivées (avant : $(saved animations))"
    else
        say "   pas de GNOME"
    fi

    save on "$(date '+%F %T')"
    report
    say ""
    say "Mode concert actif. Après le concert : tools/stage-mode.sh off"
}

# Ce qui reste à faire à la main : rien n'est fermé d'office.
report() {
    step "À vérifier à la main"
    if have gnome-extensions; then
        local ext
        ext=$(gnome-extensions list --enabled 2>/dev/null | tr '\n' ' ')
        say "   extensions GNOME actives : ${ext:-aucune}"
        say "     (une extension qui rafraîchit la barre faisait un xrun toutes les 5 s :"
        say "      Vitals, retirée le 2026-12-15 ; voir doc/machine-live.md)"
    fi
    say "   mémoire disponible : $(awk '/MemAvailable/ {printf "%.1f Go", $2 / 1048576}' /proc/meminfo)"
    say "   programmes qui en prennent le plus (fermer ce qui ne sert pas au live) :"
    ps -eo rss=,comm= --sort=-rss | awk 'NR <= 8 {printf "     %6.0f Mo  %s\n", $1 / 1024, $2}'
}

# --- off ----------------------------------------------------------------------

stage_off() {
    if [ ! -e "$STATE/on" ]; then
        say "Le mode concert n'est pas actif : rien à remettre."
        exit 0
    fi
    sudo -v || { warn "sudo refusé : rien n'est remis"; exit 1; }

    step "Animations"
    if [ -n "$(saved animations)" ]; then
        gsettings set org.gnome.desktop.interface enable-animations "$(saved animations)" && say "   $(saved animations)"
    fi

    step "Processeur"
    if [ -n "$(saved profile)" ]; then
        powerprofilesctl set "$(saved profile)" && say "   profil d'énergie $(saved profile)"
    fi
    if [ -n "$(saved governor)" ]; then
        printf '%s\n' "$(saved governor)" | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor >/dev/null &&
            say "   gouverneur $(saved governor)"
    fi

    step "Transparent huge pages"
    if [ -n "$(saved thp)" ]; then
        echo "$(saved thp)" | sudo tee "$THP" >/dev/null && say "   $(saved thp)"
    fi

    step "Réseau sans fil et Bluetooth"
    [ "$(saved wifi)" = enabled ] && nmcli radio wifi on && say "   wifi rallumé"
    [ "$(saved wwan)" = enabled ] && nmcli radio wwan on && say "   WWAN rallumé"
    if [ "$(saved bluetooth)" = unblocked ]; then
        { rfkill unblock bluetooth 2>/dev/null || sudo rfkill unblock bluetooth; } && say "   Bluetooth rallumé"
    fi

    step "Indexeur de fichiers"
    local svc
    for svc in $(saved indexers); do
        systemctl --user unmask --runtime --quiet "$svc"
        systemctl --user start "$svc" && say "   $svc relancé"
    done

    step "Timers systemd"
    # Un timer « Persistent » dont l'heure est passée part tout de suite : c'est
    # voulu, après le concert.
    local timers
    timers=$(saved timers--system)
    # shellcheck disable=SC2086
    [ -z "$timers" ] || { sudo systemctl start $timers && say "   système : relancés"; }
    timers=$(saved timers--user)
    # shellcheck disable=SC2086
    [ -z "$timers" ] || { systemctl --user start $timers && say "   utilisateur : relancés"; }

    rm -rf "$STATE"
    say ""
    say "Machine revenue à son état d'avant le mode concert."
}

# --- status -------------------------------------------------------------------

stage_status() {
    if [ -e "$STATE/on" ]; then say "Mode concert : ACTIF depuis $(saved on)"; else say "Mode concert : inactif"; fi
    say "   timers système actifs     : $(active_timers --system | wc -l)"
    say "   timers utilisateur actifs : $(active_timers --user | wc -l)"
    local svc
    for svc in "${INDEXERS[@]}"; do
        systemctl --user cat "$svc" >/dev/null 2>&1 || continue
        say "   indexeur $svc : $(systemctl --user is-active "$svc" 2>/dev/null) ($(systemctl --user is-enabled "$svc" 2>/dev/null))"
    done
    have nmcli && say "   wifi : $(nmcli radio wifi), wwan : $(nmcli radio wwan)"
    have rfkill && rfkill list bluetooth 2>/dev/null | grep -q . &&
        say "   Bluetooth : $(rfkill list bluetooth | grep -q 'Soft blocked: yes' && echo coupé || echo allumé)"
    [ -e "$THP" ] && say "   transparent huge pages : $(bracketed "$THP")"
    [ -e /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor ] &&
        say "   gouverneur : $(sort -u /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor | tr '\n' ' ')"
    have powerprofilesctl && say "   profil d'énergie : $(powerprofilesctl get 2>/dev/null)"
    have gsettings && gsettings get org.gnome.desktop.interface enable-animations >/dev/null 2>&1 &&
        say "   animations GNOME : $(gsettings get org.gnome.desktop.interface enable-animations)"
    report
}

# ------------------------------------------------------------------------------

if [ "$(id -u)" = 0 ]; then
    echo "à lancer sans sudo : le script le demande lui-même pour les réglages système" >&2
    exit 1
fi

case "${1:-}" in
on)
    case "${2:-}" in
    "") stage_on no ;;
    --keep-network) stage_on yes ;;
    *) echo "option inconnue : $2" >&2; exit 1 ;;
    esac
    ;;
off)    stage_off ;;
status) stage_status ;;
*)
    sed -n '2,9s/^# \{0,1\}//p' "$0"
    exit 1
    ;;
esac
