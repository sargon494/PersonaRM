// No console window in release builds on Windows.
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod achievements;
mod backup;
mod disc;
mod failure;
mod import;
mod model;
mod pad;
mod playtime;
#[cfg(windows)]
mod retire;
mod update;

use eframe::egui::{self, Color32, FontFamily, RichText, ViewportCommand};
use model::*;
use serde_json::Value;
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc;

// Colour tokens of the site (site/styles.css :root).
const INK: Color32 = Color32::from_rgb(0x07, 0x07, 0x0b);
const INK_2: Color32 = Color32::from_rgb(0x0e, 0x0e, 0x15);
const INK_3: Color32 = Color32::from_rgb(0x17, 0x17, 0x20);
const PAPER: Color32 = Color32::from_rgb(0xec, 0xe8, 0xe1);
const MUTED: Color32 = Color32::from_rgb(0x9b, 0x98, 0xa3);
const LINE: Color32 = Color32::from_rgb(0x1f, 0x1e, 0x25); // paper at 10% over ink
const RED: Color32 = Color32::from_rgb(0xd7, 0x17, 0x2a);
const RED_HI: Color32 = Color32::from_rgb(0xff, 0x33, 0x47);
const RED_DEEP: Color32 = Color32::from_rgb(0x6e, 0x0b, 0x14);
const LOGO: &[u8] = include_bytes!("../assets/logo.png");

fn arg(name: &str) -> Option<String> {
    std::env::args().skip_while(|a| a != name).nth(1)
}

fn cond() -> FontFamily {
    FontFamily::Name("cond".into())
}

fn load_logo() -> Option<egui::ColorImage> {
    let mut r = png::Decoder::new(std::io::Cursor::new(LOGO)).read_info().ok()?;
    let mut buf = vec![0; r.output_buffer_size()?];
    let info = r.next_frame(&mut buf).ok()?;
    (info.color_type == png::ColorType::Rgba && info.bit_depth == png::BitDepth::Eight).then(|| {
        egui::ColorImage::from_rgba_unmultiplied([info.width as usize, info.height as usize], &buf[..info.buffer_size()])
    })
}

fn style(ctx: &egui::Context) {
    let mut f = egui::FontDefinitions::default();
    let mut add = |name: &str, bytes: &'static [u8]| {
        f.font_data.insert(name.into(), std::sync::Arc::new(egui::FontData::from_static(bytes)));
    };
    add("barlow", include_bytes!("../assets/Barlow-Regular.ttf"));
    add("barlow_cond", include_bytes!("../assets/BarlowCondensed-Bold.ttf"));
    f.families.entry(FontFamily::Proportional).or_default().insert(0, "barlow".into());
    f.families.insert(cond(), vec!["barlow_cond".into(), "barlow".into()]);
    ctx.set_fonts(f);

    let mut v = egui::Visuals::dark();
    v.override_text_color = Some(PAPER);
    v.panel_fill = INK;
    v.window_fill = INK_2;
    v.extreme_bg_color = INK_2;
    v.faint_bg_color = INK_3;
    v.hyperlink_color = RED_HI;
    v.selection.bg_fill = RED;
    v.selection.stroke = egui::Stroke::new(2.0, RED_HI); // keyboard focus ring
    let sharp = egui::CornerRadius::ZERO; // the site is all angular cuts: no rounded corners
    v.window_corner_radius = sharp;
    v.menu_corner_radius = sharp;
    let w = &mut v.widgets;
    w.noninteractive.bg_stroke = egui::Stroke::new(1.0, LINE);
    w.noninteractive.corner_radius = sharp;
    for (s, fill) in [(&mut w.inactive, INK_3), (&mut w.hovered, INK_3), (&mut w.active, RED_DEEP), (&mut w.open, INK_3)] {
        s.bg_fill = fill;
        s.weak_bg_fill = fill;
        s.corner_radius = sharp;
        s.fg_stroke.color = PAPER;
    }
    w.inactive.bg_stroke = egui::Stroke::new(1.0, Color32::from_rgb(0x4f, 0x4d, 0x4c)); // paper at 25%
    w.hovered.bg_stroke = egui::Stroke::new(1.0, RED_HI);
    w.active.bg_stroke = egui::Stroke::new(1.0, RED_HI);
    ctx.set_visuals(v);
    ctx.all_styles_mut(|s| {
        s.spacing.scroll = egui::style::ScrollStyle::solid(); // thin bar that is visible whenever the page scrolls
        s.spacing.scroll.bar_width = 8.0;
        s.spacing.item_spacing = egui::vec2(10.0, 7.0);
        s.spacing.button_padding = egui::vec2(12.0, 5.0);
        for (_, t) in s.text_styles.iter_mut() {
            t.size *= 1.06; // Barlow runs smaller than egui's default face
        }
    });
}

enum Msg {
    Found(update::Release),
    Done,
    Failed(String),
    /// personarm_native progress, then its end (None = native code ready, Some = why not).
    Native(NativeLine),
    NativeEnd(Option<String>),
    /// "Find my discs" finished: what it found, the cache entries it made, seconds it took.
    Scan(Vec<disc::Found>, disc::Cache, f32),
    /// 3DS preparation (`personarm_ctr prepare`): its process id (for Cancel), each line, its end (true = exit 0).
    PrepPid(u32),
    Prep(PrepLine),
    PrepEnd(bool),
}

/// A running 3DS preparation: what the bar shows, and what PLAY needs once it is done.
struct Prep {
    step: String,
    total: f32,
    pid: Option<u32>,
    cancelled: bool,
    /// The library prepare made (its `done` line).
    library: Option<String>,
    errors: Vec<String>,
    /// The image, the game's own extra arguments, and `model::ctr_dir` of the title.
    image: String,
    extra: Vec<String>,
    dir: PathBuf,
}

enum Upd {
    None,
    Available(update::Release),
    Working,
    Failed(String),
}

#[derive(Clone, Copy, PartialEq)]
enum Page {
    Library,
    Game,
    Settings,
    Achievements,
}

struct App {
    page: Page,
    /// Index into `cfg.games` of the game being shown / edited.
    sel: usize,
    /// Cover textures by path (None = could not be loaded); loaded once.
    covers: HashMap<String, Option<egui::TextureHandle>>,
    cfg: LauncherConfig,
    settings: GameSettings,
    doc: Value,
    /// Hotkey action waiting for a key press (game page).
    capture: Option<&'static str>,
    /// Why the last hotkey change was refused (game page).
    hk_msg: Option<String>,
    dirty: bool,
    error: Option<String>,
    logo: Option<egui::TextureHandle>,
    upd: Upd,
    tx: mpsc::Sender<Msg>,
    rx: mpsc::Receiver<Msg>,
    /// Page transition: start time (egui clock) and direction (+1 deeper, -1 back).
    t0: f64,
    dir: f32,
    /// Hidden `--shot <png>` (screenshots) and `--focus` (focus the first card).
    shot: Option<String>,
    frames: u32,
    focus_first: bool,
    /// Preparing native code before PLAY: progress 0..1, message, and the game command to start after.
    native: Option<(f32, String, PathBuf, Vec<String>)>,
    /// "Find my discs": running now, what the last run found, and how long it took (None = never ran).
    scanning: bool,
    found: Vec<disc::Found>,
    scan_secs: Option<f32>,
    /// Playtime stats (playtime.json), local UTC offset, and the game page's reset confirmation / full session list toggles.
    play: playtime::Playtime,
    tz: i64,
    confirm_reset: bool,
    all_sessions: bool,
    /// 3DS: the preparation running now.
    prep: Option<Prep>,
    /// 3DS: where the last "Report a problem" zip went, or why it failed.
    report_msg: Option<String>,
    /// Achievements of every game (reloaded at start, so after each game, and when the page opens), the game the
    /// page shows (None = overview), where Back goes, and whether that game was opened from the overview.
    ach: Vec<achievements::Progress>,
    ach_sel: Option<&'static str>,
    ach_back: Page,
    ach_overview: bool,
    /// The last game run's failure (or a missing program), shown as a dialog until closed.
    failure: Option<failure::Failure>,
    bk: BackupsView,
    /// 3DS: "Import a save".
    imp: import::View,
    pad: pad::Pad,
}

impl App {
    fn start_update(&mut self, r: update::Release, ctx: &egui::Context) {
        if !update::can_self_update(std::env::var_os("APPIMAGE").as_deref()) {
            // an AppImage cannot replace itself: the banner stays and its button opens the downloads
            ctx.open_url(egui::OpenUrl::new_tab(update::RELEASES_URL));
            return;
        }
        self.upd = Upd::Working;
        let (tx, ctx) = (self.tx.clone(), ctx.clone());
        std::thread::spawn(move || {
            let _ = tx.send(match update::download_and_apply(&r) {
                Ok(()) => Msg::Done,
                Err(e) => Msg::Failed(e),
            });
            ctx.request_repaint();
        });
    }

    /// Search the usual folders (and the user's extra ones) on a thread; the UI repaints once when it is done.
    fn start_scan(&mut self, ctx: &egui::Context) {
        if self.scanning {
            return;
        }
        self.scanning = true;
        let (games, dirs, mut cache) = (self.cfg.games.clone(), self.cfg.scan_dirs.clone(), self.cfg.disc_cache.clone());
        let (tx, ctx) = (self.tx.clone(), ctx.clone());
        std::thread::spawn(move || {
            let t = std::time::Instant::now();
            let found = disc::scan(&games, &dirs, &mut cache);
            let _ = tx.send(Msg::Scan(found, cache, t.elapsed().as_secs_f32()));
            ctx.request_repaint();
        });
    }

    /// Fill the empty (or missing) Japanese / English disc fields with the complete discs that were found.
    fn apply_found(&mut self) -> bool {
        let mut changed = false;
        let mut found: Vec<_> = self.found.iter().filter(|f| f.disc.problem.is_none()).collect();
        // a 3DS entry's one image field: its first title (the US release) before the others
        found.sort_by_key(|f| self.cfg.games[f.game].serials.iter().position(|s| *s == f.disc.serial));
        for f in found {
            let g = &mut self.cfg.games[f.game];
            if let Some(slot) = disc::slot_of(g, &f.disc) {
                if path_state(g.discs.get(slot).map_or("", String::as_str), false) != PathState::Found {
                    g.discs.insert(slot.into(), f.path.to_string_lossy().into_owned());
                    changed = true;
                }
            }
        }
        changed
    }

    fn new(cc: &eframe::CreationContext<'_>) -> Self {
        style(&cc.egui_ctx);
        let logo = load_logo().map(|i| cc.egui_ctx.load_texture("logo", i, egui::TextureOptions::LINEAR));
        let mut cfg = load_launcher();
        if find_game_exe(&cfg).is_some_and(|p| p != std::path::Path::new(&cfg.game_exe)) {
            cfg.game_exe.clear(); // gone, or stored by an older copy: automatic again
        }
        if cfg.games.is_empty() {
            cfg.games = LauncherConfig::default().games;
        }
        let doc = load_game_doc();
        let settings = GameSettings::from_value(&doc, &cfg.games[0].serials);
        // Hidden: `--page game|settings` opens that page (used for screenshots).
        let page = match arg("--page").as_deref() {
            Some("game") => Page::Game,
            Some("settings") => Page::Settings,
            _ => Page::Library,
        };
        let last = log_dir().join("last_error.txt");
        let error = std::fs::read_to_string(&last).ok();
        let _ = std::fs::remove_file(last);
        let (tx, rx) = mpsc::channel();
        if cfg.check_updates {
            // One short-lived thread; it wakes the UI only if it found something.
            let (tx, ctx) = (tx.clone(), cc.egui_ctx.clone());
            std::thread::spawn(move || {
                if let Some(r) = update::check() {
                    let _ = tx.send(Msg::Found(r));
                    ctx.request_repaint();
                }
            });
        }
        let mut app = Self { page, sel: 0, covers: HashMap::new(), cfg, settings, doc, capture: None, hk_msg: None, dirty: false, error, logo, upd: Upd::None, tx, rx, t0: -10.0, dir: 1.0, shot: arg("--shot"), frames: 0, focus_first: std::env::args().any(|a| a == "--focus"), native: None, scanning: false, found: Vec::new(), scan_secs: None, play: playtime::load(), tz: playtime::tz_offset(), confirm_reset: false, all_sessions: false, prep: None, report_msg: None, ach: Vec::new(), ach_sel: None, ach_back: Page::Library, ach_overview: false, failure: failure::Failure::take(), bk: BackupsView::default(), imp: Default::default(), pad: pad::Pad::new(&cc.egui_ctx) };
        // saves and settings as they are before this session changes them (the game's run makes its own first)
        let (save_dir, keep) = (app.settings.save_dir.clone(), app.cfg.backup_keep as usize);
        std::thread::spawn(move || backup::run_all(&save_dir, keep));
        // First launch, no disc set anywhere: look for the discs once (hidden `--find` forces it).
        app.load_ach();
        let no_disc = !app.cfg.games.iter().any(|g| g.discs.values().any(|d| path_state(d, false) == PathState::Found));
        if (!app.cfg.scanned && no_disc) || std::env::args().any(|a| a == "--find") {
            app.start_scan(&cc.egui_ctx);
        }
        app
    }

    fn save(&mut self) {
        // a 3DS entry has none of the per-game keys of the Persona 2 settings file
        let g = &self.cfg.games[self.sel];
        let serials = if g.platform == CTR { Vec::new() } else { g.serials.clone() };
        self.settings.apply(&mut self.doc, &serials, self.cfg.resolution);
        if let Err(e) = save_game_doc(&self.doc).and_then(|_| save_launcher(&self.cfg)) {
            self.error = Some(format!("Could not save settings: {e}"));
        }
        self.dirty = false;
    }

    fn play(&mut self, ctx: &egui::Context) {
        self.error = None;
        self.save();
        let g = &self.cfg.games[self.sel];
        if g.platform == CTR {
            return self.play_ctr(ctx);
        }
        let Some(exe) = game_exe_for(&self.cfg, g) else {
            self.error = Some(format!("{} not found: pick it under Settings > Game executable.", exe_name()));
            self.failure = Some(failure::Failure::missing(exe_name()));
            self.go(ctx, Page::Settings);
            return;
        };
        let lang = self.settings.language.clone();
        let Some(cue) = disc_to_boot(g, &lang) else {
            let name = if lang == "ja" { "Japanese" } else { "English" };
            self.error = Some(format!("Set the {name} disc (.cue / .chd) first."));
            self.go(ctx, Page::Game);
            return;
        };
        let mut args = build_args(&game_settings_json().to_string_lossy(), cue, &self.cfg, &self.settings);
        args.extend(g.args.iter().cloned());
        // Native code: personarm_native builds it from this disc on this PC the first time (a no-op
        // once cached), then the game runs it. Missing tool or failure: play interpreted.
        let tool = native_tool_for(&exe);
        if self.settings.native && tool.is_file() {
            self.native = Some((0.0, "Checking native code...".into(), exe, args));
            let (tx, ctx, cue) = (self.tx.clone(), ctx.clone(), cue.to_string());
            std::thread::spawn(move || {
                let _ = tx.send(Msg::NativeEnd(prepare_native(&tool, &cue, &tx, &ctx)));
                ctx.request_repaint();
            });
            return;
        }
        self.launch(ctx, exe, args, None);
    }

    /// 3DS. Classic: the shipped game program, which compiles the game's code itself as it starts. Native:
    /// `personarm_ctr prepare` compiles it on this PC (a few seconds, skipped once done), then `personarm_ctr run`
    /// runs it; the UI stays live meanwhile: progress, Cancel.
    fn play_ctr(&mut self, ctx: &egui::Context) {
        let g = &self.cfg.games[self.sel];
        let tool = disc::ctr_tool();
        let native = self.cfg.ctr.engine == "native";
        let program = if native { tool.clone() } else { disc::ctr_program() };
        if !program.is_file() {
            self.error = Some(format!("{} not found next to the launcher.", program.file_name().unwrap_or_default().to_string_lossy()));
            self.failure = Some(failure::Failure::missing(&program.to_string_lossy()));
            return;
        }
        let Some(image) = disc_to_boot(g, "en").map(String::from) else {
            self.error = Some("Set the cartridge image (.3ds / .cci) first.".into());
            self.go(ctx, Page::Game);
            return;
        };
        let _ = disc::identify_cached(&mut self.cfg.disc_cache, std::path::Path::new(&image)); // which release it is
        let dir = ctr_dir(&ctr_image_title(g, &self.cfg.disc_cache));
        let extra = g.args.clone();
        if !native {
            let data = dir.join("data");
            let _ = std::fs::create_dir_all(&data);
            let mut args = ctr_game_args(&image, &data, self.settings.mute, self.cfg.ctr_scale);
            args.extend(extra);
            self.launch(ctx, program, args, Some(dir));
            return;
        }
        self.prep = Some(Prep { step: "Starting...".into(), total: 0.0, pid: None, cancelled: false, library: None, errors: Vec::new(), image: image.clone(), extra, dir: dir.clone() });
        let (tx, ctx) = (self.tx.clone(), ctx.clone());
        std::thread::spawn(move || {
            let note = remove_old_build(&dir);
            let ok = run_prepare(&tool, &prepare_args(&image, &dir.join("native")), note.as_deref(), &tx, &ctx);
            let _ = tx.send(Msg::PrepEnd(ok));
            ctx.request_repaint();
        });
    }

    /// The preparation ended: start the game, or say why not.
    fn prep_end(&mut self, ctx: &egui::Context, ok: bool) {
        let Some(p) = self.prep.take() else { return };
        let log = log_dir().join("prepare.log");
        match (p.cancelled, ok, p.library) {
            (true, _, _) => self.error = Some("Preparation cancelled. PLAY starts it again.".into()),
            (false, true, Some(library)) => {
                let _ = std::fs::create_dir_all(p.dir.join("data"));
                let mut args = ctr_native_args(&p.image, &library, &p.dir.join("data"), self.settings.mute, self.cfg.ctr_scale);
                args.extend(p.extra);
                self.launch(ctx, disc::ctr_tool(), args, Some(p.dir));
            }
            _ => {
                let why = p.errors.last().cloned().unwrap_or_else(|| "it stopped unexpectedly".into());
                self.error = Some(format!("The game could not be prepared: {why}\nFull log: {}", log.display()));
            }
        }
    }

