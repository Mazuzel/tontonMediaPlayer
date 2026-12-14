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
# cœurs, d'après la topologie : Stage Mapper prend la première moitié des
# cœurs physiques, avec leurs hyperthreads (voir son tools/run.sh) ; les
# interruptions USB vont sur la seconde moitié (celle laissée à l'audio), la
# vidéo sur le premier CPU. 4 cœurs / 8 threads (Asus) : USB 2,3,6,7 ;
# 2 cœurs / 4 threads : USB 1,3. Un seul cœur : pas de séparation.

set -eu

USB_PRIO=90     # au-dessus des fils audio de PipeWire (83-88)
VIDEO_PRIO=40   # sous les fils audio
# CPU des cœurs physiques de la moitié $1 (video : les floor(n/2) premiers
# cœurs, dans l'ordre où lscpu les donne ; audio : les autres). Même règle que
# tools/run.sh de tontonStageMapper. Vide s'il n'y a qu'un cœur.
half_cpus() {
    lscpu -p=CPU,CORE,SOCKET --online 2>/dev/null | awk -F, -v half="$1" '
        /^#/ { next }
        { key = $3 "-" $2; if (!(key in rank)) { rank[key] = n++ } cpu[$1] = rank[key] }
        END {
            if (n < 2) exit
            list = ""
            for (c in cpu)
                if ((half == "video") == (cpu[c] < int(n / 2))) list = list (list == "" ? "" : ",") c
            print list
        }' | tr , '\n' | sort -n | paste -sd, -
}
USB_CPUS=$(half_cpus audio)
VIDEO_CPUS=$(half_cpus video | cut -d, -f1)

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

# Un seul cœur : on garde les priorités, sans toucher aux affinités.
[ -n "$USB_CPUS" ] || USB_CPUS=$(cat /sys/devices/system/cpu/online)
[ -n "$VIDEO_CPUS" ] || VIDEO_CPUS=$USB_CPUS
echo "interruptions USB sur les CPU $USB_CPUS, vidéo sur $VIDEO_CPUS"

set_irq xhci_hcd "$USB_PRIO" "$USB_CPUS"
set_irq i915 "$VIDEO_PRIO" "$VIDEO_CPUS"
set_irq nvidia "$VIDEO_PRIO" "$VIDEO_CPUS"

ps -eLo rtprio,psr,comm | awk 'NR == 1 || /irq\/.*(xhci|i915|nvidia)/'
