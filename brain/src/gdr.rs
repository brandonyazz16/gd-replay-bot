//! Reading and writing .gdr files.
//!
//! Writes version 2 (binary). Reads version 2 and the older version 1 (MessagePack or JSON).
//! Format: https://github.com/maxnut/GDReplayFormat

use crate::macros::{Input, Macro};
use std::collections::HashMap;

// ---------- version 2 ----------

const OURS: &[u8] = b"RBOT";

fn put(out: &mut Vec<u8>, mut n: u64) {
    while n > 0x7f {
        out.push(n as u8 | 0x80);
        n >>= 7;
    }
    out.push(n as u8);
}

fn put_text(out: &mut Vec<u8>, text: &str) {
    put(out, text.len() as u64);
    out.extend_from_slice(text.as_bytes());
}

pub fn write(m: &Macro) -> Vec<u8> {
    let mut out = Vec::with_capacity(64 + m.inputs.len() * 2);
    out.extend_from_slice(b"GDR");
    put(&mut out, 2);
    put_text(&mut out, ""); // no extra data on inputs
    put_text(&mut out, ""); // author
    put_text(&mut out, ""); // description
    out.extend_from_slice(&((m.steps as f64 / m.tps) as f32).to_be_bytes());
    put(&mut out, 22091);
    out.extend_from_slice(&m.tps.to_be_bytes());
    put(&mut out, m.seed as u64);
    put(&mut out, 0); // coins
    put(&mut out, 0); // low detail mode
    put(&mut out, m.platformer as u64);
    put_text(&mut out, "GD Replay Bot");
    put(&mut out, 1);
    put(&mut out, m.level_id as u64);
    put_text(&mut out, &m.level_name);
    // Our own note. Other bots skip it.
    put(&mut out, OURS.len() as u64 + 1);
    out.extend_from_slice(OURS);
    out.push(m.rules);
    put(&mut out, 0); // no deaths

    put(&mut out, m.inputs.len() as u64);
    put(&mut out, m.inputs.iter().filter(|i| !i.player2).count() as u64);
    for player2 in [false, true] {
        let mut last = 0;
        for i in m.inputs.iter().filter(|i| i.player2 == player2) {
            let gap = (i.step - last) as u64;
            last = i.step;
            put(&mut out, if m.platformer {
                gap << 3 | (i.button as u64) << 1 | i.down as u64
            } else {
                gap << 1 | i.down as u64
            });
        }
    }
    out
}

struct Reader<'a>(&'a [u8]);

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let (a, b) = (self.0.get(..n)?, self.0.get(n..)?);
        self.0 = b;
        Some(a)
    }
    fn num(&mut self) -> Option<u64> {
        let mut n = 0u64;
        for i in 0..10 {
            let b = self.take(1)?[0];
            n |= ((b & 0x7f) as u64).checked_shl(i * 7)?;
            if b < 0x80 {
                return Some(n);
            }
        }
        None
    }
    fn text(&mut self) -> Option<String> {
        let n = self.num()? as usize;
        Some(String::from_utf8_lossy(self.take(n)?).into_owned())
    }
    fn be<const N: usize>(&mut self) -> Option<[u8; N]> {
        self.take(N)?.try_into().ok()
    }
}

