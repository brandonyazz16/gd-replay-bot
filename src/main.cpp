#include "bot.hpp"
#include "player_state.hpp"

#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <chrono>
#include <ctime>
#include <random>

using namespace geode::prelude;

Bot g;

// The practice fix: exactly how both players were at each checkpoint.
struct BothPlayers {
    PlayerState first, second;
};
static std::unordered_map<CheckpointObject*, BothPlayers> s_saved;

void Bot::readSettings() {
    auto mod = Mod::get();
    tps = mod->getSettingValue<double>("tps");
    speed = mod->getSettingValue<double>("speed");
    targetFps = mod->getSettingValue<int64_t>("target-fps");
    audioSpeed = mod->getSettingValue<bool>("audio-speed");
    blockInputs = mod->getSettingValue<bool>("block-inputs");
    practiceFix = mod->getSettingValue<bool>("practice-fix");
    fpsBypass = mod->getSettingValue<bool>("fps-bypass");
    fps = mod->getSettingValue<double>("fps");
    lockDelta = mod->getSettingValue<bool>("lock-delta");
    realTime = mod->getSettingValue<bool>("real-time");
    dynamicUpr = mod->getSettingValue<bool>("dynamic-upr");
    trajectory = mod->getSettingValue<bool>("trajectory");
    trajectorySteps = mod->getSettingValue<int64_t>("trajectory-steps");
    hitboxes = mod->getSettingValue<bool>("hitboxes");
    hitboxTrail = mod->getSettingValue<bool>("hitbox-trail");
    trailLength = mod->getSettingValue<int64_t>("hitbox-trail-length");
}

void Bot::updateAudio() {
    auto engine = FMODAudioEngine::sharedEngine();
    FMOD::ChannelGroup* everything = nullptr;
    if (!engine->m_system || engine->m_system->getMasterChannelGroup(&everything) != FMOD_OK) return;
    bool playing = PlayLayer::get() != nullptr;
    everything->setPitch(audioSpeed ? static_cast<float>(currentSpeed()) : 1.f);
    everything->setPaused(playing && (stepper || menuOpen));
    everything->setMute(render::active());
}

// The FPS bypass. The director keeps the game's own frame rate, so that's what we go back to.
void Bot::updateFps() {
    static bool s_changed = false, s_vsync = false;
    auto app = CCApplication::get();
    if (fpsBypass || rendering) {
        if (!s_changed) s_vsync = app->getVerticalSyncEnabled();
        s_changed = true;
        app->toggleVerticalSync(false);
        app->setAnimationInterval(1.0 / (rendering ? 10000.0 : fps)); // videos go as fast as they can
    }
    else if (s_changed) {
        s_changed = false;
        app->toggleVerticalSync(s_vsync);
        app->setAnimationInterval(CCDirector::get()->getAnimationInterval());
    }
}

// The game sets its own frame rate while starting up, so ours goes in after that.
class $modify(MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        g.updateFps();
        g.updateAudio();
        return true;
    }
};

// ---------- the updater ----------

class $modify(CCScheduler) {
    void update(float dt) {
        g.frameTime = dt;
        CCScheduler::update(static_cast<float>(dt * g.currentSpeed()));
    }
};

class $modify(GJBaseGameLayer) {
    void update(float dt) {
        auto layer = PlayLayer::get();
        if (!layer || static_cast<GJBaseGameLayer*>(layer) != this) return GJBaseGameLayer::update(dt);
        if (g.menuOpen) {
            // Forget presses, but not releases, or a button could get stuck down.
            std::erase_if(m_queuedButtons, [](PlayerButtonCommand const& c) { return c.m_isPush; });
            return;
        }
        if (g.cheating()) g.assisted = true;
        if (g.idle()) return GJBaseGameLayer::update(dt);
        // The game skips a moment after unpausing.
        if (m_resumeTimer > 0) {
            --m_resumeTimer;
            return;
        }
        // Time warp triggers: slow motion makes steps shorter, fast motion runs more of them.
        // What's left of dt after taking the speedhack out is the level's own time warp.
        double normal = g.frameTime * g.currentSpeed();
        double warp = normal > 0 ? dt / normal : 1.0;
        double tps = g.currentTps();
        ClockSettings clock { tps, g.targetFps, g.realTime, g.dynamicUpr, g.stepper };
        uint32_t steps = render::active()
            ? brain_video_steps(g.brain, tps * std::max(warp, 1.0), render::fps())
            : brain_steps(g.brain, &clock, g.frameTime, g.currentSpeed() * std::max(warp, 1.0));

        auto began = std::chrono::steady_clock::now();
        uint32_t ran = 0;
        for (uint32_t i = 0; i < steps; ++i) {
            brain_begin_step(g.brain);
            g.stepDelta = std::min(m_gameState.m_timeWarp, 1.f) / tps;
            g.skipVisuals = i + 1 < steps;
            g.stepRan = false;
            g.inStep = true;
            GJBaseGameLayer::update(static_cast<float>(g.stepDelta));
            g.inStep = false;
            if (!g.stepRan) {
                brain_undo_step(g.brain);
                break;
            }
            if (!m_player1->m_isDead) {
                auto at = m_player1->getPosition();
                brain_end_step(g.brain, at.x, at.y);
            }
            ++ran;
        }
        g.skipVisuals = false;
        std::chrono::duration<double> took = std::chrono::steady_clock::now() - began;
        brain_measured(g.brain, ran, took.count());

        if (render::active()) render::frame(layer);
    }

