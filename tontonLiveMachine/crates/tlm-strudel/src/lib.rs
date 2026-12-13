//! Strudel embarqué : le vrai code JavaScript de Strudel (`@strudel/core`,
//! `@strudel/mini`, `@strudel/transpiler`, voir `js/`) tourne dans QuickJS.
//! On évalue du code comme dans la REPL de strudel.cc, puis on interroge le
//! pattern cycle par cycle pour obtenir ses haps.
//!
//! Hors temps réel : un thread d'interrogation travaille en avance et passe
//! les événements au moteur.

use std::collections::BTreeMap;
use std::sync::{Arc, Mutex};

use anyhow::{Context as _, Result, anyhow};
use rquickjs::loader::{BuiltinLoader, Resolver};
use rquickjs::{Context, Ctx, Function, Module, Object, Promise, Runtime};
use serde::Deserialize;

/// Modules ES embarqués : nom d'import → source.
const MODULES: &[(&str, &str)] = &[
    ("@strudel/core", include_str!("../js/strudel-core.mjs")),
    ("@strudel/mini", include_str!("../js/strudel-mini.mjs")),
    ("@strudel/transpiler", include_str!("../js/strudel-transpiler.mjs")),
    ("fraction.js", include_str!("../js/fraction.mjs")),
    ("acorn", include_str!("../js/acorn.mjs")),
    ("astring", include_str!("../js/astring.mjs")),
    ("estree-walker/index.js", include_str!("../js/estree-walker/index.js")),
    ("estree-walker/sync.js", include_str!("../js/estree-walker/sync.js")),
    ("estree-walker/async.js", include_str!("../js/estree-walker/async.js")),
    ("estree-walker/walker.js", include_str!("../js/estree-walker/walker.js")),
    // Le transpileur importe escodegen (CommonJS) : astring fait le même travail.
    ("escodegen", "import { generate } from 'astring'; export default { generate: (ast) => generate(ast) };"),
    // Moteur audio optionnel de Strudel, non utilisé ici.
    ("@kabelsalat/web", "export class SalatRepl {}"),
    ("tlm-boot", include_str!("../js/tlm-boot.mjs")),
];

/// Résout les imports relatifs (`./sync.js`) et les alias de paquets.
struct Modules;

impl Resolver for Modules {
    fn resolve<'js>(
        &mut self,
        _ctx: &Ctx<'js>,
        base: &str,
        name: &str,
        _attributes: Option<rquickjs::loader::ImportAttributes<'js>>,
    ) -> rquickjs::Result<String> {
        let path = match name.strip_prefix("./") {
            Some(rel) => match base.rsplit_once('/') {
                Some((dir, _)) => format!("{dir}/{rel}"),
                None => rel.to_string(),
            },
            None if name == "estree-walker" => "estree-walker/index.js".to_string(),
            None => name.to_string(),
        };
        if MODULES.iter().any(|(n, _)| *n == path) {
            Ok(path)
        } else {
            Err(rquickjs::Error::new_resolving(base, name))
        }
    }
}

/// Un événement du pattern, en temps de cycles rationnel.
#[derive(Clone, Debug, Deserialize)]
pub struct Hap {
    /// (numérateur, dénominateur) en cycles.
    pub begin: (i64, i64),
    pub end: (i64, i64),
    /// Durée jouée en cycles : celle du hap, ou `duration`, fois `clip`.
    pub duration: (i64, i64),
    /// Les contrôles du hap tels que Strudel les donne : `s`, `n`, `note`,
    /// `gain`…
    pub value: serde_json::Value,
}

impl Hap {
    pub fn begin_cycles(&self) -> f64 {
        self.begin.0 as f64 / self.begin.1 as f64
    }

    pub fn end_cycles(&self) -> f64 {
        self.end.0 as f64 / self.end.1 as f64
    }
}

