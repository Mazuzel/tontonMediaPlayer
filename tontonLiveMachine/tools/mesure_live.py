#!/usr/bin/env python3
"""Mesure d'une répétition : qui fait les xruns, et pourquoi.

Enregistre pendant le jeu, à la seconde :
- pw-top : temps de calcul (BUSY) et ratés (ERR) de chaque client PipeWire
  (tlm, tontonPatchGrid, la Scarlett…) ;
- le processeur : occupation de chaque cœur logique, fréquence, température,
  ralentissements thermiques (throttling).

Au début : l'état du système (gouverneur, SMT, priorités des interruptions,
applis lourdes ouvertes, cœurs autorisés de chaque appli Tonton). À la fin
(durée écoulée ou Ctrl-C) : un résumé.

    python3 tools/mesure_live.py tlm+pg                # jusqu'à Ctrl-C
    python3 tools/mesure_live.py tlm+pg+sm --duree 600
    python3 tools/mesure_live.py essai -o ~/.cache/tlm-essais/mesure

Sortie : data/mesures/<date>-<étiquette>/ (contexte.txt, pw-top.log,
systeme.csv, resume.txt). Mode d'emploi : COMMANDES.md, « Mesurer une
répétition ».
"""

import argparse
import datetime
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
CPU = Path("/sys/devices/system/cpu")

# Applis Tonton suivies, et applis lourdes à fermer avant de jouer.
TONTON = ["tlm", "tontonPatchGrid", "tontonStageMapper"]
LOURDES = ["pcloud", "firefox", "chromium", "chrome", "WebKitWebProcess", "nautilus",
           "geany", "code", "thunderbird", "steam", "tracker-miner"]
# Interruptions à surveiller : l'USB (Scarlett), les cartes graphiques, le wifi.
IRQ_SURVEILLEES = re.compile(r"xhci|i915|nvidia|iwlwifi|snd_hda")


def lire(chemin, defaut=""):
    try:
        return Path(chemin).read_text().strip()
    except OSError:
        return defaut


def commande(*args):
    try:
        return subprocess.run(args, capture_output=True, text=True, timeout=5).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def pids(nom):
    # le nom de processus est tronqué à 15 caractères (tontonStageMapp)
    sortie = commande("pgrep", "-x", nom[:15])
    return [int(p) for p in sortie.split()] if sortie else []


def modele_cpu():
    for ligne in lire("/proc/cpuinfo").splitlines():
        if ligne.startswith("model name"):
            return ligne.split(":", 1)[1].strip()
    return "?"


# --- Contexte --------------------------------------------------------------

def contexte():
    lignes = [f"date : {datetime.datetime.now():%Y-%m-%d %H:%M:%S}",
              f"noyau : {os.uname().release}",
              f"processeur : {modele_cpu()}",
              f"gouverneur : {lire(CPU / 'cpu0/cpufreq/scaling_governor', '?')} (performance attendu)",
              f"SMT (hyperthreading) : {lire(CPU / 'smt/control', '?')}",
              "cœurs logiques → cœur physique : " + " ".join(
                  f"{c.name[3:]}→{lire(c / 'topology/core_id', '?')}"
                  for c in sorted(CPU.glob("cpu[0-9]*"), key=lambda p: int(p.name[3:]))),
              ""]

    lignes.append("Réglages PipeWire :")
    for ligne in commande("pw-metadata", "-n", "settings").splitlines():
        m = re.search(r"key:'(clock\.(?:rate|quantum|force-quantum|min-quantum))' value:'([^']*)'", ligne)
        if m:
            lignes.append(f"  {m.group(1)} = {m.group(2)}")
    lignes.append("")

    lignes.append("Priorités des interruptions (threads irq, priorité temps réel) :")
    for ligne in commande("ps", "-eLo", "rtprio,psr,comm").splitlines()[1:]:
        champs = ligne.split(None, 2)
        if len(champs) == 3 and champs[2].startswith("irq/") and IRQ_SURVEILLEES.search(champs[2]):
            lignes.append(f"  {champs[2]:<32} prio {champs[0]:>3}   cœur {champs[1]}")
    lignes.append("  (rtirq : l'USB de la Scarlett au-dessus des cartes graphiques)")
    lignes.append("")

    lignes.append("Threads temps réel de l'audio :")
    for ligne in commande("ps", "-eLo", "pid,cls,rtprio,psr,comm").splitlines()[1:]:
        champs = ligne.split(None, 4)
        if len(champs) == 5 and champs[1] in ("FF", "RR") and not champs[4].startswith(("irq/", "ktimers", "rcu", "migration", "watchdog", "posixcputmr", "card", "pr/", "idle_inject", "ksoftirq", "irq_work", "cpuhp", "psimon")):
            processus = lire(f"/proc/{champs[0]}/comm", "?")
            lignes.append(f"  {processus:<20} {champs[4]:<20} {champs[1]} prio {champs[2]:>3}   cœur {champs[3]}")
    lignes.append("")

    lignes.append("Applis Tonton (cœurs autorisés) :")
    for nom in TONTON:
        trouves = pids(nom)
        if not trouves:
            lignes.append(f"  {nom:<20} absent")
        for pid in trouves:
            affinite = commande("taskset", "-cp", str(pid)).rsplit(":", 1)[-1].strip()
            lignes.append(f"  {nom:<20} pid {pid:<8} cœurs {affinite}")
    lignes.append("")

    ouvertes = [nom for nom in LOURDES if pids(nom)]
    lignes.append("Applis lourdes ouvertes : " + (", ".join(ouvertes) if ouvertes else "aucune"))
    return "\n".join(lignes) + "\n"


