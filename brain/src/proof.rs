//! The proof that a playback is the same as its recording.
//!
//! After every step the recording keeps how both players were: place, speed and turn. Playback
//! compares all of it, bit for bit, and remembers the first thing that was off.

use crate::macros::Macro;
use std::sync::Arc;

#[derive(Clone, Copy, Debug, Default, PartialEq)]
#[repr(C)]
pub struct PlayerSample {
    pub x: f32,
    pub y: f32,
    pub y_speed: f64,
    pub x_speed: f64,
    pub turn: f32,
}

/// Player 2 stays all zeros outside of duals.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
#[repr(C)]
pub struct Sample {
    pub players: [PlayerSample; 2],
}

const FIELDS: usize = 10;

impl Sample {
    /// Player 1's x, y, y speed, x speed and turn, then the same for player 2.
    fn fields(&self) -> [f64; FIELDS] {
        let [a, b] = &self.players;
        [
            a.x as f64, a.y as f64, a.y_speed, a.x_speed, a.turn as f64,
            b.x as f64, b.y as f64, b.y_speed, b.x_speed, b.turn as f64,
        ]
    }

    fn words(&self) -> [u64; FIELDS] {
        let one = |p: &PlayerSample| {
            [
                p.x.to_bits() as u64, p.y.to_bits() as u64,
                p.y_speed.to_bits(), p.x_speed.to_bits(), p.turn.to_bits() as u64,
            ]
        };
        let (a, b) = (one(&self.players[0]), one(&self.players[1]));
        std::array::from_fn(|i| if i < 5 { a[i] } else { b[i - 5] })
    }

    fn from_words(w: &[u64; FIELDS]) -> Sample {
        let one = |w: &[u64]| PlayerSample {
            x: f32::from_bits(w[0] as u32),
            y: f32::from_bits(w[1] as u32),
            y_speed: f64::from_bits(w[2]),
            x_speed: f64::from_bits(w[3]),
            turn: f32::from_bits(w[4] as u32),
        };
        Sample { players: [one(&w[..5]), one(&w[5..])] }
    }
}

fn is_turn(field: usize) -> bool {
    field % 5 == 4
}

/// How well the last playback followed the recording.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
#[repr(C)]
pub struct Drift {
    /// How many steps were compared.
    pub checked: u32,
    /// The first step where a place or speed was off, or 0.
    pub step: u32,
    /// The first step where only the turn was off, or 0. Mostly looks, but it can come first.
    pub turn_step: u32,
    /// Which field it was at `step`: see Sample::fields.
    pub what: u32,
    pub was: f64,
    pub now: f64,
}

impl Drift {
    pub fn compare(&mut self, step: u32, was: &Sample, now: &Sample) {
        self.checked += 1;
        if self.step != 0 {
            return;
        }
        let (was, now) = (was.fields(), now.fields());
        for i in 0..FIELDS {
            if was[i] == now[i] || (was[i].is_nan() && now[i].is_nan()) {
                continue;
            }
            if is_turn(i) {
                if self.turn_step == 0 {
                    self.turn_step = step;
                }
                continue;
            }
            (self.step, self.what, self.was, self.now) = (step, i as u32, was[i], now[i]);
            return;
        }
    }
}

/// Every step's sample. Copies are cheap, because finished pieces are shared: every practice
/// checkpoint keeps one.
#[derive(Clone, Debug, Default)]
pub struct Path {
    done: Vec<Arc<[Sample]>>,
    last: Vec<Sample>,
}

const PIECE: usize = 256;

impl Path {
    pub fn len(&self) -> usize {
        self.done.len() * PIECE + self.last.len()
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    pub fn get(&self, at: usize) -> Option<&Sample> {
        match self.done.get(at / PIECE) {
            Some(piece) => piece.get(at % PIECE),
            None => self.last.get(at - self.done.len() * PIECE),
        }
    }

    pub fn push(&mut self, s: Sample) {
        self.last.push(s);
        if self.last.len() == PIECE {
            self.done.push(Arc::from(&self.last[..]));
            self.last.clear();
        }
    }

    pub fn truncate(&mut self, len: usize) {
        if len >= self.len() {
            return;
        }
        let whole = len / PIECE;
        if whole < self.done.len() {
            self.last = self.done[whole].to_vec();
            self.done.truncate(whole);
        }
        self.last.truncate(len % PIECE);
    }
}

// ---------- the file next to the macro ----------

const MAGIC: &[u8; 8] = b"RBPROOF1";

/// Changes when the macro does, so an edited macro isn't compared with an old proof.
fn mark(m: &Macro) -> u64 {
    let mut h = 0xcbf2_9ce4_8422_2325u64;
    let mut add = |n: u64| {
        for b in n.to_le_bytes() {
            h = (h ^ b as u64).wrapping_mul(0x100_0000_01b3);
        }
    };
    add(m.tps.to_bits());
    add(m.seed as u64);
    add(m.level_id as u64);
    for i in &m.inputs {
        add((i.step as u64) << 8 | (i.button as u64) << 2 | (i.player2 as u64) << 1 | i.down as u64);
    }
    h
}

/// Only what changed since the step before is written: 2 bytes saying what, then the values.
pub fn write(m: &Macro, path: &Path) -> Vec<u8> {
    let mut out = Vec::with_capacity(20 + path.len() * 20);
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&mark(m).to_le_bytes());
    out.extend_from_slice(&(path.len() as u32).to_le_bytes());
    let mut before = [0u64; FIELDS];
    for s in (0..path.len()).filter_map(|i| path.get(i)) {
        let now = s.words();
        let changed = (0..FIELDS).filter(|&i| now[i] != before[i]).fold(0u16, |c, i| c | 1 << i);
        out.extend_from_slice(&changed.to_le_bytes());
        for i in (0..FIELDS).filter(|&i| changed & 1 << i != 0) {
            out.extend_from_slice(&now[i].to_le_bytes()[..width(i)]);
        }
        before = now;
    }
    out
}

