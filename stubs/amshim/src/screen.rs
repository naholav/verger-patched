//! A window that moves to a screen with another scale. Windows gives every window the DPI of its screen. Wine 11.18 cannot: its Wayland
//! driver gives all screens the one DPI of the registry, never learns where the desktop has put a window and never sends WM_DPICHANGED,
//! and with screens of different DPI Wine itself loses track (children keep the old DPI, MonitorFromRect finds the wrong screen). So
//! Wine keeps its one DPI, and the program is told here: linux/wlqueue.c passes on the scale and the screen that the desktop names for
//! the window; GetDpiForWindow answers with that scale, the window's coordinates go to that screen, and the messages of Windows follow.
//! The interface then keeps its size, and pictures are drawn for the pixels that are there.
use crate::keep::Kept;
use std::cell::{Cell, RefCell};
use std::ffi::c_void;
use std::sync::{Mutex, OnceLock};

pub const WM_SCALE: u32 = 0x8000 + 0x3b0;   // wparam: 120 = 100 %, the window's scale and (high word) the screen's own; high half: its states by the desktop as bits; lparam: the screen's width and height in pixels; 0: not known

pub const WM_STATE_SIZE: u32 = 0x8000 + 0x3b1;   // wparam: the window's states by the desktop as bits; lparam: the size it wants for them, in pixels; states and 0: they have just begun; 0 and 0: none, as the program likes (high half of wparam: the size until now)
pub const WM_REDRAW: u32 = 0x8000 + 0x3b2;   // the desktop waits for a new picture of the window
pub const WM_POINTER_PLACE: u32 = 0x8000 + 0x3b3;

#[repr(C)]
struct MonitorInfo { size: u32, monitor: [i32; 4], work: [i32; 4], flags: u32, device: [u16; 32] }
#[repr(C)]
struct Waiting { hwnd: usize, message: u32, wparam: usize, lparam: isize, time: u32, at: [i32; 2], extra: u32 }
#[repr(C)]
struct WindowPos { hwnd: usize, after: usize, at: [i32; 4], flags: u32 }
type EnumProc = unsafe extern "system" fn(usize, usize, *mut [i32; 4], isize) -> i32;

#[link(name = "user32")]
extern "system" {
    fn GetDpiForWindow(h: usize) -> u32;
    fn GetDpiForSystem() -> u32;
    fn AreDpiAwarenessContextsEqual(a: isize, b: isize) -> i32;
    fn GetWindowDpiAwarenessContext(h: usize) -> isize;
    fn GetAncestor(h: usize, what: u32) -> usize;
    fn GetWindow(h: usize, what: u32) -> usize;
    fn GetWindowRect(h: usize, r: *mut [i32; 4]) -> i32;
    fn SetWindowPos(h: usize, after: usize, x: i32, y: i32, cx: i32, cy: i32, f: u32) -> i32;
    fn SendMessageW(h: usize, msg: u32, w: usize, l: isize) -> isize;
    fn EnumDisplaySettingsW(device: *const u16, which: u32, mode: *mut u16) -> i32;
    fn IsZoomed(h: usize) -> i32;
    fn GetWindowLongW(h: usize, which: i32) -> i32;
    fn GetWindowPlacement(h: usize, p: *mut Placement) -> i32;
    fn SetWindowPlacement(h: usize, p: *const Placement) -> i32;
    fn IsIconic(h: usize) -> i32;
    fn SetTimer(h: usize, id: usize, ms: u32, f: unsafe extern "system" fn(usize, u32, usize, u32)) -> usize;
    fn KillTimer(h: usize, id: usize) -> i32;
    fn IsWindow(h: usize) -> i32;
    fn PeekMessageW(m: *mut Waiting, h: usize, from: u32, to: u32, f: u32) -> i32;
    fn MonitorFromWindow(h: usize, f: u32) -> usize;
    fn GetMonitorInfoW(m: usize, i: *mut MonitorInfo) -> i32;
    fn EnumDisplayMonitors(dc: usize, clip: *const [i32; 4], f: EnumProc, l: isize) -> i32;
    fn EnumChildWindows(h: usize, f: unsafe extern "system" fn(usize, isize) -> i32, l: isize) -> i32;
}
#[link(name = "kernel32")]
extern "system" {
    fn LoadLibraryA(n: *const u8) -> *mut c_void;
    fn GetProcAddress(m: *mut c_void, name: *const u8) -> *mut c_void;
    fn GetCurrentProcess() -> isize;
}

