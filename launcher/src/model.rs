//! Launcher data model: its own config (launcher.json), the game settings it edits in the game's
//! settings.json (unknown keys preserved), and the command line used to start the game.
//! No UI code here so everything is unit-testable.

use serde::{Deserialize, Serialize};
use serde_json::{Map, Value, json};
use std::collections::BTreeMap;
use std::path::PathBuf;

/// One entry of the library. Data-driven: a future PSP/Nintendo entry only needs a different
/// `exe`/args scheme; for now every game is started by `personarm_sdl <cue>`.
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub struct Game {
    pub name: String,
    /// Disc serials of this game, used to write the per-game `game.<serial>` settings section.
    pub serials: Vec<String>,
    /// Language ("ja" / "en") -> disc image (.cue), chosen by the user.
    #[serde(default)]
    pub discs: BTreeMap<String, String>,
    /// Platform badge shown on the card ("PS1", later "PSP", ...).
    #[serde(default = "default_platform")]
    pub platform: String,
    /// Optional cover image (PNG) picked by the user; empty = drawn title card. Never shipped.
    #[serde(default)]
    pub cover: String,
    /// Executable that runs this game; empty = the launcher's `game_exe` / `personarm_sdl` next to it.
    #[serde(default)]
    pub exe: String,
    /// Extra command-line arguments appended after the disc and the launcher's own ones.
    #[serde(default)]
    pub args: Vec<String>,
}

fn default_platform() -> String { "PS1".into() }

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Status {
    Ready,
    NeedsDisc,
    NotPlayable,
}

/// Platform of the 3DS entries: their program is built on this PC by `personarm_ctr prepare`.
pub const CTR: &str = "3DS";
/// Shin Megami Tensei IV (USA), the one 3DS title that can be prepared (docs/CTR_ROADMAP.md).
pub const SMT4_TITLE: &str = "00040000000E5C00";

/// Executable for `g`: its own `exe` if set and present, else the shared one. A 3DS entry needs `personarm_ctr`.
pub fn game_exe_for(cfg: &LauncherConfig, g: &Game) -> Option<PathBuf> {
    if g.platform == CTR {
        let t = crate::disc::ctr_tool();
        return t.is_file().then_some(t);
    }
    if !g.exe.is_empty() {
        let p = PathBuf::from(&g.exe);
        return p.is_file().then_some(p);
    }
    find_game_exe(cfg)
}

/// State of a path the user typed: shown next to every path field.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum PathState {
    Found,
    Missing,
    NotSet,
}

/// Empty = not set; otherwise it must exist as a file (or a folder when `dir`). Pasted quotes are ignored.
pub fn path_state(p: &str, dir: bool) -> PathState {
    let p = p.trim().trim_matches('"');
    if p.is_empty() {
        return PathState::NotSet;
    }
    let path = std::path::Path::new(p);
    if if dir { path.is_dir() } else { path.is_file() } { PathState::Found } else { PathState::Missing }
}

pub fn status(cfg: &LauncherConfig, g: &Game) -> Status {
    if game_exe_for(cfg, g).is_none() {
        Status::NotPlayable
    } else if g.discs.values().any(|d| path_state(d, false) == PathState::Found) {
        Status::Ready
    } else {
        Status::NeedsDisc
    }
}

#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
#[serde(default)]
pub struct LauncherConfig {
    /// Path to personarm_sdl; empty = look next to the launcher.
    pub game_exe: String,
    /// "software" | "gpu" (CLI only in the game).
    pub renderer: String,
    /// Internal resolution multiplier; 0 = auto (gpu only).
    pub resolution: u32,
    /// Look for a newer release on start (one background request, silent when offline).
    pub check_updates: bool,
    /// Make every launcher transition instant.
    pub reduce_motion: bool,
    pub games: Vec<Game>,
    /// Extra folders the user picked for "Find my discs".
    pub scan_dirs: Vec<String>,
    /// The automatic first-launch disc search already ran.
    pub scanned: bool,
    /// Disc identification by path (valid while size and mtime match): see `disc::identify_cached`.
    pub disc_cache: crate::disc::Cache,
    /// 3DS games: window scale (`--scale`), 0 = the runtime's own setting.
    pub ctr_scale: u32,
}

impl Default for LauncherConfig {
    fn default() -> Self {
        Self {
            game_exe: String::new(),
            renderer: "software".into(),
            resolution: 1,
            check_updates: true,
            reduce_motion: false,
            scan_dirs: Vec::new(),
            scanned: false,
            disc_cache: Default::default(),
            ctr_scale: 0,
            games: vec![Game {
                name: "Persona 2: Eternal Punishment".into(),
                serials: ["SLPS-02785", "SLPS-02786", "SLUS-01158", "SLUS-01339"].map(String::from).to_vec(),
                discs: BTreeMap::new(),
                platform: default_platform(),
                cover: String::new(),
                exe: String::new(),
                args: Vec::new(),
            }, Game {
                name: "Persona 2: Innocent Sin".into(),
                serials: vec!["SLPS-02100".into()],
                discs: BTreeMap::new(),
                platform: default_platform(),
                cover: String::new(),
                exe: String::new(),
                args: Vec::new(),
            }, Game {
                name: "Shin Megami Tensei IV".into(),
                serials: vec![SMT4_TITLE.into()],
                discs: BTreeMap::new(),
                platform: CTR.into(),
                cover: String::new(),
                exe: String::new(),
                args: Vec::new(),
            }],
        }
    }
}

/// Adds the built-in games a saved launcher.json does not list yet (it was written by an older launcher).
fn add_new_games(mut c: LauncherConfig) -> LauncherConfig {
    for d in LauncherConfig::default().games {
        if !c.games.iter().any(|g| g.serials.iter().any(|s| d.serials.contains(s))) {
            c.games.push(d);
        }
    }
    c
}

/// Host actions (`input.hotkeys` = keyboard chord, `input.gamepad_hotkeys` = button held with the hotkey button):
/// action, label, default key, default pad button ("" = none). Same table as `HostActions()` in src/host/settings.cpp.
pub const HOST_ACTIONS: [(&str, &str, &str, &str); 11] = [
    ("save_state", "Save state", "F5", "rightshoulder"),
    ("load_state", "Load state", "F8", "leftshoulder"),
    ("prev_slot", "Previous slot", "F6", "dpleft"),
    ("next_slot", "Next slot", "F7", "dpright"),
    ("fast_forward", "Fast-forward (hold)", "Tab", "righttrigger"),
    ("encounter_rate", "Encounters", "F1", "y"),
    ("battle_speed", "Battle speed", "F2", "x"),
    ("skip_fmv", "Skip movies", "F3", "b"),
    ("text_speed", "Text speed", "F4", "a"),
    ("toggle_fullscreen", "Fullscreen", "Alt+Return", ""),
    ("quit", "Quit (asks first)", "Escape", ""),
];