    /// Ends the preparation and every program it started.
    fn cancel_prep(&mut self) {
        let Some(p) = &mut self.prep else { return };
        p.cancelled = true;
        let Some(pid) = p.pid else { return };
        let mut cmd = if cfg!(windows) {
            let mut c = std::process::Command::new("taskkill");
            c.args(["/T", "/F", "/PID", &pid.to_string()]);
            c
        } else {
            let mut c = std::process::Command::new("kill");
            c.args(["-TERM", "--", &format!("-{pid}")]); // its process group
            c
        };
        no_window(&mut cmd);
        let _ = cmd.status();
    }

    fn launch(&mut self, ctx: &egui::Context, exe: PathBuf, args: Vec<String>, home: Option<PathBuf>) {
        // The UI process exits while the game runs (an OpenGL window costs ~100 MB even hidden); a
        // windowless watcher (`--run`, a few MB) waits for the game and reopens the launcher.
        let me = update::relaunch_exe().unwrap_or_default();
        let mut cmd = std::process::Command::new(me);
        if let Some(h) = home {
            cmd.env("PRM_GAME_HOME", h);
        }
        if let Err(e) = cmd.arg("--run").arg(&exe).args(&args).spawn() {
            self.error = Some(format!("Could not start the game: {e}"));
            return;
        }
        ctx.send_viewport_cmd(ViewportCommand::Close);
    }
}

fn no_window(_cmd: &mut std::process::Command) {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        _cmd.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
}

/// Runs `personarm_ctr prepare ...`, forwarding its lines and keeping all of them in logs/prepare.log, after `note`
/// (what the launcher did first). True = exit 0.
fn run_prepare(tool: &std::path::Path, args: &[String], note: Option<&str>, tx: &mpsc::Sender<Msg>, ctx: &egui::Context) -> bool {
    use std::io::{BufRead, Read, Write};
    let mut cmd = std::process::Command::new(tool);
    cmd.args(args).stdout(std::process::Stdio::piped()).stderr(std::process::Stdio::piped());
    no_window(&mut cmd);
    #[cfg(unix)]
    std::os::unix::process::CommandExt::process_group(&mut cmd, 0); // Cancel ends the whole group
    let _ = std::fs::create_dir_all(log_dir());
    let mut log = std::fs::File::create(log_dir().join("prepare.log")).ok();
    if let (Some(f), Some(n)) = (&mut log, note) {
        let _ = writeln!(f, "launcher: {n}");
    }
    let mut child = match cmd.spawn() {
        Ok(c) => c,
        Err(e) => {
            let _ = tx.send(Msg::Prep(PrepLine::Error(format!("could not start {}: {e}", tool.display()))));
            return false;
        }
    };
    let _ = tx.send(Msg::PrepPid(child.id()));
    let mut send = |line: &str| {
        if let Some(f) = &mut log {
            let _ = writeln!(f, "{line}");
        }
        if let Some(l) = parse_prep_line(line) {
            let _ = tx.send(Msg::Prep(l));
            ctx.request_repaint();
        }
    };
    if let Some(out) = child.stdout.take() {
        std::io::BufReader::new(out).lines().map_while(Result::ok).for_each(|l| send(&l));
    }
    // only prepare's own "error:" lines go to stderr, after its output
    let mut err = String::new();
    if let Some(mut e) = child.stderr.take() {
        let _ = e.read_to_string(&mut err);
    }
    err.lines().for_each(|l| send(l));
    child.wait().is_ok_and(|s| s.success())
}

