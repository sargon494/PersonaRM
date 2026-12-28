//! Achievements: the definitions shipped next to the programs (`data/achievements/<game>.json`) and the unlocks
//! each game writes into its save folder (`achievements-<game>.json`). The launcher only reads them.

use serde::Deserialize;
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

#[derive(Deserialize, Clone, Debug, PartialEq)]
pub struct Def {
    pub id: String,
    pub title: String,
    #[serde(default)]
    pub description: String,
    #[serde(default)]
    pub hidden: bool,
}

#[derive(Deserialize)]
struct Defs {
    game: String,
    achievements: Vec<Def>,
}

#[derive(Deserialize)]
struct Unlocks {
    game: String,
    #[serde(default)]
    unlocked: BTreeMap<String, u64>,
}

/// Achievement game ids and their names, in library order.
pub const GAMES: [(&str, &str); 4] = [
    ("p2ep", "Persona 2: Eternal Punishment"),
    ("p2is", "Persona 2: Innocent Sin"),
    ("smt4", "Shin Megami Tensei IV"),
    ("smt4a", "Shin Megami Tensei IV: Apocalypse"),
];

/// The achievement game of a library entry, from its serials / title ids.
pub fn game_of(g: &crate::model::Game) -> Option<&'static str> {
    g.serials.iter().find_map(|s| match s.as_str() {
        "SLPS-02100" => Some("p2is"),
        "SLPS-02785" | "SLPS-02786" | "SLUS-01158" | "SLUS-01339" => Some("p2ep"),
        _ => crate::disc::ctr_title(s).map(|t| if t.0.contains("Apocalypse") { "smt4a" } else { "smt4" }),
    })
}

/// `data/achievements` next to the launcher (the release puts every program in one folder).
pub fn defs_dir() -> PathBuf {
    std::env::current_exe().ok().and_then(|p| p.parent().map(|d| d.join("data").join("achievements"))).unwrap_or_default()
}

/// Folders a game may write its `achievements-<game>.json` into. 3DS: every region's `ctr/<title id>/data/user`;
/// Persona 2: the save folder the game is given (`general.save_dir`), else the game's settings folder.
pub fn save_dirs(game: &str, p2_save_dir: &str) -> Vec<PathBuf> {
    if game.starts_with("smt4") {
        let name = GAMES.iter().find(|g| g.0 == game).map_or("", |g| g.1);
        return crate::disc::CTR_TITLES.iter().filter(|t| t.1 == name).map(|t| crate::model::ctr_dir(t.0).join("data").join("user")).collect();
    }
    let d = p2_save_dir.trim().trim_matches('"');
    vec![if d.is_empty() { crate::model::game_settings_json().with_file_name("") } else { PathBuf::from(d) }]
}

#[derive(Clone, Debug, Default)]
pub struct Progress {
    pub game: &'static str,
    pub name: &'static str,
    pub defs: Vec<Def>,
    /// id -> unix seconds, only ids the definitions know.
    pub unlocked: BTreeMap<String, u64>,
    /// Why a file could not be read (shown, never fatal).
    pub problem: Option<String>,
}

impl Progress {
    pub fn done(&self) -> usize {
        self.unlocked.len()
    }

    pub fn total(&self) -> usize {
        self.defs.len()
    }

    /// 0..1.
    pub fn frac(&self) -> f32 {
        if self.defs.is_empty() { 0.0 } else { self.done() as f32 / self.total() as f32 }
    }

    /// Unlocked first (latest first), then locked in definition order, hidden ones last.
    pub fn rows(&self) -> Vec<(&Def, Option<u64>)> {
        let mut r: Vec<_> = self.defs.iter().map(|d| (d, self.unlocked.get(&d.id).copied())).collect();
        r.sort_by_key(|(d, t)| match t {
            Some(t) => (0, u64::MAX - t),
            None => (1 + d.hidden as u8, 0),
        });
        r
    }
}

