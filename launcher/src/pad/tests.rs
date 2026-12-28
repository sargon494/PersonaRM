use super::*;
use egui::accesskit::{self, Role, Toggled};
use std::collections::{HashMap, HashSet, VecDeque};

fn bit(a: Press) -> u16 {
    1 << a as u16
}

const REST: (f32, f32) = (0.0, 0.0);

/// A logic past its settle time, at t = 1.
fn ready() -> Logic {
    let mut l = Logic::new(0.0);
    assert!(l.step(0, REST, 1.0).is_empty());
    l
}

#[test]
fn a_held_direction_repeats_and_a_button_does_not() {
    let mut l = ready();
    assert_eq!(l.step(bit(Down), REST, 1.0), [Down]);
    assert!(l.step(bit(Down), REST, 1.39).is_empty());
    assert_eq!(l.step(bit(Down), REST, 1.41), [Down]);
    assert!(l.step(bit(Down), REST, 1.45).is_empty());
    assert_eq!(l.step(bit(Down), REST, 1.51), [Down]);
    assert!(l.step(0, REST, 1.52).is_empty());
    assert_eq!(l.step(bit(Go), REST, 2.0), [Go]);
    assert!((0..50).all(|i| l.step(bit(Go), REST, 2.0 + i as f64 * 0.1).is_empty()));
}

#[test]
fn the_stick_has_a_dead_zone_and_keeps_its_axis() {
    let mut l = ready();
    assert!(l.step(0, (0.2, -0.45), 1.0).is_empty());
    assert_eq!(l.step(0, (0.1, 0.6), 1.1), [Down]);
    assert!(l.step(0, (0.0, 0.4), 1.2).is_empty()); // still held: no second press while it trembles
    assert!(l.step(0, (0.65, 0.6), 1.3).is_empty()); // about diagonal: still down
    assert_eq!(l.step(0, (0.9, 0.3), 1.35), [Right]);
    assert!(l.step(0, (0.3, 0.0), 1.4).is_empty());
    assert_eq!(l.step(0, (-1.0, 0.0), 1.5), [Left]);
}

#[test]
fn what_was_held_at_the_start_waits_for_its_release() {
    let mut l = Logic::new(0.0);
    assert!(l.step(0, REST, 0.0).is_empty()); // a controller's first report can come late
    assert!((1..40).all(|i| l.step(bit(Go) | bit(Start), (0.0, 1.0), i as f64 * 0.1).is_empty()));
    assert_eq!(l.step(bit(Go) | bit(Start) | bit(Back), (0.0, 1.0), 4.0), [Back]); // a new one counts
    assert!(l.step(0, REST, 4.1).is_empty());
    assert_eq!(l.step(bit(Go), REST, 4.2), [Go]);
}

/// The launcher without a window, on its own data folder, driven by `Press`es.
struct Drive {
    app: App,
    ctx: egui::Context,
    tx: mpsc::Sender<Sent>,
    size: egui::Vec2,
    focused: bool,
    /// When egui wants the next frame.
    next: Duration,
    /// What each control says it is, for screen readers.
    nodes: HashMap<accesskit::NodeId, accesskit::Node>,
    tex: HashMap<egui::TextureId, egui::ColorImage>,
}

impl Drive {
    fn frame(&mut self, acts: &[Press], events: Vec<Event>) {
        for a in acts {
            self.tx.send((Instant::now(), *a, &XBOX)).unwrap();
        }
        let mut raw = egui::RawInput { screen_rect: Some(egui::Rect::from_min_size(egui::Pos2::ZERO, self.size)), time: Some(self.ctx.input(|i| i.time) + 0.5), focused: self.focused, events, ..Default::default() };
        self.app.pad.hook(&self.ctx, &mut raw, self.app.capture.is_some());
        let mut o = self.ctx.run_ui(raw, |ui| self.app.draw(ui));
        let mut c = crate::shots::Canvas::default();
        c.tex = std::mem::take(&mut self.tex);
        c.apply(&o.textures_delta);
        o.textures_delta.clear();
        self.tex = c.tex;
        self.next = o.viewport_output[&egui::ViewportId::ROOT].repaint_delay;
        self.nodes = o.platform_output.accesskit_update.into_iter().flat_map(|u| u.nodes).collect();
    }