/// Runs `personarm_native <cue> --json`, forwarding its progress. None = native code ready.
fn prepare_native(tool: &std::path::Path, cue: &str, tx: &mpsc::Sender<Msg>, ctx: &egui::Context) -> Option<String> {
    use std::io::BufRead;
    let mut cmd = std::process::Command::new(tool);
    cmd.arg(cue).arg("--json").stdout(std::process::Stdio::piped()).stderr(std::process::Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    let mut child = match cmd.spawn() {
        Ok(c) => c,
        Err(e) => return Some(format!("could not start {}: {e}", tool.display())),
    };
    let mut last = None;
    for line in std::io::BufReader::new(child.stdout.take()?).lines().map_while(Result::ok) {
        if let Some(l) = parse_native_line(&line) {
            if l.ok.is_some() {
                last = Some(l);
            } else {
                let _ = tx.send(Msg::Native(l));
                ctx.request_repaint();
            }
        }
    }
    let _ = child.wait();
    match last {
        Some(l) if l.ok == Some(true) => None,
        Some(l) => Some(l.message),
        None => Some("the native code tool stopped unexpectedly".into()),
    }
}

/// Set from `reduce_motion`: every `anim` then jumps straight to its target.
static REDUCE: AtomicBool = AtomicBool::new(false);

fn id(x: impl std::hash::Hash + std::fmt::Debug) -> egui::Id {
    #[allow(deprecated)]
    egui::Id::new(x)
}

/// 0..1 ease-out tween toward `on`. egui repaints only while it is moving, so idle stays at 0 CPU.
fn anim(ctx: &egui::Context, key: impl std::hash::Hash + std::fmt::Debug, on: bool, secs: f32) -> f32 {
    let t = if REDUCE.load(Ordering::Relaxed) { 0.0 } else { secs };
    ctx.animate_bool_with_time_and_easing(id(key), on, t, egui::emath::easing::cubic_out)
}

fn mix(a: Color32, b: Color32, t: f32) -> Color32 {
    a.lerp_to_gamma(b, t)
}

fn ring(p: &egui::Painter, r: egui::Rect) {
    let pass = p.ctx().cumulative_pass_nr();
    p.ctx().data_mut(|d| d.insert_temp(id("ring"), pass)); // drawn in this pass
    p.rect_stroke(r.expand(2.0), 0.0, egui::Stroke::new(2.0, RED_HI), egui::StrokeKind::Outside);
}

#[derive(Clone, Copy)]
enum Icon {
    Check,
    Cross,
    Dash,
    Ring,
    Lock,
    Trophy,
}

/// Status glyphs are drawn (the embedded fonts have none), so state never depends on colour alone.
fn icon(p: &egui::Painter, c: egui::Pos2, k: Icon, col: Color32) {
    icon_s(p, c, k, col, 1.0);
}

/// `icon` at `k` times its size (achievement badges).
fn icon_s(p: &egui::Painter, c: egui::Pos2, k: Icon, col: Color32, z: f32) {
    let s = egui::Stroke::new(2.0 * z.sqrt(), col);
    let v = |x: f32, y: f32| c + egui::vec2(x, y) * z;
    match k {
        Icon::Check => {
            p.add(egui::Shape::line(vec![v(-4.5, 0.0), v(-1.5, 3.5), v(4.5, -3.5)], s));
        }
        Icon::Cross => {
            p.line_segment([v(-3.5, -3.5), v(3.5, 3.5)], s);
            p.line_segment([v(-3.5, 3.5), v(3.5, -3.5)], s);
        }
        Icon::Dash => {
            p.line_segment([v(-4.0, 0.0), v(4.0, 0.0)], s);
        }
        Icon::Ring => {
            p.circle_stroke(c, 4.5 * z, s);
        }
        Icon::Lock => {
            p.rect_filled(egui::Rect::from_min_max(v(-4.5, -0.5), v(4.5, 5.5)), 0.0, col);
            let arc = (0..=8).map(|i| std::f32::consts::PI * (1.0 + i as f32 / 8.0)).map(|a| v(3.0 * a.cos(), -2.5 + 3.0 * a.sin()));
            p.add(egui::Shape::line(std::iter::once(v(-3.0, -0.5)).chain(arc).chain(std::iter::once(v(3.0, -0.5))).collect(), s));
        }
        Icon::Trophy => {
            // cup (rim + bowl), stem, base
            let bowl = (0..=8).map(|i| std::f32::consts::PI * i as f32 / 8.0).map(|a| v(5.5 * a.cos(), -5.5 + 5.5 * a.sin()));
            p.add(egui::Shape::line(std::iter::once(v(5.5, -5.5)).chain(bowl).chain(std::iter::once(v(5.5, -5.5))).collect(), s));
            p.line_segment([v(0.0, 0.0), v(0.0, 4.0)], s);
            p.line_segment([v(-4.0, 5.0), v(4.0, 5.0)], s);
        }
    }
}

/// Small muted line under a control.
fn hint(ui: &mut egui::Ui, t: &str) {
    ui.add(egui::Label::new(RichText::new(t).size(13.0).color(MUTED)));
}

/// Small tracked caps next to a control: EXPERIMENTAL, IN PROGRESS.
fn tag(ui: &mut egui::Ui, t: &str, col: Color32) {
    ui.label(RichText::new(t).family(cond()).size(12.0).extra_letter_spacing(1.5).color(col));
}

/// One line of a first-run checklist: check when done, ring when still to do, and what it involves.
fn step(ui: &mut egui::Ui, done: bool, what: &str, how: &str) {
    ui.vertical(|ui| {
        ui.spacing_mut().item_spacing.y = 1.0;
        icon_line(ui, if done { Icon::Check } else { Icon::Ring }, if done { MUTED } else { PAPER }, what);
        ui.horizontal(|ui| {
            ui.add_space(17.0); // under the words, past the icon
            hint(ui, how);
        });
    });
}

/// Show a file (selected) or a folder in the file manager.
fn reveal(path: &std::path::Path, select: bool) {
    let mut cmd = if cfg!(windows) {
        let mut c = std::process::Command::new("explorer");
        if select {
            c.arg("/select,");
        }
        c.arg(path);
        c
    } else {
        let mut c = std::process::Command::new("xdg-open");
        c.arg(if select { path.parent().unwrap_or(path) } else { path });
        c
    };
    let _ = cmd.spawn();
}

/// Icon + words for a path's state; `unset` replaces the word when the field is empty.
fn state_line(ui: &mut egui::Ui, s: PathState, empty: bool, unset: &str) {
    let (k, col, txt) = match s {
        PathState::Found => (Icon::Check, PAPER, "found"),
        PathState::Missing => (Icon::Cross, RED_HI, "file missing"),
        PathState::NotSet => (Icon::Dash, MUTED, "not set"),
    };
    icon_line(ui, k, col, if empty { unset } else { txt });
}

fn icon_line(ui: &mut egui::Ui, k: Icon, col: Color32, txt: &str) -> egui::Response {
    ui.horizontal(|ui| {
        ui.spacing_mut().item_spacing.x = 5.0;
        let (r, _) = ui.allocate_exact_size(egui::vec2(12.0, 14.0), egui::Sense::hover());
        icon(ui.painter(), r.center(), k, col);
        ui.label(RichText::new(txt).size(13.0).color(col));
    })
    .response
}

/// The achievements setting's values (settings.json `general.achievements`, settings.toml `achievements`).
const ACH_MODES: &[(&str, &str)] = &[("on", "On"), ("quiet", "No pop-up"), ("off", "Off")];

fn combo(ui: &mut egui::Ui, id: &str, cur: &mut String, opts: &[(&str, &str)]) -> bool {
    let shown = opts.iter().find(|o| o.0 == cur).map_or(cur.as_str(), |o| o.1).to_string();
    let mut changed = false;
    egui::ComboBox::from_id_salt(id).selected_text(shown).width(170.0).show_ui(ui, |ui| {
        for (v, label) in opts {
            changed |= pad::pick(ui, cur, v.to_string(), *label);
        }
    });
    changed
}

/// Path field + Browse + a live found / missing / not set line, validated on every edit.
/// `dir`: the path is a folder. `empty`: state to show when the field is empty (it can fall back to a
/// default); `unset`: the words for that case.
fn path_row(ui: &mut egui::Ui, path: &mut String, dir: bool, empty: PathState, unset: &str, pick: impl FnOnce() -> Option<PathBuf>) -> bool {
    path_row_v(ui, path, dir, empty, unset, None, pick)
}

/// `path_row` with an optional verdict (ok, text) that replaces "found" once the file exists (disc check).
fn path_row_v(ui: &mut egui::Ui, path: &mut String, dir: bool, empty: PathState, unset: &str, verdict: Option<(bool, String)>, pick: impl FnOnce() -> Option<PathBuf>) -> bool {
    let mut changed = false;
    ui.vertical(|ui| {
        ui.spacing_mut().item_spacing.y = 3.0;
        ui.horizontal(|ui| {
            let w = (ui.available_width() - 78.0).clamp(120.0, 270.0);
            if ui.add(egui::TextEdit::singleline(path).desired_width(w)).changed() {
                path.retain(|c| c != '"'); // "Copy as path" pastes quotes
                changed = true;
            }
            if ui.button("Browse").clicked() {
                if let Some(p) = pick() {
                    *path = p.to_string_lossy().into_owned();
                    changed = true;
                }
            }
        });
        let st = path_state(path, dir);
        if let (PathState::Found, Some((ok, t))) = (st, &verdict) {
            icon_line(ui, if *ok { Icon::Check } else { Icon::Cross }, if *ok { PAPER } else { RED_HI }, t);
            return;
        }
        state_line(ui, if st == PathState::NotSet { empty } else { st }, st == PathState::NotSet, unset);
    });
    changed
}

fn heading(ui: &mut egui::Ui, t: &str) {
    ui.add_space(4.0);
    ui.label(RichText::new(t).family(cond()).color(RED_HI).size(15.0).extra_letter_spacing(3.5));
}

/// Site-style button text: condensed bold, uppercase, tracked.
fn caps(t: &str, size: f32) -> RichText {
    RichText::new(t.to_uppercase()).family(cond()).size(size).extra_letter_spacing(2.0)
}

/// Primary red button (the site's .btn-primary): hover darkens, press sinks 2 px; both tweened.
fn red_button(ui: &mut egui::Ui, rect: egui::Rect, wid: egui::Id, label: &str, size: f32, focusable: bool) -> egui::Response {
    let resp = ui.interact(rect, wid, if focusable { egui::Sense::click() } else { egui::Sense::CLICK });
    let ctx = ui.ctx().clone();
    let hot = anim(&ctx, (wid, "h"), ui.rect_contains_pointer(rect) || resp.has_focus(), 0.12);
    let down = anim(&ctx, (wid, "d"), resp.is_pointer_button_down_on(), 0.07);
    let r = rect.shrink(2.0 * down).translate(egui::vec2(0.0, 1.5 * down));
    let p = ui.painter();
    p.rect_filled(r, 0.0, mix(RED, Color32::from_rgb(0xa8, 0x0f, 0x1f), hot * (1.0 - 0.5 * down)));
    let g = p.layout_no_wrap(label.to_uppercase(), egui::FontId::new(size, cond()), Color32::WHITE);
    p.galley(r.center() - g.size() / 2.0, g, Color32::WHITE);
    if resp.has_focus() {
        ring(p, rect);
    }
    resp.on_hover_cursor(egui::CursorIcon::PointingHand)
}

/// Decode a PNG into a texture, shrunk (nearest) so its longest side is at most 512 px.
fn load_cover(ctx: &egui::Context, path: &str) -> Option<egui::TextureHandle> {
    let mut d = png::Decoder::new(std::io::BufReader::new(std::fs::File::open(path).ok()?));
    d.set_transformations(png::Transformations::EXPAND | png::Transformations::STRIP_16);
    let mut r = d.read_info().ok()?;
    let mut buf = vec![0; r.output_buffer_size()?];
    let info = r.next_frame(&mut buf).ok()?;
    let (w, h) = (info.width as usize, info.height as usize);
    let n = match info.color_type {
        png::ColorType::Rgba => 4,
        png::ColorType::Rgb => 3,
        png::ColorType::GrayscaleAlpha => 2,
        _ => 1,
    };
    let k = (w.max(h) / 512).max(1);
    let (tw, th) = (w / k, h / k);
    let mut px = Vec::with_capacity(tw * th * 4);
    for y in 0..th {
        for x in 0..tw {
            let i = ((y * k) * w + x * k) * n;
            let c = &buf[i..i + n];
            px.extend(match n {
                4 => [c[0], c[1], c[2], c[3]],
                3 => [c[0], c[1], c[2], 255],
                2 => [c[0], c[0], c[0], c[1]],
                _ => [c[0], c[0], c[0], 255],
            });
        }
    }
    Some(ctx.load_texture(path, egui::ColorImage::from_rgba_unmultiplied([tw, th], &px), egui::TextureOptions::LINEAR))
}

const CARD: egui::Vec2 = egui::vec2(250.0, 348.0);

#[derive(PartialEq)]
enum Act {
    None,
    Open,
    Play,
}

/// One library card: click opens the game page; PLAY / SET UP acts directly; Enter (or Start on a controller) on a
/// focused card plays.
fn card(ui: &mut egui::Ui, i: usize, g: &Game, st: Status, cover: Option<&egui::TextureHandle>, grab_focus: bool, played: &str, start: bool) -> Act {
    let ctx = ui.ctx().clone();
    let (rect, resp) = ui.allocate_exact_size(CARD, egui::Sense::click());
    if grab_focus {
        resp.request_focus();
    }
    let t = anim(&ctx, ("card", i), ui.rect_contains_pointer(rect) || resp.has_focus(), 0.14);
    let rect = rect.translate(egui::vec2(0.0, -3.0 * t)); // slight lift
    let p = ui.painter_at(rect.expand(6.0));
    p.rect_filled(rect, 0.0, mix(INK_2, Color32::from_rgb(0x13, 0x13, 0x1c), t));
    let band = 100.0;
    let art = egui::Rect::from_min_max(rect.min, egui::pos2(rect.max.x, rect.max.y - band));
    let title = |size: f32, wrap: f32| p.layout(g.name.clone(), egui::FontId::new(size, cond()), PAPER, wrap);
    if let Some(tx) = cover {
        // Fill the art area, cropping the overflow (centred).
        let ts = tx.size_vec2();
        let s = (art.width() / ts.x).max(art.height() / ts.y);
        let uv = egui::vec2(art.width() / s / ts.x, art.height() / s / ts.y);
        let uv = egui::Rect::from_center_size(egui::pos2(0.5, 0.5), uv);
        p.image(tx.id(), art, uv, mix(Color32::from_gray(215), Color32::WHITE, t));
        let gal = title(22.0, art.width() - 24.0);
        let h = gal.size().y + 16.0;
        p.rect_filled(egui::Rect::from_min_max(egui::pos2(art.min.x, art.max.y - h), art.max), 0.0, Color32::from_black_alpha(190));
        p.galley(egui::pos2(art.min.x + 12.0, art.max.y - h + 8.0), gal, PAPER);
    } else {
        p.rect_filled(art, 0.0, INK_3);
        if g.platform == CTR {
            // Two-screen silhouette (5:3 over 4:3), drawn as a quiet watermark: the platform, not any game art.
            let top = egui::Rect::from_min_size(egui::pos2(art.max.x - 92.0, art.min.y + 18.0), egui::vec2(75.0, 45.0));
            let bottom = egui::Rect::from_min_size(egui::pos2(top.center().x - 30.0, top.max.y + 6.0), egui::vec2(60.0, 45.0));
            let s = egui::Stroke::new(1.5, mix(Color32::from_rgb(0x2c, 0x2a, 0x34), RED_DEEP, t));
            p.rect_stroke(top, 0.0, s, egui::StrokeKind::Inside);
            p.rect_stroke(bottom, 0.0, s, egui::StrokeKind::Inside);
        }
        p.rect_filled(egui::Rect::from_min_size(art.min, egui::vec2(5.0, art.height())), 0.0, RED);
        let gal = title(34.0, art.width() - 40.0);
        let y = art.center().y - gal.size().y / 2.0;
        p.galley(egui::pos2(art.min.x + 22.0, y), gal, PAPER);
    }
    // The red bar above the footer grows from a stub to the full width on hover / focus.
    let by = rect.max.y - band;
    p.rect_filled(egui::Rect::from_min_size(egui::pos2(rect.min.x, by), egui::vec2(28.0 + (rect.width() - 28.0) * t, 3.0)), 0.0, RED_HI);
    // Footer row 1: platform badge + status (icon + words).
    let y1 = by + 22.0;
    let badge = p.layout_no_wrap(g.platform.to_uppercase(), egui::FontId::new(14.0, cond()), Color32::WHITE);
    let br = egui::Rect::from_min_size(egui::pos2(rect.min.x + 12.0, y1 - 11.0), badge.size() + egui::vec2(12.0, 4.0));
    p.rect_filled(br, 0.0, RED);
    p.galley(br.min + egui::vec2(6.0, 2.0), badge, Color32::WHITE);
    let (txt, col, ic) = match st {
        Status::Ready => ("Ready", PAPER, Icon::Check),
        Status::NeedsDisc => ("Set up", RED_HI, Icon::Ring),
        Status::NotPlayable => ("Game exe missing", MUTED, Icon::Cross),
    };
    let sg = p.layout_no_wrap(txt.into(), egui::FontId::proportional(15.0), col);
    let sw = sg.size().x;
    p.galley(egui::pos2(rect.max.x - 12.0 - sw, y1 - sg.size().y / 2.0), sg, col);
    icon(&p, egui::pos2(rect.max.x - 12.0 - sw - 11.0, y1), ic, col);
    // Footer row 1b: playtime, muted.
    let pg = p.layout_no_wrap(played.into(), egui::FontId::proportional(13.0), MUTED);
    p.galley(egui::pos2(rect.min.x + 12.0, y1 + 14.0), pg, MUTED);
    p.rect_stroke(rect, 0.0, egui::Stroke::new(1.0, mix(LINE, RED_HI, t)), egui::StrokeKind::Inside);
    if resp.has_focus() {
        ring(&p, rect);
    }
    // Footer row 2: PLAY (ready) or SET UP (needs a disc).
    let mut act = Act::None;
    if st != Status::NotPlayable {
        let b = egui::Rect::from_min_size(egui::pos2(rect.min.x + 12.0, rect.max.y - 40.0), egui::vec2(rect.width() - 24.0, 28.0));
        let label = if st == Status::Ready { "Play" } else { "Set up" };
        if red_button(ui, b, id(("cardbtn", i)), label, 18.0, false).clicked() {
            act = if st == Status::Ready { Act::Play } else { Act::Open };
        }
    }
    let enter = resp.has_focus() && (start || ctx.input(|i| i.key_pressed(egui::Key::Enter)));
    if act == Act::None && enter {
        act = if st == Status::Ready { Act::Play } else { Act::Open };
    } else if act == Act::None && resp.clicked() && !enter {
        act = Act::Open;
    }
    resp.on_hover_cursor(egui::CursorIcon::PointingHand);
    act
}

/// Gear + "Settings" button (the gear is drawn: the embedded fonts have no gear glyph).
fn gear_button(ui: &mut egui::Ui) -> bool {
    header_button(ui, "SETTINGS", 124.0, 0, |p, c, col| {
        for i in 0..8 {
            let a = i as f32 * std::f32::consts::FRAC_PI_4;
            let d = egui::vec2(a.cos(), a.sin());
            p.line_segment([c + d * 7.0, c + d * 10.5], egui::Stroke::new(3.5, col));
        }
        p.circle_stroke(c, 6.5, egui::Stroke::new(2.5, col));
    })
}

/// A header button: drawn glyph + condensed caps, the gear button's look. `badge` > 0: a red count on its corner.
fn header_button(ui: &mut egui::Ui, label: &str, w: f32, badge: usize, glyph: impl FnOnce(&egui::Painter, egui::Pos2, Color32)) -> bool {
    let (rect, resp) = ui.allocate_exact_size(egui::vec2(w, 38.0), egui::Sense::click());
    let t = anim(ui.ctx(), ("hdr", label), resp.hovered() || resp.has_focus(), 0.12);
    let col = mix(PAPER, RED_HI, t);
    let p = ui.painter();
    p.rect_filled(rect, 0.0, INK_3);
    p.rect_stroke(rect, 0.0, egui::Stroke::new(1.0, mix(LINE, RED_HI, t)), egui::StrokeKind::Inside);
    glyph(p, rect.left_center() + egui::vec2(20.0, 0.0), col);
    let g = p.layout_no_wrap(label.into(), egui::FontId::new(16.0, cond()), col);
    p.galley(egui::pos2(rect.min.x + 40.0, rect.center().y - g.size().y / 2.0), g, col);
    if resp.has_focus() {
        ring(p, rect);
    }
    if badge > 0 {
        let n = p.layout_no_wrap(if badge > 9 { "9+".into() } else { badge.to_string() }, egui::FontId::new(12.0, cond()), PAPER);
        let c = rect.right_top() + egui::vec2(-2.0, 2.0);
        p.circle_filled(c, 9.0f32.max(n.size().x / 2.0 + 4.0), RED);
        p.galley(c - n.size() / 2.0, n, PAPER);
    }
    let resp = if badge > 0 { resp.on_hover_text(format!("{badge} new since you last looked")) } else { resp };
    resp.on_hover_cursor(egui::CursorIcon::PointingHand).clicked()
}

fn grid_row(ui: &mut egui::Ui, label: &str, add: impl FnOnce(&mut egui::Ui)) {
    ui.label(label);
    ui.vertical(|ui| {
        ui.spacing_mut().item_spacing.y = 3.0;
        add(ui)
    });
    ui.end_row();
}

fn grid(id: &str) -> egui::Grid {
    egui::Grid::new(id).num_columns(2).min_col_width(130.0).spacing([10.0, 7.0])
}

/// SMT IV's controls, both engines: a key (press it) and a controller button for each 3DS input, how the pause menu
/// opens, and Reset. `cap`: the input waiting for a key. True when a binding changed.
/// The SMT IV page's HD textures: on/off, the pack in the folder both engines read, and the developer's dump switch.
fn hd_textures_section(ui: &mut egui::Ui, co: &mut CtrOptions, game_dir: &std::path::Path, title: &str) -> bool {
    thread_local! {
        // the folder is walked at most every 2 s, not each frame
        static PACK: std::cell::RefCell<Option<(PathBuf, std::time::Instant, PackInfo)>> = const { std::cell::RefCell::new(None) };
    }
    let folder = ctr_textures_dir(game_dir, title);
    let info = PACK.with(|p| {
        let mut p = p.borrow_mut();
        if !p.as_ref().is_some_and(|(d, at, _)| *d == folder && at.elapsed().as_secs() < 2) {
            *p = Some((folder.clone(), std::time::Instant::now(), pack_info(&folder)));
        }
        p.as_ref().unwrap().2.clone()
    });
    let mut dirty = false;
    heading(ui, "HD TEXTURES");
    grid("ctr_hd").show(ui, |ui| {
        grid_row(ui, "HD textures", |ui| {
            dirty |= ui.checkbox(&mut co.hd_textures, "Use the texture pack").changed();
            hint(ui, "Sharper textures from a pack you add. Both engines read the same folder; off draws the game's own.");
        });
        grid_row(ui, "Pack", |ui| {
            ui.horizontal(|ui| {
                let found = if info.textures == 0 {
                    "No pack in the folder yet".to_string()
                } else {
                    let mb = info.bytes as f64 / (1024.0 * 1024.0);
                    format!("{} \u{b7} {} textures \u{b7} {:.0} MB", info.name.as_deref().unwrap_or("Unnamed pack"), info.textures, mb.max(1.0))
                };
                ui.label(RichText::new(found).size(13.0).color(if info.textures == 0 { MUTED } else { PAPER }));
                if ui.button("Open textures folder").clicked() {
                    let _ = std::fs::create_dir_all(&folder);
                    reveal(&folder, false);
                }
            });
            hint(ui, "Unzip a pack made for this release into this folder: its PNG files and pack.json. It shows at the next PLAY.");
        });
        grid_row(ui, "Dump textures", |ui| {
            ui.horizontal(|ui| {
                dirty |= ui.checkbox(&mut co.dump_textures, "Dump textures").changed();
                tag(ui, "DEVELOPERS", MUTED);
            });
            hint(ui, "Native engine: saves each texture the game draws to data/dump/textures, to repaint for a pack. Slower; leave off to play.");
        });
    });
    dirty
}

fn ctr_controls_section(ui: &mut egui::Ui, co: &mut CtrOptions, cap: &mut Option<&'static str>, msg: &mut Option<String>) -> bool {
    let mut dirty = false;
    let was = *cap; // the key that pressed the button is not the new binding
    heading(ui, "CONTROLS");
    hint(ui, "Keyboard: click a key, then press the one you want (Esc cancels). Both engines use these from the next PLAY.");
    hint(ui, "Changes made in Classic's own menu are replaced by these at each PLAY.");
    ui.add_space(4.0);
    egui::Grid::new("ctr_controls").num_columns(3).min_col_width(130.0).spacing([10.0, 7.0]).show(ui, |ui| {
        ui.label("");
        ui.label(RichText::new("KEYBOARD").family(cond()).color(MUTED).size(13.0).extra_letter_spacing(2.0));
        ui.label(RichText::new("CONTROLLER").family(cond()).color(MUTED).size(13.0).extra_letter_spacing(2.0));
        ui.end_row();
        for &(input, label, default_key, default_pad) in ctr_all() {
            ui.label(label);
            if default_key.is_empty() {
                ui.label(RichText::new(if input == "touch" { "Mouse: left button" } else { "-" }).color(MUTED));
                let mut b = co.button(input);
                if combo(ui, &format!("ctr_pad_{input}"), &mut b, &CTR_PAD_BUTTONS) && b != co.button(input) {
                    match co.bind_ctr_pad(input, &b) {
                        Ok(()) => (*msg, dirty) = (None, true),
                        Err(e) => *msg = Some(e),
                    }
                }
                ui.end_row();
                continue;
            }
            let waiting = *cap == Some(input);
            let shown = if waiting { "press a key...".to_string() } else { ctr_key_label(&co.key(input)).unwrap_or_default() };
            if ui.add(egui::Button::new(shown).min_size(egui::vec2(170.0, 0.0)).selected(waiting)).clicked() {
                *cap = if waiting { None } else { Some(input) };
                *msg = None;
            }
            if default_pad.is_empty() {
                ui.label(RichText::new("Left stick").color(MUTED));
            } else {
                let mut b = co.button(input);
                if combo(ui, &format!("ctr_pad_{input}"), &mut b, &CTR_PAD_BUTTONS) && b != co.button(input) {
                    match co.bind_ctr_pad(input, &b) {
                        Ok(()) => (*msg, dirty) = (None, true),
                        Err(e) => *msg = Some(e),
                    }
                }
            }
            ui.end_row();
        }
    });
    hint(ui, "Touch screen: click the bottom screen with the mouse. Native engine: also move a cursor there with the right stick and touch with the button above, or use a controller's touchpad. While walking the right stick turns the camera (Shin Megami Tensei IV, US): hold the button above to move the cursor instead.");
    hint(ui, "Fast-forward (Native engine): hold the key or button; the game runs faster, without sound.");
    if let Some(m) = msg.as_deref() {
        icon_line(ui, Icon::Cross, RED_HI, m);
    }
    for (a, b) in co.ctr_conflicts() {
        let name = |n: &str| ctr_all().find(|i| i.0 == n).map_or("", |i| i.1);
        icon_line(ui, Icon::Cross, RED_HI, &format!("{} and {} share a key or button: change one", name(a), name(b)));
    }
    if ui.button("Reset to defaults").clicked() {
        co.reset_controls();
        (*cap, *msg, dirty) = (None, None, true);
    }
    grid("ctr_pause").show(ui, |ui| {
        grid_row(ui, "Pause menu", |ui| {
            let (classic, native) = ("Classic: Esc, or Home / Guide on a controller.", "Native: Esc, Guide, or Start + Select together.");
            let (first, second) = if co.engine == "native" { (native, classic) } else { (classic, native) };
            ui.label(first);
            hint(ui, second);
            hint(ui, "Both: F9 / F10 change the screens, F11 is fullscreen.");
        });
        grid_row(ui, "Fast-forward speed", |ui| {
            dirty |= ui.horizontal(|ui| [2u32, 3, 4, 8, 16].map(|n| ui.selectable_value(&mut co.ff_max, n, format!("{n}x")).changed()).contains(&true)).inner;
            hint(ui, "Native engine: up to this many times the normal speed while fast-forward is held, if the PC keeps up.");
        });
        grid_row(ui, "Controller unplugged", |ui| {
            ui.label("Native engine: the game pauses until it is back, or until you press a key or button.");
        });
    });
    if let Some(input) = cap.filter(|_| *cap == was) {
        // a key, or Shift / Ctrl / Alt alone (egui sends those as modifiers only)
        let pressed = ui.input(|i| {
            i.events.iter().find_map(|e| match e {
                egui::Event::Key { key: egui::Key::Escape, pressed: true, .. } => Some(None),
                egui::Event::Key { key, pressed: true, repeat: false, .. } => ctr_key_code(key.name()).map(Some),
                _ => None,
            })
            .or_else(|| [(i.modifiers.shift, "ShiftLeft"), (i.modifiers.ctrl, "ControlLeft"), (i.modifiers.alt, "AltLeft")].into_iter().find(|m| m.0).map(|m| Some(m.1.to_string())))
        });
        match pressed {
            Some(None) => *cap = None, // Esc
            Some(Some(code)) => match co.bind_ctr_key(input, &code) {
                Ok(()) => (*cap, *msg, dirty) = (None, None, true),
                Err(e) => (*cap, *msg) = (None, Some(e)),
            },
            None => {} // nothing yet, or a key the games do not take: keep waiting
        }
    }
    dirty
}

fn video(ui: &mut egui::Ui, s: &mut GameSettings, c: &mut LauncherConfig) -> bool {
    let mut dirty = false;
    heading(ui, "VIDEO");
    grid("video").show(ui, |ui| {
        grid_row(ui, "Renderer", |ui| {
            if combo(ui, "rend", &mut c.renderer, &[("software", "Software"), ("gpu", "GPU")]) {
                if c.renderer != "gpu" {
                    c.resolution = c.resolution.clamp(1, 4);
                }
                dirty = true;
            }
            hint(ui, "GPU: sharper and faster at high resolution (Windows). Software: most compatible.");
        });
        grid_row(ui, "Internal resolution", |ui| {
            let gpu = c.renderer == "gpu";
            let label = if c.resolution == 0 { "Auto".to_string() } else { format!("{}x", c.resolution) };
            egui::ComboBox::from_id_salt("res").selected_text(label).width(170.0).show_ui(ui, |ui| {
                for n in (if gpu { 0 } else { 1 })..=(if gpu { 9 } else { 4 }) {
                    let l = if n == 0 { "Auto".to_string() } else { format!("{n}x") };
                    dirty |= pad::pick(ui, &mut c.resolution, n, l);
                }
            });
            hint(ui, if s.interpolates() { "Not used above 60 FPS (frame interpolation)." } else if gpu { "Multiplies the PS1 resolution; higher is sharper and heavier." } else { "Multiplies the PS1 resolution. Software stops at 4x; GPU goes higher." });
        });
        grid_row(ui, "Precise 3D", |ui| {
            dirty |= ui.checkbox(&mut s.pgxp, "PGXP").changed();
            hint(ui, "Steadier 3D: no wobble or swimming textures when the camera moves. Resolution 2x or more.");
        });
        grid_row(ui, "Texture filtering", |ui| {
            dirty |= combo(ui, "tf", &mut s.texture_filter, &[("off", "Off (original)"), ("smooth", "Smooth"), ("smooth_mip", "Smooth + distance")]);
            hint(ui, "Softer 3D textures: roofs, bushes and far detail stop shimmering. Resolution 2x or more; sprites and text stay sharp.");
        });
        grid_row(ui, "True colour", |ui| {
            dirty |= ui.checkbox(&mut s.true_color, "Full colour depth").changed();
            hint(ui, "Smooth gradients without the PS1's dither pattern. GPU renderer at 2x or more.");
        });
        grid_row(ui, "VSync", |ui| {
            dirty |= ui.checkbox(&mut s.vsync, "Sync to the monitor").changed();
            hint(ui, "No tearing. Above 60 FPS it also paces the in-between pictures to your monitor's refresh rate.");
        });
        grid_row(ui, "Frame rate", |ui| {
            ui.horizontal(|ui| {
                for f in [30, 60, 90, 120] {
                    dirty |= ui.selectable_value(&mut s.fps, f, format!("{f}")).changed();
                }
                dirty |= ui.selectable_value(&mut s.fps, FPS_DISPLAY, "Display (match monitor)").changed();
            });
            hint(ui, if s.fps == FPS_DISPLAY { "Your monitor's refresh rate (144 Hz...), interpolated: experimental." } else if matches!(s.fps, 30 | 90) { "30 and 90 currently run at 60. 90/120 interpolate between frames: experimental." } else { "90/120 interpolate between frames: experimental, may show glitches." });
        });
        ui.horizontal(|ui| {
            ui.label("Widescreen");
            tag(ui, "EXPERIMENTAL", RED_HI);
        });
        ui.vertical(|ui| {
            ui.spacing_mut().item_spacing.y = 3.0;
            dirty |= combo(ui, "ws", &mut s.widescreen, &[("off", "Off (4:3)"), ("16:9", "16:9"), ("21:9", "21:9")]);
            hint(ui, "Wider 3D view; some sprites and fades may glitch. 4:3 recommended.");
        });
        ui.end_row();
        grid_row(ui, "Room edges", |ui| {
            dirty |= combo(ui, "wse", &mut s.widescreen_edges, &[("off", "Black"), ("glow", "Soft glow")]);
            hint(ui, if s.widescreen == "off" { "Only with widescreen on." } else { "The empty black beside a room, at the sides of the screen." });
        });
        grid_row(ui, "Movies", |ui| {
            dirty |= combo(ui, "fmv", &mut s.fmv_fill, &[("off", "Side bars (4:3)"), ("zoom", "Zoom (crop top/bottom)"), ("stretch", "Stretch")]);
            hint(ui, if s.widescreen == "off" { "Only with widescreen on." } else { "How movies fill the widescreen window." });
        });
        grid_row(ui, "Movie quality", |ui| {
            dirty |= combo(ui, "fmvq", &mut s.fmv_quality, &[("enhanced", "Enhanced"), ("original", "Original (PS1)")]);
            hint(ui, "Enhanced: smoother colour, less blocky, sharper when enlarged. Original: as on the PS1.");
        });
        grid_row(ui, "Window mode", |ui| dirty |= combo(ui, "wm", &mut s.window_mode, &[("windowed", "Windowed"), ("fullscreen", "Fullscreen"), ("borderless", "Borderless")]));
    });
    dirty
}

fn audio_general(ui: &mut egui::Ui, s: &mut GameSettings, c: &mut LauncherConfig) -> bool {
    let mut dirty = false;
    heading(ui, "AUDIO");
    grid("audio").show(ui, |ui| {
        grid_row(ui, "Volume", |ui| {
            ui.horizontal(|ui| {
                let mut v = s.volume as f32;
                if ui.add(egui::Slider::new(&mut v, 0.0..=100.0).integer()).changed() {
                    s.volume = v as u32;
                    dirty = true;
                }
                dirty |= ui.checkbox(&mut s.mute, "Mute").changed();
            });
        });
    });
    heading(ui, "GENERAL");
    grid("general").show(ui, |ui| {
        grid_row(ui, "Save folder", |ui| {
            dirty |= path_row(ui, &mut s.save_dir, true, PathState::NotSet, "default location", || rfd::FileDialog::new().pick_folder());
        });
        grid_row(ui, "Game executable", |ui| {
            let auto = if find_game_exe(c).is_some() { PathState::Found } else { PathState::Missing };
            dirty |= path_row(ui, &mut c.game_exe, false, auto, "auto: next to the launcher", || rfd::FileDialog::new().pick_file());
        });
        grid_row(ui, "", |ui| dirty |= ui.checkbox(&mut s.pause_on_focus_loss, "Pause when unfocused").changed());
        grid_row(ui, "", |ui| dirty |= ui.checkbox(&mut s.autosave, "Autosave on a new map, every 5 minutes and on quit (Persona 2)").changed());
        grid_row(ui, "", |ui| dirty |= ui.checkbox(&mut s.show_status_icons, "Show status icons (F1-F4, fast-forward)").changed());
        grid_row(ui, "Achievements", |ui| {
            dirty |= combo(ui, "p2_ach", &mut s.achievements, ACH_MODES);
            hint(ui, "Persona 2. No pop-up: unlocked and listed here, nothing shown in the game. Off: nothing is tracked.");
        });
        grid_row(ui, "", |ui| {
            dirty |= ui.checkbox(&mut s.native, "Native code (recompiled)").on_hover_text(
                "Built from your own disc on this PC the first time you play (about a minute at most), then cached. Off = interpreter.").changed()
        });
        grid_row(ui, "", |ui| dirty |= ui.checkbox(&mut c.check_updates, "Check for updates on start").changed());
        grid_row(ui, "", |ui| dirty |= ui.checkbox(&mut c.reduce_motion, "Reduce motion").changed());
    });
    dirty
}

/// Game page: totals, per-version split and the latest sessions; reset asks first.
fn playtime_section(ui: &mut egui::Ui, pt: Option<&playtime::GameStats>, now: u64, tz: i64, confirm: &mut bool, all: &mut bool, reset: &mut bool) {
    use playtime::{clock, fmt_dur, rel_date};
    heading(ui, "PLAYTIME");
    let Some(p) = pt.filter(|p| !p.recent.is_empty()) else {
        hint(ui, "No sessions yet. Time is counted while the game is open.");
        return;
    };
    let t = &p.total;
    let when = |ts: u64| if ts == 0 { "-".to_string() } else { rel_date(ts, now, tz) };
    grid("pt").show(ui, |ui| {
        let avg = if t.sessions > 0 { t.secs / t.sessions as u64 } else { 0 };
        for (k, v) in [
            ("Total time", fmt_dur(t.secs)),
            ("Sessions", t.sessions.to_string()),
            ("Average session", fmt_dur(avg)),
            ("Longest session", fmt_dur(t.longest)),
            ("First played", when(t.first)),
            ("Last played", when(t.last)),
        ] {
            grid_row(ui, k, |ui| {
                ui.label(v);
            });
        }
        for (serial, s) in p.discs.iter().filter(|(_, s)| s.sessions > 0) {
            let region = crate::disc::Region::of(serial).label();
            let label = if serial.is_empty() { "Unknown disc".to_string() } else { format!("{region} ({serial})") };
            grid_row(ui, &label, |ui| {
                ui.label(format!("{} \u{b7} {} session{}", fmt_dur(s.secs), s.sessions, if s.sessions == 1 { "" } else { "s" }));
            });
        }
    });
    if t.short > 0 {
        hint(ui, &format!("{} quick quit{} under {} s not counted.", t.short, if t.short == 1 { "" } else { "s" }, playtime::MIN_SECS));
    }
    ui.add_space(2.0);
    ui.label(RichText::new("Recent sessions").color(MUTED));
    let shown = if *all { p.recent.len() } else { 8 };
    egui::Grid::new("recent").num_columns(3).spacing([16.0, 3.0]).show(ui, |ui| {
        for s in p.recent.iter().rev().take(shown) {
            ui.label(format!("{} \u{b7} {}", rel_date(s.start, now, tz), clock(s.start, tz)));
            ui.label(fmt_dur(s.secs));
            let tag = playtime::tag(&s.serial);
            let note = match (s.secs < playtime::MIN_SECS, s.ok) {
                (true, _) => "quick quit",
                (_, false) => "ended with an error",
                _ => "",
            };
            ui.label(RichText::new(format!("{tag} {note}").trim()).size(13.0).color(if s.ok { MUTED } else { RED_HI }));
            ui.end_row();
        }
    });
    if p.recent.len() > 8 && ui.button(if *all { "Show fewer" } else { "Show all" }).clicked() {
        *all = !*all;
    }
    ui.add_space(4.0);
    ui.horizontal(|ui| {
        if !*confirm {
            *confirm = ui.button("Reset playtime...").clicked();
        } else {
            ui.label(RichText::new("Erase all playtime for this game?").color(RED_HI));
            *reset = ui.button("Yes, reset").clicked();
            let cancel = ui.button("Cancel");
            pad::safe(&cancel);
            if cancel.clicked() {
                *confirm = false;
            }
        }
    });
}

/// A file problem on the achievements screens: cross + red words that wrap (they carry a path).
fn problem_line(ui: &mut egui::Ui, e: &str) {
    ui.horizontal_top(|ui| {
        ui.spacing_mut().item_spacing.x = 5.0;
        let (r, _) = ui.allocate_exact_size(egui::vec2(12.0, 16.0), egui::Sense::hover());
        icon(ui.painter(), r.center(), Icon::Cross, RED_HI);
        ui.add(egui::Label::new(RichText::new(e).size(13.0).color(RED_HI)).wrap());
    });
}

/// Flat progress bar: ink track, red fill, square ends like the rest of the launcher.
fn paint_bar(p: &egui::Painter, r: egui::Rect, frac: f32) {
    p.rect_filled(r, 0.0, INK_3);
    p.rect_filled(egui::Rect::from_min_size(r.min, egui::vec2(r.width() * frac.clamp(0.0, 1.0), r.height())), 0.0, RED);
}

fn pct(p: &achievements::Progress) -> String {
    format!("{:.0}%", p.frac() * 100.0)
}

/// The latest unlock as "Title, 3 days ago".
fn latest(p: &achievements::Progress, now: u64, tz: i64) -> Option<String> {
    p.rows().first().and_then(|(d, t)| t.map(|t| format!("{}, {}", d.title, playtime::rel_date(t, now, tz))))
}

/// The game page's achievements block: count, bar, latest unlock, and "View all". True when that is clicked.
fn achievements_section(ui: &mut egui::Ui, p: Option<&achievements::Progress>, now: u64, tz: i64) -> bool {
    heading(ui, "ACHIEVEMENTS");
    let Some(p) = p.filter(|p| p.total() > 0) else {
        hint(ui, "This game has no achievements yet.");
        return false;
    };
    let mut open = false;
    ui.horizontal(|ui| {
        ui.label(format!("{} of {} unlocked", p.done(), p.total()));
        let (r, _) = ui.allocate_exact_size(egui::vec2(220.0, 18.0), egui::Sense::hover());
        paint_bar(ui.painter(), egui::Rect::from_center_size(r.center(), egui::vec2(r.width(), 6.0)), p.frac());
        ui.label(RichText::new(pct(p)).color(MUTED));
        ui.add_space(6.0);
        open = ui.button(caps("View all", 15.0)).clicked();
    });
    if let Some(l) = latest(p, now, tz) {
        hint(ui, &format!("Latest: {l}"));
    }
    if let Some(e) = &p.problem {
        problem_line(ui, e);
    }
    open
}

/// One overview line: the game, its latest unlock, percentage and bar. Clicked = open the game's list.
fn ach_game_row(ui: &mut egui::Ui, p: &achievements::Progress, now: u64, tz: i64) -> egui::Response {
    let any = p.total() > 0;
    let (rect, resp) = ui.allocate_exact_size(egui::vec2(ui.available_width(), 72.0), if any { egui::Sense::click() } else { egui::Sense::hover() });
    let t = anim(ui.ctx(), ("achrow", p.game), any && (ui.rect_contains_pointer(rect) || resp.has_focus()), 0.12);
    let pt = ui.painter();
    pt.rect_filled(rect, 0.0, mix(INK_2, Color32::from_rgb(0x13, 0x13, 0x1c), t));
    pt.rect_stroke(rect, 0.0, egui::Stroke::new(1.0, mix(LINE, RED_HI, t)), egui::StrokeKind::Inside);
    let name = pt.layout_no_wrap(p.name.into(), egui::FontId::new(22.0, cond()), if any { PAPER } else { MUTED });
    pt.galley(rect.min + egui::vec2(18.0, 13.0), name, PAPER);
    let sub = if !any {
        "No achievements yet".to_string()
    } else {
        let mut s = format!("{} of {} unlocked", p.done(), p.total());
        if let Some(l) = latest(p, now, tz) {
            s += &format!("  \u{b7}  latest: {l}");
        }
        s
    };
    let sub = pt.layout(sub, egui::FontId::proportional(14.0), MUTED, rect.width() - 300.0);
    pt.galley(rect.min + egui::vec2(18.0, 44.0), sub, MUTED);
    if any {
        let right = rect.max.x - 18.0;
        let big = pt.layout_no_wrap(pct(p), egui::FontId::new(24.0, cond()), PAPER);
        pt.galley(egui::pos2(right - big.size().x, rect.min.y + 11.0), big, PAPER);
        paint_bar(pt, egui::Rect::from_min_max(egui::pos2(right - 220.0, rect.max.y - 22.0), egui::pos2(right, rect.max.y - 16.0)), p.frac());
    }
    if resp.has_focus() {
        ring(pt, rect);
    }
    if any { resp.on_hover_cursor(egui::CursorIcon::PointingHand) } else { resp }
}

/// One achievement: badge (red with a check once unlocked, a lock before), title, description, and when.
fn ach_row(ui: &mut egui::Ui, d: &achievements::Def, when: Option<u64>, now: u64, tz: i64) {
    let secret = d.hidden && when.is_none();
    let (title, desc) = if secret { ("Hidden achievement", "Its details show once you unlock it.") } else { (d.title.as_str(), d.description.as_str()) };
    let w = ui.available_width();
    let date_w = 150.0;
    let (fg, sub) = if when.is_some() { (PAPER, Color32::from_rgb(0xb9, 0xb5, 0xbd)) } else { (MUTED, MUTED) };
    let tg = ui.painter().layout(title.into(), egui::FontId::new(19.0, cond()), fg, w - 76.0 - date_w);
    let dg = ui.painter().layout(desc.into(), egui::FontId::proportional(14.0), sub, w - 76.0 - date_w);
    let h = (14.0 + tg.size().y + 3.0 + dg.size().y + 14.0).max(68.0);
    let (rect, resp) = ui.allocate_exact_size(egui::vec2(w, h), egui::Sense::focusable_noninteractive()); // the focus scrolls the list
    let p = ui.painter();
    if when.is_some() {
        p.rect_filled(rect, 0.0, INK_2);
    }
    p.line_segment([rect.left_bottom(), rect.right_bottom()], egui::Stroke::new(1.0, LINE));
    let badge = egui::Rect::from_center_size(egui::pos2(rect.min.x + 34.0, rect.center().y), egui::vec2(40.0, 40.0));
    if when.is_some() {
        p.rect_filled(badge, 0.0, RED);
        icon_s(p, badge.center(), Icon::Check, Color32::WHITE, 1.8);
    } else {
        p.rect_filled(badge, 0.0, INK_3);
        p.rect_stroke(badge, 0.0, egui::Stroke::new(1.0, LINE), egui::StrokeKind::Inside);
        icon_s(p, badge.center() + egui::vec2(0.0, -1.0), Icon::Lock, MUTED, 1.4);
    }
    let x = rect.min.x + 68.0;
    let y = rect.center().y - (tg.size().y + 3.0 + dg.size().y) / 2.0;
    let th = tg.size().y;
    p.galley(egui::pos2(x, y), tg, fg);
    p.galley(egui::pos2(x, y + th + 3.0), dg, sub);
    if let Some(ts) = when {
        let g = p.layout_no_wrap(format!("Unlocked {}", playtime::rel_date(ts, now, tz)), egui::FontId::proportional(14.0), sub);
        p.galley(egui::pos2(rect.max.x - 18.0 - g.size().x, rect.center().y - g.size().y / 2.0), g, sub);
        resp.clone().on_hover_text(format!("{} at {}", playtime::rel_date(ts, now, tz), playtime::clock(ts, tz)));
    }
    if resp.has_focus() {
        ring(&ui.painter().with_clip_rect(ui.clip_rect().expand(4.0)), rect.shrink(2.0));
    }
}

impl App {
    fn load_ach(&mut self) {
        let dir = achievements::defs_dir();
        self.ach = achievements::GAMES.iter().map(|(g, _)| achievements::load(g, &dir, &achievements::save_dirs(g, &self.settings.save_dir))).collect();
    }

    /// Opens the achievements page on `sel` (None = overview); Back returns to `back`.
    fn open_ach(&mut self, ctx: &egui::Context, sel: Option<&'static str>, back: Page) {
        self.load_ach();
        let seen = achievements::newest(&self.ach);
        if seen > self.cfg.ach_seen {  // the header badge goes once the page has shown them
            self.cfg.ach_seen = seen;
            if let Err(e) = save_launcher(&self.cfg) {
                self.error = Some(format!("Could not save settings: {e}"));
            }
        }
        (self.ach_sel, self.ach_back, self.ach_overview) = (sel, back, false);
        self.error = None;
        self.go(ctx, Page::Achievements);
    }

    /// Back / Esc: a game's achievements opened from the overview go back to it, everything else to where it came from.
    fn back(&mut self, ctx: &egui::Context) {
        self.error = None;
        let to = match self.page {
            Page::Achievements if self.ach_sel.is_some() && self.ach_overview => {
                self.ach_sel = None;
                Page::Achievements
            }
            Page::Achievements => self.ach_back,
            _ => Page::Library,
        };
        self.go(ctx, to);
        self.dir = -1.0;
    }

    fn achievements_page(&mut self, ui: &mut egui::Ui) {
        let (now, tz) = (playtime::now(), self.tz);
        let mut open = None;
        match self.ach_sel.and_then(|g| self.ach.iter().find(|p| p.game == g)) {
            None => {
                ui.label(RichText::new("ACHIEVEMENTS").family(cond()).size(26.0).extra_letter_spacing(2.0));
                let (d, t) = self.ach.iter().fold((0, 0), |a, p| (a.0 + p.done(), a.1 + p.total()));
                ui.label(RichText::new(if t > 0 { format!("{d} of {t} unlocked across your games") } else { "No game has achievements yet.".into() }).color(MUTED));
                ui.add_space(6.0);
                egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
                    ui.spacing_mut().item_spacing.y = 10.0;
                    for p in &self.ach {
                        if ach_game_row(ui, p, now, tz).clicked() {
                            open = Some(p.game);
                        }
                    }
                    pad::follow(ui);
                });
            }
            Some(p) => {
                ui.horizontal(|ui| {
                    ui.label(RichText::new(p.name).family(cond()).size(26.0).extra_letter_spacing(2.0));
                    ui.add_space(6.0);
                    ui.label(RichText::new("ACHIEVEMENTS").family(cond()).size(18.0).color(RED_HI));
                });
                if p.total() > 0 {
                    ui.horizontal(|ui| {
                        ui.label(RichText::new(format!("{} of {} unlocked", p.done(), p.total())).family(cond()).size(19.0));
                        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                            ui.label(RichText::new(pct(p)).family(cond()).size(19.0));
                        });
                    });
                    let (r, _) = ui.allocate_exact_size(egui::vec2(ui.available_width(), 8.0), egui::Sense::hover());
                    paint_bar(ui.painter(), r, p.frac());
                    let left = p.rows().iter().filter(|r| r.0.hidden && r.1.is_none()).count();
                    if left > 0 {
                        hint(ui, &format!("{left} hidden achievement{} still to find.", if left == 1 { "" } else { "s" }));
                    }
                } else {
                    hint(ui, "This game has no achievements yet.");
                }
                if let Some(e) = &p.problem {
                    problem_line(ui, e);
                }
                ui.add_space(8.0);
                egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
                    ui.spacing_mut().item_spacing.y = 0.0;
                    for (d, when) in p.rows() {
                        ach_row(ui, d, when, now, tz);
                    }
                    pad::follow(ui);
                });
            }
        }
        if let Some(g) = open {
            (self.ach_sel, self.ach_overview) = (Some(g), true);
            let ctx = ui.ctx().clone();
            self.go(&ctx, Page::Achievements);
        }
    }

    fn library(&mut self, ui: &mut egui::Ui) -> Option<(usize, Act)> {
        let ready = self.cfg.games.iter().filter(|g| status(&self.cfg, g) == Status::Ready).count();
        let n = self.cfg.games.len();
        ui.horizontal(|ui| {
            heading(ui, "LIBRARY");
            ui.add_space(6.0);
            ui.label(RichText::new(format!("{n} game{} \u{b7} {ready} ready", if n == 1 { "" } else { "s" })).color(MUTED));
        });
        let gap = 14.0;
        let cols = (((ui.available_width() + gap) / (CARD.x + gap)) as usize).max(1);
        let ctx = ui.ctx().clone();
        let mut out = None;
        let (now, tz, start) = (playtime::now(), self.tz, self.pad.start());
        ui.add_space(3.0);
        egui::Grid::new("lib").spacing([gap, gap]).show(ui, |ui| {
            for (i, g) in self.cfg.games.iter().enumerate() {
                if !g.cover.is_empty() {
                    self.covers.entry(g.cover.clone()).or_insert_with(|| load_cover(&ctx, &g.cover));
                }
                let tex = self.covers.get(&g.cover).and_then(Option::as_ref);
                let st = status(&self.cfg, g);
                let prepared = self.cfg.ctr.engine != "native" || g.platform == CTR && ctr_prepared(&ctr_dir(&ctr_image_title(g, &self.cfg.disc_cache)));
                let line = setup_note(g, st, prepared).map_or_else(|| playtime::card_line(self.play.games.get(&g.name), now, tz), String::from);
                let a = card(ui, i, g, st, tex, i == 0 && std::mem::take(&mut self.focus_first), &line, start);
                if a != Act::None {
                    out = Some((i, a));
                }
                if (i + 1) % cols == 0 {
                    ui.end_row();
                }
            }
        });
        out
    }

    fn select(&mut self, i: usize) {
        self.sel = i;
        // text speed, encounters, battle speed, movies and loading are per game: re-read them for this game's serials.
        let g = GameSettings::from_value(&self.doc, &self.cfg.games[i].serials);
        let s = &mut self.settings;
        (s.text_speed, s.encounter_rate, s.battle_speed, s.skip_fmv, s.fast_loading) =
            (g.text_speed, g.encounter_rate, g.battle_speed, g.skip_fmv, g.fast_loading);
        self.capture = None;
        self.confirm_reset = false;
        self.imp = Default::default();
    }

    fn go(&mut self, ctx: &egui::Context, page: Page) {
        self.dir = if page == Page::Library { -1.0 } else { 1.0 };
        self.t0 = ctx.input(|i| i.time);
        self.page = page;
    }

    /// Returns (dirty, play).
    fn game_page(&mut self, ui: &mut egui::Ui) -> (bool, bool) {
        let mut dirty = false;
        let s = &mut self.settings;
        let (cap, hk_msg) = (&mut self.capture, &mut self.hk_msg);
        let (cache, g, scale, co) = (&mut self.cfg.disc_cache, &mut self.cfg.games[self.sel], &mut self.cfg.ctr_scale, &mut self.cfg.ctr);
        let (report_msg, mut report) = (&self.report_msg, false);
        let ctr = g.platform == CTR;
        let (ctx, scanning, found, secs) = (ui.ctx().clone(), self.scanning, &self.found, self.scan_secs);
        let (mut find, mut folder) = (false, None);
        let name = g.name.clone();
        let (pt, now, tz) = (self.play.games.get(&name), playtime::now(), self.tz);
        let (confirm, all) = (&mut self.confirm_reset, &mut self.all_sessions);
        let imp = &mut self.imp;
        let mut reset = false;
        let ach_game = achievements::game_of(g);
        let (ach, mut view_ach) = (self.ach.iter().find(|p| Some(p.game) == ach_game), false);
        ui.horizontal(|ui| {
            ui.label(RichText::new(name.clone()).family(cond()).size(26.0).extra_letter_spacing(2.0));
            ui.add_space(6.0);
            ui.label(RichText::new(g.platform.to_uppercase()).family(cond()).size(18.0).color(RED_HI));
        });
        let mut area = egui::ScrollArea::vertical().max_height(ui.available_height() - 66.0).auto_shrink([false, false]);
        if let Some(y) = self.shot.as_ref().and_then(|_| arg("--scroll")).and_then(|y| y.parse().ok()) {
            area = area.vertical_scroll_offset(y); // hidden `--scroll <px>`: screenshots of the lower part
        }
        let ctr_title = ctr.then(|| ctr_image_title(g, cache));
        let title_dir = ctr_title.as_deref().map(ctr_dir);
        area.show(ui, |ui| {
            if let Some(dir) = &title_dir {
                // First-run checklist: gone once the image is set and the game was prepared here.
                let image = path_state(g.discs.get("en").map_or("", String::as_str), false) == PathState::Found;
                let native = co.engine == "native"; // Classic needs no preparation
                let prepared = !native || ctr_prepared(dir);
                if !(image && prepared) {
                    heading(ui, "FIRST TIME");
                    step(ui, image, "Pick your own cartridge image", "Find my discs looks in Downloads, Documents and Desktop. Or Browse below.");
                    if native {
                        step(ui, prepared, "PLAY prepares the game for this PC", "Once, about 15 s, nothing to install. A bar shows the progress; Cancel stops it.");
                    }
                    step(ui, false, "Play", "Later PLAYs start in a moment. Saves stay on this PC.");
                    ui.add_space(6.0);
                }
            }
            heading(ui, if ctr { "GAME IMAGE" } else { "DISCS" });
            let slots = game_slots(g);
            hint(ui, &if ctr {
                let regions: Vec<_> = g.serials.iter().map(|s| disc::Region::of(s).label()).collect();
                format!("The .3ds or .cci of your own {name} cartridge: {} release, decrypted.", regions.join(" or "))
            } else if slots.len() > 1 {
                format!("Pick the .cue or .chd of your own {name} disc image (Japanese and/or US release). The Language option below chooses which disc boots.")
            } else {
                format!("Pick the .cue or .chd of your own {name} disc image (Japanese release).")
            });
            ui.add_space(2.0);
            ui.horizontal(|ui| {
                find = ui.add_enabled(!scanning, egui::Button::new(caps("Find my discs", 15.0))).clicked();
                if ui.add_enabled(!scanning, egui::Button::new("Search a folder...")).clicked() {
                    folder = rfd::FileDialog::new().pick_folder();
                }
                if scanning {
                    ui.label(RichText::new("Searching Downloads, Documents and Desktop...").size(13.0).color(MUTED));
                }
            });
            for f in found.iter().filter(|f| f.game == self.sel) {
                let promo = disc::PROMO_SERIALS.contains(&f.disc.serial.as_str());
                let title = disc::ctr_title(&f.disc.serial).map_or(name.as_str(), |t| t.0);
                let t = format!("{} \u{2014} {} ({}){}", title, disc::Region::of(&f.disc.serial).label(), f.disc.serial, if promo { " \u{b7} Disc 2 promo, not the game disc" } else { "" });
                let other = !g.serials.contains(&f.disc.serial); // another 3DS title
                let ok = f.disc.problem.is_none() && !other;
                let ic = if !ok { Icon::Cross } else if promo { Icon::Ring } else { Icon::Check };
                let t = match (other, ok) {
                    (true, _) => format!("{t} \u{b7} not supported yet"),
                    (_, true) => t,
                    _ => format!("{t} \u{b7} {}", if ctr { "damaged" } else { "incomplete" }),
                };
                icon_line(ui, ic, if ok { PAPER } else if other { MUTED } else { RED_HI }, &t).on_hover_text(f.path.to_string_lossy());
            }
            match (scanning, secs, found.iter().any(|f| f.game == self.sel)) {
                (false, Some(s), false) => hint(ui, &format!("No {} found ({s:.1} s). Use Search a folder, or Browse below.", if ctr { "image" } else { "disc" })),
                (false, Some(s), true) => hint(ui, &format!("Searched in {s:.1} s. {} filled in.", if ctr { "An empty image field was" } else { "Empty disc fields were" })),
                _ => {}
            }
            ui.add_space(2.0);
            grid("discs").show(ui, |ui| {
                for (code, label) in [("ja", "Japanese disc"), ("en", "English disc")].into_iter().filter(|(c, _)| slots.contains(c)) {
                    grid_row(ui, if ctr { "Cartridge image" } else { label }, |ui| {
                        let mut p = g.discs.get(code).cloned().unwrap_or_default();
                        let pick = || if ctr { rfd::FileDialog::new().add_filter("3DS cartridge image", &["3ds", "cci"]).pick_file() } else { rfd::FileDialog::new().add_filter("Disc image", &["cue", "chd", "iso"]).pick_file() };
                        let v = (path_state(&p, false) == PathState::Found).then(|| {
                            let r = disc::identify_cached(cache, std::path::Path::new(p.trim().trim_matches('"')));
                            disc::verdict(g, code, &r)
                        });
                        if path_row_v(ui, &mut p, false, PathState::NotSet, "not set", v, pick) {
                            g.discs.insert(code.into(), p);
                            dirty = true;
                        }
                    });
                }
            });
            if let Some(dir) = &title_dir {
                heading(ui, "ENGINE");
                grid("ctr_engine_g").show(ui, |ui| {
                    grid_row(ui, "Engine", |ui| {
                        ui.horizontal(|ui| {
                            dirty |= combo(ui, "ctr_engine", &mut co.engine, &[("classic", "Classic"), ("native", "Native (new)")]);
                            if co.engine == "native" {
                                tag(ui, "IN PROGRESS", MUTED);
                            }
                        });
                        hint(ui, if co.engine != "native" {
                            "The tested way to play. Native is PersonaRM's own runtime: try it any time, saves are shared by both."
                        } else {
                            "PersonaRM's own runtime, still growing. Saves are shared by both."
                        });
                    });
                });
                heading(ui, "DISPLAY");
                grid("ctr_display").show(ui, |ui| {
                    grid_row(ui, "Window scale", |ui| {
                        dirty |= ui.horizontal(|ui| (0..=4u32).map(|n| ui.selectable_value(scale, n, if n == 0 { "Default".to_string() } else { format!("{n}x") }).changed()).fold(false, |a, b| a | b)).inner;
                        hint(ui, "Size of the window (both screens). Fullscreen: F11 in the game.");
                    });
                    grid_row(ui, "Screens", |ui| {
                        let mut layouts = vec![("auto", "Auto"), ("stacked", "Top over bottom"), ("side_by_side", "Side by side"), ("large_top", "Big top, small bottom"), ("top_only", "Top screen only")];
                        if co.engine == "native" || co.layout == "single" {
                            layouts.push(("single", "Single screen"));
                        }
                        dirty |= combo(ui, "ctr_layout", &mut co.layout, &layouts);
                        if co.layout == "single" {
                            hint(ui, if co.engine == "native" { "The top screen fills the window; the bottom one sits in a corner. A key or button (Controls, below) hides it." } else { "Single screen needs the Native engine: Classic shows a big top screen with the small bottom one beside it." });
                        }
                        hint(ui, if co.engine == "native" { "Auto: single screen with widescreen, else top over bottom. F9 / F10 in the game change it until the next PLAY." } else { "Auto: top screen only with widescreen, else both. F9 / F10 in the game change it until the next PLAY." });
                    });
                    if co.engine == "native" && (co.layout == "single" || co.layout == "auto" && co.widescreen != "off") {
                        grid_row(ui, "Bottom screen", |ui| {
                            ui.horizontal(|ui| {
                                dirty |= combo(ui, "ctr_overlay_size", &mut co.overlay_size, &[("small", "Small"), ("medium", "Medium"), ("large", "Large")]);
                                dirty |= combo(ui, "ctr_overlay_corner", &mut co.overlay_corner, &[("bottom_right", "Bottom right"), ("bottom_left", "Bottom left"), ("top_right", "Top right"), ("top_left", "Top left")]);
                            });
                        });
                    }
                    grid_row(ui, "Internal resolution", |ui| {
                        egui::ComboBox::from_id_salt("ctr_res").selected_text(format!("{}x", co.resolution)).width(170.0).show_ui(ui, |ui| {
                            for n in 1..=8u32 {
                                dirty |= pad::pick(ui, &mut co.resolution, n, format!("{n}x"));
                            }
                        });
                        hint(ui, "Times the console's resolution the 3D is drawn at. 3x is the default; higher costs more GPU.");
                    });
                    grid_row(ui, "Movies", |ui| {
                        dirty |= combo(ui, "ctr_movies", &mut co.movie_filter, &[("sharp", "Sharp"), ("smooth", "Smooth"), ("off", "Off (square pixels)")]);
                        hint(ui, "The movies are small pictures enlarged to the internal resolution. Sharp: smooth with crisp edges. Native engine, GPU renderer.");
                    });
                });
                heading(ui, "ENHANCEMENTS");
                if ctr_title.as_deref() != Some(SMT4_TITLE) {
                    hint(ui, "Only for the US release of Shin Megami Tensei IV for now.");
                } else {
                    hint(ui, "All off by default. They apply at the next PLAY; no new preparation is needed.");
                    grid("ctr_enh").show(ui, |ui| {
                        grid_row(ui, "Widescreen", |ui| {
                            dirty |= combo(ui, "ctr_ws", &mut co.widescreen, &[("off", "Off (5:3)"), ("16:9", "16:9"), ("21:9", "21:9")]);
                            hint(ui, "A wider 3D view, nothing stretched. Shows from the next scene change.");
                        });
                        let mult = |ui: &mut egui::Ui, v: &mut u32| ui.horizontal(|ui| [1u32, 2, 3, 5].map(|n| ui.selectable_value(v, n, if n == 1 { "Off".to_string() } else { format!("x{n}") }).changed()).contains(&true)).inner;
                        grid_row(ui, "EXP", |ui| {
                            dirty |= mult(ui, &mut co.exp);
                            hint(ui, "EXP from battles, for the hero and the demons.");
                        });
                        grid_row(ui, "Macca", |ui| {
                            dirty |= mult(ui, &mut co.macca);
                            hint(ui, "Macca gained; spending is unchanged.");
                        });
                        grid_row(ui, "Negotiation", |ui| {
                            dirty |= ui.checkbox(&mut co.easy_recruit, "Easy recruit").changed();
                            hint(ui, "Every negotiation goes your way. Demons still ask for things.");
                        });
                    });
                }
                dirty |= hd_textures_section(ui, co, dir, ctr_title.as_deref().unwrap_or_default());
                heading(ui, "ACHIEVEMENT TRACKING");
                grid("ctr_ach").show(ui, |ui| {
                    grid_row(ui, "Achievements", |ui| {
                        dirty |= combo(ui, "ctr_ach", &mut co.achievements, ACH_MODES);
                        hint(ui, "Both 3DS games, Native engine. No pop-up: unlocked and listed, nothing shown in the game. Off: nothing is tracked.");
                    });
                });
                heading(ui, "SOUND");
                grid("ctr_sound").show(ui, |ui| {
                    grid_row(ui, "Sound", |ui| {
                        dirty |= ui.checkbox(&mut s.mute, "Mute").changed();
                        hint(ui, "The same switch as under Settings: it mutes every game.");
                    });
                });
                if ctr_title.as_deref() == Some(SMT4_TITLE) {
                    heading(ui, "CAMERA");
                    grid("ctr_camera").show(ui, |ui| {
                        grid_row(ui, "Free camera", |ui| {
                            dirty |= ui.checkbox(&mut co.free_camera, "Turn and tilt the camera while walking").changed();
                            hint(ui, "Native engine: with the right stick, or with the mouse while its right button is held. B centres the view as usual.");
                        });
                        for (label, v) in [("Stick sensitivity", &mut co.camera_stick), ("Mouse sensitivity", &mut co.camera_mouse)] {
                            grid_row(ui, label, |ui| dirty |= ui.add(egui::Slider::new(v, 25..=300).step_by(25.0).suffix("%")).changed());
                        }
                        grid_row(ui, "Up and down", |ui| dirty |= ui.checkbox(&mut co.camera_invert_y, "Inverted").changed());
                    });
                }
                dirty |= ctr_controls_section(ui, co, cap, hk_msg);
                heading(ui, "FILES");
                grid("ctr_files").show(ui, |ui| {
                    if matches!(ctr_title.as_deref(), Some(SMT4_TITLE | "0004000000088A00" | "000400000019A200")) {
                        grid_row(ui, "Autosave", |ui| {
                            dirty |= ui.checkbox(&mut co.autosave, "Autosave on a new map, every 5 minutes and on quit").changed();
                            hint(ui, "Native engine: its own save state, loaded with Load autosave in the pause menu.");
                        });
                    }
                    grid_row(ui, "Saves", |ui| {
                        let saves = dir.join("data");
                        ui.horizontal(|ui| {
                            ui.label(RichText::new(saves.display().to_string()).size(13.0).color(MUTED));
                            if ui.button("Open folder").clicked() {
                                let _ = std::fs::create_dir_all(&saves);
                                reveal(&saves, false);
                            }
                        });
                        // the image says which release's saves these are
                        let known = disc_for(g, "en").and_then(|p| cache.get(p)).and_then(|c| c.result.as_ref().ok()).is_some_and(|d| g.serials.contains(&d.serial));
                        if ui.add_enabled(known, egui::Button::new("Import a save...")).clicked() {
                            imp.start();
                        }
                        match &imp.done {
                            Some(m) if known => _ = icon_line(ui, Icon::Check, PAPER, m),
                            _ => hint(ui, if known { "From another 3DS emulator on this PC." } else { "To import one from another emulator, set the cartridge image first: it tells which release you play." }),
                        }
                        hint(ui, "Both engines read and write the same saves. Back this folder up to keep them safe.");
                    });
                    grid_row(ui, "Cover image (PNG)", |ui| {
                        let pick = || rfd::FileDialog::new().add_filter("PNG image", &["png"]).pick_file();
                        dirty |= path_row(ui, &mut g.cover, false, PathState::NotSet, "not set (title card)", pick);
                    });
                });
                heading(ui, "PROBLEMS");
                report = ui.button("Report a problem").clicked();
                hint(ui, report_msg.as_deref().unwrap_or("Saves the game's logs and settings in a zip to attach to a GitHub issue. No saves or game files."));
                view_ach = achievements_section(ui, ach, now, tz);
                playtime_section(ui, pt, now, tz, confirm, all, &mut reset);
                pad::follow(ui);
                return;
            }
            heading(ui, "OPTIONS");
            grid("opts").show(ui, |ui| {
                grid_row(ui, "Language", |ui| dirty |= combo(ui, "lang", &mut s.language, &[("ja", "Japanese"), ("en", "English")]));
                grid_row(ui, "Text speed", |ui| dirty |= combo(ui, "ts", &mut s.text_speed, &[("normal", "Normal"), ("fast", "Fast"), ("instant", "Instant")]));
                grid_row(ui, "Encounters", |ui| {
                    dirty |= combo(ui, "enc", &mut s.encounter_rate, &[("normal", "Normal"), ("reduced", "Reduced (about half)"), ("none", "None")]);
                    hint(ui, "Scripted and boss battles still happen.");
                });
                grid_row(ui, "Battle speed", |ui| {
                    ui.horizontal(|ui| {
                        for n in 1..=3u32 {
                            dirty |= ui.selectable_value(&mut s.battle_speed, n, format!("x{n}")).changed();
                        }
                    });
                    hint(ui, "Faster battles; the music and sounds speed up with them.");
                });
                grid_row(ui, "Movies", |ui| {
                    dirty |= ui.checkbox(&mut s.skip_fmv, "Skip movies").changed();
                    hint(ui, "Start ends any movie.");
                });
                grid_row(ui, "Loading", |ui| {
                    dirty |= ui.checkbox(&mut s.fast_loading, "Fast loading").changed();
                    hint(ui, "Shorter loading screens; movies and music keep their speed.");
                });
                grid_row(ui, "Cover image (PNG)", |ui| {
                    let pick = || rfd::FileDialog::new().add_filter("PNG image", &["png"]).pick_file();
                    dirty |= path_row(ui, &mut g.cover, false, PathState::NotSet, "not set (title card)", pick);
                });
            });
            let was = *cap; // the key that pressed the button is not the new binding
            heading(ui, "CONTROLS / HOTKEYS");
            hint(ui, "Keyboard: click a field, then press a key or a combo such as Ctrl+S (Esc cancels). Handy on small keyboards.");
            hint(ui, "Gamepad: hold the Hotkey button and press the chosen button; that combo never reaches the game.");
            hint(ui, "Keys the game uses (arrows, X Z S A, Q W 1 2, Enter, Backspace) need Ctrl, Shift or Alt.");
            ui.add_space(2.0);
            grid("hotkey_btn").show(ui, |ui| {
                grid_row(ui, "Hotkey button", |ui| {
                    let mut m = s.pad_modifier.clone();
                    let opts: Vec<(&str, &str)> = PAD_MODIFIERS.iter().map(|b| (*b, pad_label(b))).collect();
                    if combo(ui, "padmod", &mut m, &opts) && m != s.pad_modifier {
                        match s.set_modifier(&m) {
                            Ok(()) => (*hk_msg, dirty) = (None, true),
                            Err(e) => *hk_msg = Some(e),
                        }
                    }
                    hint(ui, "Steam or the Xbox Game Bar can swallow Guide: pick Touchpad or Select instead.");
                });
                grid_row(ui, "Button icons", |ui| {
                    dirty |= combo(ui, "glyphs", &mut s.glyphs, &[("auto", "Auto (from the gamepad)"), ("playstation", "PlayStation"), ("xbox", "Xbox"), ("nintendo", "Nintendo"), ("off", "Original (PS1)")]);
                    hint(ui, "The games' button icons drawn as your controller's buttons.");
                });
                grid_row(ui, "Vibration", |ui| {
                    dirty |= ui.add(egui::Slider::new(&mut s.vibration, 0..=100).step_by(25.0).suffix("%")).changed();
                    hint(ui, "0% turns it off. The game also has its own Vibration switch in Config.");
                });
            });
            ui.add_space(4.0);
            egui::Grid::new("hotkeys").num_columns(3).min_col_width(130.0).spacing([10.0, 7.0]).show(ui, |ui| {
                ui.label("");
                ui.label(RichText::new("KEYBOARD").family(cond()).color(MUTED).size(13.0).extra_letter_spacing(2.0));
                ui.label(RichText::new(format!("GAMEPAD  ({} +)", pad_label(&s.pad_modifier))).family(cond()).color(MUTED).size(13.0).extra_letter_spacing(2.0));
                ui.end_row();
                for (action, label, _, _) in HOST_ACTIONS {
                    ui.label(label);
                    let waiting = *cap == Some(action);
                    let shown = if waiting { "press a key...".to_string() } else { s.hotkeys[action].clone() };
                    if ui.add(egui::Button::new(shown).min_size(egui::vec2(170.0, 0.0)).selected(waiting)).clicked() {
                        *cap = if waiting { None } else { Some(action) };
                        *hk_msg = None;
                    }
                    let mut b = s.pad_hotkeys[action].clone();
                    let mut opts: Vec<(&str, &str)> = vec![("", "None")];
                    opts.extend(PAD_BUTTONS.iter().filter(|p| p.0 != s.pad_modifier).copied());
                    if combo(ui, &format!("pad_{action}"), &mut b, &opts) && b != s.pad_hotkeys[action] {
                        match s.bind_pad(action, &b) {
                            Ok(()) => (*hk_msg, dirty) = (None, true),
                            Err(e) => *hk_msg = Some(e),
                        }
                    }
                    ui.end_row();
                }
            });
            if let Some(m) = hk_msg.as_deref() {
                icon_line(ui, Icon::Cross, RED_HI, m);
            }
            if ui.button("Reset to defaults").clicked() {
                s.reset_hotkeys();
                (*cap, *hk_msg, dirty) = (None, None, true);
            }
            if let Some(action) = cap.filter(|_| *cap == was) {
                let pressed = ui.input(|i| i.events.iter().find_map(|e| match e {
                    egui::Event::Key { key, pressed: true, repeat: false, modifiers, .. } => Some((*key, *modifiers)),
                    _ => None,
                }));
                if let Some((key, m)) = pressed {
                    if key == egui::Key::Escape && !m.any() {
                        *cap = None;
                    } else if let Some(k) = sdl_key_name(key.name()) {
                        let mods = u8::from(m.ctrl) | u8::from(m.shift) << 1 | u8::from(m.alt) << 2;
                        match s.bind_key(action, &join_chord(mods, &k)) {
                            Ok(()) => (*cap, *hk_msg, dirty) = (None, None, true),
                            Err(e) => (*cap, *hk_msg) = (None, Some(e)),
                        }
                    } // else not an SDL key: keep waiting
                }
            }
            view_ach = achievements_section(ui, ach, now, tz);
            playtime_section(ui, pt, now, tz, confirm, all, &mut reset);
            pad::follow(ui);
        });
        if let Some(title) = &ctr_title {
            if self.imp.show(&ctx, title, self.cfg.backup_keep as usize, self.tz) {
                self.bk.list = None; // Settings reads them again
            }
        }
        ui.add_space(4.0);
        let r = ui.allocate_space(egui::vec2(ui.available_width(), 46.0)).1;
        let play = red_button(ui, r, id("play"), "Play", 24.0, true);
        pad::home(&play);
        let play = play.clicked() || self.pad.start();
        if let Some(d) = folder {
            let d = d.to_string_lossy().into_owned();
            if !self.cfg.scan_dirs.contains(&d) {
                self.cfg.scan_dirs.push(d);
            }
            find = true;
            dirty = true;
        }
        if find {
            self.start_scan(&ctx);
        }
        if report {
            self.report_ctr(&name);
        }
        if view_ach {
            self.open_ach(&ctx, ach_game, Page::Game);
        }
        if reset {
            self.play.games.remove(&name);
            self.confirm_reset = false;
            if let Err(e) = playtime::save(&self.play) {
                self.error = Some(format!("Could not save playtime: {e}"));
            }
        }
        (dirty, play)
    }

    /// "Report a problem" (3DS): a zip of the latest logs and settings in the logs folder, shown in the file manager.
    fn report_ctr(&mut self, name: &str) {
        let g = &self.cfg.games[self.sel];
        let zip = log_dir().join(format!("problem-report-{}-{}.zip", name.replace(' ', "-"), playtime::now()));
        let made = std::fs::create_dir_all(log_dir()).map_err(|e| e.to_string()).and_then(|_| ctr_report(&zip, &ctr_dir(&g.serials[0]), &log_dir(), &self.cfg.ctr));
        self.report_msg = Some(match made {
            Ok(()) => {
                reveal(&zip, true);
                format!("Saved {}. Attach it to an issue with what you did and what went wrong.", zip.display())
            }
            Err(e) => format!("Could not write the report: {e}"),
        });
    }

    fn settings_page(&mut self, ui: &mut egui::Ui) -> bool {
        let (s, c) = (&mut self.settings, &mut self.cfg);
        ui.label(RichText::new("SETTINGS").family(cond()).size(26.0).extra_letter_spacing(2.0));
        ui.label(RichText::new("Shared by all games").color(MUTED));
        let mut dirty = false;
        let mut restored = false;
        egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
            if ui.available_width() >= 800.0 {
                ui.columns(2, |col| {
                    dirty |= video(&mut col[0], s, c);
                    dirty |= audio_general(&mut col[1], s, c);
                });
            } else {
                dirty |= video(ui, s, c);
                dirty |= audio_general(ui, s, c);
            }
            (dirty, restored) = backups_section(ui, c, &s.save_dir, &mut self.bk, self.tz, dirty);
            pad::follow(ui);
        });
        if restored {
            // the restored files replace what is in memory, or the next save would write the old values back
            self.cfg = load_launcher();
            self.doc = load_game_doc();
            self.settings = GameSettings::from_value(&self.doc, &self.cfg.games.first().map(|g| g.serials.clone()).unwrap_or_default());
            self.play = playtime::load();
            self.sel = self.sel.min(self.cfg.games.len().saturating_sub(1));
            return false;
        }
        dirty
    }

    /// Hidden `--shot <file.png>`: save the window's own pixels after a few frames, then quit.
    fn screenshot(&mut self, ctx: &egui::Context) {
        let Some(path) = self.shot.clone() else { return };
        if self.scanning {
            return; // the thread repaints when it is done
        }
        self.frames += 1;
        ctx.send_viewport_cmd(ViewportCommand::Focus); // focus rings only draw in a focused window
        ctx.request_repaint();
        if self.frames == 8 {
            ctx.request_screenshot(move |img| {
                let save = || -> Option<()> {
                    let mut enc = png::Encoder::new(std::io::BufWriter::new(std::fs::File::create(&path).ok()?), img.width() as u32, img.height() as u32);
                    enc.set_color(png::ColorType::Rgba);
                    enc.set_depth(png::BitDepth::Eight);
                    let px: Vec<u8> = img.pixels.iter().flat_map(|c| c.to_array()).collect();
                    enc.write_header().ok()?.write_image_data(&px).ok()
                };
                let _ = save();
                std::process::exit(0);
            });
        }
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _: &mut eframe::Frame) {
        self.draw(ui);
    }

    fn raw_input_hook(&mut self, ctx: &egui::Context, raw: &mut egui::RawInput) {
        self.pad.hook(ctx, raw, self.capture.is_some());
    }
}