/// One game's definitions from `defs_dir` and its unlocks from every folder of `saves` (merged, the
/// earliest time kept). Missing files mean no achievements / none unlocked; a broken file is reported.
pub fn load(game: &'static str, defs_dir: &Path, saves: &[PathBuf]) -> Progress {
    let name = GAMES.iter().find(|g| g.0 == game).map_or(game, |g| g.1);
    let mut p = Progress { game, name, ..Default::default() };
    let path = defs_dir.join(format!("{game}.json"));
    match std::fs::read_to_string(&path) {
        Ok(t) => match serde_json::from_str::<Defs>(&t) {
            Ok(d) if d.game == game => p.defs = d.achievements,
            Ok(_) => p.problem = Some(format!("{} is for another game.", path.display())),
            Err(e) => p.problem = Some(format!("{} is damaged, so this game's list cannot be shown ({e}).", path.display())),
        },
        Err(_) => return p, // no achievements for this game (yet)
    }
    for dir in saves {
        let path = dir.join(format!("achievements-{game}.json")); // per game: both Persona 2 share one save folder
        let Ok(t) = std::fs::read_to_string(&path) else { continue };
        match serde_json::from_str::<Unlocks>(&t) {
            Ok(u) if u.game == game => {
                for (id, ts) in u.unlocked.into_iter().filter(|(id, _)| p.defs.iter().any(|d| &d.id == id)) {
                    let e = p.unlocked.entry(id).or_insert(ts);
                    *e = (*e).min(ts);
                }
            }
            Ok(_) => {} // another game's unlocks in a shared folder
            Err(e) => p.problem = Some(format!("{} is damaged, so its unlocks are not shown ({e}).", path.display())),
        }
    }
    p
}

/// The latest unlock time of all games (0 = none).
pub fn newest(all: &[Progress]) -> u64 {
    all.iter().flat_map(|p| p.unlocked.values()).copied().max().unwrap_or(0)
}

/// How many unlocks are newer than `seen` (the header badge).
pub fn new_since(all: &[Progress], seen: u64) -> usize {
    all.iter().flat_map(|p| p.unlocked.values()).filter(|t| **t > seen).count()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixtures() -> PathBuf {
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests").join("fixtures").join("achievements")
    }

    #[test]
    fn parses_and_counts() {
        let f = fixtures();
        let p = load("p2ep", &f, &[f.join("save")]);
        assert_eq!(p.problem, None);
        assert_eq!((p.done(), p.total()), (2, 5));
        assert!((p.frac() - 0.4).abs() < 1e-6);
        assert!(!p.unlocked.contains_key("not_defined")); // unknown ids are ignored
        let order: Vec<&str> = p.rows().iter().map(|r| r.0.id.as_str()).collect();
        assert_eq!(order, ["second_step", "first_step", "long_road", "far_shore", "secret_door"]);
        assert_eq!(p.rows()[0].1, Some(1_766_000_000));
        let all = [p];
        assert_eq!((newest(&all), new_since(&all, 0), new_since(&all, newest(&all))), (1_766_000_000, 2, 0));
        assert_eq!(new_since(&all, newest(&all) - 1), 1);
    }

    #[test]
    fn missing_and_broken_files() {
        let f = fixtures();
        // no definitions: nothing, no problem
        let p = load("smt4a", &f, &[f.join("save")]);
        assert_eq!((p.total(), p.problem.is_none()), (0, true));
        // unlocks of another game in the same folder are skipped
        let p = load("p2is", &f, &[f.join("save")]);
        assert_eq!((p.done(), p.total(), p.problem.is_none()), (0, 1, true));
        // a broken unlock file: definitions still shown, the problem reported
        let p = load("p2ep", &f, &[f.join("broken")]);
        assert_eq!((p.done(), p.total()), (0, 5));
        assert!(p.problem.unwrap().contains("achievements-p2ep.json"));
        // a missing save folder is just "none unlocked"
        let p = load("p2ep", &f, &[f.join("nowhere")]);
        assert_eq!((p.done(), p.problem), (0, None));
    }

    #[test]
    fn merges_regions_keeping_the_earliest() {
        let tmp = std::env::temp_dir().join(format!("prm-ach-{}", std::process::id()));
        let (a, b) = (tmp.join("a"), tmp.join("b"));
        for (d, t) in [(&a, 200), (&b, 100)] {
            std::fs::create_dir_all(d).unwrap();
            std::fs::write(d.join("achievements-p2ep.json"), format!(r#"{{"game":"p2ep","unlocked":{{"first_step":{t}}}}}"#)).unwrap();
        }
        let p = load("p2ep", &fixtures(), &[a, b]);
        assert_eq!(p.unlocked["first_step"], 100);
        let _ = std::fs::remove_dir_all(tmp);
    }

    #[test]
    fn library_entries_map_to_games() {
        let games = crate::model::LauncherConfig::default().games;
        let ids: Vec<_> = games.iter().map(game_of).collect();
        assert_eq!(ids[..3], [Some("p2ep"), Some("p2is"), Some("smt4")]);
        assert!(ids[3..].iter().all(|g| *g == Some("smt4a"))); // IV: Apocalypse once the library lists it
        assert_eq!(save_dirs("smt4a", "").len(), 2); // US and EU title ids
        assert!(save_dirs("smt4", "")[0].ends_with("ctr/00040000000E5C00/data/user"));
        assert_eq!(save_dirs("p2ep", "D:/saves"), [PathBuf::from("D:/saves")]);
    }
}
