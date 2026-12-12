#include <rccfrg/data/features.hpp>

#include <rccfrg/core/message.hpp>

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
constexpr std::string_view kSoundEffectsCommands[] = {"audio-effect"};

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
    // Позиционный звук (M15b, решение 14 плана M15): выключен — источники страниц молчат, «Звук» с позицией — без неё.
    {"positionalSound", A::Technology, &Features::positionalSound, 6, {}, {}},
    // Эффекты звука (M15c): выключены — акустика карт и пресеты не действуют, «Эффект звука» пропускается.
    {"soundEffects", A::Technology, &Features::soundEffects, 6, kSoundEffectsCommands, {}},
    // MIDI (M15d): выключен — файлы MIDI не звучат, SoundFont не читается и не входит в сборку.
    {"midi", A::Technology, &Features::midi, 6, {}, {}},
    // Запись ввода в собранной игре (M16c, решение 16 плана M16): выключена по умолчанию — включается для баг-репортов.
    {"inputRecording", A::Technology, &Features::inputRecording, 7, {}, {}},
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

std::string featureTitle(const FeatureInfo& info) {
    // Ключ и русский текст — литералами: их собирает tools/check_lang.py (таблица сообщений редактора).
    const std::string_view id = info.id;
    if (id == "battle") {
        return core::msg("feature.battle", "Бой");
    }
    if (id == "encounters") {
        return core::msg("feature.encounters", "Случайные встречи");
    }
    if (id == "dash") {
        return core::msg("feature.dash", "Бег");
    }
    if (id == "dayTime") {
        return core::msg("feature.dayTime", "Время суток");
    }
    if (id == "saves") {
        return core::msg("feature.saves", "Сохранения");
    }
    if (id == "autosave") {
        return core::msg("feature.autosave", "Автосохранение");
    }
    if (id == "menuItems") {
        return core::msg("feature.menuItems", "Меню: «Предметы»");
    }
    if (id == "menuSkills") {
        return core::msg("feature.menuSkills", "Меню: «Навыки»");
    }
    if (id == "menuEquipment") {
        return core::msg("feature.menuEquipment", "Меню: «Снаряжение»");
    }
    if (id == "menuStatus") {
        return core::msg("feature.menuStatus", "Меню: «Статус»");
    }
    if (id == "menuFormation") {
        return core::msg("feature.menuFormation", "Меню: «Порядок»");
    }
    if (id == "plugins") {
        return core::msg("feature.plugins", "Плагины");
    }
    if (id == "virtualGamepad") {
        return core::msg("feature.virtualGamepad", "Экранный геймпад");
    }
    if (id == "debugPanel") {
        return core::msg("feature.debugPanel", "Панель отладки в собранной игре");
    }
    if (id == "positionalSound") {
        return core::msg("feature.positionalSound", "Позиционный звук");
    }
    if (id == "soundEffects") {
        return core::msg("feature.soundEffects", "Эффекты звука");
    }
    if (id == "midi") {
        return core::msg("feature.midi", "MIDI");
    }
    if (id == "inputRecording") {
        return core::msg("feature.inputRecording", "Запись ввода в собранной игре");
    }
    if (id == "particles") {
        return core::msg("feature.particles", "Частицы");
    }
    if (id == "weather") {
        return core::msg("feature.weather", "Погода");
    }
    if (id == "screenEffects") {
        return core::msg("feature.screenEffects", "Эффекты экрана");
    }
    if (id == "lighting") {
        return core::msg("feature.lighting", "Свет и тени");
    }
    if (id == "parallax") {
        return core::msg("feature.parallax", "Параллакс");
    }
    if (id == "pluginShaders") {
        return core::msg("feature.pluginShaders", "Шейдеры плагинов");
    }
    if (id == "saveThumbnails") {
        return core::msg("feature.saveThumbnails", "Миниатюры сохранений");
    }
    if (id == "dissolve") {
        return core::msg("feature.dissolve", "Растворение при переходе");
    }
    return std::string(id);
}

std::string featureAreaTitle(FeatureArea area) {
    switch (area) {
    case FeatureArea::Gameplay:
        return core::msg("featureArea.gameplay", "Геймплей");
    case FeatureArea::Technology:
        return core::msg("featureArea.technology", "Технологии");
    case FeatureArea::Graphics:
        break;
    }
    return core::msg("featureArea.graphics", "Графика");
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
