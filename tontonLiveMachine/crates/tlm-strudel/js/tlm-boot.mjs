// Amorçage de Strudel dans tlm : le même `repl` que strudel.cc (labels,
// `$:`, setcpm, all, each, hush…), sans planificateur ni sortie son. tlm
// interroge lui-même le pattern et joue les haps.
import * as core from "@strudel/core";
import * as mini from "@strudel/mini";
import { transpiler } from "@strudel/transpiler";

await core.evalScope(core, mini);

// La REPL range les patterns étiquetés (`kick: …`) via `.p(nom)` et ne garde
// le nom que dans l'état de requête. tlm le recopie dans chaque hap (`id`,
// comme Strudel l'appelle) pour que les bus puissent attraper les pistes.
let replP;
Object.defineProperty(core.Pattern.prototype, "p", {
    configurable: true,
    set(f) { replP = f; },
    get() {
        return function (name) {
            const tag = (v) => (v && typeof v === "object" && v.id === undefined ? { ...v, id: String(name) } : v);
            return replP.call(this.withValue(tag), name);
        };
    },
});

// Les noms et fichiers s'écrivent entre apostrophes ('Int') : entre
// guillemets doubles, le transpileur en fait de la mini-notation, dont on ne
// récupère que les mots du premier cycle.
function text(x) {
    return core.isPattern(x) ? x.firstCycleValues.join(" ") : String(x);
}

// `.id('kick')` nomme une piste comme le fait un label, là où un label n'est
// pas possible (dans un stack, une partie de morceau).
core.Pattern.prototype.id = function (name) {
    const id = text(name);
    return this.withValue((v) => (v && typeof v === "object" ? { ...v, id } : v));
};

// Bus de mix, propre à tlm (`doc/live-setup.md`) : `.mixbus('kick')` envoie
// la piste sur le bus `bus.kick` du profil de salle. Sans, le bus que
// `mixbuses(...)` donne à son id, sinon celui du profil matériel pour
// `strudel`. (`bus` est déjà un contrôle de Strudel : les bus de modulation.)
core.Pattern.prototype.mixbus = function (name) {
    const mixbus = text(name);
    return this.withValue((v) => (v && typeof v === "object" ? { ...v, mixbus } : v));
};

// Bus par id, en regex : `mixbuses({ kick: /kick|bd/, bass: /bass/ })`. La
// première règle qui attrape l'id gagne ; `.mixbus(…)` passe avant.
let busRules = [], pendingRules = [];
globalThis.mixbuses = (map) => {
    for (const [bus, re] of Object.entries(map)) pendingRules.push([bus, re instanceof RegExp ? re : new RegExp(text(re))]);
};
const withBus = (v) => {
    if (!busRules.length || !v || typeof v !== "object" || v.mixbus !== undefined || v.id === undefined) return v;
    const rule = busRules.find(([, re]) => re.test(String(v.id)));
    return rule ? { ...v, mixbus: rule[0] } : v;
};

// Sources du profil matériel (les entrées : Cycles, mix des machines) vers
// un bus, pour tout le morceau : `route({ 'cycles.r': 'midhigh' })`, ou pour
// une partie : `Pont.route({ … })`. Une source absente du profil est
// ignorée : le même fichier sert avant et après la migration.
let routes = {}, pendingRoutes = {};
globalThis.route = (map) => { Object.assign(pendingRoutes, machineMap(map)); };

// Sidechain entre bus de mix, propre à tlm : `duck({ bass: { by: 'kick',
// depth: .4, release: .12, threshold: -24 } })` baisse le bus bass quand le
// bus kick joue (son audio, entrées des machines comprises). `duck({ bass:
// 'kick' })` prend les réglages par défaut.
let ducks = {}, pendingDucks = {};
globalThis.duck = (map) => {
    const number = (v, fallback, what) => {
        if (v === undefined) return fallback;
        const n = Number(v);
        if (!Number.isFinite(n)) throw new Error(`duck : ${what} ${JSON.stringify(v)} n'est pas un nombre`);
        return n;
    };
    for (const [bus, d] of Object.entries(map)) {
        const o = typeof d === "string" ? { by: d } : d ?? {};
        if (o.by === undefined) throw new Error(`duck : le bus ${bus} n'a pas de « by » (le bus écouté)`);
        pendingDucks[text(bus)] = {
            by: text(o.by),
            depth: number(o.depth, 0.5, "depth"),
            release: number(o.release, 0.12, "release"),
            threshold: number(o.threshold, -24, "threshold"),
        };
    }
};