fn read_v2(bytes: &[u8]) -> Option<Macro> {
    let mut r = Reader(bytes);
    r.take(3)?;
    if r.num()? != 2 {
        return None;
    }
    let mut m = Macro::default();
    let extra_on_inputs = !r.text()?.is_empty();
    r.text()?;
    r.text()?;
    let seconds = f32::from_be_bytes(r.be()?);
    r.num()?;
    m.tps = f64::from_be_bytes(r.be()?);
    m.seed = r.num()? as u32;
    r.num()?;
    r.num()?;
    m.platformer = r.num()? != 0;
    r.text()?;
    r.num()?;
    m.level_id = r.num()? as u32;
    m.level_name = r.text()?;
    let extra = r.num()? as usize;
    if let Some([rules]) = r.take(extra)?.strip_prefix(OURS) {
        m.rules = *rules;
    }
    for _ in 0..r.num()? {
        r.num()?; // deaths
    }
    let count = r.num()?;
    let player1 = r.num()?;
    let mut last = 0u64;
    for n in 0..count {
        if n == player1 {
            last = 0;
        }
        let v = r.num()?;
        let (gap, button) = if m.platformer { (v >> 3, (v >> 1 & 3) as u8) } else { (v >> 1, 1) };
        last = last.checked_add(gap)?;
        if extra_on_inputs {
            let n = r.num()? as usize;
            r.take(n)?;
        }
        m.inputs.push(Input {
            step: u32::try_from(last).ok()?,
            button,
            player2: n >= player1,
            down: v & 1 != 0,
        });
    }
    m.steps = (seconds as f64 * m.tps) as u32;
    Some(m)
}

// ---------- version 1: a small tree of values, stored as MessagePack or JSON ----------

enum Value {
    Nothing,
    Bool(bool),
    Num(f64),
    Text(String),
    List(Vec<Value>),
    Map(HashMap<String, Value>),
}

impl Value {
    fn get(&self, key: &str) -> Option<&Value> {
        if let Value::Map(m) = self { m.get(key) } else { None }
    }
    fn num(&self) -> Option<f64> {
        if let Value::Num(n) = self { Some(*n) } else { None }
    }
    fn is_true(&self) -> bool {
        matches!(self, Value::Bool(true)) || self.num().is_some_and(|n| n != 0.0)
    }
}

/// How deep lists and maps may nest, so a broken file can't overflow the stack.
const DEEPEST: u32 = 32;

fn msgpack(r: &mut Reader, depth: u32) -> Option<Value> {
    if depth > DEEPEST {
        return None;
    }
    fn uint(r: &mut Reader, bytes: usize) -> Option<u64> {
        Some(r.take(bytes)?.iter().fold(0, |n, &b| n << 8 | b as u64))
    }
    fn int(r: &mut Reader, bytes: usize) -> Option<Value> {
        let shift = 64 - bytes as u32 * 8;
        Some(Value::Num(((uint(r, bytes)? << shift) as i64 >> shift) as f64))
    }
    fn text(r: &mut Reader, len: usize) -> Option<Value> {
        Some(Value::Text(String::from_utf8_lossy(r.take(len)?).into_owned()))
    }
    fn list(r: &mut Reader, len: u64, depth: u32) -> Option<Value> {
        (0..len).map(|_| msgpack(r, depth + 1)).collect::<Option<_>>().map(Value::List)
    }
    fn map(r: &mut Reader, len: u64, depth: u32) -> Option<Value> {
        let mut m = HashMap::new();
        for _ in 0..len {
            let key = msgpack(r, depth + 1)?;
            let value = msgpack(r, depth + 1)?;
            if let Value::Text(key) = key {
                m.insert(key, value);
            }
        }
        Some(Value::Map(m))
    }
    let t = r.take(1)?[0];
    Some(match t {
        0x00..=0x7f => Value::Num(t as f64),
        0x80..=0x8f => map(r, (t & 15) as u64, depth)?,
        0x90..=0x9f => list(r, (t & 15) as u64, depth)?,
        0xa0..=0xbf => text(r, (t & 31) as usize)?,
        0xc0 => Value::Nothing,
        0xc2 | 0xc3 => Value::Bool(t == 0xc3),
        0xc4..=0xc6 => {
            let n = uint(r, 1 << (t - 0xc4))? as usize;
            r.take(n)?;
            Value::Nothing
        }
        0xca => Value::Num(f32::from_be_bytes(r.be()?) as f64),
        0xcb => Value::Num(f64::from_be_bytes(r.be()?)),
        0xcc..=0xcf => Value::Num(uint(r, 1 << (t - 0xcc))? as f64),
        0xd0..=0xd3 => int(r, 1 << (t - 0xd0))?,
        0xd9..=0xdb => {
            let n = uint(r, 1 << (t - 0xd9))? as usize;
            text(r, n)?
        }
        0xdc | 0xdd => {
            let n = uint(r, if t == 0xdc { 2 } else { 4 })?;
            list(r, n, depth)?
        }
        0xde | 0xdf => {
            let n = uint(r, if t == 0xde { 2 } else { 4 })?;
            map(r, n, depth)?
        }
        0xe0..=0xff => Value::Num(t as i8 as f64),
        _ => return None,
    })
}