    // One update is exactly one step: the game asks here how much time to move.
    double getModifiedDelta(float dt) {
        return g.inStep ? g.stepDelta : GJBaseGameLayer::getModifiedDelta(dt);
    }

    // Keeps track of what's really being held, from the keys themselves.
    void watchFingers() {
        for (auto const& c : m_queuedButtons) {
            brain_fingers(g.brain, static_cast<int>(c.m_button), c.m_isPlayer2, c.m_isPush);
        }
    }

    // Recording and playback meet at the same spot in the step, so they can't be off by one.
    void processQueuedButtons(float dt, bool clearInputQueue) {
        watchFingers();
        if (g.inStep && !g.stepRan) {
            g.stepRan = true;
            Press press;
            while (brain_next_press(g.brain, &press)) {
                g.pressing = true;
                GJBaseGameLayer::handleButton(press.down, press.button, !press.player2);
                g.pressing = false;
            }
        }
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
        // The game may keep a click for a later step. By the last step of a frame, none may be left.
        if (g.inStep && !g.skipVisuals && !m_queuedButtons.empty()) {
            auto left = std::exchange(m_queuedButtons, {});
            for (auto const& c : left) this->handleButton(c.m_isPush, static_cast<int>(c.m_button), !c.m_isPlayer2);
        }
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (!g.pressing && PlayLayer::get()) {
            if (g.mode() == Record && !m_player1->m_isDead) {
                auto step = brain_step(g.brain) + (g.inStep ? 0 : 1);
                brain_pressed(g.brain, step, button, !isPlayer1, down);
                g.unsaved = true;
            }
            else if (g.mode() == Play && g.blockInputs) return;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    // ---------- the pretend player must not touch the real level ----------

    int checkCollisions(PlayerObject* player, float dt, bool ignoreDamage) {
        if (!trajectory::running()) trajectory::sawDeltas(0, dt);
        return GJBaseGameLayer::checkCollisions(player, dt, ignoreDamage);
    }

    bool canBeActivatedByPlayer(PlayerObject* player, EffectGameObject* object) {
        if (!trajectory::running()) return GJBaseGameLayer::canBeActivatedByPlayer(player, object);
        return trajectory::touch(this, player, object);
    }

    // The game flips both players in dual mode, and the other one is real.
    void flipGravity(PlayerObject* player, bool flip, bool noEffects) {
        if (trajectory::running()) player->flipGravity(flip, true);
        else GJBaseGameLayer::flipGravity(player, flip, noEffects);
    }

    void teleportPlayer(TeleportPortalObject* object, PlayerObject* player) {
        if (trajectory::running()) trajectory::teleport(this, object, player);
        else GJBaseGameLayer::teleportPlayer(object, player);
    }

    void playerWillSwitchMode(PlayerObject* player, GameObject* object) {
        if (!trajectory::running()) GJBaseGameLayer::playerWillSwitchMode(player, object);
    }

    void toggleDualMode(GameObject* object, bool dual, PlayerObject* player, bool noEffects) {
        if (!trajectory::running()) GJBaseGameLayer::toggleDualMode(object, dual, player, noEffects);
    }

    void spawnGroup(int group, bool ordered, double delay, std::vector<int> const& remap, int trigger, int control) {
        if (!trajectory::running()) GJBaseGameLayer::spawnGroup(group, ordered, delay, remap, trigger, control);
    }

    void toggleGroupTriggered(int group, bool on, std::vector<int> const& remap, int trigger, int control) {
        if (!trajectory::running()) GJBaseGameLayer::toggleGroupTriggered(group, on, remap, trigger, control);
    }

    void playerTouchedTrigger(PlayerObject* player, EffectGameObject* object) {
        if (!trajectory::running()) GJBaseGameLayer::playerTouchedTrigger(player, object);
    }

    void destroyObject(GameObject* object) {
        if (!trajectory::running()) GJBaseGameLayer::destroyObject(object);
    }

    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (!trajectory::running()) GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }

    int getHitboxTrailMax() {
        return g.hitboxTrail ? g.trailLength : GJBaseGameLayer::getHitboxTrailMax();
    }
};

class $modify(PlayLayer) {
    void updateVisibility(float dt) {
        if (!g.skipVisuals) PlayLayer::updateVisibility(dt);
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (g.skipVisuals) return;
        if (g.hitboxes || g.hitboxTrail) {
            g.assisted = true;
            if (m_debugDrawNode) m_debugDrawNode->setVisible(true);
        }
        if (g.trajectory) {
            g.assisted = true;
            trajectory::draw(this);
        }
        else trajectory::hideLine();
    }