// Effets de scène sur toute la sortie de tlm, propres à tlm : chaque
// évènement de `fx("<~!15 [~@3 roll]>")` lance son effet à son début et le
// relâche à sa fin. Les noms : les stutters de `tlm live` (st4 st8 st16 st32
// roll) et `tape`, un cassette stop sur la durée de l'évènement.
globalThis.fx = (pat) => core.reify(pat).withValue((v) => ({ fx: String(v) }));

// Conditions 1ST et !1ST d'Elektron : `.first(4)` ne joue que pendant les 4
// premiers cycles de la partie (le premier tour d'une boucle de 4 cycles),
// `.notFirst(4)` à partir du deuxième tour. Une partie qui continue la
// précédente (le même pattern) continue aussi ce compte.
core.Pattern.prototype.first = function (cycles = 1) {
    return this.filterHaps((h) => h.whole.begin.valueOf() < cycles);
};
core.Pattern.prototype.notFirst = function (cycles = 1) {
    return this.filterHaps((h) => h.whole.begin.valueOf() >= cycles);
};

// `.midi(port)` comme @strudel/midi, sans WebMIDI : le hap porte `midiport`
// (nom d'une machine du profil matériel, ou `true` pour la première) et tlm envoie
// les notes.
core.Pattern.prototype.midi = function (port) {
    // Le transpileur fait de "MC" un pattern : le contrôle `midiport` le gère.
    return port === undefined ? this.withValue((v) => ({ ...v, midiport: true })) : this.midiport(port);
};

// Instrument, propre à tlm : un son, défini une fois, qui joue le jeu qu'on
// lui donne.
//   const kick = inst(x => x.s('su_kick9').cut(1))
//   kick("x*4")   bass("b1 ~ a1 bb1")   kick(s("x*4").gain(.8))
// Le jeu : `x` = un coup sans note, un nom ou un nombre = une note à la
// hauteur entendue, ou un pattern de contrôles. Les noms de notes deviennent
// des nombres MIDI, pour pouvoir les transposer ensuite (`.add(note(5))`).
const midiNote = (n) => (typeof n === "string" ? core.noteToMidi(n) : n);
const controls = (v) =>
    v && typeof v === "object" ? (v.note === undefined ? v : { ...v, note: midiNote(v.note) }) : v === "x" ? {} : { note: midiNote(v) };
globalThis.inst = (sound) => {
    if (typeof sound !== "function") throw new Error("inst(x => x.s(…)…) : il faut une fonction");
    return (pat) => sound(core.reify(pat).withValue(controls));
};

// Piste du Model:Cycles en MIDI, comme instrument : `mc(5, { pitch: -24 })`
// joue sur le canal 5 de la machine `MC` du profil matériel. Le Cycles joue la
// note 60 au PITCH du son, chaque demi-ton autour le transpose. Avec `pitch`,
// les notes s'écrivent à la hauteur entendue (b1 avec un son à −24 → 59) ;
// sans, en notes MIDI. Sans note (un `x`), 60. Vélocité 100, celle d'un trig.
globalThis.mc = (track, { pitch = 0 } = {}) =>
    inst((x) =>
        x
            .withValue((v) => ({
                velocity: 100 / 127,
                ...v,
                note: v.note === undefined ? 60 : Math.round((midiNote(v.note) - pitch) * 1000) / 1000,
            }))
            .midichan(track)
            .midi("MC"),
    );