/// Un morceau : `song('Nom', part(...), ...).stems(...)`.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct SongDef {
    pub name: String,
    pub parts: Vec<PartDef>,
    pub stems: Vec<StemDef>,
    /// `.gain(.9)` : volume de toute la sortie de tlm sur ce morceau.
    #[serde(default = "unity")]
    pub gain: f32,
    /// `.gain({ bass: .8 })` : bus → volume, en plus de `gain`.
    #[serde(default)]
    pub bus_gains: BTreeMap<String, f32>,
}

fn unity() -> f32 {
    1.0
}

/// `part('Nom', cycles, pattern).bpm(155).loop().programs({ MC: 'F08' })`.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct PartDef {
    pub name: String,
    /// Durée en cycles (mesures de 4 noires).
    pub cycles: f64,
    /// `None` : le tempo de `setcpm`.
    pub bpm: Option<f64>,
    pub looped: bool,
    /// Machine → program, comme dans les songs TOML.
    pub programs: BTreeMap<String, String>,
    /// `.route({ 'cycles.r': 'midhigh' })` : source → bus pendant la partie.
    #[serde(default)]
    pub route: BTreeMap<String, String>,
    /// Première partie qui joue le même objet pattern : deux parties qui se
    /// suivent avec le même pattern n'en font qu'une pour le compte des cycles.
    pub pattern: usize,
}

/// `stem('songs/Charo/DRUMS.flac').gain(.9)` : mixé en mono, sans pan.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct StemDef {
    pub file: String,
    pub volume: f32,
    /// `.mixbus('bass')`.
    #[serde(default)]
    pub mixbus: Option<String>,
    /// `.lpf()`, `.hpf()`, `.bpf()` (ordre de superdough) puis `.notch()`,
    /// `.peak()`, `.lowshelf()`, `.highshelf()` dans l'ordre écrit.
    #[serde(default)]
    pub filters: Vec<StemFilter>,
}

/// Un filtre de stem : `kind` lowpass, highpass, bandpass, notch, peak,
/// lowshelf ou highshelf.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct StemFilter {
    pub kind: String,
    pub frequency: f32,
    /// Résonance en dB (passe-bas, passe-haut) ou Q linéaire.
    #[serde(default)]
    pub q: f32,
    /// Gain en dB (cloche, plateaux).
    #[serde(default)]
    pub gain: f32,
    /// `ftype('24db')`.
    #[serde(default)]
    pub steep: bool,
}

/// `duck({ bass: { by: 'kick', depth: .4, release: .12, threshold: -24 } })`.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct DuckDef {
    /// Bus écouté.
    pub by: String,
    /// 0 … 1 : baisse au plus fort.
    pub depth: f32,
    /// Remontée, en secondes.
    pub release: f32,
    /// Niveau du bus écouté (dB crête) qui donne toute la profondeur.
    pub threshold: f32,
}

pub struct Strudel {
    runtime: Runtime,
    context: Context,
    /// Avertissements de Strudel, en attente de [`Strudel::take_warnings`].
    warnings: Arc<Mutex<Vec<String>>>,
}

impl Strudel {
    /// Charge Strudel ; compte quelques dizaines de millisecondes.
    pub fn new() -> Result<Self> {
        let runtime = Runtime::new()?;
        let mut loader = BuiltinLoader::default();
        for (name, source) in MODULES {
            loader.add_module(*name, *source);
        }
        runtime.set_loader(Modules, loader);
        let context = Context::full(&runtime)?;
        let strudel = Self { runtime, context, warnings: Arc::default() };
        let warnings = strudel.warnings.clone();
        strudel.context.with(|ctx| -> Result<()> {
            let log = Function::new(ctx.clone(), move |level: String, msg: String| {
                // Les erreurs d'évaluation reviennent par `evaluate` : seuls les
                // avertissements de Strudel sont gardés ici.
                if level == "warn" {
                    warnings.lock().unwrap_or_else(|e| e.into_inner()).push(format!("strudel : {msg}"));
                }
            })?;
            ctx.globals().set("__tlm_log", log)?;
            ctx.eval::<(), _>(include_str!("../js/tlm-shims.js")).map_err(|e| js_error(&ctx, e))?;
            let promise = Module::evaluate(ctx.clone(), "main", "import 'tlm-boot';").map_err(|e| js_error(&ctx, e))?;
            promise.finish::<()>().map_err(|e| js_error(&ctx, e)).context("chargement de Strudel")
        })?;
        Ok(strudel)
    }