/// Gamepad buttons offered, SDL names: (name, label).
pub const PAD_BUTTONS: [(&str, &str); 19] = [
    ("a", "Cross (A)"), ("b", "Circle (B)"), ("x", "Square (X)"), ("y", "Triangle (Y)"),
    ("leftshoulder", "L1"), ("rightshoulder", "R1"), ("lefttrigger", "L2"), ("righttrigger", "R2"),
    ("leftstick", "L3"), ("rightstick", "R3"), ("dpup", "D-pad up"), ("dpdown", "D-pad down"),
    ("dpleft", "D-pad left"), ("dpright", "D-pad right"), ("start", "Start"), ("back", "Select / Back"),
    ("guide", "Guide / PS button"), ("touchpad", "Touchpad click"), ("misc1", "Share / Mic"),
];
/// Buttons that make sense as the hotkey button (held, never a trigger on its own).
pub const PAD_MODIFIERS: [&str; 6] = ["guide", "touchpad", "back", "start", "leftstick", "misc1"];

/// The game's own keyboard map (`KeyboardMap()` in src/host/host_logic.cpp): the keys a bare hotkey may not take.
const GAME_KEYS: [&str; 15] = ["Up", "Down", "Left", "Right", "X", "Z", "S", "A", "Return", "Backspace", "Right Shift", "Q", "W", "1", "2"];

pub fn pad_label(name: &str) -> &str {
    PAD_BUTTONS.iter().find(|b| b.0 == name).map_or(name, |b| b.1)
}

/// "Ctrl+Shift+Alt+Key" -> (mods bitset 1 ctrl, 2 shift, 4 alt, 8 gui, key). Modifier prefixes are case-insensitive;
/// what is left is an SDL key name ("Keypad +" keeps its plus). None when no key is left.
pub fn split_chord(text: &str) -> Option<(u8, String)> {
    let (mut mods, mut rest) = (0u8, text);
    while let Some(i) = rest.find('+').filter(|&i| i > 0) {
        mods |= match rest[..i].to_ascii_lowercase().as_str() {
            "ctrl" | "control" => 1,
            "shift" => 2,
            "alt" => 4,
            "gui" | "win" | "cmd" | "meta" | "super" => 8,
            _ => break,
        };
        rest = &rest[i + 1..];
    }
    (!rest.is_empty()).then(|| (mods, rest.to_string()))
}

pub fn join_chord(mods: u8, key: &str) -> String {
    let p = |bit: u8, n: &str| if mods & bit != 0 { format!("{n}+") } else { String::new() };
    format!("{}{}{}{}{key}", p(1, "Ctrl"), p(2, "Shift"), p(4, "Alt"), p(8, "Gui"))
}

/// SDL scancode name for the name egui gives a key (`Key::name`), or None when SDL has no such key.
pub fn sdl_key_name(egui_name: &str) -> Option<String> {
    Some(match egui_name {
        "Enter" => "Return".into(),
        "ArrowUp" => "Up".into(),
        "ArrowDown" => "Down".into(),
        "ArrowLeft" => "Left".into(),
        "ArrowRight" => "Right".into(),
        "Minus" => "-".into(),
        "Plus" | "Equals" => "=".into(),
        "Period" => ".".into(),
        "Comma" => ",".into(),
        "Slash" => "/".into(),
        "Semicolon" => ";".into(),
        "Quote" => "'".into(),
        "OpenBracket" => "[".into(),
        "CloseBracket" => "]".into(),
        n if n.len() == 1 && n.chars().all(|c| c.is_ascii_alphanumeric()) => n.to_ascii_uppercase(),
        n if ["Space", "Backspace", "Delete", "Insert", "Home", "End", "PageUp", "PageDown"].contains(&n) => n.into(),
        n if n.starts_with('F') && n[1..].parse::<u32>().is_ok_and(|k| (1..=12).contains(&k)) => n.into(),
        _ => return None,
    })
}

/// `fps` value for `video.fps_target` "display": present at the monitor's refresh rate, interpolated.
pub const FPS_DISPLAY: u32 = 0;

/// The subset of the game's settings.json the launcher edits.
#[derive(Clone, Debug, PartialEq)]
pub struct GameSettings {
    pub language: String,
    pub fps: u32,
    pub window_mode: String,
    pub widescreen: String,
    /// `video.widescreen_edges`: the void beside a room in widescreen, off | glow.
    pub widescreen_edges: String,
    /// `video.fmv_fill`: movies in a widescreen window, off | zoom | stretch.
    pub fmv_fill: String,
    /// `video.fmv_quality`: movie picture, original | enhanced (display-only decode, docs/MOVIES.md).
    pub fmv_quality: String,
    /// `video.pgxp`: precise 3D vertices (GPU renderer at 2x or more).
    pub pgxp: bool,
    pub volume: u32,
    pub mute: bool,
    pub text_speed: String,
    /// Per game, like `text_speed`: normal | reduced | none.
    pub encounter_rate: String,
    /// 1..3.
    pub battle_speed: u32,
    pub skip_fmv: bool,
    /// Per game: faster CD data reads (movies and music keep the real speed).
    pub fast_loading: bool,
    /// Action -> key chord ("F5", "Ctrl+S"), all of `HOST_ACTIONS`.
    pub hotkeys: BTreeMap<String, String>,
    /// Action -> gamepad button held with `pad_modifier` ("" = unbound), all of `HOST_ACTIONS`.
    pub pad_hotkeys: BTreeMap<String, String>,
    /// The hotkey button (`input.gamepad_hotkeys.modifier`).
    pub pad_modifier: String,
    /// `input.glyphs`: the games' button icons as controller buttons, auto | playstation | xbox | nintendo | off.
    pub glyphs: String,
    /// Keys the game itself uses (`input.keyboard`, read only): a hotkey may not be one of them on its own.
    pub game_keys: Vec<String>,
    pub save_dir: String,
    pub pause_on_focus_loss: bool,
    pub show_status_icons: bool,
    /// Native (recompiled) code: per-game `recomp` key, on unless set to false.
    pub native: bool,
}

impl Default for GameSettings {
    fn default() -> Self {
        Self {
            language: "ja".into(),
            fps: 60,
            window_mode: "windowed".into(),
            widescreen: "off".into(),
            widescreen_edges: "off".into(),
            fmv_fill: "off".into(),
            fmv_quality: "enhanced".into(),
            pgxp: false,
            volume: 100,
            mute: false,
            text_speed: "normal".into(),
            encounter_rate: "normal".into(),
            battle_speed: 1,
            skip_fmv: false,
            fast_loading: false,
            hotkeys: HOST_ACTIONS.iter().map(|h| (h.0.to_string(), h.2.to_string())).collect(),
            pad_hotkeys: HOST_ACTIONS.iter().map(|h| (h.0.to_string(), h.3.to_string())).collect(),
            pad_modifier: "guide".into(),
            glyphs: "auto".into(),
            game_keys: GAME_KEYS.map(String::from).to_vec(),
            save_dir: String::new(),
            pause_on_focus_loss: true,
            show_status_icons: true,
            native: true,
        }
    }
}