impl App {
    /// One frame of the whole window (split from `ui` so the offscreen screenshot test can drive it).
    fn draw(&mut self, ui: &mut egui::Ui) {
        let ctx = ui.ctx().clone();
        REDUCE.store(self.cfg.reduce_motion, Ordering::Relaxed);
        let mut dirty = false;
        let mut play = false;
        let mut start: Option<update::Release> = None;
        while let Ok(m) = self.rx.try_recv() {
            match m {
                Msg::Found(r) if cfg!(debug_assertions) && std::env::var_os("PRM_UPDATE_AUTO").is_some() => start = Some(r),
                Msg::Found(r) => self.upd = Upd::Available(r),
                Msg::Failed(e) => self.upd = Upd::Failed(e),
                Msg::Native(l) => {
                    if let Some(n) = &mut self.native {
                        n.0 = l.progress;
                        n.1 = l.message;
                    }
                }
                Msg::NativeEnd(err) => {
                    if let Some((_, _, exe, args)) = self.native.take() {
                        if let Some(e) = err {
                            // Shown when the launcher comes back after the game (the game runs interpreted).
                            let _ = std::fs::create_dir_all(log_dir()).and_then(|_| std::fs::write(log_dir().join("last_error.txt"),
                                format!("Native code could not be prepared ({e}); the game ran with the interpreter.")));
                        }
                        self.launch(&ctx, exe, args, None);
                    }
                }
                Msg::PrepPid(pid) => {
                    if let Some(p) = &mut self.prep {
                        p.pid = Some(pid);
                        if p.cancelled {
                            self.cancel_prep();
                        }
                    }
                }
                Msg::Prep(l) => {
                    if let Some(p) = &mut self.prep {
                        match l {
                            PrepLine::Step(s) => p.step = s,
                            PrepLine::Progress(t) => p.total = t,
                            PrepLine::Done(library) => p.library = Some(library),
                            PrepLine::Error(e) => p.errors.push(e),
                        }
                    }
                }
                Msg::PrepEnd(ok) => self.prep_end(&ctx, ok),
                Msg::Scan(found, cache, secs) => {
                    self.cfg.disc_cache.extend(cache);
                    self.found = found;
                    self.scan_secs = Some(secs);
                    self.scanning = false;
                    self.cfg.scanned = true;
                    self.apply_found();
                    self.dirty = true; // not the local `dirty`: the page below overwrites it
                }
                Msg::Done => {
                    // Files are swapped: start the new launcher and let this one go.
                    let _ = update::relaunch_exe().map(|me| std::process::Command::new(me).spawn());
                    ctx.send_viewport_cmd(ViewportCommand::Close);
                }
            }
        }
        self.screenshot(&ctx);
        if self.page != Page::Library && self.capture.is_none() && self.failure.is_none() && self.bk.confirm.is_none() && !self.imp.open && ctx.input(|i| i.key_pressed(egui::Key::Escape)) && !ctx.egui_wants_keyboard_input() && !egui::Popup::is_any_open(&ctx) {
            self.back(&ctx);
        }
        self.turn_page(&ctx);
        let mut shown = None;
        self.hints(ui);
        egui::CentralPanel::default().show(ui, |ui| {
            egui::Frame::new().inner_margin(egui::Margin::symmetric(20, 12)).show(ui, |ui| {
                ui.horizontal(|ui| {
                    if let Some(t) = &self.logo {
                        ui.add(egui::Image::new(t).fit_to_exact_size(egui::vec2(48.0, 48.0)));
                    }
                    ui.vertical(|ui| {
                        ui.spacing_mut().item_spacing.y = 0.0;
                        ui.label(RichText::new("PersonaRM").family(cond()).size(30.0).extra_letter_spacing(4.0));
                        ui.label(RichText::new(format!("Release v{}", update::VERSION.trim_start_matches('v'))).color(MUTED));
                    });
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        if self.page == Page::Library {
                            if gear_button(ui) {
                                { self.error = None; self.go(&ctx, Page::Settings); }
                            }
                            let fresh = achievements::new_since(&self.ach, self.cfg.ach_seen);
                            if header_button(ui, "ACHIEVEMENTS", 150.0, fresh, |p, c, col| icon_s(p, c, Icon::Trophy, col, 1.3)) {
                                self.open_ach(&ctx, None, Page::Library);
                            }
                        } else if ui.add(egui::Button::new(caps("Back", 16.0))).on_hover_text("Esc").clicked() {
                            self.back(&ctx);
                        }
                    });
                });
                ui.separator();
                let still = REDUCE.load(Ordering::Relaxed);
                if let Some(e) = &self.error {
                    ui.horizontal_wrapped(|ui| {
                        icon_line(ui, Icon::Cross, RED_HI, e);
                        if e.contains("prepare.log") && ui.button("Open the log folder").clicked() {
                            reveal(&log_dir().join("prepare.log"), true);
                        }
                    });
                }
                if let Some((p, msg, _, _)) = &self.native {
                    // Only worth a bar when there is work: a ready cache answers within a moment.
                    ui.label(RichText::new("Preparing native code for your disc\u{2026} (first time only)").color(PAPER));
                    ui.add(egui::ProgressBar::new(*p).text(msg.as_str()).animate(!still));
                    ctx.request_repaint_after(std::time::Duration::from_millis(100));
                }
                let mut cancel = false;
                if let Some(p) = &self.prep {
                    let what = if p.cancelled { "Stopping the preparation..." } else { "Preparing the game for this PC: first time only, about 15 s, nothing to install" };
                    ui.label(RichText::new(what).color(PAPER));
                    ui.horizontal(|ui| {
                        let text = format!("{}   {:.0}%", p.step, p.total * 100.0);
                        ui.add(egui::ProgressBar::new(p.total).text(text).desired_width(ui.available_width() - 90.0).animate(!p.cancelled && !still));
                        cancel = ui.add_enabled(!p.cancelled, egui::Button::new("Cancel")).clicked();
                    });
                    ctx.request_repaint_after(std::time::Duration::from_millis(250));
                }
                if cancel {
                    self.cancel_prep();
                }
                let bt = anim(&ctx, "banner", matches!(self.upd, Upd::Available(_)), 0.18);
                match &self.upd {
                    Upd::None => {}
                    Upd::Working => {
                        ui.label(RichText::new("Downloading the update...").color(MUTED));
                    }
                    Upd::Failed(e) => {
                        ui.label(RichText::new(format!("Update failed: {e}")).color(RED_HI).small());
                    }
                    Upd::Available(r) => {
                        // Slides down from under the header: a clipped child shifted up by (1 - t) * h.
                        let h = 40.0;
                        let (slot, _) = ui.allocate_exact_size(egui::vec2(ui.available_width(), (h + 6.0) * bt), egui::Sense::hover());
                        let mut c = ui.new_child(egui::UiBuilder::new().max_rect(egui::Rect::from_min_size(slot.min - egui::vec2(0.0, h * (1.0 - bt)), egui::vec2(slot.width(), h))));
                        c.set_clip_rect(slot);
                        c.multiply_opacity(bt);
                        let br = c.max_rect();
                        c.painter().rect_filled(br, 0.0, INK_3);
                        c.painter().rect_stroke(br, 0.0, egui::Stroke::new(1.0, RED_DEEP), egui::StrokeKind::Inside);
                        c.painter().rect_filled(egui::Rect::from_min_size(br.min, egui::vec2(4.0, h)), 0.0, RED_HI);
                        let txt = c.painter().layout_no_wrap(format!("Update available   v{}  to  {}", update::VERSION.trim_start_matches('v'), r.tag), egui::FontId::new(17.0, cond()), PAPER);
                        c.painter().galley(egui::pos2(br.min.x + 16.0, br.center().y - txt.size().y / 2.0), txt, PAPER);
                        let b = egui::Rect::from_center_size(egui::pos2(br.max.x - 52.0, br.center().y), egui::vec2(88.0, 28.0));
                        let label = if update::can_self_update(std::env::var_os("APPIMAGE").as_deref()) { "Update" } else { "Releases" };
                        if red_button(&mut c, b, id("upd"), label, 15.0, true).clicked() {
                            start = Some(r.clone());
                        }
                    }
                }
                // Page change: the new page slides in 28 px (from the right going deeper, from the left going back) and fades up.
                let e = if REDUCE.load(Ordering::Relaxed) { 1.0 } else { ((ctx.input(|i| i.time) - self.t0) as f32 / 0.18).clamp(0.0, 1.0) };
                if e < 1.0 {
                    ctx.request_repaint();
                }
                let off = (1.0 - egui::emath::easing::cubic_out(e)) * 28.0 * self.dir;
                let area = ui.available_rect_before_wrap();
                let mut open = None;
                self.pad.page_begins(&ctx);
                shown = Some(self.shown());
                // its own id: a banner above does not change the ids below, nor lose the focus
                ui.scope_builder(egui::UiBuilder::new().scope_id(id("page")).max_rect(area.translate(egui::vec2(off, 0.0))), |ui| {
                    ui.multiply_opacity(e);
                    match self.page {
                        Page::Library => egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
                            open = self.library(ui);
                            pad::follow(ui);
                        }).inner,
                        Page::Game => (dirty, play) = self.game_page(ui),
                        Page::Settings => dirty = self.settings_page(ui),
                        Page::Achievements => self.achievements_page(ui),
                    }
                });
                if let Some((i, a)) = open {
                    self.select(i);
                    match a {
                        Act::Play => play = true,
                        _ => { self.error = None; self.go(&ctx, Page::Game) }
                    }
                }
            });
        });
        failure_dialog(&ctx, &mut self.failure);
        self.pad.start(); // on a page without PLAY
        self.pad.after(&ctx, shown);
        if let Some(r) = start {
            self.start_update(r, &ctx);
        }
        self.dirty |= dirty;
        if self.dirty {
            self.save();
        }
        if play && self.native.is_none() && self.prep.is_none() {
            self.play(&ctx);
        }
    }
}