/// What the desktop has named so far: a window, the DPI of its screen, and that screen. The newest is last. The player and the mini
/// player can be on different screens.
static SEATS: Mutex<Vec<(usize, u32, usize)>> = Mutex::new(Vec::new());
fn seats() -> Vec<(usize, u32, usize)> { SEATS.lock().unwrap().iter().filter(|e| unsafe { IsWindow(e.0) } != 0).copied().collect() }
fn sit(h: usize, dpi: u32, screen: usize) {
    let mut s = SEATS.lock().unwrap();
    s.retain(|e| e.0 != h && unsafe { IsWindow(e.0) } != 0);
    s.push((h, dpi, screen));
}
/// For pictures that any window may show: the largest; Wine's own value until one is known.
pub fn dpi() -> u32 { seats().iter().map(|e| e.1).max().unwrap_or_else(|| unsafe { GetDpiForSystem() }) }
/// The DPI of a window by its own seat or that of the window it belongs to; one that the desktop has not named yet gets the newest.
unsafe fn seat_of(h: usize) -> Option<u32> {
    let s = seats();
    let (&(_, first, _), one) = (s.first()?, |w: usize| s.iter().find(|e| e.0 == w).map(|e| e.1));
    if s.iter().all(|e| e.1 == first) { return Some(first); }
    one(h).or_else(|| one(GetAncestor(h, 3))).or_else(|| s.last().map(|e| e.1))
}
static CALL_HWND: OnceLock<(usize, u32, u32)> = OnceLock::new();   // NtUserCallHwnd and its numbers for the two functions
unsafe fn ask(h: usize, which: u32) -> usize {
    std::mem::transmute::<usize, unsafe extern "system" fn(usize, u32) -> usize>(CALL_HWND.get().unwrap().0)(h, which)
}

unsafe extern "system" fn dpi_for_window(h: usize) -> u32 {
    match ask(h, CALL_HWND.get().unwrap().1) as u32 { 0 => 0, wine => seat_of(h).unwrap_or(wine) }
}

// The title bar buttons (Microsoft.UI.Windowing.Core) ask the screen, not the window.
unsafe extern "system" fn dpi_for_monitor(m: usize, kind: u32, x: *mut u32, y: *mut u32) -> i32 {
    const E_INVALIDARG: i32 = 0x80070057u32 as i32;
    let real = *INTERNAL.get().unwrap();
    if std::mem::transmute::<usize, unsafe extern "system" fn(usize, u32, *mut u32, *mut u32) -> i32>(real)(m, kind, x, y) == 0 { return E_INVALIDARG; }
    if let Some(e) = seats().iter().rev().find(|e| e.2 == m) { *x = e.1; *y = e.1; }
    0
}
static INTERNAL: OnceLock<usize> = OnceLock::new();   // GetDpiForMonitorInternal, which is all that shcore's function calls

// Wine makes every window of a program that is "per monitor, version 2" one of version 1 (win32u, create_window_handle: "DPI context not
// implemented") and says so when asked. Microsoft.UI.Input ends the program when a version 1 window gets the messages of version 2.
// So answer with what the program asked for.
unsafe extern "system" fn window_context(h: usize) -> isize {
    const V1: isize = 0x12;
    const V2: isize = 0x22;
    static V2_PROGRAM: OnceLock<bool> = OnceLock::new();
    let ctx = ask(h, CALL_HWND.get().unwrap().2) as i32 as isize;
    if ctx != V1 { return ctx; }
    let v2 = *V2_PROGRAM.get_or_init(|| {
        let f = GetProcAddress(LoadLibraryA(b"user32.dll\0".as_ptr()), b"GetDpiAwarenessContextForProcess\0".as_ptr()) as usize;
        f != 0 && std::mem::transmute::<usize, unsafe extern "system" fn(isize) -> isize>(f)(GetCurrentProcess()) == V2
    });
    if v2 { V2 } else { ctx }
}

