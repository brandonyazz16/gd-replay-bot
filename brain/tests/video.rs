//! Makes a real one-second video. Skipped when ffmpeg isn't installed.
use brain::video::{Settings, Video};
use std::process::Command;

#[test]
fn renders_a_video_with_sound() {
    if Command::new("ffmpeg").arg("-version").output().is_err() {
        return;
    }
    let dir = std::env::temp_dir().join("brain video test");
    std::fs::create_dir_all(&dir).unwrap();
    let song = dir.join("song.mp3").display().to_string();
    let output = dir.join("out.mp4").display().to_string();
    // Half a second of song: shorter than the video, which must not get cut.
    assert!(Command::new("ffmpeg")
        .args(["-y", "-loglevel", "error", "-f", "lavfi", "-i", "sine=d=0.5", &song])
        .status().unwrap().success());
    let video = Video::start(&Settings {
        ffmpeg: "ffmpeg".into(), output: output.clone(), options: "-c:v libx264 -crf 18".into(),
        song, song_start: 0.0, volume: 1.0, width: 320, height: 180, fps: 60,
    }).unwrap();
    for n in 0..60u8 {
        assert!(video.frame(&vec![n * 4; 320 * 180 * 3]));
    }
    assert!(video.finish());
    assert!(!std::path::Path::new(&format!("{output}.log")).exists());
    let probe = Command::new("ffprobe")
        .args(["-v", "error", "-count_frames", "-show_entries", "stream=codec_type,nb_read_frames", "-of", "csv=p=0", &output])
        .output().unwrap();
    let text = String::from_utf8_lossy(&probe.stdout).into_owned();
    assert!(text.contains("video,60") && text.contains("audio,"), "{text}");
}

/// ffmpeg says no (here: a codec that doesn't exist). It must fail cleanly and leave the reason.
#[test]
fn a_failed_render_explains_itself() {
    if Command::new("ffmpeg").arg("-version").output().is_err() {
        return;
    }
    let output = std::env::temp_dir().join("brain_fail.mp4").display().to_string();
    let video = Video::start(&Settings {
        ffmpeg: "ffmpeg".into(), output: output.clone(), options: "-c:v nonsense".into(),
        song: String::new(), song_start: 0.0, volume: 1.0, width: 320, height: 180, fps: 60,
    }).unwrap();
    for _ in 0..200 {
        if !video.frame(&vec![0; 320 * 180 * 3]) {
            break;
        }
    }
    assert!(!video.finish());
    assert!(std::fs::read_to_string(format!("{output}.log")).unwrap().contains("nonsense"));
}
