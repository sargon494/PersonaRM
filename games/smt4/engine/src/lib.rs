//! Mido's zakuro-core, with `loader::load` compiling the game's code to native code as the game starts (under a
//! second, in memory only): the player's PC needs no preparation for Classic. The desktop app sees the crate it
//! was written against (docs/CTR_RUNTIME.md, "Classic on Mido").

pub use engine::*;

mod smt4;

pub mod loader {
    pub use engine::loader::*;
    use engine::{Config, System};

    /// The engine's own load, then the compile. `--recompiled <library>` still runs that library, and "Interpreter
    /// only" (or `--interpreter`) compiles nothing.
    pub fn load(path: impl AsRef<std::path::Path>, mut config: Config) -> Result<System, LoadError> {
        let compile = config.find_recompiled && config.recompiled.is_none() && config.linked.is_none();
        config.find_recompiled = config.find_recompiled && !compile; // no library left by another program
        let data = config.data_dir.clone();
        let mut system = engine::loader::load(path, config)?;
        if compile {
            if let Err(error) = compile_title(&mut system, data.as_deref()) {
                log::warn!("could not compile the game's code, {error}, interpreting everything");
            }
        }
        Ok(system)
    }

    fn compile_title(system: &mut System, data: Option<&std::path::Path>) -> Result<(), String> {
        let start = std::time::Instant::now();
        let Some(title) = system.title.as_ref() else { return Ok(()) };
        let (code, _) = engine::mods::code(title, data).map_err(|e| e.to_string())?; // as it was loaded, mods included
        let hooks = crate::smt4::hooks(title.program_id(), &code, title.exheader.text.address);
        let at: Vec<u32> = hooks.iter().map(|h| h.0).collect();
        let image = zakuro_aot::compile_title(title.program_id(), &title.exheader, &code, &at, &[], Default::default(), |_, _| {});
        let entries = image.entries.len();
        let mut library = engine::recompiled::Library::direct(image.into_loaded_exec()?.with_overrides(&hooks));
        let stale = library.check(&mut system.memory);
        system.recompiled = Some(library);
        log::info!(
            "compiled the game's code in {} ms: {entries} entry points, {stale} of them not as in memory, {} enhancement hooks",
            start.elapsed().as_millis(),
            hooks.len()
        );
        Ok(())
    }
}
