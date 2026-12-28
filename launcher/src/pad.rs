//! The launcher from the couch: a game controller drives egui's own keyboard focus.
//!
//! A thread reads the controllers through the SDL3 the games ship with and sends `Press`es, waking the window only for
//! those. `Pad::hook` turns them into the keys egui already understands before each frame; `Pad::after` keeps the
//! focus somewhere useful after it (page change, closed list, dialog). Arrow keys and Tab get the same.

use super::*;
use egui::{Event, FocusDirection, Key, LayerId, Order};
use std::sync::Arc;
use std::time::{Duration, Instant};

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Press {
    Up,
    Down,
    Left,
    Right,
    Go,
    Back,
    Prev,
    Next,
    Start,
}
use Press::*;

const ACTS: [Press; 9] = [Up, Down, Left, Right, Go, Back, Prev, Next, Start];
const DIRS: u16 = 0b1111;

/// The words for A, B, LB, RB and Start on this family of controllers.
type Names = [&'static str; 5];
const XBOX: Names = ["A", "B", "LB", "RB", "START"];
const SONY: Names = ["CROSS", "CIRCLE", "L1", "R1", "OPTIONS"];
const NINTENDO: Names = ["B", "A", "L", "R", "+"]; // by position, as SDL reports them

const STICK_ON: f32 = 0.5;
const STICK_OFF: f32 = 0.35;
/// After (re)gaining the focus or a controller: the time its first report has to tell which buttons are already held.
const SETTLE: f64 = 0.4;
const REPEAT_FIRST: f64 = 0.4;
const REPEAT_NEXT: f64 = 0.09;
/// An act older than this was pressed while the window was busy (a file dialog): dropped.
const STALE: Duration = Duration::from_millis(300);

/// Controller state to acts: presses, repeat of a held direction, stick dead zone, and buttons that do not count
/// because they were already held when listening began.
pub struct Logic {
    ignore: u16,
    down: u16,
    stick: u16,
    settled: f64,
    repeat: f64,
}

impl Logic {
    /// Start listening at `now`: whatever is held counts only once it was released.
    pub fn new(now: f64) -> Self {
        Self { ignore: !0, down: 0, stick: 0, settled: now + SETTLE, repeat: 0.0 }
    }

    /// The stick as one direction. Past the dead zone it keeps its axis until the other one clearly wins.
    fn stick(&mut self, (x, y): (f32, f32)) -> u16 {
        let along = |horizontal: u16| if self.stick & horizontal != 0 { 1.3 } else { 1.0 };
        let limit = if self.stick == 0 { STICK_ON } else { STICK_OFF };
        self.stick = if x.abs().max(y.abs()) < limit {
            0
        } else if x.abs() * along(1 << Left as u16 | 1 << Right as u16) > y.abs() * along(1 << Up as u16 | 1 << Down as u16) {
            1 << if x < 0.0 { Left } else { Right } as u16
        } else {
            1 << if y < 0.0 { Up } else { Down } as u16
        };
        self.stick
    }

    /// `buttons`: one bit per `Press`. `now` in seconds.
    pub fn step(&mut self, buttons: u16, stick: (f32, f32), now: f64) -> Vec<Press> {
        let all = buttons | self.stick(stick);
        if now < self.settled {
            return Vec::new();
        }
        self.ignore &= all;
        let down = all & !self.ignore;
        let mut fire = down & !self.down;
        self.down = down;
        if fire & DIRS != 0 {
            self.repeat = now + REPEAT_FIRST;
        } else if down & DIRS != 0 && now >= self.repeat {
            fire |= down & DIRS;
            self.repeat = now + REPEAT_NEXT;
        }
        ACTS.into_iter().filter(|a| fire & 1 << *a as u16 != 0).collect()
    }
}

/// The few SDL3 functions the reader needs, from the library that ships next to the launcher.
mod sdl {
    use std::ffi::{c_char, c_int, c_void};

    macro_rules! api {
        ($($name:ident: fn($($t:ty),*) $(-> $r:ty)?;)*) => {
            #[allow(non_snake_case)]
            pub struct Api { $(pub $name: unsafe extern "C" fn($($t),*) $(-> $r)?,)* }
            impl Api {
                /// None: no SDL3 here (the launcher then works without controllers).
                pub fn load(path: &std::path::Path) -> Option<Self> {
                    // SAFETY: SDL3's own library, never unloaded; the signatures are those of SDL 3's stable ABI.
                    unsafe {
                        let lib = Box::leak(Box::new(libloading::Library::new(path).ok()?));
                        Some(Self { $($name: *lib.get(concat!(stringify!($name), "\0").as_bytes()).ok()?,)* })
                    }
                }
            }
        };
    }
    api! {
        SDL_SetMainReady: fn();
        SDL_SetHint: fn(*const c_char, *const c_char) -> bool;
        SDL_Init: fn(u32) -> bool;
        SDL_UpdateGamepads: fn();
        SDL_FlushEvents: fn(u32, u32);
        SDL_GetGamepads: fn(*mut c_int) -> *mut u32;
        SDL_free: fn(*mut c_void);
        SDL_OpenGamepad: fn(u32) -> *mut c_void;
        SDL_CloseGamepad: fn(*mut c_void);
        SDL_GetGamepadType: fn(*mut c_void) -> c_int;
        SDL_GetGamepadButton: fn(*mut c_void, c_int) -> bool;
        SDL_GetGamepadAxis: fn(*mut c_void, c_int) -> i16;
    }
}

/// SDL_GamepadButton of each act, in the order of `ACTS`.
const BUTTONS: [i32; 9] = [11, 12, 13, 14, 0, 1, 9, 10, 6];

/// Every connected controller, read as one.
struct Pads {
    api: sdl::Api,
    open: Vec<(u32, *mut std::ffi::c_void)>,
}

impl Pads {
    fn new(path: &std::path::Path) -> Option<Self> {
        let api = sdl::Api::load(path)?;
        // SAFETY: plain SDL calls with NUL-terminated strings; SDL is used from this thread only.
        unsafe {
            for (k, v) in [
                (c"SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", c"1"), // SDL has no window here; the launcher checks its own focus
                (c"SDL_NO_SIGNAL_HANDLERS", c"1"),
                (c"SDL_TIMER_RESOLUTION", c"0"), // no 1 ms system timer
            ] {
                (api.SDL_SetHint)(k.as_ptr(), v.as_ptr());
            }
            (api.SDL_SetMainReady)();
            (api.SDL_Init)(0x2000).then_some(Self { api, open: Vec::new() }) // SDL_INIT_GAMEPAD
        }
    }

    fn update(&self) {
        // SAFETY: SDL was initialised by `new`. Nothing takes its events: drop them all.
        unsafe {
            (self.api.SDL_UpdateGamepads)();
            (self.api.SDL_FlushEvents)(0, 0xffff);
        }
    }

    /// Opens what was plugged in and closes what is gone. True when something changed.
    fn scan(&mut self) -> bool {
        // SAFETY: SDL_GetGamepads returns `n` ids (or null), freed with SDL_free; handles are closed once.
        unsafe {
            let mut n = 0;
            let list = (self.api.SDL_GetGamepads)(&mut n);
            let ids = if list.is_null() { Vec::new() } else { std::slice::from_raw_parts(list, n.max(0) as usize).to_vec() };
            (self.api.SDL_free)(list.cast());
            let before: Vec<u32> = self.open.iter().map(|p| p.0).collect();
            for (_, p) in self.open.extract_if(.., |p| !ids.contains(&p.0)) {
                (self.api.SDL_CloseGamepad)(p);
            }
            for id in ids.into_iter().filter(|i| !before.contains(i)) {
                let p = (self.api.SDL_OpenGamepad)(id);
                if !p.is_null() {
                    self.open.push((id, p));
                }
            }
            !self.open.iter().map(|p| p.0).eq(before)
        }
    }

    /// Buttons, left stick, and the words of the controller in use (the last one with something pressed).
    fn read(&self, names: &mut &'static Names) -> (u16, (f32, f32)) {
        let (mut all, mut stick) = (0, (0.0f32, 0.0f32));
        for &(_, p) in &self.open {
            // SAFETY: open handles; a controller that was just unplugged reads as released.
            let (b, x, y, kind) = unsafe {
                let b = BUTTONS.iter().enumerate().fold(0u16, |m, (i, b)| m | u16::from((self.api.SDL_GetGamepadButton)(p, *b)) << i);
                let axis = |a| (self.api.SDL_GetGamepadAxis)(p, a) as f32 / 32767.0;
                (b, axis(0), axis(1), (self.api.SDL_GetGamepadType)(p))
            };
            all |= b;
            if x.abs().max(y.abs()) > stick.0.abs().max(stick.1.abs()) {
                stick = (x, y);
            }
            if b != 0 || x.abs().max(y.abs()) > STICK_ON {
                *names = match kind {
                    4..=6 => &SONY,
                    7..=11 => &NINTENDO,
                    _ => &XBOX,
                };
            }
        }
        (all, stick)
    }
}

type Sent = (Instant, Press, &'static Names);

struct Reader {
    thread: std::thread::Thread,
    focused: Arc<AtomicBool>,
}

/// The reader thread: asleep while the window has no focus, one look per second for a new controller while there is
/// none, 60 reads per second with one.
fn read_loop(ctx: &egui::Context, focused: &AtomicBool, tx: &mpsc::Sender<Sent>) {
    let wait = || while !focused.load(Ordering::Acquire) { std::thread::park() };
    wait();
    let lib = if cfg!(windows) { "SDL3.dll" } else { "libSDL3.so.0" };
    let Some(path) = std::env::current_exe().ok().map(|p| p.with_file_name(lib)) else { return };
    let Some(mut pads) = Pads::new(&path) else { return };
    let (t0, mut names) = (Instant::now(), &XBOX);
    let mut logic = Logic::new(0.0);
    let mut scanned = None::<Instant>;
    loop {
        if !focused.load(Ordering::Acquire) {
            wait();
            logic = Logic::new(t0.elapsed().as_secs_f64());
        }
        pads.update();
        if scanned.is_none_or(|t| t.elapsed() >= Duration::from_millis(900)) {
            scanned = Some(Instant::now());
            if pads.scan() {
                logic = Logic::new(t0.elapsed().as_secs_f64());
            }
        }
        if pads.open.is_empty() {
            std::thread::park_timeout(Duration::from_secs(1));
            continue;
        }
        let (buttons, stick) = pads.read(&mut names);
        for act in logic.step(buttons, stick, t0.elapsed().as_secs_f64()) {
            if tx.send((Instant::now(), act, names)).is_err() {
                return;
            }
            ctx.request_repaint();
        }
        std::thread::sleep(Duration::from_millis(16));
    }
}

/// What a frame showed: the page (with its game) and the layer that takes input (page, list or dialog).
type Scope = (egui::Id, LayerId);

#[derive(Default)]
pub struct Pad {
    reader: Option<Reader>,
    rx: Option<mpsc::Receiver<Sent>>,
    /// Focus navigation in use (controller, arrows or Tab), as opposed to the mouse.
    nav: bool,
    /// The controller in use: its button names, for the hints.
    using: Option<&'static Names>,
    pointer: Option<egui::Pos2>,
    capturing: bool,
    /// A direction for `after` to move in: a focused text field would keep the arrow key.
    dir: Option<FocusDirection>,
    /// Up (-1) or down (1) was pressed in the last frame.
    vertical: f32,
    turn: isize,
    start: bool,
    /// The scopes open now, the shown one last, each with the control that had the focus.
    scopes: Vec<(Scope, Option<egui::Id>)>,
    popup: Option<LayerId>,
    overlay: bool,
    /// Widgets drawn before the page's own ones (the header).
    header: usize,
}

fn nav_id() -> egui::Id {
    id("pad_nav")
}

fn navigating(ctx: &egui::Context) -> bool {
    ctx.data(|d| d.get_temp(nav_id())).unwrap_or(false)
}

/// The control a list, dialog or page starts on (default: its first one).
pub fn home(r: &egui::Response) {
    let pass = r.ctx.cumulative_pass_nr();
    r.ctx.data_mut(|d| d.insert_temp(id(("pad_home", r.layer_id)), (pass, r.id)));
}

/// `home`, and it takes the focus when it appears: the safe answer of a question asked in the page.
pub fn safe(r: &egui::Response) {
    home(r);
    let pass = r.ctx.cumulative_pass_nr();
    let last = r.ctx.data_mut(|d| std::mem::replace(d.get_temp_mut_or(id(("pad_safe", r.id)), 0u64), pass));
    if last + 1 < pass && navigating(&r.ctx) {
        r.request_focus();
    }
}

/// `selectable_value` for a drop-down list: opens on the current value; choosing with a button or key closes it too.
pub fn pick<T: PartialEq>(ui: &mut egui::Ui, cur: &mut T, v: T, label: impl Into<egui::WidgetText>) -> bool {
    let on = *cur == v;
    let r = ui.selectable_value(cur, v, label.into());
    if on {
        home(&r);
    }
    if r.clicked() {
        ui.close();
    }
    r.changed()
}

/// A whole number's field: left and right on a controller change it. True when they did.
pub fn steps(r: &egui::Response, v: &mut u32, max: u32) -> bool {
    r.ctx.data_mut(|d| d.insert_temp(id("pad_steps"), r.id));
    let by = r.ctx.data_mut(|d| d.remove_temp::<i32>(id("pad_step"))).unwrap_or(0);
    let old = std::mem::replace(v, v.saturating_add_signed(by).min(max));
    *v != old
}

/// How many widgets the page's layer has so far in this pass.
fn drawn(ctx: &egui::Context) -> usize {
    ctx.viewport(|v| v.this_pass.widgets.get_layer(LayerId::background()).count())
}

/// Last thing inside a scroll area: brings a newly focused control to its middle.
pub fn follow(ui: &egui::Ui) {
    let ctx = ui.ctx();
    let end = drawn(ctx);
    ctx.data_mut(|d| d.insert_temp(id("pad_scrolled"), end));
    let Some(f) = ctx.memory(|m| m.focused()).filter(|_| navigating(ctx)) else { return };
    let Some(r) = ctx.read_response(f).filter(|r| r.layer_id == ui.layer_id() && ui.min_rect().contains(r.rect.center())) else { return };
    if ctx.data_mut(|d| d.get_temp(id("pad_followed")) != Some(f)) {
        ctx.data_mut(|d| d.insert_temp(id("pad_followed"), f));
        let how = if REDUCE.load(Ordering::Relaxed) { egui::style::ScrollAnimation::none() } else { ui.style().scroll_animation };
        ui.scroll_to_rect_animation(r.rect, Some(egui::Align::Center), how);
    }
}

impl Pad {
    pub fn new(ctx: &egui::Context) -> Self {
        let (tx, rx) = mpsc::channel();
        let focused = Arc::new(AtomicBool::new(false));
        let (ctx, flag) = (ctx.clone(), focused.clone());
        let thread = std::thread::spawn(move || read_loop(&ctx, &flag, &tx)).thread().clone();
        Self { reader: Some(Reader { thread, focused }), rx: Some(rx), ..Default::default() }
    }

    fn set_nav(&mut self, ctx: &egui::Context, on: bool) {
        if self.nav != on {
            self.nav = on;
            ctx.data_mut(|d| {
                d.insert_temp(nav_id(), on);
                d.remove::<egui::Id>(id("pad_followed"));
            });
        }
    }

    /// Before a frame. `capturing`: a hotkey waits for its key, so nothing navigates and Back only cancels.
    pub fn hook(&mut self, ctx: &egui::Context, raw: &mut egui::RawInput, capturing: bool) {
        if let Some(r) = &self.reader {
            if r.focused.swap(raw.focused, Ordering::Release) != raw.focused {
                r.thread.unpark();
            }
        }
        self.capturing = capturing;
        let text = ctx.text_edit_focused();
        for e in &raw.events {
            let mouse = match e {
                Event::Key { key, pressed: true, .. } => {
                    self.using = None;
                    let arrow = matches!(key, Key::ArrowUp | Key::ArrowDown | Key::ArrowLeft | Key::ArrowRight);
                    if !capturing && (*key == Key::Tab || arrow && !text) {
                        self.set_nav(ctx, true);
                    }
                    false
                }
                // a nudged table is not a hand on the mouse
                Event::PointerMoved(p) => {
                    let moved = self.pointer.is_some_and(|q| q.distance(*p) > 3.0);
                    if moved || self.pointer.is_none() {
                        self.pointer = Some(*p);
                    }
                    moved
                }
                Event::PointerButton { .. } | Event::MouseWheel { .. } => true,
                _ => false,
            };
            if mouse && self.nav {
                self.set_nav(ctx, false);
                self.using = None;
                if !text {
                    ctx.memory_mut(|m| m.focused().map(|f| m.surrender_focus(f)));
                }
            }
        }
        let acts: Vec<Sent> = self.rx.iter().flat_map(|r| r.try_iter()).filter(|a| raw.focused && a.0.elapsed() < STALE).collect();
        let mut press = |key| raw.events.extend([true, false].map(|pressed| Event::Key { key, physical_key: None, pressed, repeat: false, modifiers: egui::Modifiers::NONE }));
        for (_, act, names) in acts {
            self.using = Some(names);
            if capturing {
                if act == Back {
                    press(Key::Escape);
                }
                continue;
            }
            let shown = self.nav && ctx.memory(|m| m.focused()).is_some();
            self.set_nav(ctx, true);
            let steps = ctx.memory(|m| m.focused()).is_some_and(|f| ctx.data(|d| d.get_temp(id("pad_steps"))) == Some(f));
            match act {
                Back => press(Key::Escape),
                Prev | Next if !self.overlay => self.turn = if act == Prev { -1 } else { 1 },
                Start if !self.overlay => self.start = true,
                Prev | Next | Start => {}
                _ if !shown => {} // the first press only shows where the focus is
                Go => press(Key::Space), // a click: Enter on a card would play
                Left | Right if text && steps => ctx.data_mut(|d| { d.insert_temp(id("pad_step"), if act == Left { -1 } else { 1 }); }),
                Up if text => self.dir = Some(FocusDirection::Up),
                Down if text => self.dir = Some(FocusDirection::Down),
                Left if text => self.dir = Some(FocusDirection::Left),
                Right if text => self.dir = Some(FocusDirection::Right),
                Up => press(Key::ArrowUp),
                Down => press(Key::ArrowDown),
                Left => press(Key::ArrowLeft),
                Right => press(Key::ArrowRight),
            }
        }
        if capturing {
            // or the key would also press or leave the button that waits for it; it gets the focus back afterwards
            ctx.memory_mut(|m| m.focused().map(|f| m.surrender_focus(f)));
        }
    }

    /// Start was pressed in this frame (asks once).
    pub fn start(&mut self) -> bool {
        std::mem::take(&mut self.start)
    }

    /// The header is drawn: what follows is the page.
    pub fn page_begins(&mut self, ctx: &egui::Context) {
        self.header = drawn(ctx);
    }

    /// After a frame that showed `page`: puts the focus where it belongs, if it is in use, and marks it.
    pub fn after(&mut self, ctx: &egui::Context, page: impl std::hash::Hash + std::fmt::Debug) {
        let on_screen = |l: &LayerId| ctx.viewport(|v| v.this_pass.widgets.get_layer(*l).next().is_some());
        let popup = egui::Popup::is_any_open(ctx).then(|| ctx.memory(|m| m.areas().top_layer_id(Order::Foreground))).flatten().filter(on_screen);
        if let (Some(l), true) = (popup, self.nav) {
            ctx.memory_mut(|m| m.set_modal_layer(l)); // the arrows stay in the open list
        }
        let old = std::mem::replace(&mut self.popup, popup);
        let modal = popup.or_else(|| ctx.memory(|m| m.top_modal_layer()).filter(|l| Some(*l) != old && on_screen(l)));
        self.overlay = modal.is_some();
        let layer = modal.unwrap_or(LayerId::background());
        let scope = (id(page), layer);

        let open = self.scopes.len();
        match self.scopes.iter().position(|s| s.0 == scope) {
            Some(i) => self.scopes.truncate(i + 1),
            None => self.scopes.push((scope, None)),
        }
        let changed = self.scopes.len() != open;
        let last = self.scopes.last_mut().unwrap();
        let here = |f: &egui::Id| ctx.viewport(|v| v.this_pass.widgets.get(*f).is_some_and(|w| w.layer_id == layer && w.enabled && w.sense.is_focusable()));
        let focused = ctx.memory(|m| m.focused());
        if self.capturing {
            ctx.memory_mut(|m| focused.map(|f| m.surrender_focus(f)));
            return;
        }
        if let (Some(f), false) = (focused.filter(here), changed) {
            let from = last.1.replace(f);
            if let Some(t) = from.filter(|p| *p != f && modal.is_none()).and_then(|p| self.skipped(ctx, p, f)) {
                self.scopes.last_mut().unwrap().1 = Some(t);
                self.vertical = 0.0;
                ctx.memory_mut(|m| m.request_focus(t));
                ctx.request_discard("focus"); // this pass would show the wrong control for a moment
                return;
            }
            self.vertical = match self.dir {
                Some(FocusDirection::Up) => -1.0,
                Some(FocusDirection::Down) => 1.0,
                _ => ctx.input(|i| i.key_pressed(Key::ArrowDown) as i8 as f32 - i.key_pressed(Key::ArrowUp) as i8 as f32),
            };
            if let Some(d) = self.dir.take() {
                ctx.memory_mut(|m| m.move_focus(d));
            }
            if self.nav {
                self.mark(ctx, f);
            }
            return;
        }
        self.dir = None;
        if !self.nav {
            return;
        }
        let pass = ctx.cumulative_pass_nr();
        let home = ctx.data(|d| d.get_temp::<(u64, egui::Id)>(id(("pad_home", layer)))).filter(|h| h.0 == pass).map(|h| h.1);
        let first = || {
            let skip = if modal.is_none() { self.header } else { 0 };
            let find = |skip| ctx.viewport(|v| v.this_pass.widgets.get_layer(layer).skip(skip).find(|w| w.enabled && w.sense.is_focusable()).map(|w| w.id));
            find(skip).or_else(|| find(0)) // a page with nothing to choose: Back
        };
        if let Some(f) = last.1.filter(here).or(home.filter(here)).or_else(first) {
            ctx.memory_mut(|m| {
                m.request_focus(f);
                m.move_focus(FocusDirection::None); // the key that brought it back does not also move it
            });
            ctx.data_mut(|d| d.remove::<egui::Id>(id("pad_followed")));
            ctx.request_repaint();
        }
    }

    /// egui looks for the next control within 45 degrees, so past a long text it can leave the scrolled part for PLAY
    /// or the header. When `to` is such an exit from `from`: the next control up or down there, if one was skipped.
    fn skipped(&self, ctx: &egui::Context, from: egui::Id, to: egui::Id) -> Option<egui::Id> {
        let end = ctx.data(|d| d.get_temp::<usize>(id("pad_scrolled")))?;
        ctx.viewport(|v| {
            let all = &v.this_pass.widgets;
            let scrolled = || all.get_layer(LayerId::background()).take(end).skip(self.header).filter(|w| w.enabled && w.sense.is_focusable());
            let at = scrolled().find(|w| w.id == from)?.rect;
            if self.vertical == 0.0 || scrolled().any(|w| w.id == to) {
                return None;
            }
            let far = |r: egui::Rect| (r.center().y - at.center().y) * self.vertical;
            let aside = |r: egui::Rect| (r.min.x - at.max.x).max(at.min.x - r.max.x).max(0.0);
            scrolled().filter(|w| far(w.rect) > 20.0).min_by(|a, b| (far(a.rect) + aside(a.rect)).total_cmp(&(far(b.rect) + aside(b.rect)))).map(|w| w.id)
        })
    }

    /// The focus ring, on the controls that do not draw their own.
    fn mark(&self, ctx: &egui::Context, f: egui::Id) {
        let pass = ctx.cumulative_pass_nr();
        if ctx.data(|d| d.get_temp(id("ring"))) == Some(pass) {
            return;
        }
        if let Some(r) = ctx.read_response(f) {
            ring(&ctx.layer_painter(r.layer_id).with_clip_rect(r.interact_rect.expand(5.0)), r.rect);
        }
    }
}

impl App {
    /// The page and game on screen, for `Pad::after`.
    pub fn shown(&self) -> impl std::hash::Hash + std::fmt::Debug + use<> {
        (self.page as u8, self.ach_sel, if self.page == Page::Game { self.sel } else { 0 })
    }

    /// LB / RB: the pages of the header, in a circle.
    pub fn turn_page(&mut self, ctx: &egui::Context) {
        let by = std::mem::take(&mut self.pad.turn);
        if by == 0 {
            return;
        }
        let pages = [Page::Library, Page::Achievements, Page::Settings];
        let at = pages.iter().position(|p| *p == self.page).unwrap_or(0) as isize;
        match pages[(at + by).rem_euclid(3) as usize] {
            Page::Achievements => self.open_ach(ctx, None, Page::Library),
            p => {
                self.error = None;
                self.go(ctx, p);
            }
        }
    }

    /// One line at the bottom: what the buttons do here, while a controller is in use.
    pub fn hints(&self, ui: &mut egui::Ui) {
        let Some([go, back, lb, rb, start]) = self.pad.using.copied() else {
            return ui.skip_ahead_auto_ids(1); // the page keeps its ids, and so the focus, when the line comes and goes
        };
        let turn = format!("{lb} / {rb}");
        let mut line: Vec<(&str, &str)> = Vec::new();
        if self.capture.is_some() {
            line.push((back, "Cancel"));
        } else if self.pad.overlay {
            line.extend([(go, "Select"), (back, "Close")]);
        } else {
            if self.page != Page::Achievements || self.ach_sel.is_none() {
                line.push((go, if self.page == Page::Library { "Open" } else { "Select" })); // a game's own list is only read
            }
            if self.page != Page::Library {
                line.push((back, "Back"));
            }
            if matches!(self.page, Page::Library | Page::Game) {
                line.push((start, "Play"));
            }
            line.push((&turn, "Page"));
        }
        let frame = egui::Frame::new().fill(INK_2).inner_margin(egui::Margin::symmetric(20, 5));
        egui::Panel::bottom("pad_hints").frame(frame).show(ui, |ui| {
            ui.horizontal(|ui| {
                for (button, what) in line {
                    ui.spacing_mut().item_spacing.x = 7.0;
                    egui::Frame::new().fill(INK_3).stroke(egui::Stroke::new(1.0, MUTED)).inner_margin(egui::Margin::symmetric(6, 1)).show(ui, |ui| tag(ui, button, PAPER));
                    ui.label(RichText::new(what).size(14.0).color(MUTED));
                    ui.add_space(12.0);
                }
            });
        });
    }
}

#[cfg(test)]
mod tests;