fn get<'a>(doc: &'a Value, path: &[&str]) -> Option<&'a Value> {
    path.iter().try_fold(doc, |v, k| v.get(k))
}

/// Set `path` in `doc`, creating (or replacing non-object) parents; sibling keys are untouched.
fn set(doc: &mut Value, path: &[&str], val: Value) {
    let mut cur = doc;
    for k in &path[..path.len() - 1] {
        if !cur.is_object() {
            *cur = Value::Object(Map::new());
        }
        cur = cur.as_object_mut().unwrap().entry(*k).or_insert_with(|| Value::Object(Map::new()));
    }
    if !cur.is_object() {
        *cur = Value::Object(Map::new());
    }
    cur.as_object_mut().unwrap().insert(path[path.len() - 1].into(), val);
}

impl GameSettings {
    /// Read the known keys; anything missing or of the wrong type keeps its default.
    pub fn from_value(doc: &Value, serials: &[String]) -> Self {
        let d = Self::default();
        let s = |p: &[&str], def: &str| get(doc, p).and_then(Value::as_str).unwrap_or(def).to_string();
        let u = |p: &[&str], def: u32| get(doc, p).and_then(Value::as_u64).map_or(def, |n| n as u32);
        let b = |p: &[&str], def: bool| get(doc, p).and_then(Value::as_bool).unwrap_or(def);
        let text_speed = serials
            .iter()
            .find_map(|id| get(doc, &["game", id, "text_speed"]).and_then(Value::as_str))
            .unwrap_or(&d.text_speed)
            .to_string();
        let native = serials.iter().find_map(|id| get(doc, &["game", id, "recomp"]).and_then(Value::as_bool)).unwrap_or(d.native);
        let game = |k: &str| serials.iter().find_map(|id| get(doc, &["game", id, k]));
        let mut hotkeys = d.hotkeys.clone();
        for (action, key) in hotkeys.iter_mut() {
            if let Some(k) = get(doc, &["input", "hotkeys", action]).and_then(Value::as_str).filter(|k| split_chord(k).is_some()) {
                *key = k.to_string();
            }
        }
        let mut pad_hotkeys = d.pad_hotkeys.clone();
        for (action, b) in pad_hotkeys.iter_mut() {
            if let Some(k) = get(doc, &["input", "gamepad_hotkeys", action]).and_then(Value::as_str).filter(|k| k.is_empty() || PAD_BUTTONS.iter().any(|p| p.0 == *k)) {
                *b = k.to_string();
            }
        }
        let pad_modifier = get(doc, &["input", "gamepad_hotkeys", "modifier"]).and_then(Value::as_str).filter(|k| PAD_BUTTONS.iter().any(|p| p.0 == *k)).unwrap_or(&d.pad_modifier).to_string();
        // the game's keys: each action of input.keyboard replaces its default list
        let mut game_keys = d.game_keys.clone();
        if let Some(kb) = get(doc, &["input", "keyboard"]).and_then(Value::as_object) {
            let mut per: BTreeMap<&str, Vec<String>> = BTreeMap::new();
            for (act, names) in kb {
                per.insert(act, names.as_array().map(|l| l.iter().filter_map(|n| n.as_str().map(String::from)).collect()).unwrap_or_default());
            }
            if !per.is_empty() {
                let overridden: Vec<&str> = per.keys().copied().collect();
                let defaults: [(&str, &[&str]); 14] = [("up", &["Up"]), ("down", &["Down"]), ("left", &["Left"]), ("right", &["Right"]), ("cross", &["X"]), ("circle", &["Z"]), ("square", &["S"]), ("triangle", &["A"]), ("start", &["Return"]), ("select", &["Backspace", "Right Shift"]), ("l1", &["Q"]), ("r1", &["W"]), ("l2", &["1"]), ("r2", &["2"])];
                game_keys = defaults.iter().filter(|(a, _)| !overridden.contains(a)).flat_map(|(_, k)| k.iter().map(|k| k.to_string())).chain(per.into_values().flatten()).collect();
            }
        }
        Self {
            encounter_rate: game("encounter_rate").and_then(Value::as_str).unwrap_or(&d.encounter_rate).to_string(),
            battle_speed: game("battle_speed").and_then(Value::as_u64).filter(|n| (1..=3).contains(n)).map_or(d.battle_speed, |n| n as u32),
            skip_fmv: game("skip_fmv").and_then(Value::as_bool).unwrap_or(d.skip_fmv),
            fast_loading: game("fast_loading").and_then(Value::as_bool).unwrap_or(d.fast_loading),
            hotkeys,
            pad_hotkeys,
            pad_modifier,
            glyphs: s(&["input", "glyphs"], &d.glyphs),
            game_keys,
            native,
            language: s(&["general", "language"], &d.language),
            fps: if s(&["video", "fps_target"], "") == "display" { FPS_DISPLAY } else { u(&["video", "fps_target"], d.fps) },
            window_mode: s(&["video", "window_mode"], &d.window_mode),
            widescreen: s(&["video", "widescreen"], &d.widescreen),
            widescreen_edges: s(&["video", "widescreen_edges"], &d.widescreen_edges),
            fmv_fill: s(&["video", "fmv_fill"], &d.fmv_fill),
            fmv_quality: s(&["video", "fmv_quality"], &d.fmv_quality),
            pgxp: b(&["video", "pgxp"], d.pgxp),
            volume: u(&["audio", "master_volume"], d.volume).min(100),
            mute: b(&["audio", "mute"], d.mute),
            text_speed,
            save_dir: s(&["general", "save_dir"], ""),
            pause_on_focus_loss: b(&["general", "pause_on_focus_loss"], d.pause_on_focus_loss),
            show_status_icons: b(&["video", "show_status_icons"], d.show_status_icons),
        }
    }

