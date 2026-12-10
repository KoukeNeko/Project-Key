//! sj-commit: 善解 (Nanako0129/shanjie, Apache-2.0) typed key by key, with the engine set up as its App sets it up,
//! for Project Key's blind comparison (tools/fair-eval). Uses 善解's own replay code (`cli::replay::build_engine` and
//! `replay_row`, the code behind `shanjie-replay`) and prints what each row commits after Enter. Learning stays off.
//!
//! Usage: sj-commit <rows file> [chat|formal]   rows: `context|sentence|reading`, as `shanjie-eval --rows` reads them.
//! The profile defaults to chat. 善解's App picks it by the app being typed into: chat in chat apps, formal elsewhere
//! (docs/spec/macos-shell.md §5.1), so run.py types chat rows with chat and news rows with formal.
//! stdout: one line per row, `<ms of each key call, comma separated><TAB><committed text>`.
use cli::common::{load_lenient, read_rows, root};
use cli::replay::{build_engine, replay_row, Cfg, PredAsync, Rerank};
use core::lm::Profile;
use std::io::Write;

fn run() -> Result<(), String> {
    let usage = "usage: sj-commit <rows file> [chat|formal]";
    let rows_file = std::env::args().nth(1).ok_or(usage)?;
    let profile = match std::env::args().nth(2).as_deref() {
        None | Some("chat") => Profile::Chat,
        Some("formal") => Profile::Formal,
        Some(_) => return Err(usage.into()),
    };
    let root = root();
    let len = load_lenient()?;
    let rows = read_rows(&rows_file)?;
    let (lm, tl, col) = (root.join("data/lm/bigram.sjlm"), root.join("data/lm/tinylm.sjtl"), root.join("data/lm/colloquial.sjlm"));
    // shanjie-replay's defaults: the App's packs, the small model, the colloquial table when present.
    let mut e = build_engine(&root, &lm, Some(&tl), Some(col.as_path()).filter(|p| p.is_file()), profile, false)?;
    e.set_learn_guard(true);
    e.set_reading_decode(true);
    e.set_recur(true);
    e.set_word_boost(true, core::lm::WORD_BOOST);
    e.set_pool_recur(true);
    e.set_tone3(true).map_err(|_| "set_tone3 failed")?;
    let cfg = Cfg { correct: false, rerank: Rerank::Each, pred_async: PredAsync::Off, strict: false };
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    for (i, (sent, syls, ctx)) in rows.iter().enumerate() {
        let o = replay_row(&mut e, ctx, syls, sent, &len, cfg).map_err(|m| format!("row {}: {m}", i + 1))?;
        let ms: Vec<String> = o.key_micros.iter().map(|us| format!("{:.3}", *us as f64 / 1000.0)).collect();
        writeln!(out, "{}\t{}", ms.join(","), o.committed).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn main() {
    if let Err(e) = run() {
        eprintln!("error: {e}");
        std::process::exit(1);
    }
}