/// Settings > Backups: the backups per set (label, newest first; None = read them again), the one waiting for
/// "Restore" to be confirmed (with its label), and the last result.
#[derive(Default)]
struct BackupsView {
    list: Option<Vec<(String, Vec<backup::Entry>)>>,
    confirm: Option<(String, backup::Entry)>,
    msg: Option<String>,
}

/// Settings > Backups: how many to keep, the folder, and a restore (asks first; backs up the current files before).
/// Returns (dirty, restored).
fn backups_section(ui: &mut egui::Ui, c: &mut LauncherConfig, save_dir: &str, v: &mut BackupsView, tz: i64, mut dirty: bool) -> (bool, bool) {
    use playtime::{clock, now, rel_date};
    let when = |e: &backup::Entry| format!("{}, {}", rel_date(e.stamp, now(), tz), clock(e.stamp, tz));
    ui.add_space(8.0);
    heading(ui, "BACKUPS");
    ui.label(RichText::new("Saves and settings are copied before each game starts; unchanged files are not copied again.").color(MUTED));
    ui.horizontal(|ui| {
        ui.label("Keep per game");
        let keep = ui.add(egui::DragValue::new(&mut c.backup_keep).range(0..=30)).on_hover_text("0 = no backups");
        dirty |= keep.changed() | pad::steps(&keep, &mut c.backup_keep, 30);
        if ui.button("Open the backups folder").clicked() {
            let _ = std::fs::create_dir_all(backup::backups_dir());
            reveal(&backup::backups_dir(), false);
        }
    });
    let sets = v.list.get_or_insert_with(|| backup::sets(save_dir).into_iter().map(|(set, label, _)| (label, backup::list(&backup::backups_dir().join(set)))).collect());
    if sets.iter().all(|s| s.1.is_empty()) {
        ui.label(RichText::new("No backups yet: the first one is made when a game starts.").color(MUTED));
    }
    for (label, list) in sets.iter().filter(|s| !s.1.is_empty()) {
        egui::CollapsingHeader::new(format!("{label}   ({})", list.len())).id_salt(label).default_open(true).show(ui, |ui| {
            grid(label).show(ui, |ui| {
                for e in list {
                    ui.label(when(e));
                    ui.label(RichText::new(format!("{:.1} MB", e.bytes as f64 / 1e6)).color(MUTED));
                    if ui.button("Restore...").clicked() {
                        v.confirm = Some((label.clone(), e.clone()));
                    }
                    ui.end_row();
                }
            });
        });
    }
    if let Some(m) = &v.msg {
        ui.label(RichText::new(m).color(PAPER));
    }
    let mut restored = false;
    if let Some((label, e)) = v.confirm.clone() {
        let (mut go, mut cancel) = (false, false);
        let r = egui::Modal::new(id("restore")).show(ui.ctx(), |ui| {
            ui.set_max_width(440.0);
            ui.label(RichText::new("RESTORE THIS BACKUP?").family(cond()).size(20.0).extra_letter_spacing(1.5));
            ui.label(format!("{label}, from {}.", when(&e)));
            ui.label(RichText::new("Its files replace the current ones. The current files are backed up first, so this can be undone.").color(MUTED));
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                go = ui.button(caps("Restore", 15.0)).clicked();
                let no = ui.button(caps("Cancel", 15.0));
                pad::home(&no);
                cancel = no.clicked();
            });
        });
        if go {
            v.msg = Some(match backup::restore(&e.path, c.backup_keep as usize, now()) {
                Ok(()) => format!("Restored {label} from {}.", when(&e)),
                Err(err) => format!("Could not restore the backup: {err}"),
            });
            restored = true;
            v.list = None;
        }
        if go || cancel || r.should_close() {
            v.confirm = None;
        }
    }
    (dirty, restored)
}