/// Runs while the shim is loaded, before the program has a window. Leaves a user32 alone whose functions do not look as expected; then
/// everything stays as Wine does it.
pub unsafe fn init() {
    let user = LoadLibraryA(b"user32.dll\0".as_ptr());
    let (dpi, ctx) = (GetProcAddress(user, b"GetDpiForWindow\0".as_ptr()) as *mut u8, GetProcAddress(user, b"GetWindowDpiAwarenessContext\0".as_ptr()) as *mut u8);
    let call = GetProcAddress(LoadLibraryA(b"win32u.dll\0".as_ptr()), b"NtUserCallHwnd\0".as_ptr()) as usize;
    if dpi.is_null() || ctx.is_null() || call == 0 { return; }
    let code = |f: *mut u8| crate::geom::call_hwnd_code(std::slice::from_raw_parts(f, 22));
    let (Some(a), Some(b)) = (code(dpi), code(ctx)) else { return };
    if CALL_HWND.set((call, a, b)).is_ok() {
        crate::diag::jump(dpi, dpi_for_window as *const ());
        crate::diag::jump(ctx, window_context as *const ());
        let (inner, outer) = (GetProcAddress(user, b"GetDpiForMonitorInternal\0".as_ptr()) as usize, GetProcAddress(LoadLibraryA(b"shcore.dll\0".as_ptr()), b"GetDpiForMonitor\0".as_ptr()) as *mut u8);
        if inner != 0 && !outer.is_null() && INTERNAL.set(inner).is_ok() { crate::diag::jump(outer, dpi_for_monitor as *const ()); }
    }
}

/// No move, no change of order, no activation; and the program is not asked first: it would refuse a size below its smallest, which it
/// still reckons with the old scale.
const SIZE_ONLY: u32 = 0x616;

/// The scale has changed under a window whose size the desktop decides (maximized, full screen, at a side): Wine's driver leaves it at
/// the old number of pixels, so it would fill two thirds of the screen, or stand out of it.
/// And when the desktop has ended such a state (states 0, `was` the size until now), the driver leaves the window as large as the screen;
/// Wine would then take that for the size to go back to. A window that has another size by now has been given it by the program. The
/// desktop names no size for a window that was maximized from the start: then it is the one that the program had set, kept here when the
/// desktop says that the state has begun (states with size 0).
pub unsafe fn state_size(h: usize, states: u32, was: u32, size: u32) {
    const MAXIMIZED: u32 = 1 << 1;
    if states & MAXIMIZED != 0 && size == 0 { return keep_normal(h); }
    // The desktop may name the maximized size itself, when the window has been on another screen meanwhile.
    let none = size == 0 || work(MonitorFromWindow(h, 2)).is_some_and(|s| (size & 0xffff) as i32 >= s[2] - s[0] && (size >> 16) as i32 >= s[3] - s[1]);
    let size = if states == 0 && none { NORMAL.lock().unwrap().iter().find(|e| e.0 == h).map_or(0, |e| e.1) } else { size };
    let (w, t) = ((size & 0xffff) as i32, (size >> 16) as i32);
    let mut r = [0i32; 4];
    if w < 200 || t < 200 || IsIconic(h) != 0 || (states & MAXIMIZED != 0) != (IsZoomed(h) != 0) || GetWindowRect(h, &mut r) == 0 { return; }
    let now = [r[2] - r[0], r[3] - r[1]];
    let [w, t] = match (states, work(MonitorFromWindow(h, 2))) { (0, Some(s)) => crate::keep::fitting([w, t], [s[2] - s[0], s[3] - s[1]]), _ => [w, t] };
    if now == [w, t] { return; }
    if states == 0 && ((now[0] - (was & 0xffff) as i32).abs() > 4 || (now[1] - (was >> 16) as i32).abs() > 4) { return; }
    crate::diag::trace(&format!("screen: the desktop wants {w}x{t} (state {states:x}), the window is {r:?}"));
    SetWindowPos(h, 0, 0, 0, w, t, SIZE_ONLY);
    again(h, [w, t]);
}

unsafe fn work(m: usize) -> Option<[i32; 4]> {
    info(m).map(|i| i.work)
}
unsafe fn info(m: usize) -> Option<MonitorInfo> {
    let mut i = MonitorInfo { size: 104, monitor: [0; 4], work: [0; 4], flags: 0, device: [0; 32] };
    (m != 0 && GetMonitorInfoW(m, &mut i) != 0).then_some(i)
}

