//! Coût des requêtes : cargo run --release -p tlm-strudel --example bench -- <code.js>
use std::time::Instant;

fn main() -> anyhow::Result<()> {
    let path = std::env::args().nth(1).expect("fichier de code");
    let code = std::fs::read_to_string(path)?;
    let mut s = tlm_strudel::Strudel::new()?;
    s.evaluate(&code)?;
    for step in [1.0, 0.25, 1.0 / 16.0] {
        let t = Instant::now();
        let mut haps = 0;
        let mut c = 0.0;
        while c < 64.0 {
            haps += s.query(c, c + step)?.len();
            c += step;
        }
        let ms = t.elapsed().as_secs_f64() * 1e3;
        println!("pas {step:>6} cycle : {haps} haps, {:.2} ms par cycle", ms / 64.0);
    }
    Ok(())
}
