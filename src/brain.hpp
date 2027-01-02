#pragma once
// The Rust side (brain/src/lib.rs). Keep both in the same order.
#include <cstddef>
#include <cstdint>
#include <string_view>

struct Brain;

struct Text {
    char const* at = nullptr;
    size_t len = 0;
    Text() = default;
    Text(std::string_view s) : at(s.data()), len(s.size()) {}
};

struct Press {
    int32_t button;
    bool player2;
    bool down;
};

struct PlayerSample {
    float x, y;
    double ySpeed, xSpeed;
    float turn;
};

// How both players are after a step. Player 2 stays all zeros outside of duals.
struct Sample {
    PlayerSample players[2];
};

// How well the last playback followed the recording.
struct Drift {
    uint32_t checked;  // steps compared
    uint32_t step;     // the first one where a place or speed was off, or 0
    uint32_t turnStep; // the first one where only the turn was off, or 0
    uint32_t what;     // x, y, y speed, x speed, turn of player 1, then of player 2
    double was, now;
};

struct ClockSettings {
    double tps, targetFps;
    bool realTime, dynamicUpr, stepper;
};

struct VideoSettings {
    Text ffmpeg, output, options, song;
    double songStart, volume;
    uint32_t width, height, fps;
};

enum Mode : uint8_t { Off, Record, Play };

extern "C" {
    Brain* brain_new();

    void brain_set_mode(Brain*, uint8_t);
    uint8_t brain_mode(Brain const*);
    void brain_record_from_here(Brain*);
    void brain_restart(Brain*);
    uint32_t brain_step(Brain const*);
    void brain_begin_step(Brain*);
    void brain_undo_step(Brain*);
    void brain_end_step(Brain*, Sample const*);
    Drift brain_drift(Brain const*);
    bool brain_next_press(Brain*, Press*);
    void brain_pressed(Brain*, uint32_t step, int32_t button, bool player2, bool down);
    void brain_fingers(Brain*, int32_t button, bool player2, bool down);
    bool brain_held(Brain const*, int32_t button, bool player2);
    bool brain_finger(Brain const*, int32_t button, bool player2);
    void brain_place_checkpoint(Brain*, uint64_t id, uint64_t seed);
    void brain_forget_checkpoints(Brain*);
    bool brain_load_checkpoint(Brain*, uint64_t id, uint64_t* seed);
    bool brain_mismatch(Brain const*, Press*);

    void brain_new_macro(Brain*, double tps, uint32_t seed, uint32_t level, Text name, bool platformer);
    double brain_macro_tps(Brain const*);
    uint32_t brain_macro_seed(Brain const*);
    uint8_t brain_macro_rules(Brain const*);
    bool brain_has_proof(Brain const*);
    uint32_t brain_macro_inputs(Brain const*);
    uint32_t brain_macro_steps(Brain const*);
    size_t brain_macro_name(Brain const*, char* out, size_t room);
    uint32_t brain_macro_level(Brain const*);
    bool brain_save(Brain const*, Text path);
    bool brain_load(Brain*, Text path);

    uint32_t brain_steps(Brain*, ClockSettings const*, double real, double speed);
    void brain_ask_step(Brain*);
    void brain_measured(Brain*, uint32_t steps, double seconds);

    bool brain_video_start(Brain*, VideoSettings const*);
    uint32_t brain_video_steps(Brain*, double tps, uint32_t fps);
    bool brain_video_frame(Brain const*, uint8_t const* pixels, size_t len);
    bool brain_video_finish(Brain*);
}
