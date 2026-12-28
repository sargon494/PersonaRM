//! "Import a save" (3DS): a save another emulator keeps (Azahar, Citra and their forks) into this title's save folder.
//!
//! Theirs: `<user folder>/sdmc/Nintendo 3DS/<id0>/<id1>/title/00040000/<low id>/data/00000001/`, the game's files as
//! they are; ours: `<ctr_dir>/data/user/savedata/<title id>/`, the same files, read by both engines. The games keep
//! nothing in extra data. The source is only ever read; what is here is backed up, and each file is replaced whole.

use super::*;
use crate::backup;
use std::fs;
use std::io::{Read, Write};
use std::path::Path;

/// What the games' FormatSaveData leaves next to the save folder (`<title>.format`): 256 KB, 0 folders, 6 files, no
/// duplicate data. The same for the four titles.
const FORMAT: [u8; 16] = [0, 0, 4, 0, 0, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0];
const MAX_FILE: u64 = 256 << 10;
const CONSOLE_IMAGE: &str = "This is a save image from a real console (one encrypted file), not the game's own files. PersonaRM cannot read it.";

#[derive(Clone, Debug, PartialEq)]
pub struct SaveFile {
    pub name: String,
    pub bytes: u64,
    pub modified: std::time::SystemTime,
}

impl SaveFile {
    /// `Slot 1  27 Dec, 11:32  148 KB`
    fn line(&self, tz: i64) -> String {
        let t = self.modified.duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs());
        format!("{}   {}, {}   {} KB", slot(&self.name), playtime::rel_date(t, playtime::now(), tz), playtime::clock(t, tz), self.bytes.div_ceil(1024))
    }
}

/// How the player knows a file: IV: Apocalypse keeps what it took from an IV save as number 0.
fn slot(name: &str) -> String {
    match name.strip_prefix("sdds4game").and_then(|n| n.strip_suffix(".sav")) {
        Some("0") => "Data from SMT IV".into(),
        Some(n) => format!("Slot {n}"),
        None => name.into(),
    }
}

/// A save found in another emulator's folders. `problem`: why its files cannot be taken.
#[derive(Clone, Debug)]
pub struct Save {
    pub title: String,
    pub dir: PathBuf,
    pub files: Vec<SaveFile>,
    pub problem: Option<String>,
}

/// The files in a folder, sorted.
fn files_in(dir: &Path) -> std::io::Result<Vec<SaveFile>> {
    let mut v = Vec::new();
    for e in fs::read_dir(dir)? {
        let (e, m) = e.and_then(|e| Ok((e.path(), fs::metadata(e.path())?)))?;
        if m.is_file() {
            v.push(SaveFile { name: e.file_name().unwrap_or_default().to_string_lossy().into_owned(), bytes: m.len(), modified: m.modified()? });
        }
    }
    v.sort_by(|a, b| a.name.cmp(&b.name));
    Ok(v)
}

/// The save files of `dir` with their bytes, or why they are not a save of these games.
fn read_save(dir: &Path) -> Result<Vec<(SaveFile, Vec<u8>)>, String> {
    let unreadable = |e: std::io::Error| format!("The save cannot be read: {e}.");
    if fs::read_dir(dir).map_err(unreadable)?.flatten().any(|e| e.path().is_dir()) {
        return Err("There are folders in it, which these games never make. Nothing was imported.".into());
    }
    let mut out = Vec::new();
    for f in files_in(dir).map_err(unreadable)? {
        let number = f.name.strip_prefix("sdds4game").and_then(|n| n.strip_suffix(".sav"));
        if !number.is_some_and(|n| n.len() == 1 && n.as_bytes()[0].is_ascii_digit()) {
            return Err(format!("{} is not a save file of this game. Nothing else may be in the folder.", f.name));
        }
        let mut data = Vec::new();
        fs::File::open(dir.join(&f.name)).and_then(|h| h.take(MAX_FILE + 1).read_to_end(&mut data)).map_err(unreadable)?;
        // the games' header, 0x80 bytes: a name, 0, the size of what follows
        let body = data.get(12..16).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize);
        if data.len() as u64 > MAX_FILE || !data.starts_with(b"DDS4GAME") || body.is_none_or(|n| n == 0 || n.checked_add(0x80) != Some(data.len())) {
            return Err(format!("{} is damaged, cut short or not a save of this game.", f.name));
        }
        out.push((SaveFile { bytes: data.len() as u64, ..f }, data));
    }
    if out.is_empty() { Err("There is no save in it yet.".into()) } else { Ok(out) }
}

