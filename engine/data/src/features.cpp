#include <rccfrg/data/features.hpp>

#include <algorithm>

namespace rccfrg::data {

namespace {

using A = FeatureArea;

constexpr std::string_view kBattleCommands[] = {"battle", "enemy-escape"};
constexpr std::string_view kDayTimeCommands[] = {"time"};
constexpr std::string_view kSavesCommands[] = {"save-menu", "save-access"};
constexpr std::string_view kPluginsCommands[] = {"plugin"};
constexpr std::string_view kParticlesCommands[] = {"particles"};
constexpr std::string_view kWeatherCommands[] = {"weather"};
constexpr std::string_view kScreenEffectsCommands[] = {"screen-tone", "screen-flash", "screen-effect"};
constexpr std::string_view kLightingCommands[] = {"light"};
constexpr std::string_view kParallaxCommands[] = {"parallax"};
constexpr std::string_view kShadersCommands[] = {"screen-filter"};

// Порядок — разделы «Возможности» окон: «Геймплей», «Технологии», «Графика».
constexpr FeatureInfo kFeatures[] = {
    {"battle", A::Gameplay, &Features::battle, kFeaturesApiLevel, kBattleCommands, {}},
    {"encounters", A::Gameplay, &Features::encounters, kFeaturesApiLevel, {}, "battle"},
    {"dash", A::Gameplay, &Features::dash, kFeaturesApiLevel, {}, {}},
    {"dayTime", A::Gameplay, &Features::dayTime, kFeaturesApiLevel, kDayTimeCommands, {}},
    {"saves", A::Gameplay, &Features::saves, kFeaturesApiLevel, kSavesCommands, {}},
    {"autosave", A::Gameplay, &Features::autosave, kFeaturesApiLevel, {}, "saves"},
    {"menuItems", A::Gameplay, &Features::menuItems, kFeaturesApiLevel, {}, {}},
    {"menuSkills", A::Gameplay, &Features::menuSkills, kFeaturesApiLevel, {}, {}},
    {"menuEquipment", A::Gameplay, &Features::menuEquipment, kFeaturesApiLevel, {}, {}},
    {"menuStatus", A::Gameplay, &Features::menuStatus, kFeaturesApiLevel, {}, {}},
    {"menuFormation", A::Gameplay, &Features::menuFormation, kFeaturesApiLevel, {}, {}},
    {"plugins", A::Technology, &Features::plugins, kFeaturesApiLevel, kPluginsCommands, {}},
    {"virtualGamepad", A::Technology, &Features::virtualGamepad, kFeaturesApiLevel, {}, {}},
    {"debugPanel", A::Technology, &Features::debugPanel, kFeaturesApiLevel, {}, {}},
    {"particles", A::Graphics, &Features::particles, kFeaturesApiLevel, kParticlesCommands, {}},
    {"weather", A::Graphics, &Features::weather, kFeaturesApiLevel, kWeatherCommands, {}},
    {"screenEffects", A::Graphics, &Features::screenEffects, kFeaturesApiLevel, kScreenEffectsCommands, {}},
    {"lighting", A::Graphics, &Features::lighting, kFeaturesApiLevel, kLightingCommands, {}},
    {"parallax", A::Graphics, &Features::parallax, kFeaturesApiLevel, kParallaxCommands, {}},
    // Фильтры и материалы — шейдеры плагинов: без плагинов их нет.
    {"pluginShaders", A::Graphics, &Features::pluginShaders, kFeaturesApiLevel, kShadersCommands, "plugins"},
    {"saveThumbnails", A::Graphics, &Features::saveThumbnails, kFeaturesApiLevel, {}, "saves"},
    {"dissolve", A::Graphics, &Features::dissolve, kFeaturesApiLevel, {}, {}},
};

constexpr std::string_view kAreaIds[] = {"gameplay", "technology", "graphics"};

} // namespace

std::span<const FeatureInfo> featureTable() noexcept {
    return kFeatures;
}

const FeatureInfo* findFeature(std::string_view id) noexcept {
    for (const FeatureInfo& info : kFeatures) {
        if (info.id == id) {
            return &info;
        }
    }
    return nullptr;
}

std::string_view featureAreaId(FeatureArea area) noexcept {
    return kAreaIds[static_cast<std::size_t>(area)];
}

const FeatureInfo* commandFeature(std::string_view cmd) noexcept {
    for (const FeatureInfo& info : kFeatures) {
        if (std::find(info.commands.begin(), info.commands.end(), cmd) != info.commands.end()) {
            return &info;
        }
    }
    return nullptr;
}

bool featureEnabled(const Features& features, const FeatureInfo& info) noexcept {
    if (!featureFlag(features, info)) {
        return false;
    }
    // Цепочка короткая (одно звено): встречи — бой, автосохранение — сохранения.
    const FeatureInfo* needed = info.needs.empty() ? nullptr : findFeature(info.needs);
    return needed == nullptr || featureEnabled(features, *needed);
}

bool featureEnabled(const Features& features, std::string_view id) noexcept {
    const FeatureInfo* info = findFeature(id);
    return info != nullptr && featureEnabled(features, *info);
}

bool setFeature(Features& features, std::string_view id, bool enabled) noexcept {
    const FeatureInfo* info = findFeature(id);
    if (info == nullptr) {
        return false;
    }
    features.*(info->flag) = enabled;
    return true;
}

} // namespace rccfrg::data