# --- Processeur, à la seconde ------------------------------------------------

def temps_cpu():
    """{cpu: (occupé, total)} depuis /proc/stat."""
    resultat = {}
    for ligne in lire("/proc/stat").splitlines():
        if re.match(r"cpu\d", ligne):
            champs = ligne.split()
            valeurs = [int(v) for v in champs[1:]]
            inactif = valeurs[3] + valeurs[4]  # idle + iowait
            resultat[int(champs[0][3:])] = (sum(valeurs) - inactif, sum(valeurs))
    return resultat


def capteur_temperature():
    for hwmon in Path("/sys/class/hwmon").glob("hwmon*"):
        if lire(hwmon / "name") == "coretemp":
            return hwmon / "temp1_input"  # le boîtier (Package id 0)
    return None


def throttling():
    """(boîtier, somme des cœurs) : nombre de ralentissements thermiques depuis le démarrage."""
    boitier = int(lire(CPU / "cpu0/thermal_throttle/package_throttle_count", "0") or 0)
    coeurs = sum(int(lire(c / "thermal_throttle/core_throttle_count", "0") or 0)
                 for c in CPU.glob("cpu[0-9]*"))
    return boitier, coeurs


def frequences_mhz():
    return [int(lire(c / "cpufreq/scaling_cur_freq", "0") or 0) // 1000
            for c in sorted(CPU.glob("cpu[0-9]*"), key=lambda p: int(p.name[3:]))]


# --- pw-top ------------------------------------------------------------------

LIGNE_PWTOP = re.compile(r"^(\S)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\d+)\s+(.*)$")


def en_us(valeur):
    m = re.match(r"^([\d.]+)(us|ms|s)$", valeur)
    if not m:
        return None
    return float(m.group(1)) * {"us": 1, "ms": 1000, "s": 1e6}[m.group(2)]


class PwTop:
    """pw-top -b en tâche de fond : le journal brut, et par client le pire BUSY et les ERR."""

    def __init__(self, journal):
        self.clients = {}  # nom -> {busy_max, busy_somme, n, err_premier, err_dernier}
        self.quantum = 0   # celui du pilote (les suiveurs, « + nom », affichent le leur)
        self.verrou = threading.Lock()
        env = dict(os.environ, LC_ALL="C")  # 1.5us et non 1,5us
        self.processus = subprocess.Popen(["pw-top", "-b"], stdout=subprocess.PIPE, text=True, env=env)
        self.fil = threading.Thread(target=self._lire, args=(journal,), daemon=True)
        self.fil.start()

    def _lire(self, journal):
        with open(journal, "w") as sortie:
            for ligne in self.processus.stdout:
                if ligne.startswith("S   ID"):
                    sortie.write(f"# {time.strftime('%H:%M:%S')}\n")
                sortie.write(ligne)
                m = LIGNE_PWTOP.match(ligne.rstrip("\n"))
                if not m or m.group(1) != "R":  # R : le client tourne
                    continue
                nom = m.group(10).split()[-1]
                suiveur = m.group(10).lstrip().startswith("+")
                busy = en_us(m.group(6))
                err = int(m.group(9))
                with self.verrou:
                    c = self.clients.setdefault(nom, {"busy_max": 0.0, "busy_somme": 0.0, "n": 0,
                                                      "err_premier": err, "err_dernier": err})
                    c["err_dernier"] = err
                    if busy is not None:
                        c["busy_max"] = max(c["busy_max"], busy)
                        c["busy_somme"] += busy
                        c["n"] += 1
                    if not suiveur and int(m.group(3)):
                        self.quantum = int(m.group(3))

    def arreter(self):
        self.processus.terminate()
        self.processus.wait(timeout=5)
        self.fil.join(timeout=5)


# --- Mesure ------------------------------------------------------------------