/// Draw as many frames as the screen `h` is on can show.
unsafe fn follow_rate(h: usize) {
    let mut mode = [0u16; 110];   // DEVMODEW, 220 bytes: dmSize at 68, dmDisplayFrequency at 184
    mode[34] = 220;
    let Some(i) = info(MonitorFromWindow(h, 2)) else { return };
    if EnumDisplaySettingsW(i.device.as_ptr(), u32::MAX, mode.as_mut_ptr()) == 0 { return; }
    let (refresh, now) = (mode[92] as u32, &crate::d3d::SCREEN_HZ);
    let hz = crate::geom::rate_for(refresh) as i64;
    if now.swap(hz, std::sync::atomic::Ordering::Relaxed) != hz { crate::diag::trace(&format!("screen: {refresh} Hz, drawing at {hz}")); }
}

unsafe extern "system" fn collect(m: usize, _dc: usize, _r: *mut [i32; 4], l: isize) -> i32 { (*(l as *mut Vec<usize>)).push(m); 1 }
unsafe extern "system" fn child(h: usize, l: isize) -> i32 { (*(l as *mut Vec<usize>)).push(h); 1 }

thread_local! {
    static BUSY: Cell<bool> = const { Cell::new(false) };
    static LATER: RefCell<Vec<(usize, u64, u32)>> = const { RefCell::new(Vec::new()) };   // came while another one was being passed on
}

#[repr(C)]
struct Placement { size: u32, flags: u32, show: u32, min: [i32; 2], max: [i32; 2], normal: [i32; 4] }

/// Writes the size that a maximized window goes back to. The window itself stays where it is: Wine would move it to `p.max` as well, and
/// adds to that the corner of the screen that `p.normal` is on. In a wrong place the clicks beyond the end of Wine's desktop are lost.
unsafe fn go_back_to(h: usize, p: &Placement) {
    let (mut r, mut now) = ([0i32; 4], [0i32; 4]);
    let known = GetWindowRect(h, &mut r) != 0;
    SetWindowPlacement(h, p);
    if known && GetWindowRect(h, &mut now) != 0 && now[..2] != r[..2] { SetWindowPos(h, 0, r[0], r[1], 0, 0, 0x615); }
}

/// The size that each maximized window goes back to, read while it is maximized: afterwards Wine has lost it.
static NORMAL: Mutex<Vec<(usize, u32)>> = Mutex::new(Vec::new());
unsafe fn keep_normal(h: usize) {
    let mut p = Placement { size: 44, flags: 0, show: 0, min: [0; 2], max: [0; 2], normal: [0; 4] };
    if IsZoomed(h) == 0 || GetWindowPlacement(h, &mut p) == 0 { return; }
    let (w, t) = (p.normal[2] - p.normal[0], p.normal[3] - p.normal[1]);
    if (200..0x8000).contains(&w) && (200..0x8000).contains(&t) {
        let mut n = NORMAL.lock().unwrap();
        n.retain(|e| e.0 != h && IsWindow(e.0) != 0);
        n.push((h, w as u32 | (t as u32) << 16));
    }
}

/// The size that each window is meant to have.
static KEPT: Mutex<Vec<(usize, Kept)>> = Mutex::new(Vec::new());

/// A window that has not become the size it was to have, or has not kept it: the program refuses a size below its smallest, and reckons that
/// one with the old scale until it has heard of the new one, some moments later. So: once more, a few times, as long as nobody else gives
/// it another size. Belongs to the window's thread.
struct Again { h: usize, want: [i32; 2], seen: [i32; 2], tries: u32, zoomed: bool }
thread_local! { static AGAIN: RefCell<Vec<Again>> = const { RefCell::new(Vec::new()) }; }
unsafe fn size_of(h: usize) -> Option<[i32; 2]> { let mut r = [0i32; 4]; (GetWindowRect(h, &mut r) != 0).then(|| [r[2] - r[0], r[3] - r[1]]) }
unsafe fn again(h: usize, want: [i32; 2]) {
    let seen = size_of(h);
    let first = AGAIN.with(|a| { let mut a = a.borrow_mut(); a.retain(|e| e.h != h); let none = a.is_empty(); if let Some(seen) = seen.filter(|s| *s != want) { a.push(Again { h, want, seen, tries: 0, zoomed: IsZoomed(h) != 0 }); none } else { false } });
    if first { SetTimer(0, 0, 60, on_again); }
}
unsafe extern "system" fn on_again(_h: usize, _m: u32, timer: usize, _t: u32) {
    let list = AGAIN.with(|a| std::mem::take(&mut *a.borrow_mut()));
    for mut e in list {
        if size_of(e.h) != Some(e.seen) || (IsZoomed(e.h) != 0) != e.zoomed || IsIconic(e.h) != 0 { continue; }
        SetWindowPos(e.h, 0, 0, 0, e.want[0], e.want[1], SIZE_ONLY);
        let Some(now) = size_of(e.h).filter(|s| *s != e.want) else { crate::diag::trace(&format!("screen: {:?} after {} more tries", e.want, e.tries + 1)); continue };
        (e.seen, e.tries) = (now, e.tries + 1);
        if e.tries < 15 { AGAIN.with(|a| { let mut a = a.borrow_mut(); if !a.iter().any(|o| o.h == e.h) { a.push(e); } }); }
    }
    if AGAIN.with(|a| a.borrow().is_empty()) { KillTimer(0, timer); }
}

