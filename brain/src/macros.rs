//! Recording and playing back a macro.
//!
//! Time is counted in physics steps, never in frames, so the frame rate can't matter.

use crate::proof::{Drift, Path, Sample};
use std::collections::HashMap;

/// One button change. 8 bytes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Input {
    /// The physics step it happens on. The first step of an attempt is 1.
    pub step: u32,
    /// 1 = jump, 2 = left, 3 = right.
    pub button: u8,
    pub player2: bool,
    pub down: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Macro {
    pub tps: f64,
    pub seed: u32,
    pub level_id: u32,
    pub level_name: String,
    /// How long the attempt lasted, in steps.
    pub steps: u32,
    pub platformer: bool,
    /// How luck was locked while recording. 0: only one random number, as in 0.7 and other bots.
    /// 1: everything, again on every step.
    pub rules: u8,
    pub inputs: Vec<Input>,
}

/// What new recordings use.
pub const RULES: u8 = 1;

impl Default for Macro {
    fn default() -> Self {
        Macro {
            tps: 240.0,
            seed: 0,
            level_id: 0,
            level_name: String::new(),
            steps: 0,
            platformer: false,
            rules: 0,
            inputs: Vec::new(),
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Mode {
    Off = 0,
    Record = 1,
    Play = 2,
}

/// Which buttons are down: one slot per player and button.
type Held = [bool; 6];

fn slot(button: u8, player2: bool) -> Option<usize> {
    (1..=3)
        .contains(&button)
        .then(|| button as usize - 1 + if player2 { 3 } else { 0 })
}

/// Which buttons are still down once all of these have been played.
fn held_after(inputs: &[Input]) -> Held {
    let mut held = [false; 6];
    for input in inputs {
        if let Some(slot) = slot(input.button, input.player2) {
            held[slot] = input.down;
        }
    }
    held
}

/// Practice mode: everything needed to carry on from a checkpoint.
struct Checkpoint {
    step: u32,
    seed: u64,
    /// The whole macro up to here, kept as a copy so nothing that happens later can lose it.
    /// None if no macro was running.
    macro_so_far: Option<(Vec<Input>, Path)>,
}

/// What loading a checkpoint came to.
#[derive(Debug, PartialEq, Eq)]
pub enum Loaded {
    /// All good. Put this random seed back.
    Yes { seed: u64 },
    /// Recording can't go on from here: there's no macro leading up to this checkpoint.
    NoMacro,
}

pub struct Bot {
    pub mode: Mode,
    pub data: Macro,
    /// The step the game is on right now.
    pub step: u32,
    /// Playback: the next input to press.
    next: usize,
    /// Recording: what the macro has held down.
    held: Held,
    /// What the player is really holding on the keyboard or mouse.
    fingers: Held,
    checkpoints: HashMap<u64, Checkpoint>,
    /// How both players were after every recorded step.
    pub path: Path,
    pub drift: Drift,
}

impl Default for Bot {
    fn default() -> Self {
        Bot {
            mode: Mode::Off,
            data: Macro::default(),
            step: 0,
            next: 0,
            held: [false; 6],
            fingers: [false; 6],
            checkpoints: HashMap::new(),
            path: Path::default(),
            drift: Drift::default(),
        }
    }
}

impl Bot {
    /// The attempt started over from the beginning.
    pub fn restart(&mut self) {
        self.step = 0;
        self.next = 0;
        self.held = [false; 6];
        if self.mode == Mode::Record {
            self.data.inputs.clear();
            self.data.inputs.reserve(8192); // so nothing has to grow in the middle of a run
            self.data.steps = 0;
            self.path = Path::default();
        }
        if self.mode != Mode::Off {
            self.drift = Drift::default();
        }
    }

    /// A step is over and this is how the players ended up. Recording remembers, playback compares.
    pub fn end_step(&mut self, now: Sample) {
        match self.mode {
            Mode::Off => {}
            Mode::Record => {
                self.data.steps = self.step;
                self.path.truncate(self.step as usize - 1);
                self.path.push(now);
            }
            Mode::Play => {
                let Some(recorded) = self.path.get(self.step as usize - 1) else { return };
                self.drift.compare(self.step, recorded, &now);
            }
        }
    }

    /// A different macro: there's no path to compare with.
    pub fn forget_path(&mut self) {
        self.path = Path::default();
        self.drift = Drift::default();
    }

    /// Takes over from playback: keeps the macro up to this step and records from here on.
    pub fn record_from_here(&mut self) {
        self.mode = Mode::Record;
        self.data.inputs.truncate(self.next);
        self.path.truncate(self.step as usize);
        self.data.steps = self.step;
        self.held = held_after(&self.data.inputs);
    }

    /// The next input due on the current step, if there is one. Call until it returns None.
    pub fn due(&mut self) -> Option<Input> {
        if self.mode != Mode::Play {
            return None;
        }
        let input = *self.data.inputs.get(self.next)?;
        if input.step > self.step {
            return None;
        }
        self.next += 1;
        Some(input)
    }

    pub fn finished_playing(&self) -> bool {
        self.mode == Mode::Play && self.next >= self.data.inputs.len()
    }

    /// The player pressed or let go of something. `step` is the step it will affect.
    pub fn pressed(&mut self, step: u32, button: u8, player2: bool, down: bool) {
        let Some(slot) = slot(button, player2) else { return };
        if self.mode == Mode::Record && self.held[slot] != down {
            self.held[slot] = down;
            self.data.inputs.push(Input { step, button, player2, down });
        }
    }

    /// What the player is really holding. This never presses or records anything.
    pub fn set_finger(&mut self, button: u8, player2: bool, down: bool) {
        if let Some(slot) = slot(button, player2) {
            self.fingers[slot] = down;
        }
    }

    pub fn held(&self, button: u8, player2: bool) -> bool {
        slot(button, player2).is_some_and(|slot| self.held[slot])
    }

    pub fn finger(&self, button: u8, player2: bool) -> bool {
        slot(button, player2).is_some_and(|slot| self.fingers[slot])
    }

    pub fn place_checkpoint(&mut self, id: u64, seed: u64) {
        let macro_so_far = (self.mode != Mode::Off).then(|| {
            let inputs = self.data.inputs.partition_point(|i| i.step <= self.step);
            let mut path = self.path.clone();
            path.truncate(self.step as usize);
            (self.data.inputs[..inputs].to_vec(), path)
        });
        self.checkpoints.insert(id, Checkpoint { step: self.step, seed, macro_so_far });
    }

    /// The level is closing.
    pub fn forget_checkpoints(&mut self) {
        self.checkpoints.clear();
    }

    /// Back to a checkpoint. Recording carries on with the macro exactly as it was there.
    pub fn load_checkpoint(&mut self, id: u64) -> Loaded {
        let Some(c) = self.checkpoints.get(&id) else { return Loaded::NoMacro };
        if self.mode == Mode::Record {
            let Some((inputs, path)) = &c.macro_so_far else { return Loaded::NoMacro };
            self.data.inputs.clone_from(inputs);
            self.path.clone_from(path);
            self.data.steps = c.step;
            self.held = held_after(&self.data.inputs);
        }
        self.step = c.step;
        self.next = self.data.inputs.partition_point(|i| i.step <= c.step);
        Loaded::Yes { seed: c.seed }
    }

    /// After a respawn, the macro may still be holding a button the player let go of while dead.
    /// Returns the next one to let go; the game does it and it gets recorded.
    /// It never presses anything: a respawn must not click by itself.
    pub fn mismatch(&self) -> Option<Input> {
        if self.mode != Mode::Record {
            return None;
        }
        (0..6).find(|&s| self.held[s] && !self.fingers[s]).map(|s| Input {
            step: self.step + 1,
            button: (s % 3) as u8 + 1,
            player2: s >= 3,
            down: false,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn recording() -> Bot {
        let mut bot = Bot { mode: Mode::Record, ..Bot::default() };
        bot.restart();
        bot
    }

    /// Plays the whole macro and returns every press with the step it came out on.
    fn play(bot: &mut Bot, steps: u32) -> Vec<Input> {
        bot.mode = Mode::Play;
        bot.restart();
        let mut out = Vec::new();
        for step in 1..=steps {
            bot.step = step;
            while let Some(input) = bot.due() {
                assert_eq!(input.step, step);
                out.push(input);
            }
        }
        out
    }

    #[test]
    fn plays_back_exactly_what_was_recorded() {
        let mut bot = recording();
        for (step, down) in [(10, true), (25, false), (25, true), (26, false)] {
            bot.step = step;
            bot.pressed(step, 1, false, down);
        }
        let recorded = bot.data.inputs.clone();
        assert_eq!(recorded.len(), 4);
        assert_eq!(play(&mut bot, 100), recorded);
        assert!(bot.finished_playing());
    }

    #[test]
    fn dying_cuts_everything_after_the_checkpoint() {
        let mut bot = recording();
        bot.pressed(10, 1, false, true);
        bot.pressed(20, 1, false, false);
        bot.step = 30;
        bot.place_checkpoint(7, 99);
        bot.pressed(40, 1, false, true);
        bot.pressed(50, 1, false, false);
        assert_eq!(bot.load_checkpoint(7), Loaded::Yes { seed: 99 });
        assert_eq!(bot.step, 30);
        assert_eq!(bot.data.inputs.len(), 2);
        assert_eq!(bot.mismatch(), None);
    }

    #[test]
    fn an_input_on_the_checkpoints_own_step_is_kept() {
        let mut bot = recording();
        bot.pressed(30, 1, false, true);
        bot.step = 30;
        bot.place_checkpoint(1, 0);
        bot.load_checkpoint(1);
        assert_eq!(bot.data.inputs.len(), 1);
    }

    #[test]
    fn letting_go_while_dead_is_fixed_after_respawning() {
        let mut bot = recording();
        bot.pressed(10, 1, false, true);
        bot.step = 30;
        bot.place_checkpoint(1, 0);
        bot.step = 60;
        bot.set_finger(1, false, false);
        bot.load_checkpoint(1);
        let fix = bot.mismatch().unwrap();
        assert_eq!((fix.step, fix.down), (31, false));
        bot.pressed(fix.step, fix.button, fix.player2, fix.down);
        assert_eq!(bot.mismatch(), None);
        assert_eq!(bot.data.inputs.len(), 2);
    }

    #[test]
    fn respawning_never_clicks_by_itself() {
        let mut bot = recording();
        bot.step = 30;
        bot.place_checkpoint(1, 0);
        bot.step = 60;
        bot.set_finger(1, false, true); // pressed while dead, and still down
        bot.load_checkpoint(1);
        assert_eq!(bot.mismatch(), None);
        // Letting go of that press later is not part of the macro either.
        bot.set_finger(1, false, false);
        bot.pressed(40, 1, false, false);
        assert!(bot.data.inputs.is_empty());
    }

    #[test]
    fn holding_through_a_respawn_keeps_holding() {
        let mut bot = recording();
        bot.set_finger(1, false, true);
        bot.pressed(10, 1, false, true);
        bot.step = 30;
        bot.place_checkpoint(1, 0);
        bot.step = 60;
        bot.load_checkpoint(1);
        assert_eq!(bot.mismatch(), None);
        assert_eq!(bot.data.inputs.len(), 1);
    }

    #[test]
    fn a_checkpoint_brings_its_clicks_back_whatever_happened_since() {
        let mut bot = recording();
        for step in (10..500).step_by(10) {
            bot.step = step;
            bot.pressed(step, 1, false, step % 20 != 0);
        }
        let before = bot.data.inputs.clone();
        bot.place_checkpoint(1, 5);
        bot.restart(); // the level restarted and the clicks were cleared
        assert!(bot.data.inputs.is_empty());
        assert_eq!(bot.load_checkpoint(1), Loaded::Yes { seed: 5 });
        assert_eq!(bot.data.inputs, before);
        // Going further back only drops what came after that checkpoint, and forward gets it back.
        bot.step = 600;
        bot.pressed(600, 1, false, false); // the last recorded press was still down
        bot.place_checkpoint(2, 6);
        bot.load_checkpoint(1);
        assert_eq!(bot.data.inputs, before);
        bot.load_checkpoint(2);
        assert_eq!(bot.data.inputs.len(), before.len() + 1);
    }

    #[test]
    fn recording_can_take_over_from_playback() {
        let mut bot = recording();
        for (step, down) in [(10, true), (20, false), (30, true), (40, false)] {
            bot.step = step;
            bot.pressed(step, 1, false, down);
        }
        bot.mode = Mode::Play;
        bot.restart();
        for step in 1..=35 {
            bot.step = step;
            while bot.due().is_some() {}
        }
        bot.record_from_here();
        assert_eq!(bot.data.inputs.len(), 3);
        assert!(bot.held(1, false)); // the macro was holding, and still is
        bot.pressed(37, 1, false, false);
        let steps: Vec<_> = bot.data.inputs.iter().map(|i| i.step).collect();
        assert_eq!(steps, [10, 20, 30, 37]);
    }

    #[test]
    fn a_checkpoint_without_a_macro_never_touches_the_macro() {
        let mut bot = recording();
        bot.pressed(5, 1, false, true);
        bot.mode = Mode::Off;
        bot.step = 90;
        bot.place_checkpoint(1, 0);
        bot.mode = Mode::Record;
        assert_eq!(bot.load_checkpoint(1), Loaded::NoMacro);
        assert_eq!(bot.load_checkpoint(404), Loaded::NoMacro);
        assert_eq!(bot.data.inputs.len(), 1);
    }

    #[test]
    fn both_players_are_separate() {
        let mut bot = recording();
        bot.pressed(5, 1, false, true);
        bot.pressed(5, 1, true, true);
        bot.pressed(6, 1, true, true); // already down: ignored
        assert_eq!(bot.data.inputs.len(), 2);
    }

    fn at(x: f32, y: f32) -> Sample {
        let mut s = Sample::default();
        s.players[0].x = x;
        s.players[0].y = y;
        s
    }

    #[test]
    fn drift_is_found_at_the_exact_step() {
        let mut bot = recording();
        for step in 1..=1000 {
            bot.step = step;
            bot.end_step(at(step as f32, 0.0));
            if step == 500 {
                bot.place_checkpoint(1, 0);
            }
        }
        // Dying and redoing the second half replaces that part of the path.
        bot.load_checkpoint(1);
        for step in 501..=1000 {
            bot.step = step;
            bot.end_step(at(step as f32, 1.0));
        }
        let mut replay = |wrong: u32| {
            bot.mode = Mode::Play;
            bot.restart();
            for step in 1..=1000 {
                bot.step = step;
                let y = if step > 500 { 1.0 } else { 0.0 };
                bot.end_step(at(step as f32 + if step >= wrong { 0.5 } else { 0.0 }, y));
            }
            bot.drift
        };
        let fine = replay(5000);
        assert_eq!((fine.checked, fine.step), (1000, 0));
        let bad = replay(700);
        assert_eq!((bad.step, bad.what, bad.was, bad.now), (700, 0, 700.0, 700.5));
    }

    #[test]
    fn inputs_are_small() {
        assert_eq!(std::mem::size_of::<Input>(), 8);
    }
}