/// The save under a `title/00040000/<low id>` folder; None when the title never saved there.
fn save_of(title: &str, title_dir: &Path) -> Option<Save> {
    let data = title_dir.join("data");
    let (dir, image) = (data.join("00000001"), data.join("00000001.sav"));
    if dir.is_dir() {
        let files = files_in(&dir).unwrap_or_default();
        return Some(Save { title: title.into(), problem: read_save(&dir).err(), dir, files });
    }
    image.is_file().then(|| Save { title: title.into(), dir: image, files: Vec::new(), problem: Some(CONSOLE_IMAGE.into()) })
}

/// The folders from an emulator's own down to the titles ("*" = any name).
const LEVELS: [&str; 7] = ["user", "sdmc", "Nintendo 3DS", "*", "*", "title", "00040000"];

fn descend(dir: &Path, levels: &[&str], out: &mut Vec<Save>) {
    match levels {
        [] => out.extend(disc::CTR_TITLES.iter().filter_map(|t| save_of(t.0, &dir.join(t.0[8..].to_ascii_lowercase())))),
        ["*", rest @ ..] => {
            for e in fs::read_dir(dir).into_iter().flatten().flatten().filter(|e| e.path().is_dir()) {
                descend(&e.path(), rest, out);
            }
        }
        [name, rest @ ..] => {
            let d = dir.join(name);
            if d.is_dir() {
                descend(&d, rest, out);
            }
        }
    }
}

/// Every folder programs keep their data in, one per program: the emulators' (Azahar, Citra, Lime3DS, any fork) are
/// among them, on Linux also inside Flatpak's.
fn usual_places() -> Vec<PathBuf> {
    let children = |d: PathBuf| fs::read_dir(d).into_iter().flatten().flatten().map(|e| e.path()).collect::<Vec<_>>();
    let mut v = children(launcher_dir().with_file_name(""));
    if let Some(home) = std::env::var_os("HOME").filter(|_| cfg!(target_os = "linux")) {
        v.extend(children(PathBuf::from(home).join(".var/app")).into_iter().flat_map(|app| children(app.join("data"))));
    }
    v
}

/// The four titles' saves in the emulators' folders of `places`.
fn find(places: &[PathBuf]) -> Vec<Save> {
    let mut out = Vec::new();
    for p in places {
        descend(p, &LEVELS[1..], &mut out);
    }
    out
}

/// The saves in a folder the player picked: the emulator's, or any one from there down to the save itself.
/// The folders around a save are what tells which release it is, so a loose copy is refused.
fn locate(picked: &Path) -> Result<Vec<Save>, String> {
    // at a title's folder or inside it
    if let Some(dir) = picked.ancestors().find(|a| a.parent().and_then(Path::file_name).is_some_and(|n| n == "00040000")) {
        let id = format!("00040000{}", dir.file_name().unwrap_or_default().to_string_lossy().to_ascii_uppercase());
        if disc::ctr_title(&id).is_none() {
            return Err(format!("That folder belongs to another game (title {id})."));
        }
        return save_of(&id, dir).map(|s| vec![s]).ok_or_else(|| "The game has no save there yet.".into());
    }
    let mut out = Vec::new();
    for from in 0..=LEVELS.len() {
        descend(picked, &LEVELS[from..], &mut out);
        if !out.is_empty() {
            return Ok(out);
        }
    }
    if files_in(picked).unwrap_or_default().iter().any(|f| f.name.ends_with(".sav")) {
        return Err("The folders around a save tell which release it is from, and here they are missing. Choose the emulator's own folder, not a copy of the files.".into());
    }
    Err("No save of these games in that folder. Choose the emulator's folder: the one with \"sdmc\" or \"user\" in it.".into())
}

