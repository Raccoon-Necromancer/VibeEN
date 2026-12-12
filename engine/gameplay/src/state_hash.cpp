#include <rccfrg/gameplay/map_scene.hpp>
#include <rccfrg/gameplay/state_hash.hpp>

namespace rccfrg::gameplay {

const char* hashPartName(HashPart part) noexcept {
    switch (part) {
    case HashPart::State:
        return "состояние игры";
    case HashPart::Party:
        return "партия";
    case HashPart::Map:
        return "мир карты";
    case HashPart::Random:
        return "генераторы";
    case HashPart::Count:
        break;
    }
    return "?";
}

StateHash hashState(const GameState& state, const MapScene* map, const core::RandomState& pluginRandom) {
    StateHash hash;
    {
        StateHasher h;
        h.add(state.switches());
        h.add(state.variables());
        h.add(state.selfSwitches());
        h.add(state.gold());
        for (std::size_t kind = 0; kind < data::kItemKindCount; ++kind) {
            h.add(state.items(static_cast<data::ItemKind>(kind)));
        }
        h.add(state.menuEnabled());
        h.add(state.saveEnabled());
        h.add(static_cast<std::uint64_t>(state.playFrames()));
        h.add(static_cast<std::uint64_t>(state.steps()));
        h.add(state.battleCount());
        h.add(state.clock());
        h.add(state.actorNames());
        hash.parts[static_cast<std::size_t>(HashPart::State)] = h.value();
    }
    {
        StateHasher h;
        h.add(state.party());
        h.add(state.actors());
        hash.parts[static_cast<std::size_t>(HashPart::Party)] = h.value();
    }
    {
        StateHasher h;
        if (map != nullptr) {
            map->hashWorld(h);
            hash.parts[static_cast<std::size_t>(HashPart::Map)] = h.value();
        }
    }
    {
        StateHasher h;
        if (map != nullptr) {
            map->hashRandom(h);
        }
        h.add(pluginRandom);
        hash.parts[static_cast<std::size_t>(HashPart::Random)] = h.value();
    }
    return hash;
}

} // namespace rccfrg::gameplay