/// The last game run failed, or its program is missing: what happened, the log's end, and where to go next.
fn failure_dialog(ctx: &egui::Context, f: &mut Option<failure::Failure>) {
    let Some(x) = f.as_ref() else { return };
    let mut close = false;
    let r = egui::Modal::new(id("failure")).show(ctx, |ui| {
        ui.set_max_width(600.0);
        ui.label(RichText::new(x.title().to_uppercase()).family(cond()).size(22.0).color(RED_HI).extra_letter_spacing(1.5));
        ui.label(x.explain());
        if x.kind != failure::Kind::Crash {
            ui.hyperlink_to("Antivirus false positives: what to do", failure::ANTIVIRUS_URL);
        }
        if !x.tail.is_empty() {
            ui.add_space(4.0);
            egui::Frame::new().fill(INK_3).inner_margin(8).show(ui, |ui| {
                egui::ScrollArea::vertical().max_height(200.0).stick_to_bottom(true).show(ui, |ui| {
                    ui.set_min_width(ui.available_width());
                    ui.label(RichText::new(x.tail.join("\n")).monospace().size(12.0));
                });
            });
        }
        ui.label(RichText::new(format!("Log: {}", x.log.display())).color(MUTED).size(12.0));
        ui.add_space(6.0);
        ui.horizontal_wrapped(|ui| {
            if ui.button("Open the log folder").clicked() {
                if x.log.is_file() { reveal(&x.log, true) } else { reveal(&log_dir(), false) }
            }
            if ui.button("Copy details").on_hover_text("For a bug report: version, system, what happened, the log's end").clicked() {
                ui.ctx().copy_text(x.details());
            }
            if ui.button("Report a problem on GitHub").clicked() {
                ui.ctx().open_url(egui::OpenUrl::new_tab(failure::ISSUES_URL));
            }
            let ok = ui.button(caps("Close", 15.0));
            pad::home(&ok);
            close = ok.clicked();
        });
    });
    if close || r.should_close() {
        *f = None;
    }
}