/// Why `s` cannot go into `title`'s save folder.
fn refusal(s: &Save, title: &str) -> Option<String> {
    let name = |id: &str| disc::ctr_title(id).map_or(id.to_string(), |(n, r)| format!("{n} ({})", r.label()));
    if s.title != title {
        return Some(format!("It is a save of {}, and your cartridge image is {}. Saves do not carry over between them.", name(&s.title), name(title)));
    }
    s.problem.clone()
}

fn save_dir(home: &Path, title: &str) -> PathBuf { home.join("data").join("user").join("savedata").join(title) }

fn lock_file(home: &Path) -> std::io::Result<fs::File> {
    fs::create_dir_all(home)?;
    fs::OpenOptions::new().read(true).write(true).create(true).truncate(false).open(home.join("running.lock"))
}

/// Held by the watcher while a title's game runs (`home`: its `ctr_dir`), so no save is imported under it. Waits for
/// an import being written. The system lets go of it however the process ends.
pub fn playing(home: &Path) -> Option<fs::File> {
    let f = lock_file(home).ok()?;
    f.lock_shared().ok()?;
    Some(f)
}

/// The lock an import holds, or why there can be none now.
fn not_playing(home: &Path) -> Result<fs::File, String> {
    let f = lock_file(home).map_err(|e| format!("The save folder cannot be opened: {e}."))?;
    match f.try_lock() {
        Ok(()) => Ok(f),
        Err(fs::TryLockError::WouldBlock) => Err("The game is running. Close it first, then import the save.".into()),
        Err(fs::TryLockError::Error(e)) => Err(format!("The save folder cannot be locked: {e}.")),
    }
}

/// Copies `s` over `title`'s save: a slot it has replaces ours, our other slots stay. Backs up what is here into
/// `set_dir` first. Err = the reason; the save here is then as it was.
fn import(s: &Save, title: &str, home: &Path, set_dir: &Path, keep: usize, now: u64) -> Result<(), String> {
    if let Some(why) = refusal(s, title) {
        return Err(why);
    }
    let _lock = not_playing(home)?;
    let files = read_save(&s.dir)?; // again: what is copied is what was checked
    let dst = save_dir(home, title);
    let failed = |what: &str, e: std::io::Error| format!("{what}: {e}. Your save here was not changed.");
    let ours = if dst.is_dir() { files_in(&dst).map_err(|e| failed("Your current save cannot be read", e))? } else { Vec::new() };
    if !ours.is_empty() {
        let e = |e| failed("Your current save could not be backed up", e);
        // keep: also with backups turned off
        let made = backup::backup_set(set_dir, &backup::ctr_roots(home), keep.max(1), now).map_err(e)?;
        let made = made.or_else(|| backup::list(set_dir).first().map(|b| b.path.clone())).unwrap_or_default();
        for f in &ours {
            let copy = made.join("0").join("savedata").join(title).join(&f.name);
            if fs::read(copy).map_err(e)? != fs::read(dst.join(&f.name)).map_err(e)? {
                return Err("The backup of your current save is not the same as the save. Nothing was changed.".into());
            }
        }
    }
    // everything is written and read back in a temporary folder of the same disk before anything is replaced
    let tmp = home.join("data").join("import.tmp");
    let _ = fs::remove_dir_all(&tmp); // of an import cut short
    let staged = (|| {
        fs::create_dir_all(tmp.join("old"))?;
        for (f, data) in &files {
            let to = tmp.join(&f.name);
            let mut h = fs::File::create(&to)?;
            h.write_all(data)?;
            h.set_modified(f.modified)?;
            h.sync_all()?;
            if fs::read(&to)? != *data {
                return Err(std::io::Error::other(format!("{} was not written correctly", f.name)));
            }
        }
        for f in ours.iter().filter(|o| files.iter().any(|(f, _)| f.name == o.name)) {
            fs::copy(dst.join(&f.name), tmp.join("old").join(&f.name))?;
        }
        Ok(())
    })();
    if let Err(e) = staged {
        let _ = fs::remove_dir_all(&tmp);
        return Err(failed("The save could not be copied", e));
    }
    let format = dst.with_file_name(format!("{title}.format"));
    let (new_dir, new_format) = (!dst.exists(), !format.exists());
    let mut done = Vec::new();
    let swapped = (|| {
        fs::create_dir_all(&dst)?;
        if new_format {
            fs::write(&format, FORMAT)?;
        }
        for (f, _) in &files {
            fs::rename(tmp.join(&f.name), dst.join(&f.name))?; // replaces a file in one step
            done.push(&f.name);
        }
        Ok(())
    })();
    let Err(e) = swapped else {
        let _ = fs::remove_dir_all(&tmp);
        return Ok(());
    };
    let mut back = Ok(());
    for name in done {
        let old = tmp.join("old").join(name);
        back = back.and(if old.exists() { fs::rename(old, dst.join(name)) } else { fs::remove_file(dst.join(name)) });
    }
    if new_format {
        let _ = fs::remove_file(&format);
    }
    if new_dir {
        let _ = fs::remove_dir(&dst);
    }
    if let Err(b) = back {
        return Err(format!("The save could not be put in place ({e}) and the old one not put back ({b}). It is under Settings > Backups and in {}.", tmp.join("old").display()));
    }
    let _ = fs::remove_dir_all(&tmp);
    Err(failed("The save could not be put in place", e))
}

