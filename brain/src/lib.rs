//! The brain of the bot. It knows nothing about Geometry Dash itself: the C++ side tells it what
//! happened ("a step is starting", "the player died") and asks it what to do.
//!
//! Everything here is called from the game's main thread only.

pub mod clock;
pub mod gdr;
pub mod macros;
pub mod proof;
pub mod video;

use clock::{Clock, ClockSettings, VideoClock};
use macros::{Bot, Input, Loaded, Macro, Mode, RULES};
use proof::{Drift, Sample};
use video::Video;

#[derive(Default)]
pub struct Brain {
    bot: Bot,
    clock: Clock,
    video: Option<Video>,
    video_clock: VideoClock,
}

/// Text from C++: UTF-8, not zero-terminated.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Text {
    at: *const u8,
    len: usize,
}

impl Text {
    unsafe fn get(self) -> String {
        if self.len == 0 {
            return String::new();
        }
        String::from_utf8_lossy(std::slice::from_raw_parts(self.at, self.len)).into_owned()
    }
}

/// A button for the game to press.
#[repr(C)]
pub struct Press {
    pub button: i32,
    pub player2: bool,
    pub down: bool,
}

fn give(input: Option<Input>, out: &mut Press) -> bool {
    let Some(i) = input else { return false };
    *out = Press { button: i.button as i32, player2: i.player2, down: i.down };
    true
}

#[no_mangle]
pub extern "C" fn brain_new() -> *mut Brain {
    Box::into_raw(Box::default())
}

// ---------- recording and playback ----------

/// 0 = off, 1 = record, 2 = play.
#[no_mangle]
pub extern "C" fn brain_set_mode(b: &mut Brain, mode: u8) {
    b.bot.mode = match mode {
        1 => Mode::Record,
        2 => Mode::Play,
        _ => Mode::Off,
    };
}

#[no_mangle]
pub extern "C" fn brain_mode(b: &Brain) -> u8 {
    b.bot.mode as u8
}

#[no_mangle]
pub extern "C" fn brain_record_from_here(b: &mut Brain) {
    b.bot.record_from_here();
}

#[no_mangle]
pub extern "C" fn brain_restart(b: &mut Brain) {
    b.bot.restart();
    b.clock.reset();
}

#[no_mangle]
pub extern "C" fn brain_step(b: &Brain) -> u32 {
    b.bot.step
}

#[no_mangle]
pub extern "C" fn brain_begin_step(b: &mut Brain) {
    b.bot.step += 1;
}

/// The game didn't run the step after all (paused, or the level hasn't started).
#[no_mangle]
pub extern "C" fn brain_undo_step(b: &mut Brain) {
    b.bot.step = b.bot.step.saturating_sub(1);
}

#[no_mangle]
pub extern "C" fn brain_end_step(b: &mut Brain, now: &Sample) {
    b.bot.end_step(*now);
}

#[no_mangle]
pub extern "C" fn brain_drift(b: &Brain) -> Drift {
    b.bot.drift
}

#[no_mangle]
pub extern "C" fn brain_next_press(b: &mut Brain, out: &mut Press) -> bool {
    let due = b.bot.due();
    give(due, out)
}

#[no_mangle]
pub extern "C" fn brain_pressed(b: &mut Brain, step: u32, button: i32, player2: bool, down: bool) {
    b.bot.pressed(step, button as u8, player2, down);
}

#[no_mangle]
pub extern "C" fn brain_fingers(b: &mut Brain, button: i32, player2: bool, down: bool) {
    b.bot.set_finger(button as u8, player2, down);
}

/// Does the macro being recorded have this button down?
#[no_mangle]
pub extern "C" fn brain_held(b: &Brain, button: i32, player2: bool) -> bool {
    b.bot.held(button as u8, player2)
}

/// Is the player really holding this button?
#[no_mangle]
pub extern "C" fn brain_finger(b: &Brain, button: i32, player2: bool) -> bool {
    b.bot.finger(button as u8, player2)
}

#[no_mangle]
pub extern "C" fn brain_place_checkpoint(b: &mut Brain, id: u64, seed: u64) {
    b.bot.place_checkpoint(id, seed);
}

#[no_mangle]
pub extern "C" fn brain_forget_checkpoints(b: &mut Brain) {
    b.bot.forget_checkpoints();
}

/// True if it can go on from there; then `seed` is the random seed to put back.
/// False leaves the macro as it is.
#[no_mangle]
pub extern "C" fn brain_load_checkpoint(b: &mut Brain, id: u64, seed: &mut u64) -> bool {
    b.clock.reset();
    match b.bot.load_checkpoint(id) {
        Loaded::Yes { seed: s } => {
            *seed = s;
            true
        }
        Loaded::NoMacro => false,
    }
}

#[no_mangle]
pub extern "C" fn brain_mismatch(b: &Brain, out: &mut Press) -> bool {
    give(b.bot.mismatch(), out)
}

// ---------- the macro ----------

