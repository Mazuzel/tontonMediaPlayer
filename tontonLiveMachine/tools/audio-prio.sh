#!/bin/sh
# Priorité à l'audio (TODO.md, « Performances du setup live », phase 1).
#
#   sudo tools/audio-prio.sh            # applique jusqu'au prochain démarrage
#   sudo tools/audio-prio.sh --install  # et à chaque démarrage (service systemd)
#   sudo tools/audio-prio.sh --remove   # retire le service
#
# Sur le noyau RT, chaque interruption a son fil, tous à la priorité 50 :
# l'USB de la Scarlett (xhci_hcd) attend derrière la carte graphique (i915,
# nvidia) quand Stage Mapper affiche. On fait passer l'USB devant tout, y
# compris PipeWire (88), et la vidéo derrière l'audio. On sépare aussi les
# cœurs : interruptions USB sur les cœurs 2-3 (ceux laissés à l'audio,
# Stage Mapper tourne sur 0, 1, 4 et 5 : voir son tools/run.sh), vidéo sur 0.

set -eu

USB_PRIO=90     # au-dessus des fils audio de PipeWire (83-88)
VIDEO_PRIO=40   # sous les fils audio
USB_CPUS=2,3
VIDEO_CPUS=0

if [ "$(id -u)" != 0 ]; then echo "à lancer avec sudo" >&2; exit 1; fi

UNIT=/etc/systemd/system/tlm-audio-prio.service
case "${1:-}" in
--install)
    install -m 755 "$0" /usr/local/bin/tlm-audio-prio
    cat > "$UNIT" <<EOF
[Unit]
Description=Priorité à l'audio (tontonLiveMachine tools/audio-prio.sh)
After=multi-user.target

[Service]
Type=oneshot
ExecStart=/usr/local/bin/tlm-audio-prio

[Install]
WantedBy=multi-user.target
EOF
    systemctl daemon-reload
    systemctl enable tlm-audio-prio.service
    ;;
--remove)
    systemctl disable tlm-audio-prio.service 2>/dev/null || true
    rm -f "$UNIT" /usr/local/bin/tlm-audio-prio
    systemctl daemon-reload
    echo "service retiré (les priorités reviennent à 50 au prochain démarrage)"
    exit 0
    ;;
esac

# Fils d'interruption dont le nom contient $1 : priorité $2, cœurs $3.
set_irq() {
    # Noms tronqués à 15 caractères (« irq/134-s-nvidi ») : les 5 premiers.
    for pid in $(ps -eo pid=,comm= | awk -v n="$1" '$2 ~ /^irq\// && index($2, substr(n, 1, 5)) { print $1 }'); do
        chrt -f -p "$2" "$pid"
    done
    for irq in $(awk -v n="$1" 'index($0, n) { sub(":", "", $1); print $1 }' /proc/interrupts); do
        echo "$3" > "/proc/irq/$irq/smp_affinity_list" 2>/dev/null || true
    done
}

set_irq xhci_hcd "$USB_PRIO" "$USB_CPUS"
set_irq i915 "$VIDEO_PRIO" "$VIDEO_CPUS"
set_irq nvidia "$VIDEO_PRIO" "$VIDEO_CPUS"

ps -eLo rtprio,psr,comm | awk 'NR == 1 || /irq\/.*(xhci|i915|nvidia)/'