/// Add this session to playtime.json: the disc (args[0]) gives the serial, the serial gives the library game.
/// Never fails the watcher; an unknown disc is simply not tracked.
fn record_session(args: &[String], start: u64, secs: u64, ok: bool) {
    let cue = args.first().map(String::as_str).unwrap_or("");
    let serial = disc::identify(std::path::Path::new(cue)).map(|d| d.serial).unwrap_or_default();
    let cfg = load_launcher();
    let game = cfg.games.iter().find(|g| !serial.is_empty() && g.serials.contains(&serial))
        .or_else(|| cfg.games.iter().find(|g| g.discs.values().any(|d| d.trim().trim_matches('"') == cue)));
    if let Some(g) = game {
        let mut p = playtime::load();
        p.record(&g.name, playtime::Session { start, secs, serial, ok });
        let _ = playtime::save(&p);
    }
}

/// `--run <exe> <args...>`: start the game, wait for it, record a failure for the UI, reopen the UI.
fn run_watcher(exe: &str, args: &[String]) {
    let _playing = std::env::var_os("PRM_GAME_HOME").and_then(|home| import::playing(std::path::Path::new(&home)));
    let log_path = log_dir().join("personarm_sdl.log");
    let log = std::fs::create_dir_all(log_dir()).and_then(|_| std::fs::File::create(&log_path));
    let mut cmd = std::process::Command::new(exe);
    // the games' in-game menu offers "Back to the launcher", and its Quit exits with 3: the launcher stays closed
    cmd.args(args).stdout(std::process::Stdio::null()).env("PRM_LAUNCHER", "1");
    // a copy of the saves and settings first; a failure is told after the game, it never stops it
    let backup_warn = backup::run_all(&GameSettings::from_value(&load_game_doc(), &[]).save_dir, load_launcher().backup_keep as usize);
    if let Some(home) = std::env::var_os("PRM_GAME_HOME") {
        // 3DS: the runtime keeps settings.toml in %APPDATA%\zakuro (~/.config/zakuro) whatever --data says: give it ours.
        let _ = std::fs::create_dir_all(&home);
        // 1.8 GB an earlier version prepared; here because the UI process exits at once
        let old = std::path::PathBuf::from(&home);
        std::thread::spawn(move || remove_old_build(&old));
        // the screens and enhancements the launcher manages, into the runtime's settings.toml and cheat file
        if let (Err(e), Ok(f)) = (ctr_apply(std::path::Path::new(&home), &load_launcher().ctr), log.as_ref()) {
            use std::io::Write;
            let _ = writeln!(&*f, "launcher: could not write the game's settings: {e}");
        }
        // its stdout says how a run ended (a problem report takes the log)
        if let Some(out) = log.as_ref().ok().and_then(|f| f.try_clone().ok()) {
            cmd.stdout(out);
        }
        cmd.env(if cfg!(windows) { "APPDATA" } else { "XDG_CONFIG_HOME" }, &home).env_remove("PRM_GAME_HOME").current_dir(&home);
    }
    if let Ok(f) = log {
        cmd.stderr(f);
    }
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x0800_0000); // CREATE_NO_WINDOW: personarm_sdl is a console app; no cmd window
    }
    let start = playtime::now();
    let t0 = std::time::Instant::now();
    let status = cmd.status();
    let quit_all = status.as_ref().is_ok_and(|s| s.code() == Some(3));
    let ok = quit_all || status.as_ref().is_ok_and(|s| s.success());
    record_session(args, start, t0.elapsed().as_secs(), ok);
    if let Some(home) = std::env::var_os("PRM_GAME_HOME") {
        // 3DS: what the game's menu changed, so the next PLAY keeps it
        let mut c = load_launcher();
        if ctr_read_back(std::path::Path::new(&home), &mut c.ctr, &mut c.ctr_scale) {
            let _ = save_launcher(&c);
        }
    }
    if !ok {
        let (kind, code) = match &status {
            Ok(s) => (failure::Kind::Crash, failure::code_text(s.code())),
            Err(e) => (failure::start_kind(e), e.to_string()),
        };
        let tail = failure::tail(&std::fs::read_to_string(&log_path).unwrap_or_default(), 12);
        let _ = failure::Failure { kind, code, exe: exe.into(), log: log_path.clone(), tail }.save();
    }
    if !backup_warn.is_empty() {
        let last = log_dir().join("last_error.txt");
        let old = std::fs::read_to_string(&last).unwrap_or_default();
        let sep = if old.is_empty() { "" } else { "\n" };
        let _ = std::fs::write(&last, format!("{old}{sep}The backup before playing failed ({}); the game started anyway.", backup_warn.join("; ")));
    }
    if let Some(me) = update::relaunch_exe().filter(|_| !quit_all) {
        let _ = std::process::Command::new(me).spawn();
    }
}

fn main() -> eframe::Result {
    let argv: Vec<String> = std::env::args().collect();
    // Old installs start `launcher.exe` (same binary as PersonaRM.exe): hand over so they land on the new name.
    if let Some(new) = std::env::current_exe().ok().and_then(|me| update::shim_target(&me)) {
        if std::process::Command::new(new).args(&argv[1..]).spawn().is_ok() {
            return Ok(());
        }
    }
    if argv.len() >= 3 && argv[1] == "--run" {
        run_watcher(&argv[2], &argv[3..]);
        return Ok(());
    }
    if let Some(dir) = std::env::current_exe().ok().as_deref().and_then(|p| p.parent()) {
        if update::cleanup_old(dir) {
            // Right after an update the previous exe may still be shutting down: retry a few times.
            let dir = dir.to_path_buf();
            std::thread::spawn(move || {
                for _ in 0..5 {
                    std::thread::sleep(std::time::Duration::from_secs(2));
                    if !update::cleanup_old(&dir) {
                        break;
                    }
                }
            });
        }
    }
    // After the update/shim steps above: fix shortcuts that still use launcher.exe, then delete it.
    #[cfg(windows)]
    if let Ok(me) = std::env::current_exe() {
        if let Some(dir) = me.parent().map(|d| d.to_path_buf()) {
            std::thread::spawn(move || retire::retire_launcher(&dir, &me, &retire::default_dirs()));
        }
    }
    let icon = load_logo().map(|i| egui::IconData {
        rgba: i.pixels.iter().flat_map(|c| c.to_array()).collect(),
        width: i.width() as u32,
        height: i.height() as u32,
    });
    let mut vp = egui::ViewportBuilder::default()
        .with_title("PersonaRM")
        .with_inner_size([960.0, 740.0])
        .with_min_inner_size([480.0, 520.0]);
    if let Some(i) = icon {
        vp = vp.with_icon(i);
    }
    let opts = eframe::NativeOptions {
        viewport: vp,
        ..Default::default()
    };
    eframe::run_native("PersonaRM", opts, Box::new(|cc| Ok(Box::new(App::new(cc)))))
}

/// Offscreen screenshots of the launcher, no window: egui runs headless and a small CPU rasterizer draws its
/// triangles. Ignored by default; `PRM_SHOT_DIR=<folder> cargo test shots -- --ignored` writes the PNGs.
/// Every file it touches is in a temp folder (APPDATA is pointed there first).
#[cfg(test)]
mod shots {
    use super::*;

    #[derive(Default)]
    pub(super) struct Canvas {
        w: usize,
        h: usize,
        px: Vec<[f32; 4]>,
        pub(super) tex: HashMap<egui::TextureId, egui::ColorImage>,
    }

    impl Canvas {
        pub(super) fn apply(&mut self, d: &egui::TexturesDelta) {
            for (id, delta) in d.set.iter().flat_map(|(id, v)| v.iter().map(move |d| (id, d))) {
                let egui::ImageData::Color(img) = &delta.image;
                match delta.pos {
                    None => {
                        self.tex.insert(*id, img.as_ref().clone());
                    }
                    Some([x0, y0]) => {
                        let t = self.tex.get_mut(id).expect("patch before the texture");
                        let tw = t.width();
                        for y in 0..img.height() {
                            for x in 0..img.width() {
                                t.pixels[(y0 + y) * tw + x0 + x] = img.pixels[y * img.width() + x];
                            }
                        }
                    }
                }
            }
        }

