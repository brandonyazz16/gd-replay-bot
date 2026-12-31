#include "bot.hpp"
#include "player_state.hpp"

#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/RingObject.hpp>

using namespace geode::prelude;

// Trajectory: invisible copies of the player. One holds, one lets go, and the game's own physics
// moves them ahead, through orbs, pads and portals. The hooks here and in main.cpp make sure they
// never change anything in the real level.

namespace {
    // For one real player.
    struct Preview {
        PlayerObject* holds = nullptr;
        PlayerObject* letsGo = nullptr;
    };

    Preview s_previews[2];
    CCDrawNode* s_line = nullptr;
    PlayLayer* s_layer = nullptr;
    PlayerObject* s_real = nullptr;            // whose future is being drawn
    std::unordered_set<GameObject*> s_used;    // what this preview has already gone through
    bool s_running = false;
    bool s_stop = false;
    float s_moveDelta = 0;    // what the game passes to the player's update each step
    float s_collideDelta = 0; // and to its collision check

    PlayerObject* makePlayer(PlayLayer* layer) {
        auto player = PlayerObject::create(1, 1, layer, layer->m_objectLayer, true);
        layer->m_objectLayer->addChild(player);
        return player;
    }

    // Trails and particles live outside the player, so hiding the player isn't enough.
    void hide(PlayerObject* player) {
        player->setVisible(false);
        player->m_playEffects = false;
        if (player->m_regularTrail) player->m_regularTrail->setVisible(false);
        if (player->m_shipStreak) player->m_shipStreak->setVisible(false);
        if (player->m_waveTrail) {
            player->m_waveTrail->reset();
            player->m_waveTrail->setVisible(false);
        }
        for (auto particles : CCArrayExt<CCNode*>(player->m_particleSystems)) particles->setVisible(false);
    }

    void run(PlayLayer* layer, PlayerObject* pretend, bool hold, ccColor4F color) {
        auto checkpoint = PlayerCheckpoint::create();
        s_real->saveToCheckpoint(checkpoint);
        pretend->loadFromCheckpoint(checkpoint);
        PlayerState(s_real).putInto(pretend);
        pretend->m_isDead = false;
        hide(pretend);

        // Already doing it? Then carry on: pressing again would be another click.
        bool holding = s_real->m_holdingButtons[static_cast<int>(PlayerButton::Jump)];
        if (hold && !holding) pretend->pushButton(PlayerButton::Jump);
        if (!hold && holding) pretend->releaseButton(PlayerButton::Jump);

        s_stop = false;
        s_used.clear();
        auto portalY = layer->m_gameState.m_portalY;
        auto from = pretend->getPosition();
        for (int i = 0; i < g.trajectorySteps && !s_stop; ++i) {
            pretend->resetCollisionLog(false);
            pretend->update(s_moveDelta);
            layer->checkCollisions(pretend, s_collideDelta, false);
            auto to = pretend->getPosition();
            // A teleport is a jump, not a path.
            if (from.getDistance(to) < 60) s_line->drawSegment(from, to, .6f, color);
            from = to;
        }
        layer->m_gameState.m_portalY = portalY;

        auto box = pretend->getObjectRect();
        CCPoint corners[] {
            { box.getMinX(), box.getMinY() }, { box.getMaxX(), box.getMinY() },
            { box.getMaxX(), box.getMaxY() }, { box.getMinX(), box.getMaxY() }
        };
        s_line->drawPolygon(corners, 4, { 0, 0, 0, 0 }, .5f, color);

        // The game notes what each player touched. Remove the pretend player's notes.
        std::erase_if(layer->m_gameState.m_activatedObjectIDs, [id = pretend->m_uniqueID](auto const& note) {
            return note.first.second == id;
        });
    }

    void leaveMode(PlayerObject* p) {
        if (p->m_isShip) p->toggleFlyMode(false, true);
        if (p->m_isBird) p->toggleBirdMode(false, true);
        if (p->m_isBall) p->toggleRollMode(false, true);
        if (p->m_isDart) p->toggleDartMode(false, true);
        if (p->m_isRobot) p->toggleRobotMode(false, true);
        if (p->m_isSpider) p->toggleSpiderMode(false, true);
        if (p->m_isSwing) p->toggleSwingMode(false, true);
    }

    // Portals change the camera, music and level too, so only their effect on the player is
    // done here. Returns false if it isn't a portal.
    bool portal(GJBaseGameLayer* layer, PlayerObject* p, GameObject* object) {
        using enum GameObjectType;
        auto mode = [&](auto toggle) {
            layer->m_gameState.m_portalY = layer->getTargetFlyCameraY(object); // where the floor and ceiling go
            leaveMode(p);
            (p->*toggle)(true, true);
            hide(p);
        };
        switch (object->m_objectType) {
            case InverseGravityPortal: p->flipGravity(true, true); break;
            case NormalGravityPortal: p->flipGravity(false, true); break;
            case GravityTogglePortal: p->flipGravity(!p->m_isUpsideDown, true); break;
            case CubePortal: leaveMode(p); hide(p); break;
            case ShipPortal: mode(&PlayerObject::toggleFlyMode); break;
            case BallPortal: mode(&PlayerObject::toggleRollMode); break;
            case UfoPortal: mode(&PlayerObject::toggleBirdMode); break;
            case WavePortal: mode(&PlayerObject::toggleDartMode); break;
            case RobotPortal: mode(&PlayerObject::toggleRobotMode); break;
            case SpiderPortal: mode(&PlayerObject::toggleSpiderMode); break;
            case SwingPortal: mode(&PlayerObject::toggleSwingMode); break;
            case RegularSizePortal: p->togglePlayerScale(false, true); break;
            case MiniSizePortal: p->togglePlayerScale(true, true); break;
            case TeleportPortal:
                trajectory::teleport(layer, static_cast<TeleportPortalObject*>(object), p);
                break;
            default:
                switch (object->m_objectID) {
                    case 200: p->updateTimeMod(.7f, true); break;
                    case 201: p->updateTimeMod(.9f, true); break;
                    case 202: p->updateTimeMod(1.1f, true); break;
                    case 203: p->updateTimeMod(1.3f, true); break;
                    case 1334: p->updateTimeMod(1.6f, true); break;
                    default: return false;
                }
        }
        return true;
    }