    /// Avertissements de Strudel depuis le dernier appel.
    pub fn take_warnings(&self) -> Vec<String> {
        std::mem::take(&mut self.warnings.lock().unwrap_or_else(|e| e.into_inner()))
    }

    /// Évalue du code Strudel, comme Ctrl-Entrée dans la REPL. En cas
    /// d'erreur, le pattern précédent reste en place.
    pub fn evaluate(&mut self, code: &str) -> Result<()> {
        let error: String = self.context.with(|ctx| -> Result<String> {
            let tlm = tlm(&ctx)?;
            let evaluate: Function = tlm.get("evaluate")?;
            let promise: Promise = evaluate.call((code,)).map_err(|e| js_error(&ctx, e))?;
            promise.finish().map_err(|e| js_error(&ctx, e))
        })?;
        self.collect_garbage();
        if error.is_empty() { Ok(()) } else { Err(anyhow!(error)) }
    }

    /// Cycles par seconde (réglés par `setcps` / `setcpm`, 0,5 par défaut).
    pub fn cps(&self) -> f64 {
        self.context.with(|ctx| {
            tlm(&ctx).and_then(|t| Ok(t.get::<_, Function>("cps")?.call::<_, f64>(())?)).unwrap_or(0.5)
        })
    }

    /// Samples déclarés par `samples(...)` : nom → fichiers (relatifs au
    /// dossier de données).
    pub fn samples(&self) -> Result<BTreeMap<String, Vec<String>>> {
        let json: String = self.context.with(|ctx| -> Result<String> {
            let samples: Function = tlm(&ctx)?.get("samples")?;
            samples.call(()).map_err(|e| js_error(&ctx, e))
        })?;
        Ok(serde_json::from_str(&json)?)
    }

    /// Instruments nommés (`const kick = inst(...)`) dont une ligne de jeu a
    /// été évaluée, dans l'ordre.
    pub fn instruments(&self) -> Result<Vec<String>> {
        let json: String = self.context.with(|ctx| -> Result<String> {
            let instruments: Function = tlm(&ctx)?.get("instruments")?;
            instruments.call(()).map_err(|e| js_error(&ctx, e))
        })?;
        Ok(serde_json::from_str(&json)?)
    }

    /// `route({ … })` : source du profil matériel → bus, pour tout le code.
    pub fn routes(&self) -> Result<BTreeMap<String, String>> {
        let json: String = self.context.with(|ctx| -> Result<String> {
            let routes: Function = tlm(&ctx)?.get("routes")?;
            routes.call(()).map_err(|e| js_error(&ctx, e))
        })?;
        Ok(serde_json::from_str(&json)?)
    }

    /// `duck({ … })` : bus visé → réglages, pour tout le code.
    pub fn ducks(&self) -> Result<BTreeMap<String, DuckDef>> {
        let json: String = self.context.with(|ctx| -> Result<String> {
            let ducks: Function = tlm(&ctx)?.get("ducks")?;
            ducks.call(()).map_err(|e| js_error(&ctx, e))
        })?;
        Ok(serde_json::from_str(&json)?)
    }

    /// Le morceau décrit par `song(...)`, s'il y en a un.
    pub fn song(&self) -> Result<Option<SongDef>> {
        let json: String = self.context.with(|ctx| -> Result<String> {
            let song: Function = tlm(&ctx)?.get("song")?;
            song.call(()).map_err(|e| js_error(&ctx, e))
        })?;
        if json.is_empty() { Ok(None) } else { Ok(Some(serde_json::from_str(&json)?)) }
    }

    /// Haps du pattern principal qui commencent dans `[begin, end[` (en
    /// cycles), triés.
    pub fn query(&mut self, begin: f64, end: f64) -> Result<Vec<Hap>> {
        self.query_part(None, begin, end)
    }

