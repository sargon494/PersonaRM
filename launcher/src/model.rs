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

/// Platform of the 3DS entries: see `play_ctr`.
pub const CTR: &str = "3DS";
/// Shin Megami Tensei IV (USA), the one 3DS title with the enhancements (docs/CTR_ROADMAP.md).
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
    /// Backups of saves and settings kept per game (`backup`), made before each game starts; 0 = none.
    pub backup_keep: u32,
    pub games: Vec<Game>,
    /// Extra folders the user picked for "Find my discs".
    pub scan_dirs: Vec<String>,
    /// The automatic first-launch disc search already ran.
    pub scanned: bool,
    /// Disc identification by path (valid while size and mtime match): see `disc::identify_cached`.
    pub disc_cache: crate::disc::Cache,
    /// 3DS games: window scale (`--scale`), 0 = the runtime's own setting.
    pub ctr_scale: u32,
    /// The latest unlock time (unix seconds) the achievements page has shown: newer ones badge its button.
    pub ach_seen: u64,
    /// 3DS games: screens and enhancements, written to the runtime's files before each PLAY (`ctr_apply`).
    pub ctr: CtrOptions,
}

/// What the launcher manages of a 3DS game: a few keys of the runtime's settings.toml, and the enhancements
/// (games/smt4/overrides, for Native; games/smt4/engine for Classic) as cheats that are on. Everything else in those files is the player's.
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
#[serde(default)]
pub struct CtrOptions {
    /// "classic" (the shipped game program) or "native" (our own runtime, `personarm_ctr run`). Saves are shared.
    pub engine: String,
    /// "auto" (with widescreen "single", on Classic "top_only"; else "stacked"), or the runtime's value: "stacked",
    /// "side_by_side", "large_top", "single" (Native only: the bottom screen over a corner of the top one), "top_only".
    pub layout: String,
    /// Single's bottom screen: "small", "medium" or "large", and its corner of the window ("bottom_right", "top_left"...).
    pub overlay_size: String,
    pub overlay_corner: String,
    /// How many times the console's resolution the 3D is drawn at, 1-8.
    pub resolution: u32,
    /// "off" | "16:9" | "21:9": the game draws a wider 3D view and the top screen is shown that wide.
    pub widescreen: String,
    /// Multipliers (1 = off, 2, 3, 5): EXP of the hero and the demons from battles; Macca gained.
    pub exp: u32,
    pub macca: u32,
    /// Every demon negotiation goes the player's way.
    pub easy_recruit: bool,
    /// Draw the HD texture pack in `ctr_textures_dir` (settings.toml's `texture_packs`, both engines).
    pub hd_textures: bool,
    /// Developer: Native writes each texture it draws to `<data>/dump/textures` (settings.toml's `dump_textures`).
    pub dump_textures: bool,
    /// How Native's GPU renderer enlarges the movies (settings.toml's `movie_filter`): "sharp", "smooth" or "off".
    pub movie_filter: String,
    /// settings.toml's `achievements`, every 3DS game: "on", "quiet" (tracked, no pop-up) or "off".
    pub achievements: String,
    /// The controls, both engines: input of `CTR_INPUTS` -> keyboard code ("KeyW") / controller button ("South");
    /// also Native's window inputs, `CTR_HOST_INPUTS`.
    pub keys: BTreeMap<String, String>,
    pub pad: BTreeMap<String, String>,
    /// Native: held fast-forward's speed, 2-16 times the console's (settings.toml's [native] fast_forward_max).
    pub ff_max: u32,
    /// Native, SMT IV: the free camera on the right stick and the mouse, its sensitivities in % (25-300) and up/down
    /// swapped (settings.toml's [native] free_camera, camera_stick, camera_mouse, camera_invert_y).
    pub free_camera: bool,
    pub camera_stick: u32,
    pub camera_mouse: u32,
    pub camera_invert_y: bool,
    /// Native: the game's own state file on a new map, every 5 minutes and on quit (settings.toml's [native] autosave).
    pub autosave: bool,
}

impl Default for CtrOptions {
    fn default() -> Self {
        let keys = ctr_all().filter(|i| !i.2.is_empty()).map(|i| (i.0.to_string(), i.2.to_string())).collect();
        let pad = ctr_all().filter(|i| !i.3.is_empty()).map(|i| (i.0.to_string(), i.3.to_string())).collect();
        Self { engine: "classic".into(), layout: "auto".into(), overlay_size: "medium".into(), overlay_corner: "bottom_right".into(), resolution: 3, widescreen: "off".into(), exp: 1, macca: 1, easy_recruit: false, hd_textures: true, dump_textures: false, movie_filter: "sharp".into(), achievements: "on".into(), keys, pad, ff_max: 4, free_camera: true, camera_stick: 100, camera_mouse: 100, camera_invert_y: false, autosave: true }
    }
}

/// The 3DS inputs the player binds: name in the runtime's settings.toml [keys] / [pad] (the names both engines read),
/// label, default key, default controller button ("" = none: the circle pad is the left stick). Same table as
/// `kCtrInputs` in src/ctr/settings.cpp.
pub const CTR_INPUTS: [(&str, &str, &str, &str); 16] = [
    ("a", "A", "KeyL", "South"), ("b", "B", "KeyK", "East"), ("x", "X", "KeyI", "West"), ("y", "Y", "KeyJ", "North"),
    ("l", "L", "KeyQ", "LeftTrigger"), ("r", "R", "KeyE", "RightTrigger"),
    ("start", "Start", "Enter", "Start"), ("select", "Select", "Backspace", "Select"),
    ("up", "D-pad up", "ArrowUp", "DPadUp"), ("down", "D-pad down", "ArrowDown", "DPadDown"),
    ("left", "D-pad left", "ArrowLeft", "DPadLeft"), ("right", "D-pad right", "ArrowRight", "DPadRight"),
    ("circle_up", "Circle pad up", "KeyW", ""), ("circle_down", "Circle pad down", "KeyS", ""),
    ("circle_left", "Circle pad left", "KeyA", ""), ("circle_right", "Circle pad right", "KeyD", ""),
];

/// Native's window inputs, as `CTR_INPUTS` ("" = none): settings.toml's [native] table, which Classic does not read.
pub const CTR_HOST_INPUTS: [(&str, &str, &str, &str); 4] = [
    ("fast_forward", "Fast-forward (hold)", "Tab", "RightTrigger2"),
    ("touch", "Touch at the cursor", "", "RightThumb"),
    ("cursor", "Right stick moves the cursor (hold)", "", "LeftTrigger2"),
    ("overlay", "Bottom screen on / off (Single)", "KeyT", "LeftThumb"),
];

/// The console's inputs, then Native's window ones.
pub fn ctr_all() -> impl Iterator<Item = &'static (&'static str, &'static str, &'static str, &'static str)> {
    CTR_INPUTS.iter().chain(CTR_HOST_INPUTS.iter())
}

/// Keys the games' windows keep: Esc the menu, F9 / F10 the screens, F11 fullscreen; F1 pause, F5 / F8 states (Classic).
pub const CTR_RESERVED_KEYS: [&str; 7] = ["Escape", "F1", "F5", "F8", "F9", "F10", "F11"];

/// Controller buttons a 3DS input can take, by place as settings.toml names them: (name, label). Not Guide: it opens the menu.
pub const CTR_PAD_BUTTONS: [(&str, &str); 16] = [
    ("South", "A / Cross (bottom)"), ("East", "B / Circle (right)"), ("West", "X / Square (left)"), ("North", "Y / Triangle (top)"),
    ("LeftTrigger", "LB / L1"), ("RightTrigger", "RB / R1"), ("LeftTrigger2", "LT / L2"), ("RightTrigger2", "RT / R2"),
    ("LeftThumb", "L3 (left stick click)"), ("RightThumb", "R3 (right stick click)"), ("Start", "Start / Menu"), ("Select", "Back / View / Select"),
    ("DPadUp", "D-pad up"), ("DPadDown", "D-pad down"), ("DPadLeft", "D-pad left"), ("DPadRight", "D-pad right"),
];