    fn settle(&mut self) {
        (0..4).for_each(|_| self.frame(&[], Vec::new()));
    }

    /// Nothing asks for another frame: the launcher sleeps until the next press.
    fn assert_idle(&mut self) {
        self.settle();
        assert_eq!(self.next, Duration::MAX);
    }

    fn press(&mut self, a: Press) {
        self.frame(&[a], Vec::new());
        self.settle();
    }

    fn key(&mut self, key: Key) {
        self.frame(&[], [true, false].map(|pressed| Event::Key { key, physical_key: None, pressed, repeat: false, modifiers: egui::Modifiers::NONE }).to_vec());
        self.settle();
    }

    fn focus(&self) -> Option<egui::Id> {
        self.ctx.memory(|m| m.focused())
    }

    fn focus_on(&mut self, f: egui::Id) {
        self.ctx.memory_mut(|m| m.request_focus(f));
        self.settle();
        assert_eq!(self.focus(), Some(f));
    }

    fn open(&mut self, page: Page, sel: usize) {
        self.app.page = page;
        self.app.sel = sel;
        self.settle();
        if self.focus().is_none() {
            self.press(Down);
        }
        assert!(self.focus().is_some(), "nothing has the focus");
    }

    /// Every control of the page (or open dialog) that can be used.
    fn controls(&self) -> Vec<egui::Id> {
        let layer = self.app.pad.scopes.last().unwrap().0.1;
        self.ctx.viewport(|v| v.prev_pass.widgets.get_layer(layer).filter(|w| w.enabled && w.sense.is_focusable()).map(|w| w.id).collect())
    }

    fn describe(&self, f: egui::Id) -> String {
        format!("{f:?} at {:?}", self.ctx.read_response(f).map(|r| r.rect))
    }

    /// Walks with the D-pad only: every control can be reached from the first one, is on screen then, and leads back.
    fn walk(&mut self, what: &str) {
        let start = self.focus().unwrap();
        let mut ways: HashMap<egui::Id, HashSet<egui::Id>> = HashMap::new();
        let mut todo = VecDeque::from([start]);
        while let Some(f) = todo.pop_front() {
            if ways.contains_key(&f) {
                continue;
            }
            let mut to = HashSet::new();
            for d in [Up, Down, Left, Right] {
                self.focus_on(f);
                let r = self.ctx.read_response(f).unwrap();
                assert!(r.interact_rect.height() >= r.rect.height().min(100.0) - 1.0, "{what}: not in view: {}", self.describe(f));
                self.press(d);
                to.insert(self.focus().unwrap());
            }
            todo.extend(&to);
            ways.insert(f, to);
        }
        let all = self.controls();
        let missed: Vec<_> = all.iter().filter(|c| !ways.contains_key(c)).map(|c| self.describe(*c)).collect();
        assert!(missed.is_empty(), "{what}: {} of {} not reached: {missed:#?}", missed.len(), all.len());
        let mut back = HashSet::from([start]);
        while let Some(f) = ways.iter().find(|(f, to)| !back.contains(*f) && to.iter().any(|t| back.contains(t))).map(|w| *w.0) {
            back.insert(f);
        }
        let stuck: Vec<_> = ways.keys().filter(|f| !back.contains(f)).map(|f| self.describe(*f)).collect();
        assert!(stuck.is_empty(), "{what}: no way back from {stuck:#?}");
        eprintln!("{what}: {} controls", all.len());
        self.focus_on(start);
    }

    /// The focused control is one that waits for a key (the choices are narrower, the lists say what they are).
    fn is_key_button(&self, f: egui::Id) -> bool {
        self.nodes[&f.accesskit_id()].toggled().is_some() && self.nodes[&f.accesskit_id()].role() == Role::Button && self.ctx.read_response(f).unwrap().rect.width() == 170.0
    }

    /// A, but only on this button: the others would open windows.
    fn go_on(&mut self, label: &str) {
        let f = self.focus().unwrap();
        assert_eq!(self.nodes[&f.accesskit_id()].label(), Some(label));
        self.press(Go);
    }

    fn values(&self) -> String {
        format!("{:?}{:?}", self.app.cfg, self.app.settings)
    }