/// The desktop shows `h` at `scale` / 120 (low word; the screen's own scale in the high one) on a screen of `size` pixels. Runs on the
/// window's own thread.
pub unsafe fn changed(h: usize, scales: u64, size: u32) {
    LATER.with(|l| { let mut l = l.borrow_mut(); l.retain(|e| e.0 != h); l.push((h, scales, size)); });
    if BUSY.with(|b| b.replace(true)) { return; }
    while let Some((h, scales, size)) = LATER.with(|l| { let mut l = l.borrow_mut(); (!l.is_empty()).then(|| l.remove(0)) }) {
        // Of several that wait, only the newest counts.
        let mut m = std::mem::zeroed::<Waiting>();
        if IsWindow(h) != 0 && PeekMessageW(&mut m, h, WM_SCALE, WM_SCALE, 0) == 0 { pass_on(h, scales, size); }
    }
    BUSY.with(|b| b.set(false));
}
/// What the desktop said of a window while Wine still had it minimised.
static MISSED: Mutex<Vec<(usize, u64, u32)>> = Mutex::new(Vec::new());
/// The window is back from minimised.
pub unsafe fn back(h: usize) {
    let missed = { let mut m = MISSED.lock().unwrap(); m.iter().position(|e| e.0 == h).map(|i| m.remove(i)) };
    if let Some((h, scales, size)) = missed { changed(h, scales, size); }
}
unsafe fn pass_on(h: usize, scales: u64, size: u32) {
    const FILLS: u32 = 0x1e6;   // maximized, full screen, at a side: the desktop alone decides the size, and names it next (state_size)
    let (scale, own, states) = (scales as u32 & 0xffff, scales as u32 >> 16, (scales >> 32) as u32);
    if CALL_HWND.get().is_none() || !(60..=600).contains(&scale) || GetAncestor(h, 2) != h || GetWindow(h, 4) != 0 { return; }
    { let mut m = MISSED.lock().unwrap(); m.retain(|e| e.0 != h && IsWindow(e.0) != 0); if IsIconic(h) != 0 { m.push((h, scales, size)); return; } }
    let (dpi, old, from) = ((scale * 96 + 60) / 120, GetDpiForWindow(h), MonitorFromWindow(h, 2));
    let mut all: Vec<usize> = Vec::new();
    EnumDisplayMonitors(0, std::ptr::null(), collect, &mut all as *mut _ as isize);
    let fits = |m: usize| info(m).is_some_and(|i| [i.monitor[2] - i.monitor[0], i.monitor[3] - i.monitor[1]] == [(size & 0xffff) as i32, (size >> 16) as i32]);
    let to = if size == 0 || fits(from) { from } else { all.into_iter().find(|&m| fits(m)).unwrap_or(from) };
    if dpi == old { sit(h, dpi, to); }   // also when nothing changes: another window may change later
    let mut r = [0i32; 4];
    let settled = own.abs_diff(scale) <= 1;   // do the two belong together? The desktop names the new scale first, then the new screen
    if let (true, Some(a), Some(b), true) = (old != 0, work(from), work(to), GetWindowRect(h, &mut r) != 0) {
        let full = IsZoomed(h) != 0;   // here the size it goes back to counts
        // Without a title bar the program shows itself on the full screen.
        let decided = !full && (states & FILLS != 0 || GetWindowLongW(h, -16) & 0xc00000 != 0xc00000 && crate::geom::covers(&r, &a));
        let mut p = Placement { size: 44, flags: 0, show: 0, min: [0; 2], max: [0; 2], normal: [0; 4] };
        let own_size = if full && GetWindowPlacement(h, &mut p) != 0 { p.normal } else { r };
        let mut now = [own_size[2] - own_size[0], own_size[3] - own_size[1]];
        // The size it was to have, where the program has not taken that one yet.
        if let Some(w) = AGAIN.with(|a| a.borrow().iter().find(|e| e.h == h && !full && e.seen == now).map(|e| e.want)) { now = w; }
        let screen = if fits(to) { [(size & 0xffff) as i32, (size >> 16) as i32] } else { [0; 2] };
        let room = [b[2] - b[0], b[3] - b[1]];
        let was = (old * 120 + 48) / 96;
        let (ours, want) = {
            let mut k = KEPT.lock().unwrap();
            k.retain(|e| IsWindow(e.0) != 0);
            let i = k.iter().position(|e| e.0 == h).unwrap_or_else(|| { k.push((h, Kept::new(now, was))); k.len() - 1 });
            let k = &mut k[i].1;
            if decided { now = k.put(); }
            (k.ours(now), k.step(now, was, scale, own, screen, room))
        };
        if dpi != old || to != from || (ours && want != now && !decided) {
            let n = if full || decided { [r[0] - a[0] + b[0], r[1] - a[1] + b[1], r[2] - a[0] + b[0], r[3] - a[1] + b[1]] } else { crate::keep::place(r, a, b, want) };
            crate::diag::trace(&format!("screen: scale {scale}/120, dpi {old} -> {dpi}, {r:?} -> {n:?}"));
            sit(h, dpi, to);
            SetWindowPos(h, 0, n[0], n[1], n[2] - n[0], n[3] - n[1], 0x614 | (full || decided) as u32);
            if full && p.normal != [0; 4] {   // the size it goes back to
                p.normal = crate::keep::place(p.normal, a, b, want);
                go_back_to(h, &p);
            }
            if dpi != old && AreDpiAwarenessContextsEqual(GetWindowDpiAwarenessContext(h), -4) != 0 {
                let mut kids: Vec<usize> = Vec::new();
                EnumChildWindows(h, child, &mut kids as *mut _ as isize);
                for &k in kids.iter().rev() { SendMessageW(k, 0x2e2, 0, 0); }
                SendMessageW(h, 0x2e0, (dpi | dpi << 16) as usize, &n as *const _ as isize);
                for &k in &kids { SendMessageW(k, 0x2e3, 0, 0); }
                // The title bar buttons are laid out anew only when the window has been given a size, which a maximized one is not.
                if full && GetWindowRect(h, &mut r) != 0 {
                    let pos = WindowPos { hwnd: h, after: 0, at: [r[0], r[1], r[2] - r[0], r[3] - r[1]], flags: 0x214 };
                    SendMessageW(h, 0x47, 0, &pos as *const _ as isize);
                }
            }
            // The program answers with a size that its smallest one of the old scale has raised (2172 wide on a screen of 1920): at once the right one.
            if !full && !decided { if size_of(h) != Some(want) { SetWindowPos(h, 0, 0, 0, want[0], want[1], SIZE_ONLY); } again(h, want); }
        }
    }
    // The size a maximized window goes back to must fit the screen as well, once that is known.
    let mut p = Placement { size: 44, flags: 0, show: 0, min: [0; 2], max: [0; 2], normal: [0; 4] };
    if let (true, true, Some(s)) = (settled, IsZoomed(h) != 0 && GetWindowPlacement(h, &mut p) != 0, work(to)) {
        let is = [p.normal[2] - p.normal[0], p.normal[3] - p.normal[1]];
        let fits = crate::keep::fitting(is, [s[2] - s[0], s[3] - s[1]]);
        if fits != is {
            let n = p.normal;   // read against its screen
            p.normal = crate::keep::place([n[0] + s[0], n[1] + s[1], n[2] + s[0], n[3] + s[1]], s, s, fits);
            go_back_to(h, &p);
        }
        crate::diag::trace(&format!("screen: scale {scale}/120, goes back to {:?}", p.normal));
    }
    keep_normal(h);
    follow_rate(h);
}
