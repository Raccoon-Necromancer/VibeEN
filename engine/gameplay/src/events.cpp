#include <rccfrg/gameplay/events.hpp>

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/gameplay/game_state.hpp>

#include <array>

namespace rccfrg::gameplay {

std::span<const core::TypeInfo* const> engineEvents() {
    static const std::array<const core::TypeInfo*, 26> kEvents = {
        &core::typeInfo<FrameInfo>(),
        &core::typeInfo<MapEntered>(),
        &core::typeInfo<MapLeft>(),
        &core::typeInfo<BattleStartInfo>(),
        &core::typeInfo<BattleEndInfo>(),
        &core::typeInfo<EnemyKilled>(),
        &core::typeInfo<ActorDamaged>(),
        &core::typeInfo<ItemGained>(),
        &core::typeInfo<GoldChanged>(),
        &core::typeInfo<SwitchChanged>(),
        &core::typeInfo<VariableChanged>(),
        &core::typeInfo<SettingsChanged>(),
        &core::typeInfo<GameSaved>(),
        &core::typeInfo<GameLoaded>(),
        &core::typeInfo<core::ResourceReloaded>(),
        &core::typeInfo<WindowResized>(),
        &core::typeInfo<WeatherChanged>(),
        &core::typeInfo<HourChanged>(),
        &core::typeInfo<DayChanged>(),
        &core::typeInfo<audio::MusicChanged>(), // события звука (M15a) — модуль Аудио
        &core::typeInfo<audio::JingleEnded>(),
        &core::typeInfo<BattleSound>(),
        &core::typeInfo<BattleMusic>(),
        &core::typeInfo<DeviceChanged>(), // M16d
        &core::typeInfo<TextEntered>(), // M16d
        &core::typeInfo<RumbleRequested>(), // M16e
    };
    return kEvents;
}

void registerEvents(core::EventBus& bus) {
    for (const core::TypeInfo* type : engineEvents()) {
        bus.registerEvent(*type);
        core::types().add(*type);
    }
    core::types().add<GameState>();
}

} // namespace rccfrg::gameplay