        fn paint(&mut self, prims: &[egui::ClippedPrimitive]) {
            for p in prims {
                let egui::epaint::Primitive::Mesh(m) = &p.primitive else { continue };
                let Some(t) = self.tex.get(&m.texture_id) else { continue };
                let c = p.clip_rect;
                for tri in m.indices.chunks_exact(3) {
                    let [a, b, d] = [0, 1, 2].map(|k| &m.vertices[tri[k] as usize]);
                    let area = (b.pos - a.pos).x * (d.pos - a.pos).y - (b.pos - a.pos).y * (d.pos - a.pos).x;
                    if area.abs() < 1e-6 {
                        continue;
                    }
                    let x0 = a.pos.x.min(b.pos.x).min(d.pos.x).max(c.min.x).max(0.0) as usize;
                    let x1 = (a.pos.x.max(b.pos.x).max(d.pos.x).min(c.max.x).ceil() as usize).min(self.w);
                    let y0 = a.pos.y.min(b.pos.y).min(d.pos.y).max(c.min.y).max(0.0) as usize;
                    let y1 = (a.pos.y.max(b.pos.y).max(d.pos.y).min(c.max.y).ceil() as usize).min(self.h);
                    for y in y0..y1 {
                        for x in x0..x1 {
                            let q = egui::pos2(x as f32 + 0.5, y as f32 + 0.5);
                            let e = |u: egui::Pos2, v: egui::Pos2| ((v - u).x * (q - u).y - (v - u).y * (q - u).x) / area;
                            let (wa, wb, wd) = (e(b.pos, d.pos), e(d.pos, a.pos), e(a.pos, b.pos));
                            if wa < -1e-4 || wb < -1e-4 || wd < -1e-4 {
                                continue;
                            }
                            let uv = a.uv.to_vec2() * wa + b.uv.to_vec2() * wb + d.uv.to_vec2() * wd;
                            let tx = ((uv.x * t.width() as f32) as usize).min(t.width() - 1);
                            let ty = ((uv.y * t.height() as f32) as usize).min(t.height() - 1);
                            let s = t.pixels[ty * t.width() + tx].to_array();
                            let (ca, cb, cd) = (a.color.to_array(), b.color.to_array(), d.color.to_array());
                            let dst = &mut self.px[y * self.w + x];
                            let src: [f32; 4] = std::array::from_fn(|k| (ca[k] as f32 * wa + cb[k] as f32 * wb + cd[k] as f32 * wd) / 255.0 * s[k] as f32 / 255.0);
                            for k in 0..4 {
                                dst[k] = src[k] + dst[k] * (1.0 - src[3]);
                            }
                        }
                    }
                }
            }
        }

        fn save(&self, path: &std::path::Path) {
            let mut enc = png::Encoder::new(std::io::BufWriter::new(std::fs::File::create(path).unwrap()), self.w as u32, self.h as u32);
            enc.set_color(png::ColorType::Rgb);
            enc.set_depth(png::BitDepth::Eight);
            let data: Vec<u8> = self.px.iter().flat_map(|p| [p[0], p[1], p[2]].map(|v| (v.clamp(0.0, 1.0) * 255.0).round() as u8)).collect();
            enc.write_header().unwrap().write_image_data(&data).unwrap();
        }
    }

    pub(super) fn render(app: &mut App, ctx: &egui::Context, tex: &mut HashMap<egui::TextureId, egui::ColorImage>, size: egui::Vec2, out: &std::path::Path) {
        // the clock moves half a second per pass, so fades (dialogs) finish
        let raw = || egui::RawInput { screen_rect: Some(egui::Rect::from_min_size(egui::Pos2::ZERO, size)), time: Some(ctx.input(|i| i.time) + 0.5), ..Default::default() };
        let mut canvas = Canvas { w: size.x as usize, h: size.y as usize, px: vec![[0.0; 4]; (size.x * size.y) as usize], tex: std::mem::take(tex) };
        let mut last = None;
        for _ in 0..4 {
            // a few passes: fonts, layout sizes and the focus request settle
            let mut o = ctx.run_ui(raw(), |ui| app.draw(ui));
            canvas.apply(&o.textures_delta);
            o.textures_delta.clear(); // applied: epaint asserts on dropping unhandled deltas in debug builds
            last = Some(o);
        }
        let o = last.unwrap();
        canvas.paint(&ctx.tessellate(o.shapes, o.pixels_per_point));
        canvas.save(out);
        *tex = canvas.tex; // the context sends only changes after the first frame
    }

    /// The launcher on its library page, with nothing loaded from disk and no threads.
    pub(super) fn app(cfg: LauncherConfig, logo: Option<egui::TextureHandle>) -> App {
        let (tx, rx) = mpsc::channel();
        let settings = GameSettings::from_value(&Value::Null, &cfg.games[0].serials);
        App { page: Page::Library, sel: 0, covers: HashMap::new(), cfg, settings, doc: Value::Null, capture: None, hk_msg: None, dirty: false, error: None, logo, upd: Upd::None, tx, rx, t0: -10.0, dir: 1.0, shot: None, frames: 0, focus_first: false, native: None, scanning: false, found: Vec::new(), scan_secs: None, play: Default::default(), tz: 0, confirm_reset: false, all_sessions: false, prep: None, report_msg: None, ach: Vec::new(), ach_sel: None, ach_back: Page::Library, ach_overview: false, failure: None, bk: BackupsView::default(), imp: Default::default(), pad: Default::default() }
    }

    #[test]
    #[ignore]
    fn shots() {
        let Some(dir) = std::env::var_os("PRM_SHOT_DIR").map(PathBuf::from) else { return };
        std::fs::create_dir_all(&dir).unwrap();
        let tmp = std::env::temp_dir().join(format!("prm-shots-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&tmp);
        std::fs::create_dir_all(&tmp).unwrap();
        // SAFETY: this ignored test runs alone; nothing else reads the environment meanwhile.
        unsafe {
            std::env::set_var("APPDATA", &tmp);
            std::env::set_var("XDG_DATA_HOME", &tmp);
        }
        // Stand-ins so the cards are playable: an empty "game exe", "personarm_ctr" next to the test binary
        // (never run: the image verdict below is taken from the cache), and an empty "cartridge image".
        let sdl = tmp.join("personarm_sdl.exe");
        std::fs::write(&sdl, "").unwrap();
        let tool = disc::ctr_tool();
        let made_tool = !tool.exists();
        if made_tool {
            std::fs::write(&tool, "").unwrap();
        }
        let image = tmp.join("smt4.3ds");
        std::fs::write(&image, "").unwrap();
        // a small stand-in texture pack, so the HD textures section shows one found
        let pack = ctr_textures_dir(&ctr_dir(SMT4_TITLE), SMT4_TITLE);
        std::fs::create_dir_all(&pack).unwrap();
        std::fs::write(pack.join("pack.json"), r#"{"name": "Sharper Tokyo", "options": {}}"#).unwrap();
        for i in 0..3 {
            std::fs::write(pack.join(format!("tex1_64x64_{i:016X}_12_mip0.png")), vec![0u8; 900_000]).unwrap();
        }

        let ctx = egui::Context::default();
        style(&ctx);
        let logo = load_logo().map(|i| ctx.load_texture("logo", i, egui::TextureOptions::LINEAR));
        let mut cfg = LauncherConfig { game_exe: sdl.to_string_lossy().into_owned(), reduce_motion: true, scanned: true, ..Default::default() };
        let mut stamp_cache = disc::Cache::new();
        let _ = disc::identify_cached(&mut stamp_cache, &image); // fills the stamp; the tool cannot run
        for c in stamp_cache.values_mut() {
            c.result = Ok(disc::Disc { serial: SMT4_TITLE.into(), problem: None });
        }
        cfg.disc_cache = stamp_cache;
        let mut app = app(cfg, logo);
        let mut tex = HashMap::new();
        let win = egui::vec2(960.0, 740.0);
        let tall = egui::vec2(960.0, 1500.0);

        render(&mut app, &ctx, &mut tex, win, &dir.join("1-library-first-run.png"));
        app.sel = 2;
        app.page = Page::Game;
        render(&mut app, &ctx, &mut tex, tall, &dir.join("2-smt4-first-run.png"));

        app.cfg.games[2].discs.insert("en".into(), image.to_string_lossy().into_owned());
        app.page = Page::Library;
        render(&mut app, &ctx, &mut tex, win, &dir.join("3-library-image-set.png"));
        app.page = Page::Game;
        app.prep = Some(Prep { step: "Compiling the game's code".into(), total: 0.42, pid: None, cancelled: false, library: None, errors: Vec::new(), image: String::new(), extra: Vec::new(), dir: PathBuf::new() });
        render(&mut app, &ctx, &mut tex, win, &dir.join("4-smt4-preparing.png"));
        app.prep = None;
        app.error = Some(format!("The game could not be prepared: not enough disk space\nFull log: {}", log_dir().join("prepare.log").display()));
        render(&mut app, &ctx, &mut tex, win, &dir.join("5-smt4-prepare-error.png"));
        app.error = None;

        let native = ctr_dir(SMT4_TITLE).join("native");
        std::fs::create_dir_all(&native).unwrap();
        std::fs::write(native.join(if cfg!(windows) { "smt4.dll" } else { "smt4.so" }), "").unwrap();
        app.cfg.ctr.engine = "native".into();
        render(&mut app, &ctx, &mut tex, tall, &dir.join("6-smt4-native.png"));
        render(&mut app, &ctx, &mut tex, egui::vec2(960.0, 2400.0), &dir.join("6b-smt4-native-controls.png")); // down to Controls
        app.cfg.ctr.engine = "classic".into();
        render(&mut app, &ctx, &mut tex, tall, &dir.join("7-smt4-classic.png"));
        app.page = Page::Library;
        app.focus_first = true;
        render(&mut app, &ctx, &mut tex, win, &dir.join("8-library-ready.png"));
        app.sel = 0;
        app.page = Page::Game;
        render(&mut app, &ctx, &mut tex, tall, &dir.join("9-p2-game.png"));

        // the other releases, the same stand-in image identified as each: SMT IV Japan on SMT IV's page, IV: Apocalypse on its own
        let identify_as = |app: &mut App, id: &str| app.cfg.disc_cache.values_mut().for_each(|c| c.result = Ok(disc::Disc { serial: id.into(), problem: None }));
        identify_as(&mut app, "0004000000088A00");
        app.sel = 2;
        render(&mut app, &ctx, &mut tex, tall, &dir.join("10-smt4-japan.png"));
        identify_as(&mut app, "00040000001A6B00");
        app.cfg.games[3].discs.insert("en".into(), image.to_string_lossy().into_owned());
        app.sel = 3;
        render(&mut app, &ctx, &mut tex, tall, &dir.join("11-apocalypse.png"));
        app.page = Page::Library;
        render(&mut app, &ctx, &mut tex, win, &dir.join("12-library-four.png"));
        // Achievements: the test fixtures (P2) and an invented list for SMT IV, unlocked over the last weeks.
        let fx = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests").join("fixtures").join("achievements");
        let (defs, save) = (tmp.join("ach-defs"), tmp.join("ach-save"));
        std::fs::create_dir_all(&save).unwrap();
        std::fs::create_dir_all(&defs).unwrap();
        let names = [("Opening Move", "Finish the first fight.", false), ("Pocket Change", "Carry a modest sum of money.", false), ("New Friend", "Recruit your first ally.", false),
            ("Collector", "Hold ten different allies at once.", false), ("Old Map", "Open the whole first area map.", false), ("Night Owl", "Play past midnight in-game.", false),
            ("Patient Talker", "Win a long negotiation.", false), ("Long Walk", "Walk a very long distance.", false), ("Quiet Room", "Find the room with no music.", true),
            ("Last Light", "See the final scene.", true), ("Completionist", "Unlock every other achievement in this list, one by one.", false)];
        let list: Vec<String> = names.iter().enumerate().map(|(i, (t, d, h))| format!(r#"{{"id":"a{i}","title":"{t}","description":"{d}","hidden":{h}}}"#)).collect();
        std::fs::write(defs.join("smt4.json"), format!(r#"{{"game":"smt4","achievements":[{}]}}"#, list.join(","))).unwrap();
        let now = playtime::now();
        std::fs::write(save.join("achievements-smt4.json"), format!(r#"{{"game":"smt4","unlocked":{{"a0":{},"a1":{},"a2":{},"a4":{},"a8":{}}}}}"#, now - 40 * 86_400, now - 9 * 86_400, now - 3 * 86_400, now - 86_400, now - 600)).unwrap();
        app.ach = vec![
            achievements::load("p2ep", &fx, &[fx.join("save")]),
            achievements::load("p2is", &fx, &[]),
            achievements::load("smt4", &defs, &[save.clone()]),
            achievements::load("smt4a", &defs, &[]),
        ];
        app.page = Page::Achievements;
        app.ach_sel = None;
        render(&mut app, &ctx, &mut tex, win, &dir.join("20-achievements-overview.png"));
        app.ach_sel = Some("smt4");
        render(&mut app, &ctx, &mut tex, egui::vec2(960.0, 1000.0), &dir.join("21-achievements-smt4.png"));
        app.ach[0] = achievements::load("p2ep", &fx, &[fx.join("broken")]);
        app.ach_sel = Some("p2ep");
        render(&mut app, &ctx, &mut tex, win, &dir.join("22-achievements-broken-file.png"));
        app.ach_sel = Some("smt4a");
        render(&mut app, &ctx, &mut tex, win, &dir.join("23-achievements-none.png"));
        app.sel = 2;
        app.page = Page::Game;
        render(&mut app, &ctx, &mut tex, egui::vec2(960.0, 3000.0), &dir.join("24-smt4-game-achievements.png"));
        app.page = Page::Library;
        render(&mut app, &ctx, &mut tex, win, &dir.join("25-library-header.png"));
        app.cfg.ach_seen = achievements::newest(&app.ach);
        render(&mut app, &ctx, &mut tex, win, &dir.join("25b-library-header-seen.png"));
        app.page = Page::Settings;
        render(&mut app, &ctx, &mut tex, tall, &dir.join("26-settings.png"));

        // Import a save: made-up saves in another emulator's folders, the choice, a refusal and the yes
        let (yes, no) = (tmp.join("Fork"), tmp.join("Portable").join("user"));
        import::tests::other(&yes, SMT4_TITLE, &[("sdds4game1.sav", import::tests::file(1, 150_960))]);
        import::tests::other(&no, "0004000000088A00", &[("sdds4game1.sav", import::tests::file(1, 150_960))]);
        identify_as(&mut app, SMT4_TITLE);
        app.page = Page::Game;
        app.imp = import::View::shot(&[yes.clone(), no], false, None);
        render(&mut app, &ctx, &mut tex, win, &dir.join("27-import-choose.png"));
        app.imp = import::View::shot(&[], false, Some("No save of these games in that folder. Choose the emulator's folder: the one with \"sdmc\" or \"user\" in it."));
        render(&mut app, &ctx, &mut tex, win, &dir.join("27b-import-refused.png"));
        let mine = ctr_dir(SMT4_TITLE).join("data/user/savedata").join(SMT4_TITLE);
        std::fs::create_dir_all(&mine).unwrap();
        for n in ["sdds4game1.sav", "sdds4game2.sav"] {
            std::fs::write(mine.join(n), import::tests::file(2, 150_960)).unwrap();
        }
        app.imp = import::View::shot(&[yes], true, None);
        render(&mut app, &ctx, &mut tex, win, &dir.join("28-import-confirm.png"));
        app.imp = Default::default();
        app.imp.done = Some("Save imported. Choose Load Game in the title menu.".into());
        render(&mut app, &ctx, &mut tex, egui::vec2(960.0, 3000.0), &dir.join("29-import-done.png"));
        app.imp = Default::default();

        // Backups: three of the Persona 2 saves over the last days, then Settings, a restore to confirm, and the failure dialogs
        let p2 = game_settings_json().with_file_name("");
        std::fs::create_dir_all(&p2).unwrap();
        for (i, t) in [now - 3 * 86_400, now - 86_400, now - 3600].into_iter().enumerate() {
            std::fs::write(p2.join("SLUS-01158-1.mcd"), vec![i as u8; 131_072]).unwrap();
            std::fs::write(p2.join("SLUS-01158.state0"), vec![i as u8; 2_500_000]).unwrap();
            for (set, _, roots) in backup::sets("") {
                backup::backup_set(&backup::backups_dir().join(set), &roots, 5, t).unwrap();
            }
        }
        app.bk.list = None; // read when there were none, above
        app.page = Page::Settings;
        render(&mut app, &ctx, &mut tex, egui::vec2(960.0, 1100.0), &dir.join("30-settings-backups.png"));
        let first = app.bk.list.as_ref().unwrap().iter().find(|s| !s.1.is_empty()).map(|s| (s.0.clone(), s.1[1].clone())).unwrap();
        app.bk.confirm = Some(first);
        render(&mut app, &ctx, &mut tex, egui::vec2(960.0, 1100.0), &dir.join("31-backups-restore-confirm.png"));
        app.bk.confirm = None;
        app.page = Page::Library;
        let tail = ["boot: SLUS-01158 (Persona 2: Eternal Punishment, USA)", "renderer: gpu, 2x", "memcard1: opened SLUS-01158-1.mcd", "audio: 48000 Hz, 2 ch", "native: loaded the recompiled code", "gpu: unsupported command 0xE7 at frame 18213", "fatal: access violation at 0x0045A1C0"];
        app.failure = Some(failure::Failure { kind: failure::Kind::Crash, code: "0xC0000005".into(), exe: sdl.to_string_lossy().into_owned(), log: log_dir().join("personarm_sdl.log"), tail: tail.map(String::from).to_vec() });
        render(&mut app, &ctx, &mut tex, win, &dir.join("32-failure-crash.png"));
        app.failure = Some(failure::Failure::missing(&sdl.to_string_lossy()));
        render(&mut app, &ctx, &mut tex, win, &dir.join("33-failure-missing.png"));
        app.failure = Some(failure::Failure { kind: failure::Kind::Blocked, code: "Operation did not complete successfully because the file contains a virus or potentially unwanted software. (os error 225)".into(), exe: sdl.to_string_lossy().into_owned(), log: log_dir().join("personarm_sdl.log"), tail: Vec::new() });
        render(&mut app, &ctx, &mut tex, win, &dir.join("34-failure-blocked.png"));
        app.failure = None;

        if made_tool {
            let _ = std::fs::remove_file(&tool);
        }
        let _ = std::fs::remove_dir_all(&tmp);
    }
}