// Un instrument porte le nom de sa constante : `const mcBass = mc(5)` joue
// avec l'id 'mcBass' (pour les bus de mix), sans répéter le nom. tlm repère
// ces lignes dans le code avant de l'évaluer ; `.id('autre')` sur le jeu le
// remplace. Ceux qui jouent (une ligne de jeu évaluée) sont notés, dans
// l'ordre, pour les mutes de `tlm live`.
let played = new Set();
for (const make of [inst, mc]) {
    make.named = (id) => (...args) => {
        const play = make(...args);
        return (pat) => {
            played.add(id);
            return play(pat).id(id);
        };
    };
}
const nameInstruments = (code) =>
    code.replace(/\b(const|let|var)(\s+)([A-Za-z_$][\w$]*)(\s*=\s*)(inst|mc)(\s*\()/g, "$1$2$3$4$5.named('$3')$6");

let lastError;
const repl = core.repl({
    getTime: () => 0,
    transpiler,
    setInterval: () => 0,
    clearInterval: () => {},
    onEvalError: (e) => { lastError = e; },
});
let pattern = core.silence;

// Notes en nombres MIDI (`note("c3")` → 48), comme superdough et la sortie MIDI.
const normalize = (v) => (v && typeof v.note === "string" ? { ...v, note: core.noteToMidi(v.note) } : v);

// Fraction → [numérateur, dénominateur] en nombres.
const ratio = (f) => [Number(f.s * f.n), Number(f.d)];
const plain = (_, v) => (typeof v === "bigint" ? Number(v) : typeof v === "function" ? undefined : v);

// `samples({ nom: "fichier" | ["f1", "f2"] }, base)`, comme dans superdough,
// mais les chemins sont relatifs au dossier de données de tlm.
const sampleMap = {};
globalThis.samples = async (map, base = map._base ?? "") => {
    for (const [name, files] of Object.entries(map)) {
        if (name !== "_base") sampleMap[name] = [].concat(files).map((f) => base + f);
    }
};


// Une partie se décrit à un seul endroit : nom, durée en cycles, patterns des
// machines (program changes), puis le jeu, empilé :
//   const Chr = part('Chr', 16, { Digitakt: 'C01', MC: 'C02' }, kick("x*4"), bass(riff))
// L'objet des machines est facultatif ; sans jeu, la partie ne fait que
// lancer les patterns des machines. Une partie à la place du jeu
// (`part('Out', 8, { … }, Mia)`) joue comme elle : le même pattern, qu'une
// partie qui la suit continue. Les méthodes rendent une copie :
// `Chr.loop()` dans un `song(...)` ne boucle que ce passage.
class Part {
    constructor(name, cycles, pattern, machines) {
        this.name = text(name);
        this.cycles = cycles;
        this.pattern = pattern;
        this.tempo = null;
        this.looped = false;
        this.machines = machines;
        this.routes = {};
    }
    with(changes) { return Object.assign(Object.create(Part.prototype), this, changes); }
    // Tempo de la partie en BPM (une mesure de 4 noires par cycle).
    bpm(bpm) { return this.with({ tempo: bpm }); }
    // Rejouée jusqu'à ce qu'on la libère (Entrée).
    loop(on = true) { return this.with({ looped: on }); }
    // Program changes en plus de ceux de la partie : { MC: 'C01', ORGAN: 'Calliope' }.
    programs(map) { return this.with({ machines: { ...this.machines, ...machineMap(map) } }); }
    // Sources vers un bus pendant cette partie, en plus de `route(...)`.
    route(map) { return this.with({ routes: { ...this.routes, ...machineMap(map) } }); }
}

const machineMap = (map) => Object.fromEntries(Object.entries(map).map(([machine, value]) => [machine, text(value)]));

// Une valeur fixe de stem : un nombre (un pattern ou une chaîne : son texte).
function stemNumber(what, x) {
    const v = typeof x === "number" ? x : Number(text(x));
    if (!Number.isFinite(v)) throw new Error(`stem : ${what} attend un nombre, pas ${String(x)}`);
    return v;
}

// `.lpf(800)` ou `.lpf('800:10')` (coupure:résonance, comme Strudel).
function stemCutoff(stem, key, what, x) {
    // En mini-notation ("800:10"), la valeur arrive en liste [800, 10].
    const v = core.isPattern(x) ? x.firstCycleValues[0] : x;
    const [f, q] = Array.isArray(v) ? v : typeof v === "number" ? [v] : String(v).split(":");
    stem[key].frequency = stemNumber(what, f);
    if (q !== undefined) stem[key].q = stemNumber(what, q);
    return stem;
}

class Stem {
    constructor(file) {
        this.file = text(file);
        this.volume = 1;
        this.bus = null;
        // Filtres de Strudel, toujours dans l'ordre de superdough (passe-bas,
        // passe-haut, passe-bande), puis l'égalisation de tlm dans l'ordre écrit.
        this.lp = { frequency: null, q: 1 };
        this.hp = { frequency: null, q: 1 };
        this.bp = { frequency: null, q: 1 };
        this.steep = false;
        this.eqBands = [];
    }
    // Gain linéaire.
    gain(g) { this.volume = g; return this; }
    // Bus de mix, comme `.mixbus(…)` sur un pattern.
    mixbus(name) { this.bus = text(name); return this; }

    // Filtres de Strudel, valeurs fixes sur tout le morceau. Résonance de
    // passe-bas et passe-haut en dB, Q du passe-bande linéaire ; 1 par défaut.
    lpf(f) { return stemCutoff(this, "lp", "lpf", f); }
    hpf(f) { return stemCutoff(this, "hp", "hpf", f); }
    bpf(f) { return stemCutoff(this, "bp", "bpf", f); }
    lpq(q) { this.lp.q = stemNumber("lpq", q); return this; }
    hpq(q) { this.hp.q = stemNumber("hpq", q); return this; }
    bpq(q) { this.bp.q = stemNumber("bpq", q); return this; }
    // '12db' (défaut), '24db' (deux étages) ; 'ladder' n'existe pas encore dans tlm.
    ftype(t) {
        const v = typeof t === "number" ? t : text(t);
        if (v === "ladder" || v === 1) throw new Error("stem : ftype('ladder') n'existe pas encore dans tlm ('12db' ou '24db')");
        this.steep = v === "24db" || v === 2;
        return this;
    }

    // Égalisation, extras de tlm (pas dans Strudel). Fréquences en Hz, gains
    // en dB ; Q : plus il est grand, plus la bande est étroite.
    notch(f, q = 1) { return this.eq("notch", f, 0, q); }
    peak(f, db, q = 1) { return this.eq("peak", f, db, q); }
    lowshelf(f, db) { return this.eq("lowshelf", f, db, 1); }
    highshelf(f, db) { return this.eq("highshelf", f, db, 1); }
    eq(kind, f, db, q) {
        this.eqBands.push({ kind, frequency: stemNumber(kind, f), gain: stemNumber(kind, db), q: stemNumber(kind, q), steep: false });
        return this;
    }

    filterList() {
        const strudel = [
            ["lowpass", this.lp],
            ["highpass", this.hp],
            ["bandpass", this.bp],
        ].filter(([, f]) => f.frequency !== null);
        return [...strudel.map(([kind, f]) => ({ kind, frequency: f.frequency, q: f.q, gain: 0, steep: this.steep })), ...this.eqBands];
    }
}
// Les noms longs de Strudel.
Object.assign(Stem.prototype, {
    cutoff: Stem.prototype.lpf, ctf: Stem.prototype.lpf, lp: Stem.prototype.lpf,
    hcutoff: Stem.prototype.hpf, hp: Stem.prototype.hpf,
    bandf: Stem.prototype.bpf, bp: Stem.prototype.bpf,
    resonance: Stem.prototype.lpq, hresonance: Stem.prototype.hpq, bandq: Stem.prototype.bpq,
});

// Le morceau : l'ordre des parties, et les stems joués d'un bout à l'autre.
class SongDef {
    constructor(name, parts) { this.name = text(name); this.parts = parts; this.stemList = []; this.master = 1; this.busGains = {}; }
    // Pistes audio jouées d'un bout à l'autre du morceau, par-dessus les parties.
    stems(...stems) { this.stemList.push(...stems); return this; }
    // Volume de tout ce qui sort de tlm sur ce morceau (`.gain(.9)`), ou bus
    // par bus (`.gain({ bass: .8 })`) ; les deux se multiplient.
    gain(g) {
        const check = (v, what) => {
            if (typeof v !== "number" || !(v >= 0)) throw new Error(`song('${this.name}').gain : ${what} doit être un nombre ≥ 0`);
            return v;
        };
        if (typeof g === "object" && g !== null) {
            for (const [bus, v] of Object.entries(g)) this.busGains[bus] = check(v, bus);
        } else this.master = check(g, "le gain");
        return this;
    }
}

let song = null, pendingSong = null;
globalThis.part = (name, cycles, ...rest) => {
    const machines =
        rest.length && rest[0] && typeof rest[0] === "object" && !core.isPattern(rest[0]) && !(rest[0] instanceof Part)
            ? machineMap(rest.shift())
            : {};
    rest = rest.map((p) => (p instanceof Part ? p.pattern : p));
    const bad = rest.find((p) => !core.isPattern(p));
    if (bad !== undefined || rest.includes(undefined)) throw new Error(`part('${text(name)}') : ${String(bad)} n'est pas un pattern`);
    const pattern = rest.length === 0 ? core.silence : rest.length === 1 ? rest[0] : core.stack(...rest);
    return new Part(name, cycles, pattern, machines);
};
globalThis.stem = (file) => new Stem(file);
globalThis.song = (name, ...parts) => {
    const bad = parts.findIndex((p) => !(p instanceof Part));
    if (bad >= 0) throw new Error(`song('${text(name)}') : l'élément ${bad + 1} n'est pas une partie (part(...))`);
    return (pendingSong = new SongDef(name, parts));
};

const songJson = () =>
    song &&
    JSON.stringify({
        name: song.name,
        // `pattern` : première partie qui a le même objet pattern. Une partie
        // qui reprend le pattern de la précédente le continue.
        parts: song.parts.map((p) => ({
            name: p.name,
            cycles: p.cycles,
            bpm: p.tempo,
            looped: p.looped,
            programs: p.machines,
            route: p.routes,
            pattern: song.parts.findIndex((q) => q.pattern === p.pattern),
        })),
        stems: song.stemList.map((s) => ({ file: s.file, volume: s.volume, mixbus: s.bus, filters: s.filterList() })),
        gain: song.master,
        bus_gains: song.busGains,
    });

globalThis.__tlm = {
    // Évalue du code Strudel ; rend le message d'erreur ou "". En cas
    // d'erreur, pattern et song précédents restent en place.
    async evaluate(code) {
        lastError = undefined;
        pendingSong = null;
        pendingRules = [];
        pendingRoutes = {};
        pendingDucks = {};
        const before = played;
        played = new Set();
        const p = await repl.evaluate(nameInstruments(code), false);
        if (lastError) {
            played = before;
            return String(lastError.message ?? lastError);
        }
        pattern = p;
        song = pendingSong;
        busRules = pendingRules;
        routes = pendingRoutes;
        ducks = pendingDucks;
        return "";
    },
    // Instruments nommés qui jouent, en JSON.
    instruments: () => JSON.stringify([...played]),
    // Structure du morceau en JSON, ou "" sans `song(...)`.
    song: () => songJson() ?? "",
    cps: () => repl.scheduler.cps,
    samples: () => JSON.stringify(sampleMap),
    // `route(...)` du morceau, en JSON.
    routes: () => JSON.stringify(routes),
    // `duck(...)` du morceau, en JSON.
    ducks: () => JSON.stringify(ducks),
    // Haps qui commencent dans [begin, end[ (en cycles), en JSON : ceux de la
    // partie `part` du morceau, ou du pattern principal si `part` < 0.
    query(begin, end, part) {
        const cps = repl.scheduler.cps;
        const source = part < 0 ? pattern : song?.parts[part]?.pattern ?? core.silence;
        const haps = source
            .queryArc(begin, end, { _cps: cps })
            .filter((h) => h.hasOnset())
            .map((h) => ({
                begin: ratio(h.whole.begin),
                end: ratio(h.whole.end),
                // Durée jouée, `clip`/`legato` compris, comme superdough.
                duration: ratio(h.duration),
                value: withBus(normalize(h.value)),
            }));
        return JSON.stringify(haps, plain);
    },
};
