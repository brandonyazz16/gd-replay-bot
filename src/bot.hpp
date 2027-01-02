#pragma once
#include "brain.hpp"
#include <Geode/Geode.hpp>

// Everything the files share. Main thread only.
//
// The one rule: when the bot isn't doing anything, the game runs exactly as if it wasn't installed.

struct Bot {
    Brain* brain = brain_new();

    // Settings, copied here so nothing has to be looked up during a run.
    double tps = 240, speed = 1, targetFps = 240, fps = 360;
    bool audioSpeed = true, blockInputs = true, fpsBypass = false;
    bool catchUp = true, dynamicUpr = true;
    bool hitboxes = false, hitboxTrail = false;
    int trailLength = 240;

    bool stepper = false;
    bool speedOn = true;
    bool menuOpen = false;  // the overlay is open: the level stands still

    // The step being run right now.
    bool inStep = false;      // our own step is running
    bool stepRan = false;     // the game really processed it
    bool pressing = false;    // the bot is pressing the button, not the player
    bool skipVisuals = false; // not the last step of this frame
    double stepDelta = 0;
    double frameTime = 0;     // how long the last frame took, untouched by any speed

    bool unsaved = false;     // there are recorded clicks that aren't in a file yet
    uint32_t bestTry = 0;     // the longest attempt kept so far, in steps
    bool assisted = false;    // this attempt used something that makes it not count

    Mode mode() const { return static_cast<Mode>(brain_mode(brain)); }
    bool busy() const { return mode() != Off; }
    double currentSpeed() const { return speedOn ? speed : 1.0; }
    double currentTps() const { return busy() ? brain_macro_tps(brain) : tps; }
    // Does the bot run the physics right now? If not, the game does, untouched.
    bool driving() const { return busy() || stepper || tps != 240; }
    bool cheating() const { return driving() || currentSpeed() != 1; }

    void readSettings();
    void updateAudio();
    void updateFps();
};

extern Bot g;

// The physics steps (steps.cpp).
namespace steps {
    void release();        // give the game its own physics back
    bool anyTps();         // can it run at less than 240?
}

// Everything random in a level (luck.cpp).
namespace luck {
    void startAttempt(PlayLayer* layer);
    void startStep(uint32_t step);
}

// What a practice checkpoint has to bring back (respawn.cpp).
namespace respawn {
    void keep(PlayLayer* layer, CheckpointObject* checkpoint);
    void bringBack(PlayLayer* layer, CheckpointObject* checkpoint);
    void broke(GameObject* object);
    void startOver();
    void forget();
}

namespace actions {
    void start(Mode mode);
    void stop();
    void recordFromHere();  // take over from playback
    void save(std::string const& name);
    void load(std::string const& name);
    std::string backUp();   // saves unsaved clicks under a new name, and returns it
    void keepBestTry();     // before a restart clears them
    void report(PlayLayer* layer, bool finished); // how a playback went
    std::string verdict();
    void copyReport();
    void say(std::string const& text, geode::NotificationIcon icon, float time = 2.f);
    asp::fs::Path macros();
}

void toggleOverlay();