/// The game page's "Import a save": the dialog, what it found, the save waiting for a yes, and the last result.
#[derive(Default)]
pub struct View {
    pub open: bool,
    found: Vec<Save>,
    /// Why the folder the player chose, or an import, was refused.
    refused: Option<String>,
    confirm: Option<Save>,
    /// The words under the page's button after an import.
    pub done: Option<String>,
}

impl View {
    pub fn start(&mut self) {
        *self = Self { open: true, found: find(&usual_places()), ..Default::default() };
    }

    /// The dialogs, for a page whose image is `title`. True when a save was imported.
    pub fn show(&mut self, ctx: &egui::Context, title: &str, keep: usize, tz: i64) -> bool {
        if !self.open {
            return false;
        }
        let home = ctr_dir(title);
        let Some(s) = self.confirm.clone() else {
            self.choose(ctx, title, tz);
            return false;
        };
        let ours = files_in(&save_dir(&home, title)).unwrap_or_default();
        let (mut go, mut cancel) = (false, false);
        let r = egui::Modal::new(id("import_confirm")).show(ctx, |ui| {
            ui.set_max_width(520.0);
            let head = if ours.is_empty() { "IMPORT THIS SAVE?" } else { "REPLACE YOUR SAVE?" };
            ui.label(RichText::new(head).family(cond()).size(20.0).extra_letter_spacing(1.5));
            ui.label("From the other emulator:");
            s.files.iter().for_each(|f| hint(ui, &f.line(tz)));
            if ours.is_empty() {
                ui.label("There is no save here yet: nothing is replaced.");
            } else {
                ui.label("Your save here:");
                for f in &ours {
                    let replaced = s.files.iter().any(|n| n.name == f.name);
                    let l = format!("{}   {}", f.line(tz), if replaced { "will be replaced" } else { "stays" });
                    icon_line(ui, if replaced { Icon::Cross } else { Icon::Check }, if replaced { RED_HI } else { PAPER }, &l);
                }
                hint(ui, &format!("It is backed up first: Settings > Backups can bring it back. The newest {} backup{} kept.", keep.max(1), if keep > 1 { "s are" } else { " is" }));
            }
            hint(ui, "The other emulator's save is only read, never changed.");
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                go = ui.button(caps(if ours.is_empty() { "Import" } else { "Replace" }, 15.0)).clicked();
                let no = ui.button(caps("Cancel", 15.0));
                pad::home(&no);
                cancel = no.clicked();
            });
        });
        if go {
            match import(&s, title, &home, &backup::backups_dir().join(format!("ctr-{title}")), keep, playtime::now()) {
                Ok(()) => *self = Self { done: Some("Save imported. Choose Load Game in the title menu.".into()), ..Default::default() },
                Err(e) => (self.refused, self.confirm) = (Some(e), None),
            }
            return !self.open;
        }
        if cancel || r.should_close() {
            self.confirm = None;
        }
        false
    }

    fn choose(&mut self, ctx: &egui::Context, title: &str, tz: i64) {
        let (mut take, mut pick, mut close) = (None, false, false);
        let r = egui::Modal::new(id("import")).show(ctx, |ui| {
            ui.set_width(600.0_f32.min(ctx.content_rect().width() - 60.0));
            ui.label(RichText::new("IMPORT A SAVE").family(cond()).size(20.0).extra_letter_spacing(1.5));
            hint(ui, "From another 3DS emulator on this PC, such as Azahar, Citra or Lime3DS. For a portable one, choose its folder.");
            ui.add_space(4.0);
            if self.found.is_empty() && self.refused.is_none() {
                ui.label("No save found in the usual folders.");
            }
            egui::ScrollArea::vertical().max_height(320.0).show(ui, |ui| {
                for s in &self.found {
                    egui::Frame::new().fill(INK_3).inner_margin(8).show(ui, |ui| {
                        ui.set_min_width(ui.available_width());
                        ui.label(disc::ctr_title(&s.title).map_or(String::new(), |(n, r)| format!("{n} ({})", r.label())));
                        s.files.iter().for_each(|f| hint(ui, &f.line(tz)));
                        // the emulator's folder; the rest is the same everywhere
                        let user = s.dir.ancestors().find(|a| a.ends_with("sdmc")).and_then(Path::parent).unwrap_or(&s.dir);
                        ui.label(RichText::new(user.display().to_string()).size(13.0).color(MUTED)).on_hover_text(s.dir.display().to_string());
                        if let Some(why) = refusal(s, title) {
                            ui.label(RichText::new(why).size(13.0).color(RED_HI));
                        } else if ui.button("Import...").clicked() {
                            take = Some(s.clone());
                        }
                    });
                }
                pad::follow(ui);
            });
            if let Some(e) = &self.refused {
                ui.label(RichText::new(e).color(RED_HI));
            }
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                pick = ui.button(caps("Choose a folder", 15.0)).clicked();
                let no = ui.button(caps("Close", 15.0));
                pad::home(&no);
                close = no.clicked();
            });
        });
        if let Some(s) = take {
            // told now rather than after the yes; the import checks again
            match not_playing(&ctr_dir(title)) {
                Ok(_) => (self.confirm, self.refused) = (Some(s), None),
                Err(e) => self.refused = Some(e),
            }
        }
        if let Some(d) = pick.then(|| rfd::FileDialog::new().pick_folder()).flatten() {
            (self.found, self.refused) = match locate(&d) {
                Ok(found) => (found, None),
                Err(e) => (Vec::new(), Some(e)),
            };
        }
        if close || r.should_close() {
            self.open = false;
        }
    }
}