#[no_mangle]
pub unsafe extern "C" fn brain_new_macro(
    b: &mut Brain, tps: f64, seed: u32, level: u32, name: Text, platformer: bool,
) {
    b.bot.forget_path();
    b.bot.data =
        Macro { tps, seed, level_id: level, level_name: name.get(), platformer, rules: RULES, ..Macro::default() };
}

#[no_mangle]
pub extern "C" fn brain_macro_tps(b: &Brain) -> f64 {
    b.bot.data.tps
}

#[no_mangle]
pub extern "C" fn brain_macro_seed(b: &Brain) -> u32 {
    b.bot.data.seed
}

/// 0: recorded by an older version or another bot. Luck is locked their way, or it wouldn't match.
#[no_mangle]
pub extern "C" fn brain_macro_rules(b: &Brain) -> u8 {
    b.bot.data.rules
}

/// Is there a recording to compare playback with?
#[no_mangle]
pub extern "C" fn brain_has_proof(b: &Brain) -> bool {
    !b.bot.path.is_empty()
}

#[no_mangle]
pub extern "C" fn brain_macro_inputs(b: &Brain) -> u32 {
    b.bot.data.inputs.len() as u32
}

#[no_mangle]
pub extern "C" fn brain_macro_steps(b: &Brain) -> u32 {
    b.bot.data.steps
}

/// Copies the level's name to `out` and returns its length in bytes.
#[no_mangle]
pub unsafe extern "C" fn brain_macro_name(b: &Brain, out: *mut u8, room: usize) -> usize {
    let name = &b.bot.data.level_name;
    let mut len = name.len().min(room);
    while !name.is_char_boundary(len) {
        len -= 1; // don't cut a letter in half
    }
    std::ptr::copy_nonoverlapping(name.as_ptr(), out, len);
    len
}

#[no_mangle]
pub extern "C" fn brain_macro_level(b: &Brain) -> u32 {
    b.bot.data.level_id
}

#[no_mangle]
pub unsafe extern "C" fn brain_save(b: &Brain, path: Text) -> bool {
    // Write next to it first, so a crash can't leave half a macro behind.
    let path = path.get();
    let put = |path: &str, bytes: Vec<u8>| {
        let half = format!("{path}.tmp");
        std::fs::write(&half, bytes).is_ok() && std::fs::rename(&half, path).is_ok()
    };
    if !b.bot.path.is_empty() {
        put(&format!("{path}.proof"), proof::write(&b.bot.data, &b.bot.path));
    }
    put(&path, gdr::write(&b.bot.data))
}

#[no_mangle]
pub unsafe extern "C" fn brain_load(b: &mut Brain, path: Text) -> bool {
    let path = path.get();
    let Some(data) = std::fs::read(&path).ok().and_then(|bytes| gdr::read(&bytes)) else {
        return false;
    };
    b.bot.data = data;
    b.bot.forget_path();
    if let Some(proof) = std::fs::read(format!("{path}.proof")).ok().and_then(|p| proof::read(&b.bot.data, &p)) {
        b.bot.path = proof;
    }
    true
}

// ---------- the updater ----------

#[no_mangle]
pub extern "C" fn brain_steps(b: &mut Brain, s: &ClockSettings, real: f64, speed: f64) -> u32 {
    b.clock.steps(s, real, speed)
}

#[no_mangle]
pub extern "C" fn brain_ask_step(b: &mut Brain) {
    b.clock.ask_for_step();
}

#[no_mangle]
pub extern "C" fn brain_measured(b: &mut Brain, steps: u32, seconds: f64) {
    b.clock.measured(steps, seconds);
}

// ---------- rendering ----------

#[repr(C)]
pub struct VideoSettings {
    ffmpeg: Text,
    output: Text,
    options: Text,
    song: Text,
    song_start: f64,
    volume: f64,
    width: u32,
    height: u32,
    fps: u32,
}

#[no_mangle]
pub unsafe extern "C" fn brain_video_start(b: &mut Brain, s: &VideoSettings) -> bool {
    b.video_clock = VideoClock::default();
    b.video = Video::start(&video::Settings {
        ffmpeg: s.ffmpeg.get(),
        output: s.output.get(),
        options: s.options.get(),
        song: s.song.get(),
        song_start: s.song_start,
        volume: s.volume,
        width: s.width,
        height: s.height,
        fps: s.fps,
    });
    b.video.is_some()
}

#[no_mangle]
pub extern "C" fn brain_video_steps(b: &mut Brain, tps: f64, fps: u32) -> u32 {
    b.video_clock.steps(tps, fps as f64)
}

#[no_mangle]
pub unsafe extern "C" fn brain_video_frame(b: &Brain, pixels: *const u8, len: usize) -> bool {
    b.video.as_ref().is_some_and(|v| v.frame(std::slice::from_raw_parts(pixels, len)))
}

#[no_mangle]
pub extern "C" fn brain_video_finish(b: &mut Brain) -> bool {
    b.video.take().is_some_and(Video::finish)
}