/// The keyboard code (as settings.toml names keys, "KeyW") of the name egui gives a key (`Key::name`); None for
/// keys the runtimes do not take.
pub fn ctr_key_code(egui_name: &str) -> Option<String> {
    Some(match egui_name {
        n if n.len() == 1 && n.chars().all(|c| c.is_ascii_uppercase()) => format!("Key{n}"),
        n if n.len() == 1 && n.chars().all(|c| c.is_ascii_digit()) => format!("Digit{n}"),
        "Up" | "Down" | "Left" | "Right" => format!("Arrow{egui_name}"),
        "Equals" | "Plus" => "Equal".into(),
        "OpenBracket" => "BracketLeft".into(),
        "CloseBracket" => "BracketRight".into(),
        "Backtick" => "Backquote".into(),
        n if ctr_key_label(n).is_some() => n.into(),
        _ => return None,
    })
}

/// How a keyboard code shows ("KeyW" -> "W", "ArrowUp" -> "Up"); None when it is not one the runtimes take.
pub fn ctr_key_label(code: &str) -> Option<String> {
    const NAMED: [(&str, &str); 25] = [
        ("Enter", "Enter"), ("Space", "Space"), ("Backspace", "Backspace"), ("Tab", "Tab"), ("Insert", "Insert"),
        ("Delete", "Delete"), ("Home", "Home"), ("End", "End"), ("PageUp", "Page Up"), ("PageDown", "Page Down"),
        ("Minus", "-"), ("Equal", "="), ("Comma", ","), ("Period", "."), ("Slash", "/"), ("Backslash", "\\"),
        ("Semicolon", ";"), ("Quote", "'"), ("Backquote", "`"), ("BracketLeft", "["), ("BracketRight", "]"),
        ("ShiftLeft", "Shift"), ("ControlLeft", "Ctrl"), ("AltLeft", "Alt"), ("Escape", "Esc"),
    ];
    let one = |rest: Option<&str>, ok: fn(char) -> bool| rest.filter(|r| r.len() == 1 && r.chars().all(ok)).map(String::from);
    one(code.strip_prefix("Key"), |c| c.is_ascii_uppercase())
        .or_else(|| one(code.strip_prefix("Digit"), |c| c.is_ascii_digit()))
        .or_else(|| code.strip_prefix("Arrow").filter(|d| ["Up", "Down", "Left", "Right"].contains(d)).map(String::from))
        .or_else(|| code.strip_prefix('F').and_then(|n| n.parse::<u32>().ok()).filter(|n| (1..=24).contains(n) && code[1..] == n.to_string()).map(|_| code.to_string()))
        .or_else(|| NAMED.iter().find(|n| n.0 == code).map(|n| n.1.to_string()))
}

impl CtrOptions {
    /// An input's key or button, its default when the saved one is missing or not one the runtimes take.
    pub fn key(&self, input: &str) -> String {
        let d = ctr_all().find(|i| i.0 == input).map_or("", |i| i.2);
        self.keys.get(input).filter(|k| ctr_key_label(k).is_some()).map_or(d, |k| k.as_str()).to_string()
    }
    pub fn button(&self, input: &str) -> String {
        let d = ctr_all().find(|i| i.0 == input).map_or("", |i| i.3);
        self.pad.get(input).filter(|b| !d.is_empty() && CTR_PAD_BUTTONS.iter().any(|p| p.0 == b.as_str())).map_or(d, |b| b.as_str()).to_string()
    }

    /// Bind a 3DS input to a key. Refuses the keys the game windows keep; a key another input has swaps places
    /// with this one's old key, so no key is ever on two inputs. Err = the reason, nothing changed.
    pub fn bind_ctr_key(&mut self, input: &str, code: &str) -> Result<(), String> {
        let label = ctr_key_label(code).ok_or("not a key the games take")?;
        if CTR_RESERVED_KEYS.contains(&code) {
            return Err(format!("{label} is kept by the game window (menu, screens, fullscreen)"));
        }
        let old = self.key(input);
        if !ctr_all().any(|i| i.0 == input && !i.2.is_empty()) {
            return Err("unknown input".into());
        }
        if let Some(other) = ctr_all().find(|i| i.0 != input && self.key(i.0) == code) {
            self.keys.insert(other.0.into(), old);
        }
        self.keys.insert(input.into(), code.into());
        Ok(())
    }

    /// Bind a 3DS input to a controller button; one another input has swaps places, as with keys.
    pub fn bind_ctr_pad(&mut self, input: &str, button: &str) -> Result<(), String> {
        if !CTR_PAD_BUTTONS.iter().any(|p| p.0 == button) {
            return Err(format!("{button} opens the menu or is not a button"));
        }
        if !ctr_all().any(|i| i.0 == input && !i.3.is_empty()) {
            return Err("that input is on the left stick".into());
        }
        let old = self.button(input);
        if let Some(other) = ctr_all().find(|i| i.0 != input && !i.3.is_empty() && self.button(i.0) == button) {
            self.pad.insert(other.0.into(), old);
        }
        self.pad.insert(input.into(), button.into());
        Ok(())
    }

    /// Inputs that share a key or a button (a hand-edited launcher.json): (input, input).
    pub fn ctr_conflicts(&self) -> Vec<(&'static str, &'static str)> {
        let mut out = Vec::new();
        let all: Vec<_> = ctr_all().collect();
        for (n, a) in all.iter().enumerate() {
            for b in &all[n + 1..] {
                if (!a.2.is_empty() && self.key(a.0) == self.key(b.0)) || (!a.3.is_empty() && !b.3.is_empty() && self.button(a.0) == self.button(b.0)) {
                    out.push((a.0, b.0));
                }
            }
        }
        out
    }

    pub fn reset_controls(&mut self) {
        let d = Self::default();
        (self.keys, self.pad) = (d.keys, d.pad);
    }
}

impl Default for LauncherConfig {
    fn default() -> Self {
        Self {
            game_exe: String::new(),
            renderer: "software".into(),
            resolution: 1,
            check_updates: true,
            reduce_motion: false,
            backup_keep: 5,
            scan_dirs: Vec::new(),
            scanned: false,
            disc_cache: Default::default(),
            ctr_scale: 0,
            ach_seen: 0,
            ctr: CtrOptions::default(),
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
                serials: vec![SMT4_TITLE.into(), "0004000000088A00".into()],
                discs: BTreeMap::new(),
                platform: CTR.into(),
                cover: String::new(),
                exe: String::new(),
                args: Vec::new(),
            }, Game {
                name: "Shin Megami Tensei IV: Apocalypse".into(),
                serials: vec!["000400000019A200".into(), "00040000001A6B00".into()],
                discs: BTreeMap::new(),
                platform: CTR.into(),
                cover: String::new(),
                exe: String::new(),
                args: Vec::new(),
            }],
        }
    }
}

