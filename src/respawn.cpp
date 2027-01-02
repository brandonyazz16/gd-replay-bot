#include "bot.hpp"
#include "player_state.hpp"

using namespace geode::prelude;

// Practice checkpoints while a macro is running. The game restores most of the level itself.
// This is the rest: all of both players' physics, and the things the game forgets.
// Without a macro running, practice mode is completely the game's own.

namespace {
    struct Kept {
        PlayerState first, second;
        std::array<float, 2000> variance;
        std::vector<short> places;                 // m_varianceIndex of every object
        std::unordered_map<int, int> items;        // item counts that outlive an attempt
        std::vector<Ref<GameObject>> broken;
    };

    std::unordered_map<CheckpointObject*, std::unique_ptr<Kept>> s_kept;
    std::vector<Ref<GameObject>> s_broken; // blocks broken in this attempt
}

namespace respawn {
    void broke(GameObject* object) {
        if (object) s_broken.push_back(object);
    }

    void startOver() { s_broken.clear(); }

    void forget() {
        s_kept.clear();
        s_broken.clear();
    }

    void keep(PlayLayer* layer, CheckpointObject* checkpoint) {
        std::vector<short> places;
        places.reserve(layer->m_objects->count());
        for (auto object : CCArrayExt<GameObject*>(layer->m_objects)) places.push_back(object->m_varianceIndex);
        s_kept.insert_or_assign(checkpoint, std::make_unique<Kept>(
            PlayerState(layer->m_player1), PlayerState(layer->m_player2),
            layer->m_varianceValues, std::move(places),
            layer->m_effectManager->m_persistentItemCountMap, s_broken
        ));
    }

    void bringBack(PlayLayer* layer, CheckpointObject* checkpoint) {
        auto found = s_kept.find(checkpoint);
        if (found == s_kept.end()) return;
        auto const& kept = *found->second;
        kept.first.putInto(layer->m_player1);
        kept.second.putInto(layer->m_player2);
        layer->m_varianceValues = kept.variance;
        layer->m_effectManager->m_persistentItemCountMap = kept.items;
        size_t i = 0;
        for (auto object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (i >= kept.places.size()) break;
            object->m_varianceIndex = kept.places[i++];
        }
        // Blocks broken before the checkpoint stay broken.
        s_broken = kept.broken;
        for (auto const& object : s_broken) {
            object->m_isDisabled = true;
            object->m_isDisabled2 = true;
            object->setOpacity(0);
        }
    }
}