    void playGravityEffect(bool flip) {
        if (!trajectory::running()) PlayLayer::playGravityEffect(flip);
    }

    // The game can start an attempt with a button already down. That's a click too.
    void recordHeldButtons() {
        if (g.mode() != Record) return;
        for (int button = 1; button <= 3; ++button) {
            auto press = [&](bool second, bool down) {
                brain_pressed(g.brain, brain_step(g.brain) + 1, button, second, down);
            };
            bool first = m_player1->m_holdingButtons[button];
            if (m_levelSettings->m_twoPlayerMode) {
                press(false, first);
                press(true, m_player2->m_holdingButtons[button]);
            }
            // In other levels either player's keys move the icon, but they're still recorded apart,
            // because some levels react to player 2's keys.
            else if (!first) {
                press(false, false);
                press(true, false);
            }
            else if (!brain_held(g.brain, button, true)) press(false, true);
        }
    }

    // After a practice fix outside of recording: the checkpoint may hold a button nobody is holding.
    void letGoOfOldButtons() {
        for (int button = 1; button <= 3; ++button) {
            for (bool second : { false, true }) {
                if (second && !m_levelSettings->m_twoPlayerMode) continue;
                auto player = second ? m_player2 : m_player1;
                bool held = brain_finger(g.brain, button, second);
                if (!m_levelSettings->m_twoPlayerMode) held |= brain_finger(g.brain, button, true);
                if (!player->m_holdingButtons[button] || held) continue;
                g.pressing = true;
                this->handleButton(false, button, !second);
                g.pressing = false;
            }
        }
    }

    // The game already knows how to draw hitboxes and their trail. It only needs to be told yes.
    bool shouldDrawDebugHitboxes() { return g.hitboxes || PlayLayer::shouldDrawDebugHitboxes(); }
    bool shouldDrawHitboxTrail() { return g.hitboxTrail || PlayLayer::shouldDrawHitboxTrail(); }
    bool shouldRecordHitboxTrail() { return g.hitboxTrail || PlayLayer::shouldRecordHitboxTrail(); }

    // ---------- attempts and checkpoints ----------

    void resetLevel() {
        if (render::active()) render::finish(); // it died, so the video is over
        // Clicks made while dead would otherwise wait in line and go off after respawning.
        for (auto const& c : m_queuedButtons) {
            brain_fingers(g.brain, static_cast<int>(c.m_button), c.m_isPlayer2, c.m_isPush);
        }
        m_queuedButtons.clear();

        g.loaded = nullptr;
        PlayLayer::resetLevel();

        if (g.practiceFix && g.loaded) {
            if (auto saved = s_saved.find(g.loaded); saved != s_saved.end()) {
                saved->second.first.putInto(m_player1);
                saved->second.second.putInto(m_player2);
                if (g.mode() == Off) letGoOfOldButtons();
            }
        }

        uint64_t seed = 0;
        bool fromCheckpoint = g.loaded != nullptr;
        if (fromCheckpoint && brain_load_checkpoint(g.brain, reinterpret_cast<uint64_t>(g.loaded), &seed)) {
            GameToolbox::fast_srand(seed);
            Press fix;
            while (brain_mismatch(g.brain, &fix)) {
                g.pressing = true;
                this->handleButton(fix.down, fix.button, !fix.player2);
                g.pressing = false;
                brain_pressed(g.brain, brain_step(g.brain) + 1, fix.button, fix.player2, fix.down);
            }
            recordHeldButtons();
            return;
        }
        if (fromCheckpoint && g.mode() == Record) {
            // Never clear a macro because of a checkpoint it doesn't know.
            brain_set_mode(g.brain, Off);
            Notification::create("Recording stopped: that checkpoint is older than it. Your clicks are kept", NotificationIcon::Warning)->show();
            return;
        }
        if (g.mode() == Record) actions::keepBestTry();
        brain_restart(g.brain);
        g.assisted = g.cheating();
        if (g.mode() != Off) GameToolbox::fast_srand(brain_macro_seed(g.brain));
        recordHeldButtons();
    }

