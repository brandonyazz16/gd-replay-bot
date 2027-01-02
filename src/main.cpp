#include "bot.hpp"

#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <ctime>
#include <random>

using namespace geode::prelude;

Bot g;

void Bot::readSettings() {
    auto mod = Mod::get();
    tps = mod->getSettingValue<double>("tps");
    if (!steps::anyTps()) tps = std::max(tps, 240.0);
    speed = mod->getSettingValue<double>("speed");
    targetFps = mod->getSettingValue<int64_t>("target-fps");
    audioSpeed = mod->getSettingValue<bool>("audio-speed");
    blockInputs = mod->getSettingValue<bool>("block-inputs");
    fpsBypass = mod->getSettingValue<bool>("fps-bypass");
    fps = mod->getSettingValue<double>("fps");
    catchUp = mod->getSettingValue<bool>("catch-up");
    dynamicUpr = mod->getSettingValue<bool>("dynamic-upr");
    hitboxes = mod->getSettingValue<bool>("hitboxes");
    hitboxTrail = mod->getSettingValue<bool>("hitbox-trail");
    trailLength = mod->getSettingValue<int64_t>("hitbox-trail-length");
}

// Only touches the sound if something has to change, so other mods can have it otherwise.
void Bot::updateAudio() {
    static float s_pitch = 1;
    static bool s_paused = false;
    float pitch = audioSpeed ? static_cast<float>(currentSpeed()) : 1.f;
    bool paused = PlayLayer::get() && (stepper || menuOpen);
    if (pitch == s_pitch && paused == s_paused) return;
    auto engine = FMODAudioEngine::sharedEngine();
    FMOD::ChannelGroup* everything = nullptr;
    if (!engine->m_system || engine->m_system->getMasterChannelGroup(&everything) != FMOD_OK) return;
    if (pitch != s_pitch) everything->setPitch(s_pitch = pitch);
    if (paused != s_paused) everything->setPaused(s_paused = paused);
}

