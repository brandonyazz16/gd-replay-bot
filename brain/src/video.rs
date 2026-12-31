//! Rendering: hands raw pictures to ffmpeg on its own thread.

use std::io::Write;
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{sync_channel, SyncSender};
use std::thread::JoinHandle;

pub struct Settings {
    pub ffmpeg: String,
    pub output: String,
    /// Extra ffmpeg options for the video, such as "-c:v libx264 -crf 18".
    pub options: String,
    /// The level's song. Empty for a silent video.
    pub song: String,
    pub song_start: f64,
    pub volume: f64,
    pub width: u32,
    pub height: u32,
    pub fps: u32,
}

pub struct Video {
    sender: Option<SyncSender<Vec<u8>>>,
    thread: Option<JoinHandle<bool>>,
}

/// Where ffmpeg's complaints go. Deleted if there were none.
fn log_file(s: &Settings) -> String {
    format!("{}.log", s.output)
}

fn start_ffmpeg(s: &Settings) -> std::io::Result<Child> {
    let mut c = Command::new(&s.ffmpeg);
    c.args(["-y", "-hide_banner", "-loglevel", "error"])
        .args(["-f", "rawvideo", "-pix_fmt", "rgb24"])
        .args(["-s", &format!("{}x{}", s.width, s.height)])
        .args(["-r", &s.fps.to_string(), "-i", "-"]);
    if !s.song.is_empty() {
        c.args(["-ss", &s.song_start.to_string(), "-i", &s.song])
            .args(["-map", "0:v:0", "-map", "1:a:0"])
            // Pad with silence, then stop with the video, so a short song can't cut it.
            .args(["-af", &format!("volume={:.3},apad", s.volume), "-shortest"])
            .args(["-c:a", "aac", "-b:a", "256k"]);
    }
    // OpenGL pictures are upside down.
    c.args(["-vf", "vflip"])
        .args(s.options.split_whitespace())
        .args(["-pix_fmt", "yuv420p", &s.output])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(std::fs::File::create(log_file(s)).map_or_else(|_| Stdio::null(), Stdio::from));
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000); // no console window
    }
    c.spawn()
}

impl Video {
    pub fn start(s: &Settings) -> Option<Video> {
        let mut ffmpeg = start_ffmpeg(s).ok()?;
        let mut pipe = ffmpeg.stdin.take()?;
        // A few frames of room: the game waits when ffmpeg is the slow one.
        let log = log_file(s);
        let (sender, frames) = sync_channel::<Vec<u8>>(4);
        let thread = std::thread::spawn(move || {
            for frame in frames {
                if pipe.write_all(&frame).is_err() {
                    break;
                }
            }
            drop(pipe);
            let ok = ffmpeg.wait().is_ok_and(|status| status.success());
            if ok {
                let _ = std::fs::remove_file(log);
            }
            ok
        });
        Some(Video { sender: Some(sender), thread: Some(thread) })
    }

    /// False if ffmpeg has died.
    pub fn frame(&self, pixels: &[u8]) -> bool {
        self.sender.as_ref().is_some_and(|s| s.send(pixels.to_vec()).is_ok())
    }

    /// Finishes the file. True if ffmpeg was happy.
    pub fn finish(mut self) -> bool {
        self.sender = None;
        self.thread.take().is_some_and(|t| t.join().unwrap_or(false))
    }
}
