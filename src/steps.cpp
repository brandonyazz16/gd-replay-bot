#include "bot.hpp"

#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <chrono>

using namespace geode::prelude;

// The physics steps. While the bot is driving, one update of the game is exactly one step of
// exactly 1/TPS seconds. Everything else about the level stays the game's own code.
//
// The game works out how many steps to cut an update into: round(time * 240), and at least 1.
// That's already 1 for short steps. For less than 240 TPS it would be more, so the number is
// replaced while the bot is driving, and put back right after.

namespace {
    uint32_t s_count = 1;
    Patch* s_patch = nullptr;
    bool s_taken = false;
    bool s_between = false, s_on = false; // the game's own click options, to put back

    // GJBaseGameLayer::update, where the number of steps goes into edi:
    // the last 12 bytes of that are replaced with "mov rcx, &s_count; mov edi, [rcx]".
    constexpr uintptr_t COUNT_AT = 0x340915;
    constexpr size_t COUNT_SIZE = 12;
    // It has to end in "cvttss2si edi, xmm1", or this isn't the code we think it is.
    constexpr std::array<uint8_t, 4> COUNT_END { 0xf3, 0x0f, 0x2c, 0xf9 };

    // Only once, the first time anyone asks. Files load in no particular order.
    void preparePatch() {
        static bool s_done = false;
        if (std::exchange(s_done, true)) return;
        auto at = reinterpret_cast<uint8_t*>(base::get() + COUNT_AT);
        if (!std::equal(COUNT_END.begin(), COUNT_END.end(), at + COUNT_SIZE - COUNT_END.size())) {
            log::warn("The game's step code looks different, so TPS can't go below 240");
            return;
        }
        ByteVector bytes { 0x48, 0xb9, 0, 0, 0, 0, 0, 0, 0, 0, 0x8b, 0x39 };
        auto count = &s_count;
        std::memcpy(bytes.data() + 2, &count, sizeof(count));
        auto patch = Mod::get()->patch(at, bytes);
        if (!patch) {
            log::warn("Couldn't change the step count: {}", patch.unwrapErr());
            return;
        }
        s_patch = patch.unwrap();
        (void)s_patch->disable();
    }

    void take(GJBaseGameLayer* layer) {
        if (!s_taken) {
            s_taken = true;
            s_between = layer->m_clickBetweenSteps;
            s_on = layer->m_clickOnSteps;
            if (s_patch) (void)s_patch->enable();
        }
        // These cut steps in half or move clicks between them. Ours are exact already.
        layer->m_clickBetweenSteps = false;
        layer->m_clickOnSteps = false;
        layer->m_extraDelta = 0;
    }

    Sample look(GJBaseGameLayer* layer) {
        auto one = [](PlayerObject* p) {
            auto at = p->getPosition();
            return PlayerSample { at.x, at.y, p->m_yVelocity, p->m_platformerXVelocity, p->getRotation() };
        };
        Sample now {};
        now.players[0] = one(layer->m_player1);
        if (layer->m_gameState.m_isDualMode) now.players[1] = one(layer->m_player2);
        return now;
    }
}

namespace steps {
    bool anyTps() {
        preparePatch();
        return s_patch != nullptr;
    }

    void release() {
        if (!s_taken) return;
        s_taken = false;
        if (s_patch) (void)s_patch->disable();
        if (auto layer = PlayLayer::get()) {
            layer->m_clickBetweenSteps = s_between;
            layer->m_clickOnSteps = s_on;
            layer->m_extraDelta = 0;
        }
    }
}

class $modify(CCScheduler) {
    void update(float dt) {
        g.frameTime = dt;
        auto speed = g.currentSpeed();
        CCScheduler::update(speed == 1 ? dt : static_cast<float>(dt * speed));
    }
};

class $modify(GJBaseGameLayer) {
    void update(float dt) {
        auto layer = PlayLayer::get();
        if (!layer || static_cast<GJBaseGameLayer*>(layer) != this) {
            steps::release();
            return GJBaseGameLayer::update(dt);
        }
        if (g.menuOpen) {
            // Forget presses, but not releases, or a button could get stuck down.
            std::erase_if(m_queuedButtons, [](PlayerButtonCommand const& c) { return c.m_isPush; });
            return;
        }
        if (g.cheating()) g.assisted = true;
        if (!g.driving()) {
            steps::release();
            return GJBaseGameLayer::update(dt);
        }
        take(this);
        // The game waits a moment after unpausing.
        if (m_resumeTimer > 0) {
            --m_resumeTimer;
            return;
        }

        // Time Warp: slow motion makes the steps shorter, fast motion runs more of them.
        double warp = m_gameState.m_timeWarp > 0 ? m_gameState.m_timeWarp : 1.0;
        double tps = g.currentTps();
        ClockSettings clock { tps, g.targetFps, g.catchUp, g.dynamicUpr, g.stepper };
        auto count = brain_steps(g.brain, &clock, g.frameTime, g.currentSpeed() * std::max(warp, 1.0));

        auto began = std::chrono::steady_clock::now();
        uint32_t ran = 0;
        while (ran < count) {
            brain_begin_step(g.brain);
            luck::startStep(brain_step(g.brain));
            // Looked up again every step: a trigger may have just changed it.
            float now = m_gameState.m_timeWarp;
            g.stepDelta = (now > 0 ? std::min(now, 1.f) : 1.0) / tps;
            g.skipVisuals = ran + 1 < count;
            g.stepRan = false;
            g.inStep = true;
            GJBaseGameLayer::update(static_cast<float>(g.stepDelta));
            g.inStep = false;
            if (!g.stepRan) { // paused, or the level hasn't started yet
                brain_undo_step(g.brain);
                break;
            }
            if (!m_player1->m_isDead) {
                auto now = look(this);
                brain_end_step(g.brain, &now);
            }
            ++ran;
        }
        g.skipVisuals = false;
        std::chrono::duration<double> took = std::chrono::steady_clock::now() - began;
        brain_measured(g.brain, ran, took.count());
    }

    // The game asks here how much time this update covers.
    double getModifiedDelta(float dt) {
        return g.inStep ? g.stepDelta : GJBaseGameLayer::getModifiedDelta(dt);
    }

    // Recording and playback meet at the same spot in the step, so they can't be off by one.
    void processQueuedButtons(float dt, bool clearInputQueue) {
        // What's really being held, from the keys themselves.
        for (auto const& c : m_queuedButtons) {
            brain_fingers(g.brain, static_cast<int>(c.m_button), c.m_isPlayer2, c.m_isPush);
        }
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
        if (!g.pressing && g.busy() && PlayLayer::get()) {
            if (g.mode() == Record && !m_player1->m_isDead) {
                auto step = brain_step(g.brain) + (g.inStep ? 0 : 1);
                brain_pressed(g.brain, step, button, !isPlayer1, down);
                g.unsaved = true;
            }
            else if (g.mode() == Play && g.blockInputs) return;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void destroyObject(GameObject* object) {
        if (g.busy()) respawn::broke(object);
        GJBaseGameLayer::destroyObject(object);
    }

    int getHitboxTrailMax() {
        return g.hitboxTrail ? g.trailLength : GJBaseGameLayer::getHitboxTrailMax();
    }
};
