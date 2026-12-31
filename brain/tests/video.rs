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
    let probe = Command::new("ffprobe")
        .args(["-v", "error", "-count_frames", "-show_entries", "stream=codec_type,nb_read_frames", "-of", "csv=p=0", &output])
        .output().unwrap();
    let text = String::from_utf8_lossy(&probe.stdout).into_owned();
    assert!(text.contains("video,60") && text.contains("audio,"), "{text}");
}