    /// Changes every list, checkbox, slider, choice and number of the page with the controller alone.
    fn change_all(&mut self, what: &str) {
        let (cfg, settings) = (self.app.cfg.clone(), self.app.settings.clone());
        let mut n = HashMap::<String, usize>::new();
        for f in self.controls() {
            self.focus_on(f);
            let info = self.nodes[&f.accesskit_id()].clone();
            let before = self.values();
            let kind = format!("{:?}", info.role());
            match info.role() {
                Role::ComboBox => {
                    self.press(Go);
                    assert!(self.app.pad.overlay, "{what}: the list did not open: {info:?}");
                    let on = self.focus();
                    self.press(Down);
                    if self.focus() == on {
                        self.press(Up); // the last value was the current one
                    }
                    assert_ne!(self.focus(), on, "{what}: {info:?}");
                    self.press(Go);
                    assert!(!self.app.pad.overlay, "{what}: the list stayed open: {info:?}");
                    assert_eq!(self.focus(), Some(f), "{what}: the focus did not come back: {info:?}");
                    // a button used elsewhere is refused, with a message
                    if self.app.hk_msg.take().is_some() {
                        continue;
                    }
                }
                Role::CheckBox => self.press(Go),
                Role::Slider => self.press(if info.numeric_value() == Some(0.0) { Right } else { Left }),
                // "Keep per game"; the others are the number boxes of sliders, which the slider itself changes
                Role::SpinButton if info.max_numeric_value() == Some(30.0) => self.press(Right),
                _ if info.toggled() == Some(Toggled::False) && !self.is_key_button(f) => self.press(Go),
                _ => continue,
            }
            assert_ne!(self.values(), before, "{what}: did not change: {info:?}");
            *n.entry(kind).or_default() += 1;
            (self.app.cfg, self.app.settings) = (cfg.clone(), settings.clone());
            self.settle();
        }
        eprintln!("{what}: changed {n:?}");
    }

    /// `PRM_SHOT_DIR`: a small picture of the focused state.
    fn shot(&mut self, name: &str) {
        let Some(dir) = std::env::var_os("PRM_SHOT_DIR").map(PathBuf::from) else { return };
        std::fs::create_dir_all(&dir).unwrap();
        self.settle();
        let size = std::mem::replace(&mut self.size, egui::vec2(960.0, 420.0));
        self.settle();
        crate::shots::render(&mut self.app, &self.ctx, &mut self.tex, self.size, &dir.join(name));
        self.size = size;
        self.settle();
    }
}