fn width(field: usize) -> usize {
    if matches!(field % 5, 2 | 3) { 8 } else { 4 }
}

/// None if it's broken or belongs to another macro.
pub fn read(m: &Macro, bytes: &[u8]) -> Option<Path> {
    let (head, mut rest) = (bytes.get(..20)?, bytes.get(20..)?);
    if &head[..8] != MAGIC || head[8..16] != mark(m).to_le_bytes() {
        return None;
    }
    let count = u32::from_le_bytes(head[16..20].try_into().ok()?);
    let mut take = |n: usize| {
        let (a, b) = (rest.get(..n)?, rest.get(n..)?);
        rest = b;
        Some(a)
    };
    let mut path = Path::default();
    let mut now = [0u64; FIELDS];
    for _ in 0..count {
        let changed = u16::from_le_bytes(take(2)?.try_into().ok()?);
        for i in (0..FIELDS).filter(|&i| changed & 1 << i != 0) {
            let mut word = [0; 8];
            word[..width(i)].copy_from_slice(take(width(i))?);
            now[i] = u64::from_le_bytes(word);
        }
        path.push(Sample::from_words(&now));
    }
    Some(path)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn run(n: usize) -> Path {
        let mut path = Path::default();
        for i in 0..n {
            let mut s = Sample::default();
            let t = i as f32;
            s.players[0] = PlayerSample { x: t * 1.3, y: t.sin() * 90.0, y_speed: t as f64 / 7.0, x_speed: 0.0, turn: t };
            if i > n / 2 {
                s.players[1] = PlayerSample { y: -t, x_speed: 1e-9, ..s.players[0] };
            }
            path.push(s);
        }
        path
    }

    fn same(a: &Path, b: &Path) -> bool {
        a.len() == b.len() && (0..a.len()).all(|i| a.get(i) == b.get(i))
    }

    #[test]
    fn saved_proof_loads_the_same() {
        let m = Macro::default();
        for n in [0, 1, 255, 256, 257, 3000] {
            let path = run(n);
            assert!(same(&read(&m, &write(&m, &path)).unwrap(), &path), "{n} steps");
        }
    }

    #[test]
    fn cutting_works_everywhere() {
        let full = run(1000);
        for len in 0..=1000 {
            let mut cut = full.clone();
            cut.truncate(len);
            assert_eq!(cut.len(), len);
            assert!((0..len).all(|i| cut.get(i) == full.get(i)) && cut.get(len).is_none());
            cut.push(Sample::default());
            assert_eq!(cut.get(len), Some(&Sample::default()));
        }
    }

    #[test]
    fn proof_of_another_macro_is_refused() {
        let m = Macro::default();
        let bytes = write(&m, &run(10));
        assert!(read(&Macro { seed: 1, ..Macro::default() }, &bytes).is_none());
        for cut in 0..bytes.len() {
            assert!(read(&m, &bytes[..cut]).is_none());
        }
    }

    #[test]
    fn every_kind_of_drift_is_seen() {
        for field in 0..FIELDS {
            let was = Sample::default();
            let mut w = was.words();
            w[field] = if width(field) == 8 { 1e-12f64.to_bits() } else { 1e-6f32.to_bits() as u64 };
            let mut d = Drift::default();
            d.compare(9, &was, &Sample::from_words(&w));
            if is_turn(field) {
                assert_eq!((d.step, d.turn_step), (0, 9));
            } else {
                assert_eq!((d.step, d.what), (9, field as u32));
            }
        }
    }

    #[test]
    fn five_minutes_stay_small() {
        // A cube on the ground: only x moves.
        let mut path = Path::default();
        for i in 0..72_000 {
            let mut s = Sample::default();
            s.players[0].x = i as f32;
            path.push(s);
        }
        assert!(write(&Macro::default(), &path).len() < 500_000);
    }
}
