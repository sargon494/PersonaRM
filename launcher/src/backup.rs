//! Rotating backups of saves and settings, made before each game starts (and before a restore).
//! `backups/<set>/<unix seconds>/` holds `manifest.json` (the original roots and a content hash) and the files
//! under `<root index>/<relative path>`. A set whose files did not change since its newest backup is skipped.

use crate::model::{ctr_dir, game_settings_json, launcher_dir, launcher_json};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::path::{Path, PathBuf};

/// All backups together stay under this; the oldest go first (never a set's newest).
pub const MAX_TOTAL: u64 = 1 << 30;

pub fn backups_dir() -> PathBuf { launcher_dir().join("backups") }

/// What one set copies: a file, a folder with everything under it, or (`saves_only`) a folder's own save files.
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Root {
    pub path: PathBuf,
    #[serde(default)]
    pub saves_only: bool,
}

#[derive(Serialize, Deserialize)]
struct Manifest {
    roots: Vec<Root>,
    hash: String,
}

/// Persona 2 memory cards, save states and achievement files; game settings and the launcher's own files.
fn p2_save(name: &str) -> bool { name.ends_with(".mcd") || name.contains(".state") || name.starts_with("achievements-") }

/// A 3DS title's roots (`dir`: its `ctr_dir`): its saves and its settings.
pub fn ctr_roots(dir: &Path) -> Vec<Root> {
    [dir.join("data").join("user"), dir.join("zakuro").join("settings.toml")].map(|path| Root { path, saves_only: false }).to_vec()
}

/// The sets to back up: (folder name, label, roots). `p2_save_dir` empty = the game's default folder.
pub fn sets(p2_save_dir: &str) -> Vec<(String, String, Vec<Root>)> {
    let all = |p: PathBuf| Root { path: p, saves_only: false }; // a file, or a folder and everything under it
    let d = p2_save_dir.trim().trim_matches('"');
    let p2 = if d.is_empty() { game_settings_json().with_file_name("") } else { PathBuf::from(d) };
    let mut out = vec![
        ("persona2".into(), "Persona 2: saves, states and settings".into(), vec![Root { path: p2, saves_only: true }, all(game_settings_json())]),
        ("launcher".into(), "Launcher settings and playtime".into(), vec![all(launcher_json()), all(crate::playtime::playtime_json())]),
    ];
    for (id, name, _) in crate::disc::CTR_TITLES {
        let dir = ctr_dir(id);
        if dir.join("data").join("user").is_dir() {
            out.push((format!("ctr-{id}"), format!("{name} ({id}): saves and settings"), ctr_roots(&dir)));
        }
    }
    out
}

/// Every file of the roots: (root index, absolute path, path relative to the root), sorted.
fn collect(roots: &[Root]) -> Vec<(usize, PathBuf, PathBuf)> {
    fn walk(dir: &Path, rel: &Path, i: usize, out: &mut Vec<(usize, PathBuf, PathBuf)>) {
        for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
            let (p, r) = (e.path(), rel.join(e.file_name()));
            if p.is_dir() {
                walk(&p, &r, i, out);
            } else if p.is_file() && !e.file_name().to_string_lossy().starts_with("autosave.state") {
                // 3DS autosave: changes all the time; slots and saves are backed up
                out.push((i, p, r));
            }
        }
    }
    let mut out = Vec::new();
    for (i, r) in roots.iter().enumerate() {
        if r.path.is_file() {
            out.push((i, r.path.clone(), PathBuf::from(r.path.file_name().unwrap_or_default())));
        } else if r.saves_only {
            for e in std::fs::read_dir(&r.path).into_iter().flatten().flatten() {
                if e.path().is_file() && p2_save(&e.file_name().to_string_lossy()) {
                    out.push((i, e.path(), PathBuf::from(e.file_name())));
                }
            }
        } else if r.path.is_dir() {
            walk(&r.path, Path::new(""), i, &mut out);
        }
    }
    out.sort();
    out
}

fn fingerprint(files: &[(usize, PathBuf, PathBuf)]) -> std::io::Result<String> {
    let mut h = Sha256::new();
    for (i, p, r) in files {
        h.update(format!("{i}/{}\0", r.to_string_lossy().replace('\\', "/")));
        h.update(std::fs::read(p)?);
        h.update([0xff]);
    }
    Ok(h.finalize().iter().map(|b| format!("{b:02x}")).collect())
}

/// One backup of a set (newest first).
#[derive(Clone, Debug)]
pub struct Entry {
    pub path: PathBuf,
    pub stamp: u64,
    pub bytes: u64,
}

