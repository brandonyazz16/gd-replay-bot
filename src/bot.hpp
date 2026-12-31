#pragma once
#include "brain.hpp"
#include <Geode/Geode.hpp>

// Everything the hooks share. Main thread only.
struct Bot {
    Brain* brain = brain_new();

    // Settings, copied here so nothing has to be looked up during a run.
    double tps = 240, speed = 1, targetFps = 240;
    bool audioSpeed = true, blockInputs = true, practiceFix = true;
    bool fpsBypass = false;
    double fps = 360;
    bool lockDelta = true, realTime = false, dynamicUpr = true;
    bool trajectory = false, hitboxes = false, hitboxTrail = false;
    int trajectorySteps = 240, trailLength = 240;

    bool stepper = false;
    bool menuOpen = false; // the overlay is open: the level stands still
    bool speedOn = true;
    bool rendering = false;

    // The step being run right now.
    bool inStep = false;    // our own step is running
    bool stepRan = false;   // the game really processed it
    bool pressing = false;  // the macro is pressing a button
    bool skipVisuals = false;
    double stepDelta = 0;
    double frameTime = 0;   // how long the last frame took, untouched by any speed

    bool unsaved = false;   // there are recorded clicks that aren't in a file yet
    uint32_t bestTry = 0;   // the longest attempt kept so far, in steps

    // This attempt used something that makes it not count.
    bool assisted = false;

    CheckpointObject* loaded = nullptr;

    Mode mode() const { return static_cast<Mode>(brain_mode(brain)); }
    // The speedhack covers the whole game, menus included. Videos are always normal speed.
    double currentSpeed() const { return speedOn && !rendering ? speed : 1.0; }
    double currentTps() const { return mode() != Off ? brain_macro_tps(brain) : tps; }
    // Nothing to do: the game runs its own physics updates, untouched.
    bool idle() const {
        return mode() == Off && !stepper && tps == 240 && !lockDelta;
    }
    // Is something on that makes a run not count? Lock Delta alone is still the normal game.
    bool cheating() const {
        return mode() != Off || stepper || tps != 240 || currentSpeed() != 1;
    }

    void readSettings();
    void updateAudio();
    void updateFps();
};

extern Bot g;

namespace actions {
    void start(Mode mode);
    void stop();
    void recordFromHere();  // take over from playback
    void save(std::string const& name);
    void load(std::string const& name);
    std::string backUp();   // saves unsaved clicks under a new name, and returns it
    void keepBestTry();     // before a restart clears them
    asp::fs::Path macros();
    asp::fs::Path renders();
}

namespace trajectory {
    bool running();         // the pretend player is moving right now
    void draw(PlayLayer* layer);
    void clear();           // the level is closing
    void hideLine();
    void stopHere();        // the pretend player died
    bool touch(GJBaseGameLayer* layer, PlayerObject* player, EffectGameObject* object);
    void teleport(GJBaseGameLayer* layer, TeleportPortalObject* from, PlayerObject* player);
    void used(GameObject* object);
    bool isPretend(PlayerObject* player);
    void sawDeltas(float move, float collide);
}

namespace render {
    bool active();
    void start();
    void finish();
    void frame(PlayLayer* layer);
    int fps();
}

void toggleOverlay();