// The FPS bypass. The director keeps the game's own frame rate, so that's what we go back to.
void Bot::updateFps() {
    static bool s_changed = false, s_vsync = false;
    auto app = CCApplication::get();
    if (fpsBypass) {
        if (!s_changed) s_vsync = app->getVerticalSyncEnabled();
        s_changed = true;
        app->toggleVerticalSync(false);
        app->setAnimationInterval(1.0 / fps);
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

// ---------- attempts ----------

static CheckpointObject* s_loaded = nullptr; // the checkpoint this reset came back to

class $modify(PlayLayer) {
    void updateVisibility(float dt) {
        if (!g.skipVisuals) PlayLayer::updateVisibility(dt);
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (g.skipVisuals || !(g.hitboxes || g.hitboxTrail)) return;
        g.assisted = true;
        if (m_debugDrawNode) m_debugDrawNode->setVisible(true);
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

    // The game already knows how to draw hitboxes and their trail. It only needs to be told yes.
    bool shouldDrawDebugHitboxes() { return g.hitboxes || PlayLayer::shouldDrawDebugHitboxes(); }
    bool shouldDrawHitboxTrail() { return g.hitboxTrail || PlayLayer::shouldDrawHitboxTrail(); }
    bool shouldRecordHitboxTrail() { return g.hitboxTrail || PlayLayer::shouldRecordHitboxTrail(); }

    void resetLevel() {
        if (!g.busy()) {
            PlayLayer::resetLevel();
            brain_restart(g.brain);
            g.assisted = g.cheating();
            return;
        }
        // Clicks made while dead would otherwise wait in line and go off after respawning.
        for (auto const& c : m_queuedButtons) {
            brain_fingers(g.brain, static_cast<int>(c.m_button), c.m_isPlayer2, c.m_isPush);
        }
        m_queuedButtons.clear();

        s_loaded = nullptr;
        luck::startAttempt(this); // some triggers already go off inside the reset
        PlayLayer::resetLevel();
        luck::startAttempt(this); // and the reset itself rolls everything again

        if (s_loaded) {
            uint64_t seed = 0;
            if (brain_load_checkpoint(g.brain, reinterpret_cast<uint64_t>(s_loaded), &seed)) {
                respawn::bringBack(this, s_loaded);
                if (!brain_macro_rules(g.brain)) GameToolbox::fast_srand(seed);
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
            if (g.mode() == Record) {
                // Never clear a macro because of a checkpoint it doesn't know.
                brain_set_mode(g.brain, Off);
                actions::say("Recording stopped: that checkpoint is older than it. Your clicks are kept", NotificationIcon::Warning);
                return;
            }
        }
        if (g.mode() == Record) actions::keepBestTry();
        respawn::startOver();
        brain_restart(g.brain);
        g.assisted = true;
        recordHeldButtons();
    }

    void loadFromCheckpoint(CheckpointObject* checkpoint) {
        s_loaded = checkpoint;
        PlayLayer::loadFromCheckpoint(checkpoint);
    }

    CheckpointObject* createCheckpoint() {
        if (!g.busy()) return PlayLayer::createCheckpoint();
        // Making one can use up some of the level's random numbers. The macro's own run won't.
        auto variance = m_varianceValues;
        auto seed = GameToolbox::getfast_srand();
        auto checkpoint = PlayLayer::createCheckpoint();
        m_varianceValues = variance;
        GameToolbox::fast_srand(seed);
        if (checkpoint) {
            respawn::keep(this, checkpoint);
            brain_place_checkpoint(g.brain, reinterpret_cast<uint64_t>(checkpoint), seed);
        }
        return checkpoint;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        // Safe mode: assisted runs are never saved as progress.
        bool test = m_isTestMode;
        if (g.assisted) m_isTestMode = true;
        bool wasDead = player->m_isDead;
        PlayLayer::destroyPlayer(player, object);
        m_isTestMode = test;
        if (g.mode() == Play && !wasDead && player->m_isDead) actions::report(this, false);
    }

    void levelComplete() {
        bool test = m_isTestMode;
        if (g.assisted) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = test;
        if (g.mode() == Play) actions::report(this, true);
        if (g.mode() == Record) {
            // Stop here, or pressing retry would wipe the finished macro.
            brain_set_mode(g.brain, Off);
            actions::say("Macro saved as " + actions::backUp(), NotificationIcon::Success);
        }
    }

    void onQuit() {
        actions::backUp();
        respawn::forget();
        brain_forget_checkpoints(g.brain);
        brain_set_mode(g.brain, Off);
        g.stepper = false;
        steps::release();
        PlayLayer::onQuit();
        g.updateAudio();
    }
};

// ---------- actions ----------

namespace actions {
    asp::fs::Path macros() {
        auto dir = Mod::get()->getConfigDir() / "macros";
        (void)file::createDirectoryAll(dir);
        return dir;
    }

    void say(std::string const& text, NotificationIcon icon, float time) {
        Notification::create(text, icon, time)->show();
    }

    // ---------- the proof ----------

    std::string verdict() {
        static constexpr std::array WHAT {
            "x position", "y position", "y speed", "x speed", "rotation"
        };
        auto d = brain_drift(g.brain);
        if (!d.checked) return "nothing to compare with";
        if (d.step) {
            return fmt::format("went wrong at step {}: player {}'s {} was {:.6f} and is now {:.6f}",
                d.step, d.what / 5 + 1, WHAT[d.what % 5], d.was, d.now);
        }
        auto text = fmt::format("exact for all {} steps", d.checked);
        if (d.turnStep) text += fmt::format(" (only the rotation was off, from step {})", d.turnStep);
        return text;
    }

    static asp::fs::Path reportFile() { return Mod::get()->getConfigDir() / "report.txt"; }

    void report(PlayLayer* layer, bool finished) {
        auto d = brain_drift(g.brain);
        auto step = brain_step(g.brain);
        bool planned = !finished && !d.step && d.checked && brain_macro_steps(g.brain) <= step + 1;
        auto how = finished ? std::string("Finished") :
            fmt::format("Died at {:.2f}%{}", layer->getCurrentPercent(), planned ? ", where the recording ends" : "");
        auto what = verdict();
        std::string name = layer->m_level->m_levelName;
        auto line = fmt::format("{} | {} ({}) | {} at step {} | {} | {:g} TPS, {} clicks, luck rules {}, seed {}{}\n",
            Mod::get()->getVersion().toVString(), name, layer->m_level->m_levelID.value(), how, step, what,
            g.currentTps(), brain_macro_inputs(g.brain), brain_macro_rules(g.brain), brain_macro_seed(g.brain),
            layer->m_isPracticeMode ? ", practice" : "");
        log::info("{}", line);
        auto old = file::readString(reportFile()).unwrapOr("");
        if (old.size() > 20000) old.erase(0, old.size() - 20000);
        (void)file::writeString(reportFile(), old + line);
        say(how + ": " + what, d.step ? NotificationIcon::Error : d.checked ? NotificationIcon::Success : NotificationIcon::Info, 5.f);
    }

    void copyReport() {
        auto text = file::readString(reportFile()).unwrapOr("");
        if (text.empty()) return say("Play a macro first", NotificationIcon::Info);
        clipboard::write(text);
        say("Copied. Paste it to Claude", NotificationIcon::Success);
    }

    void start(Mode mode) {
        auto layer = PlayLayer::get();
        if (!layer) return say("Open a level first", NotificationIcon::Error);
        if (mode == Play && brain_macro_tps(g.brain) < 240 && !steps::anyTps()) {
            return say("This macro needs less than 240 TPS, which doesn't work on your game version", NotificationIcon::Error);
        }
        if (mode == Play && !brain_macro_inputs(g.brain)) return say("No macro loaded", NotificationIcon::Error);
        if (mode == Record) {
            backUp(); // a new recording replaces the old one
            g.bestTry = 0;
            auto level = layer->m_level;
            std::string name = level->m_levelName;
            uint32_t seed = (std::random_device {}() & 0x7ffffffe) + 1; // never 0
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
        if (!PlayLayer::get() || g.mode() != Play) {
            return say("Press Play first. You can take over anywhere", NotificationIcon::Info);
        }
        g.unsaved = true;
        backUp(); // the part after this is about to be replaced
        brain_record_from_here(g.brain);
        g.unsaved = true;
        say("Recording from here", NotificationIcon::Success);
    }

    void stop() {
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
    onKey("key-hitboxes", false, [] { flip("hitboxes"); });
}