    /// Write the known keys into `doc`; every other key at every level is preserved.
    /// `resolution` goes to `video.resolution_scale` only when the game file accepts it (1..4).
    pub fn apply(&self, doc: &mut Value, serials: &[String], resolution: u32) {
        if !doc.is_object() {
            *doc = Value::Object(Map::new());
        }
        if doc.get("version").is_none() {
            set(doc, &["version"], json!(1));
        }
        set(doc, &["general", "language"], json!(self.language));
        set(doc, &["general", "save_dir"], json!(self.save_dir));
        set(doc, &["general", "pause_on_focus_loss"], json!(self.pause_on_focus_loss));
        set(doc, &["video", "show_status_icons"], json!(self.show_status_icons));
        set(doc, &["video", "fps_target"], if self.fps == FPS_DISPLAY { json!("display") } else { json!(self.fps) });
        set(doc, &["video", "window_mode"], json!(self.window_mode));
        set(doc, &["video", "widescreen"], json!(self.widescreen));
        set(doc, &["video", "widescreen_edges"], json!(self.widescreen_edges));
        set(doc, &["video", "fmv_fill"], json!(self.fmv_fill));
        set(doc, &["video", "fmv_quality"], json!(self.fmv_quality));
        set(doc, &["video", "pgxp"], json!(self.pgxp));
        if (1..=4).contains(&resolution) {
            set(doc, &["video", "resolution_scale"], json!(resolution));
        }
        set(doc, &["audio", "master_volume"], json!(self.volume));
        set(doc, &["audio", "mute"], json!(self.mute));
        for id in serials {
            set(doc, &["game", id, "text_speed"], json!(self.text_speed));
            set(doc, &["game", id, "recomp"], json!(self.native));
            set(doc, &["game", id, "encounter_rate"], json!(self.encounter_rate));
            set(doc, &["game", id, "battle_speed"], json!(self.battle_speed));
            set(doc, &["game", id, "skip_fmv"], json!(self.skip_fmv));
            set(doc, &["game", id, "fast_loading"], json!(self.fast_loading));
        }
        for (action, key) in &self.hotkeys {
            set(doc, &["input", "hotkeys", action], json!(key));
        }
        for (action, b) in &self.pad_hotkeys {
            set(doc, &["input", "gamepad_hotkeys", action], json!(b));
        }
        set(doc, &["input", "gamepad_hotkeys", "modifier"], json!(self.pad_modifier));
        set(doc, &["input", "glyphs"], json!(self.glyphs));
    }

    /// Bind `action` to a key chord. Refuses a bare key the game uses; a chord already on another action swaps
    /// places with this one's old chord. Err = the reason, nothing changed.
    pub fn bind_key(&mut self, action: &str, chord: &str) -> Result<(), String> {
        let (mods, key) = split_chord(chord).ok_or("not a key")?;
        if mods == 0 && self.game_keys.contains(&key) {
            return Err(format!("{key} is a game button; add Ctrl, Shift or Alt (e.g. Ctrl+{key})"));
        }
        let chord = join_chord(mods, &key);
        let old = self.hotkeys.get(action).cloned().ok_or("unknown action")?;
        if let Some(other) = self.hotkeys.iter().find(|(a, v)| **v == chord && *a != action).map(|(a, _)| a.clone()) {
            self.hotkeys.insert(other, old);
        }
        self.hotkeys.insert(action.into(), chord);
        Ok(())
    }

    /// Bind `action` to a gamepad button ("" = none). Not the hotkey button itself; a button already used by another
    /// action swaps places.
    pub fn bind_pad(&mut self, action: &str, button: &str) -> Result<(), String> {
        let old = self.pad_hotkeys.get(action).cloned().ok_or("unknown action")?;
        if !button.is_empty() && button == self.pad_modifier {
            return Err(format!("{} is the hotkey button", pad_label(button)));
        }
        if !button.is_empty() {
            if let Some(other) = self.pad_hotkeys.iter().find(|(a, v)| v.as_str() == button && *a != action).map(|(a, _)| a.clone()) {
                self.pad_hotkeys.insert(other, old);
            }
        }
        self.pad_hotkeys.insert(action.into(), button.into());
        Ok(())
    }

    /// Choose the hotkey button; refused while an action uses it.
    pub fn set_modifier(&mut self, button: &str) -> Result<(), String> {
        if let Some((a, _)) = self.pad_hotkeys.iter().find(|(_, v)| v.as_str() == button) {
            let label = HOST_ACTIONS.iter().find(|h| h.0 == a).map_or(a.as_str(), |h| h.1);
            return Err(format!("{} is bound to {label}; change that first", pad_label(button)));
        }
        self.pad_modifier = button.into();
        Ok(())
    }

    /// Every hotkey (keyboard, gamepad and the hotkey button) back to its default.
    /// Frame interpolation on: 90/120 fps or the display's rate.
    pub fn interpolates(&self) -> bool {
        self.fps > 60 || self.fps == FPS_DISPLAY
    }

    pub fn reset_hotkeys(&mut self) {
        let d = Self::default();
        (self.hotkeys, self.pad_hotkeys, self.pad_modifier) = (d.hotkeys, d.pad_hotkeys, d.pad_modifier);
    }
}

/// Arguments for `personarm_sdl`. Renderer and scale are CLI-only (the file accepts 1..4 and no renderer).
pub fn build_args(settings: &str, cue: &str, cfg: &LauncherConfig, s: &GameSettings) -> Vec<String> {
    let mut a: Vec<String> = vec![cue.into(), "--settings".into(), settings.into(), "--renderer".into(), cfg.renderer.clone()];
    let gpu = cfg.renderer == "gpu";
    // The host rejects a software internal resolution above 1x with frame interpolation (fps > 60);
    // the GPU renderer interpolates at any scale, so it keeps its resolution at 90/120 fps.
    if gpu || !s.interpolates() {
        let r = match cfg.resolution {
            0 if gpu => "auto".to_string(),
            n => n.clamp(1, if gpu { 9 } else { 4 }).to_string(),
        };
        a.extend(["--resolution-scale".into(), r]);
    }
    a
}

/// Disc for the selected language, if the user set one.
pub fn disc_for<'a>(g: &'a Game, language: &str) -> Option<&'a str> {
    g.discs.get(language).map(|p| p.trim().trim_matches('"')).filter(|p| !p.is_empty())
}

/// Language slots ("ja", "en") the game was released in, from its serials.
pub fn game_slots(g: &Game) -> Vec<&'static str> {
    ["ja", "en"].into_iter().filter(|s| g.serials.iter().any(|x| crate::disc::Region::of(x).slot() == Some(*s))).collect()
}

/// Disc to boot: the selected language's, or, for a game never released in that language
/// (Innocent Sin is Japanese only), the disc of the language it has.
pub fn disc_to_boot<'a>(g: &'a Game, language: &str) -> Option<&'a str> {
    let slots = game_slots(g);
    disc_for(g, language).or_else(|| if slots.contains(&language) { None } else { slots.iter().find_map(|s| disc_for(g, s)) })
}

// ── paths ──

/// Per-user data root, same one the game uses (`%APPDATA%` on Windows).
fn data_root() -> PathBuf {
    let var = |k: &str| std::env::var_os(k).map(PathBuf::from);
    if cfg!(windows) {
        var("APPDATA").unwrap_or_default()
    } else if let Some(x) = var("XDG_DATA_HOME") {
        x
    } else if cfg!(target_os = "macos") {
        var("HOME").unwrap_or_default().join("Library/Application Support")
    } else {
        var("HOME").unwrap_or_default().join(".local/share")
    }
}

pub fn launcher_dir() -> PathBuf { data_root().join("PersonaRM") }
pub fn launcher_json() -> PathBuf { launcher_dir().join("launcher.json") }
pub fn log_dir() -> PathBuf { launcher_dir().join("logs") }
/// Same file as `SDL_GetPrefPath("PersonaRM","PersonaRM")/settings.json`.
pub fn game_settings_json() -> PathBuf { launcher_dir().join("PersonaRM").join("settings.json") }