    void loadFromCheckpoint(CheckpointObject* checkpoint) {
        g.loaded = checkpoint;
        PlayLayer::loadFromCheckpoint(checkpoint);
    }

    CheckpointObject* createCheckpoint() {
        auto checkpoint = PlayLayer::createCheckpoint();
        if (checkpoint) {
            s_saved.insert_or_assign(checkpoint, BothPlayers { PlayerState(m_player1), PlayerState(m_player2) });
            brain_place_checkpoint(g.brain, reinterpret_cast<uint64_t>(checkpoint), GameToolbox::getfast_srand());
        }
        return checkpoint;
    }

    // Playback died. Was it the bot, or was it recorded that way?
    void explainDeath() {
        auto step = brain_step(g.brain);
        auto drift = brain_drift(g.brain);
        std::string why =
            !drift.checked ? "nothing to compare with" :
            drift.step ? fmt::format("the bot drifted at step {}", drift.step) :
            brain_macro_steps(g.brain) <= step + 1 ? "exact, the recording ends here" :
            "exact until now";
        log::info("Playback died at step {} ({:.2f}%), {} TPS, {} steps checked: {}",
            step, this->getCurrentPercent(), g.currentTps(), drift.checked, why);
        Notification::create(fmt::format("Died at step {}: {}", step, why),
            drift.step ? NotificationIcon::Error : NotificationIcon::Info, 5.f)->show();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (trajectory::running()) {
            if (trajectory::isPretend(player)) trajectory::stopHere();
            return;
        }
        // Safe mode: assisted runs are never saved as progress.
        bool test = m_isTestMode;
        if (g.assisted) m_isTestMode = true;
        bool wasDead = player->m_isDead;
        PlayLayer::destroyPlayer(player, object);
        m_isTestMode = test;
        if (g.mode() == Play && !wasDead && player->m_isDead) explainDeath();
    }

    void levelComplete() {
        bool test = m_isTestMode;
        if (g.assisted) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = test;
        if (g.mode() == Play && !render::active()) {
            auto drift = brain_drift(g.brain);
            if (drift.checked) {
                Notification::create(
                    drift.step ? fmt::format("Drifted at {:.2f}s", drift.step / g.currentTps()) : "Exact match",
                    drift.step ? NotificationIcon::Warning : NotificationIcon::Success
                )->show();
            }
        }
        if (g.mode() == Record) {
            // Stop here, or pressing retry would wipe the finished macro.
            brain_set_mode(g.brain, Off);
            Notification::create("Macro saved as " + actions::backUp(), NotificationIcon::Success)->show();
        }
    }

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        g.updateAudio();
        g.updateFps();
    }

    void onQuit() {
        if (render::active()) render::finish();
        trajectory::clear();
        s_saved.clear();
        actions::backUp();
        brain_forget_checkpoints(g.brain);
        brain_set_mode(g.brain, Off);
        g.stepper = false;
        PlayLayer::onQuit();
        if (auto engine = FMODAudioEngine::sharedEngine(); engine->m_system) {
            FMOD::ChannelGroup* everything = nullptr;
            if (engine->m_system->getMasterChannelGroup(&everything) == FMOD_OK) {
                everything->setPitch(g.audioSpeed ? static_cast<float>(g.currentSpeed()) : 1.f);
                everything->setPaused(false);
            }
        }
    }
};

// ---------- actions ----------

namespace actions {
    asp::fs::Path macros() {
        auto dir = Mod::get()->getConfigDir() / "macros";
        (void)file::createDirectoryAll(dir);
        return dir;
    }

    asp::fs::Path renders() {
        auto dir = Mod::get()->getConfigDir() / "renders";
        (void)file::createDirectoryAll(dir);
        return dir;
    }

    static void say(std::string const& text, NotificationIcon icon) {
        Notification::create(text, icon)->show();
    }