fn size_of(p: &Path) -> u64 {
    std::fs::read_dir(p).into_iter().flatten().flatten().map(|e| {
        let q = e.path();
        if q.is_dir() { size_of(&q) } else { e.metadata().map_or(0, |m| m.len()) }
    }).sum()
}

pub fn list(set_dir: &Path) -> Vec<Entry> {
    let mut v: Vec<Entry> = std::fs::read_dir(set_dir).into_iter().flatten().flatten().filter_map(|e| {
        let stamp = e.file_name().to_str()?.parse().ok()?;
        let path = e.path();
        path.join("manifest.json").is_file().then(|| Entry { bytes: size_of(&path), path, stamp })
    }).collect();
    v.sort_by(|a, b| b.stamp.cmp(&a.stamp));
    v
}

fn read_manifest(backup: &Path) -> std::io::Result<Manifest> {
    serde_json::from_slice(&std::fs::read(backup.join("manifest.json"))?).map_err(std::io::Error::other)
}

/// Backs up `roots` into `set_dir/<now>` unless nothing is there or nothing changed since the newest backup,
/// then keeps the newest `keep`. Returns the new backup.
pub fn backup_set(set_dir: &Path, roots: &[Root], keep: usize, now: u64) -> std::io::Result<Option<PathBuf>> {
    let files = collect(roots);
    if files.is_empty() || keep == 0 {
        return Ok(None);
    }
    let hash = fingerprint(&files)?;
    if list(set_dir).first().and_then(|e| read_manifest(&e.path).ok()).is_some_and(|m| m.hash == hash) {
        return Ok(None);
    }
    // written under a temporary name, then renamed: a backup cut short is never listed
    let tmp = set_dir.join(format!(".tmp-{}-{now}", std::process::id()));
    let _ = std::fs::remove_dir_all(&tmp);
    let made = (|| -> std::io::Result<PathBuf> {
        for (i, p, r) in &files {
            let to = tmp.join(i.to_string()).join(r);
            std::fs::create_dir_all(to.parent().unwrap_or(&tmp))?;
            std::fs::copy(p, &to)?;
        }
        std::fs::write(tmp.join("manifest.json"), serde_json::to_vec_pretty(&Manifest { roots: roots.to_vec(), hash })?)?;
        let mut stamp = now;
        while set_dir.join(stamp.to_string()).exists() {
            stamp += 1;
        }
        std::fs::rename(&tmp, set_dir.join(stamp.to_string()))?;
        Ok(set_dir.join(stamp.to_string()))
    })();
    if made.is_err() {
        let _ = std::fs::remove_dir_all(&tmp);
    }
    let made = made?;
    for old in list(set_dir).iter().skip(keep) {
        std::fs::remove_dir_all(&old.path)?;
    }
    Ok(Some(made))
}

/// Deletes the oldest backups until all of them fit in `max` bytes; a set's newest backup always stays.
pub fn cap_total(root: &Path, max: u64) -> std::io::Result<()> {
    let mut all: Vec<Entry> = std::fs::read_dir(root).into_iter().flatten().flatten().flat_map(|e| list(&e.path()).into_iter().skip(1)).collect();
    let mut total: u64 = std::fs::read_dir(root).into_iter().flatten().flatten().map(|e| size_of(&e.path())).sum();
    all.sort_by_key(|e| e.stamp);
    for e in all {
        if total <= max {
            break;
        }
        std::fs::remove_dir_all(&e.path)?;
        total = total.saturating_sub(e.bytes);
    }
    Ok(())
}

/// Puts a backup's files back where they came from, after backing up what is there now. Files made since the
/// backup are left alone (nothing is deleted).
pub fn restore(backup: &Path, keep: usize, now: u64) -> std::io::Result<()> {
    let m = read_manifest(backup)?;
    backup_set(backup.parent().unwrap_or(backup), &m.roots, keep.max(1) + 1, now)?;
    for (i, r) in m.roots.iter().enumerate() {
        let src = backup.join(i.to_string());
        let files = collect(&[Root { path: src.clone(), saves_only: false }]);
        // a file root comes back as that file; a folder root as its tree
        let single = !r.saves_only && !r.path.is_dir() && files.len() == 1 && files[0].2 == Path::new(r.path.file_name().unwrap_or_default());
        for (_, p, rel) in files {
            let to = if single { r.path.clone() } else { r.path.join(rel) };
            std::fs::create_dir_all(to.parent().unwrap_or(&r.path))?;
            std::fs::copy(p, to)?;
        }
    }
    Ok(())
}

