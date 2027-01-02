#include "bot.hpp"

using namespace geode::prelude;

// Everything random, made the same on every attempt of a macro.
//
// A level rolls dice in several places: the game's own fast random (Random triggers, spawn
// delays), C's rand() (random teleports, shakes), and a table of 2000 numbers for triggers with
// a +- value. All of them start over from the macro's seed on every step. That way it doesn't
// matter what rolled before, and a respawn can't put them out of order.

namespace {
    // splitmix64: turns numbers that are close together into ones that have nothing in common.
    uint64_t mix(uint64_t n) {
        n += 0x9e3779b97f4a7c15;
        n = (n ^ n >> 30) * 0xbf58476d1ce4e5b9;
        n = (n ^ n >> 27) * 0x94d049bb133111eb;
        return n ^ n >> 31;
    }

    // The same rand() the game calls. Ours could be another copy with its own numbers.
    void seedC(uint32_t seed) {
        using Seed = void(__cdecl*)(unsigned int);
        static auto s_seed = reinterpret_cast<Seed>(GetProcAddress(GetModuleHandleA("ucrtbase.dll"), "srand"));
        if (s_seed) s_seed(seed);
        else std::srand(seed);
    }

    bool locked() { return g.busy() && brain_macro_rules(g.brain) >= 1; }
}

namespace luck {
    void startStep(uint32_t step) {
        if (!locked()) return;
        uint64_t n = mix(mix(brain_macro_seed(g.brain)) ^ step);
        GameToolbox::fast_srand(n);
        seedC(static_cast<uint32_t>(n >> 32));
    }

    void startAttempt(PlayLayer* layer) {
        if (!g.busy()) return;
        uint64_t seed = brain_macro_seed(g.brain);
        if (!locked()) {
            // How 0.7 and most other bots do it.
            GameToolbox::fast_srand(seed);
            return;
        }
        layer->m_randomSeed = seed;
        layer->m_replayRandSeed = seed;
        uint64_t n = mix(~seed);
        for (auto& value : layer->m_varianceValues) {
            n = mix(n);
            value = static_cast<float>(static_cast<double>(n >> 40) / (1 << 23) - 1.0); // -1 to 1
        }
        // Which of those numbers each object uses. It reads the next few as well.
        uint64_t place = 0;
        for (auto object : CCArrayExt<GameObject*>(layer->m_objects)) {
            object->m_varianceIndex = static_cast<short>(mix(seed + ++place) % (layer->m_varianceValues.size() - 8));
        }
        startStep(0);
    }
}