#[cfg(test)]
pub mod tests {
    use super::*;

    const US: &str = SMT4_TITLE;
    const JP: &str = "0004000000088A00";

    /// A made-up save file with the games' header.
    pub fn file(fill: u8, body: usize) -> Vec<u8> {
        let mut v = b"DDS4GAME\0\0\0\0".to_vec();
        v.extend((body as u32).to_le_bytes());
        v.resize(0x80, 0);
        v.resize(0x80 + body, fill);
        v
    }

    /// `files` as an emulator with the user folder `user` keeps them.
    pub fn other(user: &Path, title: &str, files: &[(&str, Vec<u8>)]) -> PathBuf {
        let zero = "0".repeat(32);
        let d = user.join("sdmc/Nintendo 3DS").join(&zero).join(&zero).join("title/00040000").join(title[8..].to_lowercase()).join("data/00000001");
        fs::create_dir_all(&d).unwrap();
        files.iter().for_each(|(n, b)| fs::write(d.join(n), b).unwrap());
        fs::write(d.with_extension("metadata"), FORMAT).unwrap();
        d
    }

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("prm-import-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    fn ours(home: &Path, files: &[(&str, Vec<u8>)]) -> PathBuf {
        let d = save_dir(home, US);
        fs::create_dir_all(&d).unwrap();
        files.iter().for_each(|(n, b)| fs::write(d.join(n), b).unwrap());
        d
    }