/// Backs up every set (before a game starts). Returns what failed; never stops the caller.
pub fn run_all(p2_save_dir: &str, keep: usize) -> Vec<String> {
    let root = backups_dir();
    let now = crate::playtime::now();
    let mut warn = Vec::new();
    for (set, label, roots) in sets(p2_save_dir) {
        // a copy cut short (the launcher closed mid-way) is dropped once it is clearly not still being written
        for e in std::fs::read_dir(root.join(&set)).into_iter().flatten().flatten() {
            let stale = e.metadata().and_then(|m| m.modified()).is_ok_and(|t| t.elapsed().is_ok_and(|d| d.as_secs() > 600));
            if e.file_name().to_string_lossy().starts_with(".tmp-") && stale {
                let _ = std::fs::remove_dir_all(e.path());
            }
        }
        if let Err(e) = backup_set(&root.join(&set), &roots, keep, now) {
            warn.push(format!("{label}: {e}"));
        }
    }
    if let Err(e) = cap_total(&root, MAX_TOTAL) {
        warn.push(format!("size limit: {e}"));
    }
    warn
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("prm-backup-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn rotation_skip_and_restore() {
        let t = tmp("rot");
        let (saves, user, set) = (t.join("saves"), t.join("user"), t.join("backups").join("p2"));
        std::fs::create_dir_all(user.join("savedata")).unwrap();
        std::fs::create_dir_all(&saves).unwrap();
        std::fs::write(saves.join("SLUS-1-1.mcd"), "card A").unwrap();
        std::fs::write(saves.join("SLUS-1.state0"), "state").unwrap();
        std::fs::write(saves.join("shader.cache"), "not a save").unwrap();
        std::fs::write(user.join("savedata").join("s.bin"), "smt").unwrap();
        std::fs::write(t.join("launcher.json"), "{}").unwrap();
        let roots = vec![Root { path: saves.clone(), saves_only: true }, Root { path: user.clone(), saves_only: false }, Root { path: t.join("launcher.json"), saves_only: false }];

        let first = backup_set(&set, &roots, 3, 100).unwrap().unwrap();
        assert!(first.join("0").join("SLUS-1-1.mcd").is_file());
        assert!(!first.join("0").join("shader.cache").exists());
        assert!(first.join("1").join("savedata").join("s.bin").is_file());
        assert!(backup_set(&set, &roots, 3, 101).unwrap().is_none(), "unchanged: skipped");

        for (i, s) in [200, 300, 400].into_iter().enumerate() {
            std::fs::write(saves.join("SLUS-1-1.mcd"), format!("card {i}")).unwrap();
            assert!(backup_set(&set, &roots, 3, s).unwrap().is_some());
        }
        let l = list(&set);
        assert_eq!(l.iter().map(|e| e.stamp).collect::<Vec<_>>(), [400, 300, 200], "keeps the newest 3");

        // restore the oldest kept one: what is there now is backed up first
        std::fs::write(saves.join("SLUS-1-1.mcd"), "broken").unwrap();
        std::fs::write(t.join("launcher.json"), "{\"x\":1}").unwrap();
        restore(&l[2].path, 3, 500).unwrap();
        assert_eq!(std::fs::read_to_string(saves.join("SLUS-1-1.mcd")).unwrap(), "card 0");
        assert_eq!(std::fs::read_to_string(t.join("launcher.json")).unwrap(), "{}");
        assert_eq!(std::fs::read_to_string(user.join("savedata").join("s.bin")).unwrap(), "smt");
        let pre = &list(&set)[0];
        assert_eq!(pre.stamp, 500);
        assert_eq!(std::fs::read_to_string(pre.path.join("0").join("SLUS-1-1.mcd")).unwrap(), "broken");
        let _ = std::fs::remove_dir_all(&t);
    }

    #[test]
    fn same_second_and_cap() {
        let t = tmp("cap");
        let (f, set) = (t.join("a.mcd"), t.join("backups").join("s"));
        let roots = [Root { path: f.clone(), saves_only: false }];
        std::fs::write(&f, vec![1u8; 1000]).unwrap();
        backup_set(&set, &roots, 10, 7).unwrap();
        std::fs::write(&f, vec![2u8; 1000]).unwrap();
        assert!(backup_set(&set, &roots, 10, 7).unwrap().unwrap().ends_with("8"), "a second backup in the same second");
        std::fs::write(&f, vec![3u8; 1000]).unwrap();
        backup_set(&set, &roots, 10, 20).unwrap();
        assert_eq!(list(&set).len(), 3);
        cap_total(&t.join("backups"), 1500).unwrap();
        let l = list(&set);
        assert_eq!(l.len(), 1, "oldest removed, the newest stays even over the cap");
        assert_eq!(l[0].stamp, 20);
        // nothing to back up: no folder at all
        assert!(backup_set(&t.join("backups").join("none"), &[Root { path: t.join("missing"), saves_only: true }], 5, 1).unwrap().is_none());
        let _ = std::fs::remove_dir_all(&t);
    }
}