/// Adds the built-in games, and the serials of a built-in game, a saved launcher.json does not list yet (it was
/// written by an older launcher).
fn add_new_games(mut c: LauncherConfig) -> LauncherConfig {
    for d in LauncherConfig::default().games {
        match c.games.iter_mut().find(|g| g.serials.iter().any(|s| d.serials.contains(s))) {
            Some(g) => {
                let new: Vec<_> = d.serials.iter().filter(|s| !g.serials.contains(s)).cloned().collect();
                g.serials.extend(new);
            }
            None => c.games.push(d),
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
    ("quit", "Menu (Quit is there)", "Escape", ""),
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
    /// `video.pgxp`: precise 3D vertices (2x or more).
    pub pgxp: bool,
    /// `video.texture_filter`: 3D textures at 2x or more, off | smooth | smooth_mip.
    pub texture_filter: String,
    /// `video.true_color`: 24-bit colour without dithering (GPU renderer, 2x or more).
    pub true_color: bool,
    /// `video.vsync`: one picture per refresh, no tearing; with frame interpolation it paces to the monitor.
    pub vsync: bool,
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
    /// `input.vibration`: controller vibration strength, percent; 0 = off.
    pub vibration: u32,
    /// Keys the game itself uses (`input.keyboard`, read only): a hotkey may not be one of them on its own.
    pub game_keys: Vec<String>,
    pub save_dir: String,
    pub pause_on_focus_loss: bool,
    /// `general.autosave`: the game's own state file on a new map and on quit (docs/SETTINGS.md).
    pub autosave: bool,
    pub show_status_icons: bool,
    /// `general.achievements`: "on", "quiet" (tracked, no pop-up) or "off" (docs/ACHIEVEMENTS.md).
    pub achievements: String,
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
            texture_filter: "off".into(),
            true_color: false,
            vsync: true,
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
            vibration: 50,
            game_keys: GAME_KEYS.map(String::from).to_vec(),
            save_dir: String::new(),
            pause_on_focus_loss: true,
            autosave: true,
            show_status_icons: true,
            achievements: "on".into(),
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
            vibration: u(&["input", "vibration"], d.vibration).min(100),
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
            texture_filter: s(&["video", "texture_filter"], &d.texture_filter),
            true_color: b(&["video", "true_color"], d.true_color),
            vsync: b(&["video", "vsync"], d.vsync),
            volume: u(&["audio", "master_volume"], d.volume).min(100),
            mute: b(&["audio", "mute"], d.mute),
            text_speed,
            save_dir: s(&["general", "save_dir"], ""),
            pause_on_focus_loss: b(&["general", "pause_on_focus_loss"], d.pause_on_focus_loss),
            autosave: b(&["general", "autosave"], d.autosave),
            show_status_icons: b(&["video", "show_status_icons"], d.show_status_icons),
            achievements: s(&["general", "achievements"], &d.achievements),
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
        set(doc, &["general", "achievements"], json!(self.achievements));
        set(doc, &["general", "autosave"], json!(self.autosave));
        set(doc, &["video", "show_status_icons"], json!(self.show_status_icons));
        set(doc, &["video", "fps_target"], if self.fps == FPS_DISPLAY { json!("display") } else { json!(self.fps) });
        set(doc, &["video", "window_mode"], json!(self.window_mode));
        set(doc, &["video", "widescreen"], json!(self.widescreen));
        set(doc, &["video", "widescreen_edges"], json!(self.widescreen_edges));
        set(doc, &["video", "fmv_fill"], json!(self.fmv_fill));
        set(doc, &["video", "fmv_quality"], json!(self.fmv_quality));
        set(doc, &["video", "pgxp"], json!(self.pgxp));
        set(doc, &["video", "texture_filter"], json!(self.texture_filter));
        set(doc, &["video", "true_color"], json!(self.true_color));
        set(doc, &["video", "vsync"], json!(self.vsync));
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
        set(doc, &["input", "vibration"], json!(self.vibration));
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

/// Language slots ("ja", "en") the game was released in, from its serials. A 3DS game has one image, whatever its
/// release, in "en" (disc::slot_of).
pub fn game_slots(g: &Game) -> Vec<&'static str> {
    if g.platform == CTR {
        return vec!["en"];
    }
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
    let next = std::env::current_exe().ok().and_then(|p| Some(p.parent()?.join(exe_name()))).filter(|p| p.is_file());
    pick_game_exe(&cfg.game_exe, next)
}

/// Whether `game_exe` came with a launcher: not the player's choice, earlier versions stored the one they found.
fn in_an_install(game_exe: &str) -> bool {
    let launchers: &[&str] = if cfg!(windows) { &["PersonaRM.exe", "launcher.exe"] } else { &["PersonaRM", "launcher"] };
    launchers.iter().any(|l| std::path::Path::new(game_exe).with_file_name(l).is_file())
}

/// An older copy's program never wins over `next`, the one that came with this launcher.
fn pick_game_exe(stored: &str, next: Option<PathBuf>) -> Option<PathBuf> {
    let p = Some(PathBuf::from(stored)).filter(|p| p.is_file());
    if in_an_install(stored) { next.or(p) } else { p.or(next) }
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

/// Per title, in the launcher's data dir: `native` (prepare's output: the game's code as a library) and `data`
/// (saves, `--data`). `build` was the output of earlier versions (1.8 GB): PLAY deletes it.
pub fn ctr_dir(title: &str) -> PathBuf { launcher_dir().join("ctr").join(title) }

/// The title a 3DS entry plays: its image's, as the launcher identified it (when one of the entry's), else its first.
/// Each title has its own `ctr_dir`: its own prepared code and saves.
pub fn ctr_image_title(g: &Game, cache: &crate::disc::Cache) -> String {
    let id = disc_for(g, "en").and_then(|p| cache.get(p)).and_then(|c| c.result.as_ref().ok()).map(|d| d.serial.clone());
    id.filter(|s| g.serials.contains(s)).unwrap_or_else(|| g.serials[0].clone())
}

/// Deletes `<title dir>/build`, what earlier versions prepared there (git, Rust and gcc output, 1.8 GB), now
/// unused. What it did, for the log; None when there was nothing.
pub fn remove_old_build(title_dir: &std::path::Path) -> Option<String> {
    let old = title_dir.join("build");
    old.is_dir().then(|| match std::fs::remove_dir_all(&old) {
        Ok(()) => format!("removed {}: the earlier preparation (1.8 GB) is not needed any more", old.display()),
        Err(e) => format!("could not remove {}: {e}; it is not needed any more, delete it by hand", old.display()),
    })
}

/// A preparation finished on this PC before (`<title dir>/native/smt4.dll`, `.so` on Linux). PLAY still checks it is
/// current (image, recompiler, enhancements) and redoes it when not; this only tells the player what to expect.
pub fn ctr_prepared(title_dir: &std::path::Path) -> bool {
    title_dir.join("native").join(if cfg!(windows) { "smt4.dll" } else { "smt4.so" }).is_file()
}

/// The card's muted line when the game still needs something from the player (else its playtime is shown).
pub fn setup_note(g: &Game, st: Status, prepared: bool) -> Option<&'static str> {
    match (st, g.platform == CTR) {
        (Status::NeedsDisc, true) => Some("Needs your .3ds cartridge image"),
        (Status::NeedsDisc, false) => Some("Needs your disc image"),
        (Status::Ready, true) if !prepared => Some("First PLAY prepares it (about 15 s)"),
        _ => None,
    }
}

pub fn prepare_args(image: &str, out: &std::path::Path) -> Vec<String> {
    vec!["prepare".into(), image.into(), "--out".into(), out.to_string_lossy().into_owned(), "--low-priority".into()]
}

/// Classic's arguments: the image (the game program compiles its code as it starts), saves, mute and window scale.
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

/// Our own runtime's arguments (docs/CTR_IO.md): the same image and `--data` as `ctr_game_args`, so saves
/// carry over between the engines.
pub fn ctr_native_args(image: &str, library: &str, data: &std::path::Path, mute: bool, scale: u32) -> Vec<String> {
    let mut a = vec!["run".into(), image.to_string(), "--native".into(), library.into(), "--data".into(), data.to_string_lossy().into_owned(), "--window".into()];
    if mute {
        a.push("--mute".into());
    }
    if scale > 0 {
        a.extend(["--scale".into(), scale.to_string()]);
    }
    a
}

/// The runtime's settings.toml keys the launcher manages, as TOML values.
pub fn ctr_settings(o: &CtrOptions) -> Vec<(&'static str, String)> {
    let layout = match o.layout.as_str() {
        "auto" if o.widescreen != "off" => if o.engine == "native" { "single" } else { "top_only" }, // Classic has no "single"
        "auto" => "stacked",
        "single" if o.engine != "native" => "large_top", // the nearest that shows the bottom screen
        l => l,
    };
    let shape = match o.widescreen.as_str() {
        "16:9" => "wide16x9",
        "21:9" => "wide21x9",
        _ => "console",
    };
    vec![
        ("layout", format!("\"{layout}\"")),
        ("top_shape", format!("\"{shape}\"")),
        ("resolution", o.resolution.clamp(1, 8).to_string()),
        ("texture_packs", o.hd_textures.to_string()),
        ("dump_textures", o.dump_textures.to_string()),
        ("movie_filter", format!("\"{}\"", o.movie_filter)),
        ("achievements", format!("\"{}\"", o.achievements)),
    ]
}

/// The HD texture pack folder both engines read: `<game folder>/data/mods/<title>/textures`.
pub fn ctr_textures_dir(game_dir: &std::path::Path, title: &str) -> PathBuf {
    game_dir.join("data").join("mods").join(title).join("textures")
}

/// What is in a texture pack folder: its name (pack.json's "name", else its "description"), how many PNG textures
/// (normal maps not counted) and their bytes, subfolders included.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct PackInfo {
    pub name: Option<String>,
    pub textures: usize,
    pub bytes: u64,
}

pub fn pack_info(dir: &std::path::Path) -> PackInfo {
    let mut info = PackInfo::default();
    let mut todo = vec![dir.to_path_buf()];
    while let Some(d) = todo.pop() {
        for e in std::fs::read_dir(&d).into_iter().flatten().flatten() {
            let (path, meta) = (e.path(), e.metadata());
            let name = e.file_name().to_string_lossy().to_lowercase();
            if meta.as_ref().is_ok_and(|m| m.is_dir()) {
                todo.push(path);
            } else if name.ends_with(".png") && name.matches('.').count() == 1 {
                info.textures += 1;
                info.bytes += meta.map_or(0, |m| m.len());
            }
        }
    }
    let json = std::fs::read_to_string(dir.join("pack.json")).ok().and_then(|t| serde_json::from_str::<Value>(strip_bom(&t)).ok());
    let text = |k: &str| json.as_ref().and_then(|j| j[k].as_str()).map(str::trim).filter(|t| !t.is_empty()).map(String::from);
    info.name = text("name").or_else(|| text("description"));
    info
}

/// The controls as settings.toml's [keys] and [pad] lines (TOML strings); the rest of those tables is the runtime's.
pub fn ctr_controls(o: &CtrOptions) -> (Vec<(&'static str, String)>, Vec<(&'static str, String)>) {
    let keys = CTR_INPUTS.iter().map(|i| (i.0, format!("\"{}\"", o.key(i.0)))).collect();
    let pad = CTR_INPUTS.iter().filter(|i| !i.3.is_empty()).map(|i| (i.0, format!("\"{}\"", o.button(i.0)))).collect();
    (keys, pad)
}

/// Native's window inputs, fast-forward speed and free camera, settings.toml's [native] lines.
pub fn ctr_native(o: &CtrOptions) -> Vec<(&'static str, String)> {
    vec![
        ("fast_forward_max", o.ff_max.clamp(2, 16).to_string()),
        ("fast_forward_key", format!("\"{}\"", o.key("fast_forward"))),
        ("fast_forward_pad", format!("\"{}\"", o.button("fast_forward"))),
        ("touch_pad", format!("\"{}\"", o.button("touch"))),
        ("cursor_pad", format!("\"{}\"", o.button("cursor"))),
        ("overlay_key", format!("\"{}\"", o.key("overlay"))),
        ("overlay_pad", format!("\"{}\"", o.button("overlay"))),
        ("overlay_size", format!("\"{}\"", o.overlay_size)),
        ("overlay_corner", format!("\"{}\"", o.overlay_corner)),
        ("free_camera", o.free_camera.to_string()),
        ("camera_stick", o.camera_stick.clamp(25, 300).to_string()),
        ("camera_mouse", o.camera_mouse.clamp(25, 300).to_string()),
        ("camera_invert_y", o.camera_invert_y.to_string()),
        ("autosave", o.autosave.to_string()),
    ]
}

/// Sets top-level `key = value` lines of a TOML text, keeping every other line as it is: a key is replaced
/// where it is, else added before the first [table] (top-level keys must come before it).
pub fn toml_set(text: &str, kv: &[(&str, String)]) -> String {
    toml_set_in(text, "", kv)
}

/// The same within `[table]` ("" = the top level), the table added at the end when the text has none.
pub fn toml_set_in(text: &str, table: &str, kv: &[(&str, String)]) -> String {
    let mut lines: Vec<String> = strip_bom(text).lines().map(String::from).collect();
    let header = format!("[{table}]");
    if !table.is_empty() && !lines.iter().any(|l| l.trim() == header) {
        if lines.last().is_some_and(|l| !l.trim().is_empty()) {
            lines.push(String::new());
        }
        lines.push(header.clone());
    }
    for (k, v) in kv {
        let start = if table.is_empty() { 0 } else { lines.iter().position(|l| l.trim() == header).map_or(0, |i| i + 1) };
        let end = lines[start..].iter().position(|l| l.trim_start().starts_with('[')).map_or(lines.len(), |i| start + i);
        let is_key = |l: &String| l.trim_start().strip_prefix(k).is_some_and(|r| r.trim_start().starts_with('='));
        let line = format!("{k} = {v}");
        match lines[start..end].iter().position(is_key) {
            Some(i) => lines[start + i] = line,
            None => {
                let at = (start..end).rev().find(|&i| !lines[i].trim().is_empty()).map_or(start, |i| i + 1); // before the blank lines
                lines.insert(at, line)
            }
        }
    }
    lines.join("\n") + "\n"
}

/// Every cheat name the SMT IV enhancements use, and the ones `o` turns on with their code.
pub fn smt4_cheats(o: &CtrOptions) -> (Vec<String>, Vec<(String, String)>) {
    let mut all = Vec::new();
    let mut on = Vec::new();
    let mut add = |name: String, code: String, is_on: bool| {
        if is_on {
            on.push((name.clone(), code));
        }
        all.push(name);
    };
    add("Widescreen 16:9".into(), "204EFF04 00000001".into(), o.widescreen == "16:9");
    add("Widescreen 21:9".into(), "204EFF04 00000002".into(), o.widescreen == "21:9");
    for n in [2, 3, 5] {
        add(format!("Macca x{n}"), format!("204EFF00 {n:08X}"), o.macca == n);
        add(format!("Hero EXP x{n}"), format!("204EFF01 {n:08X}"), o.exp == n);
        add(format!("Demon EXP x{n}"), format!("204EFF03 {n:08X}"), o.exp == n);
    }
    add("Easy Recruit".into(), "204EFF05 00000001".into(), o.easy_recruit);
    (all, on)
}

/// A cheat file (`[name]` blocks, the runtime's format) without the blocks named in `managed`, then the
/// cheats in `on`, turned on. The player's own cheats are kept as they are.
pub fn cheats_merge(text: &str, managed: &[String], on: &[(String, String)]) -> String {
    let mut out = String::new();
    let mut keep = true;
    for l in strip_bom(text).lines() {
        let t = l.trim();
        if t.len() >= 2 && t.starts_with('[') && t.ends_with(']') {
            keep = !managed.iter().any(|m| *m == t[1..t.len() - 1]);
        }
        if keep {
            out += l;
            out += "\n";
        }
    }
    if !out.is_empty() && !out.ends_with("\n\n") {
        out += "\n";
    }
    for (name, code) in on {
        out += &format!("[{name}]\n*citra_enabled\n*Set by the PersonaRM launcher at each PLAY.\n{code}\n\n");
    }
    out
}

/// Before a 3DS game starts: its settings.toml (`<home>/zakuro`, see run_watcher) and its cheat file
/// (`<home>/data/cheats/<title>.txt`) get what the launcher manages.
pub fn ctr_apply(home: &std::path::Path, o: &CtrOptions) -> std::io::Result<()> {
    let settings = home.join("zakuro").join("settings.toml");
    std::fs::create_dir_all(home.join("zakuro"))?;
    let text = toml_set(&std::fs::read_to_string(&settings).unwrap_or_default(), &ctr_settings(o));
    let (keys, pad) = ctr_controls(o);
    std::fs::write(&settings, toml_set_in(&toml_set_in(&toml_set_in(&text, "keys", &keys), "pad", &pad), "native", &ctr_native(o)))?;
    let title = home.file_name().unwrap_or_default().to_string_lossy();
    if title != SMT4_TITLE {
        return Ok(());
    }
    let cheats = home.join("data").join("cheats").join(format!("{title}.txt"));
    let old = std::fs::read_to_string(&cheats).unwrap_or_default();
    let (all, on) = smt4_cheats(o);
    let new = cheats_merge(&old, &all, &on);
    if new != old && !(old.is_empty() && on.is_empty()) {
        std::fs::create_dir_all(cheats.parent().unwrap_or(home))?;
        std::fs::write(&cheats, new)?;
    }
    Ok(())
}

/// After a 3DS game: what its in-game menu (either engine's) changed in settings.toml and the cheat file, back into
/// the launcher's options, so the next PLAY (`ctr_apply`) writes those rather than the old ones. True if any changed.
pub fn ctr_read_back(home: &std::path::Path, o: &mut CtrOptions, scale: &mut u32) -> bool {
    let (old, old_scale) = (o.clone(), *scale);
    let text = std::fs::read_to_string(home.join("zakuro").join("settings.toml")).unwrap_or_default();
    let mut table = String::new();
    let mut top = BTreeMap::new();
    for line in strip_bom(&text).lines() {
        let t = line.trim();
        if t.starts_with('[') {
            table = t.trim_start_matches('[').split(']').next().unwrap_or("").trim().to_string();
            continue;
        }
        let Some((k, v)) = t.split_once('=') else { continue };
        let (k, v) = (k.trim(), v.trim());
        let v = match v.strip_prefix('"') {
            Some(r) => r.split('"').next().unwrap_or("").to_string(),
            None => v.split('#').next().unwrap_or("").trim().to_string(),
        };
        match table.as_str() {
            "" => {
                top.insert(k.to_string(), v);
            }
            "keys" if o.keys.contains_key(k) && !v.is_empty() => {
                o.keys.insert(k.into(), v);
            }
            "pad" if o.pad.contains_key(k) && !v.is_empty() => {
                o.pad.insert(k.into(), v);
            }
            "native" => match (k, v.parse::<u32>()) {
                ("free_camera", _) => o.free_camera = v != "false",
                ("camera_stick", Ok(n)) => o.camera_stick = n.clamp(25, 300),
                ("camera_mouse", Ok(n)) => o.camera_mouse = n.clamp(25, 300),
                ("overlay_size", _) if ["small", "medium", "large"].contains(&v.as_str()) => o.overlay_size = v,
                ("overlay_corner", _) if ["bottom_right", "bottom_left", "top_right", "top_left"].contains(&v.as_str()) => o.overlay_corner = v,
                ("camera_invert_y", _) => o.camera_invert_y = v == "true",
                ("autosave", _) => o.autosave = v != "false",
                _ => {}
            },
            _ => {}
        }
    }
    if let Some(shape) = top.get("top_shape") {
        o.widescreen = match shape.as_str() { "wide16x9" => "16:9", "wide21x9" => "21:9", _ => "off" }.into();
    }
    // a layout "auto" already gives stays "auto"
    if let Some(l) = top.get("layout").filter(|l| ctr_settings(o)[0].1 != format!("\"{l}\"")) {
        o.layout = l.clone();
    }
    if let Some(a) = top.get("achievements").filter(|a| ["on", "quiet", "off"].contains(&a.as_str())) {
        o.achievements = a.clone();
    }
    if let Some(n) = top.get("scale").and_then(|n| n.parse::<u32>().ok()).filter(|n| (1..=8).contains(n)) {
        *scale = n;
    }
    let title = home.file_name().unwrap_or_default().to_string_lossy();
    if let Some(cheats) = std::fs::read_to_string(home.join("data").join("cheats").join(format!("{title}.txt"))).ok().filter(|_| title == SMT4_TITLE) {
        let (mut name, mut exp, mut macca, mut recruit) = (String::new(), 1, 1, false);
        for l in strip_bom(&cheats).lines().map(str::trim) {
            if l.len() >= 2 && l.starts_with('[') && l.ends_with(']') {
                name = l[1..l.len() - 1].to_string();
            } else if l == "*citra_enabled" {
                let times = |prefix: &str| name.strip_prefix(prefix).and_then(|n| n.parse::<u32>().ok());
                if let Some(n) = times("Hero EXP x") {
                    exp = n;
                } else if let Some(n) = times("Macca x") {
                    macca = n;
                } else if name == "Easy Recruit" {
                    recruit = true;
                }
            }
        }
        (o.exp, o.macca, o.easy_recruit) = (exp, macca, recruit);
    }
    *o != old || *scale != old_scale
}

/// "Report a problem" for a 3DS game: the files that say what happened, as (name in the zip, path). Logs and
/// settings only: never saves, states, the image or anything built from it.
pub fn ctr_report_files(home: &std::path::Path, logs: &std::path::Path) -> Vec<(String, PathBuf)> {
    let title = home.file_name().unwrap_or_default().to_string_lossy().into_owned();
    [
        ("game.log", home.join("data").join("zakuro.log")),
        ("game.previous.log", home.join("data").join("zakuro.previous.log")),
        ("game-output.log", logs.join("personarm_sdl.log")),
        ("prepare.log", logs.join("prepare.log")),
        ("settings.toml", home.join("zakuro").join("settings.toml")),
        ("cheats.txt", home.join("data").join("cheats").join(format!("{title}.txt"))),
    ]
    .into_iter()
    .filter(|(_, p)| p.is_file())
    .map(|(n, p)| (n.to_string(), p))
    .collect()
}

/// Writes the report zip: `about.txt` (launcher version, system, the options) and `ctr_report_files`.
pub fn ctr_report(zip_path: &std::path::Path, home: &std::path::Path, logs: &std::path::Path, o: &CtrOptions) -> Result<(), String> {
    use std::io::Write;
    let e = |x: &dyn std::fmt::Display| x.to_string();
    let mut w = zip::ZipWriter::new(std::fs::File::create(zip_path).map_err(|x| e(&x))?);
    let opt = zip::write::SimpleFileOptions::default();
    let about = format!(
        "PersonaRM launcher {}\n{} {}\ntitle {}\noptions {o:?}\n",
        env!("CARGO_PKG_VERSION"),
        std::env::consts::OS,
        std::env::consts::ARCH,
        home.file_name().unwrap_or_default().to_string_lossy()
    );
    w.start_file("about.txt", opt).map_err(|x| e(&x))?;
    w.write_all(about.as_bytes()).map_err(|x| e(&x))?;
    for (name, p) in ctr_report_files(home, logs) {
        w.start_file(name, opt).map_err(|x| e(&x))?;
        w.write_all(&std::fs::read(&p).map_err(|x| e(&x))?).map_err(|x| e(&x))?;
    }
    w.finish().map_err(|x| e(&x))?;
    Ok(())
}

/// One line of `personarm_ctr prepare` (src/ctr/prepare.h). The tools' own lines (indented) are None.
#[derive(Debug, PartialEq)]
pub enum PrepLine {
    /// A step starts or is skipped: "Step 3/3: compiling the game's code".
    Step(String),
    /// Total percent, 0..1.
    Progress(f32),
    /// The library of the game's code.
    Done(String),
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
        "error:" => PrepLine::Error(rest.into()),
        _ => return None,
    })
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
        assert_eq!(doc["video"]["vsync"], true); // on unless the file says otherwise
        let mut off = doc.clone();
        off["video"]["vsync"] = json!(false);
        assert!(!GameSettings::from_value(&off, &serials()).vsync);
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
    fn texture_filter_and_true_color_settings() {
        let d = GameSettings::from_value(&json!({}), &serials());
        assert_eq!(d.texture_filter, "off");
        assert!(!d.true_color);
        let mut doc = json!({"video": {"texture_filter": "smooth", "keep": 1}});
        let mut s = GameSettings::from_value(&doc, &serials());
        assert_eq!(s.texture_filter, "smooth");
        s.texture_filter = "smooth_mip".into();
        s.true_color = true;
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["video"]["texture_filter"], "smooth_mip");
        assert_eq!(doc["video"]["true_color"], true);
        assert_eq!(doc["video"]["keep"], 1);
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
        assert_eq!(s.vibration, 50);
        s.vibration = 0;
        s.apply(&mut doc, &serials(), 0);
        assert_eq!(doc["input"]["glyphs"], "off");
        assert_eq!(doc["input"]["vibration"], 0);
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
        assert_eq!(c.games.iter().map(|g| g.name.as_str()).collect::<Vec<_>>(), ["P2", "Persona 2: Innocent Sin", "Shin Megami Tensei IV", "Shin Megami Tensei IV: Apocalypse"]);
        assert_eq!(add_new_games(c.clone()), c);
        // an SMT IV entry saved with the US title only gets the Japanese one
        let old: LauncherConfig = serde_json::from_str(r#"{"games":[{"name":"SMT","serials":["00040000000E5C00"],"platform":"3DS"}]}"#).unwrap();
        let new = add_new_games(old);
        assert_eq!(new.games[0].serials, [SMT4_TITLE, "0004000000088A00"]);
        assert_eq!(game_slots(&new.games[0]), ["en"]); // one image field, also with a Japanese release
    }

    #[test]
    fn smt4_entry_boots_its_usa_image() {
        let mut g = LauncherConfig::default().games.remove(2);
        assert_eq!(g.platform.as_str(), CTR);
        g.discs.insert("en".into(), "smt4.3ds".into());
        assert_eq!(disc_to_boot(&g, "en"), Some("smt4.3ds")); // PLAY boots the one image field
        // its title (own folder: code and saves) is the image's, once identified, when it is one of the entry's
        let mut cache = crate::disc::Cache::new();
        assert_eq!(ctr_image_title(&g, &cache), SMT4_TITLE);
        let found = |s: &str| crate::disc::Cached { stamp: String::new(), result: Ok(crate::disc::Disc { serial: s.into(), problem: None }) };
        cache.insert("smt4.3ds".into(), found("0004000000088A00"));
        assert_eq!(ctr_image_title(&g, &cache), "0004000000088A00");
        cache.insert("smt4.3ds".into(), found("000400000019A200"));
        assert_eq!(ctr_image_title(&g, &cache), SMT4_TITLE);
    }

    #[test]
    fn prepare_lines() {
        assert_eq!(parse_prep_line("step 3/3 compiling the game's code"), Some(PrepLine::Step("Step 3/3: compiling the game's code".into())));
        assert_eq!(parse_prep_line("skip 2/3 writing the game's code: already done"), Some(PrepLine::Step("Step 2/3: writing the game's code: already done".into())));
        assert_eq!(parse_prep_line("progress 3/3 50% total 78%"), Some(PrepLine::Progress(0.78)));
        assert_eq!(parse_prep_line("done D:/x/native/smt4.dll\r"), Some(PrepLine::Done("D:/x/native/smt4.dll".into())));
        assert_eq!(parse_prep_line("missing rust-gnu"), None); // the tools check of older versions: nothing to install now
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
        let n = ctr_native_args("g.3ds", "L.dll", std::path::Path::new("D"), true, 3);
        assert_eq!(n, ["run", "g.3ds", "--native", "L.dll", "--data", "D", "--window", "--mute", "--scale", "3"]);
        assert_eq!(ctr_native_args("g.3ds", "L.dll", std::path::Path::new("D"), false, 0), ["run", "g.3ds", "--native", "L.dll", "--data", "D", "--window"]);
    }

    #[test]
    fn ctr_engine_defaults_classic_and_roundtrips() {
        let old: LauncherConfig = serde_json::from_str(r#"{"ctr":{"layout":"stacked"}}"#).unwrap();
        assert_eq!((old.ctr.engine.as_str(), old.ctr.layout.as_str()), ("classic", "stacked"));
        let mut c = LauncherConfig::default();
        c.ctr.engine = "native".into();
        let back: LauncherConfig = serde_json::from_str(&serde_json::to_string(&c).unwrap()).unwrap();
        assert_eq!(back.ctr, c.ctr);
    }

    #[test]
    fn old_build_folder_goes() {
        let t = std::env::temp_dir().join(format!("prm_old_build_{}", std::process::id()));
        std::fs::create_dir_all(t.join("build").join("target")).unwrap();
        std::fs::create_dir_all(t.join("data")).unwrap();
        std::fs::write(t.join("build").join("target").join("smt4.exe"), "x").unwrap();
        assert!(remove_old_build(&t).unwrap().starts_with("removed "));
        assert!(!t.join("build").exists() && t.join("data").is_dir()); // only that folder: saves stay
        assert_eq!(remove_old_build(&t), None);
        std::fs::remove_dir_all(&t).unwrap();
    }

    #[test]
    fn ctr_settings_follow_widescreen() {
        let mut o = CtrOptions::default();
        assert_eq!(ctr_settings(&o)[..3], [("layout", "\"stacked\"".to_string()), ("top_shape", "\"console\"".into()), ("resolution", "3".into())]);
        assert_eq!(ctr_settings(&o)[3..], [("texture_packs", "true".to_string()), ("dump_textures", "false".into()), ("movie_filter", "\"sharp\"".into()), ("achievements", "\"on\"".into())]);
        o.widescreen = "16:9".into();
        assert_eq!(ctr_settings(&o)[..2], [("layout", "\"top_only\"".to_string()), ("top_shape", "\"wide16x9\"".into())]);
        o.layout = "side_by_side".into();
        o.resolution = 20;
        assert_eq!(ctr_settings(&o)[0].1, "\"side_by_side\"");
        assert_eq!(ctr_settings(&o)[2].1, "8");
        // Single is Native's: Classic gets the bottom screen beside the top one, and from Auto the top screen alone
        for (layout, classic) in [("single", "\"large_top\""), ("auto", "\"top_only\"")] {
            o.layout = layout.into();
            o.engine = "classic".into();
            assert_eq!(ctr_settings(&o)[0].1, classic);
            o.engine = "native".into();
            assert_eq!(ctr_settings(&o)[0].1, "\"single\"");
        }
    }

    #[test]
    fn hd_textures_round_trip() {
        // older launcher.json without the keys: packs on, dumping off; both survive a save and load
        let old: LauncherConfig = serde_json::from_str(r#"{"ctr":{"layout":"stacked"}}"#).unwrap();
        assert!(old.ctr.hd_textures && !old.ctr.dump_textures);
        let mut c = LauncherConfig::default();
        c.ctr.hd_textures = false;
        c.ctr.dump_textures = true;
        let back: LauncherConfig = serde_json::from_str(&serde_json::to_string(&c).unwrap()).unwrap();
        assert!(!back.ctr.hd_textures && back.ctr.dump_textures);
        // into the runtime's settings.toml, and the folder and pack read back
        let text = toml_set("texture_packs = true\nrenderer = \"Vulkan\"\n", &ctr_settings(&back.ctr));
        assert!(text.contains("texture_packs = false\n") && text.contains("dump_textures = true\n") && text.contains("renderer = \"Vulkan\"\n"));
        let home = std::env::temp_dir().join(format!("prm_hd_{}", std::process::id()));
        let dir = ctr_textures_dir(&home, SMT4_TITLE);
        assert!(dir.ends_with("data/mods/00040000000E5C00/textures"));
        assert_eq!(pack_info(&dir), PackInfo::default()); // no folder yet
        std::fs::create_dir_all(dir.join("sub")).unwrap();
        std::fs::write(dir.join("pack.json"), r#"{"description": " Sharper demons ", "options": {}}"#).unwrap();
        std::fs::write(dir.join("tex1_8x8_00_0_mip0.png"), [0u8; 10]).unwrap();
        std::fs::write(dir.join("sub").join("tex1_8x8_01_0_mip0.PNG"), [0u8; 5]).unwrap();
        std::fs::write(dir.join("tex1_8x8_01_0_mip0.norm.png"), [0u8; 7]).unwrap();
        assert_eq!(pack_info(&dir), PackInfo { name: Some("Sharper demons".into()), textures: 2, bytes: 15 });
        let _ = std::fs::remove_dir_all(&home);
    }

    #[test]
    fn toml_set_keeps_the_rest() {
        let text = "\u{feff}language = \"german\"\nlayout = \"large_top\"\nresolution=5\n\n[keys]\na = \"KeyK\"\nlayout = \"in a table\"\n";
        let out = toml_set(text, &[("layout", "\"top_only\"".into()), ("resolution", "2".into()), ("top_shape", "\"wide16x9\"".into())]);
        assert_eq!(out, "language = \"german\"\nlayout = \"top_only\"\nresolution = 2\ntop_shape = \"wide16x9\"\n\n[keys]\na = \"KeyK\"\nlayout = \"in a table\"\n");
        // a key whose name starts like another one is not it
        assert_eq!(toml_set("layouts = 1", &[("layout", "\"x\"".into())]), "layouts = 1\nlayout = \"x\"\n");
        assert_eq!(toml_set("", &[("resolution", "3".into())]), "resolution = 3\n");
        // applying twice changes nothing
        assert_eq!(toml_set(&out, &[("layout", "\"top_only\"".into())]), out);
    }

    #[test]
    fn ctr_controls_defaults_and_binding() {
        let mut o = CtrOptions::default();
        // new players move with W A S D; no key or button is on two inputs, none is one the windows keep
        assert_eq!(["circle_up", "circle_left", "circle_down", "circle_right"].map(|i| o.key(i)), ["KeyW", "KeyA", "KeyS", "KeyD"]);
        assert!(o.ctr_conflicts().is_empty());
        assert!(ctr_all().all(|i| (i.2.is_empty() || ctr_key_label(i.2).is_some()) && !CTR_RESERVED_KEYS.contains(&i.2)));
        assert!(ctr_all().all(|i| i.3.is_empty() || CTR_PAD_BUTTONS.iter().any(|p| p.0 == i.3)));
        // Native's window inputs: fast-forward on Tab / R2, touch on R3 with no key; they swap with the console's too
        assert_eq!((o.key("fast_forward"), o.button("fast_forward"), o.key("touch"), o.button("touch")), ("Tab".into(), "RightTrigger2".into(), String::new(), "RightThumb".into()));
        assert!(o.bind_ctr_key("touch", "KeyF").is_err());
        assert_eq!((o.key("overlay"), o.button("overlay")), ("KeyT".into(), "LeftThumb".into()));
        let mut h = o.clone();
        h.bind_ctr_pad("touch", "South").unwrap();
        assert_eq!((h.button("touch"), h.button("a")), ("South".to_string(), "RightThumb".to_string()));
        h.bind_ctr_key("fast_forward", "KeyL").unwrap();
        assert_eq!((h.key("fast_forward"), h.key("a")), ("KeyL".to_string(), "Tab".to_string()));
        assert!(h.ctr_conflicts().is_empty());
        h.keys.insert("b".into(), "KeyL".into());
        assert_eq!(h.ctr_conflicts(), [("b", "fast_forward")]);
        // the windows' keys are refused, nothing changes
        for k in ["Escape", "F9", "F10", "F11"] {
            assert!(o.bind_ctr_key("a", k).is_err());
        }
        assert!(o.bind_ctr_key("a", "NotAKey").is_err() && o.bind_ctr_pad("a", "Mode").is_err() && o.bind_ctr_pad("circle_up", "South").is_err());
        assert_eq!(o, CtrOptions::default());
        // a key another input has swaps places: A gets W, the circle pad's up gets A's old L
        o.bind_ctr_key("a", "KeyW").unwrap();
        assert_eq!((o.key("a"), o.key("circle_up")), ("KeyW".to_string(), "KeyL".to_string()));
        o.bind_ctr_pad("b", "South").unwrap();
        assert_eq!((o.button("b"), o.button("a")), ("South".to_string(), "East".to_string()));
        assert!(o.ctr_conflicts().is_empty());
        // a hand-edited launcher.json: shared keys are found, unknown values read as the default
        o.keys.insert("x".into(), "KeyW".into());
        o.keys.insert("y".into(), "Nonsense".into());
        assert_eq!(o.ctr_conflicts(), [("a", "x")]);
        assert_eq!(o.key("y"), "KeyJ");
        o.reset_controls();
        assert_eq!(o, CtrOptions::default());
        // what a pressed key is called, and how it shows
        assert_eq!(["W", "7", "Up", "Enter", "Space", "OpenBracket", "F3"].map(|k| ctr_key_code(k)), ["KeyW", "Digit7", "ArrowUp", "Enter", "Space", "BracketLeft", "F3"].map(|c| Some(c.to_string())));
        assert_eq!(ctr_key_code("Copy"), None);
        assert_eq!(["KeyW", "ArrowLeft", "ShiftLeft", "Backslash"].map(|c| ctr_key_label(c).unwrap()), ["W", "Left", "Shift", "\\"]);
        assert_eq!(ctr_key_label("F99"), None);
        // launcher.json from before the controls: the defaults
        let old: LauncherConfig = serde_json::from_str(r#"{"ctr":{"layout":"stacked"}}"#).unwrap();
        assert_eq!((old.ctr.keys, old.ctr.pad), (CtrOptions::default().keys, CtrOptions::default().pad));
    }

    #[test]
    fn ctr_controls_reach_the_settings_file() {
        // Classic's own file, with its other keys and buttons: ours are replaced or added, the rest kept. The result is
        // tests/unit/fixtures/ctr_controls.toml, which the runtime's test (test_ctr_settings.cpp) reads back.
        let home = std::env::temp_dir().join(format!("prm-ctr-keys-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&home);
        std::fs::create_dir_all(home.join("zakuro")).unwrap();
        let file = home.join("zakuro").join("settings.toml");
        std::fs::write(&file, "show_fps = true\n\n[keys]\na = \"KeyX\"\nzl = \"Digit1\"\n\n[pad]\na = \"East\"\n").unwrap();
        let mut o = CtrOptions::default();
        o.bind_ctr_key("a", "Space").unwrap();
        o.bind_ctr_pad("a", "North").unwrap();
        o.bind_ctr_key("fast_forward", "KeyF").unwrap();
        o.ff_max = 8;
        (o.camera_stick, o.camera_invert_y) = (150, true);
        ctr_apply(&home, &o).unwrap();
        let out = std::fs::read_to_string(&file).unwrap();
        assert_eq!(out, include_str!("../../tests/unit/fixtures/ctr_controls.toml").replace("\r\n", "\n"));
        ctr_apply(&home, &o).unwrap(); // again: the same
        assert_eq!(std::fs::read_to_string(&file).unwrap(), out);
        // no file yet: both tables are made
        assert!(toml_set_in("", "keys", &[("a", "\"KeyL\"".into())]).starts_with("[keys]\na = \"KeyL\"\n"));
        let _ = std::fs::remove_dir_all(&home);
    }

    #[test]
    fn cheats_merge_keeps_the_players() {
        let mut o = CtrOptions { widescreen: "16:9".into(), exp: 3, ..Default::default() };
        let (all, on) = smt4_cheats(&o);
        assert_eq!(all.len(), 12);
        assert_eq!(on, [("Widescreen 16:9".to_string(), "204EFF04 00000001".to_string()), ("Hero EXP x3".into(), "204EFF01 00000003".into()), ("Demon EXP x3".into(), "204EFF03 00000003".into())]);
        let player = "[Max Macca]\n*citra_enabled\n08291C8C 000F423F\n\n[Macca x2]\n*citra_enabled\n204EFF00 00000002\n";
        let out = cheats_merge(player, &all, &on);
        assert!(out.starts_with("[Max Macca]\n*citra_enabled\n08291C8C 000F423F\n\n[Widescreen 16:9]\n*citra_enabled\n"));
        assert!(!out.contains("Macca x2") && out.contains("[Demon EXP x3]\n*citra_enabled\n*Set by the PersonaRM launcher at each PLAY.\n204EFF03 00000003\n"));
        // all off again: only the player's cheat is left, and re-applying is stable
        o = CtrOptions::default();
        let (all, on) = smt4_cheats(&o);
        assert!(on.is_empty());
        let off = cheats_merge(&out, &all, &on);
        assert_eq!(off, "[Max Macca]\n*citra_enabled\n08291C8C 000F423F\n\n");
        assert_eq!(cheats_merge(&off, &all, &on), off);
        assert_eq!(cheats_merge("", &all, &on), "");
    }

    #[test]
    fn ctr_read_back_takes_the_in_game_changes() {
        let root = std::env::temp_dir().join(format!("prm-ctr-back-{}", std::process::id()));
        let home = root.join(SMT4_TITLE);
        let _ = std::fs::remove_dir_all(&root);
        let mut o = CtrOptions::default();
        let mut scale = 0;
        ctr_apply(&home, &o).unwrap();
        assert!(!ctr_read_back(&home, &mut o, &mut scale)); // what the launcher wrote: nothing changed, "auto" stays
        assert_eq!(o.layout, "auto");
        // the in-game menu: another layout, scale, a key, a button and EXP x3
        let file = home.join("zakuro").join("settings.toml");
        let text = std::fs::read_to_string(&file).unwrap();
        let text = toml_set(&text, &[("layout", "\"side_by_side\"".into()), ("scale", "4".into()), ("achievements", "\"quiet\"".into())]);
        std::fs::write(&file, toml_set_in(&toml_set_in(&text, "keys", &[("a", "\"KeyJ\"".into())]), "pad", &[("a", "\"North\"".into())])).unwrap();
        let text = std::fs::read_to_string(&file).unwrap();
        std::fs::write(&file, toml_set_in(&text, "native", &[("free_camera", "false".into()), ("camera_mouse", "9000".into()), ("overlay_size", "\"large\"".into()), ("overlay_corner", "\"middle\"".into())])).unwrap();
        let cheats = home.join("data").join("cheats").join(format!("{SMT4_TITLE}.txt"));
        std::fs::create_dir_all(cheats.parent().unwrap()).unwrap();
        std::fs::write(&cheats, "[Mine]\n*citra_enabled\n00000000 00000001\n\n[Hero EXP x3]\n*citra_enabled\n204EFF01 00000003\n").unwrap();
        assert!(ctr_read_back(&home, &mut o, &mut scale));
        assert_eq!((o.layout.as_str(), scale, o.key("a"), o.button("a"), o.exp, o.macca), ("side_by_side", 4, "KeyJ".to_string(), "North".to_string(), 3, 1));
        assert_eq!((o.free_camera, o.camera_stick, o.camera_mouse, o.camera_invert_y), (false, 100, 300, false));
        assert_eq!((o.overlay_size.as_str(), o.overlay_corner.as_str()), ("large", "bottom_right")); // not a corner: the old one
        assert_eq!(o.achievements, "quiet");
        // and the next PLAY writes them again
        ctr_apply(&home, &o).unwrap();
        assert!(std::fs::read_to_string(&file).unwrap().contains("layout = \"side_by_side\""));
        assert!(std::fs::read_to_string(&cheats).unwrap().contains("[Demon EXP x3]"));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn ctr_apply_and_report() {
        let root = std::env::temp_dir().join(format!("prm-ctr-{}", std::process::id()));
        let home = root.join(SMT4_TITLE);
        let logs = root.join("logs");
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(home.join("zakuro")).unwrap();
        std::fs::create_dir_all(home.join("data").join("saves")).unwrap();
        std::fs::create_dir_all(&logs).unwrap();
        std::fs::write(home.join("zakuro").join("settings.toml"), "show_fps = true\nconsole_id = 7\n\n[keys]\na = \"KeyK\"\n").unwrap();
        std::fs::write(home.join("data").join("saves").join("save.bin"), "SAVE").unwrap();
        std::fs::write(home.join("data").join("zakuro.log"), "log line").unwrap();
        std::fs::write(logs.join("prepare.log"), "step 1/5").unwrap();
        let o = CtrOptions { widescreen: "21:9".into(), easy_recruit: true, ..Default::default() };
        ctr_apply(&home, &o).unwrap();
        let toml = std::fs::read_to_string(home.join("zakuro").join("settings.toml")).unwrap();
        assert!(toml.contains("show_fps = true\nconsole_id = 7\nlayout = \"top_only\"\ntop_shape = \"wide21x9\"\nresolution = 3\ntexture_packs = true\ndump_textures = false\nmovie_filter = \"sharp\"\nachievements = \"on\"\n\n[keys]"));
        let cheats = std::fs::read_to_string(home.join("data").join("cheats").join(format!("{SMT4_TITLE}.txt"))).unwrap();
        assert!(cheats.contains("[Widescreen 21:9]") && cheats.contains("[Easy Recruit]"));
        // the report: logs and settings, never the saves
        let zip_path = root.join("report.zip");
        ctr_report(&zip_path, &home, &logs, &o).unwrap();
        let mut z = zip::ZipArchive::new(std::fs::File::open(&zip_path).unwrap()).unwrap();
        let mut names: Vec<String> = z.file_names().map(String::from).collect();
        names.sort();
        assert_eq!(names, ["about.txt", "cheats.txt", "game.log", "prepare.log", "settings.toml"]);
        let mut about = String::new();
        std::io::Read::read_to_string(&mut z.by_name("about.txt").unwrap(), &mut about).unwrap();
        assert!(about.contains(SMT4_TITLE) && about.contains("easy_recruit: true"));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn a_new_version_runs_its_own_program() {
        let home = std::env::temp_dir().join(format!("prm-exe-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&home);
        let make = |dir: &str, name: &str| {
            std::fs::create_dir_all(home.join(dir)).unwrap();
            std::fs::write(home.join(dir).join(name), "").unwrap();
            home.join(dir).join(name)
        };
        let (old, new, own) = (make("old", exe_name()), make("new", exe_name()), make("own", exe_name()));
        make("old", if cfg!(windows) { "PersonaRM.exe" } else { "PersonaRM" });
        let pick = |p: &std::path::Path, next: Option<&PathBuf>| pick_game_exe(&p.to_string_lossy(), next.cloned());
        assert_eq!(pick(&old, Some(&new)), Some(new.clone())); // stored by an older version in another folder
        assert_eq!(pick(&old, None), Some(old.clone())); // all there is
        assert_eq!(pick(&own, Some(&new)), Some(own.clone())); // the player's own choice
        assert_eq!(pick(&home.join("gone"), Some(&new)), Some(new.clone()));
        assert_eq!(pick_game_exe("", Some(new.clone())), Some(new));
        assert_eq!(pick_game_exe("", None), None);
        let _ = std::fs::remove_dir_all(&home);
    }

    #[test]
    fn ctr_prepared_needs_the_library() {
        let home = std::env::temp_dir().join(format!("prm-prep-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&home);
        assert!(!ctr_prepared(&home));
        std::fs::create_dir_all(home.join("native")).unwrap();
        assert!(!ctr_prepared(&home)); // an empty folder (cancelled) is not a preparation
        std::fs::write(home.join("native").join(if cfg!(windows) { "smt4.dll" } else { "smt4.so" }), "x").unwrap();
        assert!(ctr_prepared(&home));
        let _ = std::fs::remove_dir_all(&home);
    }

    #[test]
    fn setup_notes() {
        let games = LauncherConfig::default().games;
        let (p2, smt) = (&games[0], &games[2]);
        assert_eq!(setup_note(p2, Status::NeedsDisc, false), Some("Needs your disc image"));
        assert_eq!(setup_note(p2, Status::Ready, false), None);
        assert_eq!(setup_note(smt, Status::NeedsDisc, true), Some("Needs your .3ds cartridge image"));
        assert_eq!(setup_note(smt, Status::Ready, false), Some("First PLAY prepares it (about 15 s)"));
        assert_eq!(setup_note(smt, Status::Ready, true), None);
        assert_eq!(setup_note(smt, Status::NotPlayable, false), None);
    }
}
