//! The updater: decides how many physics steps to run before the next frame is drawn.

#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct ClockSettings {
    /// Physics steps per second.
    pub tps: f64,
    pub target_fps: f64,
    /// Catch up after a lag spike instead of slowing down.
    pub real_time: bool,
    /// Pick the updates per render from how long the last frame took.
    pub dynamic_upr: bool,
    /// Frame stepper: time stands still until a step is asked for.
    pub stepper: bool,
}

#[derive(Default)]
pub struct Clock {
    /// Steps owed, including the part of a step left over from the last frame.
    owed: f64,
    /// Steps asked for with the frame stepper.
    asked: u32,
    /// How long one step takes this computer, in seconds (smoothed).
    step_cost: f64,
}

/// Never catch up more than this many seconds at once, or a long freeze would fast-forward.
const MOST_CATCH_UP: f64 = 0.25;

/// Slower than this, the game slows down instead of the frame rate dropping further.
const LONGEST_FRAME: f64 = 1.0 / 60.0;

impl Clock {
    /// `real` is how long the last frame took. `speed` is the speedhack.
    pub fn steps(&mut self, s: &ClockSettings, real: f64, speed: f64) -> u32 {
        if s.stepper {
            self.owed = 0.0;
            return std::mem::take(&mut self.asked);
        }
        self.asked = 0;

        let frame = 1.0 / s.target_fps.max(1.0);
        let time = if s.dynamic_upr { real.clamp(0.0, MOST_CATCH_UP) } else { frame };
        self.owed += time * speed * s.tps;

        let mut run = (self.owed + 1e-9).floor();
        if !s.real_time && s.dynamic_upr && self.step_cost > 0.0 {
            // Keep the frame rate: only as many steps as fit in one frame, but always one.
            // A frame that takes longer anyway (a 180 Hz screen with 240 as the target) has more
            // room. Without this the game ran in slow motion on heavy levels.
            let room = frame.max(real.min(LONGEST_FRAME));
            let fit = (room / self.step_cost).floor().max(1.0);
            if run > fit {
                run = fit;
                self.owed = run; // what didn't fit is dropped, so the game slows down
            }
        }
        run = run.min((MOST_CATCH_UP * speed.max(1.0) * s.tps).ceil());
        self.owed = (self.owed - run).clamp(0.0, MOST_CATCH_UP * speed.max(1.0) * s.tps);
        run as u32
    }

    pub fn ask_for_step(&mut self) {
        self.asked = self.asked.saturating_add(1);
    }

    /// Tells the clock how long `steps` steps really took.
    pub fn measured(&mut self, steps: u32, seconds: f64) {
        if steps > 0 && seconds >= 0.0 {
            let now = seconds / steps as f64;
            self.step_cost = if self.step_cost == 0.0 { now } else { self.step_cost * 0.9 + now * 0.1 };
        }
    }

    pub fn reset(&mut self) {
        self.owed = 0.0;
        self.asked = 0;
    }
}

/// For rendering: spreads steps over video frames so a video second is exactly a game second.
#[derive(Default)]
pub struct VideoClock {
    frame: u64,
    done: u64,
}

impl VideoClock {
    pub fn steps(&mut self, tps: f64, fps: f64) -> u32 {
        self.frame += 1;
        let total = (self.frame as f64 * tps / fps + 1e-6).floor() as u64;
        let run = total - self.done;
        self.done = total;
        run as u32
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const NORMAL: ClockSettings =
        ClockSettings { tps: 240.0, target_fps: 240.0, real_time: false, dynamic_upr: true, stepper: false };

    fn one_second(s: ClockSettings, fps: u32, speed: f64) -> u32 {
        let mut clock = Clock::default();
        (0..fps).map(|_| clock.steps(&s, 1.0 / fps as f64, speed)).sum()
    }

    #[test]
    fn a_second_is_a_second_at_any_fps() {
        for tps in [240.0, 480.0, 1000.0] {
            for fps in [30, 60, 75, 144, 180, 240, 360, 1000] {
                let got = one_second(ClockSettings { tps, ..NORMAL }, fps, 1.0) as f64;
                assert!((got - tps).abs() <= 1.0, "{tps} tps at {fps} fps ran {got} steps");
            }
        }
    }

    #[test]
    fn speedhack_changes_steps_not_their_length() {
        assert!((one_second(NORMAL, 180, 0.5) as i32 - 120).abs() <= 1);
        assert!((one_second(NORMAL, 180, 2.0) as i32 - 480).abs() <= 1);
    }

    #[test]
    fn fixed_upr_ignores_how_long_frames_take() {
        let s = ClockSettings { dynamic_upr: false, target_fps: 60.0, ..NORMAL };
        let mut clock = Clock::default();
        for real in [0.001, 0.1, 0.016] {
            assert_eq!(clock.steps(&s, real, 1.0), 4);
        }
    }

    #[test]
    fn real_time_catches_up_and_without_it_the_game_slows_down() {
        let slow = |real_time| {
            let s = ClockSettings { real_time, target_fps: 60.0, ..NORMAL };
            let mut clock = Clock::default();
            clock.measured(1, 1.0 / 120.0); // two steps fill a 60 fps frame
            clock.steps(&s, 0.1, 1.0)
        };
        assert_eq!(slow(true), 24);
        assert_eq!(slow(false), 2);
    }

    #[test]
    fn a_heavy_level_at_180_hz_runs_at_full_speed() {
        let s = ClockSettings { real_time: false, ..NORMAL };
        let mut clock = Clock::default();
        let mut ran = 0;
        for _ in 0..180 {
            let n = clock.steps(&s, 1.0 / 180.0, 1.0);
            clock.measured(n, n as f64 * 0.0025); // each step is heavy, but it fits
            ran += n;
        }
        assert!((239..=241).contains(&ran), "{ran}");
    }

    #[test]
    fn a_long_freeze_does_not_fast_forward() {
        let s = ClockSettings { real_time: true, ..NORMAL };
        assert!(Clock::default().steps(&s, 30.0, 1.0) <= 60);
    }

    #[test]
    fn stepper_only_moves_when_asked() {
        let s = ClockSettings { stepper: true, ..NORMAL };
        let mut clock = Clock::default();
        assert_eq!(clock.steps(&s, 0.1, 1.0), 0);
        clock.ask_for_step();
        assert_eq!(clock.steps(&s, 0.1, 1.0), 1);
        assert_eq!(clock.steps(&s, 0.1, 1.0), 0);
    }

    #[test]
    fn video_time_never_drifts() {
        for (tps, fps) in [(240.0, 60.0), (240.0, 144.0), (1000.0, 60.0), (240.0, 360.0)] {
            let mut clock = VideoClock::default();
            let total: u64 = (0..fps as u64 * 600).map(|_| clock.steps(tps, fps) as u64).sum();
            assert_eq!(total, tps as u64 * 600);
        }
    }
}