fn json(r: &mut Reader, depth: u32) -> Option<Value> {
    fn space(r: &mut Reader) {
        r.0 = r.0.trim_ascii_start();
    }
    fn eat(r: &mut Reader, c: u8) -> bool {
        space(r);
        let hit = r.0.first() == Some(&c);
        if hit {
            r.0 = &r.0[1..];
        }
        hit
    }
    fn text(r: &mut Reader) -> Option<String> {
        let mut out = Vec::new();
        loop {
            match r.take(1)?[0] {
                b'"' => return Some(String::from_utf8_lossy(&out).into_owned()),
                b'\\' => match r.take(1)?[0] {
                    b'u' => {
                        let code = std::str::from_utf8(r.take(4)?).ok()?;
                        let c = char::from_u32(u32::from_str_radix(code, 16).ok()?).unwrap_or('?');
                        out.extend_from_slice(c.to_string().as_bytes());
                    }
                    b'n' => out.push(b'\n'),
                    b't' => out.push(b'\t'),
                    b'r' | b'b' | b'f' => {}
                    c => out.push(c),
                },
                c => out.push(c),
            }
        }
    }
    if depth > DEEPEST {
        return None;
    }
    space(r);
    match *r.0.first()? {
        b'{' => {
            r.take(1)?;
            let mut m = HashMap::new();
            if eat(r, b'}') {
                return Some(Value::Map(m));
            }
            loop {
                if !eat(r, b'"') {
                    return None;
                }
                let key = text(r)?;
                if !eat(r, b':') {
                    return None;
                }
                m.insert(key, json(r, depth + 1)?);
                if eat(r, b'}') {
                    return Some(Value::Map(m));
                }
                if !eat(r, b',') {
                    return None;
                }
            }
        }
        b'[' => {
            r.take(1)?;
            let mut list = Vec::new();
            if eat(r, b']') {
                return Some(Value::List(list));
            }
            loop {
                list.push(json(r, depth + 1)?);
                if eat(r, b']') {
                    return Some(Value::List(list));
                }
                if !eat(r, b',') {
                    return None;
                }
            }
        }
        b'"' => {
            r.take(1)?;
            text(r).map(Value::Text)
        }
        _ => {
            let end = r.0.iter().position(|c| b",]} \t\r\n".contains(c)).unwrap_or(r.0.len());
            match r.take(end)? {
                b"true" => Some(Value::Bool(true)),
                b"false" => Some(Value::Bool(false)),
                b"null" => Some(Value::Nothing),
                n => std::str::from_utf8(n).ok()?.parse().ok().map(Value::Num),
            }
        }
    }
}

fn read_v1(v: &Value) -> Option<Macro> {
    let Value::List(list) = v.get("inputs")? else { return None };
    let num = |v: &Value, key: &str| v.get(key).and_then(Value::num);
    let mut m = Macro { tps: num(v, "framerate").unwrap_or(240.0), ..Macro::default() };
    m.seed = num(v, "seed").unwrap_or(0.0) as u32;
    m.steps = (num(v, "duration").unwrap_or(0.0) * m.tps) as u32;
    if let Some(level) = v.get("level") {
        m.level_id = num(level, "id").unwrap_or(0.0) as u32;
        if let Some(Value::Text(name)) = level.get("name") {
            m.level_name = name.clone();
        }
    }
    for i in list {
        m.inputs.push(Input {
            step: num(i, "frame")? as u32,
            button: num(i, "btn").unwrap_or(1.0) as u8,
            player2: i.get("2p").is_some_and(Value::is_true),
            down: i.get("down").is_some_and(Value::is_true),
        });
    }
    m.platformer = m.inputs.iter().any(|i| i.button != 1);
    Some(m)
}

