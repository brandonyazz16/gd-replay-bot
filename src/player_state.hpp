#pragma once
#include <Geode/Geode.hpp>

// An exact copy of a player's physics, used by the practice fix and the trajectory.
struct PlayerState {
    // One member per line of player_state.inc, with the same name and type as in the game.
#define FIELD(name) decltype(PlayerObject::name) name;
#include "player_state.inc"
#undef FIELD

    explicit PlayerState(PlayerObject* player) :
#define FIELD(name) name(player->name),
#include "player_state.inc"
#undef FIELD
        m_end(0) {}

    void putInto(PlayerObject* player) const {
#define FIELD(field) player->field = field;
#include "player_state.inc"
#undef FIELD
    }

private:
    int m_end;
};