    /// Comme [`Strudel::query`], pour la partie `part` du morceau (`None` :
    /// pattern principal). Une partie absente est muette.
    pub fn query_part(&mut self, part: Option<usize>, begin: f64, end: f64) -> Result<Vec<Hap>> {
        let part = part.map_or(-1.0, |p| p as f64);
        let json: String = self.context.with(|ctx| -> Result<String> {
            let query: Function = tlm(&ctx)?.get("query")?;
            query.call((begin, end, part)).map_err(|e| js_error(&ctx, e))
        })?;
        let mut haps: Vec<Hap> = serde_json::from_str(&json)?;
        haps.sort_by(|a, b| a.begin_cycles().total_cmp(&b.begin_cycles()));
        Ok(haps)
    }

    fn collect_garbage(&self) {
        self.runtime.run_gc();
    }
}

fn tlm<'js>(ctx: &Ctx<'js>) -> Result<Object<'js>> {
    Ok(ctx.globals().get("__tlm")?)
}

/// Erreur QuickJS avec le message et la pile de l'exception JS.
fn js_error(ctx: &Ctx<'_>, e: rquickjs::Error) -> anyhow::Error {
    if !e.is_exception() {
        return e.into();
    }
    let exception = ctx.catch();
    let text = match exception.as_exception() {
        Some(ex) => format!("{}\n{}", ex.message().unwrap_or_default(), ex.stack().unwrap_or_default()),
        None => format!("{exception:?}"),
    };
    anyhow!("JavaScript : {}", text.trim())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn names(haps: &[Hap]) -> Vec<String> {
        haps.iter().map(|h| format!("{}/{} {}", h.begin.0, h.begin.1, h.value["s"].as_str().unwrap_or("?"))).collect()
    }

    #[test]
    fn mini_notation() {
        let mut s = Strudel::new().unwrap();
        s.evaluate(r#"s("bd [~ sd] hh*2")"#).unwrap();
        assert_eq!(names(&s.query(0.0, 1.0).unwrap()), ["0/1 bd", "1/2 sd", "2/3 hh", "5/6 hh"]);
    }

    #[test]
    fn labels_tempo_and_transpiled_strings() {
        let mut s = Strudel::new().unwrap();
        s.evaluate("setcpm(155/4)\nkick: s(\"bd*2\")\nhat: \"hh*4\".s().fast(2).gain(.5)\n_off: s(\"cp\")").unwrap();
        assert!((s.cps() - 155.0 / 4.0 / 60.0).abs() < 1e-9);
        let haps = s.query(0.0, 1.0).unwrap();
        assert_eq!(haps.iter().filter(|h| h.value["s"] == "bd").count(), 2);
        assert_eq!(haps.iter().filter(|h| h.value["s"] == "hh").count(), 8);
        assert!(haps.iter().all(|h| h.value["s"] != "cp"));
        let hat = haps.iter().find(|h| h.value["s"] == "hh").unwrap();
        assert_eq!(hat.value["id"], "hat");
        assert_eq!(hat.value["gain"], 0.5);
        // 8 hh par cycle : 1/8 de cycle chacun ; clip réduit la durée jouée.
        assert_eq!(hat.duration, (1, 8));
        s.evaluate(r#"s("bd").clip(.5)"#).unwrap();
        assert_eq!(s.query(0.0, 1.0).unwrap()[0].duration, (1, 2));
    }

    #[test]
    fn mix_buses_and_routes() {
        let mut s = Strudel::new().unwrap();
        let code = r#"
            mixbuses({ kick: /kick|bd/, bass: 'Bass' })
            route({ 'cycles.l': 'kick', 'cycles.r': 'bass' })
            duck({ bass: { by: 'kick', depth: .4 }, midhigh: 'kick' })
            const kick = inst(x => x.s('bd'))
            const lead = inst(x => x.s('sine').mixbus('midhigh'))
            const fmBass = inst(x => x.s('saw'))
            const Pont = part('Pont', 2, kick("x"), lead("c4"), fmBass("c2"), s("hh").mixbus('kick')).route({ 'cycles.r': 'midhigh' })
            song('S', Pont).stems(stem('a.wav').mixbus('bass'), stem('b.wav'))
        "#;
        s.evaluate(code).unwrap();
        let haps = s.query_part(Some(0), 0.0, 1.0).unwrap();
        let bus = |sound: &str| haps.iter().find(|h| h.value["s"] == sound).map(|h| h.value["mixbus"].clone()).unwrap();
        assert_eq!((bus("bd"), bus("sine"), bus("saw"), bus("hh")), ("kick".into(), "midhigh".into(), "bass".into(), "kick".into()));
        let routes = s.routes().unwrap();
        let ducks = s.ducks().unwrap();
        assert_eq!(ducks["bass"], DuckDef { by: "kick".into(), depth: 0.4, release: 0.12, threshold: -24.0 });
        assert_eq!((ducks["midhigh"].by.as_str(), ducks["midhigh"].depth), ("kick", 0.5));
        assert_eq!((routes["cycles.l"].as_str(), routes["cycles.r"].as_str()), ("kick", "bass"));
        let song = s.song().unwrap().unwrap();
        assert_eq!(song.parts[0].route["cycles.r"], "midhigh");
        assert_eq!((song.stems[0].mixbus.as_deref(), song.stems[1].mixbus.as_deref()), (Some("bass"), None));
        // Réévalué sans : plus de règles.
        s.evaluate(r#"s("bd").id('kick')"#).unwrap();
        assert!(s.query(0.0, 1.0).unwrap()[0].value["mixbus"].is_null());
        assert!(s.routes().unwrap().is_empty());
        assert!(s.ducks().unwrap().is_empty());
        assert!(s.evaluate("duck({ bass: { depth: .4 } })").unwrap_err().to_string().contains("by"));
    }

    #[test]
    fn samples_map() {
        let mut s = Strudel::new().unwrap();
        s.evaluate("samples({ kick: 'k.wav', hh: ['a.wav', 'b.wav'] }, 'samples/')\ns(\"kick\")").unwrap();
        let map = s.samples().unwrap();
        assert_eq!(map["kick"], ["samples/k.wav"]);
        assert_eq!(map["hh"], ["samples/a.wav", "samples/b.wav"]);
    }

    #[test]
    fn sample_index_notes_and_midi() {
        let mut s = Strudel::new().unwrap();
        s.evaluate(r#"stack(s("bd:3"), note("c3 e3").midi("MC"), n("0 2").s("hh"))"#).unwrap();
        let haps = s.query(0.0, 1.0).unwrap();
        let v: Vec<String> = haps.iter().map(|h| h.value.to_string()).collect();
        assert!(v.contains(&r#"{"n":3,"s":"bd"}"#.to_string()), "{v:?}");
        assert!(v.contains(&r#"{"midiport":"MC","note":48}"#.to_string()), "{v:?}");
        assert!(v.contains(&r#"{"n":2,"s":"hh"}"#.to_string()), "{v:?}");
    }

    #[test]
    fn instruments_play_what_they_are_given() {
        let mut s = Strudel::new().unwrap();
        let code = r#"
            const kick = inst(x => x.s('bd'))
            const mcKick = mc(1)
            const bass = mc(5, { pitch: -24 })
            const fmBass = inst(x => x.s('sine'))
            stack(kick("x ~"), mcKick("~ x"), bass("b1 ~").add(note(5)), fmBass("~ 35").id('low'))
        "#;
        s.evaluate(code).unwrap();
        let haps = s.query(0.0, 1.0).unwrap();
        let v: Vec<String> = haps.iter().map(|h| h.value.to_string()).collect();
        let velocity = 100.0 / 127.0;
        assert_eq!(v.len(), 4, "{v:?}");
        assert!(v.contains(&r#"{"id":"kick","s":"bd"}"#.to_string()), "{v:?}");
        // Coup sans note : le son à son PITCH (60) ; b1 = 35 avec un son à −24 → 59, + 5.
        // L'id vient du nom de la constante ; `.id(…)` sur le jeu le remplace.
        assert!(v.contains(&format!(r#"{{"id":"mcKick","midichan":1,"midiport":"MC","note":60,"velocity":{velocity}}}"#)), "{v:?}");
        assert!(v.contains(&format!(r#"{{"id":"bass","midichan":5,"midiport":"MC","note":64,"velocity":{velocity}}}"#)), "{v:?}");
        assert!(v.contains(&r#"{"id":"low","note":35,"s":"sine"}"#.to_string()), "{v:?}");
        // Ceux qui jouent, dans l'ordre ; une erreur garde la liste.
        assert_eq!(s.instruments().unwrap(), ["kick", "mcKick", "bass", "fmBass"]);
        assert!(s.evaluate("inst({ dt: x => x })").is_err());
        assert_eq!(s.instruments().unwrap().len(), 4);
    }

    #[test]
    fn stem_filters_and_eq() {
        let mut s = Strudel::new().unwrap();
        // Ordre écrit quelconque : lpf, hpf, bpf toujours dans l'ordre de
        // superdough, puis l'égalisation dans l'ordre écrit.
        let code = r#"
            song('S', part('A', 1)).stems(
              stem('a.flac').peak(2500, -3, 2).hpf("80:6").lpf(9000).ftype('24db').lowshelf(120, 2).notch(60, 8),
              stem('b.flac').hcutoff(40).bandf(1200).bandq(3).highshelf(8000, -4),
            )
        "#;
        s.evaluate(code).unwrap();
        let song = s.song().unwrap().unwrap();
        let f = |kind: &str, frequency: f32, q: f32, gain: f32, steep: bool| StemFilter { kind: kind.into(), frequency, q, gain, steep };
        assert_eq!(
            song.stems[0].filters,
            [
                f("lowpass", 9000.0, 1.0, 0.0, true),
                f("highpass", 80.0, 6.0, 0.0, true),
                f("peak", 2500.0, 2.0, -3.0, false),
                f("lowshelf", 120.0, 1.0, 2.0, false),
                f("notch", 60.0, 8.0, 0.0, false),
            ]
        );
        assert_eq!(
            song.stems[1].filters,
            [f("highpass", 40.0, 1.0, 0.0, false), f("bandpass", 1200.0, 3.0, 0.0, false), f("highshelf", 8000.0, 1.0, -4.0, false)]
        );
        // Une valeur qui n'est pas un nombre : erreur claire, le code précédent reste.
        let err = s.evaluate("song('S', part('A', 1)).stems(stem('a.flac').hpf('grave'))").unwrap_err();
        assert!(err.to_string().contains("hpf attend un nombre"), "{err}");
        assert!(s.evaluate("song('S', part('A', 1)).stems(stem('a.flac').ftype('ladder'))").is_err());
    }

    #[test]
    fn song_parts_and_stems() {
        let mut s = Strudel::new().unwrap();
        let code = r#"
            const a = s("bd*2"), b = s("hh*3")
            song('Charo',
              part('Int', 2, a).programs({ Digitakt: 'F15', MC: "F08" }),
              part("Chr", 1.5, b).bpm(150).loop(),
            ).stems(stem('songs/Charo/DRUMS.flac').gain(.9))
        "#;
        s.evaluate(code).unwrap();
        let song = s.song().unwrap().unwrap();
        assert_eq!(song.name, "Charo");
        assert_eq!(song.parts[1].name, "Chr");
        assert_eq!((song.parts[1].cycles, song.parts[1].bpm, song.parts[1].looped), (1.5, Some(150.0), true));
        assert_eq!(song.parts[0].programs["MC"], "F08");
        assert_eq!((song.parts[0].pattern, song.parts[1].pattern), (0, 1));
        assert_eq!(
            song.stems[0],
            StemDef { file: "songs/Charo/DRUMS.flac".into(), volume: 0.9, mixbus: None, filters: Vec::new() }
        );
        assert_eq!(s.query_part(Some(0), 0.0, 1.0).unwrap().len(), 2);
        assert_eq!(s.query_part(Some(1), 0.0, 1.0).unwrap().len(), 3);
        assert!(s.query_part(Some(7), 0.0, 1.0).unwrap().is_empty());
        // Une erreur garde le morceau ; du code sans song() l'enlève.
        assert!(s.evaluate("song(").is_err());
        assert!(s.song().unwrap().is_some());
        s.evaluate(r#"s("bd")"#).unwrap();
        assert!(s.song().unwrap().is_none());
    }

    #[test]
    fn first_loop_conditions() {
        let mut s = Strudel::new().unwrap();
        s.evaluate(r#"stack(s("bd").first(2), s("hh").notFirst(2))"#).unwrap();
        let names: Vec<_> = s.query(0.0, 4.0).unwrap().iter().map(|h| h.value["s"].as_str().unwrap().to_string()).collect();
        assert_eq!(names, ["bd", "bd", "hh", "hh"]);
    }

    #[test]
    fn parts_hold_everything_and_song_is_a_playlist() {
        let mut s = Strudel::new().unwrap();
        let code = r#"
            const Chr = part('Chr', 2, { Digitakt: 'C01', MC: "C02" }, s("bd*2"), s("hh*3"))
            const Fin = Chr.programs({ MC: 'C01' })
            const Int = part('Int', 1, { Digitakt: 'F15' })
            const Out = part('Out', 1, { Digitakt: 'C03' }, Chr)
            song('T', Int, Chr.loop(), Chr, Fin.bpm(140), Out)
        "#;
        s.evaluate(code).unwrap();
        let song = s.song().unwrap().unwrap();
        let names: Vec<_> = song.parts.iter().map(|p| (p.name.as_str(), p.looped, p.bpm)).collect();
        assert_eq!(
            names,
            [("Int", false, None), ("Chr", true, None), ("Chr", false, None), ("Chr", false, Some(140.0)), ("Out", false, None)]
        );
        // Une partie à la place du jeu : le même pattern, ses propres programs.
        assert_eq!((song.parts[4].pattern, song.parts[4].programs["Digitakt"].as_str()), (1, "C03"));
        assert!(!song.parts[4].programs.contains_key("MC"));
        // Les méthodes rendent une copie : `Chr` lui-même ne boucle pas et garde C02.
        assert_eq!((&song.parts[2].programs["MC"], &song.parts[3].programs["MC"]), (&"C02".to_string(), &"C01".to_string()));
        assert_eq!(song.parts[3].programs["Digitakt"], "C01");
        // Le jeu est empilé ; une partie sans jeu ne fait que lancer les patterns.
        assert_eq!(s.query_part(Some(1), 0.0, 1.0).unwrap().len(), 5);
        assert!(s.query_part(Some(0), 0.0, 1.0).unwrap().is_empty());
        assert_eq!((song.parts[1].pattern, song.parts[3].pattern), (1, 1));
        assert!(s.evaluate("song('T', s('bd'))").is_err());
        assert!(s.evaluate("part('A', 1, { MC: 'C02' }, x => x)").is_err());
    }

    #[test]
    fn errors_keep_previous_pattern() {
        let mut s = Strudel::new().unwrap();
        s.evaluate(r#"s("bd")"#).unwrap();
        assert!(s.evaluate("s(").is_err());
        assert_eq!(s.query(0.0, 1.0).unwrap().len(), 1);
    }

    #[test]
    fn song_gain_for_the_whole_output_and_per_bus() {
        let mut s = Strudel::new().unwrap();
        s.evaluate("song('S', part('A', 1))").unwrap();
        let song = s.song().unwrap().unwrap();
        assert_eq!((song.gain, song.bus_gains.len()), (1.0, 0));
        s.evaluate("song('S', part('A', 1)).gain(.9).gain({ bass: .5, kick: 0 })").unwrap();
        let song = s.song().unwrap().unwrap();
        assert_eq!((song.gain, song.bus_gains["bass"], song.bus_gains["kick"]), (0.9, 0.5, 0.0));
        assert!(s.evaluate("song('S', part('A', 1)).gain('fort')").unwrap_err().to_string().contains("gain"));
        assert!(s.evaluate("song('S', part('A', 1)).gain({ bass: -1 })").is_err());
    }
}