pub fn read(bytes: &[u8]) -> Option<Macro> {
    let mut m = if bytes.starts_with(b"GDR") {
        read_v2(bytes)?
    } else if bytes.trim_ascii_start().first() == Some(&b'{') {
        read_v1(&json(&mut Reader(bytes), 0)?)?
    } else {
        read_v1(&msgpack(&mut Reader(bytes), 0)?)?
    };
    if !(1.0..=100_000.0).contains(&m.tps) {
        return None;
    }
    m.inputs.retain(|i| (1..=3).contains(&i.button));
    m.inputs.sort_by_key(|i| i.step);
    m.steps = m.steps.max(m.inputs.last().map_or(0, |i| i.step));
    Some(m)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample(platformer: bool) -> Macro {
        let i = |step, button, player2, down| Input { step, button, player2, down };
        Macro {
            tps: 480.0,
            seed: 123456,
            level_id: 128,
            level_name: "Bloodbath é".into(),
            steps: 48000,
            platformer,
            rules: 1,
            inputs: vec![
                i(5, 1, false, true),
                i(5, 1, true, true),
                i(300, 1, false, false),
                i(40000, if platformer { 3 } else { 1 }, true, false),
            ],
        }
    }

    #[test]
    fn saved_files_load_the_same() {
        for platformer in [false, true] {
            let m = sample(platformer);
            assert_eq!(read(&write(&m)).unwrap(), m);
        }
    }

    #[test]
    fn five_thousand_inputs_fit_in_twenty_kb() {
        let inputs = (0..5000).map(|n| Input { step: n * 20, button: 1, player2: false, down: n % 2 == 0 });
        let m = Macro { inputs: inputs.collect(), ..Macro::default() };
        assert!(write(&m).len() < 20_000);
    }

    #[test]
    fn reads_old_json_and_msgpack() {
        let text = br#" {"framerate": 240.0, "duration": 2, "seed": 9, "level": {"id": 1, "name": "A\"b"},
            "inputs": [{"frame": 12, "btn": 1, "2p": false, "down": true}, {"frame":20,"btn":1,"2p":false,"down":false}]}"#;
        let m = read(text).unwrap();
        assert_eq!((m.inputs.len(), m.inputs[1].step, m.seed), (2, 20, 9));
        assert_eq!(m.level_name, "A\"b");

        let mut b = vec![0x82, 0xa9];
        b.extend(b"framerate");
        b.extend([0xca, 0x43, 0x70, 0, 0, 0xa6]); // 240.0
        b.extend(b"inputs");
        b.extend([0x91, 0x84, 0xa5]);
        b.extend(b"frame");
        b.extend([0xcd, 1, 0, 0xa3]); // 256
        b.extend(b"btn");
        b.extend([1, 0xa2]);
        b.extend(b"2p");
        b.extend([0xc3, 0xa4]);
        b.extend(b"down");
        b.push(0xc3);
        let m = read(&b).unwrap();
        assert_eq!(m.inputs, [Input { step: 256, button: 1, player2: true, down: true }]);
    }

    #[test]
    fn broken_files_are_refused_and_never_crash() {
        let good = write(&sample(true));
        for cut in 0..good.len() {
            assert!(read(&good[..cut]).is_none(), "cut at {cut}");
        }
        for at in 0..good.len() {
            for bit in 0..8 {
                let mut bad = good.clone();
                bad[at] ^= 1 << bit;
                let _ = read(&bad);
            }
        }
        let _ = read(&[0x91; 5000]);
        let _ = read(&[b'['; 5000]);
    }
}