def mesurer(dossier, duree):
    (dossier / "contexte.txt").write_text(contexte())
    print((dossier / "contexte.txt").read_text())

    pwtop = PwTop(dossier / "pw-top.log")
    capteur = capteur_temperature()
    throttle_debut = throttling()
    precedent = temps_cpu()
    ncpu = len(precedent)
    occupation_somme = [0.0] * ncpu
    occupation_max = [0.0] * ncpu
    temp_max = 0.0
    freq_min = None
    secondes = 0
    debut = time.monotonic()

    print(f"Mesure en cours dans {dossier}" + (f" ({duree} s)" if duree else " : Ctrl-C pour finir"))
    with open(dossier / "systeme.csv", "w") as csv:
        csv.write("heure,temperature_c,throttle_boitier,throttle_coeurs,"
                  + ",".join(f"occ_cpu{i}" for i in range(ncpu)) + ","
                  + ",".join(f"mhz_cpu{i}" for i in range(ncpu)) + "\n")
        try:
            while not duree or time.monotonic() - debut < duree:
                time.sleep(1)
                actuel = temps_cpu()
                occupation = []
                for i in range(ncpu):
                    occupe = actuel[i][0] - precedent[i][0]
                    total = actuel[i][1] - precedent[i][1]
                    occupation.append(100.0 * occupe / total if total else 0.0)
                precedent = actuel
                temperature = int(lire(capteur, "0") or 0) / 1000 if capteur else 0.0
                boitier, coeurs = throttling()
                mhz = frequences_mhz()
                csv.write(f"{time.strftime('%H:%M:%S')},{temperature:.0f},{boitier},{coeurs},"
                          + ",".join(f"{o:.0f}" for o in occupation) + ","
                          + ",".join(str(f) for f in mhz) + "\n")
                csv.flush()

                secondes += 1
                for i, o in enumerate(occupation):
                    occupation_somme[i] += o
                    occupation_max[i] = max(occupation_max[i], o)
                temp_max = max(temp_max, temperature)
                if mhz:
                    freq_min = min(mhz) if freq_min is None else min(freq_min, min(mhz))
        except KeyboardInterrupt:
            print()
    pwtop.arreter()

    # Résumé
    throttle_fin = throttling()
    lignes = [f"Durée : {secondes} s", "",
              "Clients PipeWire (BUSY : temps de calcul par bloc) :"]
    if pwtop.quantum:
        lignes.append(f"  budget par bloc : {pwtop.quantum / 48000 * 1e6:.0f}us (quantum {pwtop.quantum} à 48 kHz)")
    lignes.append(f"  {'client':<60} {'moyen':>9} {'pire':>9} {'xruns':>6}")
    with pwtop.verrou:
        clients = sorted(pwtop.clients.items(), key=lambda kv: -kv[1]["busy_max"])
    for nom, c in clients:
        moyen = c["busy_somme"] / c["n"] if c["n"] else 0.0
        xruns = c["err_dernier"] - c["err_premier"]
        lignes.append(f"  {nom[:60]:<60} {moyen:7.0f}us {c['busy_max']:7.0f}us {xruns:6d}")
    if not clients:
        lignes.append("  (aucun client actif : rien ne jouait ?)")
    lignes.append("  (xruns : ERR gagnés pendant la mesure ; la ligne du pilote, la Scarlett, compte ceux du graphe)")
    lignes.append("")
    lignes.append(f"Température max : {temp_max:.0f} °C ; fréquence min vue : {freq_min} MHz")
    lignes.append(f"Ralentissements thermiques pendant la mesure : boîtier {throttle_fin[0] - throttle_debut[0]}, "
                  f"cœurs {throttle_fin[1] - throttle_debut[1]}")
    lignes.append("")
    lignes.append("Occupation des cœurs logiques (moyenne / pire seconde) :")
    for i in range(ncpu):
        physique = lire(CPU / f"cpu{i}/topology/core_id", "?")
        moyenne = occupation_somme[i] / secondes if secondes else 0.0
        lignes.append(f"  cpu{i} (cœur {physique}) : {moyenne:5.1f} % / {occupation_max[i]:5.1f} %")
    resume = "\n".join(lignes) + "\n"
    (dossier / "resume.txt").write_text(resume)
    print(resume)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("etiquette", help="la configuration mesurée, ex. tlm+pg, tlm+pg+sm, sm-reglage-reduite")
    parser.add_argument("--duree", type=int, default=0, help="secondes (défaut : jusqu'à Ctrl-C)")
    parser.add_argument("-o", "--sortie", type=Path,
                        help="dossier de sortie (défaut : data/mesures/<date>-<étiquette>)")
    args = parser.parse_args()

    dossier = args.sortie or REPO / "data" / "mesures" / f"{datetime.datetime.now():%Y-%m-%d_%H%M}-{args.etiquette}"
    dossier.mkdir(parents=True, exist_ok=True)
    mesurer(dossier, args.duree)


if __name__ == "__main__":
    sys.exit(main())