    #[test]
    fn finds_saves_and_takes_any_folder_on_the_way() {
        let t = tmp("find");
        let d = other(&t.join("Fork"), US, &[("sdds4game1.sav", file(1, 500))]);
        other(&t.join("Citra"), JP, &[("sdds4game1.sav", file(1, 500))]);
        fs::create_dir_all(t.join("Something else/cache")).unwrap();
        let mut found = find(&[t.join("Fork"), t.join("Citra"), t.join("Something else"), t.join("gone")]);
        found.sort_by(|a, b| a.title.cmp(&b.title));
        assert_eq!(found.iter().map(|s| s.title.as_str()).collect::<Vec<_>>(), [JP, US]);
        assert_eq!((found[1].dir.as_path(), found[1].files[0].bytes, &found[1].problem), (d.as_path(), 0x80 + 500, &None));

        // a portable one: its own folder, and every folder from there down to the save
        let d = other(&t.join("portable/user"), US, &[("sdds4game1.sav", file(1, 500))]);
        for p in d.ancestors().take_while(|p| *p != t) {
            let s = locate(p).unwrap_or_else(|e| panic!("{}: {e}", p.display()));
            assert_eq!((s.len(), s[0].dir.as_path()), (1, d.as_path()), "{}", p.display());
        }
        assert!(locate(&t.join("Something else")).unwrap_err().contains("No save of these games"));
        fs::write(t.join("Something else/sdds4game1.sav"), file(1, 500)).unwrap();
        assert!(locate(&t.join("Something else")).unwrap_err().contains("which release"));
        let alien = other(&t.join("Fork"), "0004000000030800", &[("main", vec![0; 9])]);
        assert!(locate(&alien).unwrap_err().contains("another game"));
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn refuses_what_is_not_this_games_save() {
        let t = tmp("refuse");
        let save = |user: &str, title: &str, files: &[(&str, Vec<u8>)]| locate(&other(&t.join(user), title, files)).unwrap().remove(0);
        let why = refusal(&save("jp", JP, &[("sdds4game1.sav", file(1, 9))]), US).unwrap();
        assert!(why.contains("Shin Megami Tensei IV (Japan)") && why.contains("Shin Megami Tensei IV (US)"), "{why}");
        assert!(refusal(&save("ok", US, &[("sdds4game1.sav", file(1, 9)), ("sdds4game2.sav", file(1, 9))]), US).is_none());

        let mut short = file(1, 900);
        short.pop();
        for (n, (name, bytes)) in [("sdds4game1.sav", short), ("sdds4game1.sav", vec![0; 0x100]), ("sdds4game1.sav", Vec::new()), ("notes.txt", file(1, 9)), ("sdds4game1.sav", file(1, MAX_FILE as usize))].into_iter().enumerate() {
            let s = save(&format!("bad{n}"), US, &[("sdds4game2.sav", file(1, 9)), (name, bytes)]);
            assert!(refusal(&s, US).unwrap().contains(name), "{n}");
            assert!(import(&s, US, &t.join("home"), &t.join("set"), 5, 1).is_err());
        }
        assert!(refusal(&save("none", US, &[]), US).unwrap().contains("no save"));
        // a console's SD card: one encrypted file instead of the folder
        let d = other(&t.join("console"), US, &[]);
        fs::remove_dir(&d).unwrap();
        fs::write(d.with_extension("sav"), vec![7; 64]).unwrap();
        assert_eq!(refusal(&locate(&t.join("console")).unwrap()[0], US).unwrap(), CONSOLE_IMAGE);
        assert!(!save_dir(&t.join("home"), US).exists());
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn imports_with_a_backup_that_restores() {
        let t = tmp("import");
        let (home, set) = (t.join("ctr"), t.join("backups"));
        let src = other(&t.join("Fork"), US, &[("sdds4game1.sav", file(1, 700))]);
        let s = find(&[t.join("Fork")]).remove(0);

        import(&s, US, &home, &set, 5, 100).unwrap(); // the first save of this PC
        let d = save_dir(&home, US);
        assert_eq!(fs::read(d.join("sdds4game1.sav")).unwrap(), file(1, 700));
        assert_eq!(fs::read(d.with_extension("format")).unwrap(), FORMAT);
        assert_eq!(files_in(&d).unwrap(), files_in(&src).unwrap(), "names, sizes and dates");
        assert!(backup::list(&set).is_empty());

        ours(&home, &[("sdds4game1.sav", file(8, 700)), ("sdds4game2.sav", file(9, 700))]);
        fs::create_dir_all(home.join("data/import.tmp/old")).unwrap(); // an import cut short before
        fs::write(home.join("data/import.tmp/sdds4game1.sav"), "half").unwrap();
        import(&s, US, &home, &set, 0, 200).unwrap(); // backups turned off: this one is made
        assert_eq!(fs::read(d.join("sdds4game1.sav")).unwrap(), file(1, 700));
        assert_eq!(fs::read(d.join("sdds4game2.sav")).unwrap(), file(9, 700), "a slot the other save lacks stays");
        assert!(!home.join("data/import.tmp").exists());
        assert_eq!(fs::read(src.join("sdds4game1.sav")).unwrap(), file(1, 700), "the source is as it was");

        backup::restore(&backup::list(&set)[0].path, 5, 300).unwrap();
        assert_eq!(fs::read(d.join("sdds4game1.sav")).unwrap(), file(8, 700));
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn a_failure_leaves_the_old_save() {
        let t = tmp("fail");
        let (home, set) = (t.join("ctr"), t.join("backups"));
        other(&t.join("Fork"), US, &[("sdds4game1.sav", file(1, 700)), ("sdds4game2.sav", file(2, 700))]);
        let s = find(&[t.join("Fork")]).remove(0);
        let d = ours(&home, &[("sdds4game1.sav", file(8, 700))]);

        // the second file cannot be put in place: the first one goes back
        fs::create_dir_all(d.join("sdds4game2.sav/x")).unwrap();
        assert!(import(&s, US, &home, &set, 5, 1).unwrap_err().contains("not changed"));
        assert_eq!(fs::read(d.join("sdds4game1.sav")).unwrap(), file(8, 700));
        assert!(!home.join("data/import.tmp").exists() && !d.with_extension("format").exists());
        fs::remove_dir_all(d.join("sdds4game2.sav")).unwrap();

        // no room for the temporary folder, then none for the backup
        fs::write(home.join("data/import.tmp"), "a file in the way").unwrap();
        assert!(import(&s, US, &home, &set, 5, 2).unwrap_err().contains("not changed"));
        fs::remove_file(home.join("data/import.tmp")).unwrap();
        fs::write(t.join("full"), "").unwrap();
        assert!(import(&s, US, &home, &t.join("full"), 5, 3).unwrap_err().contains("backed up"));
        assert_eq!(files_in(&d).unwrap().len(), 1);
        assert_eq!(fs::read(d.join("sdds4game1.sav")).unwrap(), file(8, 700));
        let _ = fs::remove_dir_all(&t);
    }

    #[test]
    fn refused_while_the_game_runs() {
        let t = tmp("run");
        other(&t.join("Fork"), US, &[("sdds4game1.sav", file(1, 700))]);
        let s = find(&[t.join("Fork")]).remove(0);
        let d = ours(&t.join("ctr"), &[("sdds4game1.sav", file(8, 700))]);
        let game = playing(&t.join("ctr")).unwrap();
        assert!(import(&s, US, &t.join("ctr"), &t.join("backups"), 5, 1).unwrap_err().contains("running"));
        assert_eq!(fs::read(d.join("sdds4game1.sav")).unwrap(), file(8, 700));
        drop(game);
        import(&s, US, &t.join("ctr"), &t.join("backups"), 5, 2).unwrap();
        let _ = fs::remove_dir_all(&t);
    }

    /// The proof with the game itself: PRM_IMPORT_FROM (an emulator's folder), PRM_IMPORT_HOME (a `ctr/<title>`).
    #[test]
    #[ignore]
    fn imports_a_real_one() {
        let var = |k: &str| PathBuf::from(std::env::var_os(k).expect(k));
        let home = var("PRM_IMPORT_HOME");
        import(&locate(&var("PRM_IMPORT_FROM")).unwrap()[0], US, &home, &home.join("backups"), 5, playtime::now()).unwrap();
    }

    /// The dialogs' states, for the `shots` test.
    impl View {
        pub fn shot(places: &[PathBuf], confirm: bool, refused: Option<&str>) -> Self {
            let found = find(places);
            let confirm = confirm.then(|| found[0].clone());
            Self { open: true, found, confirm, refused: refused.map(String::from), done: None }
        }
    }
}