    bool isPadOrOrb(GameObjectType type) {
        using enum GameObjectType;
        switch (type) {
            case YellowJumpPad: case PinkJumpPad: case RedJumpPad: case GravityPad: case SpiderPad:
            case YellowJumpRing: case PinkJumpRing: case RedJumpRing: case GravityRing: case GreenRing:
            case DropRing: case CustomRing: case DashRing: case GravityDashRing: case SpiderOrb: case TeleportOrb:
                return true;
            default: return false;
        }
    }
}

namespace trajectory {
    bool running() { return s_running; }
    void stopHere() { s_stop = true; }

    bool isPretend(PlayerObject* player) {
        for (auto const& p : s_previews) if (player && (player == p.holds || player == p.letsGo)) return true;
        return false;
    }

    void sawDeltas(float move, float collide) {
        if (move > 0) s_moveDelta = move;
        if (collide > 0) s_collideDelta = collide;
    }

    void used(GameObject* object) { s_used.insert(object); }

    // The pretend player touched something. True lets the game's own code act on it.
    bool touch(GJBaseGameLayer* layer, PlayerObject* player, EffectGameObject* object) {
        if (s_used.contains(object) || object->hasBeenActivatedByPlayer(s_real)) return false;
        if (portal(layer, player, object)) {
            s_used.insert(object);
            return false;
        }
        return isPadOrOrb(object->m_objectType);
    }

    void teleport(GJBaseGameLayer* layer, TeleportPortalObject* from, PlayerObject* player) {
        s_used.insert(from);
        auto to = layer->getPortalTarget(from);
        auto at = layer->getPortalTargetPos(from, to, player);
        auto now = player->getPosition();
        if (from->m_ignoreX) at.x = now.x;
        if (from->m_ignoreY) at.y = now.y;
        player->setPosition(at);
        player->m_wasTeleported = true;
    }

    void clear() {
        // The level owns the nodes and deletes them itself.
        s_previews[0] = s_previews[1] = {};
        s_line = nullptr;
        s_layer = nullptr;
        s_real = nullptr;
        s_used.clear();
    }

    void draw(PlayLayer* layer) {
        if (s_layer != layer) {
            clear();
            s_layer = layer;
            s_line = CCDrawNode::create();
            layer->m_objectLayer->addChild(s_line, 1000);
        }
        s_line->clear();
        s_line->setVisible(true);
        if (!s_moveDelta || !s_collideDelta) return;

        // The preview may not use up the level's random numbers, or macros would desync.
        auto seed = GameToolbox::getfast_srand();
        s_running = true;
        int players = layer->m_gameState.m_isDualMode ? 2 : 1;
        for (int i = 0; i < players; ++i) {
            s_real = i ? layer->m_player2 : layer->m_player1;
            if (s_real->m_isDead) continue;
            auto& preview = s_previews[i];
            if (!preview.holds) preview = { makePlayer(layer), makePlayer(layer) };
            run(layer, preview.holds, true, { .2f, 1, .2f, 1 });
            run(layer, preview.letsGo, false, { 1, .2f, .2f, 1 });
        }
        s_running = false;
        GameToolbox::fast_srand(seed);
    }

    void hideLine() {
        if (s_line) s_line->setVisible(false);
    }
}

// ---------- the pretend player makes no jumps, circles, flashes or sounds ----------

class $modify(PlayerObject) {
    void update(float dt) {
        if (!s_running) trajectory::sawDeltas(dt, 0);
        PlayerObject::update(dt);
    }
    void incrementJumps() { if (!s_running) PlayerObject::incrementJumps(); }
    void playBumpEffect(int type, GameObject* object) { if (!s_running) PlayerObject::playBumpEffect(type, object); }
    void playSpiderDashEffect(CCPoint from, CCPoint to) { if (!s_running) PlayerObject::playSpiderDashEffect(from, to); }
    void spawnCircle() { if (!s_running) PlayerObject::spawnCircle(); }
    void spawnDualCircle() { if (!s_running) PlayerObject::spawnDualCircle(); }
    void spawnScaleCircle() { if (!s_running) PlayerObject::spawnScaleCircle(); }
    void spawnPortalCircle(ccColor3B color, float radius) {
        if (!s_running) PlayerObject::spawnPortalCircle(color, radius);
    }
};

class $modify(RingObject) {
    void spawnCircle() { if (!s_running) RingObject::spawnCircle(); }
    void triggerActivated(float x) { if (!s_running) RingObject::triggerActivated(x); }
    void powerOnObject(int state) { if (!s_running) RingObject::powerOnObject(state); }
};

class $modify(EnhancedGameObject) {
    void activatedByPlayer(PlayerObject* player) {
        if (s_running) trajectory::used(this);
        else EnhancedGameObject::activatedByPlayer(player);
    }
};

class $modify(EffectGameObject) {
    void triggerObject(GJBaseGameLayer* layer, int id, std::vector<int> const* remap) {
        if (!s_running) EffectGameObject::triggerObject(layer, id, remap);
    }
};