/// `drive` changes settings, which are saved: it runs in a process of its own with an empty data folder.
#[test]
fn every_control_can_be_used_with_a_controller() {
    let tmp = std::env::temp_dir().join(format!("prm-pad-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&tmp);
    std::fs::create_dir_all(&tmp).unwrap();
    let out = std::process::Command::new(std::env::current_exe().unwrap())
        .args(["--exact", "pad::tests::drive", "--ignored", "--nocapture"])
        .envs([("APPDATA", &tmp), ("XDG_DATA_HOME", &tmp), ("PRM_PAD_TEST", &tmp)])
        .output()
        .unwrap();
    let _ = std::fs::remove_dir_all(&tmp);
    let text = String::from_utf8_lossy(&out.stdout) + String::from_utf8_lossy(&out.stderr);
    assert!(out.status.success() && text.contains("1 passed"), "{text}");
    println!("{text}");
}

#[test]
#[ignore = "run by every_control_can_be_used_with_a_controller"]
fn drive() {
    let Some(tmp) = std::env::var_os("PRM_PAD_TEST").map(PathBuf::from) else { return };
    let image = tmp.join("game.3ds");
    std::fs::write(&image, "").unwrap();
    let ctx = egui::Context::default();
    style(&ctx);
    let mut cfg = LauncherConfig { reduce_motion: true, scanned: true, ..Default::default() };
    let _ = disc::identify_cached(&mut cfg.disc_cache, &image);
    for c in cfg.disc_cache.values_mut() {
        c.result = Ok(disc::Disc { serial: SMT4_TITLE.into(), problem: None });
    }
    cfg.games[2].discs.insert("en".into(), image.to_string_lossy().into_owned());
    let mut app = crate::shots::app(cfg, load_logo().map(|i| ctx.load_texture("logo", i, egui::TextureOptions::LINEAR)));
    let (tx, rx) = mpsc::channel();
    app.pad.rx = Some(rx);
    let mut d = Drive { app, ctx, tx, size: egui::vec2(960.0, 740.0), focused: true, next: Duration::ZERO, nodes: Default::default(), tex: Default::default() };
    d.ctx.enable_accesskit();
    let now = playtime::now();
    for i in 0..10 {
        let name = d.app.cfg.games[2].name.clone();
        d.app.play.record(&name, playtime::Session { start: now - 9000 + i * 900, secs: 600, serial: SMT4_TITLE.into(), ok: true });
    }
    let fx = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests").join("fixtures").join("achievements");
    d.app.ach = vec![achievements::load("p2ep", &fx, &[fx.join("save")]), achievements::load("p2is", &fx, &[])];

    // Without the focus nothing counts; the first press only shows where the focus is.
    d.assert_idle();
    assert_eq!(d.focus(), None);
    d.focused = false;
    d.press(Next);
    d.press(Down);
    assert!(d.app.page == Page::Library && d.focus().is_none());
    d.focused = true;
    d.press(Go);
    let first = d.focus().expect("the first card");
    assert!(d.app.page == Page::Library);

    // The mouse takes the ring and the hints away; the next press finds the same place.
    d.press(Right);
    let second = d.focus().unwrap();
    d.assert_idle();
    assert_ne!(first, second);
    d.shot("1-library.png");
    let mouse = |x| vec![Event::PointerMoved(egui::pos2(x, 300.0))];
    d.frame(&[], mouse(300.0));
    d.frame(&[], mouse(302.0));
    assert!(d.focus() == Some(second) && d.app.pad.using.is_some(), "a nudge is not a move");
    d.frame(&[], mouse(320.0));
    d.settle();
    assert!(d.focus().is_none() && d.app.pad.using.is_none());
    d.press(Left);
    assert_eq!(d.focus(), Some(second));
    // so do the arrow keys and Tab, without the hints
    d.frame(&[], mouse(340.0));
    d.key(Key::ArrowDown);
    assert!(d.focus() == Some(second) && d.app.pad.using.is_none(), "{} {}", d.describe(d.focus().unwrap()), d.describe(second));
    d.key(Key::ArrowLeft);
    assert_eq!(d.focus(), Some(first));
    d.frame(&[], Vec::new());

    // Start on a card that is not ready opens it, like Enter
    d.press(Start);
    assert!(d.app.page == Page::Game);
    d.press(Back);

    // A opens a card, B returns to it, LB / RB turn the pages and also come back to it.
    d.press(Right);
    d.press(Go);
    assert!(d.app.page == Page::Game && d.focus() == Some(id("play")));
    d.press(Back);
    assert!(d.app.page == Page::Library && d.focus() == Some(second));
    d.press(Next);
    assert!(d.app.page == Page::Achievements);
    d.app.ach = vec![achievements::load("p2ep", &fx, &[fx.join("save")]), achievements::load("p2is", &fx, &[])]; // opening the page read the real ones
    d.press(Next);
    assert!(d.app.page == Page::Settings);
    d.press(Next);
    assert!(d.app.page == Page::Library && d.focus() == Some(second));
    d.press(Prev);
    assert!(d.app.page == Page::Settings);
    d.press(Back);
    assert!(d.app.page == Page::Library && d.focus() == Some(second));

    d.walk("library");

    // Settings
    save_launcher(&d.app.cfg).unwrap();
    for (set, _, roots) in backup::sets("") {
        backup::backup_set(&backup::backups_dir().join(set), &roots, 5, now - 3600).unwrap();
    }
    d.app.bk.list = None;
    d.open(Page::Settings, 0);
    d.shot("2-settings.png");
    d.walk("settings");
    d.change_all("settings");
    d.size.x = 600.0; // one column
    d.settle();
    d.walk("settings, narrow");
    d.size.x = 960.0;
    d.settle();
    // an open list: up and down stay in it, B closes only the list
    let list = d.controls().into_iter().find(|f| d.nodes[&f.accesskit_id()].role() == Role::ComboBox).unwrap();
    d.focus_on(list);
    d.press(Go);
    (0..20).for_each(|_| d.press(Down));
    assert!(d.app.pad.overlay);
    d.press(Next);
    d.press(Start);
    d.assert_idle();
    d.shot("3-settings-list.png");
    d.press(Back);
    assert!(d.app.page == Page::Settings && !d.app.pad.overlay && d.focus() == Some(list));

    // A restore starts on Cancel, and A there restores nothing
    let entry = d.app.bk.list.as_ref().unwrap().iter().find(|s| !s.1.is_empty()).map(|s| (s.0.clone(), s.1[0].clone())).unwrap();
    d.app.bk.confirm = Some(entry.clone());
    d.settle();
    d.shot("4-restore.png");
    d.walk("restore a backup");
    assert_eq!(d.controls().len(), 2);
    d.go_on("CANCEL");
    assert!(d.app.bk.confirm.is_none() && d.app.bk.msg.is_none());
    d.app.bk.confirm = Some(entry);
    d.settle();
    d.press(Back);
    assert!(d.app.bk.confirm.is_none() && d.app.bk.msg.is_none() && d.app.page == Page::Settings);

    // The update banner never has the focus by itself
    d.press(Back);
    d.app.upd = Upd::Available(update::Release { tag: "v99.0.0".into(), zip_url: String::new(), sha_url: String::new() });
    d.press(Next);
    d.press(Prev);
    assert!(d.app.page == Page::Library && d.focus() == Some(second));
    d.walk("library with an update");
    d.app.upd = Upd::None;

    // Game pages
    d.open(Page::Game, 0);
    d.shot("5-p2-game.png");
    d.walk("P2 game");
    d.change_all("P2 game");
    d.open(Page::Game, 2);
    d.walk("SMT IV game");
    d.change_all("SMT IV game");
    d.shot("6-smt4-game.png");

    // Import a save, from the list to the yes: it starts on Close and on Cancel, and B goes back one dialog
    import::tests::other(&tmp.join("Fork"), SMT4_TITLE, &[("sdds4game1.sav", import::tests::file(1, 700))]);
    let mine = ctr_dir(SMT4_TITLE).join("data/user/savedata").join(SMT4_TITLE).join("sdds4game1.sav");
    std::fs::create_dir_all(mine.parent().unwrap()).unwrap();
    std::fs::write(&mine, import::tests::file(2, 700)).unwrap();
    let button = d.controls().into_iter().find(|f| d.nodes[&f.accesskit_id()].label() == Some("Import a save...")).unwrap();
    d.focus_on(button);
    d.press(Go);
    d.walk("import a save");
    [Left, Up].map(|a| d.press(a));
    d.go_on("Import...");
    d.walk("import a save: yes or no");
    d.go_on("CANCEL");
    [Left, Up].map(|a| d.press(a));
    d.go_on("Import...");
    d.press(Back);
    [Left, Up].map(|a| d.press(a));
    d.go_on("Import...");
    assert_eq!(std::fs::read(&mine).unwrap(), import::tests::file(2, 700));
    d.press(Left);
    d.go_on("REPLACE");
    assert_eq!(std::fs::read(&mine).unwrap(), import::tests::file(1, 700));
    assert!(d.app.imp.done.is_some() && d.app.page == Page::Game);
    assert_eq!(d.focus(), Some(button));

    // Rebinding a key: A starts it, nothing navigates, B cancels, a key ends it and the focus is back on the button
    for sel in [0, 2] {
        d.open(Page::Game, sel);
        let key = d.controls().into_iter().find(|f| d.is_key_button(*f)).expect("a key button");
        d.focus_on(key);
        d.press(Go);
        assert!(d.app.capture.is_some());
        let waiting = d.app.capture;
        d.assert_idle();
        for a in [Up, Go, Start, Next, Down] {
            d.press(a);
        }
        assert!(d.app.capture == waiting && d.app.page == Page::Game && d.focus().is_none());
        d.shot(if sel == 0 { "7-rebind.png" } else { "7b-rebind-smt4.png" });
        d.press(Back);
        assert!(d.app.capture.is_none() && d.app.page == Page::Game && d.focus() == Some(key));
        let before = d.values();
        d.press(Go);
        assert!(d.app.capture.is_some());
        d.key(Key::K);
        assert!(d.app.capture.is_none() && d.values() != before && d.focus() == Some(key));
    }

    // Resetting the playtime asks, starting on Cancel
    let name = d.app.cfg.games[2].name.clone();
    d.app.confirm_reset = true;
    d.settle();
    d.go_on("Cancel");
    assert!(!d.app.confirm_reset && d.app.play.games.contains_key(&name));

    // Achievements: each one can be brought into view
    d.app.ach.clear();
    d.open(Page::Achievements, 0); // nothing there but Back
    d.press(Back);
    d.app.ach = vec![achievements::load("p2ep", &fx, &[fx.join("save")]), achievements::load("p2is", &fx, &[])];
    d.open(Page::Achievements, 0);
    d.shot("8-achievements.png");
    d.walk("achievements");
    d.press(Go);
    assert!(d.app.ach_sel.is_some());
    d.press(Down);
    d.shot("9-achievements-game.png");
    d.walk("achievements of a game");
    d.press(Back);
    assert!(d.app.page == Page::Achievements && d.app.ach_sel.is_none());

    // Start plays: here the game's program is missing, which opens the failure dialog on Close
    d.open(Page::Game, 2);
    assert!(!disc::ctr_tool().exists());
    d.press(Start);
    assert!(d.app.failure.is_some());
    d.settle();
    d.shot("10-failure.png");
    d.walk("failure");
    d.go_on("CLOSE");
    assert!(d.app.failure.is_none());
}

/// The real reader with the real SDL3 (put it next to the test program first) and a controller made of software:
/// plugged in, pressed, and ignored while the window has no focus.
#[test]
#[ignore = "needs SDL3 next to the test program"]
fn reads_a_controller_through_sdl() {
    use std::ffi::{c_int, c_void};
    #[repr(C)]
    struct Desc {
        version: u32,
        /// type, padding, vendor, product, axes, buttons, balls, hats, touchpads, sensors, padding
        n: [u16; 12],
        masks: [u32; 2],
        name: *const std::ffi::c_char,
        rest: [usize; 11],
    }
    let secs: u64 = std::env::var("PRM_PAD_IDLE").ok().and_then(|s| s.parse().ok()).unwrap_or(2);
    let ctx = egui::Context::default();
    let pad = Pad::new(&ctx);
    let r = pad.reader.as_ref().unwrap();
    let focus = |on| {
        r.focused.store(on, Ordering::Release);
        r.thread.unpark();
    };
    focus(true);
    std::thread::sleep(Duration::from_secs(secs)); // measured from outside: no controller
    let path = std::env::current_exe().unwrap().with_file_name(if cfg!(windows) { "SDL3.dll" } else { "libSDL3.so.0" });
    // SAFETY: SDL's virtual joystick functions with the struct of its ABI; the same library the reader loaded.
    unsafe {
        let lib = libloading::Library::new(path).unwrap();
        let attach = *lib.get::<unsafe extern "C" fn(*const Desc) -> u32>(b"SDL_AttachVirtualJoystick\0").unwrap();
        let open = *lib.get::<unsafe extern "C" fn(u32) -> *mut c_void>(b"SDL_OpenJoystick\0").unwrap();
        let button = *lib.get::<unsafe extern "C" fn(*mut c_void, c_int, bool) -> bool>(b"SDL_SetJoystickVirtualButton\0").unwrap();
        let desc = Desc { version: size_of::<Desc>() as u32, n: [1, 0, 0x054c, 0x0ce6, 6, 15, 0, 0, 0, 0, 0, 0], masks: [0; 2], name: c"test".as_ptr(), rest: [0; 11] };
        let joy = open(attach(&desc));
        assert!(!joy.is_null());
        let press = |b, on| {
            button(joy, b, on);
            std::thread::sleep(Duration::from_millis(100));
        };
        let got = || pad.rx.as_ref().unwrap().try_iter().map(|s| (s.1, s.2[0])).collect::<Vec<_>>();
        press(0, true); // held while it is plugged in
        std::thread::sleep(Duration::from_secs(2));
        assert!(got().is_empty());
        press(0, false);
        for (b, act) in BUTTONS.into_iter().zip(ACTS) {
            press(b, true);
            press(b, false);
            assert_eq!(got(), [(act, "CROSS")]);
        }
        std::thread::sleep(Duration::from_secs(secs)); // and with one connected
        focus(false);
        std::thread::sleep(Duration::from_millis(100));
        press(0, true);
        focus(true);
        std::thread::sleep(Duration::from_secs(1));
        assert!(got().is_empty(), "held when the focus came back");
        press(0, false);
        press(0, true);
        assert_eq!(got(), [(Go, "CROSS")]);
    }
}