pub fn exe_name() -> &'static str { if cfg!(windows) { "personarm_sdl.exe" } else { "personarm_sdl" } }

/// `game_exe` if it exists, else `personarm_sdl` next to the launcher.
pub fn find_game_exe(cfg: &LauncherConfig) -> Option<PathBuf> {
    let p = PathBuf::from(&cfg.game_exe);
    if !cfg.game_exe.is_empty() && p.is_file() {
        return Some(p);
    }
    let next = std::env::current_exe().ok()?.parent()?.join(exe_name());
    next.is_file().then_some(next)
}

/// `personarm_native` next to the game executable: prepares the native code for a disc.
pub fn native_tool_for(game_exe: &std::path::Path) -> PathBuf {
    game_exe.with_file_name(if cfg!(windows) { "personarm_native.exe" } else { "personarm_native" })
}

/// One `personarm_native --json` progress line.
#[derive(Debug, PartialEq)]
pub struct NativeLine {
    pub stage: String,
    pub progress: f32,
    pub message: String,
    /// Final line only: whether the native code is ready.
    pub ok: Option<bool>,
}

pub fn parse_native_line(line: &str) -> Option<NativeLine> {
    let v: Value = serde_json::from_str(line.trim()).ok()?;
    let stage = v.get("stage")?.as_str()?.to_string();
    Some(NativeLine {
        progress: v.get("progress").and_then(Value::as_f64).unwrap_or(if stage == "done" { 1.0 } else { 0.0 }) as f32,
        message: v.get("message").and_then(Value::as_str).unwrap_or("").to_string(),
        ok: v.get("ok").and_then(Value::as_bool),
        stage,
    })
}

// ── 3DS: preparation (`personarm_ctr prepare`) and play ──

/// Per title, in the launcher's data dir: `build` (prepare's output) and `data` (saves, `--data`).
pub fn ctr_dir(title: &str) -> PathBuf { launcher_dir().join("ctr").join(title) }

pub fn prepare_args(image: &str, out: &std::path::Path) -> Vec<String> {
    vec!["prepare".into(), image.into(), "--out".into(), out.to_string_lossy().into_owned(), "--low-priority".into()]
}

/// The game program's arguments: the image (it reads the RomFS from it), saves, mute and window scale.
pub fn ctr_game_args(image: &str, data: &std::path::Path, mute: bool, scale: u32) -> Vec<String> {
    let mut a = vec![image.to_string(), "--data".into(), data.to_string_lossy().into_owned()];
    if mute {
        a.push("--mute".into());
    }
    if scale > 0 {
        a.extend(["--scale".into(), scale.to_string()]);
    }
    a
}

/// One line of `personarm_ctr prepare` (src/ctr/prepare.h). The tools' own lines (indented) are None.
#[derive(Debug, PartialEq)]
pub enum PrepLine {
    /// A step starts or is skipped: "Step 4/5: recompiling the game's code".
    Step(String),
    /// Total percent, 0..1.
    Progress(f32),
    Done(String),
    Missing(String),
    Error(String),
}

pub fn parse_prep_line(line: &str) -> Option<PrepLine> {
    let line = line.trim_end();
    let (word, rest) = line.split_once(' ')?;
    Some(match word {
        "step" | "skip" => {
            let (n, what) = rest.split_once(' ')?;
            PrepLine::Step(format!("Step {n}: {what}"))
        }
        "progress" => PrepLine::Progress(rest.split_once("total ")?.1.trim_end_matches('%').parse::<f32>().ok()? / 100.0),
        "done" => PrepLine::Done(rest.into()),
        "missing" => PrepLine::Missing(rest.into()),
        "error:" => PrepLine::Error(rest.into()),
        _ => return None,
    })
}

/// What a missing tool (`missing <key>`) is called for the player.
pub fn tool_label(key: &str) -> &str {
    match key {
        "git" => "Git",
        "rust" => "Rust",
        "rust-gnu" => "Rust's GNU toolchain",
        "gcc" => "a 64-bit GCC (MinGW-w64)",
        k => k,
    }
}

/// Windows: the commands that install a missing tool, run in order when the player clicks Install.
/// rustup only adds the GNU toolchain; the player's default toolchain stays as it is.
pub fn install_commands(key: &str) -> Vec<Vec<&'static str>> {
    let gnu = vec!["rustup", "toolchain", "install", "stable-x86_64-pc-windows-gnu", "--profile", "minimal"];
    match key {
        "git" => vec![vec!["winget", "install", "--id", "Git.Git", "-e"]],
        "rust" => vec![vec!["winget", "install", "--id", "Rustlang.Rustup", "-e"], gnu],
        "rust-gnu" => vec![gnu],
        "gcc" => vec![vec!["winget", "install", "--id", "BrechtSanders.WinLibs.POSIX.UCRT", "-e"]],
        _ => vec![],
    }
}

/// Linux: how to install a missing tool (shown as text; nothing is installed for the player).
pub fn install_hint(key: &str) -> &'static str {
    match key {
        "git" => "git: sudo apt install git (Fedora: sudo dnf install git)",
        "gcc" => "gcc: sudo apt install gcc (Fedora: sudo dnf install gcc)",
        _ => "Rust: install rustup from https://rustup.rs (or your distribution's rustup package)",
    }
}

/// PATH for the tools: the launcher's own, plus where a fresh Rust or Git install puts its programs
/// (a program started before the install does not see the new PATH).
pub fn tool_path() -> std::ffi::OsString {
    let mut dirs: Vec<PathBuf> = std::env::var_os("PATH").map(|p| std::env::split_paths(&p).collect()).unwrap_or_default();
    let var = |k: &str| std::env::var_os(k).map(PathBuf::from);
    let home = var(if cfg!(windows) { "USERPROFILE" } else { "HOME" });
    let extra = [home.map(|h| h.join(".cargo").join("bin")), if cfg!(windows) { var("ProgramFiles").map(|p| p.join("Git").join("cmd")) } else { None }];
    for d in extra.into_iter().flatten() {
        if d.is_dir() && !dirs.contains(&d) {
            dirs.push(d);
        }
    }
    std::env::join_paths(dirs).unwrap_or_default()
}

// ── io ──

/// Hand-edited files (Windows PowerShell, Notepad) often start with a UTF-8 BOM.
pub(crate) fn strip_bom(t: &str) -> &str { t.strip_prefix('\u{feff}').unwrap_or(t) }

pub fn load_launcher()-> LauncherConfig {
    add_new_games(std::fs::read_to_string(launcher_json()).ok().and_then(|t| serde_json::from_str(strip_bom(&t)).ok()).unwrap_or_default())
}