    void start(Mode mode) {
        auto layer = PlayLayer::get();
        if (!layer) return say("Open a level first", NotificationIcon::Error);
        if (mode == Play && !brain_macro_inputs(g.brain)) return say("No macro loaded", NotificationIcon::Error);
        if (mode == Record) {
            backUp(); // a new recording replaces the old one
            g.bestTry = 0;
            auto level = layer->m_level;
            std::string name = level->m_levelName;
            uint32_t seed = std::random_device {}() & 0x7fffffff;
            brain_new_macro(g.brain, g.tps, seed, level->m_levelID.value(), Text(name), level->isPlatformer());
        }
        if (mode == Play) {
            auto level = brain_macro_level(g.brain);
            if (level && level != static_cast<uint32_t>(layer->m_level->m_levelID.value())) {
                say("This macro is from another level", NotificationIcon::Warning);
            }
        }
        brain_set_mode(g.brain, mode);
        g.updateAudio();
        // Start over means from the start: with checkpoints left, the game would respawn at the last
        // one and skip everything before it.
        layer->removeAllCheckpoints();
        // From the pause menu, its own restart button also closes the menu.
        if (auto pause = CCScene::get()->getChildByType<PauseLayer>(0)) pause->onRestartFull(nullptr);
        else layer->resetLevelFromStart();
    }

    void recordFromHere() {
        if (!PlayLayer::get() || g.mode() != Play || render::active()) {
            return say("Press Play first. You can take over anywhere", NotificationIcon::Info);
        }
        g.unsaved = true;
        backUp(); // the part after this is about to be replaced
        brain_record_from_here(g.brain);
        g.unsaved = true;
        say("Recording from here", NotificationIcon::Success);
    }

    void stop() {
        if (render::active()) render::finish();
        brain_set_mode(g.brain, Off);
        g.updateAudio();
    }

    void save(std::string const& name) {
        auto path = (macros() / (name + ".gdr")).string();
        bool ok = brain_macro_inputs(g.brain) && brain_save(g.brain, Text(path));
        if (ok) g.unsaved = false;
        say(ok ? "Saved" : "Couldn't save", ok ? NotificationIcon::Success : NotificationIcon::Error);
    }

    static std::string levelName() {
        std::string name(256, 0);
        name.resize(brain_macro_name(g.brain, name.data(), name.size()));
        for (auto& c : name) if (static_cast<unsigned char>(c) < 32 || std::string_view("\\/:*?\"<>|").contains(c)) c = '_';
        return name.empty() ? "macro" : name;
    }

    std::string backUp() {
        if (!g.unsaved || !brain_macro_inputs(g.brain)) return "";
        auto name = fmt::format("{} {}.gdr", levelName(), std::time(nullptr));
        auto path = (macros() / name).string();
        if (!brain_save(g.brain, Text(path))) return "";
        g.unsaved = false;
        return name;
    }

    void keepBestTry() {
        auto steps = brain_macro_steps(g.brain);
        if (steps <= g.bestTry || !brain_macro_inputs(g.brain)) return;
        auto path = (macros() / (levelName() + " best try.gdr")).string();
        if (brain_save(g.brain, Text(path))) g.bestTry = steps;
    }

    void load(std::string const& name) {
        stop();
        backUp();
        auto path = (macros() / name).string();
        bool ok = brain_load(g.brain, Text(path));
        say(ok ? "Loaded" : "Couldn't read that macro", ok ? NotificationIcon::Success : NotificationIcon::Error);
    }
}

// ---------- keybinds ----------

static void onKey(char const* key, bool repeats, auto action) {
    KeybindSettingPressedEventV3(Mod::get(), key).listen(
        [=](Keybind const&, bool down, bool repeat, double) {
            if (!down || (repeat && !repeats)) return false;
            action();
            return true;
        }
    ).leak();
}

static void flip(char const* setting) {
    Mod::get()->setSettingValue<bool>(setting, !Mod::get()->getSettingValue<bool>(setting));
}

$on_mod(Loaded) {
    g.readSettings();
    // Any setting changed: read them all again. It's rare and takes no time.
    listenForAllSettingChanges([](std::string_view, std::shared_ptr<SettingV3>) {
        g.readSettings();
        g.updateAudio();
        g.updateFps();
    });

    onKey("key-overlay", false, [] { toggleOverlay(); });
    onKey("key-stepper", false, [] {
        if (!PlayLayer::get()) return;
        g.stepper = !g.stepper;
        g.updateAudio();
    });
    onKey("key-step", true, [] { if (g.stepper) brain_ask_step(g.brain); });
    onKey("key-speed", false, [] { g.speedOn = !g.speedOn; g.updateAudio(); });
    onKey("key-trajectory", false, [] { flip("trajectory"); });
    onKey("key-hitboxes", false, [] { flip("hitboxes"); });
}
