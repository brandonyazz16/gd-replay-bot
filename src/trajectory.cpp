#include "bot.hpp"

#include <Geode/modify/PlayerObject.hpp>

using namespace geode::prelude;

// Trajectory: two invisible players copied from the real one. One holds, one lets go, and the
// game's own physics moves them ahead. main.cpp keeps them from touching the real level.

namespace {
    PlayerObject* s_holds = nullptr;
    PlayerObject* s_letsGo = nullptr;
    CCDrawNode* s_line = nullptr;
    PlayLayer* s_layer = nullptr;
    bool s_running = false;
    bool s_stop = false;
    float s_moveDelta = 0;    // what the game passes to the player's update each step
    float s_collideDelta = 0; // and to its collision check

    PlayerObject* makePlayer(PlayLayer* layer) {
        auto player = PlayerObject::create(1, 1, layer, layer->m_objectLayer, true);
        player->setVisible(false);
        layer->m_objectLayer->addChild(player);
        return player;
    }

    void run(PlayLayer* layer, PlayerObject* real, PlayerObject* pretend, bool hold, ccColor4F color) {
        auto state = PlayerCheckpoint::create();
        real->saveToCheckpoint(state);
        pretend->loadFromCheckpoint(state);
        pretend->setVisible(false);
        pretend->m_isDead = false;
        if (hold) pretend->pushButton(PlayerButton::Jump);
        else pretend->releaseButton(PlayerButton::Jump);

        s_stop = false;
        auto from = pretend->getPosition();
        for (int i = 0; i < g.trajectorySteps && !s_stop; ++i) {
            pretend->resetCollisionLog(false);
            pretend->update(s_moveDelta);
            layer->checkCollisions(pretend, s_collideDelta, false);
            auto to = pretend->getPosition();
            s_line->drawSegment(from, to, .6f, color);
            from = to;
        }
        auto box = pretend->getObjectRect();
        CCPoint corners[] {
            { box.getMinX(), box.getMinY() }, { box.getMaxX(), box.getMinY() },
            { box.getMaxX(), box.getMaxY() }, { box.getMinX(), box.getMaxY() }
        };
        s_line->drawPolygon(corners, 4, { 0, 0, 0, 0 }, .5f, color);
    }
}

namespace trajectory {
    bool running() { return s_running; }
    void stopHere() { s_stop = true; }
    bool isPretend(PlayerObject* player) { return player && (player == s_holds || player == s_letsGo); }

    void sawDeltas(float move, float collide) {
        if (move > 0) s_moveDelta = move;
        if (collide > 0) s_collideDelta = collide;
    }

    void clear() {
        // The level owns the nodes and deletes them itself.
        s_holds = s_letsGo = nullptr;
        s_line = nullptr;
        s_layer = nullptr;
    }

    void draw(PlayLayer* layer) {
        if (s_layer != layer) {
            s_layer = layer;
            s_line = CCDrawNode::create();
            layer->m_objectLayer->addChild(s_line, 1000);
            s_holds = makePlayer(layer);
            s_letsGo = makePlayer(layer);
        }
        s_line->clear();
        if (!s_moveDelta || !s_collideDelta || layer->m_player1->m_isDead) return;

        // The preview may not use up the level's random numbers, or macros would desync.
        auto seed = GameToolbox::getfast_srand();
        s_running = true;
        run(layer, layer->m_player1, s_holds, true, { .2f, 1, .2f, 1 });
        run(layer, layer->m_player1, s_letsGo, false, { 1, .2f, .2f, 1 });
        s_running = false;
        GameToolbox::fast_srand(seed);
    }
}

class $modify(PlayerObject) {
    void update(float dt) {
        if (!s_running) trajectory::sawDeltas(dt, 0);
        PlayerObject::update(dt);
    }

    void incrementJumps() {
        if (!s_running) PlayerObject::incrementJumps();
    }
};
