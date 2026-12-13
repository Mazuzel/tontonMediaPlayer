//! Affiche les haps du premier cycle : cargo run -p tlm-strudel --example haps -- '<code>'
fn main() -> anyhow::Result<()> {
    let code = std::env::args().nth(1).expect("code");
    let mut s = tlm_strudel::Strudel::new()?;
    s.evaluate(&code)?;
    for h in s.query(0.0, 1.0)? {
        println!("{:?} {:?} {}", h.begin, h.duration, h.value);
    }
    Ok(())
}