pub(crate) fn write_atomic(path: &std::path::Path, text: &str) -> std::io::Result<()> {
    if let Some(d) = path.parent() {
        std::fs::create_dir_all(d)?;
    }
    let tmp = path.with_extension("json.tmp");
    std::fs::write(&tmp, text)?;
    std::fs::rename(&tmp, path)
}

pub fn save_launcher(c: &LauncherConfig) -> std::io::Result<()> {
    write_atomic(&launcher_json(), &serde_json::to_string_pretty(c).unwrap())
}

/// The game's settings document; missing or malformed file = empty object (never an error).
pub fn load_game_doc() -> Value {
    std::fs::read_to_string(game_settings_json())
        .ok()
        .and_then(|t| serde_json::from_str::<Value>(strip_bom(&t)).ok())
        .filter(Value::is_object)
        .unwrap_or_else(|| json!({}))
}

pub fn save_game_doc(doc: &Value) -> std::io::Result<()> {
    write_atomic(&game_settings_json(), &serde_json::to_string_pretty(doc).unwrap())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn serials() -> Vec<String> { vec!["SLPS-02785".into(), "SLUS-01158".into()] }

    #[test]
    fn native_setting_defaults_on_and_roundtrips() {
        assert!(GameSettings::from_value(&json!({}), &serials()).native);
        let mut s = GameSettings::default();
        s.native = false;
        let mut doc = json!({"game": {"SLPS-02785": {"mods": "x"}}});
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["game"]["SLPS-02785"]["recomp"], json!(false));
        assert_eq!(doc["game"]["SLPS-02785"]["mods"], json!("x"));
        assert!(!GameSettings::from_value(&doc, &serials()).native);
    }

    #[test]
    fn native_progress_lines() {
        let l = parse_native_line(r#"{"stage":"compile","progress":0.5,"message":"Compiling resident"}"#).unwrap();
        assert_eq!((l.stage.as_str(), l.progress, l.message.as_str(), l.ok), ("compile", 0.5, "Compiling resident", None));
        let d = parse_native_line(r#"{"stage":"done","ok":true,"cached":true,"dir":"x"}"#).unwrap();
        assert_eq!((d.progress, d.ok), (1.0, Some(true)));
        let e = parse_native_line(r#"{"stage":"error","ok":false,"message":"no FILEPOS.DAT"}"#).unwrap();
        assert_eq!((e.ok, e.message.as_str()), (Some(false), "no FILEPOS.DAT"));
        assert!(parse_native_line("garbage").is_none());
        assert_eq!(native_tool_for(std::path::Path::new("a/personarm_sdl.exe")).parent(), Some(std::path::Path::new("a")));
    }

    #[test]
    fn apply_preserves_unknown_keys() {
        let mut doc = json!({
            "version": 1,
            "launcher": {"x": 1},
            "video": {"window_scale": 5, "future_key": "keep", "fps_target": 30},
            "input": {"keyboard": {"cross": ["X"]}},
            "game": {"SLPS-02785": {"memcard1": "a.mcd", "text_speed": "fast"}, "OTHER": {"a": 1}}
        });
        let s = GameSettings { fps: 120, language: "en".into(), text_speed: "instant".into(), mute: true, volume: 40, pgxp: true, ..Default::default() };
        s.apply(&mut doc, &serials(), 3);
        assert_eq!(doc["video"]["pgxp"], true);
        assert!(GameSettings::from_value(&doc, &serials()).pgxp);
        assert_eq!(doc["launcher"]["x"], 1);
        assert_eq!(doc["video"]["window_scale"], 5);
        assert_eq!(doc["video"]["future_key"], "keep");
        assert_eq!(doc["input"]["keyboard"]["cross"][0], "X");
        assert_eq!(doc["game"]["SLPS-02785"]["memcard1"], "a.mcd");
        assert_eq!(doc["game"]["OTHER"]["a"], 1);
        assert_eq!(doc["video"]["fps_target"], 120);
        GameSettings { fps: FPS_DISPLAY, ..s.clone() }.apply(&mut doc, &serials(), 3);
        assert_eq!(doc["video"]["fps_target"], "display");
        assert_eq!(GameSettings::from_value(&doc, &serials()).fps, FPS_DISPLAY);
        assert_eq!(doc["video"]["resolution_scale"], 3);
        assert_eq!(doc["general"]["language"], "en");
        assert_eq!(doc["audio"]["master_volume"], 40);
        assert_eq!(doc["audio"]["mute"], true);
        assert_eq!(doc["game"]["SLPS-02785"]["text_speed"], "instant");
        assert_eq!(doc["game"]["SLUS-01158"]["text_speed"], "instant");
    }

    #[test]
    fn gameplay_options_and_hotkeys_roundtrip() {
        let mut doc = json!({
            "input": {"hotkeys": {"skip_fmv": "F9", "future": "X"}},
            "game": {"SLPS-02785": {"note": "keep", "encounter_rate": "reduced", "battle_speed": 3, "skip_fmv": true, "fast_loading": true}}
        });
        let mut s = GameSettings::from_value(&doc, &serials());
        assert_eq!((s.encounter_rate.as_str(), s.battle_speed, s.skip_fmv, s.fast_loading), ("reduced", 3, true, true));
        assert_eq!(s.hotkeys["skip_fmv"], "F9");
        assert_eq!(s.hotkeys["text_speed"], "F4");
        s.encounter_rate = "none".into();
        s.battle_speed = 2;
        s.hotkeys.insert("battle_speed".into(), "G".into());
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["game"]["SLPS-02785"]["note"], "keep");
        assert_eq!(doc["game"]["SLPS-02785"]["encounter_rate"], "none");
        assert_eq!(doc["game"]["SLUS-01158"]["battle_speed"], 2);
        assert_eq!(doc["game"]["SLUS-01158"]["skip_fmv"], true);
        assert_eq!(doc["game"]["SLUS-01158"]["fast_loading"], true);
        assert_eq!(doc["input"]["hotkeys"]["battle_speed"], "G");
        assert_eq!(doc["input"]["hotkeys"]["future"], "X");
        assert_eq!(GameSettings::from_value(&doc, &serials()), s);
        // a bad value falls back to the default
        let bad = json!({"game": {"SLPS-02785": {"battle_speed": 9, "encounter_rate": 4}}});
        assert_eq!(GameSettings::from_value(&bad, &serials()).battle_speed, 1);
        assert_eq!(GameSettings::from_value(&bad, &serials()).encounter_rate, "normal");
    }

    #[test]
    fn hotkey_bindings_conflicts_and_roundtrip() {
        let mut s = GameSettings::default();
        assert_eq!(s.hotkeys.len(), 11);
        assert_eq!((s.hotkeys["save_state"].as_str(), s.pad_hotkeys["save_state"].as_str(), s.pad_modifier.as_str()), ("F5", "rightshoulder", "guide"));
        // chords
        assert_eq!(split_chord("Ctrl+Shift+S"), Some((3, "S".into())));
        assert_eq!(split_chord("Keypad +"), Some((0, "Keypad +".into())));
        assert_eq!(split_chord("Ctrl+"), None);
        assert_eq!(join_chord(5, "Return"), "Ctrl+Alt+Return");
        // a bare game key is refused, with a modifier it is fine (the host holds the key back from the game)
        assert!(s.bind_key("save_state", "Z").is_err());
        assert_eq!(s.hotkeys["save_state"], "F5");
        assert!(s.bind_key("save_state", "Ctrl+Z").is_ok());
        assert_eq!(s.hotkeys["save_state"], "Ctrl+Z");
        // an already used chord swaps
        assert!(s.bind_key("load_state", "F1").is_ok());
        assert_eq!((s.hotkeys["load_state"].as_str(), s.hotkeys["encounter_rate"].as_str()), ("F1", "F8"));
        // pad: the hotkey button is refused, a used button swaps, "" unbinds
        assert!(s.bind_pad("quit", "guide").is_err());
        assert!(s.bind_pad("quit", "rightshoulder").is_ok());
        assert_eq!((s.pad_hotkeys["quit"].as_str(), s.pad_hotkeys["save_state"].as_str()), ("rightshoulder", ""));
        assert!(s.bind_pad("quit", "").is_ok());
        // the hotkey button cannot be one an action uses
        assert!(s.set_modifier("a").is_err() && s.pad_modifier == "guide");
        assert!(s.set_modifier("touchpad").is_ok() && s.bind_pad("quit", "touchpad").is_err());
        // write + read back, unknown keys kept
        let mut doc = json!({"input": {"gamepad_hotkeys": {"future": "x"}, "keyboard": {"cross": ["K"]}}});
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["input"]["gamepad_hotkeys"]["modifier"], "touchpad");
        assert_eq!(doc["input"]["gamepad_hotkeys"]["quit"], "");
        assert_eq!(doc["input"]["gamepad_hotkeys"]["future"], "x");
        assert_eq!(doc["input"]["hotkeys"]["save_state"], "Ctrl+Z");
        let back = GameSettings::from_value(&doc, &serials());
        assert_eq!((back.hotkeys.clone(), back.pad_hotkeys.clone(), back.pad_modifier.clone()), (s.hotkeys.clone(), s.pad_hotkeys.clone(), "touchpad".to_string()));
        // the game's keys follow input.keyboard: cross is K now (X free), the other actions keep their defaults
        assert!(back.game_keys.contains(&"K".to_string()) && !back.game_keys.contains(&"X".to_string()) && back.game_keys.contains(&"Z".to_string()));
        let mut back = back;
        assert!(back.bind_key("quit", "X").is_ok());
        // bad values in the file fall back to the defaults
        let bad = json!({"input": {"hotkeys": {"quit": "Ctrl+"}, "gamepad_hotkeys": {"modifier": "nope", "quit": "nope"}}});
        let b = GameSettings::from_value(&bad, &serials());
        assert_eq!((b.hotkeys["quit"].as_str(), b.pad_modifier.as_str(), b.pad_hotkeys["quit"].as_str()), ("Escape", "guide", ""));
        // reset
        s.reset_hotkeys();
        assert_eq!((s.hotkeys, s.pad_hotkeys, s.pad_modifier), (GameSettings::default().hotkeys, GameSettings::default().pad_hotkeys, "guide".to_string()));
    }

    #[test]
    fn egui_key_names_map_to_sdl() {
        for (e, sdl) in [("F1", "F1"), ("Enter", "Return"), ("a", "A"), ("A", "A"), ("5", "5"), ("ArrowLeft", "Left"), ("Space", "Space")] {
            assert_eq!(sdl_key_name(e).as_deref(), Some(sdl), "{e}");
        }
        assert_eq!(sdl_key_name("F13"), None);
        assert_eq!(sdl_key_name("Copy"), None);
    }

    #[test]
    fn apply_to_empty_or_garbage_and_roundtrip() {
        for mut doc in [json!({}), json!(null), json!([1]), json!({"video": 7})] {
            let s = GameSettings { widescreen: "21:9".into(), widescreen_edges: "glow".into(), fmv_fill: "zoom".into(), fmv_quality: "original".into(), glyphs: "xbox".into(), window_mode: "borderless".into(), ..Default::default() };
            s.apply(&mut doc, &serials(), 0);
            assert_eq!(doc["version"], 1);
            assert!(doc["video"].get("resolution_scale").is_none(), "auto/>4 is CLI-only");
            assert_eq!(GameSettings::from_value(&doc, &serials()), s);
        }
    }

    #[test]
    fn fmv_quality_setting() {
        assert_eq!(GameSettings::from_value(&json!({}), &serials()).fmv_quality, "enhanced");
        let mut doc = json!({"video": {"fmv_quality": "original", "fmv_fill": "zoom"}});
        let mut s = GameSettings::from_value(&doc, &serials());
        assert_eq!(s.fmv_quality, "original");
        s.fmv_quality = "enhanced".into();
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["video"]["fmv_quality"], "enhanced");
        assert_eq!(doc["video"]["fmv_fill"], "zoom");
    }

    #[test]
    fn glyphs_setting() {
        assert_eq!(GameSettings::from_value(&json!({}), &serials()).glyphs, "auto");
        let mut doc = json!({"input": {"glyphs": "nintendo", "keyboard": {"cross": ["X"]}}});
        let mut s = GameSettings::from_value(&doc, &serials());
        assert_eq!(s.glyphs, "nintendo");
        s.glyphs = "off".into();
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["input"]["glyphs"], "off");
        assert_eq!(doc["input"]["keyboard"]["cross"][0], "X");
    }

    #[test]
    fn high_resolution_not_written_to_file() {
        let mut doc = json!({"video": {"resolution_scale": 2}});
        GameSettings::default().apply(&mut doc, &serials(), 9);
        assert_eq!(doc["video"]["resolution_scale"], 2);
    }

    #[test]
    fn args() {
        let mut c = LauncherConfig { renderer: "gpu".into(), resolution: 0, ..Default::default() };
        let s = GameSettings::default();
        assert_eq!(build_args("S.json", "d.cue", &c, &s), ["d.cue", "--settings", "S.json", "--renderer", "gpu", "--resolution-scale", "auto"]);
        c.resolution = 9;
        assert_eq!(build_args("S", "d", &c, &s)[6], "9");
        c.renderer = "software".into();
        assert_eq!(build_args("S", "d", &c, &s)[6], "4"); // software caps at 4x
        c.resolution = 0;
        assert_eq!(build_args("S", "d", &c, &s)[6], "1");
        let fast = GameSettings { fps: 120, ..Default::default() };
        assert_eq!(build_args("S", "d", &c, &fast), ["d", "--settings", "S", "--renderer", "software"]);
        c.renderer = "gpu".into();
        c.resolution = 4;
        assert_eq!(build_args("S", "d", &c, &fast)[6], "4"); // GPU keeps its scale at 120 fps
        c.renderer = "software".into();
        let display = GameSettings { fps: FPS_DISPLAY, ..Default::default() };
        assert_eq!(build_args("S", "d", &c, &display), ["d", "--settings", "S", "--renderer", "software"]);
    }

    #[test]
    fn old_launcher_json_still_loads() {
        let old = r#"{"game_exe":"x.exe","renderer":"gpu","resolution":2,"check_updates":false,
            "games":[{"name":"P2","serials":["SLPS-02785"],"discs":{"ja":"a.cue"}}]}"#;
        let c: LauncherConfig = serde_json::from_str(old).unwrap();
        let g = &c.games[0];
        assert_eq!((g.platform.as_str(), g.cover.as_str(), g.exe.as_str()), ("PS1", "", ""));
        assert!(g.args.is_empty());
        assert_eq!(disc_for(g, "ja"), Some("a.cue"));
        assert_eq!(c.renderer, "gpu");
    }

    #[test]
    fn status_values() {
        let mut c = LauncherConfig::default();
        let mut g = c.games.remove(0);
        g.exe = "does/not/exist".into();
        assert_eq!(status(&c, &g), Status::NotPlayable);
        g.exe = std::env::current_exe().unwrap().to_string_lossy().into_owned();
        assert_eq!(status(&c, &g), Status::NeedsDisc);
        g.discs.insert("ja".into(), "missing.cue".into());
        assert_eq!(status(&c, &g), Status::NeedsDisc); // a path that does not exist is not a disc
        g.discs.insert("ja".into(), g.exe.clone());
        assert_eq!(status(&c, &g), Status::Ready);
    }

    #[test]
    fn path_states() {
        let exe = std::env::current_exe().unwrap();
        let (f, d) = (exe.to_string_lossy().into_owned(), exe.parent().unwrap().to_string_lossy().into_owned());
        assert_eq!(path_state("", false), PathState::NotSet);
        assert_eq!(path_state("  ", true), PathState::NotSet);
        assert_eq!(path_state(&f, false), PathState::Found);
        assert_eq!(path_state(&format!("\"{f}\""), false), PathState::Found); // "Copy as path" quotes
        assert_eq!(path_state(&d, false), PathState::Missing); // a folder is not a file
        assert_eq!(path_state(&d, true), PathState::Found);
        assert_eq!(path_state("no/such/file.cue", false), PathState::Missing);
    }

    #[test]
    fn disc_lookup() {
        let mut g = LauncherConfig::default().games.remove(0);
        g.discs.insert("ja".into(), "a.cue".into());
        g.discs.insert("en".into(), String::new());
        assert_eq!(disc_for(&g, "ja"), Some("a.cue"));
        assert_eq!(disc_for(&g, "en"), None);
        g.discs.insert("en".into(), "\"b.cue\"".into());
        assert_eq!(disc_for(&g, "en"), Some("b.cue"));
        // EP has both languages: no fallback to the other disc
        g.discs.remove("en");
        assert_eq!((game_slots(&g), disc_to_boot(&g, "en")), (vec!["ja", "en"], None));
        // Innocent Sin is Japanese only: it boots its Japanese disc whatever the language
        let mut is = LauncherConfig::default().games.remove(1);
        assert_eq!((is.name.as_str(), game_slots(&is)), ("Persona 2: Innocent Sin", vec!["ja"]));
        is.discs.insert("ja".into(), "is.chd".into());
        assert_eq!((disc_to_boot(&is, "en"), disc_to_boot(&is, "ja")), (Some("is.chd"), Some("is.chd")));
    }

    #[test]
    fn older_config_gets_new_games() {
        let old: LauncherConfig = serde_json::from_str(r#"{"games":[{"name":"P2","serials":["SLPS-02785"],"discs":{"ja":"a.cue"}}]}"#).unwrap();
        let c = add_new_games(old);
        assert_eq!(c.games.iter().map(|g| g.name.as_str()).collect::<Vec<_>>(), ["P2", "Persona 2: Innocent Sin", "Shin Megami Tensei IV"]);
        assert_eq!(add_new_games(c.clone()), c);
    }

    #[test]
    fn smt4_entry_boots_its_usa_image() {
        let mut g = LauncherConfig::default().games.remove(2);
        assert_eq!((g.platform.as_str(), game_slots(&g)), (CTR, vec!["en"]));
        g.discs.insert("en".into(), "smt4.3ds".into());
        assert_eq!((disc_to_boot(&g, "ja"), disc_to_boot(&g, "en")), (Some("smt4.3ds"), Some("smt4.3ds")));
    }

    #[test]
    fn prepare_lines() {
        assert_eq!(parse_prep_line("step 4/5 recompiling the game's code (20 to 30 minutes)"), Some(PrepLine::Step("Step 4/5: recompiling the game's code (20 to 30 minutes)".into())));
        assert_eq!(parse_prep_line("skip 3/5 building the recompiler: already built"), Some(PrepLine::Step("Step 3/5: building the recompiler: already built".into())));
        assert_eq!(parse_prep_line("progress 4/5 50% total 45%"), Some(PrepLine::Progress(0.45)));
        assert_eq!(parse_prep_line("done D:/x/target/release/smt4.exe\r"), Some(PrepLine::Done("D:/x/target/release/smt4.exe".into())));
        assert_eq!(parse_prep_line("missing rust-gnu"), Some(PrepLine::Missing("rust-gnu".into())));
        assert_eq!(parse_prep_line("error: not enough free space"), Some(PrepLine::Error("not enough free space".into())));
        assert_eq!(parse_prep_line("    Compiling zakuro v0.1.0"), None); // a tool's own line
        assert_eq!(parse_prep_line("progress garbage"), None);
        assert_eq!(parse_prep_line(""), None);
    }

    #[test]
    fn ctr_commands() {
        let a = ctr_game_args("g.3ds", std::path::Path::new("D"), true, 3);
        assert_eq!(a, ["g.3ds", "--data", "D", "--mute", "--scale", "3"]);
        assert_eq!(ctr_game_args("g.3ds", std::path::Path::new("D"), false, 0), ["g.3ds", "--data", "D"]);
        assert_eq!(prepare_args("g.3ds", std::path::Path::new("O")), ["prepare", "g.3ds", "--out", "O", "--low-priority"]);
        // every key prepare prints has a label and an install command; rustup never sets a default toolchain
        for k in ["git", "rust", "rust-gnu", "gcc"] {
            assert_ne!(tool_label(k), k);
            let cmds = install_commands(k);
            assert!(!cmds.is_empty() && cmds.iter().all(|c| !c.contains(&"default")), "{k}");
        }
        assert_eq!(install_commands("rust").last().unwrap()[..4], ["rustup", "toolchain", "install", "stable-x86_64-pc-windows-gnu"]);
        assert!(install_commands("other").is_empty());
    }
}
